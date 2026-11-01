#include "data_service.h"

#include <dirent.h>
#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "cJSON.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "hondata_can.h"
#include "hondata_logger.h"
#include "settings_service.h"
#include "vehicle_data.h"

#define LIST_MAX_LOGS 64U
#define INFO_MAX_BYTES 1024U
#define FILE_CHUNK_BYTES 8192U
/* Below these the car is idling or parked, for auto record's stop. */
#define IDLE_RPM 1200U
#define IDLE_TENTHS_KPH 50U
/* Phone clocks before this are not trusted (2023-11-14). */
#define CLOCK_MIN_EPOCH 1700000000LL

static const char *TAG = "data_service";

static portMUX_TYPE live_lock = portMUX_INITIALIZER_UNLOCKED;
static cluster_vehicle_fast_t live_vehicle;
static uint8_t live_gear;
static bool live_real;
static uint32_t live_uptime_ms;
static uint16_t live_fuel_mv = UINT16_MAX;

/* Auto record: started marks a log auto record may stop; blocked keeps a
 * log stopped by hand from restarting until the car has idled. */
static portMUX_TYPE auto_lock = portMUX_INITIALIZER_UNLOCKED;
static bool auto_started;
static bool auto_blocked;
static bool idle_timing;
static uint32_t idle_since_ms;

static uint32_t uptime_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static esp_err_t set_recording(bool recording, uint32_t now_ms)
{
    cluster_settings_t settings;
    settings_service_get(&settings);
    return hondata_logger_set_recording(
        recording, (uint8_t)settings.logging.log_name, now_ms);
}

esp_err_t data_service_record(bool recording)
{
    taskENTER_CRITICAL(&auto_lock);
    auto_started = false;
    if (!recording) auto_blocked = true;
    idle_timing = false;
    taskEXIT_CRITICAL(&auto_lock);
    return set_recording(recording, uptime_ms());
}

static void auto_record(const cluster_vehicle_fast_t *vehicle, bool live,
                        uint32_t now_ms)
{
    cluster_settings_t settings;
    settings_service_get(&settings);
    const cluster_auto_record_settings_t *trigger = &settings.auto_record;
    bool start = false;
    bool stop = false;
    taskENTER_CRITICAL(&auto_lock);
    if (!settings.logging.auto_record) {
        auto_started = false;
        auto_blocked = false;
        idle_timing = false;
    } else {
        const bool parked = !live || (vehicle->rpm < IDLE_RPM &&
                                      vehicle->speed_tenths_kph < IDLE_TENTHS_KPH);
        const bool triggered = live &&
            (vehicle->rpm >= trigger->start_rpm ||
             (trigger->start_kph != 0U &&
              vehicle->speed_tenths_kph >= trigger->start_kph * 10U));
        if (!hondata_logger_recording()) {
            if (parked) auto_blocked = false;
            if (triggered && !auto_blocked) {
                start = true;
                auto_started = true;
                idle_timing = false;
            }
        } else if (auto_started) {
            if (!parked) {
                idle_timing = false;
            } else if (!idle_timing) {
                idle_timing = true;
                idle_since_ms = now_ms;
            } else if (now_ms - idle_since_ms >=
                       (uint32_t)trigger->stop_seconds * 1000U) {
                stop = true;
                auto_started = false;
                idle_timing = false;
            }
        }
    }
    taskEXIT_CRITICAL(&auto_lock);
    if (start || stop) {
        ESP_LOGI(TAG, "Auto record %s", start ? "started" : "stopped");
        ESP_ERROR_CHECK_WITHOUT_ABORT(set_recording(start, now_ms));
    }
}

void data_service_set_fuel_mv(uint16_t mv)
{
    taskENTER_CRITICAL(&live_lock);
    live_fuel_mv = mv;
    taskEXIT_CRITICAL(&live_lock);
}

void data_service_update(const cluster_vehicle_fast_t *vehicle, uint8_t gear,
                         bool live, uint32_t now_ms)
{
    taskENTER_CRITICAL(&live_lock);
    live_vehicle = *vehicle;
    live_gear = gear;
    live_real = live;
    live_uptime_ms = now_ms;
    taskEXIT_CRITICAL(&live_lock);
    auto_record(vehicle, live, now_ms);
}

bool data_service_speed(uint16_t *tenths_kph)
{
    taskENTER_CRITICAL(&live_lock);
    const cluster_vehicle_fast_t v = live_vehicle;
    const uint32_t sampled_ms = live_uptime_ms;
    taskEXIT_CRITICAL(&live_lock);
    if (uptime_ms() - sampled_ms > 1000U ||
        (v.valid_channels & (1UL << VEHICLE_DATA_SPEED)) == 0U) {
        return false;
    }
    *tenths_kph = v.speed_tenths_kph;
    return true;
}

static void common_headers(httpd_req_t *request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "Connection", "close");
}

static bool clock_set(void)
{
    return time(NULL) >= CLOCK_MIN_EPOCH;
}

/* The phone's time zone (seconds east of UTC), sent with the clock. */
static atomic_int clock_offset_s = ATOMIC_VAR_INIT(0);

uint32_t data_service_local_time_s(void)
{
    if (!clock_set()) return 0U;
    return (uint32_t)((int64_t)time(NULL) +
                      atomic_load_explicit(&clock_offset_s, memory_order_relaxed));
}

/* Values as the side screens get them (tenths, mV, thousandths); the app
 * converts units. Polled about 5 times a second while the Data tab shows. */
static esp_err_t live_handler(httpd_req_t *request)
{
    common_headers(request);
    cluster_vehicle_fast_t v;
    uint8_t gear;
    bool live;
    uint32_t sampled_ms;
    uint16_t fuel_mv;
    taskENTER_CRITICAL(&live_lock);
    fuel_mv = live_fuel_mv;
    v = live_vehicle;
    gear = live_gear;
    live = live_real;
    sampled_ms = live_uptime_ms;
    taskEXIT_CRITICAL(&live_lock);
    hondata_logger_status_t logger;
    hondata_logger_get_status(&logger);
    hondata_can_diagnostics_t can;
    hondata_can_get_diagnostics(&can);
    const uint32_t now_ms = uptime_ms();
    char body[896];
    snprintf(body, sizeof(body),
             "{\"t\":%" PRIu32 ",\"age\":%" PRIu32 ",\"live\":%s,\"sim\":%s,"
             "\"valid\":%" PRIu32 ",\"rpm\":%u,\"kph\":%u,\"boost\":%d,"
             "\"ect\":%d,\"iat\":%d,\"afr\":%u,\"oil\":%u,\"fuelp\":%u,"
             "\"batt\":%u,\"tps\":%u,\"fuel\":%u,\"ign\":%d,\"eth\":%u,"
             "\"knock\":%u,\"gear\":%u,\"fuelmv\":%d,\"rec\":{\"sd\":%s,\"on\":%s,\"n\":%u,"
             "\"ms\":%" PRIu32 ",\"records\":%" PRIu32 ",\"marks\":%u},"
             "\"clock\":%s,\"can\":{\"state\":%d,\"bitrate\":%" PRIu32
             ",\"frames\":%" PRIu32 ",\"heard\":%" PRIu32 ",\"errors\":%" PRIu32
             ",\"scan_errors\":%" PRIu32 ",\"rx_err\":%" PRIu32
             "},\"reset\":%d}",
             now_ms, now_ms - sampled_ms, live ? "true" : "false",
             settings_service_simulation_enabled() ? "true" : "false",
             v.valid_channels, (unsigned)v.rpm, (unsigned)v.speed_tenths_kph,
             (int)v.boost_tenths_kpa, (int)v.coolant_tenths_c,
             (int)v.intake_tenths_c, (unsigned)v.afr_thousandths,
             (unsigned)v.oil_pressure_tenths_kpa,
             (unsigned)v.fuel_pressure_tenths_kpa, (unsigned)v.battery_mv,
             (unsigned)v.throttle_tenths_percent,
             (unsigned)v.fuel_level_tenths_percent, (int)v.ignition_deg,
             (unsigned)v.ethanol_tenths_percent, (unsigned)v.knock_count,
             (unsigned)gear, fuel_mv == UINT16_MAX ? -1 : (int)fuel_mv,
             logger.mounted ? "true" : "false",
             logger.recording ? "true" : "false",
             (unsigned)logger.session_index,
             logger.recording ? now_ms - logger.start_uptime_ms : 0U,
             logger.record_count, (unsigned)logger.mark_count,
             clock_set() ? "true" : "false", (int)can.controller_state,
             can.bitrate, can.received_frame_count, can.heard_frame_count,
             can.bus_error_count, can.scan_bus_error_count,
             can.rx_error_counter, (int)esp_reset_reason());
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, body);
}

int data_service_stream_json(char *buffer, size_t capacity)
{
    cluster_vehicle_fast_t v;
    uint8_t gear;
    bool live;
    uint32_t sampled_ms;
    uint16_t fuel_mv;
    taskENTER_CRITICAL(&live_lock);
    fuel_mv = live_fuel_mv;
    v = live_vehicle;
    gear = live_gear;
    live = live_real;
    sampled_ms = live_uptime_ms;
    taskEXIT_CRITICAL(&live_lock);
    return snprintf(buffer, capacity,
                    "\"live\":{\"age\":%" PRIu32 ",\"live\":%s,\"valid\":%" PRIu32
                    ",\"rpm\":%u,\"kph\":%u,\"boost\":%d,\"ect\":%d,\"iat\":%d,"
                    "\"afr\":%u,\"oil\":%u,\"fuelp\":%u,\"batt\":%u,\"tps\":%u,"
                    "\"fuel\":%u,\"ign\":%d,\"eth\":%u,\"knock\":%u,\"gear\":%u,"
                    "\"fuelmv\":%d}",
                    uptime_ms() - sampled_ms, live ? "true" : "false",
                    v.valid_channels, (unsigned)v.rpm,
                    (unsigned)v.speed_tenths_kph, (int)v.boost_tenths_kpa,
                    (int)v.coolant_tenths_c, (int)v.intake_tenths_c,
                    (unsigned)v.afr_thousandths, (unsigned)v.oil_pressure_tenths_kpa,
                    (unsigned)v.fuel_pressure_tenths_kpa, (unsigned)v.battery_mv,
                    (unsigned)v.throttle_tenths_percent,
                    (unsigned)v.fuel_level_tenths_percent, (int)v.ignition_deg,
                    (unsigned)v.ethanol_tenths_percent, (unsigned)v.knock_count,
                    (unsigned)gear, fuel_mv == UINT16_MAX ? -1 : (int)fuel_mv);
}

static int compare_desc(const void *a, const void *b)
{
    return (int)*(const uint16_t *)b - (int)*(const uint16_t *)a;
}

static void log_path(char *path, size_t capacity, const char *directory,
                     unsigned index, const char *extension)
{
    snprintf(path, capacity, "%s/log%04u.%s", directory, index, extension);
}

/* Newest first; each entry carries its .inf as written by the logger. */
static esp_err_t logs_list_handler(httpd_req_t *request)
{
    common_headers(request);
    httpd_resp_set_type(request, "application/json");
    const char *directory = hondata_logger_directory();
    hondata_logger_status_t logger;
    hondata_logger_get_status(&logger);
    char head[128];
    snprintf(head, sizeof(head),
             "{\"sd\":%s,\"recording\":%s,\"active\":%u,\"clock\":%s,\"logs\":[",
             directory ? "true" : "false", logger.recording ? "true" : "false",
             (unsigned)logger.session_index, clock_set() ? "true" : "false");
    ESP_RETURN_ON_ERROR(httpd_resp_send_chunk(request, head, HTTPD_RESP_USE_STRLEN),
                        TAG, "send list");

    uint16_t indices[LIST_MAX_LOGS];
    size_t count = 0U;
    DIR *dir = directory ? opendir(directory) : NULL;
    if (dir) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL && count < LIST_MAX_LOGS) {
            unsigned index = 0U;
            char extension[4] = {0};
            if (sscanf(entry->d_name, "log%4u.%3s", &index, extension) == 2 &&
                strcasecmp(extension, "bin") == 0 && index > 0U && index <= 9999U) {
                indices[count++] = (uint16_t)index;
            }
        }
        closedir(dir);
    }
    qsort(indices, count, sizeof(indices[0]), compare_desc);

    char *info = malloc(256U + INFO_MAX_BYTES + 1U);
    if (!info) return httpd_resp_send_chunk(request, NULL, 0);
    for (size_t item = 0; item < count; ++item) {
        char path[96];
        struct stat st;
        log_path(path, sizeof(path), directory, indices[item], "bin");
        if (stat(path, &st) != 0) continue;
        uint8_t header[24] = {0};
        uint32_t start = 0U;
        unsigned name = 0U;
        FILE *file = fopen(path, "rb");
        if (file) {
            if (fread(header, sizeof(header), 1U, file) == 1U &&
                memcmp(header, "MDHL", 4) == 0) {
                name = header[5];
                memcpy(&start, &header[16], sizeof(start));
            }
            fclose(file);
        }
        const bool active = logger.recording && indices[item] == logger.session_index;
        int length = snprintf(info, 256U,
                              "%s{\"n\":%u,\"bytes\":%ld,\"name\":%u,\"start\":%" PRIu32
                              ",\"active\":%s,\"info\":",
                              item ? "," : "", (unsigned)indices[item], (long)st.st_size,
                              name, start, active ? "true" : "false");
        log_path(path, sizeof(path), directory, indices[item], "inf");
        size_t info_bytes = 0U;
        file = fopen(path, "rb");
        if (file) {
            info_bytes = fread(info + length, 1U, INFO_MAX_BYTES, file);
            fclose(file);
        }
        /* Only a complete object; a torn write shows as no info. */
        if (info_bytes < 2U || info[length] != '{' ||
            info[length + info_bytes - 1U] != '}') {
            memcpy(info + length, "null", 4U);
            info_bytes = 4U;
        }
        length += (int)info_bytes;
        info[length++] = '}';
        if (httpd_resp_send_chunk(request, info, length) != ESP_OK) {
            free(info);
            return ESP_FAIL;
        }
    }
    free(info);
    httpd_resp_send_chunk(request, "]}", 2);
    return httpd_resp_send_chunk(request, NULL, 0);
}

static bool query_index(httpd_req_t *request, unsigned *index)
{
    char query[32];
    char value[8];
    if (httpd_req_get_url_query_str(request, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "n", value, sizeof(value)) != ESP_OK) {
        return false;
    }
    *index = (unsigned)strtoul(value, NULL, 10);
    return *index > 0U && *index <= 9999U;
}

static bool is_recording(unsigned index)
{
    hondata_logger_status_t logger;
    hondata_logger_get_status(&logger);
    return logger.recording && logger.session_index == index;
}

static esp_err_t logs_file_handler(httpd_req_t *request)
{
    common_headers(request);
    unsigned index;
    const char *directory = hondata_logger_directory();
    if (!directory || !query_index(request, &index)) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Expected ?n=");
    }
    if (is_recording(index)) {
        httpd_resp_set_status(request, "409 Conflict");
        return httpd_resp_sendstr(request, "Still recording");
    }
    char path[96];
    log_path(path, sizeof(path), directory, index, "bin");
    FILE *file = fopen(path, "rb");
    if (!file) return httpd_resp_send_err(request, HTTPD_404_NOT_FOUND, "No such log");
    uint8_t *chunk = heap_caps_malloc(FILE_CHUNK_BYTES, MALLOC_CAP_SPIRAM);
    if (!chunk) {
        fclose(file);
        return httpd_resp_send_500(request);
    }
    char disposition[64];
    snprintf(disposition, sizeof(disposition),
             "attachment; filename=\"log%04u.bin\"", index);
    httpd_resp_set_type(request, "application/octet-stream");
    httpd_resp_set_hdr(request, "Content-Disposition", disposition);
    esp_err_t error = ESP_OK;
    size_t got;
    while ((got = fread(chunk, 1U, FILE_CHUNK_BYTES, file)) > 0U) {
        error = httpd_resp_send_chunk(request, (const char *)chunk, got);
        if (error != ESP_OK) break;
    }
    fclose(file);
    heap_caps_free(chunk);
    if (error == ESP_OK) error = httpd_resp_send_chunk(request, NULL, 0);
    return error;
}

static esp_err_t logs_action_handler(httpd_req_t *request)
{
    common_headers(request);
    if (request->content_len <= 0 || request->content_len > 128) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid body");
    }
    char body[129];
    const int received = httpd_req_recv(request, body, request->content_len);
    if (received != request->content_len) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Incomplete body");
    }
    body[received] = '\0';
    cJSON *json = cJSON_Parse(body);
    const cJSON *action = json ? cJSON_GetObjectItemCaseSensitive(json, "action") : NULL;
    const cJSON *number = json ? cJSON_GetObjectItemCaseSensitive(json, "n") : NULL;
    const cJSON *epoch = json ? cJSON_GetObjectItemCaseSensitive(json, "epoch") : NULL;
    const cJSON *zone = json ? cJSON_GetObjectItemCaseSensitive(json, "tz") : NULL;
    const char *name = cJSON_IsString(action) ? action->valuestring : "";
    esp_err_t error = ESP_ERR_INVALID_ARG;
    const char *message = "Unknown action";
    if (strcmp(name, "start") == 0 || strcmp(name, "stop") == 0) {
        error = data_service_record(name[2] == 'a');
        message = "No SD card";
    } else if (strcmp(name, "mark") == 0) {
        error = hondata_logger_mark(uptime_ms());
        message = error == ESP_ERR_NO_MEM ? "Too many marks" : "Not recording";
    } else if (strcmp(name, "clock") == 0 && cJSON_IsNumber(epoch) &&
               epoch->valuedouble >= (double)CLOCK_MIN_EPOCH &&
               epoch->valuedouble < 4.0e9) {
        const struct timeval now = {.tv_sec = (time_t)epoch->valuedouble};
        error = settimeofday(&now, NULL) == 0 ? ESP_OK : ESP_FAIL;
        if (cJSON_IsNumber(zone) && zone->valueint >= -14 * 60 && zone->valueint <= 14 * 60) {
            atomic_store_explicit(&clock_offset_s, zone->valueint * 60, memory_order_relaxed);
        }
        message = "Clock not set";
    } else if (strcmp(name, "delete") == 0 && cJSON_IsNumber(number) &&
               number->valueint > 0 && number->valueint <= 9999) {
        const char *directory = hondata_logger_directory();
        const unsigned index = (unsigned)number->valueint;
        message = "Cannot delete";
        if (directory && !is_recording(index)) {
            char path[96];
            log_path(path, sizeof(path), directory, index, "bin");
            error = remove(path) == 0 ? ESP_OK : ESP_FAIL;
            log_path(path, sizeof(path), directory, index, "inf");
            remove(path);
        }
    }
    cJSON_Delete(json);
    if (error != ESP_OK) {
        httpd_resp_set_status(request, error == ESP_ERR_INVALID_ARG
                                           ? "400 Bad Request" : "409 Conflict");
        return httpd_resp_sendstr(request, message);
    }
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, "{\"ok\":true}");
}

esp_err_t data_service_register(httpd_handle_t server)
{
    const httpd_uri_t handlers[DATA_SERVICE_URI_COUNT] = {
        {.uri = "/api/live", .method = HTTP_GET, .handler = live_handler},
        {.uri = "/api/logs", .method = HTTP_GET, .handler = logs_list_handler},
        {.uri = "/api/logs/file", .method = HTTP_GET, .handler = logs_file_handler},
        {.uri = "/api/logs", .method = HTTP_POST, .handler = logs_action_handler},
    };
    for (size_t index = 0; index < DATA_SERVICE_URI_COUNT; ++index) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &handlers[index]),
                            TAG, "register URI");
    }
    return ESP_OK;
}

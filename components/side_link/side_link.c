#include "side_link.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "cluster_ota.h"
#include "cluster_wireless.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "side_display.h"

static const char *TAG = "side_link";

/* The node reports about every 500 ms. */
#define CLIMATE_STATE_TIMEOUT_US 2000000LL

static portMUX_TYPE climate_lock = portMUX_INITIALIZER_UNLOCKED;
static cluster_climate_state_t climate_state;
static int64_t climate_received_us;

void side_link_store_climate(const cluster_frame_view_t *view)
{
    cluster_climate_state_t state;
    if (cluster_climate_state_decode(view->payload, view->payload_size,
                                     &state) != CLUSTER_PROTOCOL_OK) {
        return;
    }
    taskENTER_CRITICAL(&climate_lock);
    climate_state = state;
    climate_received_us = esp_timer_get_time();
    taskEXIT_CRITICAL(&climate_lock);
}

static void climate_get_state(side_climate_state_t *state)
{
    taskENTER_CRITICAL(&climate_lock);
    const cluster_climate_state_t copy = climate_state;
    const int64_t received_us = climate_received_us;
    taskEXIT_CRITICAL(&climate_lock);
    *state = (side_climate_state_t){
        .online = copy.connected && received_us != 0 &&
                  esp_timer_get_time() - received_us < CLIMATE_STATE_TIMEOUT_US,
        .fan = copy.target_fan,
        .temp = copy.target_temp,
        .mode = copy.target_mode,
    };
}

static void climate_set(cluster_knob_command_code_t code, uint8_t value)
{
    const cluster_knob_command_t command = {
        .code = code,
        .flags = CLUSTER_KNOB_COMMAND_CONFIRM,
        .value = value,
    };
    uint8_t payload[CLUSTER_KNOB_COMMAND_PAYLOAD_SIZE];
    if (cluster_knob_command_encode(&command, payload, sizeof(payload)) ==
        CLUSTER_PROTOCOL_OK) {
        cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_CENTER,
                                      CLUSTER_MSG_KNOB_COMMAND, payload,
                                      sizeof(payload));
    }
}

const side_climate_backend_t side_link_climate = {
    .get_state = climate_get_state,
    .set = climate_set,
};

void side_link_set_compressor(bool on)
{
    const cluster_air_ride_command_t command = {
        .code = on ? CLUSTER_AIR_RIDE_COMPRESSOR_ON
                   : CLUSTER_AIR_RIDE_COMPRESSOR_OFF,
    };
    uint8_t payload[CLUSTER_AIR_RIDE_COMMAND_PAYLOAD_SIZE];
    if (cluster_air_ride_command_encode(&command, payload, sizeof(payload)) ==
        CLUSTER_PROTOCOL_OK) {
        cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_CENTER,
                                      CLUSTER_MSG_AIR_RIDE_COMMAND, payload,
                                      sizeof(payload));
    }
}

void side_link_report_view(cluster_display_target_t self,
                           cluster_display_view_t view)
{
    const cluster_display_mode_t mode = {.target = self, .view = view};
    uint8_t payload[CLUSTER_DISPLAY_MODE_PAYLOAD_SIZE];
    if (cluster_display_mode_encode(&mode, payload, sizeof(payload)) ==
        CLUSTER_PROTOCOL_OK) {
        cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_CENTER,
                                      CLUSTER_MSG_DISPLAY_MODE, payload,
                                      sizeof(payload));
    }
}

static uint8_t *read_card(const char *path, size_t size)
{
    struct stat info;
    if (stat(path, &info) != 0 || (size_t)info.st_size != size) return NULL;
    uint8_t *data = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!data) return NULL;
    FILE *file = fopen(path, "rb");
    const size_t read = file ? fread(data, 1, size, file) : 0U;
    if (file) fclose(file);
    if (read != size) {
        heap_caps_free(data);
        return NULL;
    }
    return data;
}

static void write_card(const char *theme, const char *path, const uint8_t *data,
                       size_t size)
{
    char directory[96];
    snprintf(directory, sizeof(directory), "%s/themes", SIDE_SD_MOUNT_POINT);
    mkdir(directory, 0775);
    snprintf(directory, sizeof(directory), "%s/themes/%s", SIDE_SD_MOUNT_POINT,
             theme);
    if (mkdir(directory, 0775) != 0 && errno != EEXIST) return; /* no card */
    FILE *file = fopen(path, "wb");
    if (!file) return;
    const bool ok = fwrite(data, 1, size, file) == size;
    fclose(file);
    if (!ok) remove(path);
    else ESP_LOGI(TAG, "Saved %s to the SD card", path);
}

static uint8_t *download(const char *theme, const char *name, size_t size)
{
    if (!cluster_wireless_ready()) return NULL;
    char url[160];
    snprintf(url, sizeof(url), "http://" CLUSTER_OTA_SERVER
             "/api/theme/file?theme=%s&name=%s", theme, name);
    const esp_http_client_config_t config = {.url = url, .timeout_ms = 10000};
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return NULL;
    uint8_t *data = NULL;
    if (esp_http_client_open(client, 0) == ESP_OK &&
        esp_http_client_fetch_headers(client) >= 0 &&
        esp_http_client_get_status_code(client) == 200) {
        data = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
        size_t total = 0U;
        while (data && total < size) {
            const int read = esp_http_client_read(client, (char *)data + total,
                                                  (int)(size - total));
            if (read <= 0) break;
            total += (size_t)read;
        }
        if (data && total != size) {
            ESP_LOGW(TAG, "%s/%s: got %u of %u bytes", theme, name,
                     (unsigned)total, (unsigned)size);
            heap_caps_free(data);
            data = NULL;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return data;
}

/* The P4's checksum of its copy, so a stale card copy is replaced after a
 * theme update; false when the P4 cannot be asked. */
static bool p4_crc(const char *theme, const char *name, uint32_t *crc)
{
    if (!cluster_wireless_ready()) return false;
    char url[176];
    snprintf(url, sizeof(url), "http://" CLUSTER_OTA_SERVER
             "/api/theme/file?theme=%s&name=%s&crc=1", theme, name);
    const esp_http_client_config_t config = {.url = url, .timeout_ms = 4000};
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return false;
    char body[64] = {0};
    bool ok = false;
    if (esp_http_client_open(client, 0) == ESP_OK &&
        esp_http_client_fetch_headers(client) >= 0 &&
        esp_http_client_get_status_code(client) == 200) {
        const int read = esp_http_client_read(client, body, sizeof(body) - 1);
        const char *field = read > 0 ? strstr(body, "\"crc\":") : NULL;
        if (field) {
            *crc = (uint32_t)strtoul(field + 6, NULL, 10);
            ok = true;
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return ok;
}

uint8_t *side_link_theme_file(const char *theme, const char *name, size_t size)
{
    char path[128];
    snprintf(path, sizeof(path), "%s/themes/%s/%s", SIDE_SD_MOUNT_POINT, theme,
             name);
    uint8_t *data = read_card(path, size);
    uint32_t latest;
    if (data && p4_crc(theme, name, &latest) &&
        latest != esp_rom_crc32_le(0U, data, size)) {
        ESP_LOGI(TAG, "%s/%s changed on the P4; updating the card", theme, name);
        heap_caps_free(data);
        data = NULL;
    }
    if (data) return data;
    data = download(theme, name, size);
    if (data) {
        ESP_LOGI(TAG, "Downloaded %s/%s from the P4", theme, name);
        write_card(theme, path, data, size);
    }
    return data;
}

static void post_diagnostics(const char *board, const char *text)
{
    if (!cluster_wireless_ready()) return;
    char url[64];
    snprintf(url, sizeof(url), "http://" CLUSTER_OTA_SERVER "/api/diag?board=%s",
             board);
    const esp_http_client_config_t config = {
        .url = url, .method = HTTP_METHOD_POST, .timeout_ms = 2000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (!client) return;
    esp_http_client_set_post_field(client, text, (int)strlen(text));
    esp_http_client_perform(client);
    esp_http_client_cleanup(client);
}

static void diagnostics_task(void *argument)
{
    const char *board = argument;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        char render[96];
        side_display_render_summary(render, sizeof(render));
        cluster_wireless_stats_t link;
        cluster_wireless_get_stats(&link);
        char text[256];
        snprintf(text, sizeof(text),
                 "view %u; internal %u free (lowest %u), PSRAM %u free; %s; P4 lost %u, "
                 "wifi drops %u (last reason %u), silence resets %u, "
                 "queue drops %u",
                 (unsigned)side_pages_current_view(),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), render,
                 (unsigned)side_pages_center_lost_count(),
                 (unsigned)link.disconnects, (unsigned)link.last_reason,
                 (unsigned)link.silence_resets, (unsigned)link.queue_drops);
        ESP_LOGI(TAG, "%s", text);
        post_diagnostics(board, text);
    }
}

void side_link_start_diagnostics(const char *board)
{
    xTaskCreate(diagnostics_task, "diagnostics", 4096, (void *)board, 1, NULL);
}

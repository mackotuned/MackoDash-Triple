#include "steering_service.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "cluster_wireless.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

/* The left display relays about 4 reports a second; past this it is offline. */
#define NODE_TIMEOUT_US 3000000LL

static const char *TAG = "steering";

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static cluster_steering_state_t node_state;
static int64_t node_state_us;
static bool node_seen;
static bool was_online;
static int64_t lost_us;
static uint8_t last_online_assist;

static bool online_locked(int64_t now_us)
{
    return node_seen && node_state.connected && now_us - node_state_us < NODE_TIMEOUT_US;
}

/* Tracks the moment the node drops, for the banner. Call with the lock held. */
static void track_link_locked(int64_t now_us)
{
    const bool online = online_locked(now_us);
    if (was_online && !online) lost_us = now_us;
    was_online = online;
}

void steering_service_store_state(const cluster_steering_state_t *state)
{
    const int64_t now_us = esp_timer_get_time();
    taskENTER_CRITICAL(&lock);
    node_state = *state;
    node_state_us = now_us;
    if (state->connected) {
        node_seen = true;
        last_online_assist = state->assist;
    }
    track_link_locked(now_us);
    taskEXIT_CRITICAL(&lock);
}

void steering_service_link_info(steering_link_info_t *info)
{
    const int64_t now_us = esp_timer_get_time();
    taskENTER_CRITICAL(&lock);
    track_link_locked(now_us);
    const bool online = online_locked(now_us);
    *info = (steering_link_info_t){
        .seen = node_seen,
        .online = online,
        .lost_us = lost_us,
        .last_assist = last_online_assist,
        .waiting = online && node_state.power_on && !node_state.running &&
                   node_state.phase == CLUSTER_STEERING_WAIT_ENGINE,
    };
    taskEXIT_CRITICAL(&lock);
}

static bool snapshot(cluster_steering_state_t *state)
{
    const int64_t now_us = esp_timer_get_time();
    taskENTER_CRITICAL(&lock);
    *state = node_state;
    const bool online = online_locked(now_us);
    taskEXIT_CRITICAL(&lock);
    return online;
}

static const char *phase_name(uint8_t phase)
{
    switch (phase) {
    case CLUSTER_STEERING_WAIT_ENGINE: return "waiting";
    case CLUSTER_STEERING_ENGINE_DELAY: return "delay";
    default: return "running";
    }
}

static void common_headers(httpd_req_t *request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "Connection", "close");
}

static esp_err_t state_handler(httpd_req_t *request)
{
    common_headers(request);
    cluster_steering_state_t s;
    const bool online = snapshot(&s);
    char body[420];
    snprintf(body, sizeof(body),
             "{\"online\":%s,\"power\":%s,\"mode\":\"%s\",\"running\":%s,\"phase\":\"%s\","
             "\"delayLeft\":%u,\"assist\":%u,\"target\":%u,\"senseMv\":%u,\"speedLive\":%s,"
             "\"holding\":%s,\"manual\":%u,\"parking\":%u,\"highway\":%u,\"fullBelow\":%u,"
             "\"minAbove\":%u}",
             online ? "true" : "false", s.power_on ? "true" : "false",
             s.manual ? "manual" : "auto", online && s.running ? "true" : "false",
             phase_name(s.phase), (unsigned)s.delay_left_s, (unsigned)s.assist,
             (unsigned)s.target, (unsigned)s.sense_mv, s.speed_live ? "true" : "false",
             s.holding ? "true" : "false", (unsigned)s.manual_assist,
             (unsigned)s.parking_assist, (unsigned)s.highway_assist,
             (unsigned)s.full_below_kph, (unsigned)s.min_above_kph);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, body);
}

int steering_service_stream_json(char *buffer, size_t capacity)
{
    cluster_steering_state_t s;
    const bool online = snapshot(&s);
    return snprintf(buffer, capacity,
                    "\"steering\":{\"ok\":%s,\"on\":%s,\"run\":%s,\"mode\":\"%s\",\"phase\":\"%s\","
                    "\"left\":%u,\"assist\":%u,\"manual\":%u,\"hold\":%s}",
                    online ? "true" : "false", s.power_on ? "true" : "false",
                    online && s.running ? "true" : "false", s.manual ? "manual" : "auto",
                    phase_name(s.phase), (unsigned)s.delay_left_s, (unsigned)s.assist,
                    (unsigned)s.manual_assist, s.holding ? "true" : "false");
}

/* Reads an optional whole number; false if present but out of range. */
static bool read_number(const cJSON *json, const char *name, int max, uint16_t *value)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(json, name);
    if (!item) return true;
    if (!cJSON_IsNumber(item) || item->valuedouble < 0 || item->valuedouble > max) return false;
    *value = (uint16_t)item->valueint;
    return true;
}

static esp_err_t command_handler(httpd_req_t *request)
{
    common_headers(request);
    if (request->content_len <= 0 || request->content_len > 200) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid body");
    }
    char body[201];
    const int received = httpd_req_recv(request, body, request->content_len);
    if (received != request->content_len) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Incomplete body");
    }
    body[received] = '\0';

    cluster_steering_state_t s;
    if (!snapshot(&s)) {
        httpd_resp_set_status(request, "503 Service Unavailable");
        return httpd_resp_sendstr(request, "Steering node is offline");
    }
    /* Start from the node's own settings and change only what was sent. */
    cluster_steering_command_t command = {
        .power_on = s.power_on,
        .manual = s.manual,
        .manual_assist = s.manual_assist,
        .parking_assist = s.parking_assist,
        .highway_assist = s.highway_assist,
        .full_below_kph = s.full_below_kph,
        .min_above_kph = s.min_above_kph,
    };
    cJSON *json = cJSON_Parse(body);
    bool ok = json != NULL;
    if (ok) {
        const cJSON *power = cJSON_GetObjectItemCaseSensitive(json, "power");
        const cJSON *mode = cJSON_GetObjectItemCaseSensitive(json, "mode");
        const cJSON *start = cJSON_GetObjectItemCaseSensitive(json, "start");
        if (power) {
            ok = ok && cJSON_IsBool(power);
            command.power_on = cJSON_IsTrue(power);
        }
        if (mode) {
            ok = ok && cJSON_IsString(mode) &&
                 (strcmp(mode->valuestring, "auto") == 0 || strcmp(mode->valuestring, "manual") == 0);
            command.manual = ok && strcmp(mode->valuestring, "manual") == 0;
        }
        if (start) {
            ok = ok && cJSON_IsBool(start);
            command.start_now = cJSON_IsTrue(start);
            if (command.start_now) command.power_on = true;
        }
        uint16_t value;
        value = command.manual_assist;
        ok = ok && read_number(json, "manual", 100, &value);
        command.manual_assist = (uint8_t)value;
        value = command.parking_assist;
        ok = ok && read_number(json, "parking", 100, &value);
        command.parking_assist = (uint8_t)value;
        value = command.highway_assist;
        ok = ok && read_number(json, "highway", 100, &value);
        command.highway_assist = (uint8_t)value;
        ok = ok && read_number(json, "fullBelow", CLUSTER_STEERING_KPH_MAX, &command.full_below_kph);
        ok = ok && read_number(json, "minAbove", CLUSTER_STEERING_KPH_MAX, &command.min_above_kph);
    }
    cJSON_Delete(json);
    if (!ok) return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Bad steering settings");

    uint8_t payload[CLUSTER_STEERING_COMMAND_PAYLOAD_SIZE];
    if (cluster_steering_command_encode(&command, payload, sizeof(payload)) != CLUSTER_PROTOCOL_OK) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Bad steering settings");
    }
    if (cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_LEFT, CLUSTER_MSG_STEERING_COMMAND,
                                      payload, sizeof(payload)) != ESP_OK) {
        httpd_resp_set_status(request, "503 Service Unavailable");
        return httpd_resp_sendstr(request, "Left display is offline");
    }
    ESP_LOGI(TAG, "Sent: %s, %s %u%%%s", command.power_on ? "on" : "off",
             command.manual ? "manual" : "auto", (unsigned)command.manual_assist,
             command.start_now ? ", start now" : "");
    return httpd_resp_sendstr(request, "ok");
}

esp_err_t steering_service_register(httpd_handle_t server)
{
    const httpd_uri_t handlers[STEERING_SERVICE_URI_COUNT] = {
        {.uri = "/api/steering", .method = HTTP_GET, .handler = state_handler},
        {.uri = "/api/steering", .method = HTTP_POST, .handler = command_handler},
    };
    for (size_t index = 0; index < STEERING_SERVICE_URI_COUNT; ++index) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &handlers[index]), TAG,
                            "register URI");
    }
    return ESP_OK;
}

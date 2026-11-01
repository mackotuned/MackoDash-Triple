#include "exhaust_service.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "cluster_wireless.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "settings_service.h"
#include "vehicle_data.h"

/* The node reports about once a second; past this it counts as offline. */
#define NODE_TIMEOUT_MS 3000U
/* Least time between two radio sends, so a flickering rule can't spam it. */
#define SEND_INTERVAL_MS 300U
/* After a Test from Settings the valve is left alone this long. */
#define TEST_HOLD_MS 5000U

static const char *TAG = "exhaust";

static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
static cluster_exhaust_state_t node_state;
static uint32_t node_state_ms;
static bool node_seen;
/* The valve position last sent; unknown until the first send. */
static bool valve_known;
static bool valve_open;
static uint32_t last_send_ms;
static uint32_t test_hold_until_ms;
static bool hold_active;
/* Dynamic mode: open since the rules last matched at last_match_ms. */
static bool dynamic_open;
static uint32_t last_match_ms;
static bool startup_done;
static bool rules_matched;
static cluster_vehicle_fast_t last_vehicle;

static uint32_t uptime_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static esp_err_t send_command(cluster_exhaust_action_t action,
                              cluster_exhaust_button_t button)
{
    const cluster_exhaust_command_t command = {.action = (uint8_t)action,
                                               .button = (uint8_t)button};
    uint8_t payload[CLUSTER_EXHAUST_COMMAND_PAYLOAD_SIZE];
    if (cluster_exhaust_command_encode(&command, payload, sizeof(payload)) !=
        CLUSTER_PROTOCOL_OK) {
        return ESP_ERR_INVALID_ARG;
    }
    return cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_LEFT,
                                         CLUSTER_MSG_EXHAUST_COMMAND, payload,
                                         sizeof(payload));
}

static bool node_online(const cluster_exhaust_state_t *state, uint32_t now_ms)
{
    return node_seen && state->connected && now_ms - node_state_ms < NODE_TIMEOUT_MS;
}

static bool rules_match(const cluster_exhaust_settings_t *exhaust,
                        const cluster_vehicle_fast_t *vehicle)
{
    const uint32_t valid = vehicle->valid_channels;
    const struct {
        bool enabled;
        bool valid;
        bool hit;
    } rules[] = {
        {exhaust->rpm_rule, vehicle_data_channel_valid(valid, VEHICLE_DATA_RPM),
         vehicle->rpm >= exhaust->rpm},
        {exhaust->boost_rule, vehicle_data_channel_valid(valid, VEHICLE_DATA_BOOST),
         vehicle->boost_tenths_kpa >= exhaust->boost_tenths_kpa},
        {exhaust->throttle_rule,
         vehicle_data_channel_valid(valid, VEHICLE_DATA_THROTTLE),
         vehicle->throttle_tenths_percent >= exhaust->throttle_percent * 10U},
        {exhaust->speed_rule, vehicle_data_channel_valid(valid, VEHICLE_DATA_SPEED),
         vehicle->speed_tenths_kph >= exhaust->speed_kph * 10U},
    };
    unsigned enabled = 0U;
    unsigned hits = 0U;
    for (size_t index = 0; index < sizeof(rules) / sizeof(rules[0]); ++index) {
        if (!rules[index].enabled) continue;
        ++enabled;
        if (rules[index].valid && rules[index].hit) ++hits;
    }
    if (enabled == 0U) return false;
    return exhaust->match_all ? hits == enabled : hits > 0U;
}

void exhaust_service_update(const cluster_vehicle_fast_t *vehicle,
                            uint32_t now_ms)
{
    cluster_settings_t settings;
    settings_service_get(&settings);
    const cluster_exhaust_settings_t *exhaust = &settings.exhaust;
    if (!startup_done) {
        startup_done = true;
        if (exhaust->startup_mode != CLUSTER_EXHAUST_STARTUP_LAST &&
            exhaust->startup_mode != exhaust->mode) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(
                settings_service_set_exhaust_mode(exhaust->startup_mode));
            return;
        }
    }

    const bool match = rules_match(exhaust, vehicle);
    bool want = false;
    if (exhaust->mode == CLUSTER_EXHAUST_OPEN) {
        want = true;
    } else if (exhaust->mode == CLUSTER_EXHAUST_DYNAMIC) {
        if (match) {
            last_match_ms = now_ms;
            want = true;
        } else {
            want = dynamic_open &&
                   now_ms - last_match_ms <
                       (uint32_t)exhaust->close_delay_tenths * 100U;
        }
    }
    dynamic_open = exhaust->mode == CLUSTER_EXHAUST_DYNAMIC && want;

    cluster_exhaust_state_t state;
    taskENTER_CRITICAL(&lock);
    state = node_state;
    rules_matched = match;
    last_vehicle = *vehicle;
    const bool holding = hold_active &&
                         (int32_t)(test_hold_until_ms - now_ms) > 0;
    if (hold_active && !holding) {
        /* The test is over: put the valve back where the mode wants it. */
        hold_active = false;
        valve_known = false;
    }
    const bool resend = !valve_known || valve_open != want;
    taskEXIT_CRITICAL(&lock);

    if (!exhaust->enabled || holding || !resend ||
        now_ms - last_send_ms < SEND_INTERVAL_MS) {
        return;
    }
    const cluster_exhaust_button_t button =
        want ? CLUSTER_EXHAUST_BUTTON_OPEN : CLUSTER_EXHAUST_BUTTON_CLOSE;
    if (!node_online(&state, now_ms) || !state.radio_ready ||
        (state.learned_mask & (1U << button)) == 0U ||
        state.learning != CLUSTER_EXHAUST_LEARN_NONE) {
        return;
    }
    last_send_ms = now_ms;
    if (send_command(CLUSTER_EXHAUST_SEND, button) == ESP_OK) {
        taskENTER_CRITICAL(&lock);
        valve_known = true;
        valve_open = want;
        taskEXIT_CRITICAL(&lock);
        ESP_LOGI(TAG, "Valve %s", want ? "open" : "closed");
    }
}

void exhaust_service_store_state(const cluster_exhaust_state_t *state)
{
    const uint32_t now_ms = uptime_ms();
    taskENTER_CRITICAL(&lock);
    /* A node that comes back may have missed sends; send the position again. */
    if (!node_online(&node_state, now_ms) && state->connected) valve_known = false;
    node_state = *state;
    node_state_ms = now_ms;
    node_seen = true;
    taskEXIT_CRITICAL(&lock);
}

static void common_headers(httpd_req_t *request)
{
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "Connection", "close");
}

static esp_err_t state_handler(httpd_req_t *request)
{
    common_headers(request);
    const uint32_t now_ms = uptime_ms();
    cluster_exhaust_state_t state;
    cluster_vehicle_fast_t v;
    bool known, open, match;
    taskENTER_CRITICAL(&lock);
    state = node_state;
    v = last_vehicle;
    known = valve_known;
    open = valve_open;
    match = rules_matched;
    taskEXIT_CRITICAL(&lock);
    const bool online = node_online(&state, now_ms);
    char body[320];
    snprintf(body, sizeof(body),
             "{\"online\":%s,\"radio\":%s,\"learned\":[%s,%s,%s],"
             "\"learning\":%d,\"learnResult\":%u,\"valve\":%s,\"match\":%s,"
             "\"valid\":%lu,\"rpm\":%u,\"boost\":%d,\"tps\":%u,\"kph\":%u}",
             online ? "true" : "false",
             online && state.radio_ready ? "true" : "false",
             state.learned_mask & 1U ? "true" : "false",
             state.learned_mask & 2U ? "true" : "false",
             state.learned_mask & 4U ? "true" : "false",
             online && state.learning != CLUSTER_EXHAUST_LEARN_NONE
                 ? (int)state.learning : -1,
             (unsigned)state.learn_result,
             !known ? "null" : open ? "true" : "false", match ? "true" : "false",
             (unsigned long)v.valid_channels, (unsigned)v.rpm,
             (int)v.boost_tenths_kpa, (unsigned)v.throttle_tenths_percent,
             (unsigned)v.speed_tenths_kph);
    httpd_resp_set_type(request, "application/json");
    return httpd_resp_sendstr(request, body);
}

int exhaust_service_stream_json(char *buffer, size_t capacity)
{
    const uint32_t now_ms = uptime_ms();
    cluster_exhaust_state_t state;
    bool known, open;
    taskENTER_CRITICAL(&lock);
    state = node_state;
    known = valve_known;
    open = valve_open;
    taskEXIT_CRITICAL(&lock);
    const bool online = node_online(&state, now_ms);
    return snprintf(buffer, capacity, "\"exhaust\":{\"ok\":%s,\"valve\":%s}",
                    online && state.radio_ready ? "true" : "false",
                    !known ? "null" : open ? "true" : "false");
}

static esp_err_t command_handler(httpd_req_t *request)
{
    common_headers(request);
    if (request->content_len <= 0 || request->content_len > 96) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid body");
    }
    char body[97];
    const int received = httpd_req_recv(request, body, request->content_len);
    if (received != request->content_len) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Incomplete body");
    }
    body[received] = '\0';
    cJSON *json = cJSON_Parse(body);
    const cJSON *action = json ? cJSON_GetObjectItemCaseSensitive(json, "action") : NULL;
    const cJSON *button = json ? cJSON_GetObjectItemCaseSensitive(json, "button") : NULL;
    static const struct {
        const char *name;
        cluster_exhaust_action_t action;
    } actions[] = {
        {"test", CLUSTER_EXHAUST_SEND},
        {"learn", CLUSTER_EXHAUST_LEARN},
        {"cancel", CLUSTER_EXHAUST_CANCEL_LEARN},
        {"forget", CLUSTER_EXHAUST_FORGET},
    };
    int found = -1;
    if (cJSON_IsString(action)) {
        for (size_t index = 0; index < sizeof(actions) / sizeof(actions[0]); ++index) {
            if (strcmp(action->valuestring, actions[index].name) == 0) found = (int)index;
        }
    }
    const int number = cJSON_IsNumber(button) ? button->valueint : -1;
    cJSON_Delete(json);
    if (found < 0 || number < 0 || number >= (int)CLUSTER_EXHAUST_BUTTON_COUNT) {
        return httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Unknown command");
    }

    const uint32_t now_ms = uptime_ms();
    cluster_exhaust_state_t state;
    taskENTER_CRITICAL(&lock);
    state = node_state;
    taskEXIT_CRITICAL(&lock);
    if (!node_online(&state, now_ms) || !state.radio_ready) {
        httpd_resp_set_status(request, "503 Service Unavailable");
        return httpd_resp_sendstr(request, "Exhaust radio is offline");
    }
    const cluster_exhaust_action_t chosen = actions[found].action;
    if (send_command(chosen, (cluster_exhaust_button_t)number) != ESP_OK) {
        httpd_resp_set_status(request, "503 Service Unavailable");
        return httpd_resp_sendstr(request, "Climate gateway is offline");
    }
    if (chosen == CLUSTER_EXHAUST_SEND) {
        taskENTER_CRITICAL(&lock);
        hold_active = true;
        test_hold_until_ms = now_ms + TEST_HOLD_MS;
        taskEXIT_CRITICAL(&lock);
    }
    return httpd_resp_sendstr(request, "ok");
}

esp_err_t exhaust_service_register(httpd_handle_t server)
{
    const httpd_uri_t handlers[EXHAUST_SERVICE_URI_COUNT] = {
        {.uri = "/api/exhaust", .method = HTTP_GET, .handler = state_handler},
        {.uri = "/api/exhaust", .method = HTTP_POST, .handler = command_handler},
    };
    for (size_t index = 0; index < EXHAUST_SERVICE_URI_COUNT; ++index) {
        ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &handlers[index]),
                            TAG, "register URI");
    }
    return ESP_OK;
}

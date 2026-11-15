#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cluster_protocol.h"
#include "esp_err.h"
#include "esp_http_server.h"

/* The steering pump node, reached through the left display. The node keeps
 * its own settings; the P4 shows its reports and sends changes.
 *   GET  /api/steering  the node's report and settings
 *   POST /api/steering  any of {"power":bool,"mode":"auto"|"manual","manual":0-100,
 *                       "parking":0-100,"highway":0-100,"fullBelow":kph,
 *                       "minAbove":kph,"start":true} */
#define STEERING_SERVICE_URI_COUNT 2
esp_err_t steering_service_register(httpd_handle_t server);

/* The node's report, relayed by the left display. */
void steering_service_store_state(const cluster_steering_state_t *state);

/* Writes "\"steering\":{...}" for the radio app's stream; returns the length
 * written, like snprintf. */
int steering_service_stream_json(char *buffer, size_t capacity);

/* For the link banner. */
typedef struct {
    bool seen;            /* reported at least once since boot */
    bool online;
    int64_t lost_us;      /* when it last went offline (esp_timer time), 0 if never */
    uint8_t last_assist;  /* assist in the last report before it went quiet */
    bool waiting;         /* online, power on, still waiting for the engine */
} steering_link_info_t;
void steering_service_link_info(steering_link_info_t *info);

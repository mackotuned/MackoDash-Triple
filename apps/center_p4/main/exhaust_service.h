#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cluster_protocol.h"
#include "esp_err.h"
#include "esp_http_server.h"

/* The exhaust cutout. The Home buttons pick closed, open or dynamic; in
 * dynamic the valve follows the rules in Settings > Exhaust. The valve only
 * listens to its own remote, so this sends the remote's Open and Close codes,
 * learned by the climate node's radio.
 *   GET  /api/exhaust  valve, radio and rule state
 *   POST /api/exhaust  {"action":"learn"|"cancel"|"test"|"forget","button":0-2} */
#define EXHAUST_SERVICE_URI_COUNT 2
esp_err_t exhaust_service_register(httpd_handle_t server);

/* From the main loop with what goes to the side screens. */
void exhaust_service_update(const cluster_vehicle_fast_t *vehicle,
                            uint32_t now_ms);

/* The climate node's radio report, relayed by the left display. */
void exhaust_service_store_state(const cluster_exhaust_state_t *state);
/* Writes "\"exhaust\":{...}" for the radio app's stream; returns the length
 * written, like snprintf. */
int exhaust_service_stream_json(char *buffer, size_t capacity);

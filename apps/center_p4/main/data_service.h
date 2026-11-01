#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cluster_protocol.h"
#include "esp_err.h"
#include "esp_http_server.h"

/* The app's Data tab: live values, the SD logs and recording.
 *   GET  /api/live          latest values and recording state
 *   GET  /api/logs          the sessions on the card, with their .inf
 *   GET  /api/logs/file?n=N one session's .bin (not the one recording)
 *   POST /api/logs          {"action":"start"|"stop"|"mark"},
 *                           {"action":"delete","n":N} or
 *                           {"action":"clock","epoch":<Unix seconds>} */
#define DATA_SERVICE_URI_COUNT 4
esp_err_t data_service_register(httpd_handle_t server);

/* From the main loop with what goes to the side screens. live is true for
 * real Hondata data only (not the simulation): auto record follows it. */
void data_service_update(const cluster_vehicle_fast_t *vehicle, uint8_t gear,
                         bool live, uint32_t uptime_ms);

/* The fuel sender's raw voltage for the app's calibration tile, or
 * UINT16_MAX when there is none. */
void data_service_set_fuel_mv(uint16_t mv);

/* Road speed when the data is fresh and has it; false otherwise (car off,
 * no CAN). */
bool data_service_speed(uint16_t *tenths_kph);

/* Local time (the phone's time zone) in seconds since 1970, or 0 until the
 * phone has set the clock. */
uint32_t data_service_local_time_s(void);

/* Writes "\"live\":{...}" (same units as GET /api/live) for the radio app's
 * stream; returns the length written, like snprintf. */
int data_service_stream_json(char *buffer, size_t capacity);
/* Starts or stops a log by hand (app or knob). */
esp_err_t data_service_record(bool recording);

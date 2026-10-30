#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "hondata_can.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HONDATA_LOGGER_SAMPLE_PERIOD_MS 100U
#define HONDATA_LOGGER_MAX_MARKS 32U

/* Sessions are MDLOGS/log0001.bin onwards: a 24-byte header (its reserved
 * word holds the start time in Unix seconds once the clock is set, else 0)
 * then 104-byte records. Beside each, log0001.inf holds JSON: start (Unix
 * seconds or 0), ms (length), records, name, peaks (rpm, kph and map in
 * tenths, ect in tenths of a degree C, knock) and marks (ms from start). */
typedef struct {
    bool mounted;
    bool recording;
    uint16_t session_index;
    uint32_t record_count;
    uint32_t dropped_count;
    uint32_t start_uptime_ms;
    uint8_t mark_count;
} hondata_logger_status_t;

esp_err_t hondata_logger_init(const char *sd_mount_path);
esp_err_t hondata_logger_set_recording(bool recording, uint8_t log_name,
                                       uint32_t uptime_ms);
void hondata_logger_sample(const hondata_state_t *state, uint32_t uptime_ms);
void hondata_logger_get_status(hondata_logger_status_t *status);
/* True while a session records; lock-free, for the display. */
bool hondata_logger_recording(void);
/* Flags this moment in the recording session. */
esp_err_t hondata_logger_mark(uint32_t uptime_ms);
/* Where the sessions are, or NULL without an SD card. */
const char *hondata_logger_directory(void);
bool hondata_logger_get_latest(hondata_state_t *state, uint32_t *uptime_ms);

#ifdef __cplusplus
}
#endif
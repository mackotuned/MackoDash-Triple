#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cluster_protocol.h"
#include "esp_err.h"
#include "settings_schema.h"

typedef void (*settings_changed_cb_t)(const cluster_settings_t *settings,
                                      void *context);

typedef struct {
    bool right_online;
    bool air_connected;
    bool pressure_valid;
    bool compressor_valid;
    bool compressor_on;
    uint16_t tank_psi;
    uint16_t front_left_psi;
    uint16_t front_right_psi;
    uint16_t rear_left_psi;
    uint16_t rear_right_psi;
} settings_air_state_t;

typedef bool (*settings_air_state_cb_t)(settings_air_state_t *state,
                                        void *context);
typedef esp_err_t (*settings_air_command_cb_t)(
    cluster_air_ride_command_code_t command, void *context);

typedef enum {
    SETTINGS_CLIMATE_FAN,
    SETTINGS_CLIMATE_TEMP,
    SETTINGS_CLIMATE_MODE,
} settings_climate_dial_t;

/* Fills the latest node report; returns false while the node is offline. */
typedef bool (*settings_climate_state_cb_t)(cluster_climate_state_t *state);
/* Returns ESP_ERR_INVALID_ARG for an out-of-range value and
 * ESP_ERR_INVALID_STATE while the node is offline. */
typedef esp_err_t (*settings_climate_command_cb_t)(settings_climate_dial_t dial,
                                                   uint32_t value);

esp_err_t settings_service_start(settings_changed_cb_t callback, void *context,
                                 settings_air_state_cb_t air_state_callback,
                                 settings_air_command_cb_t air_command_callback,
                                 void *air_context);
void settings_service_get(cluster_settings_t *settings);
/* Sends the radio app's live packet now (a fresh Air Ride report). */
void settings_service_stream_now(void);
esp_err_t settings_service_set_all_brightness(uint8_t brightness,
                                              bool persist);
bool settings_service_simulation_enabled(void);
/* Things the phone does that the dash shows: a climate or Air Ride change
 * (the center pops up that view) and the side pages' reset buttons. */
typedef enum {
    SETTINGS_DASH_AIR_CHANGED,
    SETTINGS_DASH_RESET_PEAKS,
    SETTINGS_DASH_RESET_TIMER,
} settings_dash_event_t;
typedef void (*settings_dash_event_cb_t)(settings_dash_event_t event);
/* Backs POST /api/dash/action {"action":"reset_peaks"|"reset_timer"}. */
void settings_service_set_dash_handler(settings_dash_event_cb_t callback);
/* Saves the page a side display shows (the knob picks pages too). */
esp_err_t settings_service_set_side_view(cluster_display_target_t display,
                                         uint8_t view);

/* Sets the theme, and the Civic EK trim when the theme is Civic EK; the
 * knob previews themes without saving (persist false) and saves on press. */
esp_err_t settings_service_set_theme(uint8_t theme, uint8_t civic_trim,
                                     bool persist);

/* Backs /api/climate/state and /api/climate/command for the phone UI. */
/* The exhaust mode the Home buttons set (cluster_exhaust_mode_t); used at
 * startup for the configured startup mode. */
esp_err_t settings_service_set_exhaust_mode(uint8_t mode);

void settings_service_set_climate_handlers(
    settings_climate_state_cb_t state_callback,
    settings_climate_command_cb_t command_callback);

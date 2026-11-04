#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "vehicle_data.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CLUSTER_SETTINGS_SCHEMA_VERSION 13U
/* Oldest record that still loads: versions 6 to 12 are prefixes of the
 * current struct; their missing fields take defaults. */
#define CLUSTER_SETTINGS_SCHEMA_PREVIOUS_VERSION 6U
/* Pressure page layouts (cluster_pressure_style_t). */
#define CLUSTER_SETTINGS_PRESSURE_STYLE_COUNT 3U
#define CLUSTER_SHIFT_STAGE_COUNT 3U
#define CLUSTER_WARNING_THRESHOLD_COUNT 20U
#define CLUSTER_AIR_RIDE_PRESET_COUNT 6U
#define CLUSTER_LEFT_VALUE_SLOT_COUNT 3U
#define CLUSTER_GAUGE_SLOT_COUNT 6U

typedef enum {
    CLUSTER_SCREEN_CENTER = 0,
    CLUSTER_SCREEN_LEFT,
    CLUSTER_SCREEN_RIGHT,
    CLUSTER_SCREEN_COUNT,
} cluster_screen_role_t;

typedef enum {
    CLUSTER_CAN_PROTOCOL_AUTO = 0,
    CLUSTER_CAN_PROTOCOL_HONDATA,
    CLUSTER_CAN_PROTOCOL_COUNT,
} cluster_can_protocol_t;

typedef enum {
    CLUSTER_SMOOTHING_OFF = 0,
    CLUSTER_SMOOTHING_LIGHT,
    CLUSTER_SMOOTHING_MEDIUM,
    CLUSTER_SMOOTHING_STRONG,
    CLUSTER_SMOOTHING_COUNT,
} cluster_smoothing_t;

typedef enum {
    CLUSTER_THEME_CLASSIC = 0,
    CLUSTER_THEME_GRAPHITE,
    /* Themes from here on load their art from the SD cards (sd_themes/). */
    CLUSTER_THEME_CIVIC_EK, /* one layout in five trims, see civic_trim */
    CLUSTER_THEME_AUDI_B6,  /* tach left, DIS centre, speedo right; SD faces */
    CLUSTER_THEME_COUNT,
} cluster_theme_t;

/* Themes whose art is built into the firmware; arrays of per-theme art are
 * this long, and SD themes fall back to classic for anything they lack. */
#define CLUSTER_THEME_BUILTIN_COUNT 2U

typedef enum {
    CLUSTER_LOG_GENERAL = 0,
    CLUSTER_LOG_DYNO,
    CLUSTER_LOG_TUNE,
    CLUSTER_LOG_RACE,
    CLUSTER_LOG_TEST,
    CLUSTER_LOG_NAME_COUNT,
} cluster_log_name_t;

typedef enum {
    CLUSTER_THRESHOLD_ECT_CAUTION = 0,
    CLUSTER_THRESHOLD_ECT_CRITICAL,
    CLUSTER_THRESHOLD_IAT_CAUTION,
    CLUSTER_THRESHOLD_IAT_CRITICAL,
    CLUSTER_THRESHOLD_AFR_RICH_CAUTION,
    CLUSTER_THRESHOLD_AFR_RICH_CRITICAL,
    CLUSTER_THRESHOLD_AFR_LEAN_CAUTION,
    CLUSTER_THRESHOLD_AFR_LEAN_CRITICAL,
    CLUSTER_THRESHOLD_MAP_CAUTION,
    CLUSTER_THRESHOLD_MAP_CRITICAL,
    CLUSTER_THRESHOLD_BATTERY_CAUTION,
    CLUSTER_THRESHOLD_BATTERY_CRITICAL,
    CLUSTER_THRESHOLD_TPS_CAUTION,
    CLUSTER_THRESHOLD_TPS_CRITICAL,
    CLUSTER_THRESHOLD_OIL_CAUTION,
    CLUSTER_THRESHOLD_OIL_CRITICAL,
    CLUSTER_THRESHOLD_DUTY_CAUTION,
    CLUSTER_THRESHOLD_DUTY_CRITICAL,
    CLUSTER_THRESHOLD_KNOCK_CAUTION,
    CLUSTER_THRESHOLD_KNOCK_CRITICAL,
} cluster_warning_threshold_t;

typedef enum {
    CLUSTER_LEFT_SLOT_PRIMARY = 0,
    CLUSTER_LEFT_SLOT_LOWER_LEFT,
    CLUSTER_LEFT_SLOT_LOWER_RIGHT,
} cluster_left_value_slot_t;

typedef struct {
    vehicle_data_channel_t left_value_channels[CLUSTER_LEFT_VALUE_SLOT_COUNT];
    bool right_battery_enabled;
    /* Added in schema 5; must stay at the end of the settings record. */
    vehicle_data_channel_t right_value_channels[CLUSTER_LEFT_VALUE_SLOT_COUNT];
    vehicle_data_channel_t left_gauge_channels[CLUSTER_GAUGE_SLOT_COUNT];
    vehicle_data_channel_t right_gauge_channels[CLUSTER_GAUGE_SLOT_COUNT];
    /* Added in schema 6. */
    uint8_t pressure_style; /* cluster_pressure_style_t */
    /* Added in schema 7: 0-100 tone lift so the side panels match the
     * brighter center panel. */
    uint8_t side_boost;
    /* Added in schema 8. The page each side display shows, as a
     * cluster_display_view_t (see cluster_settings_side_view_valid). */
    uint8_t left_view;
    uint8_t right_view;
    /* How long a climate or Air Ride change fills the center screen. */
    uint8_t popup_seconds;
    bool popup_climate;
    bool popup_air;
    /* Added in schema 9: the Civic EK trim (cluster_civic_trim_t). */
    uint8_t civic_trim;
    /* Added in schema 10: Civic EK with the speedo on the centre screen and
     * the tach on the left (odometer, trip and logo move with the speedo). */
    bool civic_swap;
} cluster_screen_layout_settings_t;

typedef enum {
    CLUSTER_CIVIC_TRIM_EX = 0,
    CLUSTER_CIVIC_TRIM_SI,
    CLUSTER_CIVIC_TRIM_TYPE_R,
    CLUSTER_CIVIC_TRIM_SPOON,
    CLUSTER_CIVIC_TRIM_RD1,
    CLUSTER_CIVIC_TRIM_MUGEN,
    CLUSTER_CIVIC_TRIM_COUNT,
} cluster_civic_trim_t;

#define CLUSTER_POPUP_SECONDS_MIN 2U
#define CLUSTER_POPUP_SECONDS_MAX 10U

typedef struct {
    bool speed_kph;
    bool temperature_celsius;
    bool pressure_kpa;
    bool distance_km;
} cluster_unit_settings_t;

typedef struct {
    uint8_t brightness[CLUSTER_SCREEN_COUNT];
    uint8_t theme;
    uint32_t tach_rgb;
    uint32_t caution_rgb;
    uint32_t critical_rgb;
    uint32_t offline_rgb;
} cluster_appearance_settings_t;

typedef struct {
    uint16_t vtec_rpm;
    uint16_t redline_rpm;
    bool shift_light_enabled;
    uint16_t shift_stage_rpm[CLUSTER_SHIFT_STAGE_COUNT];
    uint32_t shift_stage_rgb[CLUSTER_SHIFT_STAGE_COUNT];
    uint8_t shift_light_brightness;
    bool redline_flash;
    cluster_smoothing_t smoothing;
} cluster_engine_settings_t;

/* fuel.analog_input 0-7 is a Hondata analog input; this one is the sender
 * wired to the dash's climate node. */
#define CLUSTER_FUEL_INPUT_DASH 8U

typedef struct {
    uint8_t analog_input;
    uint16_t empty_mv;
    uint16_t full_mv;
} cluster_fuel_settings_t;

typedef struct {
    bool enabled;
    uint16_t compressor_on_psi;
    uint16_t compressor_off_psi;
    uint16_t preset_psi[CLUSTER_AIR_RIDE_PRESET_COUNT];
} cluster_air_ride_settings_t;

typedef struct {
    bool auto_record;
    cluster_log_name_t log_name;
} cluster_logging_settings_t;

/* Added in schema 11. With auto record on, a log starts at start_rpm or
 * start_kph (0 = speed never starts one) and stops once the car has idled
 * or parked for stop_seconds. */
typedef struct {
    uint16_t start_rpm;
    uint8_t start_kph;
    uint8_t stop_seconds;
} cluster_auto_record_settings_t;

/* Exhaust cutout valve, driven through its remote's radio codes. */
typedef enum {
    CLUSTER_EXHAUST_CLOSED = 0,
    CLUSTER_EXHAUST_OPEN,
    CLUSTER_EXHAUST_DYNAMIC,
    CLUSTER_EXHAUST_MODE_COUNT,
} cluster_exhaust_mode_t;

/* What the valve does when the dash starts: a mode, or the last one used. */
#define CLUSTER_EXHAUST_STARTUP_LAST CLUSTER_EXHAUST_MODE_COUNT

/* Added in schema 12. In dynamic mode the valve opens while the rules match
 * (any one, or all with match_all) and closes once they have not matched
 * for close_delay_tenths. */
typedef struct {
    bool enabled;
    uint8_t mode;         /* cluster_exhaust_mode_t, the Home buttons */
    uint8_t startup_mode; /* a mode or CLUSTER_EXHAUST_STARTUP_LAST */
    bool match_all;
    bool rpm_rule;
    bool boost_rule;
    bool throttle_rule;
    bool speed_rule;
    uint16_t rpm;
    int16_t boost_tenths_kpa;
    uint8_t throttle_percent;
    uint8_t speed_kph;
    uint8_t close_delay_tenths;
    /* The app's colours: 0 red, 1 silver. */
    uint8_t app_colors;
} cluster_exhaust_settings_t;

/* Added in schema 13. How long Air out vents (the gateway takes 1-10 s),
 * and whether it is refused while the car is moving. */
typedef struct {
    uint8_t seconds;
    bool block_moving;
} cluster_air_out_settings_t;

typedef struct {
    uint16_t schema_version;
    uint16_t revision;
    cluster_can_protocol_t can_protocol;
    cluster_unit_settings_t units;
    cluster_appearance_settings_t appearance;
    cluster_engine_settings_t engine;
    cluster_fuel_settings_t fuel;
    int16_t warning_thresholds[CLUSTER_WARNING_THRESHOLD_COUNT];
    cluster_air_ride_settings_t air_ride;
    cluster_logging_settings_t logging;
    cluster_screen_layout_settings_t screen_layout;
    cluster_auto_record_settings_t auto_record;
    cluster_exhaust_settings_t exhaust;
    cluster_air_out_settings_t air_out;
} cluster_settings_t;

void cluster_settings_set_defaults(cluster_settings_t *settings);
/* Defaults for the schema 5 display-layout fields only. */
void cluster_settings_set_layout_defaults(cluster_settings_t *settings);
/* Defaults for the schema 8 and 9 fields (side pages, pop-ups, Civic
 * trim) only. */
void cluster_settings_set_screen_defaults(cluster_settings_t *settings);
/* Side displays show speedometer, data, gauges, peaks, timer or pressure. */
bool cluster_settings_side_view_valid(uint8_t view);
/* Defaults for the schema 11 auto-record triggers only. */
void cluster_settings_set_auto_record_defaults(cluster_settings_t *settings);
/* Defaults for the schema 12 exhaust fields only. */
void cluster_settings_set_exhaust_defaults(cluster_settings_t *settings);
/* Defaults for the schema 13 Air out fields only. */
void cluster_settings_set_air_out_defaults(cluster_settings_t *settings);
bool cluster_settings_validate(cluster_settings_t *settings);

#ifdef __cplusplus
}
#endif

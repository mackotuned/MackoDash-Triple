#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CLUSTER_PROTOCOL_MAGIC 0x4D44U
#define CLUSTER_PROTOCOL_VERSION 1U
#define CLUSTER_PROTOCOL_HEADER_SIZE 14U
#define CLUSTER_PROTOCOL_MAX_PAYLOAD 256U
#define CLUSTER_PROTOCOL_MAX_FRAME_SIZE \
    (CLUSTER_PROTOCOL_HEADER_SIZE + CLUSTER_PROTOCOL_MAX_PAYLOAD)
#define CLUSTER_AIR_RIDE_PAYLOAD_VERSION 1U
#define CLUSTER_AIR_RIDE_STATE_PAYLOAD_SIZE 14U
#define CLUSTER_AIR_RIDE_COMMAND_PAYLOAD_SIZE 6U
#define CLUSTER_VEHICLE_FAST_PAYLOAD_VERSION 4U
#define CLUSTER_VEHICLE_FAST_PAYLOAD_SIZE 54U
#define CLUSTER_LEFT_SETTINGS_PAYLOAD_VERSION 9U
#define CLUSTER_LEFT_SETTINGS_PAYLOAD_SIZE 82U
#define CLUSTER_SIDE_SHIFT_STAGE_COUNT 3U
#define CLUSTER_DATA_SLOT_COUNT 3U
#define CLUSTER_GAUGE_SLOT_COUNT 6U
#define CLUSTER_KNOB_COMMAND_PAYLOAD_VERSION 1U
#define CLUSTER_KNOB_COMMAND_PAYLOAD_SIZE 8U
#define CLUSTER_DISPLAY_MODE_PAYLOAD_VERSION 1U
#define CLUSTER_DISPLAY_MODE_PAYLOAD_SIZE 4U
#define CLUSTER_LOGGING_STATUS_PAYLOAD_VERSION 1U
#define CLUSTER_LOGGING_STATUS_PAYLOAD_SIZE 12U
#define CLUSTER_OTA_OFFER_PAYLOAD_VERSION 1U
#define CLUSTER_OTA_OFFER_PAYLOAD_SIZE 6U
#define CLUSTER_CLIMATE_PAYLOAD_VERSION 1U
#define CLUSTER_CLIMATE_COMMAND_PAYLOAD_SIZE 4U
#define CLUSTER_CLIMATE_STATE_PAYLOAD_SIZE 12U
/* Reports from before the fuel sender field; they decode with no fuel. */
#define CLUSTER_CLIMATE_STATE_PAYLOAD_SIZE_V1 10U
#define CLUSTER_EXHAUST_PAYLOAD_VERSION 1U
#define CLUSTER_EXHAUST_COMMAND_PAYLOAD_SIZE 3U
#define CLUSTER_EXHAUST_STATE_PAYLOAD_SIZE 5U
#define CLUSTER_STEERING_PAYLOAD_VERSION 1U
#define CLUSTER_STEERING_COMMAND_PAYLOAD_SIZE 9U
#define CLUSTER_STEERING_STATE_PAYLOAD_SIZE 15U
#define CLUSTER_STEERING_KPH_MAX 400U

/* Climate dial positions, matching the Civic control board detents. */
#define CLUSTER_CLIMATE_FAN_MAX 4U   /* 0 off, 1-4 like the factory knob */
#define CLUSTER_CLIMATE_MODE_MAX 4U  /* face .. defrost */
#define CLUSTER_CLIMATE_TEMP_MAX 14U /* 0 full cold .. 14 full hot */

typedef enum {
    CLUSTER_MSG_HEARTBEAT = 0x01,
    CLUSTER_MSG_VEHICLE_FAST = 0x02,
    CLUSTER_MSG_VEHICLE_SLOW = 0x03,
    CLUSTER_MSG_WARNINGS = 0x04,
    CLUSTER_MSG_SETTINGS = 0x05,
    CLUSTER_MSG_AIR_RIDE_STATE = 0x06,
    CLUSTER_MSG_AIR_RIDE_COMMAND = 0x07,
    CLUSTER_MSG_KNOB_COMMAND = 0x08,
    CLUSTER_MSG_DISPLAY_MODE = 0x09,
    CLUSTER_MSG_LOGGING_STATUS = 0x0A,
    CLUSTER_MSG_CLIMATE_COMMAND = 0x0B,
    CLUSTER_MSG_CLIMATE_STATE = 0x0C,
    CLUSTER_MSG_OTA_OFFER = 0x0D,
    CLUSTER_MSG_BOOT = 0x0E, /* P4 to sides: one byte, cluster_boot_phase_t */
    CLUSTER_MSG_PAGE_ACTION = 0x0F, /* P4 to sides: one byte, cluster_page_action_t */
    CLUSTER_MSG_EXHAUST_COMMAND = 0x10, /* P4 to the climate gateway */
    CLUSTER_MSG_EXHAUST_STATE = 0x11,   /* climate gateway to the P4 */
    /* A new theme, Civic trim or layout, shown on all three screens at once
     * (see CLUSTER_LOOK_*): */
    CLUSTER_MSG_LOOK_READY = 0x12, /* side to P4: drawn the new look while dark */
    CLUSTER_MSG_LOOK_SHOW = 0x13,  /* P4 to sides: fade the new look in now */
    CLUSTER_MSG_STEERING_COMMAND = 0x14, /* P4 to the gateway: steering pump settings */
    CLUSTER_MSG_STEERING_STATE = 0x15,   /* gateway to the P4: steering pump report */
} cluster_message_type_t;

/* LOOK_READY: [display (cluster_display_target_t), revision lo, revision hi];
 * LOOK_SHOW: [revision lo, revision hi]. The revision is the settings
 * revision that changed the look, so a late message for an older change is
 * ignored. Each screen fades its backlight out, switches while dark, and
 * fades in on SHOW (or by itself after a timeout if SHOW never comes). */
#define CLUSTER_LOOK_READY_PAYLOAD_SIZE 3U
#define CLUSTER_LOOK_SHOW_PAYLOAD_SIZE 2U

/* Boards that can be updated over the air. */
typedef enum {
    CLUSTER_OTA_CENTER = 0,
    CLUSTER_OTA_LEFT,
    CLUSTER_OTA_RIGHT,
    CLUSTER_OTA_KNOB,
    CLUSTER_OTA_CLIMATE,
    CLUSTER_OTA_TARGET_COUNT,
} cluster_ota_target_t;

/* Tells a board that a new image for it is waiting on the P4. */
typedef struct {
    cluster_ota_target_t target;
    uint32_t image_size;
} cluster_ota_offer_t;

typedef enum {
    CLUSTER_KNOB_SCREEN_SET = 1,
    CLUSTER_KNOB_RECORD_SET = 2,
    CLUSTER_KNOB_AIR_SET = 3,
    CLUSTER_KNOB_HVAC_FAN_SET = 4,
    CLUSTER_KNOB_HVAC_BLEND_SET = 5,
    CLUSTER_KNOB_HVAC_MODE_SET = 6,
    CLUSTER_KNOB_LOGS_OPEN = 7,
    CLUSTER_KNOB_BRIGHTNESS_SET = 8,
    CLUSTER_KNOB_AIR_VIEW_SET = 9,
    CLUSTER_KNOB_CLIMATE_VIEW_SET = 10,
    /* value: a stop on the knob's THEMES page, cluster_knob_theme_stop_t */
    CLUSTER_KNOB_THEME_SET = 11,
    CLUSTER_KNOB_COMMAND_FIRST = CLUSTER_KNOB_SCREEN_SET,
    CLUSTER_KNOB_COMMAND_LAST = CLUSTER_KNOB_THEME_SET,
} cluster_knob_command_code_t;

/* The knob cycles every theme, each Civic EK trim a stop of its own:
 * Classic, Graphite, the trims in cluster_civic_trim_t order, Audi B6. */
#define CLUSTER_KNOB_THEME_STOP_CIVIC_EK 2
#define CLUSTER_KNOB_THEME_STOP_AUDI_B6 7
/* After Audi B6 so a knob from before it keeps the other stops' meaning. */
#define CLUSTER_KNOB_THEME_STOP_MUGEN 8
#define CLUSTER_KNOB_THEME_STOP_COUNT 9

typedef enum {
    CLUSTER_DISPLAY_LEFT = 0,
    CLUSTER_DISPLAY_CENTER = 1,
    CLUSTER_DISPLAY_RIGHT = 2,
    CLUSTER_DISPLAY_COUNT,
} cluster_display_target_t;

typedef enum {
    CLUSTER_VIEW_TACHOMETER = 0,
    CLUSTER_VIEW_SPEEDOMETER = 1,
    CLUSTER_VIEW_DATA = 2,
    CLUSTER_VIEW_AIR_RIDE = 3,
    CLUSTER_VIEW_LOGS = 4,
    CLUSTER_VIEW_CLIMATE = 5,
    CLUSTER_VIEW_GAUGES = 6,
    CLUSTER_VIEW_PEAKS = 7,
    CLUSTER_VIEW_TIMER = 8,
    CLUSTER_VIEW_PRESSURE = 9, /* side displays: always-on air pressures */
    CLUSTER_VIEW_COUNT,
} cluster_display_view_t;

typedef struct {
    cluster_display_target_t target;
    cluster_display_view_t view;
} cluster_display_mode_t;

typedef struct {
    bool available;
    bool recording;
    uint16_t session_index;
    uint32_t record_count;
    uint32_t dropped_count;
} cluster_logging_status_t;

typedef enum {
    CLUSTER_AIR_TARGET_ALL = 0,
    CLUSTER_AIR_TARGET_FRONT,
    CLUSTER_AIR_TARGET_REAR,
    CLUSTER_AIR_TARGET_FRONT_LEFT,
    CLUSTER_AIR_TARGET_FRONT_RIGHT,
    CLUSTER_AIR_TARGET_REAR_LEFT,
    CLUSTER_AIR_TARGET_REAR_RIGHT,
    CLUSTER_AIR_TARGET_COUNT,
} cluster_air_target_t;

enum {
    CLUSTER_KNOB_COMMAND_LIVE = 1U << 0,
    CLUSTER_KNOB_COMMAND_CANCEL = 1U << 1,
    CLUSTER_KNOB_COMMAND_CONFIRM = 1U << 2,
    CLUSTER_KNOB_COMMAND_FLAGS = CLUSTER_KNOB_COMMAND_LIVE |
                                 CLUSTER_KNOB_COMMAND_CANCEL |
                                 CLUSTER_KNOB_COMMAND_CONFIRM,
};

typedef struct {
    cluster_knob_command_code_t code;
    uint8_t target;
    uint8_t flags;
    int32_t value;
} cluster_knob_command_t;

typedef enum {
    CLUSTER_AIR_RIDE_COMPRESSOR_OFF = 0,
    CLUSTER_AIR_RIDE_COMPRESSOR_ON = 1,
    CLUSTER_AIR_RIDE_FRONT_LEFT_UP = 2,
    CLUSTER_AIR_RIDE_FRONT_LEFT_DOWN = 3,
    CLUSTER_AIR_RIDE_FRONT_RIGHT_UP = 4,
    CLUSTER_AIR_RIDE_FRONT_RIGHT_DOWN = 5,
    CLUSTER_AIR_RIDE_REAR_LEFT_UP = 6,
    CLUSTER_AIR_RIDE_REAR_LEFT_DOWN = 7,
    CLUSTER_AIR_RIDE_REAR_RIGHT_UP = 8,
    CLUSTER_AIR_RIDE_REAR_RIGHT_DOWN = 9,
    CLUSTER_AIR_RIDE_ALL_UP = 10,
    CLUSTER_AIR_RIDE_ALL_DOWN = 11,
    CLUSTER_AIR_RIDE_RELEASE = 12,
    CLUSTER_AIR_RIDE_FRONT_UP = 13,
    CLUSTER_AIR_RIDE_FRONT_DOWN = 14,
    CLUSTER_AIR_RIDE_REAR_UP = 15,
    CLUSTER_AIR_RIDE_REAR_DOWN = 16,
    /* Opens every bag's exhaust valve for air_out_seconds (CLUSTER_AIR_OUT_MS
     * when 0); RELEASE stops it early. */
    CLUSTER_AIR_RIDE_AIR_OUT = 17,
} cluster_air_ride_command_code_t;

#define CLUSTER_AIR_OUT_MS 8000U

typedef struct {
    bool connected;
    bool pressure_valid;
    bool compressor_valid;
    bool compressor_on;
    bool adjustment_open;
    uint8_t adjustment_target;
    uint16_t tank_psi;
    uint16_t front_left_psi;
    uint16_t front_right_psi;
    uint16_t rear_left_psi;
    uint16_t rear_right_psi;
} cluster_air_ride_state_t;

typedef struct {
    cluster_air_ride_command_code_t code;
    uint16_t compressor_on_psi;
    uint16_t compressor_off_psi;
    /* AIR_OUT only, sent in compressor_on_psi's bytes, which AIR_OUT has no
     * use for; a receiver built before this field ignores them. */
    uint8_t air_out_seconds;
} cluster_air_ride_command_t;

typedef struct {
    uint32_t sample_time_ms;
    uint16_t rpm;
    uint16_t speed_tenths_kph;
    int16_t boost_tenths_kpa;
    int16_t coolant_tenths_c;
    int16_t intake_tenths_c;
    uint16_t afr_thousandths;
    uint16_t oil_pressure_tenths_kpa;
    uint16_t fuel_pressure_tenths_kpa;
    uint16_t battery_mv;
    uint16_t throttle_tenths_percent;
    uint16_t fuel_level_tenths_percent;
    int16_t ignition_deg;
    uint16_t ethanol_tenths_percent;
    uint16_t knock_count;
    uint32_t valid_channels;
    uint32_t warning_channels;
    /* For the side displays' LCDs (Audi B6): the odometer and trip A in
     * metres, and the local time as seconds since 1970 in the phone's time
     * zone, 0 until the phone has set the clock. */
    uint32_t odometer_m;
    uint32_t trip_m;
    uint32_t local_time_s;
} cluster_vehicle_fast_t;

typedef struct {
    uint16_t revision;
    uint8_t theme;
    bool temperature_celsius;
    bool pressure_kpa;
    uint8_t brightness;
    uint8_t right_brightness;
    uint32_t caution_rgb;
    uint32_t critical_rgb;
    uint32_t offline_rgb;
    uint32_t tach_rgb;
    int16_t ect_caution;
    int16_t ect_critical;
    int16_t iat_caution;
    int16_t iat_critical;
    int16_t map_caution;
    int16_t map_critical;
    int16_t battery_caution;
    int16_t battery_critical;
    /* Data page slots and gauge grid per side display. */
    uint8_t value_channels[CLUSTER_DATA_SLOT_COUNT];
    uint8_t right_value_channels[CLUSTER_DATA_SLOT_COUNT];
    uint8_t left_gauge_channels[CLUSTER_GAUGE_SLOT_COUNT];
    uint8_t right_gauge_channels[CLUSTER_GAUGE_SLOT_COUNT];
    uint8_t pressure_style; /* cluster_pressure_style_t */
    uint8_t side_boost;     /* 0-100: tone lift on the side displays */
    uint8_t civic_trim;     /* cluster_civic_trim_t, for the Civic EK theme */
    bool civic_swap;        /* Civic EK: tach on the left, speedo on the centre */
    /* Engine: the left tach (swapped Civic EK) and the right display's VTEC
     * badge and shift light follow the same settings as the centre. */
    uint16_t vtec_rpm;
    uint16_t redline_rpm;
    bool redline_flash;
    bool shift_light_enabled;
    uint8_t shift_light_brightness;
    uint16_t shift_stage_rpm[CLUSTER_SIDE_SHIFT_STAGE_COUNT];
    uint32_t shift_stage_rgb[CLUSTER_SIDE_SHIFT_STAGE_COUNT];
} cluster_left_settings_t;

/* Synchronized start-up, driven by the P4: the sides stay dark until SHOW,
 * all three show their boot screen for five seconds, then SWEEP fades them
 * out into a gauge sweep before live data. */
#define CLUSTER_BOOT_PAYLOAD_SIZE 1U
typedef enum {
    CLUSTER_BOOT_WAIT = 0, /* the P4 is still starting: stay dark */
    CLUSTER_BOOT_SHOW = 1,
    CLUSTER_BOOT_SWEEP = 2,
} cluster_boot_phase_t;

/* What the phone's reset buttons ask the side pages to do (the screens
 * have no touch). */
#define CLUSTER_PAGE_ACTION_PAYLOAD_SIZE 1U
typedef enum {
    CLUSTER_PAGE_ACTION_RESET_PEAKS = 1,
    CLUSTER_PAGE_ACTION_RESET_TIMER = 2,
} cluster_page_action_t;

/* Layouts for the side displays' Pressure page. */
typedef enum {
    CLUSTER_PRESSURE_STYLE_QUAD = 0, /* corner arcs around the tank */
    CLUSTER_PRESSURE_STYLE_CAR = 1,  /* top-down car */
    CLUSTER_PRESSURE_STYLE_AXLE = 2, /* front and rear balance rows */
    CLUSTER_PRESSURE_STYLE_COUNT,
} cluster_pressure_style_t;

/* Target dial positions, P4 to the climate gateway display. */
typedef struct {
    uint8_t fan;
    uint8_t mode;
    uint8_t temp;
} cluster_climate_command_t;

/* Climate node report, gateway display to the P4 (relayed to the knob). */
typedef struct {
    bool connected;
    uint8_t fan;
    uint8_t mode;
    uint8_t temp;
    uint8_t target_fan;
    uint8_t target_mode;
    uint8_t target_temp;
    uint8_t moving_mask;
    uint8_t fault_flags;
    /* Fuel sender voltage the node reads, or CLUSTER_CLIMATE_FUEL_NONE. */
    uint16_t fuel_mv;
} cluster_climate_state_t;

#define CLUSTER_CLIMATE_FUEL_NONE 0xFFFFU

/* The exhaust cutout's remote has three buttons; the climate node learns
 * each one's radio code and sends it on request. */
#define CLUSTER_EXHAUST_BUTTON_COUNT 3U
typedef enum {
    CLUSTER_EXHAUST_BUTTON_CLOSE = 0, /* the remote's first slot closes it */
    CLUSTER_EXHAUST_BUTTON_OPEN,
    CLUSTER_EXHAUST_BUTTON_THIRD,
} cluster_exhaust_button_t;

typedef enum {
    CLUSTER_EXHAUST_SEND = 0,     /* transmit a learned button */
    CLUSTER_EXHAUST_LEARN,        /* listen for the remote's button */
    CLUSTER_EXHAUST_CANCEL_LEARN,
    CLUSTER_EXHAUST_FORGET,       /* erase a learned button */
    CLUSTER_EXHAUST_ACTION_COUNT,
} cluster_exhaust_action_t;

typedef struct {
    uint8_t action; /* cluster_exhaust_action_t */
    uint8_t button; /* cluster_exhaust_button_t */
} cluster_exhaust_command_t;

#define CLUSTER_EXHAUST_LEARN_NONE 0xFFU

typedef enum {
    CLUSTER_EXHAUST_LEARN_IDLE = 0,
    CLUSTER_EXHAUST_LEARN_LISTENING,
    CLUSTER_EXHAUST_LEARN_DONE,
    CLUSTER_EXHAUST_LEARN_FAILED,
} cluster_exhaust_learn_result_t;

/* Climate node's remote radio, gateway display to the P4. */
typedef struct {
    bool connected;      /* the node reports */
    bool radio_ready;    /* its CC1101 answered */
    uint8_t learned_mask; /* bit per cluster_exhaust_button_t */
    uint8_t learning;    /* button being learned or CLUSTER_EXHAUST_LEARN_NONE */
    uint8_t learn_result; /* cluster_exhaust_learn_result_t of the last learn */
} cluster_exhaust_state_t;

/* Steering pump settings, P4 to the gateway display (and on to the pump
 * node, which keeps them). Always the full set; start_now is a one-shot
 * "Start" that skips the wait for the engine. Assist is percent: 100 is the
 * most assist (lightest steering). */
typedef struct {
    bool power_on;
    bool manual;
    bool start_now;
    uint8_t manual_assist;
    uint8_t parking_assist;  /* at and below full_below_kph */
    uint8_t highway_assist;  /* at and above min_above_kph */
    uint16_t full_below_kph;
    uint16_t min_above_kph;
} cluster_steering_command_t;

typedef enum {
    CLUSTER_STEERING_WAIT_ENGINE = 0, /* held off from key-on until the engine runs */
    CLUSTER_STEERING_ENGINE_DELAY,    /* engine running, short wait before starting */
    CLUSTER_STEERING_RUNNING,
    CLUSTER_STEERING_PHASE_COUNT,
} cluster_steering_phase_t;

/* Steering pump node report, gateway display to the P4. */
typedef struct {
    bool connected;     /* the node reports */
    bool power_on;      /* wanted on (Off was not pressed) */
    bool manual;
    bool running;       /* the pump is switched on now */
    bool speed_live;    /* road speed is reaching the node */
    bool holding;       /* speed lost: holding the last assist */
    uint8_t phase;      /* cluster_steering_phase_t */
    uint8_t delay_left_s;
    uint8_t assist;     /* now, percent */
    uint8_t target;     /* where assist is heading */
    uint16_t sense_mv;  /* voltage on the controller's knob wire */
    uint8_t manual_assist;
    uint8_t parking_assist;
    uint8_t highway_assist;
    uint16_t full_below_kph;
    uint16_t min_above_kph;
} cluster_steering_state_t;

typedef enum {
    CLUSTER_PROTOCOL_OK = 0,
    CLUSTER_PROTOCOL_INVALID_ARGUMENT,
    CLUSTER_PROTOCOL_BUFFER_TOO_SMALL,
    CLUSTER_PROTOCOL_BAD_MAGIC,
    CLUSTER_PROTOCOL_BAD_VERSION,
    CLUSTER_PROTOCOL_BAD_LENGTH,
    CLUSTER_PROTOCOL_BAD_CRC,
} cluster_protocol_result_t;

typedef struct {
    cluster_message_type_t type;
    uint16_t sequence;
    uint32_t uptime_ms;
    const uint8_t *payload;
    uint16_t payload_size;
} cluster_frame_view_t;

uint16_t cluster_crc16_ccitt(const uint8_t *data, size_t size);

/* Raise or lower command for an air ride target (cluster_air_target_t). */
cluster_air_ride_command_code_t cluster_air_target_command(uint8_t target,
                                                           bool raise);

/* Round-trips a frame through encode and decode; logged at boot. */
bool cluster_protocol_self_test(void);

cluster_protocol_result_t cluster_frame_encode(
    cluster_message_type_t type,
    uint16_t sequence,
    uint32_t uptime_ms,
    const void *payload,
    uint16_t payload_size,
    uint8_t *output,
    size_t output_capacity,
    size_t *output_size);

cluster_protocol_result_t cluster_frame_decode(
    const uint8_t *frame,
    size_t frame_size,
    cluster_frame_view_t *view);

cluster_protocol_result_t cluster_air_ride_state_encode(
    const cluster_air_ride_state_t *state,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_air_ride_state_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_air_ride_state_t *state);
cluster_protocol_result_t cluster_air_ride_command_encode(
    const cluster_air_ride_command_t *command,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_air_ride_command_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_air_ride_command_t *command);
cluster_protocol_result_t cluster_vehicle_fast_encode(
    const cluster_vehicle_fast_t *vehicle,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_vehicle_fast_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_vehicle_fast_t *vehicle);
cluster_protocol_result_t cluster_left_settings_encode(
    const cluster_left_settings_t *settings,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_left_settings_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_left_settings_t *settings);
cluster_protocol_result_t cluster_knob_command_encode(
    const cluster_knob_command_t *command,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_knob_command_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_knob_command_t *command);
cluster_protocol_result_t cluster_display_mode_encode(
    const cluster_display_mode_t *mode,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_display_mode_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_display_mode_t *mode);
cluster_protocol_result_t cluster_logging_status_encode(
    const cluster_logging_status_t *status,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_logging_status_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_logging_status_t *status);
cluster_protocol_result_t cluster_ota_offer_encode(
    const cluster_ota_offer_t *offer,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_ota_offer_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_ota_offer_t *offer);
cluster_protocol_result_t cluster_climate_command_encode(
    const cluster_climate_command_t *command,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_climate_command_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_climate_command_t *command);
cluster_protocol_result_t cluster_climate_state_encode(
    const cluster_climate_state_t *state,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_climate_state_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_climate_state_t *state);
cluster_protocol_result_t cluster_exhaust_command_encode(
    const cluster_exhaust_command_t *command,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_exhaust_command_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_exhaust_command_t *command);
cluster_protocol_result_t cluster_exhaust_state_encode(
    const cluster_exhaust_state_t *state,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_exhaust_state_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_exhaust_state_t *state);
cluster_protocol_result_t cluster_steering_command_encode(
    const cluster_steering_command_t *command,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_steering_command_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_steering_command_t *command);
cluster_protocol_result_t cluster_steering_state_encode(
    const cluster_steering_state_t *state,
    uint8_t *payload,
    size_t payload_capacity);
cluster_protocol_result_t cluster_steering_state_decode(
    const uint8_t *payload,
    size_t payload_size,
    cluster_steering_state_t *state);

#ifdef __cplusplus
}
#endif

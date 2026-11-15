#include "center_link.h"
#include "exhaust_service.h"
#include "steering_service.h"

#include <inttypes.h>
#include <stdatomic.h>

#include "air_link.h"
#include "center_display.h"
#include "cluster_wireless.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "data_service.h"
#include "hondata_logger.h"
#include "odometer.h"
#include "settings_service.h"

static const char *TAG = "center_link";

/* What each display shows. The sides show the pages saved in the settings
 * (resent every second, so a restarted side catches up) and report what
 * they show; the center's entry is its own choice (tach or logs). */
static cluster_display_view_t display_views[CLUSTER_DISPLAY_COUNT] = {
    [CLUSTER_DISPLAY_LEFT] = CLUSTER_VIEW_PRESSURE,
    [CLUSTER_DISPLAY_CENTER] = CLUSTER_VIEW_TACHOMETER,
    [CLUSTER_DISPLAY_RIGHT] = CLUSTER_VIEW_DATA,
};

/* A climate or Air Ride change from the phone or knob fills the center with
 * that view for the pop-up time; the knob's Air Ride and Climate menus keep
 * it open while they are. */
static atomic_int popup_view = ATOMIC_VAR_INIT(CLUSTER_VIEW_TACHOMETER);
static atomic_int_fast64_t popup_until_us = ATOMIC_VAR_INIT(0);
static atomic_bool knob_air_view_open = ATOMIC_VAR_INIT(false);
static atomic_bool knob_climate_view_open = ATOMIC_VAR_INIT(false);

/* Synchronized start-up: the P4 holds everyone dark until both sides have
 * checked in (or BOOT_SIDE_WAIT_MS passed), shows the boot screens for
 * BOOT_SHOW_MS, then fades all three into their gauge sweep. */
#define BOOT_SIDE_WAIT_MS 8000LL
#define BOOT_SHOW_MS 5000LL
#define BOOT_SWEEP_MS 2000LL
#define BOOT_SEND_PERIOD_MS 200LL
/* A look switch waits this long at most for the sides' LOOK_READY. */
#define LOOK_WAIT_MS 4000LL
#define LOOK_SHOW_SENDS 3
#define LOOK_SHOW_PERIOD_MS 120LL
static atomic_uint_fast8_t sides_seen = ATOMIC_VAR_INIT(0U);

/* The look the sides were last sent, and the switch in progress. */
static struct {
    bool known;
    uint8_t theme;
    uint8_t trim;
    bool swap;
    bool waiting;
    uint16_t revision;
    int64_t started_us;
    int64_t sent_us;
    int sends_left;
} look;
static atomic_uint_fast8_t look_ready_mask = ATOMIC_VAR_INIT(0U);
static atomic_uint_fast16_t look_ready_revision = ATOMIC_VAR_INIT(0U);
static int boot_phase = CLUSTER_BOOT_WAIT;
static bool boot_finished;
static int64_t boot_phase_us;
static int64_t boot_sent_us;

/* Climate dial targets. Until the knob changes something, the P4 adopts the
 * targets the node reports so it never overrides the car on boot. */
static portMUX_TYPE climate_lock = portMUX_INITIALIZER_UNLOCKED;
static cluster_climate_command_t climate_target = {.fan = 0, .mode = 0,
                                                   .temp = 7};
static bool climate_target_owned;
static cluster_climate_state_t climate_reported;
static int64_t climate_reported_us;

static bool display_mode_supported(cluster_display_target_t target,
                                   cluster_display_view_t view)
{
    switch (target) {
    case CLUSTER_DISPLAY_CENTER:
        return view == CLUSTER_VIEW_TACHOMETER ||
               view == CLUSTER_VIEW_AIR_RIDE || view == CLUSTER_VIEW_CLIMATE;
    case CLUSTER_DISPLAY_LEFT:
    case CLUSTER_DISPLAY_RIGHT:
        return cluster_settings_side_view_valid((uint8_t)view);
    default:
        return false;
    }
}

/* Called from the main loop; the center only changes view on a change. */
static void update_center_view(void)
{
    static int shown = -1;
    int view = display_views[CLUSTER_DISPLAY_CENTER];
    if (atomic_load_explicit(&knob_air_view_open, memory_order_acquire)) {
        view = CLUSTER_VIEW_AIR_RIDE;
    } else if (atomic_load_explicit(&knob_climate_view_open,
                                    memory_order_acquire)) {
        view = CLUSTER_VIEW_CLIMATE;
    } else if (esp_timer_get_time() <
               atomic_load_explicit(&popup_until_us, memory_order_acquire)) {
        view = atomic_load_explicit(&popup_view, memory_order_acquire);
    }
    if (view == shown) return;
    shown = view;
    center_display_show_view((cluster_display_view_t)view);
}

/* Opens the climate or Air Ride view on the center for the pop-up time,
 * if the settings allow it. Safe from any task. */
static void center_popup(cluster_display_view_t view)
{
    cluster_settings_t settings;
    settings_service_get(&settings);
    const cluster_screen_layout_settings_t *layout = &settings.screen_layout;
    if (view == CLUSTER_VIEW_CLIMATE ? !layout->popup_climate
                                     : !layout->popup_air) {
        return;
    }
    atomic_store_explicit(&popup_view, view, memory_order_release);
    atomic_store_explicit(&popup_until_us,
                          esp_timer_get_time() +
                              (int64_t)layout->popup_seconds * 1000000LL,
                          memory_order_release);
}

static esp_err_t apply_display_mode(cluster_display_target_t target,
                                    cluster_display_view_t view)
{
    if (!display_mode_supported(target, view)) return ESP_ERR_NOT_SUPPORTED;
    if (target == CLUSTER_DISPLAY_CENTER) {
        display_views[target] = view;
        return ESP_OK;
    }

    const cluster_display_mode_t mode = {.target = target, .view = view};
    uint8_t payload[CLUSTER_DISPLAY_MODE_PAYLOAD_SIZE];
    if (cluster_display_mode_encode(&mode, payload, sizeof(payload)) !=
        CLUSTER_PROTOCOL_OK) {
        return ESP_FAIL;
    }
    return cluster_wireless_send_message(
        target == CLUSTER_DISPLAY_LEFT ? CLUSTER_WIRELESS_ROLE_LEFT
                                       : CLUSTER_WIRELESS_ROLE_RIGHT,
        CLUSTER_MSG_DISPLAY_MODE, payload, sizeof(payload));
}

/* The knob's Air Ride page keeps the Air Ride view on the center; closing
 * it always releases the valves. */
static void set_knob_air_view(bool open)
{
    if (atomic_exchange_explicit(&knob_air_view_open, open,
                                 memory_order_acq_rel) == open) {
        return;
    }
    if (!open) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(
            air_link_send_command(CLUSTER_AIR_RIDE_RELEASE));
    }
}

/* The knob's Climate menu keeps the Climate view on the center. */
static void set_knob_climate_view(bool open)
{
    atomic_store_explicit(&knob_climate_view_open, open, memory_order_release);
}

/* Phone events: Air Ride pops up on the center; resets go to the sides. */
static void dash_event(settings_dash_event_t event)
{
    if (event == SETTINGS_DASH_AIR_CHANGED) {
        center_popup(CLUSTER_VIEW_AIR_RIDE);
        return;
    }
    const uint8_t action = event == SETTINGS_DASH_RESET_PEAKS
        ? CLUSTER_PAGE_ACTION_RESET_PEAKS : CLUSTER_PAGE_ACTION_RESET_TIMER;
    ESP_ERROR_CHECK_WITHOUT_ABORT(cluster_wireless_send_message(
        CLUSTER_WIRELESS_ROLE_SIDES, CLUSTER_MSG_PAGE_ACTION, &action,
        CLUSTER_PAGE_ACTION_PAYLOAD_SIZE));
}

static esp_err_t send_climate_target(void)
{
    cluster_climate_command_t target;
    bool owned;
    taskENTER_CRITICAL(&climate_lock);
    target = climate_target;
    owned = climate_target_owned;
    taskEXIT_CRITICAL(&climate_lock);
    if (!owned) return ESP_OK;

    uint8_t payload[CLUSTER_CLIMATE_COMMAND_PAYLOAD_SIZE];
    if (cluster_climate_command_encode(&target, payload, sizeof(payload)) !=
        CLUSTER_PROTOCOL_OK) {
        return ESP_FAIL;
    }
    return cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_LEFT,
                                         CLUSTER_MSG_CLIMATE_COMMAND, payload,
                                         sizeof(payload));
}

/* Sets one dial target and forwards it; shared by the knob and the phone. */
static esp_err_t set_climate_dial(settings_climate_dial_t dial, uint32_t value)
{
    static const uint32_t maximums[] = {
        [SETTINGS_CLIMATE_FAN] = CLUSTER_CLIMATE_FAN_MAX,
        [SETTINGS_CLIMATE_TEMP] = CLUSTER_CLIMATE_TEMP_MAX,
        [SETTINGS_CLIMATE_MODE] = CLUSTER_CLIMATE_MODE_MAX,
    };
    if (value > maximums[dial]) return ESP_ERR_INVALID_ARG;
    center_popup(CLUSTER_VIEW_CLIMATE);
    taskENTER_CRITICAL(&climate_lock);
    switch (dial) {
    case SETTINGS_CLIMATE_FAN: climate_target.fan = (uint8_t)value; break;
    case SETTINGS_CLIMATE_TEMP: climate_target.temp = (uint8_t)value; break;
    default: climate_target.mode = (uint8_t)value; break;
    }
    climate_target_owned = true;
    taskEXIT_CRITICAL(&climate_lock);
    return send_climate_target();
}

/* Knob climate commands carry the dial position directly. */
static bool handle_climate_command(const cluster_knob_command_t *command)
{
    if (command->target != 0U || command->value < 0) return false;
    const settings_climate_dial_t dial =
        command->code == CLUSTER_KNOB_HVAC_FAN_SET ? SETTINGS_CLIMATE_FAN
        : command->code == CLUSTER_KNOB_HVAC_BLEND_SET ? SETTINGS_CLIMATE_TEMP
                                                       : SETTINGS_CLIMATE_MODE;
    const esp_err_t error = set_climate_dial(dial, (uint32_t)command->value);
    if (error == ESP_ERR_INVALID_ARG) return false;
    ESP_ERROR_CHECK_WITHOUT_ABORT(error);
    return true;
}

/* Node reports arrive about every 500 ms. */
static bool climate_online(cluster_climate_state_t *state)
{
    taskENTER_CRITICAL(&climate_lock);
    *state = climate_reported;
    const int64_t reported_us = climate_reported_us;
    taskEXIT_CRITICAL(&climate_lock);
    return state->connected && reported_us != 0 &&
           esp_timer_get_time() - reported_us < 2000000LL;
}

bool center_link_climate_online(void)
{
    cluster_climate_state_t state;
    return climate_online(&state);
}

static esp_err_t web_climate_command(settings_climate_dial_t dial,
                                     uint32_t value)
{
    cluster_climate_state_t state;
    if (!climate_online(&state)) return ESP_ERR_INVALID_STATE;
    const esp_err_t error = set_climate_dial(dial, value);
    return error == ESP_ERR_INVALID_ARG ? error
           : error == ESP_OK            ? ESP_OK
                                        : ESP_ERR_INVALID_STATE;
}

static void handle_climate_state(const cluster_frame_view_t *view,
                                  const uint8_t *frame, size_t frame_size)
{
    cluster_climate_state_t state;
    if (cluster_climate_state_decode(view->payload, view->payload_size,
                                     &state) != CLUSTER_PROTOCOL_OK) {
        return;
    }
    taskENTER_CRITICAL(&climate_lock);
    climate_reported = state;
    climate_reported_us = esp_timer_get_time();
    if (!climate_target_owned && state.connected) {
        climate_target = (cluster_climate_command_t){
            .fan = state.target_fan,
            .mode = state.target_mode,
            .temp = state.target_temp,
        };
    }
    taskEXIT_CRITICAL(&climate_lock);
    /* The knob shows the node's positions; relay the report unchanged. */
    ESP_ERROR_CHECK_WITHOUT_ABORT(cluster_wireless_send(
        CLUSTER_WIRELESS_ROLE_KNOB, frame, frame_size));
}

static esp_err_t send_logging_status(void)
{
    hondata_logger_status_t logger;
    hondata_logger_get_status(&logger);
    const cluster_logging_status_t status = {
        .available = logger.mounted,
        .recording = logger.recording,
        .session_index = logger.session_index,
        .record_count = logger.record_count,
        .dropped_count = logger.dropped_count,
    };
    uint8_t payload[CLUSTER_LOGGING_STATUS_PAYLOAD_SIZE];
    if (cluster_logging_status_encode(&status, payload, sizeof(payload)) !=
        CLUSTER_PROTOCOL_OK) {
        return ESP_FAIL;
    }
    return cluster_wireless_send_message(CLUSTER_WIRELESS_ROLE_KNOB,
                                         CLUSTER_MSG_LOGGING_STATUS, payload,
                                         sizeof(payload));
}

/* Live air adjustments move the car toward the knob value, one burst per
 * command; confirm or cancel releases the valves. */
static void handle_air_adjustment(const cluster_knob_command_t *command)
{
    set_knob_air_view(true);
    air_link_set_target(command->target);
    if ((command->flags & (CLUSTER_KNOB_COMMAND_CANCEL |
                           CLUSTER_KNOB_COMMAND_CONFIRM)) != 0U) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(
            air_link_send_command(CLUSTER_AIR_RIDE_RELEASE));
        return;
    }
    if ((command->flags & CLUSTER_KNOB_COMMAND_LIVE) == 0U) return;

    air_link_state_t air;
    air_link_get(&air);
    if (!air.connected || !air.pressure_valid) return;
    const uint16_t current = air_link_target_pressure(&air, command->target);
    if (command->value >= 0 && command->value <= 200 &&
        command->value != current) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(air_link_send_command(
            cluster_air_target_command(command->target,
                                    command->value > current)));
    } else {
        ESP_ERROR_CHECK_WITHOUT_ABORT(
            air_link_send_command(CLUSTER_AIR_RIDE_RELEASE));
    }
}

static void handle_knob_command(const cluster_frame_view_t *view)
{
    cluster_knob_command_t command;
    if (cluster_knob_command_decode(view->payload, view->payload_size,
                                    &command) != CLUSTER_PROTOCOL_OK) {
        return;
    }
    const bool confirmed = (command.flags & CLUSTER_KNOB_COMMAND_CONFIRM) != 0U;
    const bool boolean_value = command.value == 0 || command.value == 1;

    switch (command.code) {
    case CLUSTER_KNOB_BRIGHTNESS_SET:
        if (command.target == 0U && command.value >= 5 &&
            command.value <= 100) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(settings_service_set_all_brightness(
                (uint8_t)command.value, confirmed));
            return;
        }
        break;
    case CLUSTER_KNOB_RECORD_SET:
        if (command.target == 0U && confirmed && boolean_value) {
            ESP_ERROR_CHECK_WITHOUT_ABORT(data_service_record(command.value != 0));
            ESP_ERROR_CHECK_WITHOUT_ABORT(send_logging_status());
            return;
        }
        break;
    case CLUSTER_KNOB_SCREEN_SET:
        if (command.target < CLUSTER_DISPLAY_COUNT && command.value >= 0 &&
            command.value < CLUSTER_VIEW_COUNT && confirmed) {
            const cluster_display_target_t target =
                (cluster_display_target_t)command.target;
            /* Side pages are saved, so the phone shows the knob's choice. */
            const esp_err_t error = target == CLUSTER_DISPLAY_CENTER
                ? apply_display_mode(target,
                                     (cluster_display_view_t)command.value)
                : settings_service_set_side_view(target,
                                                 (uint8_t)command.value);
            if (error != ESP_OK) {
                ESP_LOGW(TAG, "View %" PRId32 " is unavailable on display %u",
                         command.value, (unsigned)command.target);
            }
            return;
        }
        break;
    case CLUSTER_KNOB_THEME_SET:
        if (command.target == 0U && command.value >= 0 &&
            command.value < CLUSTER_KNOB_THEME_STOP_COUNT) {
            const int stop = (int)command.value;
            const bool mugen = stop == CLUSTER_KNOB_THEME_STOP_MUGEN;
            const bool civic = mugen || (stop >= CLUSTER_KNOB_THEME_STOP_CIVIC_EK &&
                                         stop < CLUSTER_KNOB_THEME_STOP_AUDI_B6);
            ESP_ERROR_CHECK_WITHOUT_ABORT(settings_service_set_theme(
                stop == CLUSTER_KNOB_THEME_STOP_AUDI_B6 ? CLUSTER_THEME_AUDI_B6
                : civic ? CLUSTER_THEME_CIVIC_EK : (uint8_t)stop,
                mugen ? (uint8_t)CLUSTER_CIVIC_TRIM_MUGEN
                : civic ? (uint8_t)(stop - CLUSTER_KNOB_THEME_STOP_CIVIC_EK) : 0U,
                confirmed));
            return;
        }
        break;
    case CLUSTER_KNOB_AIR_VIEW_SET:
        if (command.target == 0U && confirmed && boolean_value) {
            set_knob_air_view(command.value != 0);
            return;
        }
        break;
    case CLUSTER_KNOB_CLIMATE_VIEW_SET:
        if (command.target == 0U && confirmed && boolean_value) {
            set_knob_climate_view(command.value != 0);
            return;
        }
        break;
    case CLUSTER_KNOB_HVAC_FAN_SET:
    case CLUSTER_KNOB_HVAC_BLEND_SET:
    case CLUSTER_KNOB_HVAC_MODE_SET:
        if (handle_climate_command(&command)) return;
        break;
    case CLUSTER_KNOB_AIR_SET:
        if (command.target < CLUSTER_AIR_TARGET_COUNT) {
            handle_air_adjustment(&command);
            return;
        }
        break;
    default:
        break;
    }
    if ((command.flags & CLUSTER_KNOB_COMMAND_LIVE) == 0U) {
        ESP_LOGW(TAG, "Knob command %u is not supported by this backend",
                 (unsigned)command.code);
    }
}

static void receive_task(void *argument)
{
    (void)argument;
    uint8_t frame[CLUSTER_PROTOCOL_MAX_FRAME_SIZE];
    for (;;) {
        size_t frame_size = 0U;
        cluster_frame_view_t view;
        if (cluster_wireless_receive_message(frame, sizeof(frame), &frame_size,
                                             &view, pdMS_TO_TICKS(100)) !=
            ESP_OK) {
            continue;
        }
        if (view.type == CLUSTER_MSG_KNOB_COMMAND) {
            handle_knob_command(&view);
        } else if (view.type == CLUSTER_MSG_CLIMATE_STATE) {
            handle_climate_state(&view, frame, frame_size);
        } else if (view.type == CLUSTER_MSG_STEERING_STATE) {
            cluster_steering_state_t steering;
            if (cluster_steering_state_decode(view.payload, view.payload_size,
                                              &steering) == CLUSTER_PROTOCOL_OK) {
                steering_service_store_state(&steering);
            }
        } else if (view.type == CLUSTER_MSG_EXHAUST_STATE) {
            cluster_exhaust_state_t exhaust;
            if (cluster_exhaust_state_decode(view.payload, view.payload_size,
                                             &exhaust) == CLUSTER_PROTOCOL_OK) {
                exhaust_service_store_state(&exhaust);
            }
        } else if (view.type == CLUSTER_MSG_AIR_RIDE_STATE) {
            cluster_air_ride_state_t state;
            if (cluster_air_ride_state_decode(view.payload, view.payload_size,
                                              &state) != CLUSTER_PROTOCOL_OK) {
                continue;
            }
            air_link_store(&state);
            settings_service_stream_now();
            /* The knob and the left display show live pressures; relay the
             * report unchanged. */
            ESP_ERROR_CHECK_WITHOUT_ABORT(cluster_wireless_send(
                CLUSTER_WIRELESS_ROLE_KNOB | CLUSTER_WIRELESS_ROLE_LEFT, frame,
                frame_size));
        } else if (view.type == CLUSTER_MSG_LOOK_READY &&
                   view.payload_size == CLUSTER_LOOK_READY_PAYLOAD_SIZE) {
            const uint8_t display = view.payload[0];
            const uint16_t revision = (uint16_t)(view.payload[1] | (view.payload[2] << 8));
            if ((display == CLUSTER_DISPLAY_LEFT || display == CLUSTER_DISPLAY_RIGHT) &&
                revision == atomic_load_explicit(&look_ready_revision, memory_order_acquire)) {
                atomic_fetch_or_explicit(&look_ready_mask, 1U << display, memory_order_acq_rel);
            }
            atomic_fetch_or_explicit(&sides_seen, 1U << display, memory_order_acq_rel);
        } else if (view.type == CLUSTER_MSG_DISPLAY_MODE) {
            /* A side display reports its page (on connect or our request). */
            cluster_display_mode_t mode;
            if (cluster_display_mode_decode(view.payload, view.payload_size,
                                            &mode) == CLUSTER_PROTOCOL_OK &&
                (mode.target == CLUSTER_DISPLAY_LEFT ||
                 mode.target == CLUSTER_DISPLAY_RIGHT)) {
                display_views[mode.target] = mode.view;
                atomic_fetch_or_explicit(&sides_seen, 1U << mode.target,
                                         memory_order_acq_rel);
            }
        }
    }
}

/*
 * Theme, trim or layout changed: send the sides their settings now rather
 * than with the next status, then show the new look on all three screens
 * together once every side seen since boot has it ready (or LOOK_WAIT_MS).
 */
static esp_err_t send_display_settings(void);

static void look_tick(int64_t now)
{
    cluster_settings_t settings;
    settings_service_get(&settings);
    const bool changed = settings.appearance.theme != look.theme ||
                         settings.screen_layout.civic_trim != look.trim ||
                         settings.screen_layout.civic_swap != look.swap;
    if (!look.known || changed) {
        const bool first = !look.known;
        look.known = true;
        look.theme = settings.appearance.theme;
        look.trim = settings.screen_layout.civic_trim;
        look.swap = settings.screen_layout.civic_swap;
        if (!first && boot_finished) {
            look.waiting = true;
            look.revision = settings.revision;
            look.started_us = now;
            atomic_store_explicit(&look_ready_revision, settings.revision, memory_order_release);
            atomic_store_explicit(&look_ready_mask, 0U, memory_order_release);
            ESP_ERROR_CHECK_WITHOUT_ABORT(send_display_settings());
        }
    }
    if (look.waiting) {
        const uint8_t wanted = atomic_load_explicit(&sides_seen, memory_order_acquire) &
                               ((1U << CLUSTER_DISPLAY_LEFT) | (1U << CLUSTER_DISPLAY_RIGHT));
        const bool sides_ready =
            (atomic_load_explicit(&look_ready_mask, memory_order_acquire) & wanted) == wanted;
        if (!center_display_look_busy() &&
            (sides_ready || now - look.started_us >= LOOK_WAIT_MS * 1000LL)) {
            look.waiting = false;
            look.sends_left = LOOK_SHOW_SENDS;
            look.sent_us = 0;
            center_display_look_show();
        }
    }
    /* Repeated a few times: broadcasts can be lost; the sides act once. */
    if (look.sends_left > 0 && now - look.sent_us >= LOOK_SHOW_PERIOD_MS * 1000LL) {
        look.sent_us = now;
        look.sends_left--;
        const uint8_t payload[CLUSTER_LOOK_SHOW_PAYLOAD_SIZE] = {
            (uint8_t)look.revision, (uint8_t)(look.revision >> 8)};
        ESP_ERROR_CHECK_WITHOUT_ABORT(cluster_wireless_send_message(
            CLUSTER_WIRELESS_ROLE_SIDES, CLUSTER_MSG_LOOK_SHOW, payload, sizeof(payload)));
    }
}

void center_link_boot_tick(void)
{
    update_center_view();
    look_tick(esp_timer_get_time());
    if (boot_finished) return;
    const int64_t now = esp_timer_get_time();
    if (boot_phase_us == 0) boot_phase_us = now;
    const int64_t elapsed_ms = (now - boot_phase_us) / 1000;
    const uint8_t both = (1U << CLUSTER_DISPLAY_LEFT) |
                         (1U << CLUSTER_DISPLAY_RIGHT);
    if (boot_phase == CLUSTER_BOOT_WAIT && center_display_first_frame() &&
        ((atomic_load_explicit(&sides_seen, memory_order_acquire) & both) ==
             both ||
         elapsed_ms >= BOOT_SIDE_WAIT_MS)) {
        boot_phase = CLUSTER_BOOT_SHOW;
        boot_phase_us = now;
        boot_sent_us = 0;
        center_display_boot(CLUSTER_BOOT_SHOW);
    } else if (boot_phase == CLUSTER_BOOT_SHOW && elapsed_ms >= BOOT_SHOW_MS) {
        boot_phase = CLUSTER_BOOT_SWEEP;
        boot_phase_us = now;
        boot_sent_us = 0;
        center_display_boot(CLUSTER_BOOT_SWEEP);
    } else if (boot_phase == CLUSTER_BOOT_SWEEP &&
               elapsed_ms >= BOOT_SWEEP_MS) {
        boot_finished = true;
        return;
    }
    /* Repeated: broadcasts can be lost, and the sides act idempotently. */
    if (cluster_wireless_ready() &&
        now - boot_sent_us >= BOOT_SEND_PERIOD_MS * 1000LL) {
        boot_sent_us = now;
        const uint8_t payload = (uint8_t)boot_phase;
        ESP_ERROR_CHECK_WITHOUT_ABORT(cluster_wireless_send_message(
            CLUSTER_WIRELESS_ROLE_SIDES, CLUSTER_MSG_BOOT, &payload,
            CLUSTER_BOOT_PAYLOAD_SIZE));
    }
}

bool center_link_get_fuel_mv(uint16_t *mv)
{
    cluster_climate_state_t state;
    if (!climate_online(&state) || state.fuel_mv == CLUSTER_CLIMATE_FUEL_NONE) {
        return false;
    }
    *mv = state.fuel_mv;
    return true;
}

bool center_link_get_climate(cluster_climate_command_t *target)
{
    cluster_climate_state_t state;
    const bool online = climate_online(&state);
    taskENTER_CRITICAL(&climate_lock);
    *target = climate_target;
    taskEXIT_CRITICAL(&climate_lock);
    return online;
}

void center_link_start(void)
{
    settings_service_set_climate_handlers(climate_online, web_climate_command);
    settings_service_set_dash_handler(dash_event);
    if (xTaskCreate(receive_task, "cluster_rx", 4096, NULL, 5, NULL) !=
        pdPASS) {
        ESP_LOGE(TAG, "Failed to create cluster receive task");
        abort();
    }
}

void center_link_send_vehicle(const cluster_vehicle_fast_t *vehicle)
{
    if (!cluster_wireless_ready()) return;
    /* The side LCDs (Audi B6) show the odometer, trip and clock. */
    cluster_vehicle_fast_t frame = *vehicle;
    frame.odometer_m = (uint32_t)odometer_get_meters();
    frame.trip_m = (uint32_t)odometer_get_trip_a_meters();
    frame.local_time_s = data_service_local_time_s();
    uint8_t payload[CLUSTER_VEHICLE_FAST_PAYLOAD_SIZE];
    ESP_ERROR_CHECK(cluster_vehicle_fast_encode(&frame, payload,
                                                sizeof(payload)));
    ESP_ERROR_CHECK_WITHOUT_ABORT(cluster_wireless_send_message(
        CLUSTER_WIRELESS_ROLE_SIDES, CLUSTER_MSG_VEHICLE_FAST, payload,
        sizeof(payload)));
}

static esp_err_t send_display_settings(void)
{
    cluster_settings_t settings;
    settings_service_get(&settings);
    const int16_t *thresholds = settings.warning_thresholds;
    cluster_left_settings_t display_settings = {
        .revision = settings.revision,
        .theme = settings.appearance.theme,
        .temperature_celsius = settings.units.temperature_celsius,
        .pressure_kpa = settings.units.pressure_kpa,
        .brightness = settings.appearance.brightness[CLUSTER_SCREEN_LEFT],
        .right_brightness = settings.appearance.brightness[CLUSTER_SCREEN_RIGHT],
        .caution_rgb = settings.appearance.caution_rgb,
        .critical_rgb = settings.appearance.critical_rgb,
        .offline_rgb = settings.appearance.offline_rgb,
        .tach_rgb = settings.appearance.tach_rgb,
        .ect_caution = thresholds[CLUSTER_THRESHOLD_ECT_CAUTION],
        .ect_critical = thresholds[CLUSTER_THRESHOLD_ECT_CRITICAL],
        .iat_caution = thresholds[CLUSTER_THRESHOLD_IAT_CAUTION],
        .iat_critical = thresholds[CLUSTER_THRESHOLD_IAT_CRITICAL],
        .map_caution = thresholds[CLUSTER_THRESHOLD_MAP_CAUTION],
        .map_critical = thresholds[CLUSTER_THRESHOLD_MAP_CRITICAL],
        .battery_caution = thresholds[CLUSTER_THRESHOLD_BATTERY_CAUTION],
        .battery_critical = thresholds[CLUSTER_THRESHOLD_BATTERY_CRITICAL],
    };
    const cluster_screen_layout_settings_t *layout = &settings.screen_layout;
    for (size_t slot = 0; slot < CLUSTER_DATA_SLOT_COUNT; ++slot) {
        display_settings.value_channels[slot] =
            (uint8_t)layout->left_value_channels[slot];
        display_settings.right_value_channels[slot] =
            (uint8_t)layout->right_value_channels[slot];
    }
    for (size_t slot = 0; slot < CLUSTER_GAUGE_SLOT_COUNT; ++slot) {
        display_settings.left_gauge_channels[slot] =
            (uint8_t)layout->left_gauge_channels[slot];
        display_settings.right_gauge_channels[slot] =
            (uint8_t)layout->right_gauge_channels[slot];
    }
    display_settings.pressure_style = layout->pressure_style;
    display_settings.side_boost = layout->side_boost;
    display_settings.civic_trim = layout->civic_trim;
    display_settings.civic_swap = layout->civic_swap;
    display_settings.vtec_rpm = settings.engine.vtec_rpm;
    display_settings.redline_rpm = settings.engine.redline_rpm;
    display_settings.redline_flash = settings.engine.redline_flash;
    display_settings.shift_light_enabled = settings.engine.shift_light_enabled;
    display_settings.shift_light_brightness = settings.engine.shift_light_brightness;
    for (size_t stage = 0; stage < CLUSTER_SIDE_SHIFT_STAGE_COUNT; ++stage) {
        display_settings.shift_stage_rpm[stage] = settings.engine.shift_stage_rpm[stage];
        display_settings.shift_stage_rgb[stage] = settings.engine.shift_stage_rgb[stage];
    }
    uint8_t payload[CLUSTER_LEFT_SETTINGS_PAYLOAD_SIZE];
    ESP_ERROR_CHECK(cluster_left_settings_encode(&display_settings, payload,
                                                 sizeof(payload)));
    return cluster_wireless_send_message(
        CLUSTER_WIRELESS_ROLE_SIDES | CLUSTER_WIRELESS_ROLE_KNOB,
        CLUSTER_MSG_SETTINGS, payload, sizeof(payload));
}

void center_link_send_status(void)
{
    if (!cluster_wireless_ready()) return;
    ESP_ERROR_CHECK_WITHOUT_ABORT(cluster_wireless_send_message(
        CLUSTER_WIRELESS_ROLE_SIDES | CLUSTER_WIRELESS_ROLE_KNOB,
        CLUSTER_MSG_HEARTBEAT, NULL, 0U));
    ESP_ERROR_CHECK_WITHOUT_ABORT(send_logging_status());
    ESP_ERROR_CHECK_WITHOUT_ABORT(send_display_settings());
    /* The saved side pages; a side already showing its page ignores this. */
    cluster_settings_t settings;
    settings_service_get(&settings);
    ESP_ERROR_CHECK_WITHOUT_ABORT(apply_display_mode(
        CLUSTER_DISPLAY_LEFT,
        (cluster_display_view_t)settings.screen_layout.left_view));
    ESP_ERROR_CHECK_WITHOUT_ABORT(apply_display_mode(
        CLUSTER_DISPLAY_RIGHT,
        (cluster_display_view_t)settings.screen_layout.right_view));
    /* Resending keeps the node's link-timeout flag clear and restores the
     * targets if the node rebooted. */
    ESP_ERROR_CHECK_WITHOUT_ABORT(send_climate_target());
}

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "side_pages_internal.h"

#define COMMAND_REPEAT_MS 150U
/* Raise/lower start only after a short steady hold, so a swipe across the
 * page never moves the car. */
#define MOVE_HOLD_MS 200U
#define MOVE_SLOP_PX 16
#define AIR_OUT_HOLD_MS 2000U

/* Target buttons in cluster_air_target_t order. */
static const struct {
    const char *text;
    int16_t x, y, width, height, radius;
} target_layout[CLUSTER_AIR_TARGET_COUNT] = {
    [CLUSTER_AIR_TARGET_ALL] = {"ALL", 70, 86, 108, 54, 27},
    [CLUSTER_AIR_TARGET_FRONT] = {"FRONT", 186, 86, 108, 54, 27},
    [CLUSTER_AIR_TARGET_REAR] = {"REAR", 302, 86, 108, 54, 27},
    [CLUSTER_AIR_TARGET_FRONT_LEFT] = {"FL", 116, 154, 119, 50, 14},
    [CLUSTER_AIR_TARGET_FRONT_RIGHT] = {"FR", 245, 154, 119, 50, 14},
    [CLUSTER_AIR_TARGET_REAR_LEFT] = {"RL", 116, 214, 119, 50, 14},
    [CLUSTER_AIR_TARGET_REAR_RIGHT] = {"RR", 245, 214, 119, 50, 14},
};

static const side_air_backend_t *backend;
static const side_palette_t *palette;
static lv_obj_t *air_screen;
static lv_obj_t *title_label;
static lv_obj_t *status_label;
static lv_obj_t *target_buttons[CLUSTER_AIR_TARGET_COUNT];
static lv_obj_t *lower_button;
static lv_obj_t *raise_button;
static lv_obj_t *compressor_button;
static lv_obj_t *air_out_button;
static lv_timer_t *repeat_timer;
static lv_timer_t *move_hold_timer;
static lv_timer_t *air_out_timer;

static cluster_air_ride_command_code_t active_command = CLUSTER_AIR_RIDE_RELEASE;
static bool command_active;
static bool move_pending_raise;
static lv_point_t move_pressed_at;
static bool air_out_holding;
static bool compressor_on;
static bool compressor_valid;

/* What is drawn, so the 100 ms refresh only restyles on change. */
static size_t shown_target = SIZE_MAX;
static int shown_armed = -1;

static atomic_bool adjustment_open = ATOMIC_VAR_INIT(false);
static atomic_uint_fast8_t adjustment_target =
    ATOMIC_VAR_INIT(CLUSTER_AIR_TARGET_ALL);

static size_t current_target(void)
{
    const size_t target = (size_t)atomic_load_explicit(&adjustment_target,
                                                       memory_order_acquire);
    return target < CLUSTER_AIR_TARGET_COUNT ? target : CLUSTER_AIR_TARGET_ALL;
}

bool side_pages_air_controls_armed(void)
{
    if (!backend || !side_pages_center_online()) return false;
    side_air_state_t state;
    backend->get_state(&state);
    return state.connected;
}

void side_pages_get_air_adjustment(bool *open, uint8_t *target)
{
    *open = atomic_load_explicit(&adjustment_open, memory_order_acquire);
    *target = (uint8_t)current_target();
}

void side_pages_remote_air_adjustment(bool active, uint8_t target)
{
    /* The knob's live adjustments retarget the controller's selection. */
    if (active && target < CLUSTER_AIR_TARGET_COUNT) {
        atomic_store_explicit(&adjustment_target, target, memory_order_release);
    }
}

/* ---- Commands ------------------------------------------------------------ */

static void stop_command(void)
{
    lv_timer_pause(repeat_timer);
    lv_timer_pause(move_hold_timer);
    if (command_active) {
        command_active = false;
        backend->command(CLUSTER_AIR_RIDE_RELEASE);
    }
}

static void start_command(cluster_air_ride_command_code_t command)
{
    active_command = command;
    command_active = true;
    backend->command(active_command);
    lv_timer_resume(repeat_timer);
    lv_timer_reset(repeat_timer);
}

static void command_repeat(lv_timer_t *timer)
{
    (void)timer;
    if (!command_active || !side_pages_air_controls_armed()) {
        stop_command();
        return;
    }
    backend->command(active_command);
}

/* ---- Look ---------------------------------------------------------------- */

static void restyle(bool armed)
{
    const size_t selected = current_target();
    for (size_t index = 0; index < CLUSTER_AIR_TARGET_COUNT; ++index) {
        const bool on = index == selected;
        side_button_style(target_buttons[index],
                          on ? palette->accent : palette->panel,
                          on ? palette->accent : palette->border,
                          on ? palette->on_accent : palette->text);
    }
    side_button_style(lower_button, palette->panel, palette->border,
                      palette->text);
    side_button_style(raise_button, palette->panel, palette->accent,
                      palette->accent);
    side_button_style(compressor_button, palette->background,
                      compressor_on ? palette->accent : palette->border,
                      compressor_on ? palette->accent : palette->dim);
    side_button_style(air_out_button, palette->background, palette->warn,
                      palette->warn);
    /* Disarmed controls stay visible but dimmed. */
    const lv_opa_t opa = armed ? LV_OPA_COVER : LV_OPA_40;
    lv_obj_set_style_opa(lower_button, opa, LV_PART_MAIN);
    lv_obj_set_style_opa(raise_button, opa, LV_PART_MAIN);
    lv_obj_set_style_opa(compressor_button, opa, LV_PART_MAIN);
    lv_obj_set_style_opa(air_out_button, opa, LV_PART_MAIN);
    lv_obj_set_style_bg_color(air_screen, lv_color_hex(palette->background),
                              LV_PART_MAIN);
    lv_obj_set_style_text_color(title_label, lv_color_hex(palette->dim),
                                LV_PART_MAIN);
    lv_obj_set_style_text_color(status_label, lv_color_hex(palette->warn),
                                LV_PART_MAIN);
    shown_target = selected;
    shown_armed = armed;
}

/* ---- Touch --------------------------------------------------------------- */

static void target_event(lv_event_t *event)
{
    if (!side_touch_was_tap(event)) return;
    const size_t target = (size_t)(uintptr_t)lv_event_get_user_data(event);
    stop_command();
    atomic_store_explicit(&adjustment_target, (uint8_t)target,
                          memory_order_release);
    restyle(side_pages_air_controls_armed());
}

static void move_hold_complete(lv_timer_t *timer)
{
    (void)timer;
    lv_timer_pause(move_hold_timer);
    lv_indev_t *indev = lv_indev_active();
    lv_point_t now;
    if (!indev) indev = lv_indev_get_next(NULL);
    if (!indev || lv_indev_get_state(indev) != LV_INDEV_STATE_PRESSED ||
        lv_indev_get_gesture_dir(indev) != LV_DIR_NONE ||
        !side_pages_air_controls_armed()) {
        return;
    }
    lv_indev_get_point(indev, &now);
    if (abs(now.x - move_pressed_at.x) > MOVE_SLOP_PX ||
        abs(now.y - move_pressed_at.y) > MOVE_SLOP_PX) {
        return;
    }
    start_command(cluster_air_target_command((uint8_t)current_target(),
                                             move_pending_raise));
}

static void move_event(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        lv_indev_get_point(lv_indev_active(), &move_pressed_at);
        move_pending_raise = (bool)(uintptr_t)lv_event_get_user_data(event);
        lv_timer_reset(move_hold_timer);
        lv_timer_resume(move_hold_timer);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        stop_command();
    }
}

static void air_out_complete(lv_timer_t *timer)
{
    (void)timer;
    lv_timer_pause(air_out_timer);
    if (!air_out_holding || !side_pages_air_controls_armed()) return;
    start_command(cluster_air_target_command((uint8_t)current_target(), false));
}

static void air_out_event(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        air_out_holding = true;
        lv_timer_reset(air_out_timer);
        lv_timer_resume(air_out_timer);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        air_out_holding = false;
        lv_timer_pause(air_out_timer);
        stop_command();
    }
}

static void compressor_event(lv_event_t *event)
{
    if (!side_touch_was_tap(event) || !compressor_valid ||
        !side_pages_air_controls_armed() || !backend->set_compressor) {
        return;
    }
    backend->set_compressor(!compressor_on);
}

/* ---- Page ---------------------------------------------------------------- */

static void air_page_update(lv_timer_t *timer)
{
    (void)timer;
    if (lv_screen_active() != air_screen) return;

    side_air_state_t state;
    backend->get_state(&state);
    const bool online = side_pages_center_online();
    const bool armed = online && state.connected;
    if (command_active && !armed) stop_command();

    const char *status = !online ? "P4 OFFLINE"
                         : !state.connected ? "AIR OFFLINE" : "";
    side_pages_label_set_text(status_label, status);

    const bool comp_valid = state.connected && state.compressor_valid;
    const bool comp_on = comp_valid && state.compressor_on;
    const bool comp_changed = comp_valid != compressor_valid ||
                              comp_on != compressor_on;
    compressor_valid = comp_valid;
    compressor_on = comp_on;
    side_pages_label_set_text(side_button_label(compressor_button),
                              !comp_valid ? "COMP --"
                              : comp_on   ? "COMP ON" : "COMP OFF");
    if (comp_changed || shown_target != current_target() ||
        shown_armed != (int)armed) {
        restyle(armed);
    }
}

void air_page_create(lv_obj_t *screen, const side_air_backend_t *air_backend)
{
    backend = air_backend;
    air_screen = screen;
    palette = side_palette(false);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    title_label = side_pages_label_create(screen, "AIR RIDE",
                                          &lv_font_montserrat_14, palette->dim);
    lv_obj_align(title_label, LV_ALIGN_TOP_MID, 0, 52);
    status_label = side_pages_label_create(screen, "", &lv_font_montserrat_14,
                                           palette->warn);
    lv_obj_align(status_label, LV_ALIGN_TOP_MID, 0, 28);

    for (size_t index = 0; index < CLUSTER_AIR_TARGET_COUNT; ++index) {
        lv_obj_t *button = side_button_create(
            screen, target_layout[index].x, target_layout[index].y,
            target_layout[index].width, target_layout[index].height,
            target_layout[index].radius, target_layout[index].text,
            &lv_font_montserrat_14);
        target_buttons[index] = button;
        lv_obj_add_event_cb(button, target_event, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)index);
    }

    lower_button = side_button_create(screen, 66, 282, 168, 88, 22,
                                      LV_SYMBOL_DOWN "  LOWER",
                                      &lv_font_montserrat_24);
    raise_button = side_button_create(screen, 246, 282, 168, 88, 22,
                                      LV_SYMBOL_UP "  RAISE",
                                      &lv_font_montserrat_24);
    lv_obj_add_event_cb(lower_button, move_event, LV_EVENT_ALL,
                        (void *)(uintptr_t)false);
    lv_obj_add_event_cb(raise_button, move_event, LV_EVENT_ALL,
                        (void *)(uintptr_t)true);

    compressor_button = side_button_create(screen, 112, 386, 123, 44, 22,
                                           "COMP --", &lv_font_montserrat_14);
    lv_obj_add_event_cb(compressor_button, compressor_event, LV_EVENT_CLICKED,
                        NULL);
    air_out_button = side_button_create(screen, 245, 386, 123, 44, 22,
                                        "AIR OUT", &lv_font_montserrat_14);
    lv_obj_add_event_cb(air_out_button, air_out_event, LV_EVENT_ALL, NULL);

    repeat_timer = lv_timer_create(command_repeat, COMMAND_REPEAT_MS, NULL);
    lv_timer_pause(repeat_timer);
    move_hold_timer = lv_timer_create(move_hold_complete, MOVE_HOLD_MS, NULL);
    lv_timer_pause(move_hold_timer);
    air_out_timer = lv_timer_create(air_out_complete, AIR_OUT_HOLD_MS, NULL);
    lv_timer_pause(air_out_timer);

    restyle(false);
    lv_timer_create(air_page_update, 100, NULL);
}

void air_page_set_graphite(bool graphite)
{
    palette = side_palette(graphite);
    restyle(side_pages_air_controls_armed());
}

void air_page_enter(void)
{
    atomic_store_explicit(&adjustment_open, true, memory_order_release);
}

void air_page_leave(void)
{
    air_out_holding = false;
    lv_timer_pause(air_out_timer);
    stop_command();
    atomic_store_explicit(&adjustment_open, false, memory_order_release);
}

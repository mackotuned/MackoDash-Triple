#include <stdio.h>

#include "esp_timer.h"
#include "side_pages_internal.h"

#define TEMP_SEGMENTS (CLUSTER_CLIMATE_TEMP_MAX + 1U)
#define FAN_SEGMENTS CLUSTER_CLIMATE_FAN_MAX
#define MODE_COUNT (CLUSTER_CLIMATE_MODE_MAX + 1U)
/* After a tap the shown value is ours until the P4 has caught up. */
#define LOCAL_HOLD_US 1500000LL

static const char *const mode_short[MODE_COUNT] = {
    "FACE", "BI", "FEET", "F/D", "DEF",
};
static const char *const mode_names[MODE_COUNT] = {
    "FACE", "BI-LEVEL", "FEET", "FEET / DEFROST", "DEFROST",
};

typedef enum { DIAL_TEMP, DIAL_FAN, DIAL_COUNT } dial_t;

static const side_climate_backend_t *backend;
static const side_palette_t *palette;
static bool graphite_theme;
static lv_obj_t *climate_screen;
static lv_obj_t *title_label;
static lv_obj_t *status_label;
static lv_obj_t *mode_label;
static lv_obj_t *dial_names[DIAL_COUNT];
static lv_obj_t *minus_buttons[DIAL_COUNT];
static lv_obj_t *plus_buttons[DIAL_COUNT];
static lv_obj_t *temp_segments[TEMP_SEGMENTS];
static lv_obj_t *fan_segments[FAN_SEGMENTS];
static lv_obj_t *mode_buttons[MODE_COUNT];

static side_climate_state_t shown;
static bool shown_valid;
static int64_t local_until_us;

static uint32_t temp_color(size_t index, uint8_t temp)
{
    if (index > temp) return palette->border;
    if (!graphite_theme) {
        /* Classic: lit white, the leading segment red. */
        return index == temp ? palette->accent : palette->text;
    }
    /* Graphite: the cold half in accent, the hot half in warning red. */
    return index < TEMP_SEGMENTS / 2U ? palette->accent : palette->warn;
}

static uint32_t fan_color(size_t index, uint8_t fan)
{
    if (index >= fan) return palette->border;
    if (!graphite_theme) {
        return index + 1U == fan ? palette->accent : palette->text;
    }
    return palette->accent;
}

static void render(void)
{
    for (size_t index = 0; index < TEMP_SEGMENTS; ++index) {
        lv_obj_set_style_bg_color(temp_segments[index],
                                  lv_color_hex(temp_color(index, shown.temp)),
                                  LV_PART_MAIN);
    }
    for (size_t index = 0; index < FAN_SEGMENTS; ++index) {
        lv_obj_set_style_bg_color(fan_segments[index],
                                  lv_color_hex(fan_color(index, shown.fan)),
                                  LV_PART_MAIN);
    }
    for (size_t index = 0; index < MODE_COUNT; ++index) {
        const bool on = index == shown.mode;
        side_button_style(mode_buttons[index],
                          on ? palette->accent : palette->panel,
                          on ? palette->accent : palette->border,
                          on ? palette->on_accent : palette->text);
    }
    char text[32];
    if (shown.mode < MODE_COUNT) {
        side_pages_label_set_text(mode_label, mode_names[shown.mode]);
    }
    if (!side_pages_center_online()) {
        snprintf(text, sizeof(text), "P4 OFFLINE");
    } else if (!shown.online) {
        snprintf(text, sizeof(text), "CLIMATE OFFLINE");
    } else if (shown.fan == 0U) {
        snprintf(text, sizeof(text), "FAN OFF  .  TEMP %u", shown.temp);
    } else {
        snprintf(text, sizeof(text), "FAN %u  .  TEMP %u", shown.fan,
                 shown.temp);
    }
    side_pages_label_set_text(status_label, text);
    lv_obj_set_style_text_color(
        status_label,
        lv_color_hex(side_pages_center_online() && shown.online ? palette->dim
                                                                : palette->warn),
        LV_PART_MAIN);
    shown_valid = true;
}

static void restyle(void)
{
    lv_obj_set_style_bg_color(climate_screen, lv_color_hex(palette->background),
                              LV_PART_MAIN);
    lv_obj_set_style_text_color(title_label, lv_color_hex(palette->dim),
                                LV_PART_MAIN);
    lv_obj_set_style_text_color(mode_label, lv_color_hex(palette->accent),
                                LV_PART_MAIN);
    for (size_t dial = 0; dial < DIAL_COUNT; ++dial) {
        lv_obj_set_style_text_color(dial_names[dial], lv_color_hex(palette->dim),
                                    LV_PART_MAIN);
        side_button_style(minus_buttons[dial], palette->panel, palette->border,
                          palette->text);
        side_button_style(plus_buttons[dial], palette->panel, palette->border,
                          dial == DIAL_TEMP ? palette->warn : palette->accent);
    }
    render();
}

static void set_value(cluster_knob_command_code_t code, uint8_t value)
{
    local_until_us = esp_timer_get_time() + LOCAL_HOLD_US;
    backend->set(code, value);
    render();
}

static void step_event(lv_event_t *event)
{
    if (!side_touch_was_tap(event) || !side_pages_center_online()) return;
    const uintptr_t data = (uintptr_t)lv_event_get_user_data(event);
    const dial_t dial = (dial_t)(data >> 1);
    const bool up = (data & 1U) != 0U;
    if (dial == DIAL_TEMP) {
        if (up ? shown.temp >= CLUSTER_CLIMATE_TEMP_MAX : shown.temp == 0U) return;
        shown.temp = (uint8_t)(shown.temp + (up ? 1 : -1));
        set_value(CLUSTER_KNOB_HVAC_BLEND_SET, shown.temp);
    } else {
        if (up ? shown.fan >= CLUSTER_CLIMATE_FAN_MAX : shown.fan == 0U) return;
        shown.fan = (uint8_t)(shown.fan + (up ? 1 : -1));
        set_value(CLUSTER_KNOB_HVAC_FAN_SET, shown.fan);
    }
}

static void mode_event(lv_event_t *event)
{
    if (!side_touch_was_tap(event) || !side_pages_center_online()) return;
    shown.mode = (uint8_t)(uintptr_t)lv_event_get_user_data(event);
    set_value(CLUSTER_KNOB_HVAC_MODE_SET, shown.mode);
}

static void climate_page_update(lv_timer_t *timer)
{
    (void)timer;
    if (lv_screen_active() != climate_screen) return;
    side_climate_state_t state;
    backend->get_state(&state);
    if (esp_timer_get_time() < local_until_us) {
        state.fan = shown.fan;
        state.temp = shown.temp;
        state.mode = shown.mode;
    }
    if (shown_valid && state.online == shown.online && state.fan == shown.fan &&
        state.temp == shown.temp && state.mode == shown.mode) {
        render(); /* status text only; segment colours are unchanged */
        return;
    }
    shown = state;
    render();
}

static lv_obj_t *segment_row(lv_obj_t *parent, lv_obj_t **segments,
                             size_t count, int32_t width, int32_t gap,
                             int32_t center_x, int32_t y)
{
    const int32_t total = (int32_t)count * width + ((int32_t)count - 1) * gap;
    int32_t x = center_x - total / 2;
    for (size_t index = 0; index < count; ++index, x += width + gap) {
        lv_obj_t *segment = lv_obj_create(parent);
        lv_obj_remove_style_all(segment);
        lv_obj_set_pos(segment, x, y);
        lv_obj_set_size(segment, width, 20);
        lv_obj_set_style_radius(segment, 3, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(segment, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_clickable(segment, false);
        segments[index] = segment;
    }
    return parent;
}

static void dial_row(lv_obj_t *screen, dial_t dial, const char *name, int32_t y)
{
    minus_buttons[dial] = side_button_create(screen, 56, y, 64, 64, 32, "-",
                                             &lv_font_montserrat_48);
    plus_buttons[dial] = side_button_create(screen, 360, y, 64, 64, 32, "+",
                                            &lv_font_montserrat_48);
    lv_obj_add_event_cb(minus_buttons[dial], step_event, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)(dial << 1));
    lv_obj_add_event_cb(plus_buttons[dial], step_event, LV_EVENT_CLICKED,
                        (void *)(uintptr_t)((dial << 1) | 1U));
    dial_names[dial] = side_pages_label_create(screen, name,
                                               &lv_font_montserrat_14,
                                               palette->dim);
    lv_obj_set_pos(dial_names[dial], 140, y + 6);
    lv_obj_set_width(dial_names[dial], 200);
    if (dial == DIAL_TEMP) {
        segment_row(screen, temp_segments, TEMP_SEGMENTS, 9, 3, 240, y + 32);
    } else {
        segment_row(screen, fan_segments, FAN_SEGMENTS, 10, 6, 240, y + 32);
    }
}

void climate_page_create(lv_obj_t *screen,
                         const side_climate_backend_t *climate_backend)
{
    backend = climate_backend;
    climate_screen = screen;
    palette = side_palette(false);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    title_label = side_pages_label_create(screen, "CLIMATE",
                                          &lv_font_montserrat_14, palette->dim);
    lv_obj_align(title_label, LV_ALIGN_TOP_MID, 0, 52);
    dial_row(screen, DIAL_TEMP, "TEMP", 92);
    dial_row(screen, DIAL_FAN, "FAN", 182);
    for (size_t index = 0; index < MODE_COUNT; ++index) {
        mode_buttons[index] = side_button_create(
            screen, 54 + (int32_t)index * 76, 282, 68, 64, 16,
            mode_short[index], &lv_font_montserrat_14);
        lv_obj_add_event_cb(mode_buttons[index], mode_event, LV_EVENT_CLICKED,
                            (void *)(uintptr_t)index);
    }
    mode_label = side_pages_label_create(screen, "", &lv_font_montserrat_24,
                                         palette->accent);
    lv_obj_align(mode_label, LV_ALIGN_TOP_MID, 0, 362);
    status_label = side_pages_label_create(screen, "", &lv_font_montserrat_14,
                                           palette->dim);
    lv_obj_align(status_label, LV_ALIGN_TOP_MID, 0, 400);

    restyle();
    lv_timer_create(climate_page_update, 200, NULL);
}

void climate_page_set_graphite(bool graphite)
{
    graphite_theme = graphite;
    palette = side_palette(graphite);
    restyle();
}

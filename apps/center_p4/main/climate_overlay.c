#include "climate_overlay.h"

#include <stdio.h>

#include "center_link.h"
#include "center_ui.h"
#include "cluster_protocol.h"
#include "settings_schema.h"
#include "dash_fonts.h"

#define TEMP_SEGMENTS (CLUSTER_CLIMATE_TEMP_MAX + 1U)
#define FAN_SEGMENTS CLUSTER_CLIMATE_FAN_MAX
#define MODE_COUNT (CLUSTER_CLIMATE_MODE_MAX + 1U)

static const char *const mode_names[MODE_COUNT] = {
    "FACE", "BI-LEVEL", "FEET", "FEET / DEFROST", "DEFROST",
};
static const char *const mode_short[MODE_COUNT] = {
    "FACE", "BI-LVL", "FEET", "FT/DEF", "DEF",
};

static lv_obj_t *overlay;
static lv_obj_t *temp_arcs[TEMP_SEGMENTS];
static lv_obj_t *fan_arcs[FAN_SEGMENTS];
static lv_obj_t *cold_label;
static lv_obj_t *hot_label;
static lv_obj_t *title;
static lv_obj_t *mode_label;
static lv_obj_t *stat_names[2];
static lv_obj_t *stat_values[2];
static lv_obj_t *stat_units[2];
static lv_obj_t *divider;
static lv_obj_t *mode_labels[MODE_COUNT];
static lv_obj_t *offline_label;
static size_t active_theme = CLUSTER_THEME_CLASSIC;

static struct {
    bool valid;
    size_t theme;
    bool online;
    cluster_climate_command_t target;
} shown;

static lv_obj_t *label_at(const char *text, const lv_font_t *font, int32_t x,
                          int32_t y, int32_t width)
{
    lv_obj_t *label = center_ui_label_create(overlay, text, font, 0xFFFFFF);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    return label;
}

/* Angles are degrees clockwise from 12 o'clock, as on the dash's dials. */
static lv_obj_t *segment_create(int32_t size, int32_t width, float start,
                                float end, bool rounded)
{
    lv_obj_t *arc = lv_arc_create(overlay);
    lv_obj_set_size(arc, size, size);
    lv_obj_center(arc);
    lv_arc_set_bg_angles(arc, (lv_value_precise_t)((int32_t)(start + 270.0f) % 360),
                         (lv_value_precise_t)((int32_t)(end + 270.0f) % 360));
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_remove_style(arc, NULL, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, rounded, LV_PART_MAIN);
    lv_obj_set_clickable(arc, false);
    return arc;
}

static void segments_create(lv_obj_t **arcs, size_t count, int32_t size,
                            int32_t width, float start, float end, float gap,
                            bool rounded)
{
    const float span = (end - start - gap * (float)(count - 1U)) / (float)count;
    for (size_t index = 0; index < count; ++index) {
        const float from = start + (float)index * (span + gap);
        arcs[index] = segment_create(size, width, from, from + span, rounded);
    }
}

static uint32_t temp_color(const center_palette_t *palette, size_t index,
                           uint8_t temp)
{
    if (index > temp) return palette->track;
    if (active_theme == CLUSTER_THEME_CLASSIC) {
        return index == temp ? palette->accent : palette->text;
    }
    return index < TEMP_SEGMENTS / 2U ? palette->accent : palette->warn;
}

static uint32_t fan_color(const center_palette_t *palette, size_t index,
                          uint8_t fan)
{
    if (index >= fan) return palette->track;
    if (active_theme == CLUSTER_THEME_CLASSIC) {
        return index + 1U == fan ? palette->accent : palette->text;
    }
    return palette->accent;
}

static void text_color(lv_obj_t *label, uint32_t color)
{
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
}

static void render(bool online, const cluster_climate_command_t *target)
{
    const center_palette_t *palette = center_palette(active_theme);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(palette->background),
                              LV_PART_MAIN);
    for (size_t index = 0; index < TEMP_SEGMENTS; ++index) {
        lv_obj_set_style_arc_color(
            temp_arcs[index],
            lv_color_hex(temp_color(palette, index, target->temp)),
            LV_PART_MAIN);
    }
    for (size_t index = 0; index < FAN_SEGMENTS; ++index) {
        lv_obj_set_style_arc_color(
            fan_arcs[index], lv_color_hex(fan_color(palette, index, target->fan)),
            LV_PART_MAIN);
    }
    text_color(cold_label, palette->dim);
    text_color(hot_label, palette->warn);
    text_color(title, palette->dim);
    text_color(mode_label, palette->accent);
    text_color(divider, palette->line);
    lv_obj_set_style_bg_color(divider, lv_color_hex(palette->line),
                              LV_PART_MAIN);
    for (size_t index = 0; index < 2U; ++index) {
        text_color(stat_names[index], palette->dim);
        text_color(stat_values[index], palette->text);
        text_color(stat_units[index], palette->dim);
    }
    for (size_t index = 0; index < MODE_COUNT; ++index) {
        text_color(mode_labels[index],
                   index == target->mode ? palette->accent : palette->dim);
    }
    text_color(offline_label, palette->warn);

    center_ui_label_set_text(mode_label, target->mode < MODE_COUNT
                                             ? mode_names[target->mode] : "");
    char text[8];
    snprintf(text, sizeof(text), "%u", target->temp);
    center_ui_label_set_text(stat_values[0], text);
    snprintf(text, sizeof(text), "%u", target->fan);
    center_ui_label_set_text(stat_values[1], text);
    center_ui_label_set_text(stat_units[1],
                             target->fan == 0U ? "OFF" : "OF 10");
    lv_obj_set_hidden(offline_label, online);

    shown.valid = true;
    shown.theme = active_theme;
    shown.online = online;
    shown.target = *target;
}

void climate_overlay_create(lv_obj_t *screen)
{
    overlay = center_ui_panel_create(screen, 0x0B0B0C);
    center_ui_face_create(overlay);
    segments_create(temp_arcs, TEMP_SEGMENTS, 700, 26, -130.0f, 130.0f, 2.0f,
                    false);
    segments_create(fan_arcs, FAN_SEGMENTS, 600, 12, -110.0f, 110.0f, 4.0f,
                    true);
    cold_label = label_at("COLD", &lv_font_montserrat_14, 70, 600, 100);
    hot_label = label_at("HOT", &lv_font_montserrat_14, 630, 600, 100);
    title = label_at("CLIMATE", &lv_font_montserrat_24, 250, 206, 300);
    lv_obj_set_style_text_letter_space(title, 6, LV_PART_MAIN);
    mode_label = label_at("", &lv_font_montserrat_48, 150, 250, 500);

    static const char *const names[2] = {"TEMP", "FAN"};
    for (size_t index = 0; index < 2U; ++index) {
        const int32_t x = index == 0U ? 200 : 420;
        stat_names[index] = label_at(names[index], &lv_font_montserrat_14, x,
                                     348, 180);
        stat_values[index] = label_at("--", &dash_micro_72, x, 374, 180);
        stat_units[index] = label_at(index == 0U ? "OF 14" : "OF 10",
                                     &lv_font_montserrat_14, x, 462, 180);
    }
    divider = lv_obj_create(overlay);
    lv_obj_remove_style_all(divider);
    lv_obj_set_pos(divider, 399, 352);
    lv_obj_set_size(divider, 2, 130);
    lv_obj_set_style_bg_opa(divider, LV_OPA_COVER, LV_PART_MAIN);

    for (size_t index = 0; index < MODE_COUNT; ++index) {
        mode_labels[index] = label_at(mode_short[index], &lv_font_montserrat_14,
                                      185 + (int32_t)index * 90, 586, 90);
    }
    offline_label = label_at("CLIMATE OFFLINE", &lv_font_montserrat_24, 200,
                             520, 400);
}

void climate_overlay_set_theme(size_t theme)
{
    active_theme = theme;
    shown.valid = false;
}

void climate_overlay_update(bool open)
{
    lv_obj_set_hidden(overlay, !open);
    if (!open) return;
    cluster_climate_command_t target;
    const bool online = center_link_get_climate(&target);
    if (shown.valid && shown.theme == active_theme && shown.online == online &&
        shown.target.fan == target.fan && shown.target.temp == target.temp &&
        shown.target.mode == target.mode) {
        return;
    }
    render(online, &target);
}

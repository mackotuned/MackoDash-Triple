#include "air_overlay.h"

#include <stdio.h>

#include "air_link.h"
#include "center_ui.h"
#include "cluster_protocol.h"
#include "dash_fonts.h"

#define CORNER_COUNT 4U
#define CORNER_FULL_PSI 150U
#define TANK_FULL_PSI 200U
#define BAR_WIDTH 196

/* Corners each air target moves: FL, FR, RL, RR bits. */
static const uint8_t corner_masks[CLUSTER_AIR_TARGET_COUNT] = {
    0x0f, 0x03, 0x0c, 0x01, 0x02, 0x04, 0x08,
};
static const char *const target_names[CLUSTER_AIR_TARGET_COUNT] = {
    "ALL", "FRONT", "REAR", "FL", "FR", "RL", "RR",
};
static const char *const corner_names[CORNER_COUNT] = {
    "FL PSI", "FR PSI", "RL PSI", "RR PSI",
};

static lv_obj_t *overlay;
static lv_obj_t *title;
static lv_obj_t *status_label;
static lv_obj_t *car_body;
static lv_obj_t *car_windows[2];
static lv_obj_t *wheels[CORNER_COUNT];
static lv_obj_t *corner_labels[CORNER_COUNT];
static lv_obj_t *corner_values[CORNER_COUNT];
static lv_obj_t *corner_tracks[CORNER_COUNT];
static lv_obj_t *corner_fills[CORNER_COUNT];
static lv_obj_t *tank_arc;
static lv_obj_t *tank_label;
static lv_obj_t *tank_value;
static size_t active_theme = CLUSTER_THEME_CLASSIC;

/* What is drawn, so refreshes only restyle on change. */
static struct {
    bool valid;
    size_t theme;
    uint8_t corners;
} shown;

static lv_obj_t *box_create(int32_t x, int32_t y, int32_t width,
                            int32_t height, int32_t radius)
{
    lv_obj_t *box = lv_obj_create(overlay);
    lv_obj_remove_style_all(box);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, width, height);
    lv_obj_set_style_radius(box, radius, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_clickable(box, false);
    return box;
}

static lv_obj_t *label_at(const char *text, const lv_font_t *font, int32_t x,
                          int32_t y, int32_t width, lv_text_align_t align)
{
    lv_obj_t *label = center_ui_label_create(overlay, text, font, 0xFFFFFF);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    lv_obj_set_style_text_align(label, align, LV_PART_MAIN);
    return label;
}

static void text_color(lv_obj_t *label, uint32_t color)
{
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
}

static void style(uint8_t corners)
{
    const center_palette_t *palette = center_palette(active_theme);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(palette->background),
                              LV_PART_MAIN);
    text_color(title, palette->dim);
    lv_obj_set_style_border_color(car_body, lv_color_hex(palette->line),
                                  LV_PART_MAIN);
    for (size_t index = 0; index < 2U; ++index) {
        lv_obj_set_style_bg_color(car_windows[index],
                                  lv_color_hex(palette->line), LV_PART_MAIN);
    }
    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        const bool targeted = (corners & (1U << index)) != 0U;
        lv_obj_set_style_bg_color(
            wheels[index], lv_color_hex(targeted ? palette->accent
                                                 : palette->track),
            LV_PART_MAIN);
        text_color(corner_labels[index],
                   targeted ? palette->accent : palette->dim);
        text_color(corner_values[index], palette->text);
        lv_obj_set_style_bg_color(corner_tracks[index],
                                  lv_color_hex(palette->track), LV_PART_MAIN);
        lv_obj_set_style_bg_color(
            corner_fills[index],
            lv_color_hex(targeted ? palette->accent : palette->fill),
            LV_PART_MAIN);
    }
    lv_obj_set_style_arc_color(tank_arc, lv_color_hex(palette->track),
                               LV_PART_MAIN);
    lv_obj_set_style_arc_color(tank_arc, lv_color_hex(palette->accent),
                               LV_PART_INDICATOR);
    text_color(tank_label, palette->dim);
    text_color(tank_value, palette->text);
    shown.theme = active_theme;
    shown.corners = corners;
    shown.valid = true;
}

void air_overlay_create(lv_obj_t *screen)
{
    static const lv_point_t wheel_origins[CORNER_COUNT] = {
        {306, 252}, {472, 252}, {306, 488}, {472, 488},
    };
    static const lv_point_t corner_origins[CORNER_COUNT] = {
        {92, 226}, {512, 226}, {92, 450}, {512, 450},
    };

    overlay = center_ui_panel_create(screen, 0x0B0B0C);
    center_ui_face_create(overlay);
    title = label_at("AIR RIDE", &lv_font_montserrat_24, 200, 66, 400,
                     LV_TEXT_ALIGN_CENTER);
    lv_obj_set_style_text_letter_space(title, 6, LV_PART_MAIN);
    status_label = label_at("", &lv_font_montserrat_14, 150, 114, 500,
                            LV_TEXT_ALIGN_CENTER);

    /* Tank along the bottom edge, filling from the left. */
    tank_arc = lv_arc_create(overlay);
    lv_obj_set_size(tank_arc, 736, 736);
    lv_obj_center(tank_arc);
    lv_arc_set_bg_angles(tank_arc, 50, 130);
    lv_arc_set_range(tank_arc, 0, TANK_FULL_PSI);
    lv_arc_set_mode(tank_arc, LV_ARC_MODE_REVERSE);
    lv_arc_set_value(tank_arc, 0);
    lv_obj_remove_style(tank_arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(tank_arc, false);
    lv_obj_set_style_arc_width(tank_arc, 16, LV_PART_MAIN);
    lv_obj_set_style_arc_width(tank_arc, 16, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(tank_arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(tank_arc, true, LV_PART_INDICATOR);

    car_body = box_create(326, 214, 148, 372, 56);
    lv_obj_set_style_bg_opa(car_body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(car_body, 3, LV_PART_MAIN);
    car_windows[0] = box_create(350, 296, 100, 3, 1);
    car_windows[1] = box_create(356, 506, 88, 3, 1);

    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        wheels[index] = box_create(wheel_origins[index].x,
                                   wheel_origins[index].y, 22, 62, 7);
        const bool left = (index % 2U) == 0U;
        const lv_text_align_t align = left ? LV_TEXT_ALIGN_RIGHT
                                           : LV_TEXT_ALIGN_LEFT;
        const int32_t x = corner_origins[index].x;
        const int32_t y = corner_origins[index].y;
        corner_labels[index] = label_at(corner_names[index],
                                        &lv_font_montserrat_14, x, y,
                                        BAR_WIDTH, align);
        corner_values[index] = label_at("--", &dash_micro_72, x, y + 22,
                                        BAR_WIDTH, align);
        corner_tracks[index] = box_create(x, y + 110, BAR_WIDTH, 8, 4);
        corner_fills[index] = lv_obj_create(corner_tracks[index]);
        lv_obj_remove_style_all(corner_fills[index]);
        lv_obj_set_size(corner_fills[index], 0, 8);
        lv_obj_set_style_radius(corner_fills[index], 4, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(corner_fills[index], LV_OPA_COVER,
                                LV_PART_MAIN);
        /* Left-side bars fill toward the car. */
        lv_obj_align(corner_fills[index],
                     left ? LV_ALIGN_RIGHT_MID : LV_ALIGN_LEFT_MID, 0, 0);
    }

    tank_label = label_at("TANK", &lv_font_montserrat_14, 300, 612, 200,
                          LV_TEXT_ALIGN_CENTER);
    tank_value = label_at("--", &dash_micro_56, 250, 634, 300,
                          LV_TEXT_ALIGN_CENTER);
    style(corner_masks[CLUSTER_AIR_TARGET_ALL]);
}

void air_overlay_set_theme(size_t theme)
{
    active_theme = theme;
    shown.valid = false;
}

void air_overlay_update(bool open)
{
    lv_obj_set_hidden(overlay, !open);
    if (!open) return;

    air_link_state_t air;
    air_link_get(&air);
    const bool connected = air.fresh && air.connected;
    const bool valid = connected && air.pressure_valid;
    const uint8_t target = air.adjustment_target < CLUSTER_AIR_TARGET_COUNT
        ? air.adjustment_target : CLUSTER_AIR_TARGET_ALL;
    if (!shown.valid || shown.theme != active_theme ||
        shown.corners != corner_masks[target]) {
        style(corner_masks[target]);
    }

    char text[64];
    if (!air.fresh) {
        snprintf(text, sizeof(text), "RIGHT DISPLAY OFFLINE");
    } else if (!air.connected) {
        snprintf(text, sizeof(text), "AIR OFFLINE");
    } else {
        snprintf(text, sizeof(text), "COMP %s      TARGET %s",
                 !air.compressor_valid ? "--"
                 : air.compressor_on   ? "ON" : "OFF",
                 target_names[target]);
    }
    center_ui_label_set_text(status_label, text);
    const center_palette_t *palette = center_palette(active_theme);
    text_color(status_label, connected ? palette->dim : palette->warn);

    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        const uint16_t psi = air.psi[index];
        if (valid) snprintf(text, sizeof(text), "%u", (unsigned)psi);
        else snprintf(text, sizeof(text), "--");
        center_ui_label_set_text(corner_values[index], text);
        const uint32_t clamped = psi > CORNER_FULL_PSI ? CORNER_FULL_PSI : psi;
        lv_obj_set_width(corner_fills[index],
                         valid ? (int32_t)(clamped * BAR_WIDTH /
                                           CORNER_FULL_PSI)
                               : 0);
    }
    if (valid) {
        snprintf(text, sizeof(text), "%u", (unsigned)air.psi[AIR_LINK_TANK]);
    } else {
        snprintf(text, sizeof(text), "--");
    }
    center_ui_label_set_text(tank_value, text);
    lv_arc_set_value(tank_arc, valid ? air.psi[AIR_LINK_TANK] : 0);
}

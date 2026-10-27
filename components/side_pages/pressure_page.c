#include <stdio.h>
#include <stdlib.h>

#include "dash_fonts.h"
#include "settings_schema.h"
#include "side_pages_internal.h"

#define CORNER_COUNT 4U
#define CORNER_FULL_PSI 150
#define TANK_FULL_PSI 200
#define AXLE_BAR_WIDTH 64
#define AXLE_TANK_BAR_WIDTH 200

static const char *const corner_names[CORNER_COUNT] = {"FL", "FR", "RL", "RR"};

/* All three layouts are built once; the setting picks which is shown. */
static struct {
    lv_obj_t *root;
    lv_obj_t *arcs[CORNER_COUNT];
    lv_obj_t *names[CORNER_COUNT];
    lv_obj_t *values[CORNER_COUNT];
    lv_obj_t *front;
    lv_obj_t *rear;
    lv_obj_t *tank_name;
    lv_obj_t *tank;
    lv_obj_t *tank_unit;
} quad;

static struct {
    lv_obj_t *root;
    lv_obj_t *tank_arc;
    lv_obj_t *heading;
    lv_obj_t *body;
    lv_obj_t *windows[2];
    lv_obj_t *wheels[CORNER_COUNT];
    lv_obj_t *names[CORNER_COUNT];
    lv_obj_t *values[CORNER_COUNT];
    lv_obj_t *tank_name;
    lv_obj_t *tank;
} car;

typedef struct {
    lv_obj_t *name;
    lv_obj_t *left;
    lv_obj_t *right;
    lv_obj_t *tracks[2];
    lv_obj_t *fills[2];
    lv_obj_t *summary;
} axle_row_t;

static struct {
    lv_obj_t *root;
    axle_row_t rows[2];
    lv_obj_t *tank_name;
    lv_obj_t *tank;
    lv_obj_t *tank_track;
    lv_obj_t *tank_fill;
} axle;

static const side_air_backend_t *backend;
static const side_palette_t *palette;
static lv_obj_t *page_screen;
static lv_obj_t *offline_ring;
static uint8_t style = CLUSTER_PRESSURE_STYLE_QUAD;
static float sweep_level = -1.0f;

static lv_obj_t *layer_create(lv_obj_t *screen)
{
    lv_obj_t *layer = lv_obj_create(screen);
    lv_obj_remove_style_all(layer);
    lv_obj_set_size(layer, 480, 480);
    lv_obj_set_pos(layer, 0, 0);
    lv_obj_set_clickable(layer, false);
    return layer;
}

static lv_obj_t *box_create(lv_obj_t *parent, int32_t x, int32_t y,
                            int32_t width, int32_t height, int32_t radius)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_remove_style_all(box);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, width, height);
    lv_obj_set_style_radius(box, radius, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_clickable(box, false);
    return box;
}

static lv_obj_t *label_at(lv_obj_t *parent, const char *text,
                          const lv_font_t *font, int32_t x, int32_t y,
                          int32_t width, lv_text_align_t align)
{
    lv_obj_t *label = side_pages_label_create(parent, text, font, 0xFFFFFF);
    lv_obj_set_pos(label, x, y);
    lv_obj_set_width(label, width);
    lv_obj_set_style_text_align(label, align, LV_PART_MAIN);
    return label;
}

static lv_obj_t *arc_create(lv_obj_t *parent, int32_t size, uint16_t start,
                            uint16_t end, int32_t maximum, lv_arc_mode_t mode,
                            int32_t width)
{
    lv_obj_t *arc = lv_arc_create(parent);
    lv_obj_set_size(arc, size, size);
    lv_obj_center(arc);
    lv_arc_set_bg_angles(arc, start, end);
    lv_arc_set_range(arc, 0, maximum);
    lv_arc_set_mode(arc, mode);
    lv_arc_set_value(arc, 0);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(arc, false);
    lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
    lv_obj_set_style_arc_width(arc, width, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_INDICATOR);
    return arc;
}

static void text_color(lv_obj_t *label, uint32_t color)
{
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
}

static void arc_colors(lv_obj_t *arc)
{
    lv_obj_set_style_arc_color(arc, lv_color_hex(palette->border), LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, lv_color_hex(palette->fill),
                               LV_PART_INDICATOR);
}

/* ---- Corner arcs ----------------------------------------------------------- */

static void quad_create(lv_obj_t *screen)
{
    /* Degrees clockwise from 3 o'clock; each arc fills toward its axle. */
    static const uint16_t angles[CORNER_COUNT][2] = {
        {192, 256}, {284, 348}, {104, 168}, {12, 76},
    };
    static const lv_arc_mode_t modes[CORNER_COUNT] = {
        LV_ARC_MODE_REVERSE, LV_ARC_MODE_NORMAL,
        LV_ARC_MODE_NORMAL, LV_ARC_MODE_REVERSE,
    };
    static const lv_point_t origins[CORNER_COUNT] = {
        {86, 104}, {264, 104}, {86, 300}, {264, 300},
    };
    quad.root = layer_create(screen);
    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        quad.arcs[index] = arc_create(quad.root, 428, angles[index][0],
                                      angles[index][1], CORNER_FULL_PSI,
                                      modes[index], 12);
        quad.names[index] = label_at(quad.root, corner_names[index],
                                     &lv_font_montserrat_14, origins[index].x,
                                     origins[index].y, 130,
                                     LV_TEXT_ALIGN_CENTER);
        quad.values[index] = label_at(quad.root, "--", &dash_micro_35,
                                      origins[index].x, origins[index].y + 22,
                                      130, LV_TEXT_ALIGN_CENTER);
    }
    quad.front = label_at(quad.root, "FRONT", &lv_font_montserrat_14, 140, 30,
                          200, LV_TEXT_ALIGN_CENTER);
    quad.rear = label_at(quad.root, "REAR", &lv_font_montserrat_14, 140, 432,
                         200, LV_TEXT_ALIGN_CENTER);
    quad.tank_name = label_at(quad.root, "TANK", &lv_font_montserrat_14, 140,
                              190, 200, LV_TEXT_ALIGN_CENTER);
    quad.tank = label_at(quad.root, "--", &dash_micro_56, 120, 212, 240,
                         LV_TEXT_ALIGN_CENTER);
    quad.tank_unit = label_at(quad.root, "PSI", &lv_font_montserrat_14, 140,
                              274, 200, LV_TEXT_ALIGN_CENTER);
}

static void quad_style(void)
{
    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        arc_colors(quad.arcs[index]);
        text_color(quad.names[index], palette->dim);
        text_color(quad.values[index], palette->text);
    }
    text_color(quad.front, palette->dim);
    text_color(quad.rear, palette->dim);
    text_color(quad.tank_name, palette->dim);
    text_color(quad.tank, palette->text);
    text_color(quad.tank_unit, palette->accent);
}

/* ---- Top-down car ---------------------------------------------------------- */

static void car_create(lv_obj_t *screen)
{
    static const lv_point_t wheels[CORNER_COUNT] = {
        {174, 132}, {290, 132}, {174, 292}, {290, 292},
    };
    static const lv_point_t values[CORNER_COUNT] = {
        {44, 118}, {318, 118}, {44, 278}, {318, 278},
    };
    car.root = layer_create(screen);
    /* Tank along the bottom edge, filling from the left. */
    car.tank_arc = arc_create(car.root, 436, 55, 125, TANK_FULL_PSI,
                              LV_ARC_MODE_REVERSE, 12);
    car.heading = label_at(car.root, "AIR  PSI", &lv_font_montserrat_14, 140,
                           52, 200, LV_TEXT_ALIGN_CENTER);
    car.body = box_create(car.root, 190, 106, 100, 262, 40);
    lv_obj_set_style_bg_opa(car.body, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(car.body, 3, LV_PART_MAIN);
    car.windows[0] = box_create(car.root, 206, 160, 68, 3, 1);
    car.windows[1] = box_create(car.root, 210, 310, 60, 3, 1);
    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        car.wheels[index] = box_create(car.root, wheels[index].x,
                                       wheels[index].y, 16, 46, 5);
        const lv_text_align_t align = (index % 2U) == 0U ? LV_TEXT_ALIGN_RIGHT
                                                         : LV_TEXT_ALIGN_LEFT;
        car.names[index] = label_at(car.root, corner_names[index],
                                    &lv_font_montserrat_14, values[index].x,
                                    values[index].y, 118, align);
        car.values[index] = label_at(car.root, "--", &dash_micro_35,
                                     values[index].x, values[index].y + 22,
                                     118, align);
    }
    car.tank_name = label_at(car.root, "TANK", &lv_font_montserrat_14, 150,
                             392, 80, LV_TEXT_ALIGN_RIGHT);
    car.tank = label_at(car.root, "--", &dash_micro_28, 242, 386, 100,
                        LV_TEXT_ALIGN_LEFT);
}

static void car_style(void)
{
    arc_colors(car.tank_arc);
    text_color(car.heading, palette->dim);
    lv_obj_set_style_border_color(car.body, lv_color_hex(palette->border),
                                  LV_PART_MAIN);
    for (size_t index = 0; index < 2U; ++index) {
        lv_obj_set_style_bg_color(car.windows[index],
                                  lv_color_hex(palette->border), LV_PART_MAIN);
    }
    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        lv_obj_set_style_bg_color(car.wheels[index], lv_color_hex(palette->fill),
                                  LV_PART_MAIN);
        text_color(car.names[index], palette->dim);
        text_color(car.values[index], palette->text);
    }
    text_color(car.tank_name, palette->dim);
    text_color(car.tank, palette->text);
}

/* ---- Axles ----------------------------------------------------------------- */

static void axle_row_create(axle_row_t *row, const char *name, int32_t top)
{
    row->name = label_at(axle.root, name, &lv_font_montserrat_14, 140, top, 200,
                         LV_TEXT_ALIGN_CENTER);
    row->left = label_at(axle.root, "--", &dash_micro_56, 30, top + 22, 136,
                         LV_TEXT_ALIGN_RIGHT);
    row->right = label_at(axle.root, "--", &dash_micro_56, 314, top + 22, 136,
                          LV_TEXT_ALIGN_LEFT);
    for (size_t side = 0; side < 2U; ++side) {
        row->tracks[side] = box_create(axle.root, side == 0U ? 172 : 244,
                                       top + 44, AXLE_BAR_WIDTH, 14, 4);
        row->fills[side] = box_create(row->tracks[side], 0, 0, 0, 14, 4);
        if (side == 0U) lv_obj_align(row->fills[side], LV_ALIGN_RIGHT_MID, 0, 0);
    }
    row->summary = label_at(axle.root, "", &lv_font_montserrat_14, 120, top + 92,
                            240, LV_TEXT_ALIGN_CENTER);
}

static void axle_create(lv_obj_t *screen)
{
    axle.root = layer_create(screen);
    axle_row_create(&axle.rows[0], "FRONT", 76);
    axle_row_create(&axle.rows[1], "REAR", 216);
    axle.tank_name = label_at(axle.root, "TANK", &lv_font_montserrat_14, 140,
                              366, 100, LV_TEXT_ALIGN_LEFT);
    axle.tank = label_at(axle.root, "--", &dash_micro_28, 240, 360, 100,
                         LV_TEXT_ALIGN_RIGHT);
    axle.tank_track = box_create(axle.root, 140, 398, AXLE_TANK_BAR_WIDTH, 8, 4);
    axle.tank_fill = box_create(axle.tank_track, 0, 0, 0, 8, 4);
}

static void axle_style(void)
{
    for (size_t row = 0; row < 2U; ++row) {
        axle_row_t *axle_row = &axle.rows[row];
        text_color(axle_row->name, palette->dim);
        text_color(axle_row->left, palette->text);
        text_color(axle_row->right, palette->text);
        text_color(axle_row->summary, palette->dim);
        for (size_t side = 0; side < 2U; ++side) {
            lv_obj_set_style_bg_color(axle_row->tracks[side],
                                      lv_color_hex(palette->border),
                                      LV_PART_MAIN);
            lv_obj_set_style_bg_color(axle_row->fills[side],
                                      lv_color_hex(palette->fill), LV_PART_MAIN);
        }
    }
    text_color(axle.tank_name, palette->dim);
    text_color(axle.tank, palette->text);
    lv_obj_set_style_bg_color(axle.tank_track, lv_color_hex(palette->border),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_color(axle.tank_fill, lv_color_hex(palette->accent),
                              LV_PART_MAIN);
}

/* ---- Page ------------------------------------------------------------------ */

static int32_t bar_width(uint16_t psi, int32_t full, int32_t width)
{
    const int32_t value = psi > full ? full : psi;
    return value * width / full;
}

static void psi_text(char *text, size_t size, bool valid, uint16_t psi)
{
    if (valid) snprintf(text, size, "%u", (unsigned)psi);
    else snprintf(text, size, "--");
}

static void render(const side_air_state_t *state)
{
    const bool valid = state->pressure_valid;
    const uint16_t *psi = state->psi;
    char text[8];
    psi_text(text, sizeof(text), valid, psi[SIDE_AIR_TANK]);

    switch (style) {
    case CLUSTER_PRESSURE_STYLE_CAR:
        for (size_t index = 0; index < CORNER_COUNT; ++index) {
            char value[8];
            psi_text(value, sizeof(value), valid, psi[index]);
            side_pages_label_set_text(car.values[index], value);
        }
        side_pages_label_set_text(car.tank, text);
        lv_arc_set_value(car.tank_arc, valid ? psi[SIDE_AIR_TANK] : 0);
        break;
    case CLUSTER_PRESSURE_STYLE_AXLE:
        for (size_t row = 0; row < 2U; ++row) {
            const uint16_t left = psi[row * 2U];
            const uint16_t right = psi[row * 2U + 1U];
            axle_row_t *axle_row = &axle.rows[row];
            char value[8];
            psi_text(value, sizeof(value), valid, left);
            side_pages_label_set_text(axle_row->left, value);
            psi_text(value, sizeof(value), valid, right);
            side_pages_label_set_text(axle_row->right, value);
            lv_obj_set_width(axle_row->fills[0],
                             valid ? bar_width(left, CORNER_FULL_PSI,
                                               AXLE_BAR_WIDTH) : 0);
            lv_obj_set_width(axle_row->fills[1],
                             valid ? bar_width(right, CORNER_FULL_PSI,
                                               AXLE_BAR_WIDTH) : 0);
            char summary[32];
            if (valid) {
                snprintf(summary, sizeof(summary), "AVG %u   DIFF %d",
                         (unsigned)((left + right + 1U) / 2U),
                         abs((int)left - (int)right));
            } else {
                summary[0] = '\0';
            }
            side_pages_label_set_text(axle_row->summary, summary);
        }
        side_pages_label_set_text(axle.tank, text);
        lv_obj_set_width(axle.tank_fill,
                         valid ? bar_width(psi[SIDE_AIR_TANK], TANK_FULL_PSI,
                                           AXLE_TANK_BAR_WIDTH) : 0);
        break;
    default:
        for (size_t index = 0; index < CORNER_COUNT; ++index) {
            char value[8];
            psi_text(value, sizeof(value), valid, psi[index]);
            side_pages_label_set_text(quad.values[index], value);
            lv_arc_set_value(quad.arcs[index], valid ? psi[index] : 0);
        }
        side_pages_label_set_text(quad.tank, text);
        break;
    }
}

static void pressure_page_update(lv_timer_t *timer)
{
    (void)timer;
    if (lv_screen_active() != page_screen || sweep_level >= 0.0f) return;
    side_air_state_t state;
    backend->get_state(&state);
    render(&state);
}

static void show_style(void)
{
    lv_obj_set_hidden(quad.root, style != CLUSTER_PRESSURE_STYLE_QUAD);
    lv_obj_set_hidden(car.root, style != CLUSTER_PRESSURE_STYLE_CAR);
    lv_obj_set_hidden(axle.root, style != CLUSTER_PRESSURE_STYLE_AXLE);
}

static void apply_palette(void)
{
    lv_obj_set_style_bg_color(page_screen, lv_color_hex(palette->background),
                              LV_PART_MAIN);
    quad_style();
    car_style();
    axle_style();
}

void pressure_page_create(lv_obj_t *screen, const side_air_backend_t *air_backend)
{
    backend = air_backend;
    page_screen = screen;
    palette = side_palette(false);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    quad_create(screen);
    car_create(screen);
    axle_create(screen);
    offline_ring = side_offline_ring_create(screen);
    apply_palette();
    show_style();
    lv_timer_create(pressure_page_update, 100, NULL);
}

void pressure_page_apply_settings(const cluster_left_settings_t *settings)
{
    palette = side_palette(settings->theme == CLUSTER_THEME_GRAPHITE);
    style = settings->pressure_style < CLUSTER_PRESSURE_STYLE_COUNT
        ? settings->pressure_style : CLUSTER_PRESSURE_STYLE_QUAD;
    apply_palette();
    show_style();
    lv_obj_set_style_border_color(offline_ring,
                                  lv_color_hex(settings->offline_rgb),
                                  LV_PART_MAIN);
}

void pressure_page_set_sweep(float level)
{
    sweep_level = level;
    if (level < 0.0f || lv_screen_active() != page_screen) return;
    side_air_state_t state = {.connected = true, .pressure_valid = true};
    for (size_t index = 0; index < CORNER_COUNT; ++index) {
        state.psi[index] = (uint16_t)(level * CORNER_FULL_PSI);
    }
    state.psi[SIDE_AIR_TANK] = (uint16_t)(level * TANK_FULL_PSI);
    render(&state);
}

void pressure_page_set_offline(bool offline)
{
    lv_obj_set_hidden(offline_ring, !offline);
}

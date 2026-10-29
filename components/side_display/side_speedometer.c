#include "side_speedometer.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>

#include "esp_err.h"

#include "gauge_filter.h"
#include "gauge_needle.h"
#include "side_image.h"

SIDE_BLOB_DECLARE(speedo_480_rgb565);
SIDE_BLOB_DECLARE(graphite_speedo_480_rgb565);

#define SPEEDOMETER_GLOW_LAYER_COUNT 3U
#define SPEEDOMETER_MAX_MPH 160U
#define SPEEDOMETER_SCALE_MAX (SPEEDOMETER_MAX_MPH * 10U)
#define SPEEDOMETER_NEEDLE_LENGTH 218
#define SPEEDOMETER_FRAME_MS 16U
#define SPEEDOMETER_SPRING_MS 110.0f
#define SPEEDOMETER_GRAPHITE_RGB 0x5EC8F2U

static const lv_coord_t classic_diameters[SPEEDOMETER_GLOW_LAYER_COUNT] = {
    476, 452, 428,
};
static const lv_opa_t classic_opacities[SPEEDOMETER_GLOW_LAYER_COUNT] = {
    230, 120, 40,
};

static lv_obj_t *speedometer_screen;
static gauge_needle_t speedometer_needle;
static lv_obj_t *speedometer_background;
static lv_obj_t *speedometer_glow_layers[SPEEDOMETER_GLOW_LAYER_COUNT];
static lv_obj_t *speedometer_offline_border;
static gauge_spring_t speed_spring;
static atomic_uint_fast16_t target_tenths_mph = ATOMIC_VAR_INIT(0U);
static uint16_t rendered_tenths_mph;
static bool speed_rendered;
static bool graphite_theme;
static uint32_t accent_rgb = 0xEC5C28U;

static side_image_t speedometer_face_image;

static void apply_accent(void)
{
    const lv_color_t color = lv_color_hex(
        graphite_theme ? SPEEDOMETER_GRAPHITE_RGB : accent_rgb);
    for (size_t index = 0; index < SPEEDOMETER_GLOW_LAYER_COUNT; ++index) {
        lv_obj_set_style_arc_color(speedometer_glow_layers[index], color,
                                   LV_PART_INDICATOR);
    }
    lv_obj_set_style_line_color(speedometer_needle.line, color, LV_PART_MAIN);
}

/* 0 MPH at 130 degrees left of 12 o'clock, 260 degree sweep (the face). */
static void needle_set(uint16_t tenths_mph)
{
    gauge_needle_set(&speedometer_needle, 240.0f, 240.0f,
                     SPEEDOMETER_NEEDLE_LENGTH, 0.0f,
                     -130.0f + 260.0f * tenths_mph / SPEEDOMETER_SCALE_MAX);
}

/* Runs every frame; only moves the needle while the speedometer is shown. */
static void speedometer_frame(lv_timer_t *timer)
{
    (void)timer;
    if (lv_screen_active() != speedometer_screen) return;

    const float filtered = gauge_spring_update(
        &speed_spring,
        (float)atomic_load_explicit(&target_tenths_mph, memory_order_relaxed),
        lv_tick_get(), SPEEDOMETER_SPRING_MS);
    const uint16_t tenths_mph = filtered > 0.0f ? (uint16_t)lroundf(filtered) : 0U;
    if (speed_rendered && tenths_mph == rendered_tenths_mph) return;

    for (size_t index = 0; index < SPEEDOMETER_GLOW_LAYER_COUNT; ++index) {
        lv_arc_set_value(speedometer_glow_layers[index], tenths_mph);
    }
    needle_set(tenths_mph);
    rendered_tenths_mph = tenths_mph;
    speed_rendered = true;
}

void side_speedometer_create(lv_obj_t *screen)
{
    speedometer_screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    ESP_ERROR_CHECK(side_image_init(&speedometer_face_image, 480, 480,
                                    SIDE_BLOB(speedo_480_rgb565),
                                    SIDE_BLOB(graphite_speedo_480_rgb565)));
    speedometer_background = lv_image_create(screen);
    lv_image_set_src(speedometer_background, &speedometer_face_image.dsc);
    lv_obj_center(speedometer_background);
    lv_obj_set_clickable(speedometer_background, false);

    for (size_t index = 0; index < SPEEDOMETER_GLOW_LAYER_COUNT; ++index) {
        lv_obj_t *glow = lv_arc_create(screen);
        speedometer_glow_layers[index] = glow;
        lv_obj_set_size(glow, classic_diameters[index],
                        classic_diameters[index]);
        lv_obj_center(glow);
        lv_arc_set_bg_angles(glow, 140, 40);
        lv_arc_set_range(glow, 0, SPEEDOMETER_SCALE_MAX);
        lv_arc_set_value(glow, 0);
        lv_obj_remove_style(glow, NULL, LV_PART_KNOB);
        lv_obj_set_clickable(glow, false);
        lv_obj_set_style_arc_opa(glow, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_arc_width(glow, 6, LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(glow, classic_opacities[index],
                                 LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(glow, true, LV_PART_INDICATOR);
    }

    gauge_needle_init(&speedometer_needle, screen, 5, accent_rgb);
    needle_set(0);
    apply_accent();

    lv_obj_t *hub = lv_obj_create(screen);
    lv_obj_set_size(hub, 60, 60);
    lv_obj_center(hub);
    lv_obj_set_style_radius(hub, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(hub, lv_color_hex(0x0E0E0FU), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(hub, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(hub, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(hub, false);
    lv_obj_set_clickable(hub, false);

    speedometer_offline_border = lv_obj_create(screen);
    lv_obj_set_size(speedometer_offline_border, 472, 472);
    lv_obj_center(speedometer_offline_border);
    lv_obj_set_style_radius(speedometer_offline_border, LV_RADIUS_CIRCLE,
                            LV_PART_MAIN);
    lv_obj_set_style_bg_opa(speedometer_offline_border, LV_OPA_TRANSP,
                            LV_PART_MAIN);
    lv_obj_set_style_border_width(speedometer_offline_border, 6, LV_PART_MAIN);
    lv_obj_set_style_border_color(speedometer_offline_border,
                                  lv_color_hex(0x84868DU), LV_PART_MAIN);
    lv_obj_set_clickable(speedometer_offline_border, false);
    lv_obj_set_hidden(speedometer_offline_border, true);

    lv_timer_create(speedometer_frame, SPEEDOMETER_FRAME_MS, NULL);
}

void side_speedometer_set_graphite(bool graphite)
{
    graphite_theme = graphite;
    side_image_select(&speedometer_face_image, graphite);
    lv_obj_set_hidden(speedometer_needle.line, graphite);
    for (size_t index = 0; index < SPEEDOMETER_GLOW_LAYER_COUNT; ++index) {
        lv_obj_t *glow = speedometer_glow_layers[index];
        const lv_coord_t diameter = graphite ? 424 : classic_diameters[index];
        lv_obj_set_hidden(glow, graphite && index != 0U);
        lv_obj_set_size(glow, diameter, diameter);
        lv_arc_set_bg_angles(glow, graphite ? 135 : 140, graphite ? 45 : 40);
        lv_obj_set_style_arc_width(glow, graphite ? 16 : 6, LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(glow,
                                 graphite ? LV_OPA_COVER
                                          : classic_opacities[index],
                                 LV_PART_INDICATOR);
    }
    apply_accent();
    lv_obj_invalidate(speedometer_background);
}

void side_speedometer_update(uint16_t speed_tenths_kph, bool valid)
{
    uint32_t tenths_mph = 0U;
    if (valid) {
        tenths_mph = (uint32_t)(((uint64_t)speed_tenths_kph * 621371U +
                                 500000U) / 1000000U);
        if (tenths_mph > SPEEDOMETER_SCALE_MAX) {
            tenths_mph = SPEEDOMETER_SCALE_MAX;
        }
    }
    atomic_store_explicit(&target_tenths_mph, (uint16_t)tenths_mph,
                          memory_order_relaxed);
}

void side_speedometer_set_accent(uint32_t rgb)
{
    rgb &= 0x00FFFFFFU;
    if (rgb == accent_rgb) return;
    accent_rgb = rgb;
    apply_accent();
}

void side_speedometer_set_offline(bool offline, uint32_t offline_rgb)
{
    lv_obj_set_style_border_color(speedometer_offline_border,
                                  lv_color_hex(offline_rgb & 0x00FFFFFFU),
                                  LV_PART_MAIN);
    lv_obj_set_hidden(speedometer_offline_border, !offline);
}

#include <math.h>

#include "esp_timer.h"
#include "gauge_filter.h"
#include "side_pages_internal.h"
#include "vehicle_data.h"

/* Civic EX (SD theme): the left display is the stock EK speedometer, the
 * right the fuel and temperature pod. Geometry matches
 * ui-mockups/themes/civic_ex/layout.json (angles there are clockwise from
 * 12 o'clock; LVGL's are from 3 o'clock). */

#define FRAME_MS 16U
#define NEEDLE_FILTER_MS 90.0f
#define NEEDLE_RGB 0xEEEEEAU
#define HUB_RGB 0x0C0C0DU
#define SPEEDO_MAX_TENTHS_MPH 1200

typedef struct {
    lv_obj_t *scale;
    lv_obj_t *needle;
    int32_t length;
    gauge_filter_t filter;
    float target;
    int32_t shown;
} civic_gauge_t;

static lv_obj_t *page_screen;
static lv_obj_t *face;
static lv_obj_t *loading_label;
static bool speedo_display;
static civic_gauge_t speedo;
static civic_gauge_t fuel;
static civic_gauge_t temp;
static lv_image_dsc_t face_image;

static void gauge_create(civic_gauge_t *gauge, int32_t center_x,
                         int32_t center_y, int32_t radius, int32_t rotation,
                         int32_t sweep, int32_t maximum, int32_t length,
                         int32_t width, int32_t hub)
{
    gauge->scale = lv_scale_create(page_screen);
    lv_obj_set_size(gauge->scale, radius * 2, radius * 2);
    lv_obj_set_pos(gauge->scale, center_x - radius, center_y - radius);
    lv_scale_set_mode(gauge->scale, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_range(gauge->scale, 0, maximum);
    lv_scale_set_angle_range(gauge->scale, sweep);
    lv_scale_set_rotation(gauge->scale, rotation);
    lv_scale_set_total_tick_count(gauge->scale, 0);
    lv_scale_set_label_show(gauge->scale, false);
    lv_obj_set_style_bg_opa(gauge->scale, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(gauge->scale, 0, LV_PART_MAIN);
    lv_obj_set_clickable(gauge->scale, false);
    gauge->needle = lv_line_create(gauge->scale);
    lv_obj_set_style_line_width(gauge->needle, width, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(gauge->needle, true, LV_PART_MAIN);
    lv_obj_set_style_line_color(gauge->needle, lv_color_hex(NEEDLE_RGB),
                                LV_PART_MAIN);
    gauge->length = length;
    gauge->shown = -1;
    lv_scale_set_line_needle_value(gauge->scale, gauge->needle, length, 0);

    lv_obj_t *cap = lv_obj_create(page_screen);
    lv_obj_remove_style_all(cap);
    lv_obj_set_size(cap, hub, hub);
    lv_obj_set_pos(cap, center_x - hub / 2, center_y - hub / 2);
    lv_obj_set_style_radius(cap, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(cap, lv_color_hex(HUB_RGB), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_t *shine = lv_obj_create(cap);
    lv_obj_remove_style_all(shine);
    lv_obj_set_size(shine, hub / 3, hub / 5);
    lv_obj_set_pos(shine, hub / 4, hub / 6);
    lv_obj_set_style_radius(shine, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(shine, lv_color_hex(0x2E2E33), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(shine, LV_OPA_COVER, LV_PART_MAIN);
}

static void gauge_frame(civic_gauge_t *gauge, uint32_t now_ms)
{
    if (!gauge->scale) return;
    const int32_t value = (int32_t)lroundf(gauge_filter_update(
        &gauge->filter, gauge->target, now_ms, NEEDLE_FILTER_MS));
    if (value == gauge->shown) return;
    lv_scale_set_line_needle_value(gauge->scale, gauge->needle, gauge->length,
                                   value);
    gauge->shown = value;
}

static void civic_frame(lv_timer_t *timer)
{
    (void)timer;
    if (lv_screen_active() != page_screen) return;
    const uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    gauge_frame(&speedo, now_ms);
    gauge_frame(&fuel, now_ms);
    gauge_frame(&temp, now_ms);
}

/* Honda's gauge sits mid-scale across the normal range. */
static float temp_level(int16_t tenths_c)
{
    const float c = (float)tenths_c / 10.0f;
    if (c <= 40.0f) return 0.0f;
    if (c < 75.0f) return (c - 40.0f) / 35.0f * 45.0f;
    if (c <= 105.0f) return 45.0f + (c - 75.0f) / 30.0f * 10.0f;
    if (c < 125.0f) return 55.0f + (c - 105.0f) / 20.0f * 45.0f;
    return 100.0f;
}

lv_obj_t *civic_page_create(cluster_display_target_t display)
{
    page_screen = lv_obj_create(NULL);
    speedo_display = display == CLUSTER_DISPLAY_LEFT;
    lv_obj_set_style_bg_color(page_screen, lv_color_hex(0x2A2A2E), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(page_screen, LV_OPA_COVER, LV_PART_MAIN);
    face = lv_image_create(page_screen);
    lv_obj_set_pos(face, 0, 0);
    lv_obj_set_clickable(face, false);
    loading_label = side_pages_label_create(page_screen, "LOADING THEME",
                                            &lv_font_montserrat_14, 0xF2F2EE);
    lv_obj_align(loading_label, LV_ALIGN_CENTER, 0, -90);

    if (speedo_display) {
        /* 0 MPH 128 degrees left of 12 o'clock, 256 degree sweep. */
        gauge_create(&speedo, 240, 240, 240, 142, 256, SPEEDO_MAX_TENTHS_MPH,
                     196, 9, 58);
    } else {
        /* Fuel: F at 40, E at 140 degrees right of 12 o'clock (drawn as
         * 100 - percent). Temp: C at 140, H at 40 degrees to the left. */
        gauge_create(&fuel, 104, 244, 100, 310, 100, 100, 92, 6, 30);
        gauge_create(&temp, 376, 244, 100, 130, 100, 100, 92, 6, 30);
        fuel.target = 100.0f; /* empty until data arrives */
    }
    lv_timer_create(civic_frame, FRAME_MS, NULL);
    return page_screen;
}

const char *civic_page_face_name(void)
{
    return speedo_display ? "speedo_480.rgb565" : "fueltemp_480.rgb565";
}

void civic_page_set_face(const uint8_t *pixels)
{
    face_image = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RGB565,
            .w = 480,
            .h = 480,
            .stride = 960,
        },
        .data_size = 480U * 480U * 2U,
        .data = pixels,
    };
    lv_image_set_src(face, &face_image);
    lv_obj_set_hidden(loading_label, true);
}

void civic_page_update(const cluster_vehicle_fast_t *vehicle)
{
    const uint32_t valid = vehicle->valid_channels;
    if (speedo_display) {
        float mph = 0.0f;
        if (vehicle_data_channel_valid(valid, VEHICLE_DATA_SPEED)) {
            mph = (float)vehicle->speed_tenths_kph * 0.621371f;
        }
        speedo.target = mph > SPEEDO_MAX_TENTHS_MPH ? SPEEDO_MAX_TENTHS_MPH : mph;
        return;
    }
    float percent = 0.0f;
    if (vehicle_data_channel_valid(valid, VEHICLE_DATA_FUEL_LEVEL)) {
        percent = (float)vehicle->fuel_level_tenths_percent / 10.0f;
        if (percent > 100.0f) percent = 100.0f;
    }
    fuel.target = 100.0f - percent;
    temp.target = vehicle_data_channel_valid(valid, VEHICLE_DATA_COOLANT_TEMP)
        ? temp_level(vehicle->coolant_tenths_c) : 0.0f;
}

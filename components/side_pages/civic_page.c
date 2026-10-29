#include <math.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "gauge_filter.h"
#include "side_image.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "side_pages_internal.h"
#include "vehicle_data.h"

/* Civic EX (SD theme): the left display is the stock EK speedometer, the
 * right the fuel and temperature pod. Hubs are printed on the faces; the
 * needles are drawn over them with a short tail through the hub. Geometry
 * is ui-mockups/themes/civic_ex/layout.json (degrees clockwise from 12). */

#define FRAME_MS 16U
#define NEEDLE_FILTER_MS 90.0f
#define NEEDLE_RGB 0xEEEEEAU
#define FACE_BYTES (480U * 480U * 2U)
#define SPEEDO_MAX_TENTHS_MPH 1200.0f

typedef struct {
    lv_obj_t *line;
    lv_point_precise_t points[2];
    float pivot_x, pivot_y;
    float length, tail;
    float start_deg, sweep_deg; /* angle = start + sweep * value / maximum */
    float maximum;
    gauge_filter_t filter;
    float target;
    int32_t shown; /* tenths of a degree last drawn */
} civic_gauge_t;

static lv_obj_t *page_screen;
static lv_obj_t *face;
static lv_obj_t *loading_label;
static bool speedo_display;
static civic_gauge_t speedo;
static civic_gauge_t fuel;
static civic_gauge_t temp;
static lv_image_dsc_t face_image;
static const uint8_t *face_original; /* as loaded; the shown copy is boosted */
static uint8_t *face_shown;

static void gauge_create(civic_gauge_t *gauge, float x, float y, float length,
                         float tail, float start_deg, float sweep_deg,
                         float maximum, int32_t width)
{
    *gauge = (civic_gauge_t){
        .pivot_x = x, .pivot_y = y, .length = length, .tail = tail,
        .start_deg = start_deg, .sweep_deg = sweep_deg, .maximum = maximum,
        .shown = INT32_MIN,
    };
    gauge->line = lv_line_create(page_screen);
    lv_obj_set_pos(gauge->line, 0, 0);
    lv_obj_set_size(gauge->line, 480, 480);
    lv_obj_set_style_line_width(gauge->line, width, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(gauge->line, true, LV_PART_MAIN);
    lv_obj_set_style_line_color(gauge->line, lv_color_hex(NEEDLE_RGB),
                                LV_PART_MAIN);
    lv_obj_set_clickable(gauge->line, false);
}

static void gauge_frame(civic_gauge_t *gauge, uint32_t now_ms)
{
    if (!gauge->line) return;
    float value = gauge_filter_update(&gauge->filter, gauge->target, now_ms,
                                      NEEDLE_FILTER_MS);
    if (value < 0.0f) value = 0.0f;
    if (value > gauge->maximum) value = gauge->maximum;
    const float degrees = gauge->start_deg +
                          gauge->sweep_deg * value / gauge->maximum;
    const int32_t tenths = (int32_t)lroundf(degrees * 10.0f);
    if (tenths == gauge->shown) return;
    gauge->shown = tenths;
    const float radians = (degrees - 90.0f) * (float)M_PI / 180.0f;
    const float dx = cosf(radians), dy = sinf(radians);
    gauge->points[0] = (lv_point_precise_t){gauge->pivot_x - dx * gauge->tail,
                                            gauge->pivot_y - dy * gauge->tail};
    gauge->points[1] = (lv_point_precise_t){gauge->pivot_x + dx * gauge->length,
                                            gauge->pivot_y + dy * gauge->length};
    lv_line_set_points(gauge->line, gauge->points, 2);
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
        /* 0-120 MPH from 128 degrees left of 12 to 128 right. */
        gauge_create(&speedo, 240, 240, 234, 50, -128, 256,
                     SPEEDO_MAX_TENTHS_MPH, 9);
    } else {
        /* Fuel: F at 34, E at 146 degrees, right of its hub (drawn as the
         * empty fraction). Temp: C at -146, H at -34, left of its hub. */
        gauge_create(&fuel, 84, 240, 136, 26, 34, 112, 100, 7);
        gauge_create(&temp, 396, 240, 136, 26, -146, 112, 100, 7);
        fuel.target = 100.0f; /* empty until data arrives */
    }
    lv_timer_create(civic_frame, FRAME_MS, NULL);
    return page_screen;
}

const char *civic_page_face_name(void)
{
    return speedo_display ? "speedo_480.rgb565" : "fueltemp_480.rgb565";
}

/* Shows the face with the current side-display boost applied. */
void civic_page_refresh_boost(void)
{
    if (!face_original) return;
    if (!face_shown) {
        face_shown = heap_caps_malloc(FACE_BYTES, MALLOC_CAP_SPIRAM);
        if (!face_shown) return;
    }
    memcpy(face_shown, face_original, FACE_BYTES);
    side_image_boost_pixels(face_shown, FACE_BYTES);
    lv_image_cache_drop(&face_image);
    lv_obj_invalidate(face);
}

void civic_page_set_face(const uint8_t *pixels)
{
    face_original = pixels;
    civic_page_refresh_boost();
    face_image = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RGB565,
            .w = 480,
            .h = 480,
            .stride = 960,
        },
        .data_size = FACE_BYTES,
        .data = face_shown ? face_shown : pixels,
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
        speedo.target = mph;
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

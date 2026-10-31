#include <math.h>
#include <string.h>

#include "civic_ek.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "gauge_filter.h"
#include "gauge_needle.h"
#include "side_image.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "side_pages_internal.h"
#include "vehicle_data.h"

/* Civic EK (SD theme): the left display is the trim's speedometer (or, in
 * the swapped layout, its tach), the right the fuel and temperature pod. Hubs are printed on the faces; the
 * needles are drawn over them with a short tail through the hub. Geometry
 * per trim is in civic_ek.h (degrees clockwise from 12).
 *
 * The swapped tach takes the shift-stage and redline needle colours (and
 * flash) from the engine settings, as the centre's tach does. The right
 * display adds a VTEC badge that fades in above the pods at the VTEC point
 * and a shift light below them. */

#define FRAME_MS 16U
#define NEEDLE_FILTER_MS 90.0f
#define SPEEDO_SPRING_MS 110.0f /* see gauge_spring_t */
#define FACE_BYTES (480U * 480U * 2U)
#define REDLINE_FLASH_PERIOD_MS 100U
#define VTEC_Y 92                /* badge and lamp sit evenly about the hubs */
#define SHIFT_LAMP_Y 388
#define SHIFT_LAMP_WIDTH 176
#define SHIFT_LAMP_HEIGHT 30
#define VTEC_FADE_IN_MS 120U
#define VTEC_FADE_OUT_MS 300U
#define VTEC_HYSTERESIS_RPM 150U

extern const uint16_t vtec_badge_width;
extern const uint16_t vtec_badge_height;
extern const uint8_t vtec_badge_argb8888[];

typedef struct {
    gauge_needle_t needle;
    bool created;
    float pivot_x, pivot_y;
    float length, tail;
    float start_deg, sweep_deg; /* angle = start + sweep * value / maximum */
    float maximum;
    gauge_filter_t filter;
    gauge_spring_t spring; /* used instead of filter when springy */
    bool springy;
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

static const civic_ek_trim_t *trim;
static bool swap; /* the left display shows the tach */

static cluster_left_settings_t engine; /* only the engine fields are used */
static bool engine_known;
static uint16_t rpm_now;
static uint32_t needle_rgb_shown;
static lv_obj_t *vtec_badge;
static lv_image_dsc_t vtec_image;
static bool vtec_on;
static lv_obj_t *shift_lamp;
static uint32_t lamp_rgb_shown = UINT32_MAX;

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* The redline blinks (when enabled): false during the off half. */
static bool flash_lit(uint16_t rpm)
{
    return rpm < engine.redline_rpm || !engine.redline_flash ||
           ((now_ms() / REDLINE_FLASH_PERIOD_MS) & 1U) == 0U;
}

/* The highest shift stage reached (the last stage's colour at the
 * redline), or below when under the first stage. */
static uint32_t shift_rgb(uint16_t rpm, uint32_t below)
{
    uint32_t rgb = below;
    for (size_t stage = 0; stage < CLUSTER_SIDE_SHIFT_STAGE_COUNT; ++stage) {
        if (rpm >= engine.shift_stage_rpm[stage]) {
            rgb = engine.shift_stage_rgb[stage];
        }
    }
    return rgb;
}

static void gauge_create(civic_gauge_t *gauge, float x, float y, float length,
                         float tail, float start_deg, float sweep_deg,
                         float maximum, int32_t width)
{
    *gauge = (civic_gauge_t){
        .created = true,
        .pivot_x = x, .pivot_y = y, .length = length, .tail = tail,
        .start_deg = start_deg, .sweep_deg = sweep_deg, .maximum = maximum,
        .shown = INT32_MIN,
    };
    gauge_needle_init(&gauge->needle, page_screen, width, trim->needle_rgb);
}

/* Takes the trim's needle colour and redraws the needle on the next frame. */
static void gauge_restyle(civic_gauge_t *gauge)
{
    if (!gauge->created) return;
    lv_obj_set_style_line_color(gauge->needle.line,
                                lv_color_hex(trim->needle_rgb), LV_PART_MAIN);
    gauge->shown = INT32_MIN;
}

static void gauge_frame(civic_gauge_t *gauge, uint32_t now_ms)
{
    if (!gauge->created) return;
    float value = gauge->springy
        ? gauge_spring_update(&gauge->spring, gauge->target, now_ms,
                              SPEEDO_SPRING_MS)
        : gauge_filter_update(&gauge->filter, gauge->target, now_ms,
                              NEEDLE_FILTER_MS);
    if (value < 0.0f) value = 0.0f;
    if (value > gauge->maximum) value = gauge->maximum;
    const float degrees = gauge->start_deg +
                          gauge->sweep_deg * value / gauge->maximum;
    const int32_t tenths = (int32_t)lroundf(degrees * 10.0f);
    if (tenths == gauge->shown) return;
    gauge->shown = tenths;
    gauge_needle_set(&gauge->needle, gauge->pivot_x, gauge->pivot_y,
                     gauge->length, gauge->tail, degrees);
}

static void needle_color_frame(void)
{
    uint32_t rgb = trim->needle_rgb;
    if (swap && engine_known && flash_lit(rpm_now)) {
        rgb = shift_rgb(rpm_now, trim->needle_rgb);
        if (rpm_now >= engine.redline_rpm) rgb = engine.critical_rgb;
    }
    if (rgb == needle_rgb_shown) return;
    needle_rgb_shown = rgb;
    lv_obj_set_style_line_color(speedo.needle.line, lv_color_hex(rgb),
                                LV_PART_MAIN);
}

static void vtec_fade(void *object, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)object, (lv_opa_t)value, LV_PART_MAIN);
}

static void vtec_frame(void)
{
    const bool on = engine_known && engine.vtec_rpm > 0U &&
        (vtec_on ? rpm_now + VTEC_HYSTERESIS_RPM >= engine.vtec_rpm
                 : rpm_now >= engine.vtec_rpm);
    if (on == vtec_on) return;
    vtec_on = on;
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, vtec_badge);
    lv_anim_set_exec_cb(&anim, vtec_fade);
    lv_anim_set_values(&anim, lv_obj_get_style_opa(vtec_badge, LV_PART_MAIN),
                       on ? LV_OPA_COVER : LV_OPA_TRANSP);
    lv_anim_set_duration(&anim, on ? VTEC_FADE_IN_MS : VTEC_FADE_OUT_MS);
    lv_anim_start(&anim);
}

/* Lit in the shift stage's colour from the first stage; blinks at the
 * redline with the flash setting. Hidden while unlit. */
static void lamp_frame(void)
{
    const bool lit = engine_known && engine.shift_light_enabled &&
                     rpm_now >= engine.shift_stage_rpm[0] && flash_lit(rpm_now);
    const uint32_t rgb = lit ? shift_rgb(rpm_now, 0U) : 0U;
    if (rgb == lamp_rgb_shown) return;
    lamp_rgb_shown = rgb;
    lv_obj_set_hidden(shift_lamp, !lit);
    const lv_opa_t glow =
        (lv_opa_t)(engine.shift_light_brightness * 255U / 100U);
    lv_obj_set_style_bg_color(shift_lamp, lv_color_hex(lit ? rgb : 0x171719U),
                              LV_PART_MAIN);
    lv_obj_set_style_border_color(shift_lamp,
                                  lv_color_hex(lit ? rgb : 0x4A4A4DU),
                                  LV_PART_MAIN);
    lv_obj_set_style_bg_opa(shift_lamp, lit ? glow : LV_OPA_COVER,
                            LV_PART_MAIN);
    lv_obj_set_style_shadow_color(shift_lamp, lv_color_hex(rgb), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(shift_lamp, lit ? 28 : 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(shift_lamp, lit ? glow : LV_OPA_TRANSP,
                                LV_PART_MAIN);
}

static void civic_frame(lv_timer_t *timer)
{
    (void)timer;
    if (lv_screen_active() != page_screen) return;
    const uint32_t now = now_ms();
    gauge_frame(&speedo, now);
    gauge_frame(&fuel, now);
    gauge_frame(&temp, now);
    if (speedo.created) {
        needle_color_frame();
    } else {
        vtec_frame();
        lamp_frame();
    }
}

/* VTEC badge (faded out) and shift lamp, centred above and below the pods. */
static void right_extras_create(void)
{
    const size_t bytes = (size_t)vtec_badge_width * vtec_badge_height * 4U;
    /* Copied to PSRAM: drawing straight from flash starves the panel. */
    uint8_t *pixels = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (pixels) memcpy(pixels, vtec_badge_argb8888, bytes);
    vtec_image = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_ARGB8888,
            .w = vtec_badge_width,
            .h = vtec_badge_height,
            .stride = vtec_badge_width * 4U,
        },
        .data_size = bytes,
        .data = pixels ? pixels : vtec_badge_argb8888,
    };
    vtec_badge = lv_image_create(page_screen);
    lv_image_set_src(vtec_badge, &vtec_image);
    lv_obj_align(vtec_badge, LV_ALIGN_CENTER, 0, VTEC_Y - 240);
    lv_obj_set_style_opa(vtec_badge, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_clickable(vtec_badge, false);

    shift_lamp = lv_obj_create(page_screen);
    lv_obj_set_size(shift_lamp, SHIFT_LAMP_WIDTH, SHIFT_LAMP_HEIGHT);
    lv_obj_align(shift_lamp, LV_ALIGN_CENTER, 0, SHIFT_LAMP_Y - 240);
    lv_obj_set_style_radius(shift_lamp, SHIFT_LAMP_HEIGHT / 2, LV_PART_MAIN);
    lv_obj_set_style_border_width(shift_lamp, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_all(shift_lamp, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(shift_lamp, false);
    lv_obj_set_clickable(shift_lamp, false);
    lamp_frame();
}

/* Empty at 60 F, rising to dead centre at 180 F, held there through normal
 * running until 199 F, then up to full at 225 F. */
static float temp_level(int16_t tenths_c)
{
    const float f = (float)side_tenths_c_to_tenths_f(tenths_c) / 10.0f;
    if (f <= 60.0f) return 0.0f;
    if (f <= 180.0f) return (f - 60.0f) / 120.0f * 50.0f;
    if (f < 199.0f) return 50.0f;
    if (f < 225.0f) return 50.0f + (f - 199.0f) / 26.0f * 50.0f;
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

    trim = civic_ek_trim(0U);
    if (speedo_display) {
        gauge_create(&speedo, 240, 240, trim->speedo_length, trim->speedo_tail,
                     trim->speedo_start_deg, trim->speedo_sweep_deg,
                     trim->speedo_max_mph * 10.0f, 9);
        speedo.springy = true; /* speed comes in whole km/h steps */
    } else {
        /* Fuel is drawn as the empty fraction (F at the top of its scale). */
        gauge_create(&fuel, CIVIC_EK_FUEL_X, CIVIC_EK_POD_Y, CIVIC_EK_POD_LENGTH,
                     CIVIC_EK_POD_TAIL, 34, 112, 100, 7);
        gauge_create(&temp, CIVIC_EK_TEMP_X, CIVIC_EK_POD_Y, CIVIC_EK_POD_LENGTH,
                     CIVIC_EK_POD_TAIL, -146, 112, 100, 7);
        fuel.target = 100.0f; /* empty until data arrives */
        right_extras_create();
    }
    lv_timer_create(civic_frame, FRAME_MS, NULL);
    return page_screen;
}

void civic_page_set_layout(uint8_t index, bool swapped)
{
    trim = civic_ek_trim(index);
    swap = swapped;
    if (speedo.created && swap) {
        /* The tach face drawn at 480: its 800 px geometry scaled down. */
        const float scale = 480.0f / 800.0f;
        speedo.length = trim->tach_length * scale;
        speedo.tail = trim->tach_tail * scale;
        speedo.start_deg = trim->tach_start_deg;
        speedo.sweep_deg = trim->tach_sweep_deg;
        speedo.maximum = trim->rpm_max;
    } else if (speedo.created) {
        speedo.length = trim->speedo_length;
        speedo.tail = trim->speedo_tail;
        speedo.start_deg = trim->speedo_start_deg;
        speedo.sweep_deg = trim->speedo_sweep_deg;
        speedo.maximum = trim->speedo_max_mph * 10.0f;
    }
    gauge_restyle(&speedo);
    gauge_restyle(&fuel);
    gauge_restyle(&temp);
    needle_rgb_shown = trim->needle_rgb;
}

void civic_page_apply_settings(const cluster_left_settings_t *settings)
{
    engine = *settings;
    engine_known = true;
    lamp_rgb_shown = UINT32_MAX; /* the brightness may have changed */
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
    const uint8_t *previous = face_original;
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
    if (previous) heap_caps_free((void *)previous); /* the last trim's face */
}

void civic_page_update(const cluster_vehicle_fast_t *vehicle)
{
    const uint32_t valid = vehicle->valid_channels;
    rpm_now = vehicle_data_channel_valid(valid, VEHICLE_DATA_RPM)
        ? vehicle->rpm : 0U;
    if (speedo_display && swap) {
        speedo.target = vehicle_data_channel_valid(valid, VEHICLE_DATA_RPM)
            ? (float)vehicle->rpm : 0.0f;
        return;
    }
    if (speedo_display) {
        float mph = 0.0f;
        if (vehicle_data_channel_valid(valid, VEHICLE_DATA_SPEED)) {
            mph = (float)vehicle->speed_tenths_kph * 0.621371f; /* tenths */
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

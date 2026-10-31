#include <math.h>
#include <string.h>
#include <time.h>

#include "audi_lcd.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "gauge_filter.h"
#include "gauge_needle.h"
#include "side_image.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "side_pages_internal.h"
#include "vehicle_data.h"

/* Audi A4 B6 (SD theme): the left display is the tach, the right the
 * speedometer, each with the maroon LCD at the foot of the dial. The faces
 * (ui-mockups/themes/audi_b6) print the LCD's ghost segments; the lit
 * digits are drawn over them: the clock and date under the tach, trip A
 * and the odometer under the speedo, in miles. The needle is the lit B6
 * red, under a black cap. */

#define FRAME_MS 16U
#define NEEDLE_FILTER_MS 90.0f
#define SPEEDO_SPRING_MS 110.0f
#define FACE_BYTES (480U * 480U * 2U)
#define NEEDLE_RGB 0xFF3042U
#define LCD_ON_RGB 0xFF3A28U
#define TACH_MAX_RPM 8000.0f
#define SPEEDO_MAX_TENTHS_MPH 1600.0f
#define SWEEP_START_DEG -125.0f
#define SWEEP_DEG 250.0f
#define NEEDLE_LENGTH 205.0f
#define NEEDLE_TAIL 22.0f
#define CAP_RADIUS 26
#define METRES_PER_MILE 1609.344
#define BLANK 0xFFU

static lv_obj_t *page_screen;
static lv_obj_t *face;
static lv_obj_t *loading_label;
static bool tach_display;
static gauge_needle_t needle;
static gauge_filter_t filter;
static gauge_spring_t spring;
static float target;
static int32_t shown = INT32_MIN; /* tenths of a degree last drawn */
static lv_image_dsc_t face_image;
static const uint8_t *face_original;
static uint8_t *face_shown;

/* Every digit cell of both fields: an image showing one glyph, or hidden. */
typedef struct {
    const audi_field_t *field;
    lv_obj_t *cells[10];
    uint8_t shown[10];
} lcd_field_t;

static lcd_field_t fields[2];
static lv_image_dsc_t glyph_images[2][11]; /* per field's glyph set */

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* A8 glyphs copied to PSRAM: drawing straight from flash starves the panel. */
static void glyphs_load(lv_image_dsc_t images[11], const audi_glyph_set_t *set)
{
    const size_t bytes = (size_t)set->width * set->height;
    for (size_t index = 0; index < 11U; ++index) {
        uint8_t *pixels = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
        if (pixels) memcpy(pixels, set->glyphs[index], bytes);
        images[index] = (lv_image_dsc_t){
            .header = {
                .magic = LV_IMAGE_HEADER_MAGIC,
                .cf = LV_COLOR_FORMAT_A8,
                .w = set->width,
                .h = set->height,
                .stride = set->width,
            },
            .data_size = bytes,
            .data = pixels ? pixels : set->glyphs[index],
        };
    }
}

static void field_create(lcd_field_t *lcd, const audi_field_t *field,
                         lv_image_dsc_t images[11])
{
    lcd->field = field;
    glyphs_load(images, field->set);
    for (size_t index = 0; index < field->count; ++index) {
        lv_obj_t *cell = lv_image_create(page_screen);
        lv_obj_set_pos(cell, field->x[index], field->y);
        lv_obj_set_style_image_recolor(cell, lv_color_hex(LCD_ON_RGB), LV_PART_MAIN);
        lv_obj_set_style_image_recolor_opa(cell, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_clickable(cell, false);
        lv_obj_set_hidden(cell, true);
        lcd->cells[index] = cell;
        lcd->shown[index] = BLANK;
    }
}

/* Shows glyph indices (BLANK hides the cell), only where they changed. */
static void field_show(lcd_field_t *lcd, const uint8_t *glyphs,
                       lv_image_dsc_t images[11])
{
    for (size_t index = 0; index < lcd->field->count; ++index) {
        if (glyphs[index] == lcd->shown[index]) continue;
        lcd->shown[index] = glyphs[index];
        lv_obj_set_hidden(lcd->cells[index], glyphs[index] == BLANK);
        if (glyphs[index] != BLANK) {
            lv_image_set_src(lcd->cells[index], &images[glyphs[index]]);
        }
    }
}

/* value right-aligned in count cells, at least min_digits shown (leading
 * zeros), blanks before. */
static void digits_of(uint32_t value, size_t count, size_t min_digits, uint8_t *out)
{
    for (size_t index = count; index-- > 0;) {
        const size_t place = count - 1U - index;
        out[index] = (value > 0U || place < min_digits) ? (uint8_t)(value % 10U) : BLANK;
        value /= 10U;
    }
}

static void minus_all(size_t count, uint8_t *out)
{
    for (size_t index = 0; index < count; ++index) out[index] = AUDI_GLYPH_MINUS;
}

/* Tach: the 12-hour clock and the date as M.DD.YYYY, dashes until the
 * phone has set the clock. */
static void tach_lcd(uint32_t local_time_s)
{
    uint8_t clock[4], date[8];
    if (local_time_s == 0U) {
        minus_all(4, clock);
        minus_all(8, date);
    } else {
        const time_t seconds = (time_t)local_time_s;
        struct tm when;
        gmtime_r(&seconds, &when); /* already shifted to local time */
        const unsigned hour = when.tm_hour % 12 == 0 ? 12U : (unsigned)(when.tm_hour % 12);
        digits_of(hour * 100U + (unsigned)when.tm_min, 4, 3, clock);
        digits_of((unsigned)(when.tm_mon + 1), 2, 1, date);
        digits_of((unsigned)when.tm_mday, 2, 2, &date[2]);
        digits_of((unsigned)(when.tm_year + 1900), 4, 4, &date[4]);
    }
    field_show(&fields[AUDI_TACH_CLOCK], clock, glyph_images[AUDI_TACH_CLOCK]);
    field_show(&fields[AUDI_TACH_DATE], date, glyph_images[AUDI_TACH_DATE]);
}

/* Speedo: trip A in tenths of a mile (wraps at 999.9) and whole miles. */
static void speedo_lcd(uint32_t trip_m, uint32_t odometer_m)
{
    uint8_t trip[4], odo[6];
    const uint32_t trip_tenths = (uint32_t)(trip_m * 10.0 / METRES_PER_MILE) % 10000U;
    digits_of(trip_tenths, 4, 2, trip);
    digits_of((uint32_t)(odometer_m / METRES_PER_MILE) % 1000000U, 6, 1, odo);
    field_show(&fields[AUDI_SPEEDO_TRIP], trip, glyph_images[AUDI_SPEEDO_TRIP]);
    field_show(&fields[AUDI_SPEEDO_ODO], odo, glyph_images[AUDI_SPEEDO_ODO]);
}

static void audi_frame(lv_timer_t *timer)
{
    (void)timer;
    if (lv_screen_active() != page_screen) return;
    const uint32_t now = now_ms();
    const float maximum = tach_display ? TACH_MAX_RPM : SPEEDO_MAX_TENTHS_MPH;
    float value = tach_display
        ? gauge_filter_update(&filter, target, now, NEEDLE_FILTER_MS)
        : gauge_spring_update(&spring, target, now, SPEEDO_SPRING_MS);
    if (value < 0.0f) value = 0.0f;
    if (value > maximum) value = maximum;
    const float degrees = SWEEP_START_DEG + SWEEP_DEG * value / maximum;
    const int32_t tenths = (int32_t)lroundf(degrees * 10.0f);
    if (tenths == shown) return;
    shown = tenths;
    gauge_needle_set(&needle, 240.0f, 240.0f, NEEDLE_LENGTH, NEEDLE_TAIL, degrees);
}

lv_obj_t *audi_page_create(cluster_display_target_t display)
{
    page_screen = lv_obj_create(NULL);
    tach_display = display == CLUSTER_DISPLAY_LEFT;
    lv_obj_set_style_bg_color(page_screen, lv_color_hex(0x0A0A0B), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(page_screen, LV_OPA_COVER, LV_PART_MAIN);
    face = lv_image_create(page_screen);
    lv_obj_set_pos(face, 0, 0);
    lv_obj_set_clickable(face, false);
    loading_label = side_pages_label_create(page_screen, "LOADING THEME",
                                            &lv_font_montserrat_14, 0xF2F2EE);
    lv_obj_align(loading_label, LV_ALIGN_CENTER, 0, -90);

    const audi_field_t *layout = tach_display ? audi_tach_fields : audi_speedo_fields;
    for (size_t index = 0; index < 2U; ++index) {
        field_create(&fields[index], &layout[index], glyph_images[index]);
    }
    gauge_needle_init(&needle, page_screen, 9, NEEDLE_RGB);
    lv_obj_t *cap = lv_obj_create(page_screen);
    lv_obj_remove_style_all(cap);
    lv_obj_set_size(cap, CAP_RADIUS * 2, CAP_RADIUS * 2);
    lv_obj_set_pos(cap, 240 - CAP_RADIUS, 240 - CAP_RADIUS);
    lv_obj_set_style_radius(cap, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(cap, lv_color_hex(0x101012), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(cap, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(cap, lv_color_hex(0x3A3A3E), LV_PART_MAIN);
    lv_obj_set_style_border_width(cap, 3, LV_PART_MAIN);
    lv_obj_set_clickable(cap, false);
    if (tach_display) {
        tach_lcd(0U);
    } else {
        speedo_lcd(0U, 0U);
    }
    lv_timer_create(audi_frame, FRAME_MS, NULL);
    return page_screen;
}

/* Shows the face with the current side-display boost applied. */
void audi_page_refresh_boost(void)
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

void audi_page_set_face(const uint8_t *pixels)
{
    const uint8_t *previous = face_original;
    face_original = pixels;
    audi_page_refresh_boost();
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
    if (previous) heap_caps_free((void *)previous);
}

void audi_page_update(const cluster_vehicle_fast_t *vehicle)
{
    const uint32_t valid = vehicle->valid_channels;
    if (tach_display) {
        target = vehicle_data_channel_valid(valid, VEHICLE_DATA_RPM)
            ? (float)vehicle->rpm : 0.0f;
        tach_lcd(vehicle->local_time_s);
        return;
    }
    target = vehicle_data_channel_valid(valid, VEHICLE_DATA_SPEED)
        ? (float)vehicle->speed_tenths_kph * 0.621371f : 0.0f; /* tenths of mph */
    speedo_lcd(vehicle->trip_m, vehicle->odometer_m);
}

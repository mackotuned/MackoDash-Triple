#include "audi_dis.h"

#include <stdio.h>
#include <string.h>

#include "audi_dis_assets.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "theme_service.h"

/* The B6 DIS: a maroon dot-matrix LCD in a grey frame on black. The frame
 * is the face (audi_b6/dis_800.rgb565 on the SD card); the text, rules and
 * icons sit in the LCD, and a tiled grid in the LCD colour over them cuts
 * everything into dots. With nothing wrong it shows the B6's pages in turn;
 * a live warning (shift, coolant, battery, fuel) holds its own page.
 * Layout from ui-mockups/themes/audi_b6/src/make_audi_b6.py. */

#define FACE_FOLDER "audi_b6"
#define FACE_FILE "dis_800.rgb565"
#define LCD_X 220
#define LCD_Y 170
#define LCD_W 360
#define LCD_H 460
#define LCD_RED 0xFF3A28U
#define LCD_ORANGE 0xFF9614U
#define PAGE_MS 4000U
#define LOAD_RETRY_MS 2000U
#define REDLINE_FLASH_MS 100U
#define LOW_FUEL_TENTHS_PERCENT 100U
#define LINE_COUNT 5U

LV_FONT_DECLARE(audi_dis_46);
LV_FONT_DECLARE(audi_dis_60);

typedef enum {
    PAGE_FUEL_COOLANT = 0,
    PAGE_SENSOR_BRAKE,
    PAGE_CLUTCH,
    PAGE_INFO,
    PAGE_CYCLE_COUNT,
    PAGE_WARN_SHIFT = PAGE_CYCLE_COUNT,
    PAGE_WARN_COOLANT,
    PAGE_WARN_BATTERY,
    PAGE_WARN_FUEL,
} dis_page_t;

static struct {
    lv_obj_t *layer;
    lv_obj_t *face;
    lv_obj_t *lcd;
    lv_obj_t *icons[2];
    lv_image_dsc_t icon_images[2];
    const audi_dis_icon_t *icon_shown[2]; /* NULL: hidden */
    uint32_t icon_rgb[2];
    int32_t icon_y[2];
    lv_obj_t *rules[2];
    int32_t rule_y[2]; /* -1: hidden */
    lv_obj_t *lines[LINE_COUNT];
    const lv_font_t *line_font[LINE_COUNT]; /* NULL: hidden */
    uint32_t line_rgb[LINE_COUNT];
    int32_t line_y[LINE_COUNT];
    lv_image_dsc_t face_image;
    lv_image_dsc_t dot_image;
    bool loaded;
    bool active;
    int page; /* shown page, -1 before the first */
    char text[LINE_COUNT][24];
} dis = {.page = -1, .rule_y = {-1, -1}};

/* The icons' pixels, copied to PSRAM once (drawing from flash starves the
 * panel). */
static struct {
    const audi_dis_icon_t *icon;
    const uint8_t *pixels;
} icon_pixels[5];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* A8 icons copied to PSRAM once: drawing from flash starves the panel. */
static const void *psram_copy(const void *data, size_t bytes)
{
    void *copy = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
    if (!copy) return data;
    memcpy(copy, data, bytes);
    return copy;
}

static const uint8_t *icon_data(const audi_dis_icon_t *icon)
{
    for (size_t index = 0; index < sizeof(icon_pixels) / sizeof(icon_pixels[0]); ++index) {
        if (icon_pixels[index].icon == icon) return icon_pixels[index].pixels;
    }
    return icon->a8;
}

static void icon_show(size_t slot, const audi_dis_icon_t *icon, uint32_t rgb, int32_t y_center)
{
    lv_obj_t *object = dis.icons[slot];
    if (icon == dis.icon_shown[slot] && (!icon || (rgb == dis.icon_rgb[slot] &&
                                                   y_center == dis.icon_y[slot]))) {
        return;
    }
    dis.icon_shown[slot] = icon;
    if (!icon) {
        lv_obj_set_hidden(object, true);
        return;
    }
    dis.icon_rgb[slot] = rgb;
    dis.icon_y[slot] = y_center;
    {
        dis.icon_images[slot] = (lv_image_dsc_t){
            .header = {
                .magic = LV_IMAGE_HEADER_MAGIC,
                .cf = LV_COLOR_FORMAT_A8,
                .w = icon->width,
                .h = icon->height,
                .stride = icon->width,
            },
            .data_size = (uint32_t)icon->width * icon->height,
            .data = icon_data(icon),
        };
        lv_image_set_src(object, &dis.icon_images[slot]);
    }
    lv_obj_set_style_image_recolor(object, lv_color_hex(rgb), LV_PART_MAIN);
    lv_obj_align(object, LV_ALIGN_TOP_MID, 0, y_center - icon->height / 2);
    lv_obj_set_hidden(object, false);
}

static void rule_show(size_t slot, bool shown, int32_t y)
{
    if (!shown) y = -1;
    if (y == dis.rule_y[slot]) return;
    dis.rule_y[slot] = y;
    lv_obj_set_hidden(dis.rules[slot], !shown);
    if (shown) lv_obj_set_y(dis.rules[slot], y);
}

/* A centred text line in the LCD, y its middle; NULL hides it. Only
 * changed text is redrawn. */
static void line_show(size_t slot, const char *text, const lv_font_t *font,
                      uint32_t rgb, int32_t y_center)
{
    lv_obj_t *label = dis.lines[slot];
    if (!text) {
        if (!dis.line_font[slot]) return;
        dis.line_font[slot] = NULL;
        dis.text[slot][0] = '\0';
        lv_obj_set_hidden(label, true);
        return;
    }
    const bool moved = font != dis.line_font[slot] || y_center != dis.line_y[slot];
    if (strcmp(dis.text[slot], text) != 0) {
        snprintf(dis.text[slot], sizeof(dis.text[slot]), "%s", text);
        lv_label_set_text(label, dis.text[slot]);
    }
    if (moved) {
        lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
        lv_obj_align(label, LV_ALIGN_TOP_MID, 0, y_center - lv_font_get_line_height(font) / 2);
    }
    if (moved || rgb != dis.line_rgb[slot]) {
        lv_obj_set_style_text_color(label, lv_color_hex(rgb), LV_PART_MAIN);
    }
    if (!dis.line_font[slot]) lv_obj_set_hidden(label, false);
    dis.line_font[slot] = font;
    dis.line_rgb[slot] = rgb;
    dis.line_y[slot] = y_center;
}

static void lines_hide_from(size_t first)
{
    for (size_t slot = first; slot < LINE_COUNT; ++slot) line_show(slot, NULL, NULL, 0, 0);
}

static int tenths_f(int16_t tenths_c)
{
    return tenths_c * 9 / 5 + 320;
}

static void temperature_text(char *out, size_t size, int16_t tenths_c, bool celsius)
{
    const int tenths = celsius ? tenths_c : tenths_f(tenths_c);
    snprintf(out, size, "%d\xC2\xB0%c", (tenths + (tenths >= 0 ? 5 : -5)) / 10, celsius ? 'C' : 'F');
}

static void page_draw(dis_page_t page, const vehicle_fast_state_t *vehicle, bool live,
                      const char *gear, const cluster_settings_t *settings, bool flash_on)
{
    char text[24];
    const bool celsius = settings->units.temperature_celsius;
    const uint32_t valid = vehicle->valid_channels &
        (live ? UINT32_MAX : vehicle_data_channel_mask(VEHICLE_DATA_FUEL_LEVEL));
    switch (page) {
    case PAGE_FUEL_COOLANT:
        icon_show(0, &audi_icon_fuel, LCD_ORANGE, 95);
        rule_show(0, true, 190);
        icon_show(1, &audi_icon_coolant, LCD_RED, 290);
        rule_show(1, false, 0);
        line_show(0, "COOLANT", &audi_dis_46, LCD_RED, 400);
        lines_hide_from(1);
        break;
    case PAGE_SENSOR_BRAKE:
        icon_show(0, NULL, 0, 0);
        line_show(0, "SENSOR", &audi_dis_46, LCD_ORANGE, 95);
        rule_show(0, true, 190);
        icon_show(1, &audi_icon_brake, LCD_RED, 290);
        rule_show(1, false, 0);
        line_show(1, "BRAKE", &audi_dis_46, LCD_RED, 400);
        lines_hide_from(2);
        break;
    case PAGE_CLUTCH: {
        static const char *const words[LINE_COUNT] = {"PRESS", "CLUTCH", "PEDAL", "TO START", "ENGINE"};
        icon_show(0, NULL, 0, 0);
        icon_show(1, NULL, 0, 0);
        rule_show(0, false, 0);
        rule_show(1, false, 0);
        for (size_t slot = 0; slot < LINE_COUNT; ++slot) {
            line_show(slot, words[slot], &audi_dis_46, LCD_RED, 120 + 55 * (int32_t)slot);
        }
        break;
    }
    case PAGE_INFO:
        icon_show(0, NULL, 0, 0);
        icon_show(1, NULL, 0, 0);
        snprintf(text, sizeof(text), "GEAR %s", gear);
        line_show(0, text, &audi_dis_46, LCD_RED, 80);
        rule_show(0, true, 140);
        if (vehicle_data_channel_valid(valid, VEHICLE_DATA_COOLANT_TEMP)) {
            temperature_text(text, sizeof(text), vehicle->coolant_tenths_c, celsius);
        } else {
            snprintf(text, sizeof(text), "---\xC2\xB0%c", celsius ? 'C' : 'F');
        }
        line_show(1, text, &audi_dis_60, LCD_RED, 210);
        rule_show(1, true, 280);
        if (vehicle_data_channel_valid(valid, VEHICLE_DATA_SPEED)) {
            const unsigned tenths = settings->units.speed_kph
                ? vehicle->speed_tenths_kph
                : (unsigned)(vehicle->speed_tenths_kph * 0.621371f);
            snprintf(text, sizeof(text), "%u %s", (tenths + 5U) / 10U,
                     settings->units.speed_kph ? "km/h" : "mph");
        } else {
            snprintf(text, sizeof(text), "-- %s", settings->units.speed_kph ? "km/h" : "mph");
        }
        line_show(2, text, &audi_dis_60, LCD_RED, 350);
        lines_hide_from(3);
        break;
    case PAGE_WARN_SHIFT:
        icon_show(0, NULL, 0, 0);
        icon_show(1, NULL, 0, 0);
        rule_show(0, false, 0);
        rule_show(1, false, 0);
        line_show(0, flash_on ? "SHIFT" : NULL, &audi_dis_60, LCD_RED, 230);
        lines_hide_from(1);
        break;
    case PAGE_WARN_COOLANT:
        icon_show(0, NULL, 0, 0);
        icon_show(1, &audi_icon_coolant, LCD_RED, 190);
        rule_show(0, false, 0);
        rule_show(1, false, 0);
        line_show(0, "COOLANT", &audi_dis_46, LCD_RED, 320);
        temperature_text(text, sizeof(text), vehicle->coolant_tenths_c, celsius);
        line_show(1, text, &audi_dis_60, LCD_RED, 400);
        lines_hide_from(2);
        break;
    case PAGE_WARN_BATTERY:
        icon_show(0, NULL, 0, 0);
        icon_show(1, &audi_icon_battery, LCD_RED, 190);
        rule_show(0, false, 0);
        rule_show(1, false, 0);
        line_show(0, "BATTERY", &audi_dis_46, LCD_RED, 320);
        snprintf(text, sizeof(text), "%u.%u V", vehicle->battery_mv / 1000U,
                 (vehicle->battery_mv % 1000U) / 100U);
        line_show(1, text, &audi_dis_60, LCD_RED, 400);
        lines_hide_from(2);
        break;
    case PAGE_WARN_FUEL:
        icon_show(0, NULL, 0, 0);
        icon_show(1, &audi_icon_fuel, LCD_ORANGE, 190);
        rule_show(0, false, 0);
        rule_show(1, false, 0);
        line_show(0, "PLEASE", &audi_dis_46, LCD_ORANGE, 320);
        line_show(1, "REFUEL", &audi_dis_46, LCD_ORANGE, 380);
        lines_hide_from(2);
        break;
    default:
        break;
    }
}

/* The live warning to hold, highest first, or -1. Limits are the warning
 * thresholds from the settings (coolant in tenths of a degree F, battery
 * in tenths of a volt). */
static int live_warning(const vehicle_fast_state_t *vehicle, bool live,
                        const cluster_settings_t *settings)
{
    /* Without the Hondata only fuel (from the climate node) is valid. */
    const uint32_t valid = vehicle->valid_channels &
        (live ? UINT32_MAX : vehicle_data_channel_mask(VEHICLE_DATA_FUEL_LEVEL));
    if (settings->engine.shift_light_enabled &&
        vehicle_data_channel_valid(valid, VEHICLE_DATA_RPM) &&
        vehicle->rpm >= settings->engine.shift_stage_rpm[0]) {
        return PAGE_WARN_SHIFT;
    }
    if (vehicle_data_channel_valid(valid, VEHICLE_DATA_COOLANT_TEMP) &&
        tenths_f(vehicle->coolant_tenths_c) >=
            settings->warning_thresholds[CLUSTER_THRESHOLD_ECT_CRITICAL]) {
        return PAGE_WARN_COOLANT;
    }
    if (vehicle_data_channel_valid(valid, VEHICLE_DATA_BATTERY) &&
        vehicle->battery_mv / 100U <=
            (unsigned)settings->warning_thresholds[CLUSTER_THRESHOLD_BATTERY_CRITICAL]) {
        return PAGE_WARN_BATTERY;
    }
    if (vehicle_data_channel_valid(valid, VEHICLE_DATA_FUEL_LEVEL) &&
        vehicle->fuel_level_tenths_percent < LOW_FUEL_TENTHS_PERCENT) {
        return PAGE_WARN_FUEL;
    }
    return -1;
}

void audi_dis_create(lv_obj_t *screen)
{
    dis.layer = lv_obj_create(screen);
    lv_obj_remove_style_all(dis.layer);
    lv_obj_set_size(dis.layer, 800, 800);
    lv_obj_center(dis.layer);
    lv_obj_set_clickable(dis.layer, false);
    lv_obj_set_style_bg_color(dis.layer, lv_color_hex(0x040405), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dis.layer, LV_OPA_COVER, LV_PART_MAIN);

    dis.face = lv_image_create(dis.layer);
    lv_obj_set_pos(dis.face, 0, 0);
    lv_obj_set_clickable(dis.face, false);

    /* The LCD: its own clipped box with the maroon behind the content, so it
     * reads right even before the face loads. */
    dis.lcd = lv_obj_create(dis.layer);
    lv_obj_remove_style_all(dis.lcd);
    lv_obj_set_pos(dis.lcd, LCD_X, LCD_Y);
    lv_obj_set_size(dis.lcd, LCD_W, LCD_H);
    lv_obj_set_style_bg_color(dis.lcd, lv_color_hex(0x3A060A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dis.lcd, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_clickable(dis.lcd, false);
    lv_obj_set_scrollable(dis.lcd, false);

    for (size_t slot = 0; slot < 2U; ++slot) {
        dis.icons[slot] = lv_image_create(dis.lcd);
        lv_obj_set_style_image_recolor_opa(dis.icons[slot], LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_hidden(dis.icons[slot], true);
        lv_obj_t *rule = lv_obj_create(dis.lcd);
        lv_obj_remove_style_all(rule);
        lv_obj_set_size(rule, LCD_W - 32, 4);
        lv_obj_set_x(rule, 16);
        lv_obj_set_style_bg_color(rule, lv_color_hex(LCD_RED), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_hidden(rule, true);
        dis.rules[slot] = rule;
    }
    for (size_t slot = 0; slot < LINE_COUNT; ++slot) {
        dis.lines[slot] = lv_label_create(dis.lcd);
        lv_label_set_text(dis.lines[slot], "");
        lv_obj_set_hidden(dis.lines[slot], true);
    }

    /* The dot grid over everything in the LCD. */
    const size_t tile_bytes = (size_t)audi_dot_pitch * audi_dot_pitch * 4U;
    dis.dot_image = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_ARGB8888,
            .w = audi_dot_pitch,
            .h = audi_dot_pitch,
            .stride = audi_dot_pitch * 4U,
        },
        .data_size = tile_bytes,
        .data = psram_copy(audi_dot_tile_argb, tile_bytes),
    };
    lv_obj_t *grid = lv_image_create(dis.lcd);
    lv_image_set_src(grid, &dis.dot_image);
    lv_image_set_inner_align(grid, LV_IMAGE_ALIGN_TILE);
    lv_obj_set_size(grid, LCD_W, LCD_H);
    lv_obj_set_pos(grid, 0, 0);
    lv_obj_set_clickable(grid, false);

    const audi_dis_icon_t *icons[] = {&audi_icon_fuel, &audi_icon_coolant, &audi_icon_brake,
                                      &audi_icon_oil, &audi_icon_battery};
    for (size_t index = 0; index < sizeof(icons) / sizeof(icons[0]); ++index) {
        icon_pixels[index].icon = icons[index];
        icon_pixels[index].pixels =
            psram_copy(icons[index]->a8, (size_t)icons[index]->width * icons[index]->height);
    }
    lv_obj_set_hidden(dis.layer, true);
}

void audi_dis_set_active(bool active)
{
    dis.active = active;
    lv_obj_set_hidden(dis.layer, !active);
    dis.page = -1;
    if (active) audi_dis_try_load();
}

void audi_dis_try_load(void)
{
    static uint32_t last_try_ms;
    if (!dis.active || dis.loaded) return;
    const uint32_t now = now_ms();
    if (last_try_ms != 0U && now - last_try_ms < LOAD_RETRY_MS) return;
    last_try_ms = now;
    dis.loaded = theme_service_load_rgb565(FACE_FOLDER, FACE_FILE, 800, 800,
                                           &dis.face_image) == ESP_OK;
    if (dis.loaded) lv_image_set_src(dis.face, &dis.face_image);
}

void audi_dis_update(const vehicle_fast_state_t *vehicle, bool live, const char *gear,
                     const cluster_settings_t *settings)
{
    if (!dis.active) return;
    const uint32_t now = now_ms();
    static uint32_t cycle_started_ms;
    static int cycle_page;
    const int warning = live_warning(vehicle, live, settings);
    int page;
    if (warning >= 0) {
        page = warning;
    } else {
        if (dis.page < 0 || dis.page >= PAGE_CYCLE_COUNT) {
            cycle_started_ms = now; /* resume the cycle where it was */
        } else if (now - cycle_started_ms >= PAGE_MS) {
            cycle_page = (cycle_page + 1) % PAGE_CYCLE_COUNT;
            cycle_started_ms = now;
        }
        page = cycle_page;
    }
    const bool flash_on = !live || vehicle->rpm < settings->engine.redline_rpm ||
        !settings->engine.redline_flash || ((now / REDLINE_FLASH_MS) & 1U) == 0U;
    dis.page = page;
    page_draw((dis_page_t)page, vehicle, live, gear, settings, flash_on);
}

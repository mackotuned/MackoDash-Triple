#include "center_display.h"

#include <inttypes.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "air_overlay.h"
#include "audi_dis.h"
#include "climate_overlay.h"
#include "theme_service.h"
#include "bsp/display.h"
#include "bsp/esp-bsp.h"
#include "center_ui.h"
#include "civic_ek.h"
#include "dash_fonts.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_lv_decoder.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "gauge_filter.h"
#include "gauge_needle.h"
#include "hondata_can.h"
#include "hondata_logger.h"
#include "link_banner.h"
#include "odometer.h"
#include "settings_service.h"
#include "simulation.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "vehicle_data.h"

extern const uint8_t tach_face_png_start[]
    asm("_binary_tach_ek_800_png_start");
extern const uint8_t tach_face_png_end[]
    asm("_binary_tach_ek_800_png_end");
extern const uint8_t graphite_tach_face_png_start[]
    asm("_binary_graphite_tach_ek_800_png_start");
extern const uint8_t graphite_tach_face_png_end[]
    asm("_binary_graphite_tach_ek_800_png_end");
extern const uint8_t boot_logo_png_start[] asm("_binary_boot_logo_png_start");
extern const uint8_t boot_logo_png_end[] asm("_binary_boot_logo_png_end");
#define BOOT_LOGO_WIDTH 640U
#define BOOT_LOGO_HEIGHT 265U
#define BOOT_FADE_MS 250U

#define RPM_GLOW_LAYER_COUNT 3U
#define RPM_SCALE_MAX 9000U
#define RPM_INPUT_MAX 11000U
#define RPM_NEEDLE_LENGTH 363
#define REDLINE_FLASH_PERIOD_MS 100U
#define NEEDLE_FRAME_PERIOD_MS 16U
#define STATUS_PERIOD_MS 50U
#define RPM_FILTER_MS 35.0f
#define GRAPHITE_ACCENT_RGB 0x5EC8F2U
#define REDLINE_DIM_RGB 0x210006U
#define VTEC_LED_RGB 0x39FF8CU
#define SHIFT_LED_RGB 0xE4002BU

static const char *TAG = "center_display";

static const lv_coord_t classic_glow_diameters[RPM_GLOW_LAYER_COUNT] = {
    792, 752, 712,
};
static const lv_opa_t classic_glow_opacities[RPM_GLOW_LAYER_COUNT] = {
    230, 120, 40,
};

static lv_image_dsc_t tach_face_images[CLUSTER_THEME_BUILTIN_COUNT];
static lv_obj_t *tach_backgrounds[CLUSTER_THEME_BUILTIN_COUNT];
static lv_obj_t *rpm_scale;
static lv_obj_t *rpm_glow_layers[RPM_GLOW_LAYER_COUNT];
static lv_obj_t *rpm_needle;
static lv_obj_t *rpm_needle_hub;
static lv_obj_t *odometer_label;
static lv_obj_t *gear_label;
static lv_obj_t *vtec_led;
static lv_obj_t *shift_led;
/* Built-in tach parts hidden while an SD theme draws its own. */
static lv_obj_t *gear_caption;
static lv_obj_t *odo_caption;
static lv_obj_t *odo_window;

/* Civic EK: the trim's tach from the SD card (hub printed on it), a needle
 * in the trim's colour with a tail through the hub, and rolling drum
 * odometer and trip counters. The needle takes the shift-stage and redline
 * colours (and flash) from the settings. The shift light and VTEC badge are
 * on the right display. Geometry per trim is in civic_ek.h. */
#define CIVIC_ODO_CELLS 7U       /* six miles and the tenths */
#define CIVIC_ODO_MILES_CELLS 6U /* whole miles (the Si) */
#define CIVIC_TRIP_CELLS 4U
/* MAINTENANCE REQUIRED: dark green, red once trip A passes what its four
 * drums can show (999.9) until the trip is reset. */
#define CIVIC_TRIP_FULL_TENTHS 10000ULL
#define CIVIC_LAMP_OFF_RGB 0x14461EU
#define CIVIC_LAMP_OFF_BORDER_RGB 0x286E37U
#define CIVIC_LAMP_ON_RGB 0xE4002BU

/* One counter drum: a clipped cell over the printed window, holding the
 * digit below, the digit and the digit above, one pitch apart, so the drum
 * can roll between them like the stock counters. */
typedef struct {
    lv_obj_t *strip;
    int32_t pitch;
    int32_t rest_y; /* y that centres the middle digit */
    int digit;      /* shown digit, -1 before the first update */
    int32_t offset; /* pixels rolled toward the next digit */
} civic_drum_t;

static struct {
    lv_obj_t *layer;
    lv_obj_t *face;
    gauge_needle_t needle;
    civic_drum_t odo[CIVIC_ODO_CELLS];
    civic_drum_t odo_miles[CIVIC_ODO_MILES_CELLS];
    bool miles_only;           /* the trim's speedo shows odo_miles */
    civic_drum_t trip[CIVIC_TRIP_CELLS];
    lv_obj_t *lamp;
    int lamp_on; /* -1 until first drawn */
    lv_obj_t *missing;
    lv_image_dsc_t image;
    const civic_ek_trim_t *trim;
    uint8_t trim_index;
    bool swap;                 /* the speedo is on this screen, the tach on the left */
    gauge_spring_t speed_spring;
    int32_t speed_shown;       /* tenths of a degree last drawn */
    uint32_t needle_rgb;
    bool loaded;
    bool active;
} civic;

static void civic_try_load(void);
static void civic_counters_update(void);
static lv_obj_t *led_create(lv_obj_t *screen, int32_t x_offset);
static esp_lv_decoder_handle_t image_decoder;

/* Owned by the LVGL task: a copy of the settings, refreshed when they change. */
static cluster_settings_t settings;
static gauge_filter_t rpm_filter;

/* What the tach currently shows, so a frame only touches what changed. */
static struct {
    bool valid;
    uint16_t rpm;
    uint32_t rgb;
    bool vtec_on;
    bool shift_on;
    uint8_t shift_brightness;
} tach;

static atomic_bool display_ready = ATOMIC_VAR_INIT(false);
static atomic_bool first_frame_shown = ATOMIC_VAR_INIT(false);
/* Boot phase requested by center_link; acted on in the LVGL task. */
static atomic_int boot_phase = ATOMIC_VAR_INIT(CLUSTER_BOOT_WAIT);
static lv_obj_t *boot_cover;
static lv_obj_t *boot_logo;
static lv_image_dsc_t boot_logo_image;
static atomic_bool startup_sweep_started = ATOMIC_VAR_INIT(false);
static atomic_bool startup_sweep_finished = ATOMIC_VAR_INIT(false);
static atomic_bool settings_pending = ATOMIC_VAR_INIT(false);

/* A new theme, trim or layout fades the backlight out, switches while dark
 * and fades in when center_link has heard the sides are ready, so all three
 * screens change together. Owned by the LVGL task. */
typedef enum { LOOK_IDLE, LOOK_FADING_OUT, LOOK_DARK, LOOK_FADING_IN } look_state_t;
#define LOOK_FADE_OUT_MS 220U
#define LOOK_FADE_IN_MS 450U
static look_state_t look_state = LOOK_IDLE;
static atomic_bool look_busy = ATOMIC_VAR_INIT(false);
static atomic_bool look_show_request = ATOMIC_VAR_INIT(false);
static int32_t backlight_shown = -1;
static atomic_bool air_view_open = ATOMIC_VAR_INIT(false);
static atomic_bool climate_view_open = ATOMIC_VAR_INIT(false);
/* Node fuel in tenths of a percent, or UINT32_MAX when it has none. */
static atomic_uint node_fuel = ATOMIC_VAR_INIT(UINT32_MAX);

static uint32_t uptime_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool graphite_theme(void)
{
    return settings.appearance.theme == CLUSTER_THEME_GRAPHITE;
}

/* ---- Tach ---------------------------------------------------------------- */

static uint32_t tach_color_for_rpm(uint16_t rpm)
{
    uint32_t color = graphite_theme() ? GRAPHITE_ACCENT_RGB
                                      : settings.appearance.tach_rgb;
    for (size_t stage = 0; stage < CLUSTER_SHIFT_STAGE_COUNT; ++stage) {
        if (rpm >= settings.engine.shift_stage_rpm[stage]) {
            color = settings.engine.shift_stage_rgb[stage];
        }
    }
    if (rpm >= settings.engine.redline_rpm) {
        color = settings.appearance.critical_rgb;
    }
    return color;
}

static void set_led(lv_obj_t *led, bool active, uint32_t color,
                    uint8_t brightness)
{
    lv_obj_set_style_bg_color(
        led, lv_color_hex(active ? color : 0x171719U), LV_PART_MAIN);
    lv_obj_set_style_border_color(
        led, lv_color_hex(active ? color : 0x4A4A4DU), LV_PART_MAIN);
    lv_obj_set_style_shadow_color(led, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(led, active ? 18 : 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(
        led, active ? (lv_opa_t)((brightness * 255U) / 100U) : LV_OPA_TRANSP,
        LV_PART_MAIN);
}

static void civic_set_rpm(uint16_t rpm, bool flash_on)
{
    const civic_ek_trim_t *trim = civic.trim;
    if (!civic.swap && (!tach.valid || rpm != tach.rpm)) {
        const float clamped = rpm < trim->rpm_max ? rpm : trim->rpm_max;
        gauge_needle_set(&civic.needle, 400.0f, 400.0f, trim->tach_length,
                         trim->tach_tail,
                         trim->tach_start_deg +
                             trim->tach_sweep_deg * clamped / trim->rpm_max);
    }
    /* The trim's needle colour until a shift stage or the redline (the
     * speedo needle in the swapped layout keeps the trim's colour). */
    uint32_t rgb = trim->needle_rgb;
    for (size_t stage = 0; stage < CLUSTER_SHIFT_STAGE_COUNT && !civic.swap; ++stage) {
        if (rpm >= settings.engine.shift_stage_rpm[stage]) {
            rgb = settings.engine.shift_stage_rgb[stage];
        }
    }
    if (rpm >= settings.engine.redline_rpm && !civic.swap) {
        rgb = settings.appearance.critical_rgb;
    }
    if (!flash_on) rgb = trim->needle_rgb;
    if (!tach.valid || rgb != civic.needle_rgb) {
        lv_obj_set_style_line_color(civic.needle.line, lv_color_hex(rgb),
                                    LV_PART_MAIN);
        civic.needle_rgb = rgb;
    }
    tach.rpm = rpm;
    tach.valid = true;
}

/* Swapped layout: the trim's speedo, drawn at 800 px, in mph. */
static void civic_set_speed(uint16_t speed_tenths_kph, uint32_t now_ms)
{
    const civic_ek_trim_t *trim = civic.trim;
    const float scale = 800.0f / 480.0f;
    float mph = gauge_spring_update(&civic.speed_spring,
                                    (float)speed_tenths_kph * 0.0621371f,
                                    now_ms, 110.0f);
    if (mph < 0.0f) mph = 0.0f;
    if (mph > trim->speedo_max_mph) mph = trim->speedo_max_mph;
    const float degrees = trim->speedo_start_deg +
                          trim->speedo_sweep_deg * mph / trim->speedo_max_mph;
    const int32_t tenths = (int32_t)lroundf(degrees * 10.0f);
    if (tenths == civic.speed_shown) return;
    civic.speed_shown = tenths;
    gauge_needle_set(&civic.needle, 400.0f, 400.0f, trim->speedo_length * scale,
                     trim->speedo_tail * scale, degrees);
}

static void tach_set_rpm(uint16_t rpm)
{
    /* At the redline the arc and shift light blink if flashing is enabled. */
    const bool flash_on = rpm < settings.engine.redline_rpm ||
        !settings.engine.redline_flash ||
        ((uptime_ms() / REDLINE_FLASH_PERIOD_MS) & 1U) == 0U;
    if (civic.active) {
        civic_set_rpm(rpm, flash_on);
        return;
    }
    if (settings.appearance.theme == CLUSTER_THEME_AUDI_B6) {
        tach.rpm = rpm;
        tach.valid = true;
        return;
    }
    if (rpm > RPM_SCALE_MAX) rpm = RPM_SCALE_MAX;
    const uint32_t rgb = flash_on ? tach_color_for_rpm(rpm) : REDLINE_DIM_RGB;

    if (!tach.valid || rpm != tach.rpm) {
        for (size_t index = 0; index < RPM_GLOW_LAYER_COUNT; ++index) {
            lv_arc_set_value(rpm_glow_layers[index], rpm);
        }
        lv_scale_set_line_needle_value(rpm_scale, rpm_needle,
                                       RPM_NEEDLE_LENGTH, rpm);
    }
    if (!tach.valid || rgb != tach.rgb) {
        const lv_color_t color = lv_color_hex(rgb);
        for (size_t index = 0; index < RPM_GLOW_LAYER_COUNT; ++index) {
            lv_obj_set_style_arc_color(rpm_glow_layers[index], color,
                                       LV_PART_INDICATOR);
        }
        lv_obj_set_style_line_color(rpm_needle, color, LV_PART_MAIN);
    }

    const bool vtec_on = rpm >= settings.engine.vtec_rpm;
    if (!tach.valid || vtec_on != tach.vtec_on) {
        set_led(vtec_led, vtec_on, VTEC_LED_RGB, 100U);
    }
    const bool shift_on = settings.engine.shift_light_enabled &&
                          rpm >= settings.engine.shift_stage_rpm[0] && flash_on;
    const uint8_t shift_brightness = settings.engine.shift_light_brightness;
    if (!tach.valid || shift_on != tach.shift_on ||
        shift_brightness != tach.shift_brightness) {
        set_led(shift_led, shift_on, SHIFT_LED_RGB, shift_brightness);
    }

    tach.rpm = rpm;
    tach.rgb = rgb;
    tach.vtec_on = vtec_on;
    tach.shift_on = shift_on;
    tach.shift_brightness = shift_brightness;
    tach.valid = true;
}

static void apply_settings_locked(void)
{
    atomic_store_explicit(&settings_pending, false, memory_order_release);
    settings_service_get(&settings);
    const bool graphite = graphite_theme();
    const size_t theme = graphite ? CLUSTER_THEME_GRAPHITE
                                  : CLUSTER_THEME_CLASSIC;
    civic.active = settings.appearance.theme == CLUSTER_THEME_CIVIC_EK;
    const bool audi = settings.appearance.theme == CLUSTER_THEME_AUDI_B6;
    audi_dis_set_active(audi);
    const uint8_t trim = settings.screen_layout.civic_trim;
    const bool swap = settings.screen_layout.civic_swap;
    /* The link banner sits centred in each face's empty band: on the Civic
     * speedo between "mph" (ends y 648) and the maintenance lamp (y 690); the
     * full banner covers the lamp's caption for its first 10 s. */
    if (civic.active && swap) link_banner_place(0, 646);
    else link_banner_place(0, LINK_BANNER_Y);
    if (trim != civic.trim_index || swap != civic.swap) {
        /* A new trim or layout: drop the old face and load the new one. */
        civic.trim_index = trim;
        civic.trim = civic_ek_trim(trim);
        civic.swap = swap;
        civic.speed_shown = INT32_MIN;
        if (civic.loaded) {
            lv_image_set_src(civic.face, NULL);
            lv_image_cache_drop(&civic.image);
            heap_caps_free((void *)civic.image.data);
            civic.loaded = false;
        }
        tach.valid = false;
    }
    civic_try_load();
    lv_obj_set_hidden(civic.layer, !civic.active);
    /* The speedo's own odometer drums and lamp (the tach keeps seven drums). */
    const bool miles_only = civic.swap && civic.trim->odo_cells == CIVIC_ODO_MILES_CELLS;
    if (miles_only != civic.miles_only) {
        civic.miles_only = miles_only;
        for (size_t index = 0; index < CIVIC_ODO_CELLS; ++index) {
            lv_obj_set_hidden(lv_obj_get_parent(civic.odo[index].strip), miles_only);
        }
        for (size_t index = 0; index < CIVIC_ODO_MILES_CELLS; ++index) {
            lv_obj_set_hidden(lv_obj_get_parent(civic.odo_miles[index].strip),
                              !miles_only);
        }
    }
    lv_obj_set_pos(civic.lamp, civic.trim->lamp_x, civic.trim->lamp_y);
    lv_obj_set_size(civic.lamp, civic.trim->lamp_w, civic.trim->lamp_h);
    lv_obj_set_hidden(civic.lamp, !(civic.swap && civic.trim->lamp_w > 0));
    lv_obj_t *const builtin_parts[] = {
        rpm_scale, rpm_needle_hub, gear_caption, gear_label, odo_caption,
        odo_window, vtec_led, shift_led,
    };
    for (size_t index = 0; index < sizeof(builtin_parts) / sizeof(builtin_parts[0]);
         ++index) {
        lv_obj_set_hidden(builtin_parts[index], civic.active || audi);
    }

    for (size_t index = 0; index < CLUSTER_THEME_BUILTIN_COUNT; ++index) {
        center_ui_theme_image_set_active(tach_backgrounds[index],
                                         !civic.active && !audi && index == theme);
    }
    air_overlay_set_theme(theme);
    climate_overlay_set_theme(theme);
    center_ui_face_set_visible(!graphite && !audi);
    lv_obj_set_hidden(rpm_needle, graphite || audi);
    lv_obj_set_hidden(rpm_needle_hub, graphite || audi);
    for (size_t index = 0; index < RPM_GLOW_LAYER_COUNT; ++index) {
        lv_obj_t *glow = rpm_glow_layers[index];
        const lv_coord_t diameter = graphite ? 702
                                             : classic_glow_diameters[index];
        lv_obj_set_hidden(glow, civic.active || audi || (graphite && index != 0U));
        lv_obj_set_size(glow, diameter, diameter);
        lv_arc_set_bg_angles(glow, graphite ? 135 : 140, graphite ? 45 : 40);
        lv_obj_set_style_arc_width(glow, graphite ? 26 : 10, LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(glow,
                                 graphite ? LV_OPA_COVER
                                          : classic_glow_opacities[index],
                                 LV_PART_INDICATOR);
    }

    tach.valid = false;
    tach_set_rpm(tach.rpm);
    if (look_state == LOOK_IDLE) {
        backlight_shown = (int32_t)settings.appearance.brightness[CLUSTER_SCREEN_CENTER];
        bsp_display_brightness_set((int)backlight_shown);
    }
}

static void backlight_step(void *unused, int32_t percent)
{
    (void)unused;
    backlight_shown = percent;
    bsp_display_brightness_set((int)percent);
}

static void backlight_fade(int32_t to, uint32_t ms, lv_anim_completed_cb_t done)
{
    lv_anim_delete(&look_state, backlight_step);
    lv_anim_t fade;
    lv_anim_init(&fade);
    lv_anim_set_var(&fade, &look_state);
    lv_anim_set_values(&fade, backlight_shown < 0 ? 100 : backlight_shown, to);
    lv_anim_set_duration(&fade, ms);
    lv_anim_set_path_cb(&fade, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&fade, backlight_step);
    lv_anim_set_completed_cb(&fade, done);
    lv_anim_start(&fade);
}

static void look_dark(lv_anim_t *animation)
{
    (void)animation;
    look_state = LOOK_DARK;
    apply_settings_locked();
    atomic_store_explicit(&look_busy, false, memory_order_release);
}

static void look_lit(lv_anim_t *animation)
{
    (void)animation;
    look_state = LOOK_IDLE;
}

/* What the sides draw differently: the theme, the Civic trim and layout. */
static bool look_changes(const cluster_settings_t *next)
{
    return next->appearance.theme != settings.appearance.theme ||
           next->screen_layout.civic_trim != settings.screen_layout.civic_trim ||
           next->screen_layout.civic_swap != settings.screen_layout.civic_swap;
}

/* Settings waiting: apply them, fading out first when the look changes. */
static void settings_take_locked(void)
{
    if (look_state == LOOK_FADING_OUT) return; /* applied once dark */
    cluster_settings_t next;
    settings_service_get(&next);
    if (look_state != LOOK_DARK && look_changes(&next) &&
        atomic_load_explicit(&startup_sweep_finished, memory_order_acquire)) {
        look_state = LOOK_FADING_OUT;
        atomic_store_explicit(&look_busy, true, memory_order_release);
        backlight_fade(0, LOOK_FADE_OUT_MS, look_dark);
        return;
    }
    apply_settings_locked();
}

/* ---- Timers -------------------------------------------------------------- */

static void needle_frame(lv_timer_t *timer)
{
    (void)timer;
    static bool simulation_was_enabled;
    static uint32_t simulation_started_ms;

    if (!atomic_load_explicit(&display_ready, memory_order_acquire)) return;

    const uint32_t now_ms = uptime_ms();
    const bool simulation_enabled = settings_service_simulation_enabled();
    if (simulation_enabled != simulation_was_enabled) {
        simulation_started_ms = now_ms;
        ESP_LOGI(TAG, "Display simulation %s",
                 simulation_enabled ? "started" : "stopped");
        simulation_was_enabled = simulation_enabled;
    }

    uint16_t target_rpm;
    uint16_t target_speed = 0U; /* tenths of km/h */
    if (simulation_enabled) {
        vehicle_fast_state_t simulated = {0};
        simulation_fill_vehicle(&simulated, now_ms - simulation_started_ms);
        target_rpm = simulation_rpm(now_ms - simulation_started_ms);
        target_speed = simulated.speed_tenths_kph;
    } else {
        vehicle_fast_state_t vehicle;
        hondata_can_diagnostics_t diagnostics;
        hondata_can_get_vehicle_fast(&vehicle);
        hondata_can_get_diagnostics(&diagnostics);
        const bool rpm_valid = diagnostics.live_data &&
            vehicle_data_channel_valid(vehicle.valid_channels,
                                       VEHICLE_DATA_RPM);
        /* Capped at the highest Civic EK tach (Spoon, 11k); the built-in
         * tach caps at its own 9k in tach_set_rpm. */
        target_rpm = !rpm_valid ? 0U
            : (vehicle.rpm <= RPM_INPUT_MAX ? vehicle.rpm : RPM_INPUT_MAX);
        if (diagnostics.live_data &&
            vehicle_data_channel_valid(vehicle.valid_channels, VEHICLE_DATA_SPEED)) {
            target_speed = vehicle.speed_tenths_kph;
        }
    }
    if (civic.active && civic.swap) civic_set_speed(target_speed, now_ms);
    const float display_rpm = gauge_filter_update(
        &rpm_filter, (float)target_rpm, now_ms, RPM_FILTER_MS);
    tach_set_rpm((uint16_t)lroundf(display_rpm));
}

static const char *gear_text(const hondata_state_t *hondata,
                             const vehicle_fast_state_t *vehicle,
                             bool live_data, char *digit, size_t digit_size)
{
    if (settings_service_simulation_enabled()) {
        return vehicle->speed_tenths_kph == 0U ? "N" : "3";
    }
    const bool speed_valid = live_data &&
        vehicle_data_channel_valid(vehicle->valid_channels, VEHICLE_DATA_SPEED);
    if (speed_valid && vehicle->speed_tenths_kph == 0U) return "N";
    const bool gear_valid = live_data &&
        (hondata->received_frame_mask & 1UL) != 0U && hondata->gear < 10U;
    if (!gear_valid) return "--";
    if (hondata->gear == 0U) return "N";
    snprintf(digit, digit_size, "%u", (unsigned)hondata->gear);
    return digit;
}

/* ---- REC light: blinks at the bottom of the centre while a log records -- */

#define REC_BLINK_MS 500
static lv_obj_t *rec_badge;

static void rec_badge_create(lv_obj_t *screen)
{
    rec_badge = lv_obj_create(screen);
    lv_obj_remove_style_all(rec_badge);
    lv_obj_set_size(rec_badge, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(rec_badge, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(rec_badge, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_radius(rec_badge, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(rec_badge, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(rec_badge, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_column(rec_badge, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(rec_badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(rec_badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_t *dot = lv_obj_create(rec_badge);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 16, 16);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot, lv_color_hex(0xFF2638), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
    center_ui_label_create(rec_badge, "REC", &lv_font_montserrat_24, 0xFFFFFF);
    lv_obj_align(rec_badge, LV_ALIGN_BOTTOM_MID, 0, -34);
    lv_obj_set_hidden(rec_badge, true);
}

/* Only changes the badge when it shows or hides, so it costs one small
 * redraw a blink. */
static void rec_badge_update(void)
{
    static bool shown;
    const bool lit = hondata_logger_recording() &&
                     (esp_timer_get_time() / 1000 / REC_BLINK_MS) % 2 == 0;
    if (lit == shown) return;
    shown = lit;
    lv_obj_set_hidden(rec_badge, !lit);
}

static void status_update(lv_timer_t *timer)
{
    (void)timer;
    if (atomic_load_explicit(&settings_pending, memory_order_acquire)) {
        settings_take_locked();
    }
    if (atomic_exchange_explicit(&look_show_request, false, memory_order_acq_rel) &&
        look_state == LOOK_DARK) {
        look_state = LOOK_FADING_IN;
        backlight_fade((int32_t)settings.appearance.brightness[CLUSTER_SCREEN_CENTER],
                       LOOK_FADE_IN_MS, look_lit);
    }
    civic_try_load();
    audi_dis_try_load();
    if (!atomic_load_explicit(&display_ready, memory_order_acquire)) return;

    vehicle_fast_state_t vehicle;
    hondata_state_t hondata;
    hondata_can_diagnostics_t diagnostics;
    hondata_can_get_vehicle_fast(&vehicle);
    hondata_can_get_state(&hondata);
    hondata_can_get_diagnostics(&diagnostics);
    const unsigned fuel = atomic_load_explicit(&node_fuel, memory_order_relaxed);
    if (fuel != UINT32_MAX) {
        vehicle.fuel_level_tenths_percent = (uint16_t)fuel;
        vehicle.valid_channels |= vehicle_data_channel_mask(VEHICLE_DATA_FUEL_LEVEL);
    }

    air_overlay_update(
        atomic_load_explicit(&air_view_open, memory_order_acquire));
    climate_overlay_update(
        atomic_load_explicit(&climate_view_open, memory_order_acquire));
    rec_badge_update();
    link_banner_update();

    char text[24];
    const uint64_t odometer_tenths_miles =
        (odometer_get_meters() * 10000ULL) / 1609344ULL;
    snprintf(text, sizeof(text), "%06" PRIu64 ".%" PRIu64,
             odometer_tenths_miles / 10ULL, odometer_tenths_miles % 10ULL);
    center_ui_label_set_text(odometer_label, text);
    if (civic.active) civic_counters_update();

    char digit[4];
    const char *gear = gear_text(&hondata, &vehicle, diagnostics.live_data,
                                 digit, sizeof(digit));
    center_ui_label_set_text(gear_label, gear);
    audi_dis_update(&vehicle, diagnostics.live_data, gear, &settings);
}

/* ---- Startup sweep ------------------------------------------------------- */

static void startup_sweep_value(void *target, int32_t rpm)
{
    (void)target;
    tach_set_rpm((uint16_t)rpm);
    if (civic.active && civic.swap) {
        /* The speedo-in-the-centre layout sweeps its speedo needle; the
         * first live speed redraws it from zero. */
        const civic_ek_trim_t *trim = civic.trim;
        const float scale = 800.0f / 480.0f;
        gauge_needle_set(&civic.needle, 400.0f, 400.0f, trim->speedo_length * scale,
                         trim->speedo_tail * scale,
                         trim->speedo_start_deg +
                             trim->speedo_sweep_deg * (float)rpm / RPM_SCALE_MAX);
        civic.speed_shown = INT32_MIN;
    }
}

static void startup_sweep_complete(lv_anim_t *animation)
{
    (void)animation;
    atomic_store_explicit(&startup_sweep_finished, true, memory_order_release);
    /* The ready flag is set on the next refresh. An SD theme hides the
     * built-in needle the sweep moves, so nothing else may redraw. */
    lv_obj_invalidate(lv_screen_active());
}

static void start_sweep(void)
{
    if (atomic_exchange_explicit(&startup_sweep_started, true,
                                 memory_order_acq_rel)) {
        return;
    }
    ESP_LOGI(TAG, "Boot screen done; starting tach sweep");
    lv_anim_t animation;
    lv_anim_init(&animation);
    lv_anim_set_exec_cb(&animation, startup_sweep_value);
    lv_anim_set_values(&animation, 0, RPM_SCALE_MAX);
    lv_anim_set_duration(&animation, 900);
    lv_anim_set_reverse_duration(&animation, 700);
    lv_anim_set_path_cb(&animation, lv_anim_path_ease_in_out);
    lv_anim_set_completed_cb(&animation, startup_sweep_complete);
    lv_anim_start(&animation);
}

static void cover_opacity(void *cover, int32_t opacity)
{
    lv_obj_set_style_opa(cover, (lv_opa_t)opacity, LV_PART_MAIN);
}

static void boot_cover_faded(lv_anim_t *animation)
{
    (void)animation;
    lv_obj_set_hidden(boot_cover, true);
}

/* Follows the boot phase center_link drives: black while the sides catch
 * up, the logo for SHOW, then a quick fade into the tach sweep. */
static void boot_frame(lv_timer_t *timer)
{
    const int phase = atomic_load_explicit(&boot_phase, memory_order_acquire);
    if (phase == CLUSTER_BOOT_SHOW && lv_obj_is_hidden(boot_logo)) {
        lv_obj_set_hidden(boot_logo, false);
        lv_obj_fade_in(boot_logo, BOOT_FADE_MS, 0);
    } else if (phase == CLUSTER_BOOT_SWEEP) {
        lv_anim_t fade;
        lv_anim_init(&fade);
        lv_anim_set_var(&fade, boot_cover);
        lv_anim_set_values(&fade, LV_OPA_COVER, LV_OPA_TRANSP);
        lv_anim_set_duration(&fade, BOOT_FADE_MS);
        lv_anim_set_exec_cb(&fade, cover_opacity);
        lv_anim_set_completed_cb(&fade, boot_cover_faded);
        lv_anim_start(&fade);
        start_sweep();
        lv_timer_delete(timer);
    }
}

/* The backlight comes on with the first rendered frame (the boot cover is
 * black); the sweep waits for the synchronized boot screen. */
static void refresh_complete(lv_event_t *event)
{
    (void)event;
    if (!atomic_exchange_explicit(&first_frame_shown, true,
                                  memory_order_acq_rel)) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(bsp_display_backlight_on());
        ESP_LOGI(TAG, "First frame ready; waiting for the boot screen");
    } else if (atomic_load_explicit(&startup_sweep_finished,
                                    memory_order_acquire) &&
               !atomic_exchange_explicit(&display_ready, true,
                                         memory_order_acq_rel)) {
        ESP_LOGI(TAG, "Startup tach sweep complete");
    }
}

/* ---- Construction -------------------------------------------------------- */

static lv_obj_t *led_create(lv_obj_t *screen, int32_t x_offset)
{
    lv_obj_t *led = lv_obj_create(screen);
    lv_obj_set_size(led, 24, 24);
    lv_obj_align(led, LV_ALIGN_CENTER, x_offset, 342);
    lv_obj_set_style_radius(led, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_border_width(led, 2, LV_PART_MAIN);
    lv_obj_set_scrollable(led, false);
    return led;
}

/* Drums across a printed counter window, as many as it has cells. */
static void drums_create(civic_drum_t *drums, size_t cells, int32_t x0,
                         int32_t y0, int32_t x1, int32_t y1, bool white_last)
{
    const lv_font_t *font = &dash_micro_35;
    const int32_t line = lv_font_get_line_height(font);
    const int32_t width = (x1 - x0) / (int32_t)cells;
    const int32_t height = y1 - y0;
    for (size_t index = 0; index < cells; ++index) {
        civic_drum_t *drum = &drums[index];
        lv_obj_t *cell = lv_obj_create(civic.layer);
        lv_obj_remove_style_all(cell);
        lv_obj_set_pos(cell, x0 + (int32_t)index * width, y0);
        lv_obj_set_size(cell, width, height);
        lv_obj_set_clickable(cell, false);
        lv_obj_set_scrollable(cell, false);
        const bool white = white_last && index + 1U == cells;
        drum->strip = center_ui_label_create(cell, "0\n0\n0", font,
                                             white ? 0x1C1C1EU : 0xC8C8C2U);
        /* The digits above and below just peek in at the window's edges. */
        drum->pitch = height / 2 + 8;
        lv_obj_set_style_text_line_space(drum->strip, drum->pitch - line,
                                         LV_PART_MAIN);
        lv_obj_set_width(drum->strip, width);
        lv_obj_set_style_text_align(drum->strip, LV_TEXT_ALIGN_CENTER,
                                    LV_PART_MAIN);
        drum->rest_y = (height - line) / 2 - drum->pitch;
        lv_obj_set_pos(drum->strip, 0, drum->rest_y);
        drum->digit = -1;
        drum->offset = 0;
    }
}

/* Shows digit, rolled fraction (0-1) of the way to the next one. */
static void drum_set(civic_drum_t *drum, int digit, float fraction)
{
    if (digit != drum->digit) {
        const char text[] = {(char)('0' + (digit + 9) % 10), '\n',
                             (char)('0' + digit), '\n',
                             (char)('0' + (digit + 1) % 10), '\0'};
        center_ui_label_set_text(drum->strip, text);
        drum->digit = digit;
    }
    const int32_t offset = (int32_t)(fraction * (float)drum->pitch);
    if (offset != drum->offset) {
        lv_obj_set_y(drum->strip, drum->rest_y - offset);
        drum->offset = offset;
    }
}

/* Whole value on the drums; the last drum rolls with the fraction, and each
 * drum before it rolls along while every drum after it shows 9. */
static void drums_set(civic_drum_t *drums, size_t cells, uint64_t whole,
                      float fraction)
{
    for (size_t index = cells; index-- > 0;) {
        const int digit = (int)(whole % 10ULL);
        drum_set(&drums[index], digit, fraction);
        if (digit != 9) fraction = 0.0f;
        whole /= 10ULL;
    }
}

/* Odometer and trip A in tenths of a mile (or km), per the units setting. */
static void civic_counters_update(void)
{
    /* In millimetres so a mile is exact (1609.344 m), as on the phone. */
    const uint64_t unit_mm = settings.units.distance_km ? 1000000ULL : 1609344ULL;
    const uint64_t odo_tenths_mm = odometer_get_meters() * 10000ULL;
    if (civic.miles_only) {
        const uint64_t odo_mm = odo_tenths_mm / 10ULL;
        drums_set(civic.odo_miles, CIVIC_ODO_MILES_CELLS, odo_mm / unit_mm,
                  (float)(odo_mm % unit_mm) / (float)unit_mm);
    } else {
        drums_set(civic.odo, CIVIC_ODO_CELLS, odo_tenths_mm / unit_mm,
                  (float)(odo_tenths_mm % unit_mm) / (float)unit_mm);
    }
    const uint64_t trip_tenths_mm = odometer_get_trip_a_meters() * 10000ULL;
    const uint64_t trip_tenths = trip_tenths_mm / unit_mm;
    drums_set(civic.trip, CIVIC_TRIP_CELLS, trip_tenths,
              (float)(trip_tenths_mm % unit_mm) / (float)unit_mm);

    const int lamp_on = trip_tenths >= CIVIC_TRIP_FULL_TENTHS;
    if (lamp_on == civic.lamp_on) return;
    civic.lamp_on = lamp_on;
    lv_obj_set_style_bg_color(civic.lamp,
        lv_color_hex(lamp_on ? CIVIC_LAMP_ON_RGB : CIVIC_LAMP_OFF_RGB),
        LV_PART_MAIN);
    lv_obj_set_style_border_color(civic.lamp,
        lv_color_hex(lamp_on ? CIVIC_LAMP_ON_RGB : CIVIC_LAMP_OFF_BORDER_RGB),
        LV_PART_MAIN);
    lv_obj_set_style_shadow_width(civic.lamp, lamp_on ? 14 : 0, LV_PART_MAIN);
}

static void civic_create(lv_obj_t *screen)
{
    civic.layer = lv_obj_create(screen);
    lv_obj_remove_style_all(civic.layer);
    lv_obj_set_size(civic.layer, 800, 800);
    lv_obj_center(civic.layer);
    lv_obj_set_clickable(civic.layer, false);
    lv_obj_set_style_bg_color(civic.layer, lv_color_hex(0x2A2A2E), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(civic.layer, LV_OPA_COVER, LV_PART_MAIN);

    civic.face = lv_image_create(civic.layer);
    lv_obj_set_pos(civic.face, 0, 0);
    lv_obj_set_clickable(civic.face, false);
    civic.missing = center_ui_label_create(
        civic.layer, "CIVIC EK THEME NOT ON SD CARD\nrun tools/theme_push.py",
        &lv_font_montserrat_24, 0xF2F2EE);
    lv_obj_align(civic.missing, LV_ALIGN_CENTER, 0, -160);

    drums_create(civic.odo, CIVIC_ODO_CELLS, CIVIC_EK_ODO_X0, CIVIC_EK_ODO_Y0,
                 CIVIC_EK_ODO_X1, CIVIC_EK_ODO_Y1, true);
    drums_create(civic.odo_miles, CIVIC_ODO_MILES_CELLS, CIVIC_EK_ODO_X0,
                 CIVIC_EK_ODO_Y0, CIVIC_EK_ODO_X1, CIVIC_EK_ODO_Y1, false);
    for (size_t index = 0; index < CIVIC_ODO_MILES_CELLS; ++index) {
        lv_obj_set_hidden(lv_obj_get_parent(civic.odo_miles[index].strip), true);
    }
    drums_create(civic.trip, CIVIC_TRIP_CELLS, CIVIC_EK_TRIP_X0, CIVIC_EK_TRIP_Y0,
                 CIVIC_EK_TRIP_X1, CIVIC_EK_TRIP_Y1, true);
    civic.trim_index = 0U;
    civic.trim = civic_ek_trim(0U);
    civic.speed_shown = INT32_MIN;

    /* Drawn last so it passes over the printed hub and the counters. */
    civic.lamp = lv_obj_create(civic.layer);
    lv_obj_remove_style_all(civic.lamp);
    lv_obj_set_style_radius(civic.lamp, 3, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(civic.lamp, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(civic.lamp, 1, LV_PART_MAIN);
    lv_obj_set_style_shadow_color(civic.lamp, lv_color_hex(CIVIC_LAMP_ON_RGB),
                                  LV_PART_MAIN);
    lv_obj_set_clickable(civic.lamp, false);
    civic.lamp_on = -1;

    gauge_needle_init(&civic.needle, civic.layer, 14, civic.trim->needle_rgb);
    civic.needle_rgb = civic.trim->needle_rgb;
    lv_obj_set_hidden(civic.layer, true);
}

/* Loads the face from the SD card; retried from status_update until it
 * is there (the card can be pushed after the theme was picked). */
static void civic_try_load(void)
{
    static uint32_t last_try_ms;
    if (!civic.active || civic.loaded) return;
    const uint32_t now = uptime_ms();
    if (last_try_ms != 0U && now - last_try_ms < 2000U) return;
    last_try_ms = now;
    civic.loaded = theme_service_load_rgb565(
        civic.trim->folder, civic.swap ? CIVIC_EK_SPEEDO_CENTRE : CIVIC_EK_TACH_CENTRE,
        800, 800, &civic.image) == ESP_OK;
    if (civic.loaded) lv_image_set_src(civic.face, &civic.image);
    lv_obj_set_hidden(civic.missing, civic.loaded);
}

static void dial_create(lv_obj_t *screen)
{
    static const uint8_t *const face_starts[CLUSTER_THEME_BUILTIN_COUNT] = {
        tach_face_png_start, graphite_tach_face_png_start,
    };
    static const uint8_t *const face_ends[CLUSTER_THEME_BUILTIN_COUNT] = {
        tach_face_png_end, graphite_tach_face_png_end,
    };

    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    for (size_t theme = 0; theme < CLUSTER_THEME_BUILTIN_COUNT; ++theme) {
        center_ui_png_init(&tach_face_images[theme], face_starts[theme],
                           face_ends[theme], 800, 800);
        center_ui_flatten_to_rgb565(&tach_face_images[theme]);
        tach_backgrounds[theme] = lv_image_create(screen);
        lv_image_set_src(tach_backgrounds[theme], &tach_face_images[theme]);
        lv_obj_center(tach_backgrounds[theme]);
        lv_obj_set_clickable(tach_backgrounds[theme], false);
        center_ui_theme_image_set_active(tach_backgrounds[theme], false);
    }

    for (size_t index = 0; index < RPM_GLOW_LAYER_COUNT; ++index) {
        lv_obj_t *glow = lv_arc_create(screen);
        rpm_glow_layers[index] = glow;
        lv_obj_set_size(glow, classic_glow_diameters[index],
                        classic_glow_diameters[index]);
        lv_obj_center(glow);
        lv_arc_set_bg_angles(glow, 140, 40);
        lv_arc_set_range(glow, 0, RPM_SCALE_MAX);
        lv_arc_set_value(glow, 0);
        lv_obj_remove_style(glow, NULL, LV_PART_KNOB);
        lv_obj_set_clickable(glow, false);
        lv_obj_set_style_arc_opa(glow, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_arc_width(glow, 10, LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(glow, classic_glow_opacities[index],
                                 LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(glow, true, LV_PART_INDICATOR);
    }

    /* Needle geometry matches the face: 0 rpm at 140 degrees, 260 degree
     * sweep, tip at 363 px (see assets/LVGL_NOTES.md). */
    rpm_scale = lv_scale_create(screen);
    lv_obj_set_size(rpm_scale, 800, 800);
    lv_obj_center(rpm_scale);
    lv_scale_set_mode(rpm_scale, LV_SCALE_MODE_ROUND_INNER);
    lv_scale_set_range(rpm_scale, 0, RPM_SCALE_MAX);
    lv_scale_set_angle_range(rpm_scale, 260);
    lv_scale_set_rotation(rpm_scale, 140);
    lv_scale_set_total_tick_count(rpm_scale, 0);
    lv_scale_set_label_show(rpm_scale, false);
    lv_obj_set_style_bg_opa(rpm_scale, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_arc_width(rpm_scale, 0, LV_PART_MAIN);

    rpm_needle = lv_line_create(rpm_scale);
    lv_obj_set_style_line_width(rpm_needle, 7, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(rpm_needle, true, LV_PART_MAIN);
    lv_scale_set_line_needle_value(rpm_scale, rpm_needle, RPM_NEEDLE_LENGTH, 0);

    rpm_needle_hub = lv_obj_create(screen);
    lv_obj_set_size(rpm_needle_hub, 100, 100);
    lv_obj_center(rpm_needle_hub);
    lv_obj_set_style_radius(rpm_needle_hub, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(rpm_needle_hub, lv_color_hex(0x0E0E0F),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(rpm_needle_hub, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(rpm_needle_hub, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(rpm_needle_hub, false);

    gear_caption = center_ui_label_create(
        screen, "GEAR", &lv_font_montserrat_14, 0x9A9A96);
    lv_obj_align(gear_caption, LV_ALIGN_CENTER, 0, 148);
    gear_label = center_ui_label_create(
        screen, "--", &lv_font_montserrat_24, 0xECECE7);
    lv_obj_align(gear_label, LV_ALIGN_CENTER, 0, 174);

    odo_caption = center_ui_label_create(
        screen, "ODO", &lv_font_montserrat_14, 0x9A9A96);
    lv_obj_align(odo_caption, LV_ALIGN_CENTER, 0, 253);

    odo_window = lv_obj_create(screen);
    lv_obj_set_size(odo_window, 190, 56);
    lv_obj_align(odo_window, LV_ALIGN_CENTER, 0, 292);
    lv_obj_set_scrollable(odo_window, false);
    lv_obj_set_style_radius(odo_window, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(odo_window, lv_color_hex(0x090909), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(odo_window, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(odo_window, 2, LV_PART_MAIN);
    lv_obj_set_style_border_color(odo_window, lv_color_hex(0x575754),
                                  LV_PART_MAIN);
    lv_obj_set_style_pad_all(odo_window, 0, LV_PART_MAIN);
    odometer_label = center_ui_label_create(
        odo_window, "002300.0", &lv_font_montserrat_24, 0xECECE3);
    lv_obj_center(odometer_label);

    vtec_led = led_create(screen, -42);
    shift_led = led_create(screen, 42);
    civic_create(screen);
    audi_dis_create(screen);
    /* Above every tach face, under the pop-ups. */
    rec_badge_create(screen);
    link_banner_create(screen);

    air_overlay_create(screen);
    climate_overlay_create(screen);
    apply_settings_locked();
}

void center_display_start(void)
{
    bsp_display_cfg_t config = {
        .lv_adapter_cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation = ESP_LV_ADAPTER_ROTATE_0,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
    };

    ESP_LOGI(TAG, "Starting LVGL on Waveshare 3.4C 800x800 display");
    if (bsp_display_start_with_config(&config) == NULL) {
        ESP_LOGE(TAG, "Failed to start BSP display");
        ESP_ERROR_CHECK(ESP_FAIL);
    }
    ESP_ERROR_CHECK(esp_lv_decoder_init(&image_decoder));
    ESP_ERROR_CHECK(bsp_display_lock(UINT32_MAX));
    dial_create(lv_screen_active());
    boot_cover = center_ui_panel_create(lv_layer_top(), 0x000000);
    lv_obj_set_hidden(boot_cover, false);
    center_ui_png_init(&boot_logo_image, boot_logo_png_start, boot_logo_png_end,
                       BOOT_LOGO_WIDTH, BOOT_LOGO_HEIGHT);
    center_ui_flatten_to_rgb565(&boot_logo_image);
    boot_logo = lv_image_create(boot_cover);
    lv_image_set_src(boot_logo, &boot_logo_image);
    lv_obj_center(boot_logo);
    lv_obj_set_hidden(boot_logo, true);
    lv_timer_create(boot_frame, 30, NULL);
    lv_timer_create(status_update, STATUS_PERIOD_MS, NULL);
    lv_timer_create(needle_frame, NEEDLE_FRAME_PERIOD_MS, NULL);
    lv_display_add_event_cb(lv_display_get_default(), refresh_complete,
                            LV_EVENT_REFR_READY, NULL);
    bsp_display_unlock();
    ESP_LOGI(TAG, "LVGL center dial active");
}

void center_display_settings_changed(const cluster_settings_t *changed,
                                     void *context)
{
    (void)changed;
    (void)context;
    atomic_store_explicit(&settings_pending, true, memory_order_release);
}

void center_display_show_view(cluster_display_view_t view)
{
    atomic_store_explicit(&air_view_open, view == CLUSTER_VIEW_AIR_RIDE,
                          memory_order_release);
    atomic_store_explicit(&climate_view_open, view == CLUSTER_VIEW_CLIMATE,
                          memory_order_release);
}

uint8_t *center_display_snapshot(size_t *size)
{
    if (bsp_display_lock(1000) != ESP_OK) return NULL;
    lv_draw_buf_t *shot = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    uint8_t *copy = NULL;
    if (shot) {
        const size_t bytes = (size_t)shot->header.h * shot->header.stride;
        copy = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM);
        if (copy) {
            memcpy(copy, shot->data, bytes);
            *size = bytes;
        }
        lv_draw_buf_destroy(shot);
    }
    bsp_display_unlock();
    return copy;
}

bool center_display_look_busy(void)
{
    return atomic_load_explicit(&look_busy, memory_order_acquire);
}

void center_display_look_show(void)
{
    atomic_store_explicit(&look_show_request, true, memory_order_release);
}

bool center_display_first_frame(void)
{
    return atomic_load_explicit(&first_frame_shown, memory_order_acquire);
}

void center_display_boot(cluster_boot_phase_t phase)
{
    atomic_store_explicit(&boot_phase, (int)phase, memory_order_release);
}

void center_display_set_node_fuel(uint16_t tenths_percent, bool valid)
{
    atomic_store_explicit(&node_fuel, valid ? tenths_percent : UINT32_MAX,
                          memory_order_relaxed);
}

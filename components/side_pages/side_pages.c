#include "side_pages.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "civic_ek.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "settings_schema.h"
#include "side_display.h"
#include "side_image.h"
#include "side_pages_internal.h"
#include "side_speedometer.h"
#include "vehicle_data.h"

SIDE_BLOB_DECLARE(face_480_rgb565);

#define LOCK_TIMEOUT_MS 100
/* Never skip showing or clearing the update screen. */
#define UPDATE_LOCK_TIMEOUT_MS 2000

/* The data-driven pages come first. */
typedef enum {
    PAGE_DATA,
    PAGE_GAUGES,
    PAGE_PEAKS,
    PAGE_TIMER,
    PAGE_SPEEDOMETER,
    PAGE_PRESSURE,
    PAGE_COUNT,
} side_page_t;

static const side_page_ops_t *const data_pages[] = {
    [PAGE_DATA] = &data_page_ops,
    [PAGE_GAUGES] = &gauges_page_ops,
    [PAGE_PEAKS] = &peaks_page_ops,
    [PAGE_TIMER] = &timer_page_ops,
};
#define DATA_PAGE_COUNT (sizeof(data_pages) / sizeof(data_pages[0]))

static const struct {
    cluster_display_view_t view;
    side_page_t page;
} view_pages[] = {
    {CLUSTER_VIEW_DATA, PAGE_DATA},
    {CLUSTER_VIEW_GAUGES, PAGE_GAUGES},
    {CLUSTER_VIEW_PEAKS, PAGE_PEAKS},
    {CLUSTER_VIEW_TIMER, PAGE_TIMER},
    {CLUSTER_VIEW_SPEEDOMETER, PAGE_SPEEDOMETER},
    {CLUSTER_VIEW_PRESSURE, PAGE_PRESSURE},
};

static const side_pages_config_t *config;
/* Classic's woven face behind the pages the firmware draws itself. */
static side_image_t classic_face;
static lv_obj_t *face_backdrops[PAGE_COUNT];
static lv_obj_t *screens[PAGE_COUNT];
static side_page_t page;
static uint32_t offline_rgb = 0x84868DU;
static atomic_bool center_online = ATOMIC_VAR_INIT(false);
static atomic_uint_fast32_t center_lost = ATOMIC_VAR_INIT(0);

/* The network task only stores the newest sample; an LVGL timer applies it,
 * so a slow frame never backs up the receive queue (lost heartbeats made
 * the display think the P4 had gone). */
#define VEHICLE_APPLY_MS 20U
static portMUX_TYPE vehicle_lock = portMUX_INITIALIZER_UNLOCKED;
static cluster_vehicle_fast_t pending_vehicle;
static bool vehicle_pending;
static void vehicle_apply(lv_timer_t *timer);

/* The P4 resends the settings every second; only a new revision is applied
 * (applying restyles every page and redraws whole backgrounds). */
static bool settings_applied;
static uint16_t applied_revision;
static atomic_uint_fast8_t current_view = ATOMIC_VAR_INIT(CLUSTER_VIEW_DATA);
static struct {
    lv_obj_t *cover;
    lv_obj_t *ring;
    lv_obj_t *percent;
} update_screen;

/* ---- Synchronized boot ----------------------------------------------------
 * The panel stays dark (backlight off) until the P4 says SHOW, so all three
 * screens light together; SWEEP fades the boot screen into a gauge sweep.
 * Fallbacks: alone after BOOT_ALONE_MS with no P4, and straight to live
 * data when the P4 is already running (this display restarted). */
#define BOOT_ALONE_MS 12000LL
#define BOOT_LATE_MS 2000LL
#define BOOT_SHOW_MS 5000LL
#define BOOT_SHOW_TIMEOUT_MS 7000LL
#define BOOT_SWEEP_UP_MS 900LL
#define BOOT_SWEEP_DOWN_MS 700LL
#define BOOT_FADE_MS 250U

typedef enum { BOOT_DARK, BOOT_SHOWING, BOOT_SWEEPING, BOOT_DONE } boot_state_t;

static boot_state_t boot_state = BOOT_DARK;
static int64_t boot_state_us;
static bool boot_alone;
static lv_obj_t *boot_cover;
static lv_timer_t *boot_timer;
static atomic_int boot_request = ATOMIC_VAR_INIT(-1);
static atomic_bool boot_message_seen = ATOMIC_VAR_INIT(false);
static atomic_int_fast64_t center_first_seen_us = ATOMIC_VAR_INIT(0);
static atomic_bool panel_lit = ATOMIC_VAR_INIT(false);
static atomic_bool boot_done = ATOMIC_VAR_INIT(false);
static atomic_uint_fast8_t wanted_brightness = ATOMIC_VAR_INIT(95U);

/* A new theme, trim or layout: fade the backlight out, switch while dark,
 * tell the P4 once the face is drawn, and fade in when the P4 says all three
 * are ready (or after LOOK_SHOW_TIMEOUT_MS on our own). */
typedef enum {
    LOOK_IDLE,
    LOOK_FADING_OUT,
    LOOK_LOADING, /* switched; waiting for the face to load and draw */
    LOOK_WAITING, /* ready; waiting for the P4's SHOW */
    LOOK_FADING_IN,
} look_state_t;
#define LOOK_FADE_OUT_MS 220U
#define LOOK_FADE_IN_MS 450U
#define LOOK_SETTLE_MS 120   /* frames drawn after the face, before READY */
#define LOOK_LOAD_TIMEOUT_MS 6000
#define LOOK_SHOW_TIMEOUT_MS 5000
#define LOOK_READY_RESEND_MS 400
static look_state_t look_state = LOOK_IDLE;
static cluster_left_settings_t look_next;
static uint16_t look_revision;
static int64_t look_state_us;
static int64_t look_ready_sent_us;
static int32_t backlight_shown = 95;
static atomic_int look_show_request = ATOMIC_VAR_INIT(-1);
static uint8_t applied_theme = 0xFFU, applied_trim = 0xFFU;
static bool applied_swap;
static lv_timer_t *look_timer;

/* Civic EK replaces every page with its gauge; the trim's face comes from
 * the SD card (or the P4) through config->load_theme_file on a worker task,
 * which loads again whenever the trim changes. */
#define CIVIC_FACE_BYTES (480U * 480U * 2U)
#define CIVIC_RETRY_MS 3000U
#define CIVIC_TRIM_NONE 0xFFU
static lv_obj_t *civic_screen;
static bool civic_active;
/* The face this display needs: the trim, plus 0x10 when the left display
 * shows the tach (swapped layout). */
static uint8_t civic_face = CIVIC_TRIM_NONE;
static atomic_bool civic_wanted = ATOMIC_VAR_INIT(false);
static atomic_uint_fast8_t civic_face_wanted = ATOMIC_VAR_INIT(0U);
/* The face the loader last put up, for the look switch to wait on. */
static atomic_uint_fast8_t civic_face_loaded = ATOMIC_VAR_INIT(0xFFU);
#define CIVIC_FACE_SWAPPED 0x10U
static TaskHandle_t civic_loader;

/* Audi B6: one face per display from the SD card, loaded once. */
#define AUDI_FOLDER "audi_b6"
static lv_obj_t *audi_screen;
static bool audi_active;
static atomic_bool audi_wanted = ATOMIC_VAR_INIT(false);
static TaskHandle_t audi_loader;
static atomic_bool audi_face_loaded = ATOMIC_VAR_INIT(false);

static void boot_cover_create(void);
static void boot_tick(lv_timer_t *timer);
static void look_tick(lv_timer_t *timer);

uint32_t side_pages_center_lost_count(void)
{
    return atomic_load_explicit(&center_lost, memory_order_relaxed);
}

bool side_pages_center_online(void)
{
    return atomic_load_explicit(&center_online, memory_order_acquire);
}

lv_obj_t *side_pages_label_create(lv_obj_t *parent, const char *text,
                                  const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return label;
}

void side_pages_label_set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

static bool page_for_view(cluster_display_view_t view, side_page_t *result)
{
    for (size_t index = 0; index < sizeof(view_pages) / sizeof(view_pages[0]);
         ++index) {
        if (view_pages[index].view == view) {
            *result = view_pages[index].page;
            return true;
        }
    }
    return false;
}

static void update_offline_locked(void)
{
    const bool offline = !side_pages_center_online();
    for (size_t index = 0; index < DATA_PAGE_COUNT; ++index) {
        data_pages[index]->set_offline(offline);
    }
    side_speedometer_set_offline(offline, offline_rgb);
    pressure_page_set_offline(offline);
}

/* Every change is reported so the P4 knows what is shown. */
static void switch_page_locked(side_page_t next)
{
    if (next == page) return;
    page = next;
    for (size_t index = 0; index < sizeof(view_pages) / sizeof(view_pages[0]);
         ++index) {
        if (view_pages[index].page != next) continue;
        atomic_store_explicit(&current_view, view_pages[index].view,
                              memory_order_release);
        if (config->view_changed) config->view_changed(view_pages[index].view);
    }
}

cluster_display_view_t side_pages_current_view(void)
{
    return (cluster_display_view_t)atomic_load_explicit(&current_view,
                                                        memory_order_acquire);
}

void side_pages_create(lv_obj_t *screen, void *context)
{
    config = context;
    for (size_t index = 0; index < DATA_PAGE_COUNT; ++index) {
        screens[index] = index == PAGE_DATA ? screen : lv_obj_create(NULL);
        data_pages[index]->create(screens[index]);
    }
    screens[PAGE_SPEEDOMETER] = lv_obj_create(NULL);
    side_speedometer_create(screens[PAGE_SPEEDOMETER]);
    screens[PAGE_PRESSURE] = lv_obj_create(NULL);
    pressure_page_create(screens[PAGE_PRESSURE], config->air);
    side_air_init(config->air);

    static const side_page_t drawn_pages[] = {
        PAGE_GAUGES, PAGE_PEAKS, PAGE_TIMER, PAGE_PRESSURE,
    };
    if (side_image_init(&classic_face, 480, 480, SIDE_BLOB(face_480_rgb565),
                        SIDE_BLOB(face_480_rgb565)) == ESP_OK) {
        for (size_t index = 0; index < sizeof(drawn_pages) / sizeof(drawn_pages[0]);
             ++index) {
            lv_obj_t *backdrop = lv_image_create(screens[drawn_pages[index]]);
            lv_image_set_src(backdrop, &classic_face.dsc);
            lv_obj_set_pos(backdrop, 0, 0);
            lv_obj_set_clickable(backdrop, false);
            lv_obj_move_background(backdrop);
            face_backdrops[drawn_pages[index]] = backdrop;
        }
    }

    update_offline_locked();

    side_page_t first = PAGE_DATA;
    page_for_view(config->first_view, &first);
    atomic_store_explicit(&current_view, config->first_view,
                          memory_order_release);
    page = first;
    if (first != PAGE_DATA) lv_screen_load(screens[first]);

    civic_screen = civic_page_create(config->display);
    audi_screen = audi_page_create(config->display);
    lv_timer_create(vehicle_apply, VEHICLE_APPLY_MS, NULL);
    boot_cover_create();
    boot_state_us = esp_timer_get_time();
    boot_timer = lv_timer_create(boot_tick, 20, NULL);
    look_timer = lv_timer_create(look_tick, 40, NULL);
}

static void boot_cover_create(void)
{
    boot_cover = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(boot_cover);
    lv_obj_set_size(boot_cover, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(boot_cover, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(boot_cover, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(boot_cover, false);
    /* A white line running into a red one, like the logo's underline. */
    static const struct {
        int32_t x, width;
        uint32_t color;
    } strokes[] = {{90, 212, 0xECECE7U}, {306, 84, 0xE81E1EU}};
    for (size_t index = 0; index < sizeof(strokes) / sizeof(strokes[0]);
         ++index) {
        lv_obj_t *line = lv_obj_create(boot_cover);
        lv_obj_remove_style_all(line);
        lv_obj_set_pos(line, strokes[index].x, 238);
        lv_obj_set_size(line, strokes[index].width, 4);
        lv_obj_set_style_radius(line, 2, LV_PART_MAIN);
        lv_obj_set_style_bg_color(line, lv_color_hex(strokes[index].color),
                                  LV_PART_MAIN);
        lv_obj_set_style_bg_opa(line, LV_OPA_COVER, LV_PART_MAIN);
    }
}

static void light_panel(void)
{
    atomic_store_explicit(&panel_lit, true, memory_order_release);
    ESP_ERROR_CHECK_WITHOUT_ABORT(side_display_set_brightness(
        (uint8_t)atomic_load_explicit(&wanted_brightness,
                                      memory_order_acquire)));
}

static void cover_opacity(void *cover, int32_t opacity)
{
    lv_obj_set_style_opa(cover, (lv_opa_t)opacity, LV_PART_MAIN);
}

static void cover_faded(lv_anim_t *animation)
{
    (void)animation;
    lv_obj_set_hidden(boot_cover, true);
}

/* Made-up values for the sweep, fed to the pages that only display data
 * (never to Peaks or Timer, which would record them). */
static void sweep_feed(float level)
{
    const cluster_vehicle_fast_t vehicle = {
        .rpm = (uint16_t)(level * 9000.0f),
        .speed_tenths_kph = (uint16_t)(level * 2575.0f),
        .boost_tenths_kpa = (int16_t)(level * 2000.0f),
        .coolant_tenths_c = (int16_t)(level * 1300.0f),
        .intake_tenths_c = (int16_t)(level * 600.0f),
        .afr_thousandths = (uint16_t)(10000.0f + level * 8000.0f),
        .battery_mv = (uint16_t)(11000.0f + level * 4000.0f),
        .throttle_tenths_percent = (uint16_t)(level * 1000.0f),
        .fuel_level_tenths_percent = (uint16_t)(level * 1000.0f),
        .valid_channels = (1UL << VEHICLE_DATA_COUNT) - 1UL,
    };
    side_speedometer_update(vehicle.speed_tenths_kph, true);
    data_pages[PAGE_DATA]->update(&vehicle);
    data_pages[PAGE_GAUGES]->update(&vehicle);
    civic_page_update(&vehicle);
    audi_page_update(&vehicle);
    pressure_page_set_sweep(level);
}

static void boot_enter(boot_state_t state, int64_t now)
{
    boot_state = state;
    boot_state_us = now;
    if (state == BOOT_SHOWING) {
        light_panel();
    } else if (state == BOOT_SWEEPING) {
        lv_anim_t fade;
        lv_anim_init(&fade);
        lv_anim_set_var(&fade, boot_cover);
        lv_anim_set_values(&fade, LV_OPA_COVER, LV_OPA_TRANSP);
        lv_anim_set_duration(&fade, BOOT_FADE_MS);
        lv_anim_set_exec_cb(&fade, cover_opacity);
        lv_anim_set_completed_cb(&fade, cover_faded);
        lv_anim_start(&fade);
    } else if (state == BOOT_DONE) {
        lv_obj_set_hidden(boot_cover, true);
        pressure_page_set_sweep(-1.0f);
        if (!atomic_load_explicit(&panel_lit, memory_order_acquire)) {
            light_panel();
        }
        atomic_store_explicit(&boot_done, true, memory_order_release);
        lv_timer_delete(boot_timer);
        boot_timer = NULL;
    }
}

static void boot_tick(lv_timer_t *timer)
{
    (void)timer;
    const int64_t now = esp_timer_get_time();
    const int request = atomic_exchange_explicit(&boot_request, -1,
                                                 memory_order_acq_rel);
    const int64_t elapsed_ms = (now - boot_state_us) / 1000;
    switch (boot_state) {
    case BOOT_DARK: {
        const int64_t seen = atomic_load_explicit(&center_first_seen_us,
                                                  memory_order_acquire);
        if (request == CLUSTER_BOOT_SHOW) {
            boot_enter(BOOT_SHOWING, now);
        } else if (request == CLUSTER_BOOT_SWEEP) {
            light_panel();
            boot_enter(BOOT_SWEEPING, now);
        } else if (seen != 0 &&
                   !atomic_load_explicit(&boot_message_seen,
                                         memory_order_acquire) &&
                   now - seen >= BOOT_LATE_MS * 1000LL) {
            boot_enter(BOOT_DONE, now); /* the P4 finished booting long ago */
        } else if (elapsed_ms >= BOOT_ALONE_MS) {
            boot_alone = true;
            boot_enter(BOOT_SHOWING, now);
        }
        break;
    }
    case BOOT_SHOWING:
        if (request == CLUSTER_BOOT_SWEEP ||
            elapsed_ms >= (boot_alone ? BOOT_SHOW_MS : BOOT_SHOW_TIMEOUT_MS)) {
            boot_enter(BOOT_SWEEPING, now);
        }
        break;
    case BOOT_SWEEPING:
        if (elapsed_ms < BOOT_SWEEP_UP_MS) {
            sweep_feed((float)elapsed_ms / (float)BOOT_SWEEP_UP_MS);
        } else if (elapsed_ms < BOOT_SWEEP_UP_MS + BOOT_SWEEP_DOWN_MS) {
            sweep_feed(1.0f - (float)(elapsed_ms - BOOT_SWEEP_UP_MS) /
                                  (float)BOOT_SWEEP_DOWN_MS);
        } else {
            sweep_feed(0.0f);
            boot_enter(BOOT_DONE, now);
        }
        break;
    default:
        break;
    }
}

void side_pages_boot(cluster_boot_phase_t phase)
{
    atomic_store_explicit(&boot_message_seen, true, memory_order_release);
    if (phase == CLUSTER_BOOT_SHOW || phase == CLUSTER_BOOT_SWEEP) {
        atomic_store_explicit(&boot_request, (int)phase, memory_order_release);
    }
}

void side_pages_show_view(cluster_display_view_t view)
{
    side_page_t next;
    if (!page_for_view(view, &next)) return;
    if (side_display_lock(LOCK_TIMEOUT_MS) != ESP_OK) return;
    /* The P4 resends the page every second; reloading the shown screen
     * would redraw it. Civic EX shows its gauge only. */
    if (civic_active || audi_active || next == page) {
        side_display_unlock();
        return;
    }
    switch_page_locked(next);
    lv_screen_load(screens[page]);
    side_display_unlock();
}

void side_pages_page_action(cluster_page_action_t action)
{
    if (side_display_lock(LOCK_TIMEOUT_MS) != ESP_OK) return;
    if (action == CLUSTER_PAGE_ACTION_RESET_PEAKS) peaks_page_reset();
    else if (action == CLUSTER_PAGE_ACTION_RESET_TIMER) timer_page_reset();
    side_display_unlock();
}

void side_pages_set_center_online(bool online)
{
    if (!online && atomic_exchange_explicit(&center_online, false,
                                            memory_order_acq_rel)) {
        atomic_fetch_add_explicit(&center_lost, 1, memory_order_relaxed);
    }
    atomic_store_explicit(&center_online, online, memory_order_release);
    int64_t never = 0;
    if (online) {
        atomic_compare_exchange_strong(&center_first_seen_us, &never,
                                       esp_timer_get_time());
    }
    if (side_display_lock(LOCK_TIMEOUT_MS) != ESP_OK) return;
    update_offline_locked();
    side_display_unlock();
}

/* Waits for a trim change, then loads that trim's face (retrying until the
 * card or the P4 has it). Lives for the life of the app once started. */
static void civic_loader_task(void *argument)
{
    (void)argument;
    uint8_t loaded = CIVIC_TRIM_NONE;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CIVIC_RETRY_MS));
        const uint8_t wanted = (uint8_t)atomic_load_explicit(
            &civic_face_wanted, memory_order_acquire);
        if (!atomic_load_explicit(&civic_wanted, memory_order_acquire) ||
            wanted == loaded || !config->load_theme_file) {
            continue;
        }
        uint8_t *face = config->load_theme_file(
            civic_ek_trim(wanted & ~CIVIC_FACE_SWAPPED)->folder,
            config->display != CLUSTER_DISPLAY_LEFT ? CIVIC_EK_FUEL_TEMP
            : (wanted & CIVIC_FACE_SWAPPED)         ? CIVIC_EK_TACH_LEFT
                                                    : CIVIC_EK_SPEEDO_LEFT,
            CIVIC_FACE_BYTES);
        if (!face) continue; /* retried on the next timeout */
        if (side_display_lock(UPDATE_LOCK_TIMEOUT_MS) != ESP_OK) {
            heap_caps_free(face);
            continue;
        }
        civic_page_set_face(face);
        side_display_unlock();
        loaded = wanted;
        atomic_store_explicit(&civic_face_loaded, loaded, memory_order_release);
    }
}

/* Shows the Civic EK gauge instead of the pages (or puts the pages back),
 * in the given trim and layout; the loader task brings the face. */
static void set_civic_locked(bool active, uint8_t trim, bool swapped)
{
    /* Only the left display changes face when the layout swaps. */
    const bool left_tach = swapped && config->display == CLUSTER_DISPLAY_LEFT;
    const uint8_t face = (uint8_t)(trim | (left_tach ? CIVIC_FACE_SWAPPED : 0U));
    atomic_store_explicit(&civic_wanted, active, memory_order_release);
    atomic_store_explicit(&civic_face_wanted, face, memory_order_release);
    if (face != civic_face) {
        civic_face = face;
        civic_page_set_layout(trim, swapped);
    }
    if (active && !civic_loader) {
        xTaskCreate(civic_loader_task, "civic_face", 4096, NULL, 3,
                    &civic_loader);
    }
    if (civic_loader) xTaskNotifyGive(civic_loader);
    if (active == civic_active) return;
    civic_active = active;
    if (!audi_active) lv_screen_load(active ? civic_screen : screens[page]);
}

/* Loads this display's Audi face once the theme is picked (retrying until
 * the card or the P4 has it). */
static void audi_loader_task(void *argument)
{
    (void)argument;
    bool loaded = false; /* one face for the life of the app */
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(CIVIC_RETRY_MS));
        if (loaded || !atomic_load_explicit(&audi_wanted, memory_order_acquire) ||
            !config->load_theme_file) {
            continue;
        }
        uint8_t *face = config->load_theme_file(
            AUDI_FOLDER, config->display == CLUSTER_DISPLAY_LEFT
                             ? "tach_480.rgb565" : "speedo_480.rgb565",
            CIVIC_FACE_BYTES);
        if (!face) continue;
        if (side_display_lock(UPDATE_LOCK_TIMEOUT_MS) != ESP_OK) {
            heap_caps_free(face);
            continue;
        }
        audi_page_set_face(face);
        side_display_unlock();
        loaded = true;
        atomic_store_explicit(&audi_face_loaded, true, memory_order_release);
    }
}

/* Shows the Audi B6 gauge instead of the pages (or the Civic gauge, or the
 * pages, back). */
static void set_audi_locked(bool active)
{
    atomic_store_explicit(&audi_wanted, active, memory_order_release);
    if (active && !audi_loader) {
        xTaskCreate(audi_loader_task, "audi_face", 4096, NULL, 3, &audi_loader);
    }
    if (audi_loader && active) xTaskNotifyGive(audi_loader);
    if (active == audi_active) return;
    audi_active = active;
    lv_screen_load(active ? audi_screen : civic_active ? civic_screen : screens[page]);
}

static void backlight_step(void *unused, int32_t percent)
{
    (void)unused;
    backlight_shown = percent;
    ESP_ERROR_CHECK_WITHOUT_ABORT(side_display_set_brightness((uint8_t)percent));
}

static void backlight_fade(int32_t to, uint32_t ms, lv_anim_completed_cb_t done)
{
    lv_anim_delete(&look_state, backlight_step);
    lv_anim_t fade;
    lv_anim_init(&fade);
    lv_anim_set_var(&fade, &look_state);
    lv_anim_set_values(&fade, backlight_shown, to);
    lv_anim_set_duration(&fade, ms);
    lv_anim_set_path_cb(&fade, lv_anim_path_ease_in_out);
    lv_anim_set_exec_cb(&fade, backlight_step);
    lv_anim_set_completed_cb(&fade, done);
    lv_anim_start(&fade);
}

static void apply_now_locked(const cluster_left_settings_t *settings);

static void look_enter(look_state_t state)
{
    look_state = state;
    look_state_us = esp_timer_get_time();
}

static void look_dark(lv_anim_t *animation)
{
    (void)animation;
    apply_now_locked(&look_next);
    look_enter(LOOK_LOADING);
}

static void look_lit(lv_anim_t *animation)
{
    (void)animation;
    look_enter(LOOK_IDLE);
}

/* The new look's face is up (or it has none). */
static bool look_face_ready(void)
{
    if (audi_active) return atomic_load_explicit(&audi_face_loaded, memory_order_acquire);
    if (civic_active) {
        return atomic_load_explicit(&civic_face_loaded, memory_order_acquire) ==
               atomic_load_explicit(&civic_face_wanted, memory_order_acquire);
    }
    return true;
}

static void look_tick(lv_timer_t *timer)
{
    (void)timer;
    const int64_t now = esp_timer_get_time();
    const int64_t elapsed_ms = (now - look_state_us) / 1000;
    const int request = atomic_exchange_explicit(&look_show_request, -1, memory_order_acq_rel);
    switch (look_state) {
    case LOOK_LOADING:
        if ((look_face_ready() && elapsed_ms >= LOOK_SETTLE_MS) || elapsed_ms >= LOOK_LOAD_TIMEOUT_MS) {
            look_enter(LOOK_WAITING);
            look_ready_sent_us = 0;
        }
        break;
    case LOOK_WAITING:
        if (request == look_revision || elapsed_ms >= LOOK_SHOW_TIMEOUT_MS) {
            look_enter(LOOK_FADING_IN);
            backlight_fade((int32_t)atomic_load_explicit(&wanted_brightness, memory_order_acquire),
                           LOOK_FADE_IN_MS, look_lit);
        } else if (config->look_ready && now - look_ready_sent_us >= LOOK_READY_RESEND_MS * 1000LL) {
            /* Repeated: a broadcast can be lost, and the P4 counts it once. */
            look_ready_sent_us = now;
            config->look_ready(look_revision);
        }
        break;
    default:
        break;
    }
}

void side_pages_look_show(uint16_t revision)
{
    atomic_store_explicit(&look_show_request, (int)revision, memory_order_release);
}

void side_pages_apply_settings(const cluster_left_settings_t *settings)
{
    atomic_store_explicit(&wanted_brightness,
                          config->display == CLUSTER_DISPLAY_RIGHT
                              ? settings->right_brightness
                              : settings->brightness,
                          memory_order_release);
    /* The backlight stays off until the boot screen, and a look switch
     * drives it itself. */
    if (atomic_load_explicit(&panel_lit, memory_order_acquire) && look_state == LOOK_IDLE) {
        backlight_shown = (int32_t)atomic_load_explicit(&wanted_brightness, memory_order_acquire);
        ESP_ERROR_CHECK_WITHOUT_ABORT(side_display_set_brightness((uint8_t)backlight_shown));
    }
    if (settings_applied && settings->revision == applied_revision) return;
    if (side_display_lock(LOCK_TIMEOUT_MS) != ESP_OK) return;
    settings_applied = true;
    applied_revision = settings->revision;
    const bool look_changed = applied_theme != 0xFFU &&
        (settings->theme != applied_theme || settings->civic_trim != applied_trim ||
         settings->civic_swap != applied_swap);
    if (look_state == LOOK_FADING_OUT) {
        look_next = *settings; /* the newest, applied once dark */
        look_revision = look_changed ? settings->revision : look_revision;
    } else if (look_changed && atomic_load_explicit(&boot_done, memory_order_acquire) &&
               atomic_load_explicit(&panel_lit, memory_order_acquire)) {
        look_next = *settings;
        look_revision = settings->revision;
        if (look_state == LOOK_IDLE || look_state == LOOK_FADING_IN) {
            look_enter(LOOK_FADING_OUT);
            backlight_fade(0, LOOK_FADE_OUT_MS, look_dark);
        } else {
            apply_now_locked(settings); /* already dark: switch again */
            look_enter(LOOK_LOADING);
        }
    } else {
        apply_now_locked(settings);
    }
    side_display_unlock();
}

static void apply_now_locked(const cluster_left_settings_t *settings)
{
    applied_theme = settings->theme;
    applied_trim = settings->civic_trim;
    applied_swap = settings->civic_swap;
    const bool graphite = settings->theme == CLUSTER_THEME_GRAPHITE;
    if (side_image_set_boost(settings->side_boost)) {
        side_palette_refresh();
        civic_page_refresh_boost();
        audi_page_refresh_boost();
        lv_obj_invalidate(lv_screen_active());
    }
    offline_rgb = settings->offline_rgb;
    for (size_t index = 0; index < DATA_PAGE_COUNT; ++index) {
        data_pages[index]->apply_settings(settings, config->display);
    }
    for (size_t index = 0; index < PAGE_COUNT; ++index) {
        if (face_backdrops[index]) {
            lv_obj_set_hidden(face_backdrops[index], graphite);
        }
    }
    set_civic_locked(settings->theme == CLUSTER_THEME_CIVIC_EK,
                     settings->civic_trim, settings->civic_swap);
    set_audi_locked(settings->theme == CLUSTER_THEME_AUDI_B6);
    civic_page_apply_settings(settings);
    pressure_page_apply_settings(settings);
    side_speedometer_set_graphite(graphite);
    side_speedometer_set_accent(settings->tach_rgb);
    update_offline_locked();
}

/* Built on the top layer so it covers whichever page is loaded. */
static void update_screen_create_locked(void)
{
    lv_obj_t *cover = lv_obj_create(lv_layer_top());
    update_screen.cover = cover;
    lv_obj_remove_style_all(cover);
    lv_obj_set_size(cover, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(cover, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(cover, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(cover, false);

    lv_obj_t *ring = lv_arc_create(cover);
    update_screen.ring = ring;
    lv_obj_set_size(ring, 420, 420);
    lv_obj_center(ring);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_rotation(ring, 270);
    lv_arc_set_range(ring, 0, 100);
    lv_obj_remove_style(ring, NULL, LV_PART_KNOB);
    lv_obj_set_clickable(ring, false);
    lv_obj_set_style_arc_width(ring, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(ring, lv_color_hex(0x1C1D20U), LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, lv_color_hex(0xECECE7U),
                               LV_PART_INDICATOR);

    lv_obj_t *title = side_pages_label_create(cover, "UPDATING",
                                              &lv_font_montserrat_24,
                                              0xECECE7U);
    lv_obj_set_style_text_letter_space(title, 4, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -62);
    update_screen.percent = side_pages_label_create(
        cover, "0%", &lv_font_montserrat_48, 0xECECE7U);
    lv_obj_align(update_screen.percent, LV_ALIGN_CENTER, 0, 0);
    lv_obj_t *note = side_pages_label_create(cover, "Keep the ignition on",
                                             &lv_font_montserrat_14,
                                             0x84868DU);
    lv_obj_align(note, LV_ALIGN_CENTER, 0, 58);
}

void side_pages_show_update(int percent)
{
    if (side_display_lock(UPDATE_LOCK_TIMEOUT_MS) != ESP_OK) return;
    if (percent < 0) {
        if (update_screen.cover) lv_obj_set_hidden(update_screen.cover, true);
    } else {
        if (!update_screen.cover) update_screen_create_locked();
        if (percent > 100) percent = 100;
        char text[8];
        snprintf(text, sizeof(text), "%d%%", percent);
        side_pages_label_set_text(update_screen.percent, text);
        lv_arc_set_value(update_screen.ring, percent);
        lv_obj_set_hidden(update_screen.cover, false);
    }
    side_display_unlock();
}

void side_pages_update_vehicle(const cluster_vehicle_fast_t *vehicle)
{
    /* The boot sweep owns the gauges until it finishes. */
    if (!atomic_load_explicit(&boot_done, memory_order_acquire)) return;
    side_speedometer_update(
        vehicle->speed_tenths_kph,
        vehicle_data_channel_valid(vehicle->valid_channels,
                                   VEHICLE_DATA_SPEED));
    taskENTER_CRITICAL(&vehicle_lock);
    pending_vehicle = *vehicle;
    vehicle_pending = true;
    taskEXIT_CRITICAL(&vehicle_lock);
}

/* LVGL timer: hands the newest sample to the pages. Every data page keeps
 * tracking (peaks, timer) even while another page is on screen. */
static void vehicle_apply(lv_timer_t *timer)
{
    (void)timer;
    cluster_vehicle_fast_t vehicle;
    taskENTER_CRITICAL(&vehicle_lock);
    const bool fresh = vehicle_pending;
    vehicle = pending_vehicle;
    vehicle_pending = false;
    taskEXIT_CRITICAL(&vehicle_lock);
    if (!fresh) return;
    for (size_t index = 0; index < DATA_PAGE_COUNT; ++index) {
        data_pages[index]->update(&vehicle);
    }
    civic_page_update(&vehicle);
    audi_page_update(&vehicle);
}

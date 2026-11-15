#include "link_banner.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "air_link.h"
#include "center_link.h"
#include "center_ui.h"
#include "esp_timer.h"
#include "steering_service.h"

#define BANNER_WIDTH 330
#define DETAIL_WIDTH 230
#define BANNER_HEIGHT 62
#define TAG_HEIGHT 44
#define ROTATE_MS 3000
#define SHRINK_MS 10000
#define RECONNECTED_MS 3000
/* A node never heard since key-on is only reported after this. */
#define FIRST_CONTACT_MS 30000
/* The steering node holds its last assist this long after losing the dash
 * (LINK_HOLD_MS on the node), then eases to full over about 5 s. */
#define STEER_HOLD_MS 11000
#define STEER_EASE_MS 5000
/* Steering still waiting while the dash sees the engine running this long. */
#define ENGINE_SEEN_MS 5000
#define ENGINE_RPM 500U
#define NO_RPM_MS 30000

#define AMBER 0xFFB020
#define RED 0xFF4B3E
#define GREEN 0x4CD07A

enum { NODE_STEERING, NODE_CLIMATE, NODE_AIR, NODE_COUNT };

typedef struct {
    char title[40];
    char detail[64];
    uint32_t color;
    bool reconnected;
} item_t;

typedef struct {
    bool seen;
    bool was_online;
    int64_t back_us; /* came back online at, for the green note */
} node_track_t;

static lv_obj_t *banner;
/* Where it sits: the band under the odometer and above the REC badge, per
 * face (link_banner_place); kept if a face is chosen before it exists. */
static int32_t place_x;
static int32_t place_y = LINK_BANNER_Y;
static lv_obj_t *dot;
static lv_obj_t *text_box;
static lv_obj_t *title_label;
static lv_obj_t *detail_label;
static lv_obj_t *count_label;
static node_track_t tracks[NODE_COUNT];
static int64_t shown_since_us;
static uint32_t shown_signature;
static int64_t engine_since_us;     /* rpm >= ENGINE_RPM since */
static int64_t last_rpm_valid_us;
static atomic_uint_fast32_t rpm_report = ATOMIC_VAR_INIT(0U); /* bit 16: valid */

void link_banner_note_rpm(uint16_t rpm, bool valid)
{
    atomic_store_explicit(&rpm_report, (uint32_t)rpm | (valid ? 0x10000U : 0U),
                          memory_order_relaxed);
}

void link_banner_create(lv_obj_t *screen)
{
    banner = lv_obj_create(screen);
    lv_obj_remove_style_all(banner);
    lv_obj_set_style_bg_color(banner, lv_color_hex(0x0E0F11), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(banner, LV_OPA_90, LV_PART_MAIN);
    lv_obj_set_style_border_width(banner, 2, LV_PART_MAIN);
    lv_obj_set_style_border_opa(banner, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_radius(banner, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_pad_left(banner, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_right(banner, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_column(banner, 14, LV_PART_MAIN);
    lv_obj_set_flex_flow(banner, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(banner, false);
    lv_obj_set_clickable(banner, false);

    dot = lv_obj_create(banner);
    lv_obj_remove_style_all(dot);
    lv_obj_set_size(dot, 14, 14);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);

    /* Sized by its labels, so the small tag keeps its title. */
    text_box = lv_obj_create(banner);
    lv_obj_remove_style_all(text_box);
    lv_obj_set_size(text_box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(text_box, LV_FLEX_FLOW_COLUMN);
    title_label = center_ui_label_create(text_box, "", &lv_font_montserrat_24, AMBER);
    lv_obj_set_style_text_letter_space(title_label, 1, LV_PART_MAIN);
    detail_label = center_ui_label_create(text_box, "", &lv_font_montserrat_18, 0xD9D6CC);
    lv_label_set_long_mode(detail_label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(detail_label, DETAIL_WIDTH);
    count_label = center_ui_label_create(banner, "", &lv_font_montserrat_18, 0x8B9098);

    lv_obj_align(banner, LV_ALIGN_TOP_MID, place_x, place_y);
    lv_obj_set_hidden(banner, true);
}

void link_banner_place(int32_t x, int32_t y)
{
    place_x = x;
    place_y = y;
    if (banner) lv_obj_align(banner, LV_ALIGN_TOP_MID, x, y);
}

/* Online now; keeps the seen / came-back bookkeeping. */
static bool track(node_track_t *node, bool online, int64_t now_us)
{
    if (online && !node->was_online && node->seen) node->back_us = now_us;
    if (online) node->seen = true;
    node->was_online = online;
    return online;
}

static void add(item_t *items, int *count, const char *title, const char *detail,
                uint32_t color, bool reconnected)
{
    item_t *item = &items[(*count)++];
    snprintf(item->title, sizeof(item->title), "%s", title);
    snprintf(item->detail, sizeof(item->detail), "%s", detail);
    item->color = color;
    item->reconnected = reconnected;
}

static int collect(item_t *items, int64_t now_us)
{
    int count = 0;
    const bool past_first_contact = now_us / 1000 >= FIRST_CONTACT_MS;

    /* Engine as the dash sees it. */
    const uint32_t report = atomic_load_explicit(&rpm_report, memory_order_relaxed);
    const bool rpm_valid = (report & 0x10000U) != 0U;
    const uint16_t rpm = (uint16_t)report;
    if (rpm_valid) last_rpm_valid_us = now_us;
    if (rpm_valid && rpm >= ENGINE_RPM) {
        if (engine_since_us == 0) engine_since_us = now_us;
    } else {
        engine_since_us = 0;
    }

    /* Steering pump node. */
    steering_link_info_t steering;
    steering_service_link_info(&steering);
    node_track_t *node = &tracks[NODE_STEERING];
    if (track(node, steering.online, now_us)) {
        const bool engine_runs = engine_since_us != 0 &&
                                 (now_us - engine_since_us) / 1000 >= ENGINE_SEEN_MS;
        const bool no_rpm = (now_us - last_rpm_valid_us) / 1000 >= NO_RPM_MS &&
                            now_us / 1000 >= NO_RPM_MS;
        if (steering.waiting && (engine_runs || no_rpm)) {
            add(items, &count, "STEERING NOT RUNNING",
                engine_runs ? "No RPM seen - press Start in the app"
                            : "No RPM signal - press Start in the app",
                RED, false);
        } else if (node->back_us && (now_us - node->back_us) / 1000 < RECONNECTED_MS) {
            add(items, &count, "STEERING RECONNECTED", "", GREEN, true);
        }
    } else if (node->seen) {
        const int64_t lost_ms = (now_us - steering.lost_us) / 1000;
        char detail[64];
        if (lost_ms < STEER_HOLD_MS) {
            snprintf(detail, sizeof(detail), "Holding %u%% assist", (unsigned)steering.last_assist);
            add(items, &count, "STEERING LINK LOST", detail, AMBER, false);
        } else {
            add(items, &count, "STEERING LINK LOST",
                lost_ms < STEER_HOLD_MS + STEER_EASE_MS ? "Assist easing to full"
                                                        : "Assist at full (parking)",
                RED, false);
        }
    } else if (past_first_contact) {
        add(items, &count, "STEERING NOT FOUND", "Pump stays off until it connects", RED, false);
    }

    /* Climate node. */
    node = &tracks[NODE_CLIMATE];
    if (track(node, center_link_climate_online(), now_us)) {
        if (node->back_us && (now_us - node->back_us) / 1000 < RECONNECTED_MS) {
            add(items, &count, "CLIMATE RECONNECTED", "", GREEN, true);
        }
    } else if (node->seen) {
        add(items, &count, "CLIMATE LINK LOST", "Vents and fan stay where they were", AMBER, false);
    } else if (past_first_contact) {
        add(items, &count, "CLIMATE NOT FOUND", "Vents and fan stay where they are", AMBER, false);
    }

    /* Air Ride, through the right display. */
    air_link_state_t air;
    air_link_get(&air);
    node = &tracks[NODE_AIR];
    if (track(node, air.fresh && air.connected, now_us)) {
        if (node->back_us && (now_us - node->back_us) / 1000 < RECONNECTED_MS) {
            add(items, &count, "AIR RIDE RECONNECTED", "", GREEN, true);
        }
    } else if (node->seen) {
        add(items, &count, "AIR RIDE LINK LOST", "Pressures unknown - ride height held", AMBER, false);
    } else if (past_first_contact) {
        add(items, &count, "AIR RIDE NOT FOUND", "Pressures unknown", AMBER, false);
    }
    return count;
}

static uint32_t signature(const item_t *items, int count)
{
    uint32_t hash = 2166136261U;
    for (int index = 0; index < count; ++index) {
        for (const char *c = items[index].title; *c; ++c) hash = (hash ^ (uint8_t)*c) * 16777619U;
    }
    return hash;
}

void link_banner_update(void)
{
    if (!banner) return;
    const int64_t now_us = esp_timer_get_time();
    item_t items[NODE_COUNT];
    const int count = collect(items, now_us);
    if (count == 0) {
        if (!lv_obj_is_hidden(banner)) lv_obj_set_hidden(banner, true);
        shown_since_us = 0;
        return;
    }
    /* A new problem shows in full again. */
    const uint32_t sig = signature(items, count);
    if (shown_since_us == 0 || sig != shown_signature) {
        shown_since_us = now_us;
        shown_signature = sig;
    }
    const int64_t shown_ms = (now_us - shown_since_us) / 1000;
    const item_t *item = &items[(shown_ms / ROTATE_MS) % count];
    bool all_back = true;
    for (int index = 0; index < count; ++index) all_back = all_back && items[index].reconnected;
    const bool small = !all_back && shown_ms >= SHRINK_MS;

    /* Only touch what changed: every style change costs a redraw. */
    static uint32_t last_color;
    static int last_dim = -1;
    static int last_small = -1;
    if (lv_obj_is_hidden(banner)) {
        lv_obj_set_hidden(banner, false);
        lv_obj_move_foreground(banner);
        last_dim = last_small = -1;
        last_color = 0U;
    }
    if (item->color != last_color) {
        last_color = item->color;
        lv_obj_set_style_border_color(banner, lv_color_hex(item->color), LV_PART_MAIN);
        lv_obj_set_style_bg_color(dot, lv_color_hex(item->color), LV_PART_MAIN);
        lv_obj_set_style_text_color(title_label, lv_color_hex(item->color), LV_PART_MAIN);
    }
    /* The dot pulses unless it is good news. */
    const int dim = !item->reconnected && (now_us / 800000) % 2 == 1;
    if (dim != last_dim) {
        last_dim = dim;
        lv_obj_set_style_bg_opa(dot, dim ? LV_OPA_40 : LV_OPA_COVER, LV_PART_MAIN);
    }
    center_ui_label_set_text(title_label, item->title);
    center_ui_label_set_text(detail_label, item->detail);
    const bool detail_hidden = small || item->detail[0] == '\0';
    if (lv_obj_is_hidden(detail_label) != detail_hidden) {
        lv_obj_set_hidden(detail_label, detail_hidden);
    }
    char counter[8] = "";
    if (count > 1 && !small) {
        snprintf(counter, sizeof(counter), "%d/%d", (int)((shown_ms / ROTATE_MS) % count) + 1, count);
    }
    center_ui_label_set_text(count_label, counter);
    if (lv_obj_is_hidden(count_label) != (counter[0] == '\0')) {
        lv_obj_set_hidden(count_label, counter[0] == '\0');
    }
    if ((int)small != last_small) {
        last_small = small;
        lv_obj_set_width(banner, small ? LV_SIZE_CONTENT : BANNER_WIDTH);
        /* Full size pushes the 1/2 count to the right edge. */
        lv_obj_set_flex_grow(text_box, small ? 0 : 1);
        lv_obj_set_height(banner, small ? TAG_HEIGHT : BANNER_HEIGHT);
    }
}

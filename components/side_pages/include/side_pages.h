#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cluster_protocol.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The pages every side display offers: DATA, GAUGES, PEAKS, TIMER,
 * SPEEDOMETER and PRESSURE (the always-on air pressures). The screens have
 * no touch; the P4 picks the page (saved in the settings) and relays the
 * phone's reset buttons. */

enum {
    SIDE_AIR_FRONT_LEFT,
    SIDE_AIR_FRONT_RIGHT,
    SIDE_AIR_REAR_LEFT,
    SIDE_AIR_REAR_RIGHT,
    SIDE_AIR_TANK,
    SIDE_AIR_PRESSURE_COUNT,
};

typedef struct {
    bool connected; /* Air Ride controller reachable */
    bool pressure_valid;
    bool compressor_valid;
    bool compressor_on;
    uint16_t psi[SIDE_AIR_PRESSURE_COUNT];
} side_air_state_t;

/* Where the Pressure page gets its readings. The right display talks to the
 * Air Ride radio itself; the left mirrors the P4's relayed reports. */
typedef struct {
    void (*get_state)(side_air_state_t *state);
} side_air_backend_t;

typedef struct {
    cluster_display_target_t display; /* LEFT or RIGHT: picks brightness */
    cluster_display_view_t first_view;
    const side_air_backend_t *air;
    /* Reports page changes so the P4 knows what is shown. Runs with the LVGL
     * lock held; must not block. */
    void (*view_changed)(cluster_display_view_t view);
    /* Loads an SD-theme file into PSRAM (see side_link_theme_file); called
     * from a worker task, may block. */
    uint8_t *(*load_theme_file)(const char *theme, const char *name,
                                size_t size);
    /* Tells the P4 this display has drawn a new look (settings revision)
     * while dark. Runs with the LVGL lock held; must not block. */
    void (*look_ready)(uint16_t revision);
} side_pages_config_t;

/* side_display builder; context is a side_pages_config_t that must outlive
 * the display. */
void side_pages_create(lv_obj_t *screen, void *context);

/* These take the LVGL lock themselves and are safe from any task. */
void side_pages_show_view(cluster_display_view_t view);
/* The page on screen, as a view; lock-free. */
cluster_display_view_t side_pages_current_view(void);
void side_pages_set_center_online(bool online);
/* How many times the P4 has gone offline since boot. */
uint32_t side_pages_center_lost_count(void);
/* The P4 says every screen has the new look ready: fade it in. */
void side_pages_look_show(uint16_t revision);
void side_pages_apply_settings(const cluster_left_settings_t *settings);
void side_pages_update_vehicle(const cluster_vehicle_fast_t *vehicle);
/* A CLUSTER_MSG_BOOT phase from the P4 (synchronized boot screen). */
void side_pages_boot(cluster_boot_phase_t phase);
/* A CLUSTER_MSG_PAGE_ACTION from the P4 (the phone's reset buttons). */
void side_pages_page_action(cluster_page_action_t action);
/* Covers every page with a black firmware-update screen showing percent
 * (0-100); -1 removes it. Takes the LVGL lock. */
void side_pages_show_update(int percent);

/* Remote (phone/knob) Air Ride commands are accepted only while the P4 and
 * the controller are both online. Lock-free. */
bool side_pages_air_controls_armed(void);
/* The corner being adjusted, reported to the P4 by the right display so the
 * center's Air Ride view highlights it. */
void side_pages_get_air_adjustment(bool *open, uint8_t *target);
/* A remote command marks its target as adjusting until it is released. */
void side_pages_remote_air_adjustment(bool active, uint8_t target);

#ifdef __cplusplus
}
#endif

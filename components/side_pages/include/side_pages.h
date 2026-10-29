#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cluster_protocol.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The pages every side display offers. Swiping left or right cycles
 * DATA -> GAUGES -> PEAKS -> TIMER -> SPEEDOMETER -> PRESSURE -> AIR RIDE ->
 * CLIMATE. PRESSURE is the always-on pressure view; AIR RIDE and CLIMATE are
 * touch controllers, and while either is shown the center opens the matching
 * full view. */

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

/* Where the Air Ride page gets its readings and sends its commands. The right
 * display talks to the Air Ride radio itself; the left goes through the P4. */
typedef struct {
    void (*get_state)(side_air_state_t *state);
    /* Called every 150 ms while a button is held, then once with RELEASE. */
    void (*command)(cluster_air_ride_command_code_t code);
    void (*set_compressor)(bool on);
} side_air_backend_t;

typedef struct {
    bool online; /* climate node reachable */
    uint8_t fan;  /* target positions: 0-CLUSTER_CLIMATE_FAN_MAX */
    uint8_t temp; /* 0-CLUSTER_CLIMATE_TEMP_MAX */
    uint8_t mode; /* 0-CLUSTER_CLIMATE_MODE_MAX */
} side_climate_state_t;

/* Climate goes through the P4, which owns the dial targets. */
typedef struct {
    void (*get_state)(side_climate_state_t *state);
    /* code is CLUSTER_KNOB_HVAC_FAN_SET, _BLEND_SET or _MODE_SET. */
    void (*set)(cluster_knob_command_code_t code, uint8_t value);
} side_climate_backend_t;

typedef struct {
    cluster_display_target_t display; /* LEFT or RIGHT: picks brightness */
    cluster_display_view_t first_view;
    const side_air_backend_t *air;
    const side_climate_backend_t *climate;
    /* Reports page changes (swipes included) so the P4 can follow. Runs with
     * the LVGL lock held; must not block. */
    void (*view_changed)(cluster_display_view_t view);
    /* Loads an SD-theme file into PSRAM (see side_link_theme_file); called
     * from a worker task, may block. */
    uint8_t *(*load_theme_file)(const char *theme, const char *name,
                                size_t size);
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
void side_pages_apply_settings(const cluster_left_settings_t *settings);
void side_pages_update_vehicle(const cluster_vehicle_fast_t *vehicle);
/* A CLUSTER_MSG_BOOT phase from the P4 (synchronized boot screen). */
void side_pages_boot(cluster_boot_phase_t phase);
/* Covers every page with a black firmware-update screen showing percent
 * (0-100); -1 removes it. Takes the LVGL lock. */
void side_pages_show_update(int percent);

/* Air Ride controls are live only while the P4 and the controller are both
 * online. Lock-free. */
bool side_pages_air_controls_armed(void);
/* Adjustment overlay state, reported to the P4 by the right display. */
void side_pages_get_air_adjustment(bool *open, uint8_t *target);
/* A remote (knob/phone) command opens the overlay on its target while the
 * car is moving and closes it on release. */
void side_pages_remote_air_adjustment(bool active, uint8_t target);

#ifdef __cplusplus
}
#endif

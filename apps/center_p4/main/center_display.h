#pragma once

#include "cluster_protocol.h"
#include "settings_schema.h"

/* Brings up the 800x800 panel, the tach dial and its overlays. */
void center_display_start(void);

/* settings_service callback: reapplies theme, colours and brightness on the
 * next display tick. */
void center_display_settings_changed(const cluster_settings_t *settings,
                                     void *context);

/* Selects what the center screen shows: the tach, or the Air Ride, Climate
 * or log view on top of it. Safe from any task. */
void center_display_show_view(cluster_display_view_t view);

/* What the center screen shows, as 800x800 RGB565 in a new PSRAM buffer
 * (stride 1600) the caller frees with heap_caps_free; NULL if it cannot. */
uint8_t *center_display_snapshot(size_t *size);

/* Synchronized start-up (driven by center_link): true once the panel shows
 * its first (black) frame; then SHOW puts up the logo and SWEEP fades it
 * into the tach sweep. Safe from any task. */
bool center_display_first_frame(void);
/* A look switch (theme, trim, layout) is still fading out to apply. */
bool center_display_look_busy(void);
/* Fade the new look in; center_link calls it once the sides are ready. */
void center_display_look_show(void);
/* Fuel from the climate node's sender, which is valid without the Hondata. */
void center_display_set_node_fuel(uint16_t tenths_percent, bool valid);
void center_display_boot(cluster_boot_phase_t phase);

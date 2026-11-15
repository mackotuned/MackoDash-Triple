#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

/* A small pop-up low on the centre screen when an extra node (steering pump,
 * climate, Air Ride) stops reporting, so the driver knows without it
 * covering the gauges. Amber: the node keeps its last settings. Red: act.
 * Green for 3 s when it comes back. Several at once share one banner,
 * rotating every 3 s; after 10 s it shrinks to a small tag. */

/* Creates it on the centre screen, hidden. Needs the LVGL lock. */
void link_banner_create(lv_obj_t *screen);
/* Each face has its own free spot: x from the middle, y of the top edge
 * (LVGL lock held). */
#define LINK_BANNER_Y 628
void link_banner_place(int32_t x, int32_t y);
/* From the display's status timer (LVGL lock held). */
void link_banner_update(void);
/* From the main loop: the engine speed the dash sees, for "steering is still
 * waiting although the engine runs". */
void link_banner_note_rpm(uint16_t rpm, bool valid);

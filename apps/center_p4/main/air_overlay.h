#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "lvgl.h"

/* Full-screen Air Ride view drawn over the tach: the four corners around a
 * top-down car, with the tank along the bottom edge. Needs the LVGL lock. */
void air_overlay_create(lv_obj_t *screen);
void air_overlay_set_theme(size_t theme);
/* Shows or hides the view and refreshes it while shown. */
void air_overlay_update(bool open);

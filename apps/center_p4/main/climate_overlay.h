#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "lvgl.h"

/* Full-screen Climate view drawn over the tach: temperature ring, fan ring,
 * mode and the dial targets. Needs the LVGL lock. */
void climate_overlay_create(lv_obj_t *screen);
void climate_overlay_set_theme(size_t theme);
/* Shows or hides the view and refreshes it while shown. */
void climate_overlay_update(bool open);

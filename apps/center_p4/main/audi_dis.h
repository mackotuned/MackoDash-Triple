#pragma once

#include <stdbool.h>

#include "lvgl.h"
#include "settings_schema.h"
#include "vehicle_data.h"

/* Audi B6 DIS on the centre screen: the framed red LCD (face from the SD
 * card) showing the B6's pages in turn, or a live warning while one is on. */
void audi_dis_create(lv_obj_t *screen);
void audi_dis_set_active(bool active);
/* Loads the face if it isn't yet; retried from the status timer. */
void audi_dis_try_load(void);
/* gear is the centre's gear text ("N", "3", "--"). */
void audi_dis_update(const vehicle_fast_state_t *vehicle, bool live, const char *gear,
                     const cluster_settings_t *settings);

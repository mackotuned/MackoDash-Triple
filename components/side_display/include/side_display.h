#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*side_display_builder_t)(lv_obj_t *screen, void *context);

/* Brings up the Waveshare 2.8C panel and LVGL, then calls builder with the
 * LVGL lock held to create the UI on the active screen. The panel's touch
 * controller is not used: everything is set from the phone or the knob. */
esp_err_t side_display_start(side_display_builder_t builder, void *context);
esp_err_t side_display_lock(int32_t timeout_ms);
void side_display_unlock(void);
esp_err_t side_display_set_brightness(uint8_t percent);

/* The board's microSD slot (SDMMC, 1-bit). Call after side_display_start:
 * the card shares two pins with the panel's start-up bus. Never formats. */
#define SIDE_SD_MOUNT_POINT "/sdcard"

/* Drawing load since the last call (frames per second, average and worst
 * render time, pixels flushed to the PSRAM frame buffers), as one line. */
void side_display_render_summary(char *output, size_t size);
esp_err_t side_display_sd_mount(void);

#ifdef __cplusplus
}
#endif
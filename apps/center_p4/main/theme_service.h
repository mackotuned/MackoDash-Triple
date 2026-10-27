#pragma once

#include <stdint.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "lvgl.h"

/* SD-card themes. Files live at <sd>/themes/<theme>/<name>:
 *   POST /api/theme/file?theme=..&name=..  stores an upload (tools/theme_push.py)
 *   GET  /api/theme/file?theme=..&name=..  serves it to the side displays,
 * which keep their own copy on their card. */
esp_err_t theme_service_register(httpd_handle_t server);

/* Loads a raw little-endian RGB565 face from the SD card into PSRAM. */
esp_err_t theme_service_load_rgb565(const char *theme, const char *name,
                                    uint32_t width, uint32_t height,
                                    lv_image_dsc_t *image);

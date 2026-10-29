#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Themed RGB565 images for the side displays.
 *
 * Both theme variants are embedded zlib-compressed (name.z). Only the active
 * one is unpacked, into PSRAM, because the RGB panel streams its frame
 * buffer from PSRAM over the same bus as flash: images drawn straight from
 * flash starve that stream and the picture shifts. */

typedef struct {
    const uint8_t *start;
    const uint8_t *end;
} side_blob_t;

/* For EMBED_FILES "name.z": SIDE_BLOB_DECLARE(name) then SIDE_BLOB(name). */
#define SIDE_BLOB_DECLARE(name) \
    extern const uint8_t name##_z_start[] asm("_binary_" #name "_z_start"); \
    extern const uint8_t name##_z_end[] asm("_binary_" #name "_z_end")
#define SIDE_BLOB(name) ((side_blob_t){name##_z_start, name##_z_end})

typedef struct {
    lv_image_dsc_t dsc; /* hand &dsc to lv_image_set_src */
    side_blob_t variants[2]; /* classic, graphite */
    int8_t loaded; /* variant in dsc, or -1 */
} side_image_t;

/* Allocates the PSRAM buffer and unpacks the classic variant. */
esp_err_t side_image_init(side_image_t *image, uint16_t width, uint16_t height,
                          side_blob_t classic, side_blob_t graphite);

/* Unpacks the requested variant if it is not already loaded. Returns true
 * when the pixels changed; callers then invalidate the objects showing it. */
bool side_image_select(side_image_t *image, bool graphite);

/* Tone lift for the side panels, which are darker than the center: 0 shows
 * images as exported, 100 lifts dark and mid tones the most; black and
 * white stay put. Re-unpacks every loaded image (callers invalidate the
 * screen). Returns true when the level changed. */
bool side_image_set_boost(uint8_t boost);
/* Applies the current lift to raw RGB565 pixels (images loaded elsewhere,
 * such as SD theme faces; keep the original to re-apply on a change). */
void side_image_boost_pixels(uint8_t *pixels, size_t size);
/* The same lift for a 0xRRGGBB colour, for pages drawn by the firmware. */
uint32_t side_image_boost_rgb(uint32_t rgb);

#ifdef __cplusplus
}
#endif

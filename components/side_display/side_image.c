#include "side_image.h"

#include <math.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "miniz.h"
#include "src/misc/cache/instance/lv_image_cache.h"

static const char *TAG = "side_image";

/* The ROM inflater's state is ~11 KB; keep one off the stack. Images are
 * only unpacked from the LVGL task or with the LVGL lock held. */
static tinfl_decompressor *inflater;

/* Every image, so a boost change can re-unpack them. */
#define IMAGE_REGISTRY_SIZE 8U
static side_image_t *registry[IMAGE_REGISTRY_SIZE];
static size_t registry_count;

/* Gamma lift tables for 8-, 6- and 5-bit channels. */
static uint8_t boost_level;
static uint8_t lift8[256];
static uint8_t lift6[64];
static uint8_t lift5[32];

static void build_tables(uint8_t boost)
{
    const float exponent = 1.0f / (1.0f + (float)boost * 0.008f);
    for (int value = 0; value < 256; ++value) {
        lift8[value] = (uint8_t)lroundf(255.0f * powf(value / 255.0f, exponent));
    }
    for (int value = 0; value < 64; ++value) {
        lift6[value] = (uint8_t)lroundf(63.0f * powf(value / 63.0f, exponent));
    }
    for (int value = 0; value < 32; ++value) {
        lift5[value] = (uint8_t)lroundf(31.0f * powf(value / 31.0f, exponent));
    }
}

static void apply_boost(uint8_t *pixels, size_t size)
{
    if (boost_level == 0U) return;
    uint16_t *pixel = (uint16_t *)pixels;
    for (size_t index = 0; index < size / 2U; ++index) {
        const uint16_t value = pixel[index];
        pixel[index] = (uint16_t)((lift5[value >> 11] << 11) |
                                  (lift6[(value >> 5) & 0x3FU] << 5) |
                                  lift5[value & 0x1FU]);
    }
}

static bool inflate(side_blob_t blob, uint8_t *output, size_t size)
{
    if (!inflater) {
        inflater = heap_caps_malloc(sizeof(*inflater), MALLOC_CAP_INTERNAL);
        if (!inflater) return false;
    }
    tinfl_init(inflater);
    size_t in_size = (size_t)(blob.end - blob.start);
    size_t out_size = size;
    const tinfl_status status = tinfl_decompress(
        inflater, blob.start, &in_size, output, output, &out_size,
        TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    return status == TINFL_STATUS_DONE && out_size == size;
}

esp_err_t side_image_init(side_image_t *image, uint16_t width, uint16_t height,
                          side_blob_t classic, side_blob_t graphite)
{
    *image = (side_image_t){.loaded = -1};
    const size_t size = (size_t)width * height * 2U;
    uint8_t *pixels = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (!pixels) {
        ESP_LOGE(TAG, "No PSRAM for a %ux%u image", width, height);
        return ESP_ERR_NO_MEM;
    }
    *image = (side_image_t){
        .dsc = {
            .header = {
                .magic = LV_IMAGE_HEADER_MAGIC,
                .cf = LV_COLOR_FORMAT_RGB565,
                .w = width,
                .h = height,
                .stride = width * 2U,
            },
            .data_size = size,
            .data = pixels,
        },
        .variants = {classic, graphite},
        .loaded = -1,
    };
    if (registry_count < IMAGE_REGISTRY_SIZE) registry[registry_count++] = image;
    side_image_select(image, false);
    return ESP_OK;
}

bool side_image_select(side_image_t *image, bool graphite)
{
    const int8_t variant = graphite ? 1 : 0;
    if (image->loaded == variant || !image->dsc.data) return false;
    uint8_t *pixels = (uint8_t *)image->dsc.data;
    if (!inflate(image->variants[variant], pixels, image->dsc.data_size)) {
        ESP_LOGE(TAG, "Image failed to unpack");
        memset(pixels, 0, image->dsc.data_size);
    } else {
        apply_boost(pixels, image->dsc.data_size);
    }
    image->loaded = variant;
    lv_image_cache_drop(&image->dsc);
    return true;
}

bool side_image_set_boost(uint8_t boost)
{
    if (boost > 100U) boost = 100U;
    if (boost == boost_level) return false;
    boost_level = boost;
    build_tables(boost);
    for (size_t index = 0; index < registry_count; ++index) {
        side_image_t *image = registry[index];
        const int8_t variant = image->loaded;
        if (variant < 0) continue;
        image->loaded = -1;
        side_image_select(image, variant == 1);
    }
    return true;
}

void side_image_boost_pixels(uint8_t *pixels, size_t size)
{
    apply_boost(pixels, size);
}

uint32_t side_image_boost_rgb(uint32_t rgb)
{
    if (boost_level == 0U) return rgb & 0x00FFFFFFU;
    return ((uint32_t)lift8[(rgb >> 16) & 0xFFU] << 16) |
           ((uint32_t)lift8[(rgb >> 8) & 0xFFU] << 8) | lift8[rgb & 0xFFU];
}

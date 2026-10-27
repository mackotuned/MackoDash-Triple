#include "side_image.h"

#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "miniz.h"
#include "src/misc/cache/instance/lv_image_cache.h"

static const char *TAG = "side_image";

/* The ROM inflater's state is ~11 KB; keep one off the stack. Images are
 * only unpacked from the LVGL task or with the LVGL lock held. */
static tinfl_decompressor *inflater;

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
    }
    image->loaded = variant;
    lv_image_cache_drop(&image->dsc);
    return true;
}

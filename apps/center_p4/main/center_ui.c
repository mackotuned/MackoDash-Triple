#include "center_ui.h"

#include <string.h>

#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "cluster_protocol.h"
#include "settings_schema.h"
#include "esp_log.h"
#include "src/image/lv_image_decoder_private.h"
#include "src/misc/cache/instance/lv_image_cache.h"

static const char *TAG = "center_ui";

extern const uint8_t face_800_png_start[] asm("_binary_face_800_round_png_start");
extern const uint8_t face_800_png_end[] asm("_binary_face_800_round_png_end");

#define FACE_BACKDROP_MAX 4U
static lv_image_dsc_t classic_face;
static bool classic_face_ready;
static lv_obj_t *face_backdrops[FACE_BACKDROP_MAX];
static size_t face_backdrop_count;

const center_palette_t *center_palette(size_t theme)
{
    static const center_palette_t palettes[CLUSTER_THEME_BUILTIN_COUNT] = {
        [CLUSTER_THEME_CLASSIC] = {
            .background = 0x0B0B0C, .track = 0x2C2C2F, .line = 0x3A3A3D,
            .text = 0xECECE7, .dim = 0x969692, .accent = 0xE81E1E,
            .warn = 0xE81E1E, .fill = 0xECECE7,
        },
        [CLUSTER_THEME_GRAPHITE] = {
            .background = 0x101317, .track = 0x262A30, .line = 0x323840,
            .text = 0xEEF0F2, .dim = 0x868D97, .accent = 0x5EC8F2,
            .warn = 0xFF564A, .fill = 0x5EC8F2,
        },
    };
    return &palettes[theme < CLUSTER_THEME_BUILTIN_COUNT ? theme
                                                 : CLUSTER_THEME_CLASSIC];
}

lv_obj_t *center_ui_label_create(lv_obj_t *parent, const char *text,
                                 const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    return label;
}

void center_ui_label_set_text(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text) != 0) {
        lv_label_set_text(label, text);
    }
}

lv_obj_t *center_ui_panel_create(lv_obj_t *screen, uint32_t color)
{
    lv_obj_t *panel = lv_obj_create(screen);
    lv_obj_set_size(panel, 800, 800);
    lv_obj_center(panel);
    lv_obj_set_style_radius(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(panel, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_hidden(panel, true);
    return panel;
}

void center_ui_png_init(lv_image_dsc_t *descriptor, const uint8_t *start,
                        const uint8_t *end, uint32_t width, uint32_t height)
{
    *descriptor = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RAW,
            .w = width,
            .h = height,
        },
        .data_size = (uint32_t)(end - start),
        .data = start,
    };
}

/* Ordered dithering, matching tools/generate_theme_assets.py: without it
 * the dark gradients in the artwork band at RGB565's 32/64 levels. */
static const uint8_t BAYER8[8][8] = {
    {0, 32, 8, 40, 2, 34, 10, 42}, {48, 16, 56, 24, 50, 18, 58, 26},
    {12, 44, 4, 36, 14, 46, 6, 38}, {60, 28, 52, 20, 62, 30, 54, 22},
    {3, 35, 11, 43, 1, 33, 9, 41}, {51, 19, 59, 27, 49, 17, 57, 25},
    {15, 47, 7, 39, 13, 45, 5, 37}, {63, 31, 55, 23, 61, 29, 53, 21},
};

static inline uint32_t dither_level(uint32_t value, uint32_t levels,
                                    uint32_t threshold)
{
    /* round(value * levels / 255 + (threshold + 0.5) / 64 - 0.5) */
    const uint32_t level = (value * levels * 128U + (2U * threshold + 1U) * 255U) /
                           (255U * 128U);
    return level > levels ? levels : level;
}

/* The PNG decoder produces ARGB8888, which LVGL alpha-blends on every
 * redraw. RGB565 redraws are plain copies the PPA can do in hardware. */
void center_ui_flatten_to_rgb565(lv_image_dsc_t *descriptor)
{
    lv_image_decoder_dsc_t decoder;
    if (lv_image_decoder_open(&decoder, descriptor, NULL) != LV_RESULT_OK) {
        ESP_LOGW(TAG, "Image decode failed; keeping PNG source");
        return;
    }
    const lv_draw_buf_t *decoded = decoder.decoded;
    if (decoded == NULL || decoded->header.cf != LV_COLOR_FORMAT_ARGB8888) {
        lv_image_decoder_close(&decoder);
        return;
    }

    const uint32_t width = decoded->header.w;
    const uint32_t height = decoded->header.h;
    const uint32_t stride = width * 2U;
    const size_t size = ((size_t)stride * height + 127U) & ~(size_t)127U;
    uint8_t *pixels = heap_caps_aligned_alloc(128, size, MALLOC_CAP_SPIRAM);
    if (pixels == NULL) {
        lv_image_decoder_close(&decoder);
        ESP_LOGW(TAG, "No PSRAM for RGB565 image; keeping PNG source");
        return;
    }
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t *source = decoded->data + y * decoded->header.stride;
        uint16_t *destination = (uint16_t *)(pixels + y * stride);
        const uint8_t *thresholds = BAYER8[y & 7U];
        for (uint32_t x = 0; x < width; ++x, source += 4) {
            /* ARGB8888 is stored B, G, R, A. */
            const uint32_t threshold = thresholds[x & 7U];
            destination[x] = (uint16_t)(
                (dither_level(source[2], 31U, threshold) << 11) |
                (dither_level(source[1], 63U, threshold) << 5) |
                dither_level(source[0], 31U, threshold));
        }
    }
    lv_image_decoder_close(&decoder);
    lv_image_cache_drop(descriptor);
    esp_cache_msync(pixels, size, ESP_CACHE_MSYNC_FLAG_DIR_C2M);

    *descriptor = (lv_image_dsc_t){
        .header = {
            .magic = LV_IMAGE_HEADER_MAGIC,
            .cf = LV_COLOR_FORMAT_RGB565,
            .w = width,
            .h = height,
            .stride = stride,
        },
        .data_size = stride * height,
        .data = pixels,
    };
}

lv_obj_t *center_ui_face_create(lv_obj_t *parent)
{
    if (!classic_face_ready) {
        center_ui_png_init(&classic_face, face_800_png_start, face_800_png_end,
                           800, 800);
        center_ui_flatten_to_rgb565(&classic_face);
        classic_face_ready = true;
    }
    lv_obj_t *backdrop = lv_image_create(parent);
    lv_image_set_src(backdrop, &classic_face);
    lv_obj_set_pos(backdrop, 0, 0);
    lv_obj_set_clickable(backdrop, false);
    lv_obj_move_background(backdrop);
    if (face_backdrop_count < FACE_BACKDROP_MAX) {
        face_backdrops[face_backdrop_count++] = backdrop;
    }
    return backdrop;
}

void center_ui_face_set_visible(bool visible)
{
    for (size_t index = 0; index < face_backdrop_count; ++index) {
        lv_obj_set_hidden(face_backdrops[index], !visible);
    }
}

void center_ui_theme_image_set_active(lv_obj_t *image, bool active)
{
    lv_obj_set_hidden(image, !active);
    if (active) {
        lv_obj_remove_state(image, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(image, LV_STATE_DISABLED);
    }
}

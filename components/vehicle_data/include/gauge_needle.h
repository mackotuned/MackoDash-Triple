#pragma once

#include <math.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* A gauge needle as an lv_line whose object is only as large as the
 * needle itself. LVGL redraws a changed object's whole rectangle; a line
 * anchored at the parent's corner (as lv_scale does) or sized to the dial
 * makes every needle step redraw most of the screen, which on the PSRAM
 * driven RGB panels starves the display stream.
 *
 * Angles are degrees clockwise from 12 o'clock; pivot is in parent
 * coordinates; tail runs back through the pivot. */
typedef struct {
    lv_obj_t *line;
    lv_point_precise_t points[2];
    int32_t pad; /* half the stroke plus antialiasing margin */
} gauge_needle_t;

static inline void gauge_needle_init(gauge_needle_t *needle, lv_obj_t *parent,
                                     int32_t width, uint32_t rgb)
{
    needle->line = lv_line_create(parent);
    needle->pad = width / 2 + 2;
    lv_obj_set_style_line_width(needle->line, width, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(needle->line, true, LV_PART_MAIN);
    lv_obj_set_style_line_color(needle->line, lv_color_hex(rgb), LV_PART_MAIN);
    lv_obj_set_clickable(needle->line, false);
}

static inline void gauge_needle_set(gauge_needle_t *needle, float pivot_x,
                                    float pivot_y, float length, float tail,
                                    float degrees)
{
    const float radians = (degrees - 90.0f) * (float)M_PI / 180.0f;
    const float dx = cosf(radians), dy = sinf(radians);
    const float x0 = pivot_x - dx * tail, y0 = pivot_y - dy * tail;
    const float x1 = pivot_x + dx * length, y1 = pivot_y + dy * length;
    const int32_t left = (int32_t)floorf(fminf(x0, x1)) - needle->pad;
    const int32_t top = (int32_t)floorf(fminf(y0, y1)) - needle->pad;
    const int32_t right = (int32_t)ceilf(fmaxf(x0, x1)) + needle->pad;
    const int32_t bottom = (int32_t)ceilf(fmaxf(y0, y1)) + needle->pad;
    needle->points[0] = (lv_point_precise_t){x0 - left, y0 - top};
    needle->points[1] = (lv_point_precise_t){x1 - left, y1 - top};
    lv_obj_set_pos(needle->line, left, top);
    lv_obj_set_size(needle->line, right - left, bottom - top);
    lv_line_set_points(needle->line, needle->points, 2);
}

#ifdef __cplusplus
}
#endif

#pragma once

#include <stdint.h>

/* Audi B6 LCD digits: lit 7-segment glyphs (A8, drawn in the LCD red) that
 * sit on the ghost segments printed on the faces. Generated, with the
 * faces, by ui-mockups/themes/audi_b6/src/make_audi_assets.py. */

#define AUDI_GLYPH_MINUS 10U /* glyph index after the ten digits */

typedef struct {
    uint8_t width, height;
    const uint8_t *glyphs[11]; /* 0-9, then '-' */
} audi_glyph_set_t;

/* One LCD field: its digit cells, left to right, on one baseline. */
typedef struct {
    const audi_glyph_set_t *set;
    uint8_t count;
    int16_t y;
    int16_t x[10];
} audi_field_t;

enum { AUDI_TACH_CLOCK = 0, AUDI_TACH_DATE = 1 };
enum { AUDI_SPEEDO_TRIP = 0, AUDI_SPEEDO_ODO = 1 };

extern const audi_field_t audi_tach_fields[2];
extern const audi_field_t audi_speedo_fields[2];

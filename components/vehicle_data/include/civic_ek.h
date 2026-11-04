#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Civic EK SD theme: one layout in six trims (cluster_civic_trim_t order).
 * Each trim's faces are in sd_themes/<folder>/; the numbers below are its
 * ui-mockups/themes/civic_ek/<trim>/layout.json (degrees clockwise from 12).
 * The art is made by ui-mockups/themes/civic_ek/src/make_civic_ek.py. */
typedef struct {
    const char *folder;
    uint32_t needle_rgb;
    float rpm_max;
    float tach_start_deg, tach_sweep_deg, tach_length, tach_tail;
    float speedo_max_mph;
    float speedo_start_deg, speedo_sweep_deg, speedo_length, speedo_tail;
    /* Speedo on the centre (swapped layout): odometer drums (7: six miles
     * and a white tenths drum; 6: whole miles) and the MAINTENANCE
     * REQUIRED lamp in 800 px (no lamp when lamp_w is 0). */
    uint8_t odo_cells;
    int16_t lamp_x, lamp_y, lamp_w, lamp_h;
    /* The UNLEADED FUEL ONLY print over the fuel/temp face. */
    bool unleaded_label;
} civic_ek_trim_t;

#define CIVIC_EK_TRIM_COUNT 6U

static const civic_ek_trim_t civic_ek_trims[CIVIC_EK_TRIM_COUNT] = {
    /* EX: white needles, 8k tach, 120 mph short of the band's end (at 110
     * degrees), the lamp in front of its print */
    {"civic_ek_ex", 0xEEEEEAU, 8000.0f, -125.0f, 250.0f, 390.0f, 80.0f,
     120.0f, -128.0f, 238.0f, 234.0f, 50.0f, 7U, 265, 704, 22, 14, true},
    /* Si (US): orange-red needles with long tails, 9k tach, 140 mph, six
     * whole-mile drums, a small lamp left of REQUIRED, the Si logo where
     * the EX prints UNLEADED FUEL ONLY */
    {"civic_ek_si", 0xEC2E22U, 9000.0f, -125.0f, 250.0f, 390.0f, 80.0f,
     140.0f, -128.0f, 256.0f, 234.0f, 50.0f, 6U, 320, 716, 12, 9, false},
    /* Type R: yellow needles, 10k tach, 180 mph */
    {"civic_ek_type_r", 0xFFCC00U, 10000.0f, -130.0f, 260.0f, 364.0f, 44.0f,
     180.0f, -130.0f, 260.0f, 218.0f, 30.0f, 7U, 0, 0, 0, 0, true},
    /* Spoon: green needles, 11k tach, 160 mph */
    {"civic_ek_spoon", 0x78E23CU, 11000.0f, -125.0f, 250.0f, 390.0f, 80.0f,
     160.0f, -128.0f, 256.0f, 234.0f, 50.0f, 7U, 0, 0, 0, 0, true},
    /* RD1: the EX with orange bands */
    {"civic_ek_rd1", 0xEEEEEAU, 8000.0f, -125.0f, 250.0f, 390.0f, 80.0f,
     120.0f, -128.0f, 238.0f, 234.0f, 50.0f, 7U, 265, 704, 22, 14, true},
    /* Mugen: white Si-layout faces, red-orange needles, 10k tach; the speedo
     * is printed in km/h to 240, which is 149.1 mph, so the needle reads
     * true km/h whatever the units; no lamp, no UNLEADED print */
    {"civic_ek_mugen", 0xF04A22U, 10000.0f, -125.0f, 250.0f, 390.0f, 80.0f,
     149.13f, -128.0f, 256.0f, 234.0f, 50.0f, 7U, 0, 0, 0, 0, false},
};

static inline const civic_ek_trim_t *civic_ek_trim(uint8_t trim)
{
    return &civic_ek_trims[trim < CIVIC_EK_TRIM_COUNT ? trim : 0U];
}

/* Faces, per trim folder. The swapped layout (speedo on the centre, tach on
 * the left) draws the same designs at the other size: geometry scales by
 * 800/480 for the speedo and 480/800 for the tach, about the screen centre. */
#define CIVIC_EK_TACH_CENTRE "tach_800.rgb565"
#define CIVIC_EK_SPEEDO_LEFT "speedo_480.rgb565"
#define CIVIC_EK_SPEEDO_CENTRE "speedo_800.rgb565"
#define CIVIC_EK_TACH_LEFT "tach_480.rgb565"
#define CIVIC_EK_FUEL_TEMP "fueltemp_480.rgb565"

/* The same on every trim. Fuel: F at 34, E at 146 degrees, right of its hub;
 * temperature: C at -146, H at -34, left of its hub. */
#define CIVIC_EK_FUEL_X 62.0f
#define CIVIC_EK_TEMP_X 418.0f
#define CIVIC_EK_POD_Y 240.0f
#define CIVIC_EK_POD_LENGTH 128.0f
#define CIVIC_EK_POD_TAIL 24.0f

/* Drum counter windows on the centre face (800 px), as on the EK speedo:
 * four trip drums above the hub ending in the white tenths drum, and the
 * odometer below it (the trim's odo_cells across the same window). */
#define CIVIC_EK_TRIP_X0 288
#define CIVIC_EK_TRIP_Y0 268
#define CIVIC_EK_TRIP_X1 512
#define CIVIC_EK_TRIP_Y1 318
#define CIVIC_EK_ODO_X0 267
#define CIVIC_EK_ODO_Y0 494
#define CIVIC_EK_ODO_X1 533
#define CIVIC_EK_ODO_Y1 540

#ifdef __cplusplus
}
#endif

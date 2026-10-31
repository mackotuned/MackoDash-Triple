#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Civic EK SD theme: one layout in four trims (cluster_civic_trim_t order).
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
} civic_ek_trim_t;

#define CIVIC_EK_TRIM_COUNT 4U

static const civic_ek_trim_t civic_ek_trims[CIVIC_EK_TRIM_COUNT] = {
    /* EX: white needles, 8k tach, 120 mph */
    {"civic_ek_ex", 0xEEEEEAU, 8000.0f, -125.0f, 250.0f, 390.0f, 80.0f,
     120.0f, -128.0f, 256.0f, 234.0f, 50.0f},
    /* Si: Classic face, red needles (the badge's red) with the EX's long
     * tails, 9k tach, 160 mph */
    {"civic_ek_si", 0xE81E1EU, 9000.0f, -130.0f, 260.0f, 364.0f, 80.0f,
     160.0f, -130.0f, 260.0f, 218.0f, 50.0f},
    /* Type R: yellow needles, 10k tach, 180 mph */
    {"civic_ek_type_r", 0xFFCC00U, 10000.0f, -130.0f, 260.0f, 364.0f, 44.0f,
     180.0f, -130.0f, 260.0f, 218.0f, 30.0f},
    /* Spoon: green needles, 11k tach, 160 mph */
    {"civic_ek_spoon", 0x78E23CU, 11000.0f, -125.0f, 250.0f, 390.0f, 80.0f,
     160.0f, -128.0f, 256.0f, 234.0f, 50.0f},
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
 * four trip drums above the hub, seven odometer drums below it (six miles
 * and tenths). Each window ends in the white tenths drum. */
#define CIVIC_EK_TRIP_X0 288
#define CIVIC_EK_TRIP_Y0 268
#define CIVIC_EK_TRIP_X1 512
#define CIVIC_EK_TRIP_Y1 318
#define CIVIC_EK_ODO_X0 267
#define CIVIC_EK_ODO_Y0 494
#define CIVIC_EK_ODO_X1 533
#define CIVIC_EK_ODO_Y1 540

/* EX speedo on the centre (swapped layout): the MAINTENANCE REQUIRED lamp
 * in front of its print. */
#define CIVIC_EK_LAMP_X 265
#define CIVIC_EK_LAMP_Y 704
#define CIVIC_EK_LAMP_W 22
#define CIVIC_EK_LAMP_H 14

#ifdef __cplusplus
}
#endif

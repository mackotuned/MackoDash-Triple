#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cluster_protocol.h"
#include "side_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Side-display traffic that goes through the P4, shared by both side apps:
 * climate dial changes, compressor switching and page reports. */

/* Climate controller backend: targets from the P4's relayed reports,
 * changes sent to the P4 as knob climate commands. */
extern const side_climate_backend_t side_link_climate;

/* Keeps a CLUSTER_MSG_CLIMATE_STATE the P4 relayed. */
void side_link_store_climate(const cluster_frame_view_t *view);

/* The P4 adds its compressor thresholds and forwards to the Air Ride
 * display. */
void side_link_set_compressor(bool on);

/* Loads an SD-theme file (<theme>/<name>, exactly size bytes) into PSRAM:
 * from this display's SD card when it has it, otherwise from the P4, keeping
 * a copy on the card. Blocking (seconds on a download); NULL if neither has
 * it yet. The caller frees the buffer with heap_caps_free(). */
uint8_t *side_link_theme_file(const char *theme, const char *name, size_t size);

/* Every 5 s, logs memory and drawing load and posts it to the P4
 * (GET /api/diag there shows the latest from each board). */
void side_link_start_diagnostics(const char *board);

/* Tells the P4 which page this display shows, so it can follow (the center
 * opens Air Ride or Climate while a side shows that controller). */
void side_link_report_view(cluster_display_target_t self,
                           cluster_display_view_t view);

#ifdef __cplusplus
}
#endif

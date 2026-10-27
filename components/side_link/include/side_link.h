#pragma once

#include <stdbool.h>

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

/* Tells the P4 which page this display shows, so it can follow (the center
 * opens Air Ride or Climate while a side shows that controller). */
void side_link_report_view(cluster_display_target_t self,
                           cluster_display_view_t view);

#ifdef __cplusplus
}
#endif

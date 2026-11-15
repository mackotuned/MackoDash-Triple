#pragma once

#include "cluster_protocol.h"

/* Starts the task that handles knob commands and Air Ride state reports. */
void center_link_start(void);

/* Climate dial targets for the center's Climate view; false while the
 * climate node is offline. Safe from any task. */
bool center_link_get_climate(cluster_climate_command_t *target);

/* The climate node is reporting. Safe from any task. */
bool center_link_climate_online(void);

/* The fuel sender voltage the climate node reports; false while the node is
 * offline or reads no sender. Safe from any task. */
bool center_link_get_fuel_mv(uint16_t *mv);

/* Runs the synchronized boot screen and the center's timed climate and Air
 * Ride pop-ups; call from the main loop. */
void center_link_boot_tick(void);

/* Periodic broadcasts from the main loop. They are dropped quietly while the
 * wireless link is down. */
void center_link_send_vehicle(const cluster_vehicle_fast_t *vehicle);
/* Heartbeat, logging status and display settings, once per second. */
void center_link_send_status(void);

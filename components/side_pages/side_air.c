#include <stdatomic.h>

#include "side_pages_internal.h"

/* Air Ride state for remote (phone/knob) commands: the screens have no
 * controls of their own. */

static const side_air_backend_t *backend;
static atomic_bool adjustment_open = ATOMIC_VAR_INIT(false);
static atomic_uint_fast8_t adjustment_target =
    ATOMIC_VAR_INIT(CLUSTER_AIR_TARGET_ALL);

void side_air_init(const side_air_backend_t *air_backend)
{
    backend = air_backend;
}

bool side_pages_air_controls_armed(void)
{
    if (!backend || !side_pages_center_online()) return false;
    side_air_state_t state;
    backend->get_state(&state);
    return state.connected;
}

void side_pages_get_air_adjustment(bool *open, uint8_t *target)
{
    *open = atomic_load_explicit(&adjustment_open, memory_order_acquire);
    const uint8_t current = (uint8_t)atomic_load_explicit(
        &adjustment_target, memory_order_acquire);
    *target = current < CLUSTER_AIR_TARGET_COUNT ? current
                                                 : CLUSTER_AIR_TARGET_ALL;
}

void side_pages_remote_air_adjustment(bool active, uint8_t target)
{
    if (active && target < CLUSTER_AIR_TARGET_COUNT) {
        atomic_store_explicit(&adjustment_target, target, memory_order_release);
    }
    atomic_store_explicit(&adjustment_open, active, memory_order_release);
}

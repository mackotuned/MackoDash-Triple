#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * First-order exponential follower for needles and arcs. Data arrives at
 * 20-50 Hz while the display refreshes at about 60 Hz, so the needle glides
 * toward each new sample instead of jumping. The time constant is the lag
 * a step change takes to cover about 63 percent of the distance.
 */
typedef struct {
    float value;
    uint32_t last_ms;
    bool initialized;
} gauge_filter_t;

static inline void gauge_filter_reset(gauge_filter_t *filter, float value,
                                      uint32_t now_ms)
{
    filter->value = value;
    filter->last_ms = now_ms;
    filter->initialized = true;
}

static inline float gauge_filter_update(gauge_filter_t *filter, float target,
                                        uint32_t now_ms,
                                        float time_constant_ms)
{
    if (!filter->initialized) {
        gauge_filter_reset(filter, target, now_ms);
        return target;
    }
    const uint32_t elapsed_ms = now_ms - filter->last_ms;
    filter->last_ms = now_ms;
    if (elapsed_ms >= 500U || time_constant_ms <= 0.0f) {
        filter->value = target;
        return target;
    }
    const float alpha = 1.0f - expf(-(float)elapsed_ms / time_constant_ms);
    filter->value += (target - filter->value) * alpha;
    return filter->value;
}

/*
 * Critically damped follower: like a needle on a spring with just enough
 * damping not to overshoot. It keeps its speed between samples, so data that
 * climbs in small steps (Hondata reports whole km/h) becomes one continuous
 * sweep instead of a glide-and-pause staircase. A steady ramp trails by
 * about two time constants.
 */
typedef struct {
    float value;
    float velocity; /* units per second */
    uint32_t last_ms;
    bool initialized;
} gauge_spring_t;

static inline float gauge_spring_update(gauge_spring_t *spring, float target,
                                        uint32_t now_ms,
                                        float time_constant_ms)
{
    if (!spring->initialized) {
        *spring = (gauge_spring_t){.value = target, .last_ms = now_ms,
                                   .initialized = true};
        return target;
    }
    const uint32_t elapsed_ms = now_ms - spring->last_ms;
    spring->last_ms = now_ms;
    if (elapsed_ms >= 500U || time_constant_ms <= 0.0f) {
        spring->value = target;
        spring->velocity = 0.0f;
        return target;
    }
    /* Semi-implicit Euler in small steps keeps it stable at any frame rate. */
    const float omega = 1000.0f / time_constant_ms;
    uint32_t remaining = elapsed_ms;
    while (remaining > 0U) {
        const uint32_t step_ms = remaining > 8U ? 8U : remaining;
        remaining -= step_ms;
        const float dt = (float)step_ms / 1000.0f;
        const float accel = omega * omega * (target - spring->value) -
                            2.0f * omega * spring->velocity;
        spring->velocity += accel * dt;
        spring->value += spring->velocity * dt;
    }
    return spring->value;
}

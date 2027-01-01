/** @file startup_ramp.h
 * @brief Portable linear electrical-frequency profile for six-step startup.
 */
#ifndef STARTUP_RAMP_H
#define STARTUP_RAMP_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint8_t initial_hz;
    uint8_t target_hz;
    uint16_t ramp_ms;
    /* All zero retains the original fixed-duty profile. */
    uint16_t initial_duty, target_duty, align_rise_ms;
} MotorStartupRamp;

/** Monotone permille ramp. The 16-bit product fits unsigned 32 bits. */
static inline uint16_t startup_voltage(uint16_t from,uint16_t to,uint32_t ms,uint16_t duration)
{
    if (!duration || ms>=duration) return to;
    if (to<=from) return from;
    return (uint16_t)(from+(uint32_t)(to-from)*ms/duration);
}

/** Return the interpolated electrical frequency in centihertz.
 * The caller verifies nonzero ramp duration and nondecreasing endpoints.
 */
static inline uint32_t startup_frequency(const MotorStartupRamp *ramp, uint32_t elapsed_ms)
{
    uint32_t initial=(uint32_t)ramp->initial_hz*100u;
    uint32_t target=(uint32_t)ramp->target_hz*100u;
    if (elapsed_ms>=ramp->ramp_ms) return target;
    return initial+(target-initial)*elapsed_ms/ramp->ramp_ms;
}

/** Convert electrical centihertz to sector ticks, rounding toward a slower step. */
static inline uint32_t startup_sector_ticks(uint32_t ticks_per_6_centihz,
                                           uint32_t frequency_centihz)
{
    return ticks_per_6_centihz/frequency_centihz+
        (ticks_per_6_centihz%frequency_centihz!=0u);
}

/** Check the available handoff time at the fastest commanded frequency. */
static inline bool startup_ramp_valid(const MotorStartupRamp *ramp, uint32_t tick_scale,
                                     uint32_t min_sector_ticks)
{
    return ramp && ramp->initial_hz && ramp->target_hz>=ramp->initial_hz &&
        ramp->ramp_ms &&
        startup_sector_ticks(tick_scale,(uint32_t)ramp->target_hz*100u)>=min_sector_ticks;
}
#endif

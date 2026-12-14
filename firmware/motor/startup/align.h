/** @file align.h
 * @brief Portable fixed-sector alignment timing.
 */
#ifndef MOTOR_ALIGN_H
#define MOTOR_ALIGN_H
#include <stdint.h>
#include <stdbool.h>
typedef struct {
    uint8_t sector;
    uint16_t duty_permille;
    uint32_t hold_ticks;
} MotorAlignParameters;
typedef enum { ALIGN_HOLDING, ALIGN_COMPLETE, ALIGN_TIMEOUT } MotorAlignResult;
/** Validate a hold against an independent runtime budget on the same clock. */
static inline bool align_valid(const MotorAlignParameters *p, uint32_t timeout)
{
    return p && p->sector<6u && p->duty_permille && p->duty_permille<=1000u &&
        p->hold_ticks && p->hold_ticks<timeout && timeout<0x80000000u;
}
/** Evaluate a wrap-safe hold, giving the timeout priority after a late service. */
static inline MotorAlignResult align_result(uint32_t now, uint32_t start,
                                            uint32_t hold, uint32_t timeout)
{
    uint32_t age=now-start;
    return age>=timeout ? ALIGN_TIMEOUT : age>=hold ? ALIGN_COMPLETE : ALIGN_HOLDING;
}
#endif

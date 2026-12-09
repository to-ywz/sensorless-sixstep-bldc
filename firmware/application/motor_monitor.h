/** @file motor_monitor.h
 *  @brief Internal instrumentation for the serialized timing owner.
 */
#ifndef MOTOR_MONITOR_H
#define MOTOR_MONITOR_H
#include "motor_runtime.h"

typedef struct {
    uint32_t now, pwm, adc, pwm_ticks, adc_ticks;
} MotorMonitorPoint;

/** Reset observations while realtime sampling is stopped. */
void motor_monitor_reset(void);
/** Record one serialized IRQ visit. */
void motor_monitor_irq(bool pwm, uint32_t start);
/** Store the latest rejected sampling window. */
void motor_monitor_fault(MotorSampleFault fault);
/** Snapshot counts before task dispatch. */
MotorMonitorPoint motor_monitor_begin(bool enabled);
/** Publish the interval after task dispatch. */
void motor_monitor_finish(MotorMonitorPoint point);
/** Record elapsed wall time of the diagnostic call. */
void motor_monitor_diagnostic(uint32_t start);
/** Freeze the first overrun. The caller holds the platform critical section. */
void motor_monitor_freeze(void);
#endif

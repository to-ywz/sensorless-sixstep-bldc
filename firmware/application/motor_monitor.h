/** @file motor_monitor.h
 *  @brief Internal instrumentation for the serialized timing owner.
 */
#ifndef MOTOR_MONITOR_H
#define MOTOR_MONITOR_H
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t pwm_count, adc_count;
    uint32_t pwm_max_ticks, adc_max_ticks, poll_max_ticks;
} MotorIrqStats;
/** Snapshot interrupt counts, worst handler durations and foreground gap. */
MotorIrqStats motor_irq_stats(void);
typedef struct {
    uint32_t valid, interval_ticks;
    uint32_t pwm_count, adc_count, pwm_ticks, adc_ticks;
    uint32_t schedule_ticks, diagnostic_ticks, pwm_flags, adc_flags;
} MotorOverrun;
/** Copy the first scheduler overrun before recovery clears the record. */
MotorOverrun motor_overrun_status(void);
typedef struct {
    uint32_t reason, cycle, adc_flags, pwm_flags;
    int32_t tick;
    uint32_t stage_cycle;
} MotorSampleFault;
/** Copy the last rejected sampling window for UART diagnostics. */
bool motor_sample_fault(MotorSampleFault *out);
/** Combined PWM/ADC completions. Only foreground readers may validate against it. */
uint32_t motor_irq_revision(void);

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
#ifdef MOTOR_TIMING_TRACE
enum { TRACE_PROTECTION, TRACE_STATE, TRACE_ADC, TRACE_WINDOWS };
enum { TRACE_COMPARE=1, TRACE_BOUNDARY=2, TRACE_PERIOD=4, TRACE_ARM_FAILED=8 };
typedef struct {
    uint32_t start, end, phases, pwm_count;
} MotorTraceWindow;
typedef struct {
    uint32_t serial, cycle, reason, conditions;
    uint32_t entry_time, before_time, after_time, pwm_count;
    int32_t entry, before, after;
    uint32_t adc_flags;
    MotorTraceWindow window[TRACE_WINDOWS];
} MotorTimingTrace;
/** Mark the interior of a masked section or the serialized ADC handler. */
void motor_trace_begin(unsigned id);
void motor_trace_end(unsigned id);
/** Publish only rejected arm attempts, after the trigger is safe. */
void motor_trace_publish(MotorTimingTrace *trace);
/** Single foreground reader. Return false if an IRQ interrupted the copy. */
bool motor_trace_read(MotorTimingTrace *out);
#endif
#endif

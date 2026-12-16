/** @file motor_monitor.c
 *  @brief Runtime timing and sampling evidence. No hardware output authority.
 */
#include "motor_monitor.h"
#include "lks32mc07x_lib.h"
#include "../platform/lks32mc071/lks_clock.h"
#include "protection/protection_manager.h"

static volatile MotorIrqStats irq_stats;
static uint32_t last_poll;
static volatile uint32_t pwm_ticks, adc_ticks;
static uint32_t previous_pwm, previous_adc, previous_pwm_ticks, previous_adc_ticks;
static uint32_t previous_schedule_ticks, previous_diagnostic_ticks;
static MotorOverrun overrun;
static MotorSampleFault sample_fault;

#ifdef MOTOR_TIMING_TRACE
static MotorTraceWindow windows[TRACE_WINDOWS];
static volatile MotorTimingTrace rejected;
static volatile uint32_t publication;

/* Upper bits mark a readable PWM phase and T0 pending at observation.
 * SysTick counts down modulo 2^24. Never read a clock-gated PWM block. */
static uint32_t trace_stamp(uint32_t *phase)
{
    uint32_t stamp=SysTick->VAL;
    *phase=0u;
    if (SYS_CLK_FEN & SYS_Module_MCPWM0) {
        *phase=MCPWM0_CNT0 & 0xffffu;
        stamp |= 0x80000000u | ((MCPWM0_IF0 & 1u)<<30);
    }
    return stamp;
}

void motor_trace_begin(unsigned id)
{
    windows[id].start=trace_stamp(&windows[id].phases);
}

void motor_trace_end(unsigned id)
{
    uint32_t phase;
    windows[id].end=trace_stamp(&phase);
    windows[id].phases |= phase<<16;
    windows[id].pwm_count=irq_stats.pwm_count;
}

void motor_trace_publish(MotorTimingTrace *trace)
{
    trace->serial=publication+1u;
    trace->pwm_count=irq_stats.pwm_count;
    for (unsigned i=0; i<TRACE_WINDOWS; ++i) trace->window[i]=windows[i];
    rejected=*trace;
    publication=trace->serial;
}

bool motor_trace_read(MotorTimingTrace *out)
{
    /* The sole writer runs to completion before foreground can resume. */
    uint32_t serial=publication;
    *out=rejected;
    return serial && serial==publication && out->serial==serial;
}
#endif

uint32_t motor_irq_revision(void)
{
    /* Same-priority writers cannot interleave. Foreground cannot run inside
     * either handler. Counters reset only during foreground initialization.
     * Fewer than 2^32 IRQs can complete in one bounded copy. */
    return irq_stats.pwm_count + irq_stats.adc_count;
}

bool motor_sample_fault(MotorSampleFault *out)
{
    uint32_t revision=motor_irq_revision();
    __DMB();
    *out=sample_fault;
    __DMB();
    return revision==motor_irq_revision();
}

MotorOverrun motor_overrun_status(void)
{
    return overrun; /* Written and queried by the foreground owner. */
}

MotorIrqStats motor_irq_stats(void)
{
    /* Independent aligned counters, no cross-field timing guarantee. */
    return (MotorIrqStats){irq_stats.pwm_count,irq_stats.adc_count,irq_stats.pwm_max_ticks,
                           irq_stats.adc_max_ticks,irq_stats.poll_max_ticks};
}

/** Measure with the down-counter so the probe does not extend interrupt masking. */
static void measure_irq(uint32_t start, volatile uint32_t *maximum, volatile uint32_t *total)
{
    uint32_t duration=(start-SysTick->VAL)&0xffffffu;
    if (duration>*maximum) *maximum=duration;
    *total+=duration;
}

void motor_monitor_freeze(void)
{
    if (!overrun.valid) {
        overrun=(MotorOverrun){
            .valid=1u, .interval_ticks=lks_clock_now()-last_poll,
            .pwm_count=irq_stats.pwm_count-previous_pwm, .adc_count=irq_stats.adc_count-previous_adc,
            .pwm_ticks=pwm_ticks-previous_pwm_ticks, .adc_ticks=adc_ticks-previous_adc_ticks,
            .schedule_ticks=previous_schedule_ticks, .diagnostic_ticks=previous_diagnostic_ticks,
            .pwm_flags=MCPWM0_IF0, .adc_flags=ADC0->IF
        };
    }
}

void motor_monitor_fault(MotorSampleFault fault) { sample_fault=fault; }

void motor_monitor_reset(void)
{
#ifdef MOTOR_TIMING_TRACE
    for (unsigned i=0; i<TRACE_WINDOWS; ++i) windows[i]=(MotorTraceWindow){0};
    publication=0u;
#endif
    irq_stats=(MotorIrqStats){0};
    overrun=(MotorOverrun){0};
    sample_fault=(MotorSampleFault){0};
    pwm_ticks=adc_ticks=0u;
    previous_pwm=previous_adc=previous_pwm_ticks=previous_adc_ticks=0u;
    previous_schedule_ticks=previous_diagnostic_ticks=0u;
    last_poll=0u;
}

void motor_monitor_irq(bool pwm, uint32_t start)
{
    if (pwm) {
        ++irq_stats.pwm_count;
        measure_irq(start,&irq_stats.pwm_max_ticks,&pwm_ticks);
    } else {
        ++irq_stats.adc_count;
        measure_irq(start,&irq_stats.adc_max_ticks,&adc_ticks);
    }
}

MotorMonitorPoint motor_monitor_begin(bool enabled)
{
    uint32_t now=lks_clock_now();
    if (enabled && last_poll) {
        uint32_t gap=now-last_poll;
        if (gap>irq_stats.poll_max_ticks) irq_stats.poll_max_ticks=gap;
    }
    return (MotorMonitorPoint){now,irq_stats.pwm_count,irq_stats.adc_count,pwm_ticks,adc_ticks};
}

void motor_monitor_finish(MotorMonitorPoint point)
{
    previous_schedule_ticks=lks_clock_now()-point.now;
    last_poll=point.now;
    previous_pwm=point.pwm;
    previous_adc=point.adc;
    previous_pwm_ticks=point.pwm_ticks;
    previous_adc_ticks=point.adc_ticks;
}

void motor_monitor_diagnostic(uint32_t start)
{
    previous_diagnostic_ticks=lks_clock_now()-start;
}

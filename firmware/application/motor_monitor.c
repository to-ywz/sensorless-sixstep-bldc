/** @file motor_monitor.c
 *  @brief Runtime timing and sampling evidence. No hardware output authority.
 */
#include "motor_monitor.h"
#include "lks32mc07x_lib.h"
#include "../platform/lks32mc071/lks_clock.h"
#include "protection/protection_manager.h"

static MotorIrqStats irq_stats;
static uint32_t last_poll;
static uint32_t pwm_ticks, adc_ticks;
static uint32_t previous_pwm, previous_adc, previous_pwm_ticks, previous_adc_ticks;
static uint32_t previous_schedule_ticks, previous_diagnostic_ticks;
static MotorOverrun overrun;
static MotorSampleFault sample_fault;

MotorSampleFault motor_sample_fault(void)
{
    uint32_t key=LksProtection_EnterCritical();
    MotorSampleFault result=sample_fault;
    LksProtection_ExitCritical(key);
    return result;
}

MotorOverrun motor_overrun_status(void)
{
    return overrun; /* Written and queried by the foreground owner. */
}

MotorIrqStats motor_irq_stats(void)
{
    uint32_t key=LksProtection_EnterCritical();
    MotorIrqStats result=irq_stats;
    LksProtection_ExitCritical(key);
    return result;
}

/** Measure with the down-counter so the probe does not extend interrupt masking. */
static void measure_irq(uint32_t start, uint32_t *maximum, uint32_t *total)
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
    uint32_t key=LksProtection_EnterCritical();
    MotorMonitorPoint point={lks_clock_now(),irq_stats.pwm_count,irq_stats.adc_count,pwm_ticks,adc_ticks};
    LksProtection_ExitCritical(key);
    return point;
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

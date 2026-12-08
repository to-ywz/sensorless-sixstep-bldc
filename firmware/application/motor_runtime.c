/**
 * @file motor_runtime.c
 * @brief Motor state, synchronous sampling and foreground task dispatch.
 * @version V0.2.0-rc1 (development candidate)
 */
#include "motor_runtime.h"
#ifdef MOTOR_M5_RELEASE
#include "../common/fixed_schedule.h"
#endif
#include "../platform/lks32mc071/lks_motor_pwm.h"
#include "protection/cbc_policy.h"
#include "lks32mc07x_lib.h"
#include "board_init.h"
#include "protection/protection_manager.h"
#include "diagnostic/diagnostic.h"
#include "../platform/lks32mc071/lks_current_sample.h"
#include "../platform/lks32mc071/lks_uart.h"
#include "../motor/commutation/sixstep_table.h"
#if defined(M2_P1_DYNAMIC) || defined(M4_EXTERNAL_OC_BASELINE) || defined(BENCH_DEBUG_UART) || defined(BENCH_TEST_CURRENT_SAMPLE) || defined(BENCH_TEST_CMP_FAIL)
#error Incompatible motor and bench configurations
#endif

static MotorState state;
static CbcPolicy cbc;
#ifdef MOTOR_M5_RELEASE
static MotorParameters parameters={1u,0u,0u,0u};
#else
static const MotorParameters parameters={1u,0u,0u,0u}; /* FN550-90K; limits pending */
#endif
const MotorParameters *motor_parameters(void) { return &parameters; }
static DiagnosticSnapshot diag;
static LksCurrentSampler sampler;
static CurrentCalibration calibration; /* version zero until measured */
static uint32_t previous, elapsed, cycle, armed_at;
static uint8_t sector, requested_sector;
static uint16_t requested_duty;
static bool pending, adc_ready;
static uint32_t startup_at, sample_at, queued_at;
#ifdef MOTOR_M5_RELEASE
enum { MOTOR_CLOCK_HZ=48000000u, STATE_PERIOD_TICKS=48000u };
static bool realtime_enabled;
static uint16_t applied_duty;
static bool resume_after_update;
static uint32_t stop_reason, stop_detail;
static MotorIrqStats irq_stats;
static uint32_t last_poll, idle_sample_cycle;
static uint32_t pwm_ticks, adc_ticks;
static uint32_t previous_pwm, previous_adc, previous_pwm_ticks, previous_adc_ticks;
static uint32_t previous_schedule_ticks, previous_diagnostic_ticks;
static MotorOverrun overrun;
static MotorSampleFault sample_fault;
static uint32_t stage_cycle;

MotorSampleFault motor_sample_fault(void)
{
    uint32_t key=LksProtection_EnterCritical();
    MotorSampleFault result=sample_fault;
    LksProtection_ExitCritical(key);
    return result;
}

static void record_sample_fault(uint32_t reason, int16_t tick)
{
    sample_fault=(MotorSampleFault){reason,cycle,ADC0->IF,MCPWM0_IF0,tick,stage_cycle};
    ++diag.timing_faults;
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

enum { STOP_REQUEST=1, STOP_INPUT, STOP_SCHEDULER, STOP_STAGE_TIMEOUT,
       STOP_PROTECTION, STOP_SAMPLING, STOP_STAGE_REJECTED, STOP_STARTUP };

static void stop_with_reason(uint32_t reason, uint32_t detail)
{
    uint32_t key=LksProtection_EnterCritical();
    if (!stop_reason) {
        stop_reason=reason;
        stop_detail=detail;
    }
    motor_request_stop();
    LksProtection_ExitCritical(key);
}

void motor_stop_status(uint32_t *reason, uint32_t *detail)
{
    uint32_t key=LksProtection_EnterCritical();
    *reason=stop_reason;
    *detail=stop_detail;
    LksProtection_ExitCritical(key);
}
static bool start_sampling(void);

static bool active(void) { return state==MOTOR_STARTUP || state==MOTOR_RUN; }

/** A valid frame must belong to the applied sector and include its sink phase. */
static bool sample_usable(void)
{
    SixstepState phases;
    if (!diag.frame_current || motor_clock()-sample_at>=9602u ||
        diag.frame.sector!=sector || !sixstep_get(sector,&phases)) return false;
    uint8_t sink=phases.sink_phase;
    int64_t current=diag.frame.phase[sink].microamps;
    int64_t limit=(int64_t)parameters.max_current_ma*1000;
    return (diag.frame.valid_mask & (1u<<sink)) && current>=-limit && current<=limit;
}

bool motor_configure(const MotorParameters *next)
{
    if (!next || (state!=MOTOR_STOP && state!=MOTOR_IDLE) || pending ||
        !next->pole_pairs || !sixstep_duty_valid(next->max_duty_permille) ||
        !next->max_duty_permille || !next->max_current_ma ||
        !next->start_timeout_ticks || next->start_timeout_ticks>=0x80000000u) return false;
    parameters=*next;
    return true;
}
#endif
volatile uint8_t motor_applied_sector=255u;
#ifndef MOTOR_M5_RELEASE
/* Single foreground consumer. Watch command 1=stage, 2=STOP, 3=CLEAR, 4=START. */
volatile uint32_t motor_command;
volatile uint8_t motor_debug_sector;
volatile uint16_t motor_debug_duty=100u;
/* Write arguments and command first, publish a new sequence last. */
volatile uint32_t motor_request_seq, motor_ack_seq;
volatile MotorReply motor_reply;
volatile uint32_t motor_stage_count;
static uint32_t button_changed;
static bool button_level, button_released;

static bool test_pressed(bool released, uint32_t now)
{
    if (released!=button_level) {
        button_level=released;
        button_changed=now;
    }
    if (now-button_changed<960000u) return false;
    if (released) button_released=true;
    else if (button_released) {
        button_released=false;
        return true;
    }
    return false;
}

#endif

MotorState motor_state(void) { return state; }

uint32_t motor_clock(void)
{
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
#endif
    uint32_t now=SysTick->VAL;
    elapsed+=(previous-now)&0xffffffu;
    previous=now;
    uint32_t ticks=elapsed;
#ifdef MOTOR_M5_RELEASE
    LksProtection_ExitCritical(key);
#endif
    return ticks;
}

static bool stopped(void) { return GPIO_ReadInputDataBit(GPIO2,GPIO_Pin_12)==0u; }

void motor_request_stop(void)
{
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
    if (!stop_reason) stop_reason=stopped() ? STOP_INPUT : STOP_REQUEST;
    realtime_enabled=false;
    resume_after_update=false;
    if (adc_ready) {
        ADC0->IE=0u;
        NVIC_DisableIRQ(MCPWM0_IRQn);
        (void)lks_motor_pwm_boundary_irq(false);
    }
#endif
    ProtectionResult result=Protection_RequestStop();
#ifndef MOTOR_M5_RELEASE
    if (pending) motor_reply=MOTOR_CANCELLED;
#endif
    pending=false;
    if (adc_ready) lks_current_cancel(&sampler);
    diag.frame_current=false;
    ++diag.frame_epoch;
    Cbc_Stop(&cbc);
    state=result==PROTECTION_OK && state!=MOTOR_FAULT ? MOTOR_STOP : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
#ifdef MOTOR_M5_RELEASE
    LksProtection_ExitCritical(key);
#endif
}

bool motor_request_clear(void)
{
#ifdef MOTOR_M5_RELEASE
    if (stopped()) return false;
    if (state==MOTOR_STOP) {
        state=MOTOR_IDLE;
        motor_applied_sector=255u;
        applied_duty=0;
        uint32_t key=LksProtection_EnterCritical();
        stop_reason=stop_detail=0u;
        bool ready=start_sampling();
        LksProtection_ExitCritical(key);
        if (ready) return true;
        motor_request_stop();
        return false;
    }
#endif
    if (state!=MOTOR_FAULT || stopped() || Protection_RequestClear()!=PROTECTION_OK) return false;
    if (!Cbc_Clear(&cbc,true)) return false;
    state=MOTOR_IDLE;
#ifdef MOTOR_M5_RELEASE
    motor_applied_sector=255u;
    applied_duty=0;
    uint32_t key=LksProtection_EnterCritical();
    stop_reason=stop_detail=0u;
    bool ready=start_sampling();
    LksProtection_ExitCritical(key);
    if (!ready) {
        motor_request_stop();
        return false;
    }
#endif
    return true;
}

bool motor_request_start(void)
{
    ProtectionSnapshot safety;
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
    LksProtection_Read(&safety);
    bool ready=state==MOTOR_IDLE && !pending && !stopped() &&
               safety.hardware_qualified && applied_duty && applied_duty<=parameters.max_duty_permille &&
               parameters.start_timeout_ticks && sample_usable();
    if (ready) {
        ready=Protection_RequestRun()==PROTECTION_OK && Cbc_Run(&cbc,true);
        if (ready && !stopped()) {
            startup_at=motor_clock();
            state=MOTOR_STARTUP;
        } else {
            ready=false;
            motor_request_stop();
        }
    }
    LksProtection_ExitCritical(key);
    return ready;
#else
    LksProtection_Read(&safety);
    if (state!=MOTOR_IDLE || pending || motor_applied_sector>=6u || stopped() || !safety.hardware_qualified ||
        (!diag.frame_current || motor_clock()-sample_at>=9602u || diag.frame.sector!=sector) ||
        !parameters.start_timeout_ticks ||
        !parameters.max_current_ma || !parameters.max_duty_permille) return false;
    if (Protection_RequestRun()!=PROTECTION_OK || !Cbc_Run(&cbc,true)) {
        motor_request_stop();
        return false;
    }
    startup_at=motor_clock();
    state=MOTOR_STARTUP;
    return true;
#endif
}

bool motor_request_sector(uint8_t next, uint16_t duty)
{
    SixstepState phases;
    if (!sixstep_get(next,&phases) || !sixstep_duty_valid(duty)) return false;
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
#endif
    bool accepted=!pending && adc_ready && state==MOTOR_IDLE && !stopped();
#ifdef MOTOR_M5_RELEASE
    if (active() && !pending && !resume_after_update && !stopped() &&
        duty && duty<=parameters.max_duty_permille && sample_usable()) {
        /* Use the manager to stop before reprogramming immediate output registers. */
        if (Protection_RequestStop()==PROTECTION_OK) {
            lks_current_cancel(&sampler);
            diag.frame_current=false;
            ++diag.frame_epoch;
            lks_current_clear_pwm_events();
            accepted=lks_motor_pwm_start_carrier();
            resume_after_update=accepted;
        }
        if (!accepted) motor_request_stop();
    }
#endif
    if (accepted) {
        requested_sector=next;
        requested_duty=duty;
        queued_at=motor_clock();
        pending=true;
    }
#ifdef MOTOR_M5_RELEASE
    LksProtection_ExitCritical(key);
#endif
    return accepted;
}

/** Apply the queued output map while MOE is closed. */
static void apply_boundary(void)
{
    if (!pending) return;
    MotorStageResult result=lks_motor_pwm_stage(requested_sector, requested_duty);
    if (result==MOTOR_STAGE_LATE) return;
    if (result!=MOTOR_STAGE_APPLIED) {
#ifdef MOTOR_M5_RELEASE
        stop_with_reason(STOP_STAGE_REJECTED,result);
#else
        motor_request_stop();
#endif
        return;
    }
    ++diag.frame_epoch;
    pending=false;
    diag.frame_current=false;
    sector=requested_sector;
    motor_applied_sector=sector;
#ifdef MOTOR_M5_RELEASE
    applied_duty=requested_duty;
    stage_cycle=cycle;
#endif
#ifndef MOTOR_M5_RELEASE
    ++motor_stage_count;
#endif
}

/** Publish a completed or expired window and enforce the running sample gate. */
static bool finish_sample(LksCurrentPwmEvent event, uint32_t now)
{
    bool timely=!event.boundary && !sampler.boundary_at_close && event.tick>=0 &&
                sampler.trigger_closed_at-armed_at<4800u && now-armed_at<4800u;
    lks_current_finish(&sampler,cycle,timely,&diag.frame);
    ++diag.sample_count;
    diag.frame_current=timely && diag.frame.valid_mask!=0u;
    if (diag.frame_current) sample_at=armed_at;
    if (!timely || !diag.frame.raw_mask) {
#ifdef MOTOR_M5_RELEASE
        record_sample_fault(!timely ? 1u : 2u,event.tick);
#else
        ++diag.timing_faults;
#endif
    }
#ifdef MOTOR_M5_RELEASE
    if (active() && !pending && (stopped() || !sample_usable())) {
        stop_with_reason(stopped() ? STOP_INPUT : STOP_SAMPLING,diag.frame.valid_mask);
        return false;
    }
#endif
    return true;
}

/** @brief Consume one PWM boundary or ADC completion on the timing owner. */
static void service_pwm(void)
{
    LksCurrentPwmEvent event=lks_current_pwm_event();
#ifdef MOTOR_M5_RELEASE
    if (!event.boundary) return;
#endif
    uint32_t now=motor_clock();
    if (event.compare || event.boundary) lks_current_ack_pwm_event(event);
    if (now-sample_at>=9602u) diag.frame_current=false;
    if (sampler.pending && (event.boundary
#ifndef MOTOR_M5_RELEASE
                           || lks_current_close_if_ready(&sampler)
#endif
                           ) && !finish_sample(event,now)) return;
    if (event.boundary) {
        ++cycle;
        if (cycle-diag.frame.pwm_cycle>1u) diag.frame_current=false;
        if (event.tick < -2400 || event.tick>=MOTOR_STAGE_LATEST) return;
#ifdef MOTOR_M5_RELEASE
        if (stopped()) {
            stop_with_reason(STOP_INPUT,0u);
            return;
        }
        bool can_resume=resume_after_update && !pending && sample_usable();
        bool staging=pending;
#endif
        apply_boundary();
        if (state==MOTOR_STOP || state==MOTOR_FAULT) return;
#ifdef MOTOR_M5_RELEASE
        /* Sector programming can overrun this boundary's ADC trigger.
         * The frame remains invalid until a later boundary samples the new map. */
        if (staging && !pending) {
            idle_sample_cycle=cycle-1u;
            return;
        }
        if (state==MOTOR_IDLE) {
            /* Keep T0 live for STOP while decimating disarmed telemetry. */
            if (cycle-idle_sample_cycle<2u) return;
            idle_sample_cycle=cycle;
        }
#endif
        if (sampler.needs_idle_init && !lks_current_recover(&sampler)) return;
        armed_at=now;
        if (!lks_current_arm(&sampler,cycle,sector,true,&calibration)) {
#ifdef MOTOR_M5_RELEASE
            record_sample_fault(3u,lks_current_pwm_event().tick);
#else
            ++diag.timing_faults;
#endif
            return;
        }
        event=lks_current_pwm_event();
        if (event.tick>=0 || event.boundary || motor_clock()-armed_at>=4801u) {
#ifdef MOTOR_M5_RELEASE
            record_sample_fault(4u,event.tick);
#else
            ++diag.timing_faults;
#endif
            lks_current_cancel(&sampler);
            return;
        }
#ifdef MOTOR_M5_RELEASE
        NVIC_ClearPendingIRQ(ADC0_IRQn);
        ADC0->IE=ADC_SF1_IE | ADC_HERR_IE | ADC_SERR_IE;
        if (can_resume) {
            uint32_t key=LksProtection_EnterCritical();
            ProtectionSnapshot safety;
            LksProtection_Read(&safety);
            if (stopped() || !safety.hardware_qualified ||
                Protection_RequestRun()!=PROTECTION_OK || stopped()) {
                motor_request_stop();
                LksProtection_ExitCritical(key);
                return;
            }
            resume_after_update=false;
            LksProtection_ExitCritical(key);
        }
#endif
    }
}

static void snapshot(DiagnosticSnapshot *out)
{
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
#endif
    *out=diag;
    out->running=state==MOTOR_STARTUP || state==MOTOR_RUN;
#ifdef MOTOR_M5_RELEASE
    out->running=out->running && !resume_after_update;
#endif
#ifdef MOTOR_M5_RELEASE
    out->motor_state=(uint8_t)state;
    out->applied_sector=motor_applied_sector;
    LksProtection_ExitCritical(key);
#endif
}

bool motor_startup_result(bool success)
{
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
    bool ready=state==MOTOR_STARTUP && !pending && !resume_after_update;
    if (ready) {
        ready=success && !stopped() && sample_usable() && Protection_Process()==PROTECTION_OK;
        if (ready) state=MOTOR_RUN;
        else motor_request_stop();
    } else if (!success && state==MOTOR_STARTUP) motor_request_stop();
    LksProtection_ExitCritical(key);
    return ready;
#else
    if (state!=MOTOR_STARTUP) return false;
    if (!success || stopped() || Protection_Process()!=PROTECTION_OK ||
        !diag.frame_current || motor_clock()-sample_at>=9602u || diag.frame.sector!=sector) {
        motor_request_stop();
        return false;
    }
    state=MOTOR_RUN;
    return true;
#endif
}

#ifndef MOTOR_M5_RELEASE
static MotorReply stage_request(uint8_t next, uint16_t duty)
{
    if (pending) return MOTOR_BUSY;
    if (next>=6u || !sixstep_duty_valid(duty)) return MOTOR_ARGUMENT;
    return motor_request_sector(next,duty) ? MOTOR_ACCEPTED : MOTOR_INHIBITED;
}

#endif

#ifdef MOTOR_M5_RELEASE
/** @brief Hardware T0 owns cycle advancement and trigger setup. */
void motor_pwm_irq(void)
{
    uint32_t start=SysTick->VAL;
    if (realtime_enabled) {
        ++irq_stats.pwm_count;
        service_pwm();
        measure_irq(start,&irq_stats.pwm_max_ticks,&pwm_ticks);
    }
}

/** @brief Consume one ADC completion. T0 rearms the interrupt for the next cycle. */
void motor_adc_irq(void)
{
    uint32_t start=SysTick->VAL;
    ADC0->IE=0u;
    if (realtime_enabled) {
        ++irq_stats.adc_count;
        if (sampler.pending) {
            LksCurrentPwmEvent event=lks_current_pwm_event();
            /* PWM owns T0 and will expire the previous window if necessary. */
            if (!event.boundary && lks_current_close_if_ready(&sampler))
                (void)finish_sample(event,motor_clock());
        }
        measure_irq(start,&irq_stats.adc_max_ticks,&adc_ticks);
    }
}

/** @brief Check slow protection and startup supervision every nominal millisecond. */
static void motor_state_task(void)
{
    if (state!=MOTOR_FAULT && Protection_Process()!=PROTECTION_OK) {
        stop_with_reason(STOP_PROTECTION,0u);
        return;
    }
    uint32_t key=LksProtection_EnterCritical();
    uint32_t now=motor_clock();
    if (state==MOTOR_STARTUP && now-startup_at>=parameters.start_timeout_ticks)
        stop_with_reason(STOP_STARTUP,now-startup_at);
    else if (active() && resume_after_update && now-queued_at>=STATE_PERIOD_TICKS)
        stop_with_reason(STOP_STAGE_TIMEOUT,now-queued_at);
    else if (active() && !resume_after_update && !sample_usable())
        stop_with_reason(STOP_SAMPLING,diag.frame.valid_mask);
    LksProtection_ExitCritical(key);
}

static FixedTaskState task_states[2];

static void motor_state_overdue(void)
{
    uint32_t key=LksProtection_EnterCritical();
    if (state!=MOTOR_STOP && state!=MOTOR_FAULT) {
        if (!overrun.valid) {
            overrun=(MotorOverrun){
                .valid=1u, .interval_ticks=motor_clock()-last_poll,
                .pwm_count=irq_stats.pwm_count-previous_pwm, .adc_count=irq_stats.adc_count-previous_adc,
                .pwm_ticks=pwm_ticks-previous_pwm_ticks, .adc_ticks=adc_ticks-previous_adc_ticks,
                .schedule_ticks=previous_schedule_ticks, .diagnostic_ticks=previous_diagnostic_ticks,
                .pwm_flags=MCPWM0_IF0, .adc_flags=ADC0->IF
            };
        }
        stop_with_reason(STOP_SCHEDULER,task_states[0].last_late_ticks);
    }
    LksProtection_ExitCritical(key);
}

static void stage_timeout_task(void)
{
    uint32_t key=LksProtection_EnterCritical();
    uint32_t age=motor_clock()-queued_at;
    if (pending && age>=4800000u) stop_with_reason(STOP_STAGE_TIMEOUT,age);
    LksProtection_ExitCritical(key);
}

static const FixedTask motor_tasks[] = {
    {STATE_PERIOD_TICKS, STATE_PERIOD_TICKS, motor_state_task, motor_state_overdue},
    {480000u, 480000u, stage_timeout_task, 0}
};
#endif

static void motor_poll(void)
{
#ifndef MOTOR_M5_RELEASE
    uint32_t now=motor_clock();
    uint32_t seq=motor_request_seq;
    bool fresh=seq!=motor_ack_seq;
    bool press=test_pressed(GPIO_ReadInputDataBit(GPIO2,GPIO_Pin_11)!=0u,now);
    uint32_t command=fresh ? motor_command : 0u;

    if (state!=MOTOR_FAULT && Protection_Process()!=PROTECTION_OK) motor_request_stop();
    if (command==2u || stopped()) {
        if (state!=MOTOR_STOP && state!=MOTOR_FAULT) motor_request_stop();
        if (fresh) motor_reply=command==2u && state==MOTOR_STOP ? MOTOR_ACCEPTED : MOTOR_INHIBITED;
    } else if (fresh) {
        switch (command) {
        case 1u: motor_reply=stage_request(motor_debug_sector,motor_debug_duty); break;
        case 3u: motor_reply=motor_request_clear() ? MOTOR_ACCEPTED : MOTOR_INHIBITED; break;
        case 4u: motor_reply=motor_request_start() ? MOTOR_ACCEPTED : MOTOR_INHIBITED; break;
        default: motor_reply=MOTOR_ARGUMENT; break;
        }
    } else if (press && state==MOTOR_IDLE) {
        uint8_t next=motor_applied_sector<6u ? (motor_applied_sector+1u)%6u : 0u;
        motor_reply=stage_request(next,100u);
    }
    if (fresh) motor_ack_seq=seq;
#else
    if (stopped() && state!=MOTOR_STOP && state!=MOTOR_FAULT) motor_request_stop();
    uint32_t now=motor_clock();
    if (realtime_enabled && last_poll) {
        uint32_t gap=now-last_poll;
        if (gap>irq_stats.poll_max_ticks) irq_stats.poll_max_ticks=gap;
    }
    uint32_t key=LksProtection_EnterCritical();
    now=motor_clock();
    uint32_t pwm_start=irq_stats.pwm_count, adc_start=irq_stats.adc_count;
    uint32_t pwm_time_start=pwm_ticks, adc_time_start=adc_ticks;
    LksProtection_ExitCritical(key);
    fixed_schedule_run(motor_tasks,task_states,sizeof task_states/sizeof task_states[0],motor_clock);
    previous_schedule_ticks=motor_clock()-now;
    last_poll=now;
    previous_pwm=pwm_start;
    previous_adc=adc_start;
    previous_pwm_ticks=pwm_time_start;
    previous_adc_ticks=adc_time_start;
#endif
#ifndef MOTOR_M5_RELEASE
    if (pending && motor_clock()-queued_at>=4800000u) {
        motor_request_stop();
        motor_reply=MOTOR_TIMEOUT;
    }
    if (adc_ready && (state==MOTOR_IDLE || state==MOTOR_STARTUP || state==MOTOR_RUN)) service_pwm();
    if ((state==MOTOR_STARTUP || state==MOTOR_RUN) && !diag.frame_current) motor_request_stop();
    if (state==MOTOR_STARTUP && motor_clock()-startup_at>=parameters.start_timeout_ticks)
        motor_request_stop();
#endif
#ifdef MOTOR_M5_RELEASE
    uint32_t diagnostic_start=motor_clock();
    diagnostic_poll(diagnostic_start);
    previous_diagnostic_ticks=motor_clock()-diagnostic_start;
#else
    diagnostic_poll(motor_clock());
#endif
}

#if defined(MOTOR_M5_RELEASE) && (!defined(MOTOR_DEBUG) || defined(MOTOR_U_CMP_DIAG) || defined(MOTOR_VGS_DIAG))
#error "M5 Release requires only the formal motor runtime"
#endif

#if defined(MOTOR_VGS_DIAG) && !defined(MOTOR_U_CMP_DIAG)
#error "VGS diagnostics require the isolated build"
#endif

static bool start_sampling(void)
{
    lks_current_init(&sampler,0);
    adc_ready=true;
    lks_current_clear_pwm_events();
#ifdef MOTOR_M5_RELEASE
    /* Equal priorities serialize sampler state across the two handlers. */
    NVIC_SetPriority(MCPWM0_IRQn,0u);
    NVIC_SetPriority(ADC0_IRQn,0u);
    NVIC_ClearPendingIRQ(MCPWM0_IRQn);
    NVIC_ClearPendingIRQ(ADC0_IRQn);
    ADC0->IE=0u;
    if (!lks_motor_pwm_boundary_irq(true)) return false;
    irq_stats=(MotorIrqStats){0};
    overrun=(MotorOverrun){0};
    sample_fault=(MotorSampleFault){0};
    stage_cycle=cycle-1u;
    pwm_ticks=adc_ticks=0u;
    previous_pwm=previous_adc=previous_pwm_ticks=previous_adc_ticks=0u;
    previous_schedule_ticks=previous_diagnostic_ticks=0u;
    last_poll=0u;
    idle_sample_cycle=cycle-2u;
    realtime_enabled=true;
    NVIC_EnableIRQ(MCPWM0_IRQn);
    NVIC_EnableIRQ(ADC0_IRQn);
#endif
    return lks_motor_pwm_start_carrier();
}

int main(void)
{
    GPIO_InitTypeDef gpio;
    board_init_safe();
    Cbc_Init(&cbc,3u);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_12;
    gpio.GPIO_Mode=GPIO_Mode_IN;
    gpio.GPIO_PuPd=GPIO_PuPd_NOPULL;
    GPIO_PinAFConfig(GPIO2,GPIO_PinSource_12,AF0_GPIO);
    GPIO_Init(GPIO2,&gpio);
#ifndef MOTOR_M5_RELEASE
    GPIO_PinAFConfig(GPIO2,GPIO_PinSource_11,AF0_GPIO);
    gpio.GPIO_Pin=GPIO_Pin_11;
    gpio.GPIO_PuPd=GPIO_PuPd_UP;
    GPIO_Init(GPIO2,&gpio);
#endif
    SysTick->LOAD=0xffffffu;
    SysTick->VAL=0u;
    SysTick->CTRL=SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    previous=SysTick->VAL;
#ifdef MOTOR_U_CMP_DIAG
    lks_uart_init();
    extern void motor_isolated_run(void);
    motor_isolated_run();
    for (;;) {}
#endif
    state=Protection_Init()==PROTECTION_OK ? MOTOR_IDLE : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
    if (state==MOTOR_IDLE && stopped()) motor_request_stop();
    if (state==MOTOR_IDLE && !start_sampling()) motor_request_stop();
    lks_uart_init();
#ifdef MOTOR_M5_RELEASE
    diagnostic_init(snapshot,MOTOR_CLOCK_HZ);
#else
    diagnostic_init(snapshot,48000000u);
#endif
#ifdef MOTOR_M5_RELEASE
    for (unsigned i=0; i<sizeof motor_tasks/sizeof motor_tasks[0]; ++i)
        fixed_task_enable(&motor_tasks[i],&task_states[i],motor_clock(),true);
#endif
    for (;;) motor_poll();
}

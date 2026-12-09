/**
 * @file motor_runtime.c
 * @brief Motor state, synchronous sampling and foreground task dispatch.
 * @version V0.2.0-rc1 (development candidate)
 */
#include "motor_runtime.h"
#include "../platform/lks32mc071/lks_clock.h"
#include "../common/fixed_schedule.h"
#include "motor_monitor.h"
#include "../platform/lks32mc071/lks_motor_pwm.h"
#include "protection/cbc_policy.h"
#include "lks32mc07x_lib.h"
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
static MotorParameters parameters={1u,0u,0u,0u};
const MotorParameters *motor_parameters(void) { return &parameters; }
static DiagnosticSnapshot diag;
static LksCurrentSampler sampler;
static CurrentCalibration calibration; /* version zero until measured */
static uint32_t cycle, armed_at;
static uint8_t sector, requested_sector;
static uint16_t requested_duty;
static bool pending, adc_ready;
static uint32_t startup_at, sample_at, queued_at;
enum { MOTOR_CLOCK_HZ=48000000u, STATE_PERIOD_TICKS=48000u };
static bool realtime_enabled;
static uint16_t applied_duty;
static bool resume_after_update;
static uint32_t stop_reason, stop_detail;
static uint32_t idle_sample_cycle, stage_cycle;

static void record_sample_fault(uint32_t reason, int16_t tick)
{
    motor_monitor_fault((MotorSampleFault){reason,cycle,ADC0->IF,MCPWM0_IF0,tick,stage_cycle});
    ++diag.timing_faults;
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
volatile uint8_t motor_applied_sector=255u;

MotorState motor_state(void) { return state; }

uint32_t motor_clock(void) { return lks_clock_now(); }

static bool stopped(void) { return GPIO_ReadInputDataBit(GPIO2,GPIO_Pin_12)==0u; }

void motor_request_stop(void)
{
    uint32_t key=LksProtection_EnterCritical();
    if (!stop_reason) stop_reason=stopped() ? STOP_INPUT : STOP_REQUEST;
    realtime_enabled=false;
    resume_after_update=false;
    if (adc_ready) {
        ADC0->IE=0u;
        NVIC_DisableIRQ(MCPWM0_IRQn);
        (void)lks_motor_pwm_boundary_irq(false);
    }
    ProtectionResult result=Protection_RequestStop();
    pending=false;
    if (adc_ready) lks_current_cancel(&sampler);
    diag.frame_current=false;
    ++diag.frame_epoch;
    Cbc_Stop(&cbc);
    state=result==PROTECTION_OK && state!=MOTOR_FAULT ? MOTOR_STOP : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
    LksProtection_ExitCritical(key);
}

bool motor_request_clear(void)
{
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
    if (state!=MOTOR_FAULT || stopped() || Protection_RequestClear()!=PROTECTION_OK) return false;
    if (!Cbc_Clear(&cbc,true)) return false;
    state=MOTOR_IDLE;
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
    return true;
}

bool motor_request_start(void)
{
    ProtectionSnapshot safety;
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
}

bool motor_request_sector(uint8_t next, uint16_t duty)
{
    SixstepState phases;
    if (!sixstep_get(next,&phases) || !sixstep_duty_valid(duty)) return false;
    uint32_t key=LksProtection_EnterCritical();
    bool accepted=!pending && adc_ready && state==MOTOR_IDLE && !stopped();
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
    if (accepted) {
        requested_sector=next;
        requested_duty=duty;
        queued_at=motor_clock();
        pending=true;
    }
    LksProtection_ExitCritical(key);
    return accepted;
}

/** Apply the queued output map while MOE is closed. */
static void apply_boundary(void)
{
    if (!pending) return;
    MotorStageResult result=lks_motor_pwm_stage(requested_sector, requested_duty);
    if (result==MOTOR_STAGE_LATE) return;
    if (result!=MOTOR_STAGE_APPLIED) {
        stop_with_reason(STOP_STAGE_REJECTED,result);
        return;
    }
    ++diag.frame_epoch;
    pending=false;
    diag.frame_current=false;
    sector=requested_sector;
    motor_applied_sector=sector;
    applied_duty=requested_duty;
    stage_cycle=cycle;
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
        record_sample_fault(!timely ? 1u : 2u,event.tick);
    }
    if (active() && !pending && (stopped() || !sample_usable())) {
        stop_with_reason(stopped() ? STOP_INPUT : STOP_SAMPLING,diag.frame.valid_mask);
        return false;
    }
    return true;
}

/** @brief Consume one PWM boundary or ADC completion on the timing owner. */
static void service_pwm(void)
{
    LksCurrentPwmEvent event=lks_current_pwm_event();
    if (!event.boundary) return;
    uint32_t now=motor_clock();
    if (event.compare || event.boundary) lks_current_ack_pwm_event(event);
    if (now-sample_at>=9602u) diag.frame_current=false;
    if (sampler.pending && (event.boundary
                           ) && !finish_sample(event,now)) return;
    if (event.boundary) {
        ++cycle;
        if (cycle-diag.frame.pwm_cycle>1u) diag.frame_current=false;
        if (event.tick < -2400 || event.tick>=MOTOR_STAGE_LATEST) return;
        if (stopped()) {
            stop_with_reason(STOP_INPUT,0u);
            return;
        }
        bool can_resume=resume_after_update && !pending && sample_usable();
        bool staging=pending;
        apply_boundary();
        if (state==MOTOR_STOP || state==MOTOR_FAULT) return;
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
        if (sampler.needs_idle_init && !lks_current_recover(&sampler)) return;
        armed_at=now;
        if (!lks_current_arm(&sampler,cycle,sector,true,&calibration)) {
            record_sample_fault(3u,lks_current_pwm_event().tick);
            return;
        }
        event=lks_current_pwm_event();
        if (event.tick>=0 || event.boundary || motor_clock()-armed_at>=4801u) {
            record_sample_fault(4u,event.tick);
            lks_current_cancel(&sampler);
            return;
        }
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
    }
}

static void snapshot(DiagnosticSnapshot *out)
{
    uint32_t key=LksProtection_EnterCritical();
    *out=diag;
    out->running=state==MOTOR_STARTUP || state==MOTOR_RUN;
    out->running=out->running && !resume_after_update;
    out->motor_state=(uint8_t)state;
    out->applied_sector=motor_applied_sector;
    LksProtection_ExitCritical(key);
}

bool motor_startup_result(bool success)
{
    uint32_t key=LksProtection_EnterCritical();
    bool ready=state==MOTOR_STARTUP && !pending && !resume_after_update;
    if (ready) {
        ready=success && !stopped() && sample_usable() && Protection_Process()==PROTECTION_OK;
        if (ready) state=MOTOR_RUN;
        else motor_request_stop();
    } else if (!success && state==MOTOR_STARTUP) motor_request_stop();
    LksProtection_ExitCritical(key);
    return ready;
}


/** @brief Hardware T0 owns cycle advancement and trigger setup. */
void motor_pwm_irq(void)
{
    uint32_t start=SysTick->VAL;
    if (realtime_enabled) {
        service_pwm();
        motor_monitor_irq(true,start);
    }
}

/** @brief Consume one ADC completion. T0 rearms the interrupt for the next cycle. */
void motor_adc_irq(void)
{
    uint32_t start=SysTick->VAL;
    ADC0->IE=0u;
    if (realtime_enabled) {
        if (sampler.pending) {
            LksCurrentPwmEvent event=lks_current_pwm_event();
            /* PWM owns T0 and will expire the previous window if necessary. */
            if (!event.boundary && lks_current_close_if_ready(&sampler))
                (void)finish_sample(event,motor_clock());
        }
        motor_monitor_irq(false,start);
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
        motor_monitor_freeze();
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

void motor_runtime_poll(void)
{
    if (stopped() && state!=MOTOR_STOP && state!=MOTOR_FAULT) motor_request_stop();
    MotorMonitorPoint point=motor_monitor_begin(realtime_enabled);
    fixed_schedule_run(motor_tasks,task_states,sizeof task_states/sizeof task_states[0],motor_clock);
    motor_monitor_finish(point);
    uint32_t diagnostic_start=motor_clock();
    diagnostic_poll(diagnostic_start);
    motor_monitor_diagnostic(diagnostic_start);
}



static bool start_sampling(void)
{
    lks_current_init(&sampler,0);
    adc_ready=true;
    lks_current_clear_pwm_events();
    /* Equal priorities serialize sampler state across the two handlers. */
    NVIC_SetPriority(MCPWM0_IRQn,0u);
    NVIC_SetPriority(ADC0_IRQn,0u);
    NVIC_ClearPendingIRQ(MCPWM0_IRQn);
    NVIC_ClearPendingIRQ(ADC0_IRQn);
    ADC0->IE=0u;
    if (!lks_motor_pwm_boundary_irq(true)) return false;
    motor_monitor_reset();
    stage_cycle=cycle-1u;
    idle_sample_cycle=cycle-2u;
    realtime_enabled=true;
    NVIC_EnableIRQ(MCPWM0_IRQn);
    NVIC_EnableIRQ(ADC0_IRQn);
    return lks_motor_pwm_start_carrier();
}

void motor_runtime_init(void)
{
    Cbc_Init(&cbc,3u);
    state=Protection_Init()==PROTECTION_OK ? MOTOR_IDLE : MOTOR_FAULT;
    if (state==MOTOR_FAULT) Cbc_Latch(&cbc);
    if (state==MOTOR_IDLE && stopped()) motor_request_stop();
    if (state==MOTOR_IDLE && !start_sampling()) motor_request_stop();
    lks_uart_init();
    diagnostic_init(snapshot,MOTOR_CLOCK_HZ);
    for (unsigned i=0; i<sizeof motor_tasks/sizeof motor_tasks[0]; ++i)
        fixed_task_enable(&motor_tasks[i],&task_states[i],motor_clock(),true);
}

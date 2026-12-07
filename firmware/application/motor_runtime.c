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
static const MotorParameters parameters={1u,0u,0u,0u}; /* FN550-90K; limits pending */
const MotorParameters *motor_parameters(void) { return &parameters; }
static DiagnosticSnapshot diag;
static LksCurrentSampler sampler;
static CurrentCalibration calibration; /* version zero until measured */
static uint32_t previous, elapsed, cycle, armed_at;
static uint8_t sector, requested_sector;
static uint16_t requested_duty;
static bool pending, adc_ready;
static uint32_t startup_at;
#ifdef MOTOR_M5_RELEASE
enum { MOTOR_CLOCK_HZ=48000000u, STATE_PERIOD_TICKS=48000u };
static bool realtime_enabled;
static uint32_t state_deadline;
#endif
volatile uint8_t motor_applied_sector=255u;
static uint32_t sample_at, queued_at;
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
    realtime_enabled=false;
    if (adc_ready) {
        ADC0->IE=0u;
        MCPWM0_IE0=0u;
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
    if (state!=MOTOR_FAULT || stopped() || Protection_RequestClear()!=PROTECTION_OK) return false;
    if (!Cbc_Clear(&cbc,true)) return false;
    state=MOTOR_IDLE;
    return true;
}

bool motor_request_start(void)
{
    ProtectionSnapshot safety;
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
}

bool motor_request_sector(uint8_t next, uint16_t duty)
{
    SixstepState phases;
    if (!sixstep_get(next,&phases) || !sixstep_duty_valid(duty)) return false;
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
#endif
    bool accepted=!pending && adc_ready && state==MOTOR_IDLE && !stopped();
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

/* Dry carrier only. IO registers are immediate; never change them live.
 * A future energized transition requires qualified blanking and Manager rearm. */
static void apply_boundary(void)
{
    if (!pending) return;
    MotorStageResult result=lks_motor_pwm_stage(requested_sector, requested_duty);
    if (result==MOTOR_STAGE_LATE) return;
    if (result!=MOTOR_STAGE_APPLIED) {
        motor_request_stop();
        return;
    }
    ++diag.frame_epoch;
    pending=false;
    diag.frame_current=false;
    sector=requested_sector;
    motor_applied_sector=sector;
#ifndef MOTOR_M5_RELEASE
    ++motor_stage_count;
#endif
}

/** @brief Consume one PWM boundary or ADC completion on the timing owner. */
static void service_pwm(void)
{
    LksCurrentPwmEvent event=lks_current_pwm_event();
    uint32_t now=motor_clock();
    if (event.compare || event.boundary) lks_current_ack_pwm_event(event);
    if (now-sample_at>=9602u) diag.frame_current=false;
    if (sampler.pending && (event.boundary || lks_current_close_if_ready(&sampler))) {
        bool timely=!event.boundary && !sampler.boundary_at_close && event.tick>=0 &&
                    sampler.trigger_closed_at-armed_at<4800u && now-armed_at<4800u;
        lks_current_finish(&sampler,cycle,timely,&diag.frame);
        ++diag.sample_count;
        diag.frame_current=timely && diag.frame.valid_mask!=0u;
        if (diag.frame_current) sample_at=armed_at;
        if (!timely || !diag.frame.raw_mask) ++diag.timing_faults;
    }
    if (event.boundary) {
        ++cycle;
        if (cycle-diag.frame.pwm_cycle>1u) diag.frame_current=false;
        if (event.tick < -2400 || event.tick>=MOTOR_STAGE_LATEST) return;
        apply_boundary();
        if (state==MOTOR_STOP || state==MOTOR_FAULT) return;
        if (sampler.needs_idle_init && !lks_current_recover(&sampler)) return;
        armed_at=now;
        if (!lks_current_arm(&sampler,cycle,sector,true,&calibration)) {
            ++diag.timing_faults;
            return;
        }
        event=lks_current_pwm_event();
        if (event.tick>=0 || event.boundary || motor_clock()-armed_at>=4801u) {
            lks_current_cancel(&sampler);
            ++diag.timing_faults;
            return;
        }
#ifdef MOTOR_M5_RELEASE
        ADC0->IE=ADC_SF1_IE | ADC_HERR_IE | ADC_SERR_IE;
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
    out->motor_state=(uint8_t)state;
    out->applied_sector=motor_applied_sector;
    LksProtection_ExitCritical(key);
#endif
}

bool motor_startup_result(bool success)
{
    if (state!=MOTOR_STARTUP) return false;
    if (!success || stopped() || Protection_Process()!=PROTECTION_OK ||
        !diag.frame_current || motor_clock()-sample_at>=9602u || diag.frame.sector!=sector) {
        motor_request_stop();
        return false;
    }
    state=MOTOR_RUN;
    return true;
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
    if (realtime_enabled) service_pwm();
}

/** @brief Consume one ADC completion. T0 rearms the interrupt for the next cycle. */
void motor_adc_irq(void)
{
    ADC0->IE=0u;
    if (realtime_enabled) service_pwm();
}

/** @brief Check slow protection and startup supervision every nominal millisecond. */
static void motor_state_task(void)
{
    if (state!=MOTOR_FAULT && Protection_Process()!=PROTECTION_OK) {
        motor_request_stop();
        return;
    }
    if (state==MOTOR_STARTUP && motor_clock()-startup_at>=parameters.start_timeout_ticks)
        motor_request_stop();
}

static void motor_state_overdue(void)
{
    if (state!=MOTOR_STOP && state!=MOTOR_FAULT) motor_request_stop();
}

static const FixedTask motor_tasks[] = {
    {STATE_PERIOD_TICKS, STATE_PERIOD_TICKS, motor_state_task, motor_state_overdue}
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
    fixed_task_dispatch(&motor_tasks[0],&state_deadline,motor_clock(),true);
#endif
#ifdef MOTOR_M5_RELEASE
    uint32_t key=LksProtection_EnterCritical();
#endif
    if (pending && motor_clock()-queued_at>=4800000u) {
        motor_request_stop();
#ifndef MOTOR_M5_RELEASE
        motor_reply=MOTOR_TIMEOUT;
#endif
    }
#ifdef MOTOR_M5_RELEASE
    LksProtection_ExitCritical(key);
#else
    if (adc_ready && (state==MOTOR_IDLE || state==MOTOR_STARTUP || state==MOTOR_RUN)) service_pwm();
    if ((state==MOTOR_STARTUP || state==MOTOR_RUN) && !diag.frame_current) motor_request_stop();
    if (state==MOTOR_STARTUP && motor_clock()-startup_at>=parameters.start_timeout_ticks)
        motor_request_stop();
#endif
    diagnostic_poll(motor_clock());
}

#if defined(MOTOR_M5_RELEASE) && (!defined(MOTOR_DEBUG) || defined(MOTOR_U_CMP_DIAG) || defined(MOTOR_VGS_DIAG))
#error "M5 Release requires only the formal motor runtime"
#endif

#if defined(MOTOR_VGS_DIAG) && !defined(MOTOR_U_CMP_DIAG)
#error "VGS diagnostics require the isolated build"
#endif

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
    if (state==MOTOR_IDLE) {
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
        MCPWM0_IE0=MCPWM0_IE0_T0_IE_BIT;
        realtime_enabled=true;
        NVIC_EnableIRQ(MCPWM0_IRQn);
        NVIC_EnableIRQ(ADC0_IRQn);
#endif
        if (!lks_motor_pwm_start_carrier()) motor_request_stop();
    }
    lks_uart_init();
#ifdef MOTOR_M5_RELEASE
    diagnostic_init(snapshot,MOTOR_CLOCK_HZ);
#else
    diagnostic_init(snapshot,48000000u);
#endif
#ifdef MOTOR_M5_RELEASE
    state_deadline=motor_clock()+STATE_PERIOD_TICKS;
#endif
    for (;;) motor_poll();
}

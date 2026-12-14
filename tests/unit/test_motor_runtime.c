/* Formal foreground and ISR paths with simulated timing, STOP and ADC events. */
#include <assert.h>
#include <stdio.h>
#include "../../firmware/application/motor_runtime.c"
#include "protection_fake_platform.h"

static FakeSysTick clock_regs;
static bool stop_high=true, complete;
static LksCurrentPwmEvent event;
static unsigned stages;
FakeAdc fake_adc;
uint32_t MCPWM0_IE0, MCPWM0_IF0;
static bool irq_reject;
bool lks_motor_pwm_boundary_irq(bool enable)
{
    if (irq_reject) return false;
    MCPWM0_IE0=enable ? MCPWM0_IE0_T0_IE_BIT : 0u;
    return true;
}
static bool invalid_sample;
FakeSysTick *fake_systick(void) { return &clock_regs; }
bool board_stop_pressed(void) { return !stop_high; }
void board_stop_init(void) {}
void board_init_safe(void) {}
void lks_uart_init(void) {}
void diagnostic_init(DiagnosticSource source,uint32_t hz) { (void)source;(void)hz; }
void diagnostic_poll(uint32_t ticks) { (void)ticks; }
bool lks_motor_pwm_start_carrier(void) { return true; }
MotorStageResult lks_motor_pwm_stage(uint8_t next,uint16_t duty)
{
    assert(stop_high && !fake.current.moe && next<6u && sixstep_duty_valid(duty));
    ++stages;
    return MOTOR_STAGE_APPLIED;
}
void lks_current_clear_pwm_events(void) { event.boundary=event.compare=false; }
void lks_current_ack_pwm_event(LksCurrentPwmEvent observed)
{
    if (observed.boundary) event.boundary=false;
    if (observed.compare) event.compare=false;
}
LksCurrentPwmEvent lks_current_pwm_event(void) { return event; }
void lks_current_init(LksCurrentSampler *s,int16_t tick) { (void)s;(void)tick; }
void lks_current_cancel(LksCurrentSampler *s) { s->pending=false; }
bool lks_current_recover(LksCurrentSampler *s) { s->needs_idle_init=false; return true; }
bool lks_current_arm(LksCurrentSampler *s,uint32_t n,uint8_t phase,bool window,const CurrentCalibration *cal)
{
    assert(window && !s->pending);
    (void)cal;
    s->pending=true;
    s->trigger.pwm_cycle=n;
    s->trigger.sector=phase;
    return true;
}
bool lks_current_close_if_ready(LksCurrentSampler *s)
{
    if (complete) s->trigger_closed_at=motor_clock();
    return complete;
}
bool lks_current_finish(LksCurrentSampler *s,uint32_t n,bool timely,CurrentSampleFrame *frame)
{
    assert(s->pending);
    s->pending=false;
    complete=false;
    frame->pwm_cycle=n;
    frame->sector=s->trigger.sector;
    frame->raw_mask=timely ? 7u : 0u;
    frame->valid_mask=frame->raw_mask;
    if (invalid_sample) frame->valid_mask=0u;
    return true;
}
static void pwm_boundary(void)
{
    clock_regs.VAL=(clock_regs.VAL-2400u)&0xffffffu;
    event=(LksCurrentPwmEvent){.tick=-2000,.boundary=true};
    motor_pwm_irq();
}

static void adc_complete(void)
{
    clock_regs.VAL=(clock_regs.VAL-2400u)&0xffffffu;
    event=(LksCurrentPwmEvent){.tick=20};
    complete=true;
    motor_adc_irq();
    assert(fake_adc.IE==0u);
}

static void stage_boundary(void)
{
    pwm_boundary();
    assert(!pending && !sampler.pending && fake_adc.IE==0u);
    clock_regs.VAL=(clock_regs.VAL-2400u)&0xffffffu;
    pwm_boundary();
}

/** Stage a calibrated sample via the normal PWM and ADC hooks. */
static void align_ready(void)
{
    assert(motor_request_clear());
    assert(motor_request_sector(3u,100u));
    stage_boundary();
    adc_complete();
    frame.calibration_version=calibration.version;
}
static void check_alignment(void)
{
    const MotorAlignParameters profile={3u,100u,12000u};
    const MotorAlignParameters invalid={6u,100u,12000u};
    uint32_t reason,detail;
    assert(align_result(5u,UINT32_MAX-4u,10u,20u)==ALIGN_COMPLETE);
    assert(align_result(15u,UINT32_MAX-4u,10u,20u)==ALIGN_TIMEOUT);
    assert(!motor_configure_align(&invalid));
    assert(motor_configure_align(&profile));
    assert(!motor_request_align());
    align_ready();
    assert(!motor_request_align()); /* No calibration. */
    calibration.version=1u;
    frame.calibration_version=1u;
    fake.current.hardware_qualified=0u;
    assert(!motor_request_align());
    fake.current.hardware_qualified=1u;
    assert(motor_request_align() && state==MOTOR_ALIGN && fake.current.moe);
    assert(!motor_configure_align(&profile) && !motor_request_sector(3u,120u));
    clock_regs.VAL=(clock_regs.VAL-profile.hold_ticks)&0xffffffu;
    pwm_boundary();
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && !fake.current.moe && reason==STOP_ALIGN_COMPLETE);
    assert(!motor_request_align());

    align_ready();
    assert(motor_request_align());
    stop_high=false;
    pwm_boundary();
    stop_high=true;
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && !fake.current.moe && reason==STOP_INPUT);

    align_ready();
    assert(motor_request_align());
    clock_regs.VAL=(clock_regs.VAL-parameters.start_timeout_ticks)&0xffffffu;
    motor_state_task();
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && !fake.current.moe && reason==STOP_ALIGN_TIMEOUT);

    align_ready();
    assert(motor_request_align());
    invalid_sample=true;
    pwm_boundary();
    adc_complete();
    invalid_sample=false;
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && !fake.current.moe && reason==STOP_SAMPLING);

    align_ready();
    assert(motor_request_align());
    fake.current.eif=FAKE_FAIL1;
    motor_state_task();
    assert(state==MOTOR_FAULT && !fake.current.moe);
}

/** Exercise fixed-interval boundary scheduling with a calibrated mock frame. */
static void check_open_loop(void)
{
    const MotorParameters long_limits={1u,300u,200u,8u*OPEN_MIN_INTERVAL_TICKS};
    const MotorParameters align_limits={1u,300u,200u,192000u};
    static const uint8_t next[]={4u,5u,0u,1u,2u,3u};
    uint32_t reason,detail;
    assert(motor_configure(&long_limits));
    calibration.version=1u;
    align_ready();
    assert(!motor_request_open_loop(2u,OPEN_MIN_INTERVAL_TICKS));
    assert(!motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS-1u));
    fake.current.hardware_qualified=0u;
    assert(!motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
    fake.current.hardware_qualified=1u;
    assert(motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
    assert(!motor_request_sector(2u,100u));
    assert(!service_open_loop(open_due-1u,true));
    for (unsigned i=0;i<6u;++i) {
        uint32_t due=open_due;
        assert(service_open_loop(due,true));
        assert(pending && resume_after_update && !fake.current.moe);
        assert(requested_sector==next[i] && open_due==due+OPEN_MIN_INTERVAL_TICKS);
        stage_boundary();
        adc_complete();
        assert(!fake.current.moe);
        pwm_boundary();
        assert(fake.current.moe && motor_applied_sector==next[i]);
        adc_complete();
    }
    assert(service_open_loop(open_due,true) && pending);
    stop_high=false;
    pwm_boundary();
    stop_high=true;
    assert(state==MOTOR_STOP && !pending && !fake.current.moe);
    align_ready();
    assert(motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
    assert(service_open_loop(open_due+MOTOR_PWM_PERIOD_TICKS,false));
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && reason==STOP_OPEN_TIMING && !fake.current.moe);
    align_ready();
    assert(motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
    open_due=4u;
    startup_at=UINT32_MAX-OPEN_MIN_INTERVAL_TICKS;
    assert(!service_open_loop(UINT32_MAX,true));
    assert(service_open_loop(4u,true) && requested_sector==4u);
    motor_request_stop();
    assert(!pending && !fake.current.moe);
    calibration.version=0u;
    assert(motor_configure(&align_limits));
}

int main(void)
{
    const MotorParameters limits={1u,300u,200u,192000u};
    DiagnosticSnapshot observed;
    Fake_Qualified();
    Cbc_Init(&cbc,3u);
    assert(Protection_Init()==PROTECTION_OK);
    state=MOTOR_IDLE;
    irq_reject=true;
    assert(!start_sampling() && !realtime_enabled);
    irq_reject=false;
    assert(start_sampling() && motor_configure(&limits));
    assert(motor_request_sector(0u,100u));
    assert(!motor_request_start());
    event=(LksCurrentPwmEvent){.tick=-2000,.boundary=true};
    motor_adc_irq();
    assert(event.boundary && pending && stages==0u);
    event.tick=1;
    motor_pwm_irq(); /* Obsolete boundary flag must not commit an update. */
    assert(pending && stages==0u);
    stage_boundary();
    assert(stages==1u && fake_adc.IE!=0u);
    adc_complete();
    snapshot(&observed);
    assert(observed.frame_current && observed.frame.sector==0u && !observed.running);
    fake.current.hardware_qualified=0u;
    assert(!motor_request_start() && fake.enable_calls==0u);
    fake.current.hardware_qualified=1u;
    assert(motor_request_start() && state==MOTOR_STARTUP && fake.current.moe);
    assert(!motor_configure(&limits) && !motor_request_sector(1u,301u));
    assert(motor_startup_result(true) && state==MOTOR_RUN);
    assert(motor_request_sector(1u,150u) && !fake.current.moe);
    stage_boundary();
    adc_complete();
    snapshot(&observed);
    assert(!observed.running && observed.frame.sector==1u && observed.frame_current);
    pwm_boundary();
    assert(fake.current.moe && fake.enable_calls==2u);
    adc_complete();
    assert(motor_request_sector(2u,150u) && !fake.current.moe);
    stage_boundary();
    adc_complete();
    stop_high=false;
    pwm_boundary();
    assert(state==MOTOR_STOP && !fake.current.moe && fake.enable_calls==2u);
    snapshot(&observed);
    assert(!observed.frame_current && !observed.running);
    assert(!motor_request_clear());
    assert(fake_adc.IE==0u && MCPWM0_IE0==0u);
    uint32_t stopped_samples=sample_count;
    stop_high=true;
    pwm_boundary();
    motor_adc_irq();
    motor_runtime_poll();
    assert(state==MOTOR_STOP && sample_count==stopped_samples);
    assert(motor_request_clear());
    assert(state==MOTOR_IDLE && !fake.current.moe && !motor_request_start());
    pwm_boundary();
    adc_complete();
    assert(sample_count==stopped_samples+1u && !fake.current.moe);
    assert(motor_request_sector(0u,100u));
    stage_boundary();
    invalid_sample=true;
    adc_complete();
    assert(!motor_request_start() && fake.enable_calls==2u);
    invalid_sample=false;
    pwm_boundary();
    assert(!sampler.pending && fake_adc.IE==0u);
    clock_regs.VAL=(clock_regs.VAL-2400u)&0xffffffu;
    pwm_boundary();
    assert(sampler.pending && fake_adc.IE!=0u);
    adc_complete();
    assert(motor_request_start());
    fake.current.eif=FAKE_FAIL1;
    pwm_boundary();
    adc_complete();
    motor_state_task();
    assert(state==MOTOR_FAULT && !fake.current.moe && !motor_request_start());
    assert(motor_request_clear() && !fake.current.moe);
    fixed_task_enable(&motor_tasks[0],&task_states[0],motor_clock(),true);
    clock_regs.VAL=(clock_regs.VAL-3u*STATE_PERIOD_TICKS)&0xffffffu;
    motor_runtime_poll();
    assert(state==MOTOR_STOP && task_states[0].overruns==1u);
    uint32_t reason, detail;
    motor_stop_status(&reason,&detail);
    assert(reason==STOP_SCHEDULER && detail==2u*STATE_PERIOD_TICKS);
    MotorOverrun frozen=motor_overrun_status();
    assert(frozen.valid && frozen.interval_ticks>=detail);
    motor_runtime_poll();
    assert(motor_overrun_status().interval_ticks==frozen.interval_ticks);
    check_open_loop();
    check_alignment();
    Fake_AssertBalanced();
    puts("Formal motor IRQ, STOP race, fault, sample snapshot and overrun PASS");
    return 0;
}

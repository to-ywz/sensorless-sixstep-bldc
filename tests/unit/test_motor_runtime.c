/* Formal foreground and ISR paths with simulated timing, STOP and ADC events. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "protection_fake_platform.h"
/* Hardware FAIL observed by Runtime is driven by the protection test fixture. */
#define MCPWM0_EIF fake.current.eif
#define MCPWM0_EIF_FAIL1_IF_BIT FAKE_FAIL1
#define MCPWM0_EIF_FAIL0_IF_BIT (1u<<4)
#include "../../firmware/application/motor_runtime.c"
#include "protection_fake_platform.h"

static bool mock_gate=true;
static bool mock_ok(void) { return mock_gate; }
static BoardTrial fixture={
    {1u,{{0,1000},{0,1000},{0,1000}}},20000000u,200u,300u,false,mock_ok,mock_ok
};
static bool no_record;
const BoardTrial *board_trial(void) { return no_record ? NULL : &fixture; }
static FakeSysTick clock_regs;
static bool stop_high=true, complete;
static LksCurrentPwmEvent event;
static unsigned stages, makes, changes;
static bool fail_on_make, stop_on_break;
bool lks_motor_pwm_adjacent(uint8_t from,uint8_t to)
{
    SixstepState a,b;
    assert(fake.current.moe && from==sector && to==(from+1u)%6u);
    assert(sixstep_get(from,&a) && sixstep_get(to,&b));
    assert((a.pwm_phase==b.pwm_phase) != (a.sink_phase==b.sink_phase));
    assert(a.floating_phase!=b.floating_phase);
    if (stop_on_break) stop_high=false;
    if (fail_on_make) { fake.current.eif=FAKE_FAIL1; Fake_SetMoe(0); }
    if (!stop_high || fail_on_make) return false;
    ++makes;
    return true;
}
bool lks_motor_pwm_duty(uint16_t duty) { return fake.current.moe && sixstep_duty_valid(duty); }
FakeAdc fake_adc;
uint32_t MCPWM0_IE0, MCPWM0_IF0;
#ifdef MOTOR_TIMING_TRACE
uint32_t MCPWM0_CNT0;
static unsigned injected;
#endif
static bool irq_reject;
bool lks_motor_pwm_boundary_irq(bool enable)
{
    if (irq_reject) return false;
    MCPWM0_IE0=enable ? MCPWM0_IE0_T0_IE_BIT : 0u;
    return true;
}
static bool invalid_sample;
/* Interrupt a foreground read exactly at its live SysTick load. */
static void (*preempt_read)(void);
FakeSysTick *fake_systick(void)
{
    void (*irq)(void)=preempt_read;
    preempt_read=NULL;
    if (irq) irq();
    return &clock_regs;
}
bool board_stop_pressed(void) { return !stop_high; }
void board_stop_init(void) {}
void board_init_safe(void) {}
void lks_uart_init(void) {}
void lks_uart_service(void) {}
#if defined(MOTOR_TIMING_TRACE) || defined(TEST_LOGIC_STAND)
static char reply_bytes[256];
static size_t reply_length;
static const char *request_bytes;
bool lks_uart_send(const void *data,size_t length)
{
    assert(reply_length+length<sizeof reply_bytes);
    memcpy(reply_bytes+reply_length,data,length);
    reply_length+=length;
    reply_bytes[reply_length]=0;
    return true;
}
bool lks_uart_receive(uint8_t *byte,bool *gap)
{
    *gap=false;
    if (!*request_bytes) return false;
    *byte=(uint8_t)*request_bytes++;
    return true;
}
static bool line_busy;
bool lks_uart_tx_failed(void) { return false; }
bool lks_uart_idle(void) { return !line_busy; }
LksUartStats lks_uart_stats(void) { return (LksUartStats){0}; }
static void query_trace(const char *command)
{
    request_bytes=command;
    reply_length=0;
    for (unsigned i=0; i<64u; ++i) diagnostic_poll(0u);
    assert(reply_length && !*request_bytes);
}
#else
void diagnostic_init(DiagnosticSource source,uint32_t hz) { (void)source;(void)hz; }
void diagnostic_poll(uint32_t ticks) { (void)ticks; }
#endif
bool lks_bemf_inputs(void) { return !fake.current.moe; }
static uint32_t step_delay;
void lks_step_timer(uint32_t ticks) { step_delay=ticks; }
void lks_step_cancel(void) { step_delay=0; }
void lks_bemf_mask(void) {}
bool lks_bemf_select(uint8_t phase, bool rising)
{
    assert(rising==((motor_applied_sector & 1u)==0u));
    SixstepState applied;
    return sixstep_get(motor_applied_sector,&applied) && applied.floating_phase==phase;
}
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
void lks_current_cancel(LksCurrentSampler *s)
{ s->pending=false; s->streaming=false; fake_adc.IE=0u; }
bool lks_current_recover(LksCurrentSampler *s) { s->needs_idle_init=false; return true; }
static unsigned stream_configurations;
static bool stale_conversion;
static unsigned finish_race;
bool lks_current_stream_prepare(LksCurrentSampler *s,uint8_t phase,const CurrentCalibration *cal)
{
    assert(!s->streaming && !s->pending);
    ++stream_configurations;
    s->trigger=current_trigger(0u,phase,true,false,cal);
    return true;
}
bool lks_current_stream_ready(void)
{
    if (stale_conversion) return false;
#ifdef MOTOR_TIMING_TRACE
    if (injected==TRACE_ARM_FAILED) return false;
    if (injected & TRACE_COMPARE) event.tick=43;
    if (injected & TRACE_BOUNDARY) event.boundary=true;
    if (injected & TRACE_PERIOD) clock_regs.VAL=(clock_regs.VAL-MOTOR_PWM_PERIOD_TICKS)&0xffffffu;
#endif
    return true;
}
bool lks_current_stream_select(LksCurrentSampler *s,uint8_t sector_id,uint8_t sink)
{
    SixstepState phases;
    assert((!s->streaming || step.awaiting) && !s->pending && sixstep_get(sector_id,&phases));
    if (s->streaming && s->trigger.phase_mask!=(1u<<sink)) ++changes;
    assert(sink==phases.sink_phase);
    s->trigger.sector=sector_id;
    s->trigger.phase_mask=1u<<sink;
    return true;
}
void lks_current_stream_enable(LksCurrentSampler *s)
{
    s->streaming=true;
    fake_adc.IE=ADC_SF1_IE;
}
bool lks_current_close_if_ready(LksCurrentSampler *s)
{
    if (complete) s->trigger_closed_at=motor_clock();
    return complete;
}
bool lks_current_stream_read(LksCurrentSampler *s,uint16_t *word)
{
    assert(s->pending);
    s->pending=false;
    complete=false;
    *word=invalid_sample ? 0x7ff0u : 0u;
    if (finish_race==1u) event.boundary=true;
    if (finish_race==2u) stop_high=false;
    if (finish_race==3u) fake.current.eif=FAKE_FAIL1;
    return true;
}
static void pwm_boundary(void)
{
    clock_regs.VAL=(clock_regs.VAL-MOTOR_PWM_HALF_PERIOD_TICKS)&0xffffffu;
    event=(LksCurrentPwmEvent){.tick=(400-MOTOR_PWM_HALF_PERIOD_TICKS),.boundary=true};
    motor_pwm_irq();
}

static void adc_complete(void)
{
    clock_regs.VAL=(clock_regs.VAL-MOTOR_PWM_HALF_PERIOD_TICKS)&0xffffffu;
    event=(LksCurrentPwmEvent){.tick=20};
    complete=true;
    motor_adc_irq();
    assert(fake_adc.IE==(sampler.streaming ? ADC_SF1_IE : 0u));
}

static void interrupt_sample_copy(void)
{
    frame.word=0x1230u;
    motor_adc_irq();
}

static void stage_boundary(void)
{
    pwm_boundary();
    assert(!pending && !sampler.pending && fake_adc.IE==0u);
    clock_regs.VAL=(clock_regs.VAL-MOTOR_PWM_HALF_PERIOD_TICKS)&0xffffffu;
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
    motor_request_stop();
    calibration.version=1u;
    align_ready();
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
    assert(!service_commutation(open_due-1u,true));
    for (unsigned i=0;i<6u;++i) {
        open_due=motor_clock();
        uint32_t due=open_due;
        assert(service_commutation(due,true));
        assert(!pending && fake.current.moe && open_due==due+OPEN_MIN_INTERVAL_TICKS);
        pwm_boundary();
        assert(fake.current.moe && motor_applied_sector==next[i]);
        adc_complete();
    }
    open_due=motor_clock();
    assert(service_commutation(open_due,true) && !pending);
    stop_high=false;
    pwm_boundary();
    stop_high=true;
    assert(state==MOTOR_STOP && !pending && !fake.current.moe);
    align_ready();
    assert(motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
    assert(service_commutation(open_due+MOTOR_PWM_PERIOD_TICKS,false));
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && reason==STOP_OPEN_TIMING && !fake.current.moe);
    align_ready();
    assert(motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
    open_due=4u;
    startup_at=UINT32_MAX-OPEN_MIN_INTERVAL_TICKS;
    assert(!service_commutation(UINT32_MAX,true));
    assert(!service_commutation(3u,true));
    motor_request_stop();
    assert(!pending && !fake.current.moe);
    calibration.version=0u;
    assert(motor_configure(&align_limits));
}

/** Run a full sequence using elapsed time and the same entry points as firmware. */
static void check_open_loop_on_clock(void)
{
    const uint32_t interval=OPEN_MIN_INTERVAL_TICKS;
    const uint32_t period=MOTOR_PWM_PERIOD_TICKS;
    const MotorParameters limits={1u,300u,200u,6u*OPEN_MIN_INTERVAL_TICKS+STATE_PERIOD_TICKS};
    const MotorParameters align_limits={1u,300u,200u,192000u};
    static const uint8_t expected[]={4u,5u,0u,1u,2u,3u};
    uint32_t elapsed=0u, next_t0=period-period/2u, next_adc=period;
    uint32_t next_poll=STATE_PERIOD_TICKS, observed=0u;
    uint32_t reason,detail;
    assert(motor_configure(&limits));
    calibration.version=1u;
    align_ready();
    uint32_t epoch=motor_clock();
    const unsigned calls_before=task_states[0].calls;
    const unsigned overruns_before=task_states[0].overruns;
    const unsigned base_enables=fake.enable_calls;
    for (unsigned i=0;i<sizeof task_states/sizeof task_states[0];++i) {
        fixed_task_enable(&motor_tasks[i],&task_states[i],epoch,false);
        fixed_task_enable(&motor_tasks[i],&task_states[i],epoch,true);
    }
    assert(motor_request_open_loop(3u,interval));
    while (elapsed<limits.start_timeout_ticks) {
        uint32_t next=next_t0<next_adc ? next_t0 : next_adc;
        if (next_poll<next) next=next_poll;
        if (limits.start_timeout_ticks<next) next=limits.start_timeout_ticks;
        clock_regs.VAL=(clock_regs.VAL-(next-elapsed))&0xffffffu;
        elapsed=next;
        assert(motor_clock()-epoch==elapsed);
        if (observed<6u && elapsed>=(observed+1u)*interval) {
            motor_commutation_timer();
            assert(motor_applied_sector==expected[observed] && fake.current.moe);
            assert(step.confirmed-step.due<period && fake.enable_calls==base_enables+1u);
            ++observed;
        }
        if (elapsed==next_t0) {
            assert(state==MOTOR_OPEN_LOOP);
            event=(LksCurrentPwmEvent){.tick=(400-MOTOR_PWM_HALF_PERIOD_TICKS),.boundary=true};
            motor_pwm_irq();
            next_t0+=period;
        }
        if (elapsed==next_adc) {
            if (fake_adc.IE) {
                event=(LksCurrentPwmEvent){.tick=20};
                complete=true;
                motor_adc_irq();
                assert(fake_adc.IE && (step.awaiting || (frame_current && frame.sector==motor_applied_sector)));
            }
            next_adc+=period;
        }
        if (elapsed==next_poll) {
            motor_runtime_poll();
            next_poll+=STATE_PERIOD_TICKS;
        }
        if (elapsed<limits.start_timeout_ticks) assert(state==MOTOR_OPEN_LOOP);
    }
    assert(observed==6u);
    assert(task_states[0].calls-calls_before==limits.start_timeout_ticks/STATE_PERIOD_TICKS);
    assert(task_states[0].overruns==overruns_before);
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && reason==STOP_STARTUP && detail==limits.start_timeout_ticks);
    assert(!fake.current.moe && !pending && !fake_adc.IE && !MCPWM0_IE0);
    unsigned stage_count=stages;
    pwm_boundary();
    motor_adc_irq();
    motor_runtime_poll();
    assert(stages==stage_count && fake.enable_calls==base_enables+1u && !fake.current.moe);
    calibration.version=0u;
    assert(motor_configure(&align_limits));
    puts("M4 common clock: six deadlines, handoffs and periodic timeout PASS");
}

/** Advance one complete carrier period through the real runtime entry points. */
static void auto_cycle(void)
{
    if (automatic_commutation() || state==MOTOR_AUTO_ALIGN) motor_commutation_timer();
    pwm_boundary();
    motor_runtime_poll();
    if (fake_adc.IE) adc_complete();
    else clock_regs.VAL=(clock_regs.VAL-MOTOR_PWM_HALF_PERIOD_TICKS)&0xffffffu;
    clock_regs.VAL=(clock_regs.VAL-1u)&0xffffffu;
    motor_runtime_poll();
}

/** Decode the little-endian binary32 field that the receiver sees. */
static float startup_wire(const DiagnosticSnapshot *view, unsigned channel)
{
    uint8_t b[4];
    float value;
    justfloat_startup_channel(b,view,channel,0x1000001u,MOTOR_CLOCK_HZ);
    uint32_t bits=(uint32_t)b[0] | (uint32_t)b[1]<<8 |
                  (uint32_t)b[2]<<16 | (uint32_t)b[3]<<24;
    memcpy(&value,&bits,sizeof value);
    return value;
}

static void check_startup_encoding(void)
{
    DiagnosticSnapshot view={0};
    view.motor_state=MOTOR_RAMP_UP;
    view.applied_sector=3;
    view.applied_duty_permille=200;
    view.command_centihz=1250;
    view.sector_interval_ticks=640000;
    view.phase_elapsed_ticks=48000;
    view.startup_elapsed_ticks=96000;
    view.stop_reason=STOP_SAMPLING;
    view.stop_detail=5;
    view.running=true;
    view.startup_current_valid=true;
    view.frame.valid_mask=1;
    view.frame.phase[0].microamps=-500000;
    const float expected[]={MOTOR_RAMP_UP,3,200,12.5f,13.333333f,-0.5f,0,0,
                            1,1,STOP_SAMPLING,5,1,2,2,1};
    for (unsigned i=0;i<16u;++i) {
        float error=startup_wire(&view,i)-expected[i];
        assert(error>-0.0001f && error<0.0001f);
    }
    view.command_centihz=0;
    view.startup_current_valid=false;
    assert(startup_wire(&view,3)==12.5f);
    assert(startup_wire(&view,5)==0.0f && startup_wire(&view,8)==0.0f);
}

static void check_auto_start(void)
{
    const MotorParameters limits={1u,300u,200u,5760000u};
    const MotorParameters short_limits={1u,300u,200u,192000u};
    const MotorAlignParameters align={3u,100u,12000u};
    const MotorStartupRamp ramp={10u,16u,55u,0u,0u,0u};
    const MotorStartupRamp over_rate={10u,17u,55u,0u,0u,0u};
    const MotorStartupRamp decreasing={16u,10u,55u,0u,0u,0u};
    const MotorStartupRamp zero_duration={10u,16u,0u,0u,0u,0u};
    uint32_t reason,detail;

    assert(startup_frequency(&ramp,0u)==1000u);
    assert(startup_frequency(&ramp,11u)==1120u);
    assert(startup_frequency(&ramp,55u)==1600u);
    assert(startup_frequency(&ramp,UINT32_MAX)==1600u);
    assert(startup_sector_ticks(STARTUP_TICK_SCALE,1120u)==714286u);
    assert(motor_configure(&short_limits) && motor_configure_align(&align));
    assert(!motor_configure_startup_ramp(&over_rate));
    assert(!motor_configure_startup_ramp(&decreasing));
    assert(!motor_configure_startup_ramp(&zero_duration));
    assert(motor_configure_startup_ramp(&ramp));
    calibration.version=1u;
    align_ready();
    assert(!motor_request_auto_start()); /* A short total budget denies ownership. */
    assert(motor_configure(&limits));
    for (unsigned i=0;i<sizeof task_states/sizeof task_states[0];++i) {
        fixed_task_enable(&motor_tasks[i],&task_states[i],motor_clock(),false);
        fixed_task_enable(&motor_tasks[i],&task_states[i],motor_clock(),true);
    }
    assert(motor_request_auto_start() && state==MOTOR_AUTO_ALIGN);
    assert(!motor_configure_startup_ramp(&ramp) && !motor_request_sector(0u,100u));
    DiagnosticSnapshot view;
    snapshot(&view);
    assert(view.motor_state==MOTOR_AUTO_ALIGN && view.applied_duty_permille==100);
    assert(!view.sector_interval_ticks && !view.command_centihz);
    assert(view.startup_current_valid);
    frame.calibration_version=0;
    snapshot(&view);
    assert(!view.startup_current_valid);
    frame.calibration_version=calibration.version;
    uint32_t old_due=open_due, last_interval=open_interval;
    unsigned queued=0, applied=0;
    bool saw_open=false, saw_ramp=false, saw_ready=false, sped_up=false;
    uint8_t previous_sector=3u;
    for (unsigned i=0;i<(limits.start_timeout_ticks/MOTOR_PWM_PERIOD_TICKS+2u) && state!=MOTOR_STOP;++i) {
        auto_cycle();
        assert(state!=MOTOR_FAULT);
        if (motor_clock()-startup_at<align.hold_ticks)
            assert(state==MOTOR_AUTO_ALIGN && motor_applied_sector==3u);
        if (state==MOTOR_AUTO_OPEN) saw_open=true;
        if (state==MOTOR_RAMP_UP) saw_ramp=true;
        if (state==MOTOR_OPEN_LOOP_READY) {
            assert(fake.current.moe);
            assert(open_interval==500000u);
            snapshot(&view);
            assert(view.command_centihz==1600 && view.sector_interval_ticks==500000u);
            assert(view.startup_elapsed_ticks>view.phase_elapsed_ticks);
            saw_ready=true;
        }
        if (open_due!=old_due) {
            assert(open_due-old_due==open_interval);
            assert(open_interval>=OPEN_MIN_INTERVAL_TICKS && open_interval<=last_interval);
            if (open_interval<last_interval) sped_up=true;
            if (queued<2u) assert(open_interval==800000u);
            last_interval=open_interval;
            old_due=open_due;
            ++queued;
        }
        if (motor_applied_sector!=previous_sector) {
            assert(motor_applied_sector==(previous_sector+1u)%6u);
            previous_sector=motor_applied_sector;
            ++applied;
        }
    }
    assert(saw_open && saw_ramp && saw_ready && sped_up && queued==applied);
    motor_stop_status(&reason,&detail);
    assert(state==MOTOR_STOP && reason==STOP_STARTUP &&
        detail>=limits.start_timeout_ticks && !fake.current.moe && !pending);
    snapshot(&view);
    assert(view.stop_reason==STOP_STARTUP && view.stop_detail==detail);
    assert(!view.applied_duty_permille && !view.startup_current_valid && !view.running);

    align_ready();
    assert(motor_request_auto_start());
    stop_high=false;
    auto_cycle();
    stop_high=true;
    assert(state==MOTOR_STOP && !fake.current.moe && !pending);
    const MotorBemfSettings settings={1000u,50000u,3u,true};
    for (unsigned mode=0;mode<3u;++mode) {
        MotorParameters takeover_limits=limits;
        takeover_limits.start_timeout_ticks=9600000u;
        assert(motor_configure(&takeover_limits));
        assert(motor_configure_bemf(&settings));
        assert(motor_configure_timing(0u,mode ? 0u : 2u));
        align_ready();
        assert(motor_request_auto_start());
        assert(step_delay && !motor_speed_duty(100u));
        motor_commutation_timer(); /* Early timer wake must not advance the sector. */
        assert(!pending && state==MOTOR_AUTO_ALIGN);
        uint8_t edges=0;
        bool changed=false;
        for (unsigned i=0;i<takeover_limits.start_timeout_ticks/MOTOR_PWM_PERIOD_TICKS+2u && active();++i) {
            if (tracking_bemf() && tracking.accepted && motor_clock()-open_due<0x80000000u)
                motor_commutation_timer();
            auto_cycle();
            if (!tracking_bemf() || pending) continue;
            uint32_t now=motor_clock();
            if (tracking.accepted || now-tracking.applied<open_interval/2u || (mode!=2u && edges>=4u)) continue;
            SixstepState expected;
            assert(sixstep_get(motor_applied_sector,&expected));
            assert(!motor_bemf_edge(expected.floating_phase,tracking.rising,tracking.applied));
            assert(!motor_bemf_edge(expected.sink_phase,tracking.rising,now));
            assert(!motor_bemf_edge(expected.floating_phase,!tracking.rising,now));
            assert(motor_bemf_edge(expected.floating_phase,tracking.rising,now));
            assert(!motor_bemf_edge(expected.floating_phase,tracking.rising,now));
            if (state==MOTOR_CLOSED_LOOP) {
                assert(open_due==now+tracking.interval/2u && step_delay==tracking.interval/2u);
                uint32_t count=step.count;
                motor_commutation_timer();
                assert(count==step.count);
            }
            ++edges;
            if (edges==3u) {
                assert(state==MOTOR_CLOSED_LOOP && motor_speed_rpm()>0u);
                assert(motor_speed_duty(110u) && !motor_speed_duty(301u));
            }
            if (edges==4u) changed=applied_duty==110u;
        }
        printf("R2 edges=%u duty_update=%u stop=%u detail=%u\n",edges,changed,stop_reason,stop_detail);
        assert(step_delay==0u);
        if (!mode) {
            assert(!edges && state==MOTOR_STOP && stop_reason==STOP_TRANSFER);
            assert(stop_detail>=2u*STARTUP_TICKS_PER_MS);
        } else if (mode==2u) {
            assert(edges>4u && changed && state==MOTOR_STOP && stop_reason==STOP_ENERGY);
            assert(stop_detail>=takeover_limits.start_timeout_ticks && stop_detail>launch_budget);
        } else assert(edges==4u && changed && state==MOTOR_STOP && stop_reason==STOP_BEMF_LOST);
        assert(!fake.current.moe && !motor_bemf_edge(0u,true,motor_clock()));
        assert(motor_configure_bemf(NULL));
    }
    MotorBemfSettings bad=settings;
    bad.required_edges=1;
    assert(!motor_configure_bemf(&bad));
    bad=settings;
    bad.blank_ticks=OPEN_MIN_INTERVAL_TICKS;
    assert(!motor_configure_bemf(&bad));
    puts("R2 ALIGN -> ramp -> transition -> timed closed loop -> missing edge STOP PASS");
    calibration.version=0u;
    assert(motor_configure(&short_limits));
    puts("M5 auto startup: ALIGN, initial dwell, acceleration, READY, STOP and budget PASS");
}

#ifdef MOTOR_TIMING_TRACE
static void check_trace(void)
{
    MotorTimingTrace t;
    diagnostic_init(snapshot,MOTOR_CLOCK_HZ);
    request_bytes="STATUS\n";
    reply_length=0;
    uint32_t captured_count=sample_count;
    unsigned rows=0;
    for (unsigned i=0;i<24u;++i) {
        size_t before=reply_length;
        diagnostic_poll(0u);
        if (before!=reply_length) {
            assert(!*request_bytes);
            assert(reply_length-before<80u);
            ++rows;
            if (rows==1u) ++sample_count;
        }
    }
    char expected_status[96];
    snprintf(expected_status,sizeof expected_status,",%08X,%08X\r\n",
             (unsigned)captured_count,(unsigned)timing_faults);
    assert(rows==3u && !strncmp(reply_bytes,"MOTOR ",6u));
    assert(strstr(reply_bytes,"\r\nFAULT ") && strstr(reply_bytes,"\r\nSTATUS "));
    assert(strstr(reply_bytes,expected_status));
    sample_count=captured_count;
    query_trace("VERSION\n");
    assert(strstr(reply_bytes,"V03-PWM16K-rt02br2-trace02"));
    query_trace("RTWINDOW\n");
    assert(strstr(reply_bytes,"WIN received,late,min,period "));
    query_trace("ARMTRACE\n");
    assert(!strcmp(reply_bytes,"NO TRACE\r\n"));
    assert(!motor_trace_read(&t));
    MCPWM0_CNT0=1200;
    motor_state_task();
    MCPWM0_CNT0=(MOTOR_PWM_HALF_PERIOD_TICKS-360);
    motor_adc_irq();
    const unsigned cases[]={TRACE_COMPARE,TRACE_BOUNDARY,TRACE_COMPARE|TRACE_BOUNDARY,
                            TRACE_PERIOD,TRACE_ARM_FAILED};
    for (unsigned i=0; i<sizeof cases/sizeof cases[0]; ++i) {
        uint32_t old_late=late_arms;
        arm_retry_used=false; /* Independent first-arm fault injection. */
        injected=cases[i];
        lks_current_cancel(&sampler);
        MCPWM0_CNT0=(uint16_t)(400-MOTOR_PWM_HALF_PERIOD_TICKS);
        pwm_boundary();
        assert(!sampler.pending && !fake.current.moe && motor_trace_read(&t));
        assert(t.serial==i+1u && t.cycle==cycle && t.conditions==injected);
        if (i==0u) {
            query_trace("ARMTRACE\n");
            assert(reply_length==123u && !strncmp(reply_bytes,"TR0 00000001,",13));
        }
        if (i==1u) {
            query_trace("ARMWINDOW\n");
            assert(reply_length==164u && !strncmp(reply_bytes,"TR3 00000001,",13));
            assert(strstr(reply_bytes,"TRP ") && strstr(reply_bytes,"TRS ") && strstr(reply_bytes,"TRA "));
        }
        assert(late_arms==old_late+(injected!=TRACE_ARM_FAILED));
        assert(t.reason==(injected==TRACE_ARM_FAILED ? 3u : 4u));
        assert(t.entry==(400-MOTOR_PWM_HALF_PERIOD_TICKS) && t.before==(400-MOTOR_PWM_HALF_PERIOD_TICKS) && t.after==event.tick);
        assert(t.window[TRACE_STATE].phases==1200u*65537u);
        assert(t.window[TRACE_PROTECTION].phases==1200u*65537u);
        assert(t.window[TRACE_ADC].phases==(MOTOR_PWM_HALF_PERIOD_TICKS-360)*65537u);
        assert(((t.before_time-t.after_time)&0xffffffu)==(injected==TRACE_PERIOD ? MOTOR_PWM_PERIOD_TICKS : 0u));
    }
    injected=0;
    motor_monitor_reset();
    assert(!motor_trace_read(&t));
}
#endif

static void check_continuous_races(void)
{
    assert(motor_request_clear());
    assert(motor_request_sector(0u,100u));
    stage_boundary();
    adc_complete();
    const unsigned configurations=stream_configurations;
    const uint32_t initial=adc_received;
    for (unsigned i=0;i<8u;++i) { pwm_boundary(); adc_complete(); }
    assert(adc_received==initial+8u && stream_configurations==configurations);

    pwm_boundary();
    sampler.trigger.phase_mask=7u;
    adc_complete();
    assert(!frame_current && !sampler.streaming && adc_received==initial+8u);
    motor_request_stop();
    assert(motor_request_clear());
    pwm_boundary();
    ++frame_epoch; /* Old completion from an invalidated epoch. */
    uint32_t before=adc_received;
    adc_complete();
    assert(!frame_current && !sampler.streaming && adc_received==before);
    assert(motor_request_sector(1u,100u));
    stale_conversion=true;
    stage_boundary();
    assert(motor_applied_sector==1u && !sampler.streaming);
    adc_complete(); /* Stale completion before new ADC configuration. */
    assert(!frame_current && adc_received==before);
    stale_conversion=false;
    pwm_boundary();
    adc_complete();
    assert(frame_current && frame.sector==1u && adc_received==before+1u);

    for (unsigned race=1;race<=3u;++race) {
        pwm_boundary();
        before=adc_received;
        finish_race=race;
        adc_complete();
        finish_race=0u;
        assert(adc_received==before && !frame_current && !sampler.streaming);
        if (race==1u) {
            event.boundary=false;
            pwm_boundary();
            adc_complete();
        }
        if (race==2u) {
            assert(state==MOTOR_STOP && !fake.current.moe);
            stop_high=true;
            assert(motor_request_clear());
            pwm_boundary();
            adc_complete();
        }
        if (race==3u) assert(state==MOTOR_FAULT && !fake.current.moe);
    }
    assert(motor_request_clear());
    unsigned prepared=stream_configurations;
    before=adc_received;
    assert(prepared && !sampler.pending && !sampler.streaming);
    for (unsigned i=0;i<1024u;++i) {
        pwm_boundary();
        assert(sampler.pending && sampler.streaming);
        adc_complete();
    }
    assert(adc_received-before==1024u && stream_configurations==prepared);
    lks_current_cancel(&sampler);
    stale_conversion=true;
    pwm_boundary();
    assert(!sampler.streaming && state==MOTOR_IDLE);
    pwm_boundary();
    assert(state==MOTOR_STOP && !sampler.streaming && !fake.current.moe);
    stale_conversion=false;
    assert(stream_configurations==prepared);
    puts("R1 first trigger, 1024 continuous samples and bounded stale recovery PASS");
    puts("RT-02B steady configuration, stale sector and ADC completion races PASS");
}

/** Exercise both event orders and the protection fence at each transaction phase. */
static void check_steps(void)
{
    const MotorParameters limits={1u,300u,200u,20u*OPEN_MIN_INTERVAL_TICKS};
    calibration.version=1u;
    assert(motor_configure(&limits));
    for (unsigned scenario=0;scenario<5u;++scenario) {
        align_ready();
        assert(motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
        unsigned configs=stream_configurations, enables=fake.enable_calls;
        unsigned before=makes, writes=changes, discarded=step.discarded;
        for (unsigned n=0;n<(scenario ? 1u : 12u);++n) {
            uint8_t old=sector;
            pwm_boundary();
            assert(sampler.pending);
            event.tick=(int16_t)((int)(n%3u)*600-700);
            open_due=motor_clock()-37u;
            if (scenario==1u) { motor_request_stop(); break; }
            stop_on_break=scenario==2u;
            fail_on_make=scenario==4u;
            motor_commutation_timer();
            motor_commutation_timer();
            stop_on_break=fail_on_make=false;
            stop_high=true;
            if (scenario==2u || scenario==4u) break;
            assert(step.awaiting && step.discard && sector==(old+1u)%6u);
            assert(step.confirmed-step.due==37u && sampler.trigger.sector==old);
            if (scenario==3u) { motor_request_stop(); break; }
            adc_complete();
            assert(!frame_current && step.discarded==discarded+n+1u);
            pwm_boundary();
            adc_complete();
            assert(frame_current && frame.sector==sector && sample_usable());
            assert(configs==stream_configurations && fake.enable_calls==enables);
        }
        if (!scenario) {
            assert(makes-before==12u && changes-writes==6u);
            motor_request_stop();
        }
        motor_commutation_timer();
        motor_pwm_irq();
        assert(!fake.current.moe && fake.enable_calls==enables);
        if (scenario==4u) {
            assert(state==MOTOR_FAULT && Protection_GetState()==FAULT_LATCHED);
            fake.current.eif=0u;
            assert(motor_request_clear());
            motor_request_stop();
        } else assert(state==MOTOR_STOP);
    }
    /* Place the timer deadline just before wrap, service it just after. */
    uint32_t target=UINT32_MAX-2u*MOTOR_PWM_PERIOD_TICKS;
    while (motor_clock()!=target) {
        uint32_t left=target-motor_clock();
        clock_regs.VAL=(clock_regs.VAL-(left>0xffffffu ? 0xffffffu : left))&0xffffffu;
    }
    align_ready();
    assert(motor_request_open_loop(3u,OPEN_MIN_INTERVAL_TICKS));
    open_due=UINT32_MAX-1u;
    while (motor_clock()>target) {
        clock_regs.VAL=(clock_regs.VAL-1u)&0xffffffu;
    }
    motor_commutation_timer();
    assert(step.confirmed==0u && step.due==UINT32_MAX-1u && sector==4u);
    motor_request_stop();
    calibration.version=0u;
    puts("Adjacent TIMER1 12 steps, 6 sink changes, 12 discarded, 37 ticks injected, STOP/FAIL PASS");
}

static void check_voltage(void)
{
    const MotorParameters limits={1u,300u,200u,9600000u};
    const MotorAlignParameters align={3u,130u,240000u};
    MotorStartupRamp ramp={10u,16u,55u,155u,245u,10u};
    CurrentCalibration measured={2u,{{0,-1000},{0,1000},{0,1000}}};
    assert(state==MOTOR_STOP);
    measured.phase[1].microamps_per_code=0;
    assert(!motor_load_calibration(&measured));
    measured.phase[1].microamps_per_code=1000;
    assert(motor_load_calibration(&measured) && !motor_load_calibration(&measured));
    assert(!parameters.max_current_ma && !frame_current);
    fixture.measured=measured;
    assert(motor_configure(&limits) && motor_configure_align(&align));
    ramp.target_duty=301u;
    assert(!motor_configure_startup_ramp(&ramp));
    ramp.target_duty=245u;
    assert(motor_configure_startup_ramp(&ramp));
    assert(startup_voltage(100u,500u,65534u,65535u)==499u);
    align_ready();
    mock_gate=false;
    assert(!motor_request_auto_start());
    mock_gate=true;
    fixture.logic_only=true;
    assert(!motor_request_auto_start());
    fixture.logic_only=false;
    fixture.measured.phase[0].microamps_per_code=1000;
    assert(!motor_request_auto_start());
    fixture.measured=measured;
    for (unsigned i=0;i<2u;i++) {
        fixed_task_enable(&motor_tasks[i],&task_states[i],motor_clock(),false);
        fixed_task_enable(&motor_tasks[i],&task_states[i],motor_clock(),true);
    }
    assert(motor_request_auto_start());
    assert(!motor_load_calibration(&measured));
    unsigned previous=100u;
    bool rise=false,blend=false,accelerate=false,hold=false;
    for (unsigned n=0;n<4000u && active();++n) {
        auto_cycle();
        assert(applied_duty>=previous && applied_duty<=previous+5u && applied_duty<=245u);
        if (applied_duty>100u && applied_duty<130u) rise=true;
        if (applied_duty>130u && applied_duty<155u) blend=true;
        if (applied_duty>155u && applied_duty<245u) accelerate=true;
        if (state==MOTOR_OPEN_LOOP_READY && applied_duty==245u) hold=true;
        previous=applied_duty;
    }
    printf("voltage stages %u%u%u%u state=%u stop=%u detail=%u last=%u\n",
        rise,blend,accelerate,hold,state,stop_reason,stop_detail,previous);
    assert(rise && blend && accelerate && hold && state==MOTOR_STOP && stop_reason==STOP_STARTUP);
    puts("V03A measured profile mock, permit denial, duty 100->130->155->245, 10->16 Hz, hold timeout PASS");
}

int main(void)
{
    const MotorParameters limits={1u,300u,200u,192000u};
    DiagnosticSnapshot observed;
    assert(MOTOR_PWM_HALF_PERIOD_TICKS==1500 && MOTOR_PWM_PERIOD_TICKS==3001);
    assert(MOTOR_STAGE_LATEST==-256 && MOTOR_FRAME_MAX_AGE_TICKS==2u*MOTOR_PWM_PERIOD_TICKS);
    for (unsigned duty=100; duty<=500; ++duty) {
        int width=(int)motor_pwm_width(duty);
        int error=1000*width-(int)(MOTOR_PWM_PERIOD_TICKS*duty);
        assert(error>=-499 && error<=500 && width-width/2<=MOTOR_PWM_HALF_PERIOD_TICKS);
    }
    Fake_Qualified();
    Cbc_Init(&cbc,3u);
    assert(Protection_Init()==PROTECTION_OK);
    state=MOTOR_IDLE;
    irq_reject=true;
    assert(!start_sampling() && !realtime_enabled);
    irq_reject=false;
    calibration.version=1u;
    for (unsigned i=0;i<CURRENT_PHASES;++i) calibration.phase[i].microamps_per_code=1000;
    assert(start_sampling() && motor_configure(&limits));
    uint32_t lock_count=fake.enters;
    assert(snapshot(&observed));
    (void)motor_irq_stats();
    MotorSampleFault last_fault;
    assert(motor_sample_fault(&last_fault) && fake.enters==lock_count);
    preempt_read=motor_pwm_irq;
    assert(!snapshot(&observed));
    preempt_read=interrupt_sample_copy;
    assert(!snapshot(&observed));
    assert(snapshot(&observed));
    assert(frame.word==0x1230u && !observed.frame_current);
    frame.word=0;
#ifdef MOTOR_TIMING_TRACE
    check_trace();
#endif
    assert(motor_request_sector(0u,100u));
    assert(!motor_request_start());
    event=(LksCurrentPwmEvent){.tick=(400-MOTOR_PWM_HALF_PERIOD_TICKS),.boundary=true};
    motor_adc_irq();
    assert(event.boundary && pending && stages==0u);
    MotorWindowStats prior,after;
    assert(motor_window_stats(&prior));
    event.tick=MOTOR_STAGE_LATEST;
    motor_pwm_irq(); /* Obsolete boundary flag must not commit an update. */
    assert(pending && stages==0u);
    assert(motor_window_stats(&after) && after.expired==prior.expired+1u);
    stage_boundary();
    assert(stages==1u && fake_adc.IE!=0u);
    adc_complete();
    snapshot(&observed);
    assert(observed.frame_current && observed.frame.sector==0u && !observed.running);
    assert(motor_window_stats(&after) && after.armed==prior.armed+1u &&
           after.completed==prior.completed+1u && after.min_margin>0u);
    uint32_t saved_at=sample_at;
    sample_at=motor_clock()-MOTOR_FRAME_MAX_AGE_TICKS+1u;
    assert(sample_usable());
    assert(observed.frame.raw_mask==2u && observed.frame.valid_mask==2u);
    frame.word=200u<<4;
    sample_at=motor_clock();
    assert(sample_usable());
    frame.word=201u<<4;
    assert(!sample_usable());
    frame.word=(uint16_t)(-201*16);
    assert(!sample_usable());
    frame.word=0;
    sample_at=motor_clock()-MOTOR_FRAME_MAX_AGE_TICKS+1u;
    --sample_at;
    assert(!sample_usable() && snapshot(&observed) && !observed.frame_current);
    sample_at=saved_at;
    fake.current.hardware_qualified=0u;
    assert(!motor_request_start() && fake.enable_calls==0u);
    fake.current.hardware_qualified=1u;
    assert(motor_request_start() && state==MOTOR_STARTUP && fake.current.moe);
    assert(!motor_configure(&limits) && !motor_request_sector(1u,301u));
    assert(motor_startup_result(true) && state==MOTOR_RUN);
    assert(!motor_request_sector(1u,150u) && fake.current.moe);
    assert(snapshot(&observed) && observed.running && observed.frame_current);
    stop_high=false;
    pwm_boundary();
    assert(state==MOTOR_STOP && !fake.current.moe && fake.enable_calls==1u);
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
    assert(!motor_request_start() && fake.enable_calls==1u);
    invalid_sample=false;
    pwm_boundary();
    assert(sampler.pending && fake_adc.IE!=0u);
    adc_complete();
    assert(motor_request_start());
    fake.current.eif=FAKE_FAIL1;
    pwm_boundary();
    adc_complete();
    motor_state_task();
    assert(state==MOTOR_FAULT && !fake.current.moe && !motor_request_start());
    assert(snapshot(&observed) && !observed.frame_current && !observed.startup_current_valid);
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
    check_open_loop_on_clock();
    check_startup_encoding();
    check_auto_start();
    check_steps();
    check_alignment();
#ifdef MOTOR_TIMING_TRACE
    assert(motor_request_clear());
    diagnostic_init(snapshot,MOTOR_CLOCK_HZ);
    line_busy=true;
    request_bytes="MODE JUSTFLOAT\nSTOP\n";
    for (unsigned i=0;i<80u;++i) diagnostic_poll(0);
    assert(!*request_bytes && state==MOTOR_STOP && !fake.current.moe);
#endif
    motor_request_stop();
    check_continuous_races();
    if (state!=MOTOR_STOP) motor_request_stop();
    check_voltage();
    Fake_AssertBalanced();
    puts("Formal motor IRQ, STOP race, fault, sample snapshot and overrun PASS");
    return 0;
}

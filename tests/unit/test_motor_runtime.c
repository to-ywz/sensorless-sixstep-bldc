/* Real foreground scheduler with simulated timing, button and ADC events. */
#include <assert.h>
#include <stdio.h>
#define main firmware_entry
#include "../../firmware/application/motor_runtime.c"
#undef main
#include "protection_fake_platform.h"

static FakeSysTick clock_regs;
static bool start_high=true, stop_high=true, complete;
static LksCurrentPwmEvent event;
static unsigned stages;
#ifdef MOTOR_M5_RELEASE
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
#endif
FakeSysTick *fake_systick(void) { return &clock_regs; }
uint32_t GPIO_ReadInputDataBit(uint32_t port,uint32_t pin)
{
    assert(port==GPIO2);
    return pin==GPIO_Pin_11 ? start_high : stop_high;
}
void GPIO_PinAFConfig(uint32_t p,uint32_t n,uint32_t af) { (void)p;(void)n;(void)af; }
void GPIO_Init(uint32_t p,GPIO_InitTypeDef *g) { (void)p;(void)g; }
void GPIO_StructInit(GPIO_InitTypeDef *g) { *g=(GPIO_InitTypeDef){0}; }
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
#ifdef MOTOR_M5_RELEASE
    if (invalid_sample) frame->valid_mask=0u;
#endif
    return true;
}
#ifdef MOTOR_M5_RELEASE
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
    uint32_t stopped_samples=diag.sample_count;
    stop_high=true;
    pwm_boundary();
    motor_adc_irq();
    motor_poll();
    assert(state==MOTOR_STOP && diag.sample_count==stopped_samples);
    assert(motor_request_clear());
    assert(state==MOTOR_IDLE && !fake.current.moe && !motor_request_start());
    pwm_boundary();
    adc_complete();
    assert(diag.sample_count==stopped_samples+1u && !fake.current.moe);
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
    motor_poll();
    assert(state==MOTOR_STOP && task_states[0].overruns==1u);
    uint32_t reason, detail;
    motor_stop_status(&reason,&detail);
    assert(reason==STOP_SCHEDULER && detail==2u*STATE_PERIOD_TICKS);
    MotorOverrun frozen=motor_overrun_status();
    assert(frozen.valid && frozen.interval_ticks>=detail);
    motor_poll();
    assert(motor_overrun_status().interval_ticks==frozen.interval_ticks);
    Fake_AssertBalanced();
    puts("Formal motor IRQ, STOP race, fault, sample snapshot and overrun PASS");
    return 0;
}
#else
static void tick(uint32_t delta,int16_t phase,bool boundary)
{
    clock_regs.VAL=(clock_regs.VAL-delta)&0xffffffu;
    event.tick=phase;
    event.boundary=boundary;
    motor_poll();
}
int main(void)
{
    Fake_Qualified();
    assert(Protection_Init()==PROTECTION_OK);
    state=MOTOR_IDLE;
    adc_ready=true;
    start_high=false;
    tick(1000000u,0,false); /* Held at reset */
    assert(!pending);
    start_high=true;
    tick(1u,0,false);
    tick(960001u,0,false);
    start_high=false;
    tick(1u,0,false);
    tick(960001u,0,false);
    assert(pending && motor_reply==MOTOR_ACCEPTED);
    tick(10u,1,true); /* Old T0, wrong counter phase */
    assert(pending && !stages);
    tick(100u,-2000,true);
    assert(!pending && stages==1 && motor_applied_sector==0);
    complete=true;
    tick(2000u,10,false);
    assert(diag.frame_current);

    /* Future qualified startup, independent of today's blocked enable path. */
    state=MOTOR_STARTUP;
    event.tick=-2000;
    event.boundary=true;
    service_pwm();
    assert(state==MOTOR_STARTUP && diag.frame_current && sampler.pending);
    complete=true;
    event.tick=20;
    service_pwm();
    assert(diag.frame_current && !sampler.pending);
    state=MOTOR_RUN;
    tick(2400u,-2000,true);
    assert(state==MOTOR_RUN && diag.frame_current && sampler.pending);
    complete=true;
    tick(2200u,20,false);
    assert(state==MOTOR_RUN);
    state=MOTOR_STARTUP; /* zero startup timeout remains fail-closed */
    tick(2400u,-2000,true);
    assert(state==MOTOR_STOP);

    state=MOTOR_IDLE;
    motor_command=1;
    motor_debug_sector=3;
    motor_request_seq=1;
    tick(1u,0,false);
    assert(motor_ack_seq==1 && pending && stages==1);
    stop_high=false;
    tick(1u,-2000,true);
    assert(state==MOTOR_STOP && !pending && stages==1 && motor_reply==MOTOR_CANCELLED);
    stop_high=true;
    tick(1000000u,-2000,true);
    assert(stages==1 && state==MOTOR_STOP && fake.enable_calls==0);
    puts("Motor scheduler: debounced dry stage, late boundary, sampling, timeout and STOP PASS");
    return 0;
}

#endif

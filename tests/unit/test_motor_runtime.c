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
    frame->valid_mask=frame->raw_mask=timely ? 1u : 0u;
    return true;
}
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

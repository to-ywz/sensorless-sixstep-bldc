/** @file test_logic_start.c
 * Reuse Runtime's ISR fixture and the actual text parser, without a calibration.
 */
#define main motor_power_regression
#include "test_motor_runtime.c"
#undef main
static bool timer_ok=true;
static bool cutoff(void) { return timer_ok; }

static void send_line(const char *line,bool ok)
{
    query_trace(line);
    assert(strstr(reply_bytes,ok ? "OK" : "ERR MOTOR"));
}

int main(int argc,char **argv)
{
    assert(argc==2);
    const char *scenario=argv[1];
    bool timed=!strcmp(scenario,"timed");
    bool ramp_case=timed || !strcmp(scenario,"ramp");
    fixture=(BoardTrial){.logic_only=true,.max_ticks=7200000u,
        .max_permille=200u,.cutoff_armed=cutoff};
    Fake_Qualified();
    motor_runtime_init(NULL);
    assert(state==MOTOR_STOP && !fake.current.moe && !calibration.version);
    query_trace("VERSION\n");
    assert(strstr(reply_bytes,"V03-PWM16K-runr1-logic"));
    send_line("LIMITS 1 200 1 140\n",false);
    send_line("LIMITS 1 200 0 140\n",true);
    send_line(ramp_case ? "ALIGNCFG 3 105 10\n" : "ALIGNCFG 3 130 5\n",true);
    send_line(ramp_case ? "RAMP 8 10 50 110 120 10\n" : "RAMP 10 16 55 155 190 10\n",true);
    send_line("TIMING 4294967295 0\n",false);
    send_line("TIMING 0 4294967295\n",false);
    send_line("TIMING 0 0\n",true);
    send_line("IDLE\n",true);
    send_line("PWM 3 100\n",true);
    stage_boundary();
    send_line("AUTOSTART\n",false);
    adc_complete();
    DiagnosticSnapshot d;
    assert(sample_usable() && snapshot(&d) && !d.startup_current_valid && !d.frame.valid_mask);
    assert(!motor_load_calibration(&fixture.measured));
    no_record=true;
    send_line("AUTOSTART\n",false);
    no_record=false;
    fake.current.hardware_qualified=0;
    send_line("AUTOSTART\n",false);
    fake.current.hardware_qualified=1;
    timer_ok=false;
    send_line("AUTOSTART\n",false);
    timer_ok=true;
    fixture.logic_only=false;
    send_line("AUTOSTART\n",false);
    fixture.logic_only=true;
    send_line("START\n",false);
    assert(!fake.enable_calls);
    if (timed) {
        send_line("TIMING 300 0\n",true);
        send_line("AUTOSTART\n",false);
        assert(!fake.enable_calls);
        send_line("TIMING 5 0\n",true);
    }
    send_line("AUTOSTART\n",true);
    send_line("TIMING 0 0\n",false);
    assert(fake.current.moe && state==MOTOR_AUTO_ALIGN);
    bool reached=false;
    for(unsigned i=0; i<3400 && active(); i++){
        if(i==1800){
            if(!strcmp(scenario,"stop")) send_line("STOP\n",true);
            if(!strcmp(scenario,"fail")) fake.current.eif=FAKE_FAIL1;
            if(!strcmp(scenario,"loss")) fake.current.eif=MCPWM0_EIF_FAIL0_IF_BIT;
            if(!strcmp(scenario,"cutoff")) timer_ok=false;
            if(!strcmp(scenario,"saturated")) invalid_sample=true;
            if(!strcmp(scenario,"late")) finish_race=1u;
            if(!strcmp(scenario,"missing")) { pwm_boundary(); pwm_boundary(); }
        }
        if(active()) auto_cycle();
        if(state==MOTOR_OPEN_LOOP_READY && applied_duty==(ramp_case ? 120u : 190u)) reached=true;
        assert(!calibration.version && !frame.valid_mask);
    }
    assert(!active() && !fake.current.moe && makes>=(timed ? 5u : 6u));
    if(timed) assert(reached && stop_reason==STOP_HOLD_COMPLETE &&
        stop_detail>=5u*STARTUP_TICKS_PER_MS && stop_detail<6u*STARTUP_TICKS_PER_MS);
    else if(ramp_case || !strcmp(scenario,"hold")) assert(reached && stop_reason==STOP_STARTUP);
    else if(!strcmp(scenario,"stop")) assert(state==MOTOR_STOP);
    else if(!strcmp(scenario,"fail") || !strcmp(scenario,"loss") || !strcmp(scenario,"cutoff"))
        assert(state==MOTOR_FAULT && Protection_GetState()==FAULT_LATCHED);
    else assert(stop_reason==STOP_SAMPLING);
    mock_gate=timer_ok=true;
    motor_pwm_irq(); motor_adc_irq(); motor_commutation_timer();
    send_line("AUTOSTART\n",false);
    assert(!fake.current.moe && fake.enable_calls==1u);
    printf("LogicOnly %s: no calibration, %u adjacent changes, no restart PASS\n",scenario,makes);
    return 0;
}

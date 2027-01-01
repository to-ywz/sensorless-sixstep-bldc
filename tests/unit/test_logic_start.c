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
    fixture=(BoardTrial){.logic_only=true,.evidence_id=1,.max_ticks=9600000u,
        .max_permille=250u,.interlock_ok=mock_ok,.cutoff_armed=cutoff};
    Fake_Qualified();
    motor_runtime_init(NULL);
    assert(state==MOTOR_STOP && !fake.current.moe && !calibration.version);
    send_line("LIMITS 1 250 1 200\n",false);
    send_line("LIMITS 1 250 0 200\n",true);
    send_line("ALIGNCFG 3 130 5\n",true);
    send_line("RAMP 10 16 55 155 245 10\n",true);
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
    mock_gate=false;
    send_line("AUTOSTART\n",false);
    mock_gate=true;
    timer_ok=false;
    send_line("AUTOSTART\n",false);
    timer_ok=true;
    fixture.logic_only=false;
    send_line("AUTOSTART\n",false);
    fixture.logic_only=true;
    send_line("START\n",false);
    assert(!fake.enable_calls);
    send_line("AUTOSTART\n",true);
    assert(fake.current.moe && state==MOTOR_AUTO_ALIGN);
    bool reached=false;
    for(unsigned i=0; i<3400 && active(); i++){
        if(i==1800){
            if(!strcmp(scenario,"stop")) send_line("STOP\n",true);
            if(!strcmp(scenario,"fail")) fake.current.eif=FAKE_FAIL1;
            if(!strcmp(scenario,"loss")) mock_gate=false;
            if(!strcmp(scenario,"cutoff")) timer_ok=false;
            if(!strcmp(scenario,"saturated")) invalid_sample=true;
            if(!strcmp(scenario,"late")) finish_race=1u;
            if(!strcmp(scenario,"missing")) { pwm_boundary(); pwm_boundary(); }
        }
        if(active()) auto_cycle();
        if(state==MOTOR_OPEN_LOOP_READY && applied_duty==245u) reached=true;
        assert(!calibration.version && !frame.valid_mask);
    }
    assert(!active() && !fake.current.moe && makes>=6u);
    if(!strcmp(scenario,"hold")) assert(reached && stop_reason==STOP_STARTUP);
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

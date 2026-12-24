/* Host event-model test of the actual RT-02A handlers. */
#include <assert.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "lks32mc07x_lib.h"
#undef ADC0
static struct {uint32_t TRIG, IE, IF, CFG, DR;} adc;
#define ADC0 (&adc)
#define ADC_SF1_IF 1u
#define ADC_SERR_IF (1u<<5)
#define ADC_HERR_IF (1u<<6)
#define ADCx_CFG_FSM_RS_BIT (1u<<11)
#define ADC_TRIG_MCPWM0_T0 1u
#define MCPWM0_IF0_T0_IF_BIT 1u
#define MCPWM0_EIF_FAIL1_IF_BIT (1u<<5)
#define DAT0 0u
#define CHN0 0u
#define ADC_CHANNEL_2 2u
#define ADC_GAIN3V6 0u
uint32_t MCPWM0_IF0, MCPWM0_CNT0, MCPWM0_FAIL012;
static uint32_t MCPWM0_EIF, total_ticks;
static bool stop_input, inject_fail_on_clear;
static FakeSysTick clock;
FakeSysTick *fake_systick(void){return &clock;}
bool board_stop_pressed(void){return stop_input;}
static void ADC_ClearIRQFlag(void *dev,uint32_t flags)
{
    assert(dev==ADC0);
    adc.IF &= ~flags;
    if (inject_fail_on_clear) MCPWM0_EIF|=MCPWM0_EIF_FAIL1_IF_BIT;
}
static uint32_t ADC_GetConversionValue(void *dev,unsigned slot){assert(dev==ADC0 && slot==0);return adc.DR;}
static void ADC_CHN_GAIN_CFG(void *dev,unsigned slot,unsigned channel,unsigned gain)
{(void)dev;(void)slot;(void)channel;(void)gain;}
static int probe_entry(void);
#define main probe_entry
#include "../../firmware/tests/rt02a_adc_probe.c"
#undef main

static bool fail_stop;
static bool masked_pwm_source;
static bool carrier_on;
static bool checking_readback;
static ProtectionState protection_state;

bool lks_motor_pwm_boundary_irq(bool enable)
{
    assert(!enable && g_rt02a_adc.result<COMPLETE);
    masked_pwm_source=true;
    return true;
}

ProtectionResult Protection_RequestStop(void)
{
    assert(masked_pwm_source && g_rt02a_adc.result<COMPLETE);
    carrier_on=fail_stop;
    return fail_stop ? PROTECTION_IO_ERROR : PROTECTION_OK;
}

ProtectionResult Protection_Process(void)
{
    assert(masked_pwm_source && g_rt02a_adc.result<COMPLETE);
    if (MCPWM0_EIF & MCPWM0_EIF_FAIL1_IF_BIT) protection_state=FAULT_LATCHED;
    return protection_state==FAULT_LATCHED ? PROTECTION_FAULT : PROTECTION_OK;
}

ProtectionState Protection_GetState(void) { return protection_state; }

void LksProtection_Read(ProtectionSnapshot *stopped)
{
    assert(checking_readback && g_rt02a_adc.result<COMPLETE);
    *stopped=(ProtectionSnapshot){.mcpwm_readable=1, .raw_valid=1, .eif=MCPWM0_EIF,
        .tclk=carrier_on ? MCPWM0_TCLK_BASE_CNT0_EN_BIT : 0u};
}

static void reset(void)
{
    adc.TRIG=0;
    adc.IE=1;
    adc.IF=adc.CFG=0;
    MCPWM0_EIF=MCPWM0_FAIL012=0;
    stop_input=inject_fail_on_clear=false;
    protection_state=DISARMED;
    fail_stop=masked_pwm_source=false;
    carrier_on=checking_readback=true;
    result=WAIT_BOUNDARY;
    g_rt02a_adc=(Rt02aEvidence){.irq_min_phase=UINT32_MAX};
    total_ticks=3;
}

static void boundary(void)
{
    clock.VAL=(0u-total_ticks)&TIME_MASK;
    total_ticks+=MOTOR_PWM_PERIOD_TICKS;
    MCPWM0_CNT0=(uint16_t)-MOTOR_PWM_HALF_PERIOD_TICKS;
    MCPWM0_IF0=MCPWM0_IF0_T0_IF_BIT;
    motor_pwm_irq();
    /* Plain C register assignment cannot emulate the PWM W1C bus. */
    MCPWM0_IF0=0;
}

static void conversion(uint32_t flags)
{
    MCPWM0_CNT0=240;
    adc.DR=0x3450;
    adc.IF=flags;
    motor_adc_irq();
}

int main(void)
{
    reset();
    (void)&probe_entry;
    for (unsigned n=1;n<=RUN_PERIODS;n++) {
        boundary();
        assert(result==OBSERVING && adc.TRIG==ADC_TRIG_MCPWM0_T0);
        if (n % RT02A_TRIGGER_DIV==0) conversion(ADC_SF1_IF);
    }
    boundary();
    assert(result==COMPLETE && !adc.TRIG && !adc.IE);
    assert(g_rt02a_adc.samples==RUN_PERIODS/RT02A_TRIGGER_DIV);
    assert(g_rt02a_adc.elapsed_ticks==RUN_PERIODS*MOTOR_PWM_PERIOD_TICKS);
    assert(g_rt02a_adc.result<COMPLETE);
    Rt02aEvidence frozen=g_rt02a_adc;
    conversion(ADC_SF1_IF);
    boundary();
    Rt02aEvidence after=g_rt02a_adc;
    assert(memcmp(&frozen,&after,sizeof frozen)==0);
    /* A pending post-stop conversion is captured separately, invalidating success. */
    finalize_probe(true);
    assert(g_rt02a_adc.result==BAD_ADC && g_rt02a_adc.reason==COMPLETE);
    assert(g_rt02a_adc.stop_confirmed && g_rt02a_adc.shutdown_adc_flags==ADC_SF1_IF);
    frozen=g_rt02a_adc;
    conversion(ADC_HERR_IF);
    boundary();
    finalize_probe(true);
    after=g_rt02a_adc;
    assert(memcmp(&frozen,&after,sizeof frozen)==0);

    reset(); stop_probe(COMPLETE); finalize_probe(true);
    assert(g_rt02a_adc.result==COMPLETE && g_rt02a_adc.stop_confirmed);
    reset(); stop_probe(COMPLETE); fail_stop=true; finalize_probe(true);
    assert(g_rt02a_adc.result==SHUTDOWN_FAILED && !g_rt02a_adc.stop_confirmed);
    reset(); stop_probe(COMPLETE); adc.CFG=ADCx_CFG_FSM_RS_BIT; finalize_probe(true);
    assert(g_rt02a_adc.result==SHUTDOWN_FAILED && !g_rt02a_adc.stop_confirmed);
    reset(); stop_probe(COMPLETE); MCPWM0_EIF=MCPWM0_EIF_FAIL1_IF_BIT; finalize_probe(true);
    assert(g_rt02a_adc.result==HW_FAULT && g_rt02a_adc.final_eif==MCPWM0_EIF_FAIL1_IF_BIT);
    reset(); stop_probe(COMPLETE); inject_fail_on_clear=true; finalize_probe(true);
    assert(g_rt02a_adc.stop_status==PROTECTION_OK && g_rt02a_adc.stop_confirmed &&
           g_rt02a_adc.final_protection_status==PROTECTION_FAULT &&
           g_rt02a_adc.final_protection_state==FAULT_LATCHED &&
           g_rt02a_adc.final_eif==MCPWM0_EIF_FAIL1_IF_BIT && g_rt02a_adc.result==HW_FAULT);
    reset(); protection_state=FAULT_LATCHED; stop_probe(COMPLETE); finalize_probe(true);
    assert(g_rt02a_adc.final_eif==0 && g_rt02a_adc.result==HW_FAULT);
    reset(); result=SETUP_FAILED; finalize_probe(false);
    assert(g_rt02a_adc.result==SHUTDOWN_FAILED && g_rt02a_adc.reason==SETUP_FAILED);

    reset();
    boundary();
    if (RT02A_TRIGGER_DIV==2) boundary();
    conversion(ADC_SF1_IF);
    conversion(ADC_SF1_IF);
    assert(result==BAD_SLOT && g_rt02a_adc.samples==1 && !adc.TRIG);

    reset();
    boundary();
    if (RT02A_TRIGGER_DIV==2) boundary();
    boundary();
    assert(result==MISSING_SAMPLE && !adc.TRIG);

    reset(); boundary(); conversion(ADC_SF1_IF|ADC_HERR_IF);
    assert(result==BAD_ADC && g_rt02a_adc.samples==0 && !adc.TRIG);
    reset(); boundary(); stop_input=true; conversion(ADC_SF1_IF);
    assert(result==STOPPED && g_rt02a_adc.samples==0 && !adc.TRIG);
    reset(); boundary(); MCPWM0_EIF=MCPWM0_EIF_FAIL1_IF_BIT; conversion(ADC_SF1_IF);
    assert(result==HW_FAULT && g_rt02a_adc.samples==0 && !adc.TRIG);
    reset(); boundary(); total_ticks+=MOTOR_PWM_PERIOD_TICKS; boundary();
    assert(result==BAD_BOUNDARY && !adc.TRIG);
    printf("RT-02A div %u: %u periods, %u modeled samples, wrap, shutdown and freeze PASS\n",
           RT02A_TRIGGER_DIV,RUN_PERIODS,RUN_PERIODS/RT02A_TRIGGER_DIV);
}

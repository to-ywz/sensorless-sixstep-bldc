/** @file rt02a_adc_probe.c
 * @brief Standalone fixed-phase ADC observer for Motor Control wiring.
 * The test has no run command and exposes only post-run Watch evidence.
 */
#include "lks32mc07x_lib.h"
#include "board_init.h"
#include "../platform/lks32mc071/lks_motor_pwm.h"
#include "../platform/lks32mc071/lks_current_sample.h"
#include "../application/protection/protection_manager.h"

#ifndef RT02A_TRIGGER_DIV
#error Use the RT-02A offline build script
#endif
#if RT02A_TRIGGER_DIV != 1 && RT02A_TRIGGER_DIV != 2
#error Unsupported trigger divisor
#endif

enum { RUN_PERIODS=32768, CHECK_TICKS=48000, TIMEOUT_CHECKS=3000 };
enum { WAIT_BOUNDARY, OBSERVING, COMPLETE, STOPPED, HW_FAULT, BAD_BOUNDARY,
       BAD_ADC, BAD_SLOT, MISSING_SAMPLE, TIMEOUT, SETUP_FAILED, SHUTDOWN_FAILED };
#define SAMPLE_FLAGS (ADC_SF1_IF | ADC_HERR_IF | ADC_SERR_IF)
#define TIME_MASK 0xffffffu

typedef struct {
    uint32_t divider, period_ticks, expected, boundaries, adc_irqs, samples;
    uint32_t pwm_max_ticks, adc_max_ticks, irq_min_phase, irq_max_phase;
    uint32_t adc_end_max_phase, last_flags, last_raw_word, elapsed_ticks;
    uint32_t reason, stop_status, stop_confirmed, shutdown_adc_flags;
    uint32_t final_adc_trig, final_adc_ie, final_adc_cfg, final_adc_if;
    uint32_t final_mcpwm_readable, final_fail012, final_tclk, final_eif;
    uint32_t final_hardware_qualified, final_protection_status, final_protection_state;
    uint32_t final_raw_valid, final_raw, result;
} Rt02aEvidence;

/* Only foreground publishes the terminal result after freezing all evidence. */
volatile Rt02aEvidence g_rt02a_adc;
static volatile uint32_t result;
static uint32_t boundary_tick;
static bool sampled;

static uint32_t since(uint32_t tick)
{
    return (tick-SysTick->VAL)&TIME_MASK;
}

static void stop_probe(uint32_t reason)
{
    if (result>=COMPLETE) return;
    result=reason;
    ADC0->TRIG=0;
    ADC0->IE=0;
    __DSB();
}

static bool unsafe(void)
{
    if (board_stop_pressed()) {
        stop_probe(STOPPED);
        return true;
    }
    if ((MCPWM0_EIF & MCPWM0_EIF_FAIL1_IF_BIT) ||
        (MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT)) {
        stop_probe(HW_FAULT);
        return true;
    }
    return false;
}

void motor_pwm_irq(void)
{
    uint32_t start=SysTick->VAL;
    if (!(MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT)) return;
    int16_t phase=(int16_t)MCPWM0_CNT0;
    MCPWM0_IF0=MCPWM0_IF0_T0_IF_BIT;
    if (result>=COMPLETE || unsafe()) return;
    if (phase < -MOTOR_PWM_HALF_PERIOD_TICKS || phase>=MOTOR_STAGE_LATEST) {
        stop_probe(BAD_BOUNDARY);
        return;
    }
    if (result==WAIT_BOUNDARY) {
        result=OBSERVING;
        ADC0->TRIG=ADC_TRIG_MCPWM0_T0;
    } else {
        uint32_t interval=(boundary_tick-start)&TIME_MASK;
        if (interval>=MOTOR_PWM_PERIOD_TICKS+MOTOR_PWM_HALF_PERIOD_TICKS ||
            interval<=MOTOR_PWM_HALF_PERIOD_TICKS) {
            stop_probe(BAD_BOUNDARY);
            return;
        }
        g_rt02a_adc.elapsed_ticks+=interval;
        if ((g_rt02a_adc.boundaries % RT02A_TRIGGER_DIV == 0u) != sampled) {
            stop_probe(MISSING_SAMPLE);
            return;
        }
        if (g_rt02a_adc.boundaries==RUN_PERIODS) {
            stop_probe(COMPLETE);
            return;
        }
    }
    boundary_tick=start;
    ++g_rt02a_adc.boundaries;
    sampled=false;
    uint32_t ticks=since(start);
    if (ticks>g_rt02a_adc.pwm_max_ticks) g_rt02a_adc.pwm_max_ticks=ticks;
}

void motor_adc_irq(void)
{
    uint32_t start=SysTick->VAL;
    uint32_t flags=ADC0->IF & SAMPLE_FLAGS;
    if (result>=COMPLETE) return;
    g_rt02a_adc.last_flags=flags;
    ++g_rt02a_adc.adc_irqs;
    if (unsafe()) return;
    if (flags!=ADC_SF1_IF || (ADC0->CFG & ADCx_CFG_FSM_RS_BIT)) {
        stop_probe(BAD_ADC);
        return;
    }
    int16_t phase=(int16_t)MCPWM0_CNT0;
    uint32_t word=ADC_GetConversionValue(ADC0,DAT0);
    ADC_ClearIRQFlag(ADC0,ADC_SF1_IF);
    __DSB();
    int16_t end_phase=(int16_t)MCPWM0_CNT0;
    if (result!=OBSERVING || sampled || g_rt02a_adc.boundaries % RT02A_TRIGGER_DIV ||
        phase<0 || end_phase<phase || (MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT)) {
        stop_probe(BAD_SLOT);
        return;
    }
    if (unsafe()) return;
    sampled=true;
    g_rt02a_adc.last_raw_word=word;
    if ((uint32_t)phase<g_rt02a_adc.irq_min_phase) g_rt02a_adc.irq_min_phase=(uint32_t)phase;
    if ((uint32_t)phase>g_rt02a_adc.irq_max_phase) g_rt02a_adc.irq_max_phase=(uint32_t)phase;
    if ((uint32_t)end_phase>g_rt02a_adc.adc_end_max_phase)
        g_rt02a_adc.adc_end_max_phase=(uint32_t)end_phase;
    ++g_rt02a_adc.samples;
    uint32_t ticks=since(start);
    if (ticks>g_rt02a_adc.adc_max_ticks) g_rt02a_adc.adc_max_ticks=ticks;
}

static void stop_from_foreground(uint32_t reason)
{
    NVIC_DisableIRQ(MCPWM0_IRQn);
    NVIC_DisableIRQ(ADC0_IRQn);
    __DSB();
    stop_probe(reason);
}

/** Drain an in-flight conversion and collect final register evidence in foreground. */
static void finalize_probe(bool adc_initialized)
{
    NVIC_DisableIRQ(MCPWM0_IRQn);
    NVIC_DisableIRQ(ADC0_IRQn);
    __DSB();
    if (g_rt02a_adc.result>=COMPLETE) return;

    ProtectionSnapshot stopped;
    bool pwm_irq_off=lks_motor_pwm_boundary_irq(false);
    g_rt02a_adc.stop_status=Protection_RequestStop();

    bool adc_off=false;
    if (adc_initialized) {
        ADC0->TRIG=0;
        ADC0->IE=0;
        __DSB();
        /* Bound the drain even if the peripheral or timebase stops. */
        for (unsigned remaining=4096; remaining && (ADC0->CFG & ADCx_CFG_FSM_RS_BIT); --remaining) {}
        g_rt02a_adc.shutdown_adc_flags=ADC0->IF & SAMPLE_FLAGS;
        ADC_ClearIRQFlag(ADC0,g_rt02a_adc.shutdown_adc_flags);
        __DSB();
        for (unsigned remaining=256; remaining && (ADC0->IF & SAMPLE_FLAGS); --remaining) {}
        g_rt02a_adc.final_adc_trig=ADC0->TRIG;
        g_rt02a_adc.final_adc_ie=ADC0->IE;
        g_rt02a_adc.final_adc_cfg=ADC0->CFG;
        g_rt02a_adc.final_adc_if=ADC0->IF;
        adc_off=!g_rt02a_adc.final_adc_trig && !g_rt02a_adc.final_adc_ie &&
            !(g_rt02a_adc.final_adc_cfg & ADCx_CFG_FSM_RS_BIT) &&
            !(g_rt02a_adc.final_adc_if & SAMPLE_FLAGS);
    }
    NVIC_ClearPendingIRQ(ADC0_IRQn);
    NVIC_ClearPendingIRQ(MCPWM0_IRQn);

    /* Recheck after the ADC drain so a fault arriving during shutdown is latched. */
    g_rt02a_adc.final_protection_status=Protection_Process();
    g_rt02a_adc.final_protection_state=Protection_GetState();
    LksProtection_Read(&stopped);
    g_rt02a_adc.final_mcpwm_readable=stopped.mcpwm_readable;
    g_rt02a_adc.final_fail012=stopped.fail012;
    g_rt02a_adc.final_eif=stopped.eif;
    g_rt02a_adc.final_tclk=stopped.tclk;
    g_rt02a_adc.final_hardware_qualified=stopped.hardware_qualified;
    g_rt02a_adc.final_raw_valid=stopped.raw_valid;
    g_rt02a_adc.final_raw=stopped.raw;

    g_rt02a_adc.reason=result;
    g_rt02a_adc.stop_confirmed=adc_off && pwm_irq_off && stopped.mcpwm_readable &&
        g_rt02a_adc.stop_status!=PROTECTION_IO_ERROR &&
        !stopped.moe && !(stopped.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT) &&
        !stopped.hardware_qualified;
    uint32_t terminal=result;
    if (!g_rt02a_adc.stop_confirmed) terminal=SHUTDOWN_FAILED;
    else if (terminal==COMPLETE) {
        if (g_rt02a_adc.stop_status!=PROTECTION_OK ||
            g_rt02a_adc.final_protection_status!=PROTECTION_OK ||
            g_rt02a_adc.final_protection_state!=DISARMED ||
            !stopped.raw_valid || stopped.raw ||
            (stopped.eif & MCPWM0_EIF_FAIL1_IF_BIT)) terminal=HW_FAULT;
        else if (board_stop_pressed()) terminal=STOPPED;
        else if (g_rt02a_adc.shutdown_adc_flags) terminal=BAD_ADC;
    }
    __DMB();
    g_rt02a_adc.result=terminal;
}

int main(void)
{
    LksCurrentSampler adc_init={0};
    ProtectionSnapshot protection;
    board_init_safe();
    board_stop_init();
    SysTick->LOAD=TIME_MASK;
    SysTick->VAL=0;
    SysTick->CTRL=SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    g_rt02a_adc.divider=RT02A_TRIGGER_DIV;
    g_rt02a_adc.period_ticks=MOTOR_PWM_PERIOD_TICKS;
    g_rt02a_adc.expected=RUN_PERIODS/RT02A_TRIGGER_DIV;
    g_rt02a_adc.irq_min_phase=UINT32_MAX;
    bool adc_initialized=false;
    if (Protection_Init()!=PROTECTION_OK) result=SETUP_FAILED;
    else {
        LksProtection_Read(&protection);
        lks_current_init(&adc_init,0);
        adc_initialized=true;
        if (protection.hardware_qualified || protection.moe || adc_init.needs_idle_init)
            stop_probe(SETUP_FAILED);
        else if (!unsafe()) {
            ADC_CHN_GAIN_CFG(ADC0,CHN0,ADC_CHANNEL_2,ADC_GAIN3V6);
            ADC0->CFG=(ADC0->CFG & ~(15u<<4)) | ((RT02A_TRIGGER_DIV-1u)<<4);
            lks_current_clear_pwm_events();
            NVIC_ClearPendingIRQ(MCPWM0_IRQn);
            NVIC_ClearPendingIRQ(ADC0_IRQn);
            NVIC_SetPriority(MCPWM0_IRQn,0);
            NVIC_SetPriority(ADC0_IRQn,0);
            ADC0->IE=ADC_SF1_IE | ADC_HERR_IE | ADC_SERR_IE;
            if (lks_motor_pwm_boundary_irq(true) && lks_motor_pwm_start_carrier()) {
                NVIC_EnableIRQ(ADC0_IRQn);
                NVIC_EnableIRQ(MCPWM0_IRQn);
                uint32_t tick=SysTick->VAL, checks=0;
                while (result<COMPLETE) {
                    if (since(tick)<CHECK_TICKS) continue;
                    tick=SysTick->VAL;
                    if (board_stop_pressed()) stop_from_foreground(STOPPED);
                    else if (Protection_Process()!=PROTECTION_OK) stop_from_foreground(HW_FAULT);
                    if (++checks==TIMEOUT_CHECKS) stop_from_foreground(TIMEOUT);
                }
            } else stop_probe(SETUP_FAILED);
        }
    }
    finalize_probe(adc_initialized);
    for (;;) {}
    return 0;
}

#include "lks_current_sample.h"
#ifndef LKS_BENCH_BUILD
#include "../../motor/commutation/sixstep_table.h"
#endif
#include "lks32mc07x_lib.h"
#ifndef LKS_BENCH_BUILD
#include "lks_clock.h"
#define sample_clock lks_clock_now
#else
#include "bench_sixstep_output.h"
#define sample_clock bench_sixstep_clock
#endif

#define SAMPLE_ADC_FLAGS (ADC_SF1_IF | ADC_HERR_IF | ADC_SERR_IF)
#define ADC_CLEAR_BUS_CYCLES 20u
#define ADC_STATIC_TIMEOUT_TICKS 4800u

volatile LksCurrentDebug g_m3_adc_debug;
#define PWM_SAMPLE_FLAGS (MCPWM0_IF0_T0_IF_BIT | MCPWM0_IF0_TMR0_IF_BIT)

static bool adc_idle(void)
{
    return (ADC0->CFG & ADCx_CFG_FSM_RS_BIT) == 0u;
}

static void close_trigger(LksCurrentSampler *sampler)
{
    ADC0->TRIG = 0;
    sampler->trigger_closed_at = sample_clock();
    sampler->boundary_at_close = (MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT) != 0u;
    sampler->trigger_closed = true;
}

bool lks_current_close_if_ready(LksCurrentSampler *sampler)
{
    uint32_t flags = ADC0->IF;
    if ((flags & (ADC_HERR_IF | ADC_SERR_IF)) == 0u &&
        ((flags & ADC_SF1_IF) == 0u || !adc_idle())) {
        return false;
    }
    close_trigger(sampler);
    return true;
}

static bool clear_adc_flags(void)
{
    ADC_ClearIRQFlag(ADC0, SAMPLE_ADC_FLAGS);
    /* Allow the write-one-to-clear operation to cross the ADC clock domain. */
#if !defined(LKS_BENCH_BUILD) && !defined(MOTOR_U_CMP_DIAG)
    uint32_t start=SysTick->VAL;
    unsigned attempts=64u;
    while (((start-SysTick->VAL)&0xffffffu)<ADC_CLEAR_BUS_CYCLES) {
        if (--attempts==0u) return false;
    }
#else
    uint32_t start=sample_clock();
    while ((uint32_t)(sample_clock() - start) < ADC_CLEAR_BUS_CYCLES) {}
#endif
    return adc_idle() && (ADC0->IF & SAMPLE_ADC_FLAGS) == 0u;
}

void lks_current_cancel(LksCurrentSampler *sampler)
{
    ADC0->TRIG = 0;
#ifndef LKS_BENCH_BUILD
    ADC0->IE = 0;
#endif
    sampler->streaming = false;
    sampler->pending = false;
    sampler->needs_idle_init = true;
}

bool lks_current_recover(LksCurrentSampler *sampler)
{
    if (sampler->pending) {
        return false;
    }
    ADC0->TRIG = 0;
    if (!adc_idle()) {
        ADC0->CFG |= ADCx_CFG_FSM_RS_BIT;
        return false;
    }
    sampler->needs_idle_init = !clear_adc_flags();
    return !sampler->needs_idle_init;
}

LksCurrentPwmEvent lks_current_pwm_event(void)
{
    LksCurrentPwmEvent event;
    uint32_t flags = MCPWM0_IF0;
    int32_t tick = MCPWM0_CNT0 & 0xffffu;
    event.tick = (int16_t)(tick >= 32768 ? tick - 65536 : tick);
    event.boundary = (flags & MCPWM0_IF0_T0_IF_BIT) != 0u;
    event.compare = (flags & MCPWM0_IF0_TMR0_IF_BIT) != 0u;
    return event;
}

void lks_current_ack_pwm_event(LksCurrentPwmEvent event)
{
    MCPWM0_IF0=(event.boundary ? MCPWM0_IF0_T0_IF_BIT : 0u) |
               (event.compare ? MCPWM0_IF0_TMR0_IF_BIT : 0u);
}

void lks_current_clear_pwm_events(void)
{
    MCPWM0_IF0 = PWM_SAMPLE_FLAGS;
}

void lks_current_init(LksCurrentSampler *sampler, int16_t compare_tick)
{
    ADC_InitTypeDef config = {0};

    g_m3_adc_debug = (LksCurrentDebug){0};
    ADC_StructInit(&config);
    ADC_Init(ADC0, &config);
    sampler->pending = false;
    sampler->needs_idle_init = !clear_adc_flags();
    sampler->streaming = false;

    MCPWM0_PRT = 0xDEADu;
    MCPWM0_TMR0 = (uint16_t)compare_tick;
    MCPWM0_UPDATE = MCPWM0_UPDATE_TMR0_UPDATE_BIT;
    MCPWM0_PRT = 0xCAFEu;

}

static bool arm_sample(LksCurrentSampler *sampler, uint32_t cycle, uint8_t sector,
                       bool in_window, const CurrentCalibration *calibration,
                       bool software_trigger)
{
    static const uint8_t channels[CURRENT_PHASES] = {
        ADC_CHANNEL_2, ADC_CHANNEL_1, ADC_CHANNEL_0
    };
    uint8_t phase;

    if (sampler->pending || sampler->needs_idle_init) {
        return false;
    }

    sampler->trigger = current_trigger(cycle, sector, in_window, false, calibration);
    sampler->pending = true;
    sampler->trigger_closed = false;
    if (!in_window) {
        return true;
    }
    for (phase = 0; phase < CURRENT_PHASES; ++phase) {
        if (sampler->trigger.phase_mask & (1u << phase)) {
#if !defined(LKS_BENCH_BUILD) && !defined(MOTOR_U_CMP_DIAG)
            /* Finish or recovery already requested the clear. Rearm only after
             * fresh readback confirms idle and no stale completion or error. */
            bool ready=adc_idle() && (ADC0->IF & SAMPLE_ADC_FLAGS)==0u;
#else
            bool ready=adc_idle() && clear_adc_flags();
#endif
            if (!ready) {
                sampler->pending = false;
                sampler->needs_idle_init = true;
                return false;
            }
            ADC_CHN_GAIN_CFG(ADC0, CHN0, channels[phase], ADC_GAIN3V6);
            if (software_trigger) {
                ADC_SoftTrgEN(ADC0, ENABLE);
            } else {
                ADC0->TRIG = ADC_TRIG_MCPWM0_T0;
            }
        }
    }
    return true;
}

bool lks_current_arm(LksCurrentSampler *sampler, uint32_t cycle, uint8_t sector,
                     bool in_window, const CurrentCalibration *calibration)
{
    return arm_sample(sampler, cycle, sector, in_window, calibration, false);
}

#ifndef LKS_BENCH_BUILD
/** Check for an undrained conversion while the hardware trigger is gated. */
bool lks_current_stream_ready(void)
{
    if (!adc_idle()) return false;
    uint32_t stale=ADC0->IF & SAMPLE_ADC_FLAGS;
    if (!stale) return true;
    ADC_ClearIRQFlag(ADC0,stale);
    return false;
}

static const uint8_t stream_channels[CURRENT_PHASES] = {
    ADC_CHANNEL_2, ADC_CHANNEL_1, ADC_CHANNEL_0
};

bool lks_current_stream_prepare(LksCurrentSampler *sampler, uint8_t sector,
                                const CurrentCalibration *calibration)
{
    SixstepState phases;
    if (!sixstep_get(sector,&phases) || sampler->pending || sampler->streaming ||
        !lks_current_stream_ready()) return false;
    sampler->trigger=current_trigger(0u,sector,true,false,calibration);
    ADC_CHN_GAIN_CFG(ADC0,CHN0,stream_channels[phases.sink_phase],ADC_GAIN3V6);
    ++g_m3_adc_debug.stream_preparations;
    ++g_m3_adc_debug.stream_channel_writes;
    sampler->needs_idle_init=false;
    return true;
}

bool lks_current_stream_select(LksCurrentSampler *sampler, uint8_t sector, uint8_t sink)
{
    if (sink>=CURRENT_PHASES || sector>=6u || sampler->pending || !adc_idle()) return false;
    uint8_t mask=(uint8_t)(1u<<sink);
    if (mask!=sampler->trigger.phase_mask) {
        /* Slot zero uses the low nibble. Gain is fixed at carrier startup. */
        ADC0->CHN0=(ADC0->CHN0 & ~ADCx_CHN0_PDS0_MASK) | stream_channels[sink];
        ++g_m3_adc_debug.stream_channel_writes;
    }
    /* Only publish the new owner after channel readback, before TADC. */
    if ((ADC0->CHN0 & ADCx_CHN0_PDS0_MASK)!=stream_channels[sink]) return false;
    sampler->trigger.phase_mask=mask;
    sampler->trigger.sector=sector;
    return true;
}

bool lks_current_stream_read(LksCurrentSampler *sampler, uint16_t *word)
{
    uint32_t flags=ADC0->IF;
    bool idle=adc_idle();
    bool ready=idle && (flags & SAMPLE_ADC_FLAGS)==ADC_SF1_IF;
    if (ready) *word=(uint16_t)ADC0->DAT0;
    ADC_ClearIRQFlag(ADC0,SAMPLE_ADC_FLAGS);
    sampler->pending=false;
    g_m3_adc_debug.pwm_cycle=sampler->trigger.pwm_cycle;
    g_m3_adc_debug.sector=sampler->trigger.sector;
    g_m3_adc_debug.adc_flags=flags;
    g_m3_adc_debug.adc_idle=idle;
    g_m3_adc_debug.attributed=true;
    ++g_m3_adc_debug.finish_count;
    return ready;
}

void lks_current_stream_enable(LksCurrentSampler *sampler)
{
    sampler->streaming=true;
    NVIC_ClearPendingIRQ(ADC0_IRQn);
    ADC0->IE=ADC_SF1_IE | ADC_HERR_IE | ADC_SERR_IE;
    ADC0->TRIG=ADC_TRIG_MCPWM0_T0;
}

#endif

bool lks_current_finish(LksCurrentSampler *sampler, uint32_t now_cycle,
                        bool before_next_compare, CurrentSampleFrame *frame)
{
    uint16_t words[CURRENT_PHASES] = {0};
    uint8_t received = 0;

    if (!sampler->pending) {
        return false;
    }
    if (sampler->trigger.in_window && sampler->trigger.phase_mask != 0) {
        uint32_t flags;
        uint8_t phase;
        bool idle;

        if (!sampler->streaming && !sampler->trigger_closed) {
            close_trigger(sampler);
        }
        flags = ADC0->IF;
        idle = adc_idle();
        if (before_next_compare && idle && (flags & SAMPLE_ADC_FLAGS) == ADC_SF1_IF) {
            for (phase = 0; phase < CURRENT_PHASES; ++phase) {
                if (sampler->trigger.phase_mask & (1u << phase)) {
                    words[phase] = (uint16_t)ADC_GetConversionValue(ADC0, DAT0);
                }
            }
            received = sampler->trigger.phase_mask;
        } else {
            /* An unfinished conversion could still publish after the trigger is masked. */
            sampler->needs_idle_init = true;
        }
        ADC_ClearIRQFlag(ADC0, SAMPLE_ADC_FLAGS);
        g_m3_adc_debug.pwm_cycle = sampler->trigger.pwm_cycle;
        g_m3_adc_debug.sector = sampler->trigger.sector;
        g_m3_adc_debug.attributed = before_next_compare;
        g_m3_adc_debug.adc_flags = flags;
        g_m3_adc_debug.adc_idle = idle;
        ++g_m3_adc_debug.finish_count;
    }
    *frame = current_sample(&sampler->trigger, words, received, false, now_cycle, 1u);
    sampler->pending = false;
    return true;
}

bool lks_current_sample_stopped(LksCurrentSampler *sampler, uint8_t sector,
                                const CurrentCalibration *calibration,
                                CurrentSampleFrame *frame)
{
    uint32_t start;
    bool ready = false;

    if (sector >= 6u || !lks_current_recover(sampler) ||
        !arm_sample(sampler, 0, sector, true, calibration, true)) {
        return false;
    }

    start = sample_clock();
    while ((uint32_t)(sample_clock() - start) < ADC_STATIC_TIMEOUT_TICKS) {
        if (lks_current_close_if_ready(sampler)) {
            ready = true;
            break;
        }
    }
    return lks_current_finish(sampler, 0, ready, frame);
}

#ifdef MOTOR_U_CMP_DIAG
void lks_knob_init(void)
{
    GPIO_InitTypeDef gpio;
    ADC_InitTypeDef adc={0};
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_5;
    gpio.GPIO_Mode=GPIO_Mode_ANA;
    GPIO_PinAFConfig(GPIO0,GPIO_PinSource_5,AF0_GPIO);
    GPIO_Init(GPIO0,&gpio);
    ADC_StructInit(&adc);
    ADC_Init(ADC0,&adc);
    ADC0->TRIG=0;
}

bool lks_knob_read(uint16_t *position)
{
    uint32_t start;
    int16_t raw;
    if (!position || !clear_adc_flags()) return false;
    ADC_CHN_GAIN_CFG(ADC0,CHN0,ADC_CHANNEL_9,ADC_GAIN3V6);
    ADC_SoftTrgEN(ADC0,ENABLE);
    start=sample_clock();
    while (!(ADC0->IF & ADC_SF1_IF) || !adc_idle()) {
        if ((ADC0->IF & (ADC_HERR_IF | ADC_SERR_IF)) ||
            sample_clock()-start>=ADC_STATIC_TIMEOUT_TICKS) {
            ADC0->TRIG=0;
            ADC0->CFG |= ADCx_CFG_FSM_RS_BIT;
            return false;
        }
    }
    ADC0->TRIG=0;
    if (ADC0->IF & (ADC_HERR_IF | ADC_SERR_IF)) return false;
    raw=current_decode_adc((uint16_t)ADC_GetConversionValue(ADC0,DAT0),false);
    *position=raw>0 ? (uint16_t)raw : 0u;
    return true;
}
#endif

/** @file lks_motor_pwm.c
 *  @brief Formal MCPWM staging and carrier timing. MOE belongs to Protection.
 */
#include "lks32mc07x_lib.h"
#include "lks_motor_pwm.h"
#include "lks_protection.h"
#include "board_init.h"
#include "../../motor/commutation/sixstep_table.h"

#define PRT_UNLOCK 0xDEADu
#define PRT_LOCK 0xCAFEu
#define TRIP_FLAGS (MCPWM0_EIF_FAIL1_IF_BIT | MCPWM0_EIF_FAIL0_IF_BIT)

bool lks_motor_pwm_boundary_irq(bool enable)
{
    uint32_t key=LksProtection_EnterCritical();
    uint32_t expected=enable ? MCPWM0_IE0_T0_IE_BIT : 0u;
    bool matches=false;
    if (SYS_CLK_FEN & SYS_Module_MCPWM0) {
        MCPWM0_PRT=PRT_UNLOCK;
        MCPWM0_IE0=(MCPWM0_IE0 & ~MCPWM0_IE0_T0_IE_BIT) | expected;
        MCPWM0_PRT=PRT_LOCK;
        __DSB();
        matches=(MCPWM0_IE0 & MCPWM0_IE0_T0_IE_BIT)==expected;
    }
    LksProtection_ExitCritical(key);
    return matches;
}

#ifdef V03_STAGE_PROBE
volatile StageProbe stage_probe;
#endif

MotorStageResult lks_motor_pwm_stage(uint8_t next, uint16_t duty)
{
    SixstepState phases;
    uint32_t io[3]={IO_PAIR_OFF,IO_PAIR_OFF,IO_PAIR_OFF};
    uint32_t width=motor_pwm_width(duty);
    uint32_t key;
    int16_t tick;
    if (!sixstep_get(next,&phases) || !sixstep_duty_valid(duty)) return MOTOR_STAGE_BLOCKED;
    if (MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) return MOTOR_STAGE_BLOCKED;
    io[phases.pwm_phase]=IO_HIGH_SIDE_PWM;
    io[phases.sink_phase]=IO_LOW_SIDE_ON;
    key=LksProtection_EnterCritical();
    if (board_stop_pressed() || (MCPWM0_EIF & TRIP_FLAGS) ||
        LksProtection_P0ReadRaw()!=0u || !(MCPWM0_TCLK & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) {
        LksProtection_ExitCritical(key);
        return MOTOR_STAGE_BLOCKED;
    }
    tick=(int16_t)MCPWM0_CNT0;
#ifdef V03_STAGE_PROBE
    uint32_t flags=MCPWM0_IF0;
    if (tick < -MOTOR_PWM_HALF_PERIOD_TICKS || tick>=MOTOR_STAGE_LATEST || (flags & MCPWM0_IF0_T0_IF_BIT)) {
        LksProtection_ExitCritical(key);
        if (!(stage_probe.early | stage_probe.late | stage_probe.t0)) {
            stage_probe.first_entry=stage_probe.entry;
            stage_probe.first_tick=stage_probe.min_tick=stage_probe.max_tick=tick;
            stage_probe.first_flags=flags;
        }
        if (tick<stage_probe.min_tick) stage_probe.min_tick=tick;
        if (tick>stage_probe.max_tick) stage_probe.max_tick=tick;
        if (tick < -MOTOR_PWM_HALF_PERIOD_TICKS) ++stage_probe.early;
        else if (tick>=MOTOR_STAGE_LATEST) ++stage_probe.late;
        else ++stage_probe.t0;
        return MOTOR_STAGE_LATE;
    }
#else
    if (tick < -MOTOR_PWM_HALF_PERIOD_TICKS || tick>=MOTOR_STAGE_LATEST || (MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT)) {
        LksProtection_ExitCritical(key);
        return MOTOR_STAGE_LATE;
    }
#endif
    MCPWM0_PRT=0xDEADu;
    MCPWM0_IO01=io[0] | (io[1]<<8);
    MCPWM0_IO23=(MCPWM0_IO23 & 0xff00u) | io[2];
    MCPWM0_TH00=MCPWM0_TH10=MCPWM0_TH20=(uint16_t)(0u-width/2u);
    MCPWM0_TH01=MCPWM0_TH11=MCPWM0_TH21=(uint16_t)(width-width/2u);
    MCPWM0_UPDATE=0x3fu;
    MCPWM0_PRT=0xCAFEu;
    LksProtection_ExitCritical(key);
#ifdef V03_STAGE_PROBE
    ++stage_probe.applied;
#endif
    return MOTOR_STAGE_APPLIED;
}

/** This path never writes MOE, clears FAIL or restarts the carrier. */
static bool live_permit(void)
{
    return !board_stop_pressed() && !(MCPWM0_EIF & TRIP_FLAGS) &&
        !LksProtection_P0ReadRaw() && (MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) &&
        (MCPWM0_TCLK & MCPWM0_TCLK_BASE_CNT0_EN_BIT);
}

static uint32_t read_pair(uint8_t phase)
{
    return phase==2u ? MCPWM0_IO23 & 255u : (MCPWM0_IO01>>(8u*phase)) & 255u;
}

/** Preserve the other byte including the common leg. No polarity changes. */
static bool set_pair(uint8_t phase,uint32_t mode)
{
    if (!live_permit()) return false;
    MCPWM0_PRT=PRT_UNLOCK;
    if (phase==2u) MCPWM0_IO23=(MCPWM0_IO23 & 0xff00u) | mode;
    else {
        unsigned shift=8u*phase;
        MCPWM0_IO01=(MCPWM0_IO01 & ~(255u<<shift)) | (mode<<shift);
    }
    MCPWM0_PRT=PRT_LOCK;
    __DSB();
    return read_pair(phase)==mode && live_permit();
}

bool lks_motor_pwm_adjacent(uint8_t from,uint8_t to)
{
    SixstepState old, next;
    if (!sixstep_get(from,&old) || !sixstep_get(to,&next) ||
        to!=(from+1u)%6u || !live_permit() ||
        read_pair(old.pwm_phase)!=IO_HIGH_SIDE_PWM ||
        read_pair(old.sink_phase)!=IO_LOW_SIDE_ON ||
        read_pair(old.floating_phase)!=IO_PAIR_OFF) return false;
    /* The incoming pair was off for the preceding sector. Neither pair
     * switches directly between P and N. Keep configured dead time and FAIL. */
    bool keep_pwm=old.pwm_phase==next.pwm_phase;
    return set_pair(next.floating_phase,IO_PAIR_OFF) &&
        set_pair(old.floating_phase,keep_pwm ? IO_LOW_SIDE_ON : IO_HIGH_SIDE_PWM) &&
        read_pair(next.pwm_phase)==IO_HIGH_SIDE_PWM &&
        read_pair(next.sink_phase)==IO_LOW_SIDE_ON && live_permit();
}

bool lks_motor_pwm_duty(uint16_t duty)
{
    if (!sixstep_duty_valid(duty) || !live_permit()) return false;
    uint32_t width=motor_pwm_width(duty);
    uint16_t lo=(uint16_t)(0u-width/2u), hi=(uint16_t)(width-width/2u);
    if ((int16_t)MCPWM0_CNT0>=-(int32_t)(width/2u+256u)) return false;
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_TH00=MCPWM0_TH10=MCPWM0_TH20=lo;
    MCPWM0_TH01=MCPWM0_TH11=MCPWM0_TH21=hi;
    MCPWM0_UPDATE=0x3fu;
    MCPWM0_PRT=PRT_LOCK;
    __DSB();
    return live_permit() && (int16_t)MCPWM0_CNT0<-(int32_t)(width/2u) &&
        (uint16_t)MCPWM0_TH00==lo && (uint16_t)MCPWM0_TH01==hi &&
        (uint16_t)MCPWM0_TH10==lo && (uint16_t)MCPWM0_TH11==hi &&
        (uint16_t)MCPWM0_TH20==lo && (uint16_t)MCPWM0_TH21==hi;
}

bool lks_bemf_inputs(void)
{
    ProtectionSnapshot safe;
    LksProtection_Read(&safe);
    if (!safe.mcpwm_readable || safe.moe || safe.eif) return false;
    GPIO_InitTypeDef gpio = {0};
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_11 | GPIO_Pin_12 | GPIO_Pin_13;
    gpio.GPIO_Mode=GPIO_Mode_ANA;
    gpio.GPIO_PuPd=GPIO_PuPd_NOPULL;
    GPIO_PinAFConfig(GPIO0,GPIO_PinSource_11,AF0_GPIO);
    GPIO_PinAFConfig(GPIO0,GPIO_PinSource_12,AF0_GPIO);
    GPIO_PinAFConfig(GPIO0,GPIO_PinSource_13,AF0_GPIO);
    GPIO_Init(GPIO0,&gpio);
    return true;
}

/* TIMER0 and CL0 remain exclusive to the independent cutoff. TIMER1
 * wakes early for long intervals. Runtime always rechecks the absolute time. */
void lks_step_timer(uint32_t ticks)
{
    SYS_ModuleClockCmd(SYS_Module_TIMER1,ENABLE);
    UTIMER1->CFG=0u;
    UTIMER1->IE=0u;
    UTIMER1->CNT=0u;
    uint32_t counts=ticks>1048576u ? 65536u : (ticks+15u)/16u;
    UTIMER1->TH=counts>1u ? counts-1u : 1u;
    UTIMER1->IF=TIMER1_IF_ZC_IF_BIT;
    NVIC_ClearPendingIRQ(TIMER1_IRQn);
    NVIC_SetPriority(TIMER1_IRQn,0u);
    NVIC_EnableIRQ(TIMER1_IRQn);
    UTIMER1->IE=TIMER1_IE_ZC_IE_BIT;
    UTIMER1->CFG=TIMER1_CFG_CLK_DIV(TIMER_CLK_DIV16) | TIMER1_CFG_EN_BIT;
}

void lks_bemf_mask(void)
{
    CMP->IE &= ~CMP_IE_CMP0_IE_BIT;
    CMP->IF=CMP_IF_CMP0_IF_BIT;
}

void lks_step_cancel(void)
{
    if (SYS_CLK_FEN & SYS_Module_TIMER1) {
        UTIMER1->IE=0u;
        UTIMER1->CFG=0u;
        UTIMER1->IF=TIMER1_IF_ZC_IF_BIT;
        NVIC_ClearPendingIRQ(TIMER1_IRQn);
    }
    if (SYS_CLK_FEN & SYS_Module_CMP) lks_bemf_mask();
}

bool lks_bemf_select(uint8_t phase, bool rising)
{
    static const uint8_t inputs[]={CMP0_SELP_IP3,CMP0_SELP_IP2,CMP0_SELP_IP1};
    if (phase>=3u || !(SYS_CLK_FEN & SYS_Module_CMP)) return false;
    lks_bemf_mask();
    const uint32_t mask=SYS_AFE_REG3_CMP0_SELP_MASK | SYS_AFE_REG3_CMP0_SELN_MASK;
    const uint32_t route=SYS_AFE_REG3_CMP0_SELP(inputs[phase]) | SYS_AFE_REG3_CMP0_SELN(3u);
    SYS_WR_PROTECT=0x7A83u;
    SYS_AFE_REG3=(SYS_AFE_REG3 & ~mask) | route;
    SYS_AFE_REG5 |= SYS_AnalogModule_CMP0;
    SYS_WR_PROTECT=0u;
    if ((SYS_AFE_REG3 & mask)!=route || !(SYS_AFE_REG5 & SYS_AnalogModule_CMP0)) return false;
    CMP->TCLK |= CMP_TCLK_CLK0_EN_BIT;
    CMP->CFG=(CMP->CFG & ~CMP_CFG_CMP0_POL_BIT) | CMP_CFG_CMP0_IRQ_TRIG_BIT |
        CMP_CFG_CMP0_IN_EN_BIT | (rising ? 0u : CMP_CFG_CMP0_POL_BIT);
    CMP->IF=CMP_IF_CMP0_IF_BIT;
    NVIC_SetPriority(CMP_IRQn,0u);
    NVIC_EnableIRQ(CMP_IRQn);
    CMP->IE |= CMP_IE_CMP0_IE_BIT;
    return true;
}

bool lks_motor_pwm_start_carrier(void)
{
    ProtectionSnapshot s;
    LksProtection_Read(&s);
    if (!s.config_valid || !s.raw_valid || s.raw || s.eif || s.moe) return false;
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_TCLK |= MCPWM0_TCLK_BASE_CNT0_EN_BIT;
    MCPWM0_PRT=PRT_LOCK;
    return (MCPWM0_TCLK & MCPWM0_TCLK_BASE_CNT0_EN_BIT)!=0u;
}

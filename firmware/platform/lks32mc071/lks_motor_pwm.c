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
#define FAIL1_FLAG MCPWM0_EIF_FAIL1_IF_BIT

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
    if (board_stop_pressed() || (MCPWM0_EIF & FAIL1_FLAG) ||
        LksProtection_P0ReadRaw()!=0u || !(MCPWM0_TCLK & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) {
        LksProtection_ExitCritical(key);
        return MOTOR_STAGE_BLOCKED;
    }
    tick=(int16_t)MCPWM0_CNT0;
    if (tick < -MOTOR_PWM_HALF_PERIOD_TICKS || tick>=MOTOR_STAGE_LATEST || (MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT)) {
        LksProtection_ExitCritical(key);
        return MOTOR_STAGE_LATE;
    }
    MCPWM0_PRT=0xDEADu;
    MCPWM0_IO01=io[0] | (io[1]<<8);
    MCPWM0_IO23=(MCPWM0_IO23 & 0xff00u) | io[2];
    MCPWM0_TH00=MCPWM0_TH10=MCPWM0_TH20=(uint16_t)(0u-width/2u);
    MCPWM0_TH01=MCPWM0_TH11=MCPWM0_TH21=(uint16_t)(width-width/2u);
    MCPWM0_UPDATE=0x3fu;
    MCPWM0_PRT=0xCAFEu;
    LksProtection_ExitCritical(key);
    return MOTOR_STAGE_APPLIED;
}

#ifdef COMM01_ISOLATED
/** IO01/23 are absent from the shadow list. Never rely on UPDATE for IO. */
static bool isolated_window(void)
{
    int16_t tick=(int16_t)MCPWM0_CNT0;
    return tick>=-MOTOR_PWM_HALF_PERIOD_TICKS && tick<MOTOR_STAGE_LATEST &&
        !(MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT) &&
        (MCPWM0_TCLK & MCPWM0_TCLK_BASE_CNT0_EN_BIT) &&
        !(MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) &&
        !(MCPWM0_EIF & FAIL1_FLAG) && !board_stop_pressed() &&
        !LksProtection_P0ReadRaw();
}

bool lks_motor_pwm_break(void)
{
    if (!isolated_window()) return false;
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_IO01=IO_PAIR_OFF | (IO_PAIR_OFF<<8);
    MCPWM0_IO23=(MCPWM0_IO23 & 0xff00u) | IO_PAIR_OFF;
    MCPWM0_PRT=PRT_LOCK;
    __DSB();
    return MCPWM0_IO01==(IO_PAIR_OFF | (IO_PAIR_OFF<<8)) &&
        (MCPWM0_IO23 & 255u)==IO_PAIR_OFF && isolated_window();
}

bool lks_motor_pwm_make(uint8_t next, uint16_t duty)
{
    SixstepState phases;
    uint32_t io[3]={IO_PAIR_OFF,IO_PAIR_OFF,IO_PAIR_OFF};
    if (!sixstep_get(next,&phases) || !sixstep_duty_valid(duty) ||
        !isolated_window() || MCPWM0_IO01!=(IO_PAIR_OFF | (IO_PAIR_OFF<<8)) ||
        (MCPWM0_IO23 & 255u)!=IO_PAIR_OFF) return false;
    io[phases.pwm_phase]=IO_HIGH_SIDE_PWM;
    io[phases.sink_phase]=IO_LOW_SIDE_ON;
    uint32_t width=motor_pwm_width(duty);
    uint16_t lo=(uint16_t)(0u-width/2u), hi=(uint16_t)(width-width/2u);
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_TH00=MCPWM0_TH10=MCPWM0_TH20=lo;
    MCPWM0_TH01=MCPWM0_TH11=MCPWM0_TH21=hi;
    MCPWM0_UPDATE=0x3fu;
    MCPWM0_PRT=PRT_LOCK;
    __DSB();
    if ((uint16_t)MCPWM0_TH00!=lo || (uint16_t)MCPWM0_TH10!=lo ||
        (uint16_t)MCPWM0_TH20!=lo || (uint16_t)MCPWM0_TH01!=hi ||
        (uint16_t)MCPWM0_TH11!=hi || (uint16_t)MCPWM0_TH21!=hi ||
        !isolated_window()) return false;
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_IO01=io[0] | (io[1]<<8);
    MCPWM0_IO23=(MCPWM0_IO23 & 0xff00u) | io[2];
    MCPWM0_PRT=PRT_LOCK;
    __DSB();
    return MCPWM0_IO01==(io[0] | (io[1]<<8)) &&
        (MCPWM0_IO23 & 255u)==io[2] && isolated_window();
}
#endif

bool lks_bemf_inputs(void)
{
    ProtectionSnapshot safe;
    LksProtection_Read(&safe);
    if (!safe.mcpwm_readable || safe.moe || safe.eif) return false;
    GPIO_InitTypeDef gpio;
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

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
    uint32_t width=(MOTOR_PWM_PERIOD_TICKS*duty+500u)/1000u;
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

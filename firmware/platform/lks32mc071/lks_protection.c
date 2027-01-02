/**
 * @file lks_protection.c
 * @brief 只实现已有依据的安全初始化、快照与关断；未决项保持阻塞。
 * 依据：SDK Source/lks32mc07x_mcpwm.c；手册表14-33、14-36及
 * FAIL012/CH_DEF/CH_MASK/SDCFG/PRT位表；时钟差异见2026-11-17专项报告。
 * 不修改SDK，不调用A5输出后端，不以寄存器读回替代硬件验收。
 */
#include "lks32mc07x_lib.h"
#include "lks560_pwm_defaults.h"
#include "lks_protection.h"
#include <string.h>
#include "board_init.h"
#include "board_trial.h"
#include "board_pwm_pins.h"
#include "lks_motor_pwm.h"

#ifdef M2_P1_DYNAMIC
static uint32_t p1_prepared;
static uint32_t p1_output;
#endif
/* 仅表示平台已建立过MCPWM访问条件，不表示保护初始化成功。
 * 每次Read仍需重新检查实际模块门控，不能只信任这个软件标志。 */
static uint32_t initialized;
/* SDK mcpwm.c / manual FAIL012, EIF, PRT tables. No SDK files modified. */
#define PRT_UNLOCK 0xDEADu
#define PRT_LOCK 0xCAFEu
#define FAIL1_FLAG (1u << 5)
#define TRIP_FLAGS (FAIL1_FLAG | (1u << 4))
#define UNRESOLVED (PROTECTION_BLOCK_CLOCK | PROTECTION_BLOCK_WINDOW | PROTECTION_BLOCK_ANALOG | PROTECTION_BLOCK_RESTART)
/* 保存调用前PRIMASK，支持Manager和平台层嵌套；退出不能无条件开中断。
 * 临界区防止可屏蔽中断与前台软件竞争，不会冻结异步硬件FAIL事件。 */
uint32_t LksProtection_EnterCritical(void)
{
    uint32_t key = __get_PRIMASK();
    __disable_irq();
    return key;
}
void LksProtection_ExitCritical(uint32_t key) { __set_PRIMASK(key); }
/* This checks the intentionally DISABLED safe configuration only. It does
 * not qualify an armed FAIL path or prove a silicon clock connection. */
static uint32_t safe_config_matches(const ProtectionSnapshot *s)
{
    /* CH_DEF/CH_MASK低6位覆盖三相P/N；SDCFG[6:4]禁自动恢复/更新。
     * FAIL012掩码0xC70覆盖SEL[11:10]、MOE[6]、EN[5:4]：仅SEL=1。
     * TCLK掩码0x47覆盖CNT0_EN[6]、CLK_EN[2]、DIV[1:0]：仅CLK_EN=1。
     * 这是关闭态子集检查，未声称核对所有外设寄存器。 */
    return s->mcpwm_readable &&
        (s->ch_def & 0x3Fu) == 0x15u &&
        (s->ch_mask & 0x3Fu) == 0x3Fu &&
        s->flt == 0u && s->auen == 0u &&
        (s->sdcfg & 0x70u) == 0u &&
        (s->fail012 & 0xC70u) == 0x400u &&
        (s->tclk & 0x47u) == 4u;
}
/** Diagnostic only. Caller serializes the two register reads with fault data. */
void LksProtection_StatusLocked(uint32_t *carrier, uint32_t *moe)
{
    if (initialized && (SYS_CLK_FEN & SYS_Module_MCPWM0)) {
        *moe=(MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT)!=0u;
        *carrier=(MCPWM0_TCLK & 0x40u)!=0u;
    } else {
        *carrier=0u;
        *moe=0u;
    }
}

void LksProtection_Read(ProtectionSnapshot *s)
{
    uint32_t key;
    if (s == 0) return;
    key=LksProtection_EnterCritical();
    LksProtection_ReadLocked(s);
    LksProtection_ExitCritical(key);
}

/** Reuse the caller's critical section without changing its saved PRIMASK. */
void LksProtection_ReadLocked(ProtectionSnapshot *s)
{
    /* 禁用CPU中断仅防软件交叉访问，多寄存器快照不是硬件原子采样。
     * FAIL仍可在读取过程中发生；不能据此证明精确先后时序。 */
    /* Every readable path assigns all fields. Only gated reads need a blank
     * snapshot. Keep the original single gate sample and register order. */
    uint32_t clocks=SYS_CLK_FEN;
    if (!initialized || !(clocks & SYS_Module_MCPWM0)) {
        memset(s,0,sizeof(*s));
        s->sys_clk_fen=clocks;
        s->blockers=UNRESOLVED;
        return;
    }
    s->sys_clk_fen=clocks;
    s->blockers=UNRESOLVED;
    s->raw=0u;
    {
        s->mcpwm_readable=1u;
        s->fail012=MCPWM0_FAIL012; s->eif=MCPWM0_EIF;
        s->ch_def=MCPWM0_CH_DEF; s->ch_mask=MCPWM0_CH_MASK;
        s->tclk=MCPWM0_TCLK; s->flt=MCPWM0_FLT;
        s->sdcfg=MCPWM0_SDCFG; s->auen=MCPWM0_AUEN;
        s->moe=(s->fail012 & MCPWM0_FAIL012_MOE_BIT) != 0u;
        /* FAIL1_EN (bit 5) excludes the disabled pattern 0x400/0xC70. */
        s->safe_config_matches=(s->fail012 & 0x20u) ? 0u : safe_config_matches(s);
    }
    /* Fail closed until the board evidence and live interlocks agree. */
    s->raw_valid=0u;
    s->hardware_qualified=0u;
    s->config_valid=0u;
#ifndef LKS_BENCH_BUILD
    if ((s->fail012 & 0xf3cu)==0x630u || (s->fail012 & 0xc38u)==0x420u) {
        s->raw=LksProtection_P0ReadRaw();
        s->raw_valid=s->raw<=1u;
        /* Disarmed acquisition remains available without a trial profile. */
        s->config_valid=(s->ch_def & 63u)==0x15u && (s->ch_mask & 63u)==63u &&
            !s->auen && !s->flt && !(s->sdcfg & 0x70u);
        if (s->config_valid && s->raw_valid) s->blockers=0u;
        s->hardware_qualified=s->config_valid && s->raw_valid && board_trial_live(board_trial());
        if (s->moe && (!s->hardware_qualified || MCPWM0_DTH00!=48u || MCPWM0_DTH01!=48u ||
            GPIO1->F7654!=0x3333u || (GPIO1->FBA98 & 255u)!=0x33u))
            s->config_valid=0u;
    }
#endif
#ifdef M2_P1_DYNAMIC
    if (p1_prepared && s->mcpwm_readable) {
        uint32_t raw=LksProtection_P0ReadRaw();
        s->raw_valid=(raw<=1u);
        s->raw=raw;
        /* Eligibility is local to this experiment. Hardware qualification stays zero. */
        s->config_valid=(s->fail012 & 0xC38u)==0x420u &&
            (s->tclk & 0x07u)==4u && s->flt==0u && s->auen==0u &&
            !(s->sdcfg & 0x70u) && (s->ch_def & 0x3fu)==0x15u &&
            (s->ch_mask & 0x3fu)==0x3fu;
        if (s->config_valid && s->raw_valid) s->blockers=0u;
    }
#endif
}
#ifdef M2_P1_DYNAMIC
uint32_t LksProtection_SelectBenchOutput(uint32_t output)
{
    if (!p1_prepared || output>=6u) return 0u;
    p1_output=output;
    return 1u;
}
#endif

#ifndef LKS_BENCH_BUILD
/* M2 TIMER0 CH0 -> CLU0 held level -> FAIL0. Independent of TIMER1
 * and CMP1/FAIL1. One shot per reset, no clearing a latched trip. */
static bool cutoff_prepared, cutoff_used;
static uint32_t cutoff_counts;
#define CUTOFF_CLOCKS (SYS_Module_TIMER0 | SYS_Module_CL0)

bool LksProtection_CutoffReady(void)
{
    if (!cutoff_prepared || (SYS_CLK_FEN & CUTOFF_CLOCKS)!=CUTOFF_CLOCKS ||
        (MCPWM0_FAIL012 & 0xf3cu)!=0x630u || (MCPWM0_EIF & TRIP_FLAGS) ||
        !(CLU->EN & CL0_EN0_C0EN_BIT) || (CLU->OUT & CL0_OUT0_C0OUT_BIT) ||
        (CLU->MX & CL0_MX0_C0MXA_MASK)!=CL0_MX0_C0MXA(CLU_MXA_CLU0_Timer0ch0ovfl) ||
        (CLU->FN & 255u)!=255u ||
        (CLU->CF & 0xffu)!=(CL0_CF0_C0OEN_BIT | CL0_CF0_C0CLKSEL(1u)) ||
        UTIMER0->TH!=65535u || UTIMER0->CMP0!=cutoff_counts ||
        /* SDK defaults: internal up-count, no gate, shadow or external trigger,
           CH0 compare low. A correct divider alone cannot guarantee counting. */
        (UTIMER0->CFG & ~TIMER0_CFG_EN_BIT)!=TIMER0_CFG_CLK_DIV(TIMER_CLK_DIV128))
        return false;
    if (!cutoff_used) return !(UTIMER0->CFG & TIMER0_CFG_EN_BIT) && !UTIMER0->CNT;
    return (UTIMER0->CFG & TIMER0_CFG_EN_BIT) && UTIMER0->CNT<cutoff_counts;
}

static bool prepare_cutoff(uint32_t ticks)
{
    if (cutoff_used || cutoff_prepared || ticks<128u || ticks/128u>=65535u ||
        (MCPWM0_FAIL012 & 0xc78u)!=0x420u || MCPWM0_EIF) return false;
    SYS_ModuleClockCmd(SYS_Module_TIMER0,ENABLE);
    SYS_ModuleClockCmd(SYS_Module_CL0,ENABLE);
    if ((SYS_CLK_FEN & CUTOFF_CLOCKS)!=CUTOFF_CLOCKS) return false;
    uint32_t reset=SYS_SFT_RST_TIMER0_SFT_RST_BIT | SYS_SFT_RST_CL0_SFT_RST_BIT;
    SYS_WR_PROTECT=0x7A83u;
    SYS->SFT_RST |= reset;
    __DSB();
    SYS->SFT_RST &= ~reset;
    SYS_WR_PROTECT=0u;
    __DSB();
    TIM_TimerInitTypeDef timer = {0};
    TIM_TimerStrutInit(&timer);
    timer.Timer_EN=DISABLE;
    cutoff_counts=ticks/128u;
    timer.Timer_ClockDiv=TIMER_CLK_DIV128;
    timer.Timer_TH=65535u;
    timer.Timer_CMP0=cutoff_counts;
    timer.Timer_CH0Output=TIMER_POL_LOW;
    TIM_TimerInit(UTIMER0,&timer);
    TIM_TimerCmd(UTIMER0,DISABLE);
    UTIMER0->CNT=0u;
    CLU_InitTypeDef clu = {0};
    CLU_StructInit(&clu);
    clu.EN=clu.OEN=1u;
    clu.MXA=CLU_MXA_CLU0_Timer0ch0ovfl;
    clu.FN=0xffu;
    clu.OUTSEL=0u;
    clu.CLKSEL=1u;
    CLU_Init(CLU,CLU_MODEL_CLU0,&clu);
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_FAIL012=(MCPWM0_FAIL012 & ~(MCPWM0_FAIL012_FAIL0_SEL_MASK |
        MCPWM0_FAIL012_FAIL0_POL_BIT)) | MCPWM0_FAIL012_FAIL0_SEL(2u) |
        MCPWM0_FAIL012_FAIL0_EN_BIT;
    MCPWM0_PRT=PRT_LOCK;
    __DSB();
    cutoff_prepared=true;
    return LksProtection_CutoffReady();
}

static bool start_cutoff(void)
{
    if (cutoff_used || !LksProtection_CutoffReady()) return false;
    cutoff_used=true;
    TIM_TimerCmd(UTIMER0,ENABLE);
    __DSB();
    return LksProtection_CutoffReady();
}

/** No mux change until all six GPIO levels and the inactive MCPWM defaults agree. */
static bool output_ready(void)
{
    ProtectionSnapshot s;
    LksProtection_ReadLocked(&s);
    if (!s.hardware_qualified || !s.config_valid || s.blockers || s.moe || s.eif ||
        !s.raw_valid || s.raw || board_stop_pressed() || (s.fail012 & 0xf7cu)!=0x630u ||
        (s.tclk & 0x47u)!=0x44u || MCPWM0_TH0!=MOTOR_PWM_HALF_PERIOD_TICKS ||
        MCPWM0_TMR0!=0u || ADC0->TRIG!=ADC_TRIG_MCPWM0_T0 ||
        MCPWM0_DTH00!=48u || MCPWM0_DTH01!=48u) return false;
    unsigned high=0u,low=0u;
    uint32_t map=MCPWM0_IO01 | ((MCPWM0_IO23 & 255u)<<16);
    for (unsigned i=0;i<3;i++,map>>=8) {
        uint32_t pair=map & 255u;
        if (pair==IO_HIGH_SIDE_PWM) ++high;
        else if (pair==IO_LOW_SIDE_ON) ++low;
        else if (pair!=IO_PAIR_OFF) return false;
    }
    int16_t lo=(int16_t)MCPWM0_TH00,hi=(int16_t)MCPWM0_TH01;
    uint32_t width=(uint32_t)((int32_t)hi-lo);
    const BoardTrial *trial=board_trial();
    return high==1u && low==1u && trial && lo<=0 && hi>0 &&
        (int16_t)MCPWM0_TH10==lo && (int16_t)MCPWM0_TH20==lo &&
        (int16_t)MCPWM0_TH11==hi && (int16_t)MCPWM0_TH21==hi &&
        lo==-(int32_t)(width/2u) && width>=motor_pwm_width(100u) &&
        width<=motor_pwm_width(trial->max_permille);
}

static ProtectionResult take_outputs(void)
{
    if (!output_ready() || GPIO1->F7654 || (GPIO1->FBA98 & 255u) ||
        (GPIO1->PIE & GPIO1->POE & BOARD_PWM_PIN_MASK)!=BOARD_PWM_PIN_MASK ||
        (GPIO_ReadOutputData(GPIO1) & BOARD_PWM_PIN_MASK)!=BOARD_PWM_LOW_SIDE_PINS ||
        (GPIO_ReadInputData(GPIO1) & BOARD_PWM_PIN_MASK)!=BOARD_PWM_LOW_SIDE_PINS)
        return PROTECTION_BLOCKED;
    for (unsigned pin=BOARD_PWM_FIRST_PIN;pin<=BOARD_PWM_LAST_PIN;pin++)
        GPIO_PinAFConfig(GPIO1,pin,AF3_MCPWM);
    __DSB();
    if (GPIO1->F7654==0x3333u && (GPIO1->FBA98 & 255u)==0x33u &&
        (GPIO_ReadInputData(GPIO1) & BOARD_PWM_PIN_MASK)==BOARD_PWM_LOW_SIDE_PINS &&
        output_ready() && start_cutoff() && !board_stop_pressed() &&
        !MCPWM0_EIF && !LksProtection_P0ReadRaw()) {
        MCPWM0_PRT=PRT_UNLOCK;
        MCPWM0_FAIL012 |= MCPWM0_FAIL012_MOE_BIT;
        MCPWM0_PRT=PRT_LOCK;
        __DSB();
        if ((MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) && !MCPWM0_EIF &&
            !LksProtection_P0ReadRaw() && !board_stop_pressed() &&
            board_trial_live(board_trial())) return PROTECTION_OK;
    }
    /* Return safe even before Manager records the fault. Never clear EIF. */
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_FAIL012 &= ~MCPWM0_FAIL012_MOE_BIT;
    MCPWM0_PRT=PRT_LOCK;
    __DSB();
    board_pwm_inputs_off();
    return PROTECTION_FAULT;
}
#endif

ProtectionResult LksProtection_SetMoe(uint32_t enable)
{
    ProtectionResult result;
    uint32_t key=LksProtection_EnterCritical();
    if (enable != 0u) {
#ifndef LKS_BENCH_BUILD
        if (enable==1u) {
            result=take_outputs();
            LksProtection_ExitCritical(key);
            return result;
        }
#endif
#ifdef M2_P1_DYNAMIC
        ProtectionSnapshot s;
        LksProtection_Read(&s);
        if (enable==1u && s.config_valid && s.raw_valid && !s.raw &&
            !(s.eif & MCPWM0_EIF_FAIL1_IF_BIT) && !s.moe &&
            !(s.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) {
            GPIO_PinAFConfig(GPIO1, GPIO_PinSource_4+p1_output, AF3_MCPWM);
            MCPWM0_PRT=PRT_UNLOCK;
            MCPWM0_CNT0=(uint16_t)-2400;
            MCPWM0_UPDATE=0x083fu; /* CNT0 and CH0/1/2 compare pairs. */
            MCPWM0_TCLK |= MCPWM0_TCLK_BASE_CNT0_EN_BIT;
            MCPWM0_FAIL012 |= MCPWM0_FAIL012_MOE_BIT;
            __DSB();
            MCPWM0_PRT=PRT_LOCK;
            LksProtection_ExitCritical(key);
            return PROTECTION_OK; /* Manager immediately checks readback and EIF. */
        }
#endif
        LksProtection_ExitCritical(key);
        return PROTECTION_BLOCKED;
    }
    /* Safe disable may be called before Init; establish access first. */
    SYS_ModuleClockCmd(SYS_Module_MCPWM0, ENABLE);
    if (!(SYS_CLK_FEN & SYS_Module_MCPWM0)) {
        LksProtection_ExitCritical(key);
        return PROTECTION_IO_ERROR;
    }
    /* SDK要求受保护写操作先DEAD解锁，再CAFE重锁。
     * 顺序：先关闭输出权限，再停CNT0，避免以停计数器代替安全默认态。
     * 不清EIF：普通STOP必须保留故障证据。 */
    MCPWM0_PRT=PRT_UNLOCK;
    MCPWM0_FAIL012 &= ~MCPWM0_FAIL012_MOE_BIT;
    __DSB();
    /* Do not freeze a live bridge at its last PWM level on failed MOE clear. */
    if (!(MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT))
        MCPWM0_TCLK &= ~MCPWM0_TCLK_BASE_CNT0_EN_BIT;
    __DSB();
    MCPWM0_PRT=PRT_LOCK;
    result=((MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) ||
            (MCPWM0_TCLK & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) ?
            PROTECTION_IO_ERROR : PROTECTION_OK;
#ifndef LKS_BENCH_BUILD
    if (GPIO1->F7654 || (GPIO1->FBA98 & 255u)) board_pwm_inputs_off();
    __DSB();
    /* Keep the independent trip alive on any failed shutdown readback. */
    if (cutoff_used) {
        if (GPIO1->F7654 || (GPIO1->FBA98 & 255u) ||
            (GPIO1->PIE & GPIO1->POE & BOARD_PWM_PIN_MASK)!=BOARD_PWM_PIN_MASK ||
            (GPIO_ReadOutputData(GPIO1) & BOARD_PWM_PIN_MASK)!=BOARD_PWM_LOW_SIDE_PINS ||
            (GPIO_ReadInputData(GPIO1) & BOARD_PWM_PIN_MASK)!=BOARD_PWM_LOW_SIDE_PINS ||
            (MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT)) result=PROTECTION_IO_ERROR;
        if (result==PROTECTION_OK) TIM_TimerCmd(UTIMER0,DISABLE);
    }
#endif
#ifdef M2_P1_DYNAMIC
    board_pwm_inputs_off();
#endif
    LksProtection_ExitCritical(key);
    return result;
}
ProtectionResult LksProtection_Init(ProtectionSnapshot *boot)
{
    MCPWM_InitTypeDef cfg = {0};
    ProtectionSnapshot current;
    if (boot == 0) return PROTECTION_INVALID;
    memset(boot,0,sizeof(*boot));
    SYS_ModuleClockCmd(SYS_Module_MCPWM0, ENABLE);
    if (!(SYS_CLK_FEN & SYS_Module_MCPWM0)) return PROTECTION_IO_ERROR;
    /* 这里只建立寄存器可访问性；SDK随后会清EIF，因此必须先拍快照。 */
    initialized=1u;
    /* Capture evidence before SDK MCPWM_Init clears EIF. */
    LksProtection_Read(boot);
    if (LksProtection_SetMoe(0u) != PROTECTION_OK) return PROTECTION_IO_ERROR;
    /* StructInit清零使CNT0/FAIL使能、AEC、AUEN及两级分频保持目标初值。
     * MCLK_EN写TCLK bit2，不是SYS_CLK_FEN模块门控。
     * FAIL1只准备CMP1来源选择；极性未知前不允许使能输入。 */
    MCPWM_StructInit(&cfg);
    cfg.MCLK_EN=ENABLE;
    cfg.FAIL1_Signal_Sel=1u;
#ifdef M2_P1_DYNAMIC
    cfg.TH0=2400u;
    cfg.TH00=cfg.TH10=cfg.TH20=(uint16_t)-600;
    cfg.TH01=cfg.TH11=cfg.TH21=600u;
    cfg.MCPWM_WorkModeCH0=cfg.MCPWM_WorkModeCH1=
        cfg.MCPWM_WorkModeCH2=MCPWM0_CENTRAL_PWM_MODE;
    /* N uses a constant physical low request while MOE is active. Only
     * the selected pad is muxed; FAIL forces that N pad back high. */
    cfg.CH0_NS=cfg.CH1_NS=cfg.CH2_NS=ENABLE;
    cfg.CH0N_SCTRLN=cfg.CH1N_SCTRLN=cfg.CH2N_SCTRLN=MCPWM0_LOW_LEVEL;
#endif
#ifndef LKS_BENCH_BUILD
    cfg.TH0=MOTOR_PWM_HALF_PERIOD_TICKS;
    cfg.CH0_PS=cfg.CH1_PS=cfg.CH2_PS=ENABLE;
    cfg.CH0_NS=cfg.CH1_NS=cfg.CH2_NS=ENABLE;
    cfg.CH0N_Polarity_INV=cfg.CH1N_Polarity_INV=cfg.CH2N_Polarity_INV=ENABLE;
    cfg.DeadTimeCH012N=cfg.DeadTimeCH012P=48u;
#endif
    lks560_pwm_set_off_defaults(&cfg);
    MCPWM_Init(&cfg);
    /* Verify the disarmed configuration before the isolated FAIL1 route check. */
    LksProtection_Read(&current);
    if (!current.safe_config_matches) return PROTECTION_IO_ERROR;
#ifndef LKS_BENCH_BUILD
    if (boot->eif & TRIP_FLAGS) return PROTECTION_FAULT;
    if (!LksProtection_P0Init() || !LksProtection_P1ProbeArm()) return PROTECTION_FAULT;
    const BoardTrial *profile=board_trial();
    if (profile) {
        uint32_t ticks=board_cutoff_ticks(profile->max_ticks);
        if (profile->cutoff_armed!=LksProtection_CutoffReady || !prepare_cutoff(ticks))
            return PROTECTION_FAULT;
    }
    return PROTECTION_OK;
#endif
#ifdef M2_P1_DYNAMIC
    if (!(boot->eif & MCPWM0_EIF_FAIL1_IF_BIT) &&
        LksProtection_P0Init() && LksProtection_P1ProbeArm()) {
        p1_prepared=1u;
        return PROTECTION_OK;
    }
#endif
    return PROTECTION_BLOCKED;
}
ProtectionResult LksProtection_ClearFail(void)
{
#ifdef M2_P1_DYNAMIC
    ProtectionSnapshot s;
    ProtectionResult result=PROTECTION_BLOCKED;
    uint32_t key=LksProtection_EnterCritical();
    LksProtection_Read(&s);
    if (s.config_valid && s.raw_valid && !s.raw && !s.moe &&
        !(s.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT)) {
        MCPWM0_PRT=PRT_UNLOCK;
        MCPWM0_EIF=MCPWM0_EIF_FAIL1_IF_BIT;
        __DSB();
        MCPWM0_PRT=PRT_LOCK;
        LksProtection_Read(&s);
        if (s.config_valid && s.raw_valid && !s.moe) {
            result=(s.raw || (s.eif & FAIL1_FLAG)) ? PROTECTION_FAULT : PROTECTION_OK;
        }
    }
    LksProtection_ExitCritical(key);
    return result;
#else
    /* Polarity and analog source are not qualified in this build. */
#endif
    return PROTECTION_BLOCKED;
}

/* P0 only: observe the comparator without granting protection qualification. */
uint32_t LksProtection_P0Init(void)
{
    const uint32_t mux_mask=SYS_AFE_REG3_CMP1_SELP_MASK |
                            SYS_AFE_REG3_CMP1_SELN_MASK;
    uint32_t input=CMP1_SELP_IP0;
    if (LKS_OC_SOURCE==LKS_OC_EXTERNAL) {
        GPIO_InitTypeDef gpio = {0};
        GPIO_StructInit(&gpio);
        gpio.GPIO_Pin=GPIO_Pin_1;
        gpio.GPIO_Mode=GPIO_Mode_ANA;
        SYS_ModuleClockCmd(SYS_Module_GPIO, ENABLE);
        GPIO_PinAFConfig(GPIO2, GPIO_PinSource_1, AF0_GPIO);
        GPIO_Init(GPIO2, &gpio);
    } else {
        ProtectionSnapshot safe;
        LksProtection_Read(&safe);
        if (!safe.safe_config_matches || safe.moe || safe.eif) return 0u;
        const uint32_t bus=LKS_OC_SOURCE==LKS_OC_R69_OPA3;
        input=bus ? CMP1_SELP_OPA3_OUT : CMP1_SELP_OPA2_OUT;
        const uint32_t enable=bus ? SYS_AnalogModule_OPA3 : SYS_AnalogModule_OPA2;
        const uint32_t mask=bus ? SYS_AFE_REG0_RES_OPA3_MASK : SYS_AFE_REG0_RES_OPA2_MASK;
        const uint32_t gain=bus ? SYS_AFE_REG0_RES_OPA3(LKS_OC_GAIN_CODE) :
                                  SYS_AFE_REG0_RES_OPA2(LKS_OC_GAIN_CODE);
        if ((SYS_AFE_REG5 & enable) && (SYS_AFE_REG0 & mask)!=gain) return 0u;
        SYS_WR_PROTECT=0x7A83u;
        SYS_AFE_REG0=(SYS_AFE_REG0 & ~mask) | gain;
        SYS_AFE_REG5 |= enable;
        SYS_WR_PROTECT=0u;
        if (!(SYS_AFE_REG5 & enable) || (SYS_AFE_REG0 & mask)!=gain) return 0u;
    }
    const uint32_t mux_value=SYS_AFE_REG3_CMP1_SELP(input) |
                             SYS_AFE_REG3_CMP1_SELN(CMP_SELN_REF);
    SYS_ModuleClockCmd(SYS_Module_CMP, ENABLE);
    if (!(SYS_CLK_FEN & SYS_Module_CMP)) return 0u;

    /* AFE manual section 5: BGPPD=0 enables the nominal 1.2 V reference.
     * Wait conservatively before enabling CMP1; this is not a timing test. */
    SYS_WR_PROTECT=0x7A83u;
    SYS_AFE_REG5 &= ~SYS_AnalogModule_BGP;
    SYS_WR_PROTECT=0u;
    for (volatile uint32_t wait=0; wait<1024u; ++wait) __NOP();

    SYS_WR_PROTECT=0x7A83u;
    SYS_AFE_REG3=(SYS_AFE_REG3 & ~mux_mask) | mux_value;
    SYS_AFE_REG5 |= SYS_AnalogModule_CMP1;
    SYS_WR_PROTECT=0u;
    return (SYS_AFE_REG3 & mux_mask)==mux_value &&
           (SYS_AFE_REG5 & (SYS_AnalogModule_CMP1 | SYS_AnalogModule_BGP))==
           SYS_AnalogModule_CMP1;
}

uint32_t LksProtection_P0ReadRaw(void)
{
    if (!(SYS_CLK_FEN & SYS_Module_CMP)) return 2u;
    return (CMP->DATA & CMP_DATA_CMP1_RAW_DATA_BIT)!=0u;
}


/* Routing precheck only: keep GPIO defaults, CNT0 stopped and MOE clear. */
uint32_t LksProtection_P1ProbeArm(void)
{
    ProtectionSnapshot s;
    uint32_t key=LksProtection_EnterCritical();
    uint32_t armed=0u;
    const uint32_t cmp1_windows=CMP_BLCWIN_CMP1_CHN0P_WIN_EN_BIT |
        CMP_BLCWIN_CMP1_CHN1P_WIN_EN_BIT | CMP_BLCWIN_CMP1_CHN2P_WIN_EN_BIT |
        CMP_BLCWIN_CMP1_CHN3P_WIN_EN_BIT;
    LksProtection_Read(&s);
    if (s.safe_config_matches && LksProtection_P0ReadRaw()==0u &&
        !(CMP->BLCWIN & cmp1_windows)) {
        MCPWM0_PRT=PRT_UNLOCK;
        MCPWM0_EIF=MCPWM0_EIF_FAIL1_IF_BIT;
        if (!(MCPWM0_EIF & MCPWM0_EIF_FAIL1_IF_BIT)) {
            MCPWM0_FAIL012=(s.fail012 & ~MCPWM0_FAIL012_FAIL1_POL_BIT) |
                          MCPWM0_FAIL012_FAIL1_EN_BIT;
            __DSB();
            armed=(MCPWM0_FAIL012 & 0xC78u)==0x420u;
            if (!armed) MCPWM0_FAIL012=s.fail012;
        }
        MCPWM0_PRT=PRT_LOCK;
    }
    LksProtection_ExitCritical(key);
    return armed;
}

#ifdef M4_EXTERNAL_OC_BASELINE
/* Unsigned encodings of -2400..-1200. UP first compares at -600. */
static uint32_t m4_up_off_window(void)
{
    uint32_t count=MCPWM0_CNT0 & 0xffffu;
    return count >= (uint16_t)-2400 && count <= (uint16_t)-1200;
}

ProtectionResult LksProtection_M4RetryUpAtT0(void)
{
    const uint32_t flags=MCPWM0_EIF_FAIL1_IF_BIT | MCPWM0_EIF_FAIL0_IF_BIT;
    uint32_t key=LksProtection_EnterCritical();
    ProtectionSnapshot snapshot;
    ProtectionResult result=PROTECTION_BLOCKED;
    LksProtection_Read(&snapshot);
    if (p1_output==0u && snapshot.config_valid && snapshot.raw_valid &&
        !snapshot.raw && !snapshot.moe && (snapshot.eif & flags)==FAIL1_FLAG &&
        (snapshot.tclk & MCPWM0_TCLK_BASE_CNT0_EN_BIT) &&
        (MCPWM0_IF0 & MCPWM0_IF0_T0_IF_BIT) && m4_up_off_window() &&
        GPIO_ReadInputDataBit(GPIO2, GPIO_Pin_12)!=0u) {
        MCPWM0_PRT=PRT_UNLOCK;
        MCPWM0_EIF=FAIL1_FLAG;
        __DSB();
        result=PROTECTION_FAULT;
        if (!(MCPWM0_EIF & flags) && LksProtection_P0ReadRaw()==0u &&
            GPIO_ReadInputDataBit(GPIO2, GPIO_Pin_12)!=0u && m4_up_off_window()) {
            MCPWM0_FAIL012 |= MCPWM0_FAIL012_MOE_BIT;
            __DSB();
            if ((MCPWM0_FAIL012 & MCPWM0_FAIL012_MOE_BIT) &&
                !(MCPWM0_EIF & flags) && LksProtection_P0ReadRaw()==0u)
                result=PROTECTION_OK;
            else
                MCPWM0_FAIL012 &= ~MCPWM0_FAIL012_MOE_BIT;
        }
        MCPWM0_PRT=PRT_LOCK;
    }
    LksProtection_ExitCritical(key);
    return result;
}
#endif

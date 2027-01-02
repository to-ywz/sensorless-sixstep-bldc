/**
 * @file board_init.c
 * @brief V0.1-A0 MCU071 board bring-up.
 *
 * Schematic: LKS_EVB_MCU071CBT8_V1.0.
 * Six gate input signals are on P1.4..P1.9.
 * P0.6 is the LED1/test net on the MCU control board.
 *
 * HIN-low/LIN-high is the LKS560 software OFF command.
 * Reset/high-impedance and actual VGS remain separate hardware test items.
 * Do not power the inverter until LKS560 inputs, startup states,
 * and MCPWM dead-time are verified separately.
 */
#include "lks32mc07x_lib.h"
#include "board_init.h"
#include "board_pwm_pins.h"

#include "board_trial.h"

/** Never connect a bus or driver to the dedicated logic image.
 * Its caps are test bounds, not rated motor parameters. */
const BoardTrial *board_trial(void)
{
    extern bool LksProtection_CutoffReady(void);
#ifdef V03_LOGIC_ONLY
    static const BoardTrial logic={
        .logic_only=true, .max_ticks=7200000u, .max_permille=200u,
        .cutoff_armed=LksProtection_CutoffReady
    };
    return &logic;
#elif defined(LKS_BENCH_BUILD)
    return NULL;
#else
    /* Board data only. Missing measurements and real trip input fail closed.
     * Never populate these limits from logic-only defaults or UART. */
    static const BoardTrial power={
        .measured={0}, .max_ticks=0u, .max_ma=0u, .max_permille=0u,
        .interlock_ok=NULL, .cutoff_armed=LksProtection_CutoffReady
    };
    return board_power_configured(&power) ? &power : NULL;
#endif
}

#define BOARD_HEARTBEAT_IO  (GPIO_Pin_6)

void board_pwm_inputs_off(void)
{
    GPIO_InitTypeDef gpio = {0};
    unsigned int pin;

    SYS_ModuleClockCmd(SYS_Module_GPIO, ENABLE);

    /* Attempt MOE clear first. Even if it sticks, replace each AF request
     * only with its verified inactive level. Never write an active GPIO. */
    GPIO_ResetBits(GPIO1, BOARD_PWM_HIGH_SIDE_PINS);
    GPIO_SetBits(GPIO1, BOARD_PWM_LOW_SIDE_PINS);
    __DSB();
#ifndef LKS_BENCH_BUILD
    /* Do not expose a stale latch. Protection checks mux and pad readback
     * and keeps the independent cutoff running on a failed handoff. */
    if ((GPIO_ReadOutputData(GPIO1) & BOARD_PWM_PIN_MASK)!=BOARD_PWM_LOW_SIDE_PINS)
        return;
#endif
    for (pin = BOARD_PWM_FIRST_PIN; pin <= BOARD_PWM_LAST_PIN; ++pin) {
        GPIO_PinAFConfig(GPIO1, pin, AF0_GPIO);
    }
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = BOARD_PWM_PIN_MASK;
#ifdef LKS_BENCH_BUILD
    gpio.GPIO_Mode = GPIO_Mode_OUT;
#else
    gpio.GPIO_Mode = GPIO_Mode_IO; /* Retain PIE for actual pad readback. */
#endif
    gpio.GPIO_PuPd = GPIO_PuPd_NOPULL;
    GPIO_Init(GPIO1, &gpio);
}

static void board_init_heartbeat(void)
{
    GPIO_InitTypeDef gpio = {0};

    GPIO_PinAFConfig(GPIO0, GPIO_PinSource_6, AF0_GPIO);
    GPIO_ResetBits(GPIO0, BOARD_HEARTBEAT_IO);

    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = BOARD_HEARTBEAT_IO;
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    gpio.GPIO_PuPd = GPIO_PuPd_NOPULL;
    GPIO_Init(GPIO0, &gpio);
}

void board_init_safe(void)
{
    __disable_irq();

    board_pwm_inputs_off(); // 初始化PWM通道信号输出

    /* Vendor SDK V3.16, internal oscillator: 48 MHz for A0 testing. */
    SYS_MclkChoice(SYS_MCLK_48M_RC); // 选择系统时钟为48MHz内部RC振荡器, PLL来源于内部8Mhz

    /* Bench-only policy: no unexpected watchdog reset in A0. */
    IWDG_DISABLE(); // 防止仿真时看门狗复位, 实际使用需要开启

    board_init_heartbeat(); // 初始化心跳灯, 用于指示MCU工作状态
    __enable_irq();
}

void board_heartbeat_toggle(void)
{
    if (GPIO_ReadOutputDataBit(GPIO0, BOARD_HEARTBEAT_IO) != 0u) {
        GPIO_ResetBits(GPIO0, BOARD_HEARTBEAT_IO);
    } else {
        GPIO_SetBits(GPIO0, BOARD_HEARTBEAT_IO);
    }
}


/* P0 diagnostic stimulus on the detached core board's P0.0 header. */
#ifdef LKS_BENCH_BUILD
void board_p0_stimulus_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    GPIO_ResetBits(GPIO0, GPIO_Pin_0);
    GPIO_PinAFConfig(GPIO0, GPIO_PinSource_0, AF0_GPIO);
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_0;
    gpio.GPIO_Mode=GPIO_Mode_OUT;
    GPIO_Init(GPIO0, &gpio);
}

void board_p0_stimulus_set(uint32_t high)
{
    if (high == 1u) GPIO_SetBits(GPIO0, GPIO_Pin_0);
    else GPIO_ResetBits(GPIO0, GPIO_Pin_0);
}

#endif

void board_stop_init(void)
{
    GPIO_InitTypeDef gpio = {0};
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_12;
    gpio.GPIO_Mode=GPIO_Mode_IN;
    gpio.GPIO_PuPd=GPIO_PuPd_NOPULL;
    GPIO_PinAFConfig(GPIO2,GPIO_PinSource_12,AF0_GPIO);
    GPIO_Init(GPIO2,&gpio);
}

bool board_stop_pressed(void)
{
    return GPIO_ReadInputDataBit(GPIO2,GPIO_Pin_12)==0u;
}

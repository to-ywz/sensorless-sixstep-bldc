/** @file lks_clock.c
 *  @brief Accumulate core ticks across foreground and interrupt calls.
 */
#include "lks_clock.h"
#include "lks_protection.h"
#include "lks32mc07x_lib.h"

static uint32_t previous, elapsed;
void lks_clock_init(void)
{
    SysTick->LOAD=0xffffffu;
    SysTick->VAL=0u;
    SysTick->CTRL=SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk;
    previous=SysTick->VAL;
    elapsed=0u;
}

uint32_t lks_clock_peek(void)
{
    return elapsed+((previous-SysTick->VAL)&0xffffffu);
}

uint32_t lks_clock_now(void)
{
    uint32_t key=LksProtection_EnterCritical();
    uint32_t now=SysTick->VAL;
    elapsed+=(previous-now)&0xffffffu;
    previous=now;
    uint32_t ticks=elapsed;
    LksProtection_ExitCritical(key);
    return ticks;
}

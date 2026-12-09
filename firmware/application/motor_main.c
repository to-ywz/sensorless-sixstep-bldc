/** @file motor_main.c
 *  @brief Safe board startup and formal Motor Control entry.
 */
#include "motor_runtime.h"
#include "board_init.h"
#include "lks32mc07x_lib.h"
#include "../platform/lks32mc071/lks_clock.h"

int main(void)
{
    GPIO_InitTypeDef gpio;
    board_init_safe();
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin=GPIO_Pin_12;
    gpio.GPIO_Mode=GPIO_Mode_IN;
    gpio.GPIO_PuPd=GPIO_PuPd_NOPULL;
    GPIO_PinAFConfig(GPIO2,GPIO_PinSource_12,AF0_GPIO);
    GPIO_Init(GPIO2,&gpio);
    lks_clock_init();
    motor_runtime_init();
    for (;;) motor_runtime_poll();
}

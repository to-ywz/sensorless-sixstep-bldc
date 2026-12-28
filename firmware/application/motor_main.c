/** @file motor_main.c
 *  @brief Safe board startup and formal Motor Control entry.
 */
#include "motor_runtime.h"
#include "board_init.h"
#include "diagnostic/diagnostic.h"
#include "motor_monitor.h"
#include "../platform/lks32mc071/lks_clock.h"

int main(void)
{
    board_init_safe();
    board_stop_init();
    lks_clock_init();
    motor_runtime_init(0); /* No qualified BEMF profile on the power board. */
    for (;;) {
        motor_runtime_poll();
        uint32_t start=lks_clock_now();
        diagnostic_poll(start);
        motor_monitor_diagnostic(start);
    }
}

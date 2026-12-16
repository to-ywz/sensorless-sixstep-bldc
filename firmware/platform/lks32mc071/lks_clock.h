/** @file lks_clock.h
 *  @brief MCU071 free-running SysTick timebase.
 */
#ifndef LKS_CLOCK_H
#define LKS_CLOCK_H
#include <stdint.h>
/** Initialize the core-clock counter before starting interrupt clients. */
void lks_clock_init(void);
/** Return accumulated core ticks. Call within one 24-bit hardware wrap. */
uint32_t lks_clock_now(void);
/** Diagnostic estimate only. Caller must reject concurrent clock writers. */
uint32_t lks_clock_peek(void);
#endif

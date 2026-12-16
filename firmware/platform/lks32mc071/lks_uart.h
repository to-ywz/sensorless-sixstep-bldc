#ifndef LKS_UART_H
#define LKS_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t tx_dropped;
    uint32_t rx_overflow;
    uint32_t rx_errors;
} LksUartStats;

void lks_uart_init(void);
/** Foreground only. One bounded TX progress check, including during mode changes. */
void lks_uart_service(void);
bool lks_uart_send(const void *data, size_t length);
bool lks_uart_receive(uint8_t *byte, bool *discontinuity);
bool lks_uart_idle(void);
/** True if TX is quarantined. RX and STOP handling remain available. */
bool lks_uart_tx_failed(void);
LksUartStats lks_uart_stats(void);
void lks_uart_irq(void);

#endif

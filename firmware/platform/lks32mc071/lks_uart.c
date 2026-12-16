#if defined(BENCH_DEBUG_UART) || !defined(LKS_BENCH_BUILD)
/** @file lks_uart.c
 *  @brief UART0 interrupt RX and foreground-managed TX ring.
 */
#include "lks_uart.h"
#include "lks32mc07x_lib.h"
#include "../../board/lks_evb_mvpowpre/board_uart.h"

enum { TX_SIZE = 256, RX_SIZE = 64 };
#define RX_ERRORS (UART_IF_StopError | UART_IF_CheckError | UART_IF_RX_OV)
#define RX_IRQS (UART_IF_RcvOver | RX_ERRORS)

/* Keep bench/legacy IRQ transport selectable until board qualification. */
#if (!defined(LKS_BENCH_BUILD) && !defined(MOTOR_U_CMP_DIAG) && !defined(RT01_TX_IRQ)) || defined(TEST_TX_DMA)
#define UART_TX_DMA
#endif
static uint8_t tx[TX_SIZE], rx[RX_SIZE];
static volatile uint8_t tx_read, tx_write, rx_read, rx_write;
static volatile bool transmitting, rx_gap;
static volatile LksUartStats stats;

#ifdef UART_TX_DMA
/* MCU07x manual 16/17. CH3 is the lowest priority channel. Its interrupt
 * stays masked. Only foreground owns the TX indices and drives this service. */
enum { DMA_ENABLE=1u, DMA_ROUNDS=2u, DMA_SOURCE_INCREMENT=64u,
       UART_DONE_EMPTY=3u, SYSTICK_MASK=0xffffffu };
static uint8_t owned;
static uint32_t started, drain_at, drain_ticks;
static bool tx_failed;

/** Quarantine uncertain DMA ownership until reinitialization. RX stays live. */
static void tx_fail(void)
{
    BOARD_UART->RE=0u;
    DMA_CHN3->CCR=0u;
    tx_failed=true;
    ++stats.tx_dropped;
}

/** Start one linear span. A CPU prime generates the first TX-empty event.
 * Do not depend on an empty event being generated at UART reset. */
static void tx_start(void)
{
    unsigned span=(uint8_t)(tx_write-tx_read);
    unsigned contiguous=TX_SIZE-(unsigned)tx_read;
    if (span>contiguous) span=contiguous;
    if (!span) return;
    if (DMA_CHN3->CCR & DMA_ENABLE) { tx_fail(); return; }
    BOARD_UART->IF=UART_IF_SendOver | UART_IF_SendBufEmpty;
    if (span>1u) {
        DMA_TOP->IF=DMA_IF_CH3;
        DMA_CHN3->CTMS=span-1u;
        /* SDK DMA_Init retries forever on a CTMS mismatch. Fail closed here. */
        if (DMA_CHN3->CTMS!=span-1u) { tx_fail(); return; }
        DMA_CHN3->SADR=(uintptr_t)&tx[tx_read+1u];
        DMA_CHN3->DADR=(uintptr_t)&BOARD_UART->BUFF;
        DMA_CHN3->REN=DMA_REQ_UART0_TX;
        __DMB();
        DMA_CHN3->CCR=DMA_SOURCE_INCREMENT | DMA_ROUNDS | DMA_ENABLE;
        owned=(uint8_t)span;
        /* Enable the request before the first load can raise TX_EMPTY. */
        BOARD_UART->RE=TX_BUF_DMA_RE;
    }
    transmitting=true;
    started=SysTick->VAL;
    BOARD_UART->BUFF=tx[tx_read];
    if (!owned) {
        ++tx_read;
        drain_at=SysTick->VAL;
    }
}

void lks_uart_service(void)
{
    if (!transmitting || tx_failed) return;
    uint32_t now=SysTick->VAL;
    /* At 115200 a maximum span takes <23 ms. No retry, even on a lost request. */
    if (((started-now)&SYSTICK_MASK)>4800000u || (BOARD_UART->IF & UART_IF_TX_OV)) {
        tx_fail();
        return;
    }
    if (owned) {
        if (!(DMA_TOP->IF & DMA_IF_CH3) || (DMA_CHN3->CCR & DMA_ENABLE)) return;
        BOARD_UART->RE=0u;
        DMA_TOP->IF=DMA_IF_CH3;
        __DMB();
        tx_read=(uint8_t)(tx_read+owned);
        owned=0u;
        drain_at=SysTick->VAL;
        return;
    }
    /* IF.TX_DONE can be left over from an earlier byte. Allow two 8N1
     * characters for buffer + shifter, and require both live status bits. */
    if (((drain_at-now)&SYSTICK_MASK)<drain_ticks ||
        (BOARD_UART->STT & UART_DONE_EMPTY)!=UART_DONE_EMPTY) return;
    transmitting=false;
    tx_start();
}
#else
void lks_uart_service(void) {}

static void tx_next(void)
{
    transmitting = tx_read != tx_write;
    if (transmitting) {
        BOARD_UART->BUFF = tx[tx_read++];
    }
}

#endif

void lks_uart_init(void)
{
    GPIO_InitTypeDef gpio;
    uint32_t clock = SYS_ReadMcuClk() / (SYS_CLK_DIV2 + 1u);
    uint32_t divisor = (clock + BOARD_UART_BAUD / 2u) / BOARD_UART_BAUD - 1u;
    NVIC_DisableIRQ(BOARD_UART_IRQ);
    SYS_ModuleClockCmd(BOARD_UART_CLOCK_GATE, ENABLE);
    BOARD_UART->IE = 0;
    tx_read = tx_write = rx_read = rx_write = 0;
    rx_gap = transmitting = false;
    stats = (LksUartStats){0};
    BOARD_UART->CTRL = 0;
    BOARD_UART->IOC = 0;
    BOARD_UART->RE = 0;
    BOARD_UART->DIVL = divisor & 0xffu;
    BOARD_UART->DIVH = divisor >> 8;
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = 1u << BOARD_UART_RX_SOURCE;
    gpio.GPIO_Mode = GPIO_Mode_IN;
    gpio.GPIO_PuPd = GPIO_PuPd_UP;
    GPIO_Init(BOARD_UART_RX_PORT, &gpio);
    gpio.GPIO_Pin = 1u << BOARD_UART_TX_SOURCE;
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    gpio.GPIO_PuPd = GPIO_PuPd_NOPULL;
    GPIO_SetBits(BOARD_UART_TX_PORT, gpio.GPIO_Pin);
    GPIO_Init(BOARD_UART_TX_PORT, &gpio);
    GPIO_PinAFConfig(BOARD_UART_RX_PORT, BOARD_UART_RX_SOURCE, BOARD_UART_AF);
    GPIO_PinAFConfig(BOARD_UART_TX_PORT, BOARD_UART_TX_SOURCE, BOARD_UART_AF);
    BOARD_UART->IF = 0x1ffu;
#ifdef UART_TX_DMA
    DMA_TOP->CTRL=1u;
    DMA_TOP->IE &= ~DMA_IF_CH3;
    DMA_CHN3->CCR=0u;
    DMA_CHN3->REN=0u;
    DMA_TOP->IF=DMA_IF_CH3;
    owned=0u;
    tx_failed=false;
    drain_ticks=22u*(divisor+1u)*(SYS_CLK_DIV2+1u);
    BOARD_UART->IE=RX_IRQS;
#else
    BOARD_UART->IE = RX_IRQS | UART_IF_SendOver;
#endif
    NVIC_ClearPendingIRQ(BOARD_UART_IRQ);
    NVIC_SetPriority(BOARD_UART_IRQ, (1u << __NVIC_PRIO_BITS) - 1u);
    NVIC_EnableIRQ(BOARD_UART_IRQ);
}

bool lks_uart_send(const void *data, size_t length)
{
    const uint8_t *bytes = data;
    uint8_t write = tx_write;
    size_t i;
#ifdef UART_TX_DMA
    if (tx_failed) { ++stats.tx_dropped; return false; }
#endif
    if (length > (uint8_t)(tx_read - write - 1u)) {
        ++stats.tx_dropped;
        return false;
    }
    for (i = 0; i < length; ++i) {
        tx[write++] = bytes[i];
    }
#ifdef UART_TX_DMA
    tx_write=write;
    if (!transmitting) tx_start();
    return !tx_failed;
#else
    NVIC_DisableIRQ(BOARD_UART_IRQ);
    __DMB();
    tx_write = write;
    if (!transmitting && tx_read != tx_write) {
        BOARD_UART->IF = UART_IF_SendOver;
        tx_next();
    }
    NVIC_EnableIRQ(BOARD_UART_IRQ);
    return true;
#endif
}

bool lks_uart_receive(uint8_t *byte, bool *discontinuity)
{
    bool available;
    NVIC_DisableIRQ(BOARD_UART_IRQ);
    *discontinuity = rx_gap;
    if (rx_gap) {
        rx_read = rx_write;
        rx_gap = false;
    }
    available = rx_read != rx_write;
    if (available) {
        *byte = rx[rx_read];
        rx_read = (rx_read + 1u) & (RX_SIZE - 1u);
    }
    NVIC_EnableIRQ(BOARD_UART_IRQ);
    return available;
}

bool lks_uart_tx_failed(void)
{
#ifdef UART_TX_DMA
    return tx_failed;
#else
    return false;
#endif
}

bool lks_uart_idle(void)
{
    return !lks_uart_tx_failed() && !transmitting && tx_read==tx_write;
}

LksUartStats lks_uart_stats(void)
{
    LksUartStats snapshot;
    NVIC_DisableIRQ(BOARD_UART_IRQ);
    snapshot = stats;
    NVIC_EnableIRQ(BOARD_UART_IRQ);
    return snapshot;
}

void lks_uart_irq(void)
{
    uint32_t flags = BOARD_UART->IF & BOARD_UART->IE;
    if (flags & RX_IRQS) {
        uint8_t byte = (uint8_t)BOARD_UART->BUFF;
        uint8_t next = (rx_write + 1u) & (RX_SIZE - 1u);
        if (flags & RX_ERRORS) {
            ++stats.rx_errors;
            rx_gap = true;
        } else if (next == rx_read) {
            ++stats.rx_overflow;
            rx_gap = true;
        } else {
            rx[rx_write] = byte;
            rx_write = next;
        }
    }
    BOARD_UART->IF = flags;
#ifndef UART_TX_DMA
    if (flags & UART_IF_SendOver) {
        tx_next();
    }
#endif
}
#endif

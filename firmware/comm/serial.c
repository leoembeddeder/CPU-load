/*
 * Buffered serial port: USART2 + DMA1 Stream5/6 + two ring buffers.
 * See serial.h for the overview of the three modes.
 *
 * Concurrency rules
 *  - RX ring: producer = USART/DMA ISRs (or serial_read() in POLL mode),
 *             consumer = main loop.
 *  - TX ring: producer = main loop, consumer = USART ISR (IRQ) or the DMA
 *             TX-complete ISR (DMA).
 *  - USART2, DMA1 Stream5 and Stream6 share one priority level, so their
 *    handlers never pre-empt each other; rx_dma_process() and the TX DMA
 *    state need no locking between ISRs.
 *  - The main loop only needs a short critical section where it does a
 *    read-modify-write on a register or state an ISR also writes
 *    (CR1.TXEIE, starting a TX DMA transfer).
 */

#include "serial.h"

#include <string.h>

#include "board.h"
#include "critical.h"
#include "dma.h"
#include "nvic.h"
#include "rcc.h"
#include "ringbuf.h"
#include "uart.h"

#define RX_RING_SIZE    512U
#define TX_RING_SIZE    1024U
#define RX_DMA_SIZE     128U        /* HT interrupt every 64 bytes */

#define VCP             BOARD_VCP_UART
#define DMA_RX          BOARD_VCP_DMA_RX_STREAM
#define DMA_TX          BOARD_VCP_DMA_TX_STREAM
#define DMA_RX_NUM      BOARD_VCP_DMA_RX_STREAM_NUM
#define DMA_TX_NUM      BOARD_VCP_DMA_TX_STREAM_NUM

static uint8_t s_rx_storage[RX_RING_SIZE];
static uint8_t s_tx_storage[TX_RING_SIZE];
static uint8_t s_rx_dma_buf[RX_DMA_SIZE];

static ringbuf_t s_rx;
static ringbuf_t s_tx;

static volatile serial_mode_t s_mode = SERIAL_MODE_POLL;
static serial_stats_t s_stats;
static uint32_t s_baud_actual;

static uint32_t          s_rx_dma_last;     /* ISR context only */
static volatile bool     s_tx_dma_busy;
static volatile uint32_t s_tx_dma_len;

/* ------------------------------------------------------------------------ */
/* Common RX helpers                                                        */
/* ------------------------------------------------------------------------ */

static volatile bool s_rx_new;          /* bytes pushed since the last hook */

__attribute__((weak)) void serial_rx_hook(void)
{
}

__attribute__((weak)) void serial_tx_wait_hook(void)
{
}

static void rx_hook_if_new(void)
{
    if (s_rx_new) {
        s_rx_new = false;
        serial_rx_hook();
    }
}

static void rx_push(uint8_t byte)
{
    if (rb_put(&s_rx, byte)) {
        s_stats.rx_bytes++;
        s_rx_new = true;
    } else {
        s_stats.rx_dropped++;
    }
}

static void count_errors(uint32_t sr)
{
    if (sr & USART_SR_ORE) { s_stats.overrun++; }
    if (sr & USART_SR_FE)  { s_stats.framing++; }
    if (sr & USART_SR_NE)  { s_stats.noise++;   }
    if (sr & USART_SR_PE)  { s_stats.parity++;  }
}

/* RX path shared by POLL mode and the RXNE interrupt.
   SR read followed by DR read clears RXNE, ORE, NF, FE and PE. */
static void rx_from_dr(uint32_t sr)
{
    uint8_t data = (uint8_t)VCP->DR;
    count_errors(sr);
    if (sr & USART_SR_RXNE) {
        rx_push(data);
    }
}

static void poll_rx(void)
{
    uint32_t sr;
    while ((sr = VCP->SR) & (USART_SR_RXNE | USART_SR_ORE)) {
        rx_from_dr(sr);
    }
}

/* ------------------------------------------------------------------------ */
/* DMA helpers                                                              */
/* ------------------------------------------------------------------------ */

/* Move everything the DMA has written since last time into the RX ring.
   NDTR counts down from RX_DMA_SIZE and reloads in circular mode, so the
   DMA write position is RX_DMA_SIZE - NDTR. Called only from ISRs (or with
   interrupts masked). */
static void rx_dma_process(void)
{
    uint32_t pos = RX_DMA_SIZE - DMA_RX->NDTR;
    if (pos >= RX_DMA_SIZE) {
        pos = 0U;
    }
    if (pos == s_rx_dma_last) {
        return;
    }

    if (pos > s_rx_dma_last) {
        for (uint32_t i = s_rx_dma_last; i < pos; i++) {
            rx_push(s_rx_dma_buf[i]);
        }
    } else {
        /* write position wrapped: tail of buffer, then head */
        for (uint32_t i = s_rx_dma_last; i < RX_DMA_SIZE; i++) {
            rx_push(s_rx_dma_buf[i]);
        }
        for (uint32_t i = 0U; i < pos; i++) {
            rx_push(s_rx_dma_buf[i]);
        }
    }
    s_rx_dma_last = pos;
}

static void rx_dma_start(void)
{
    dma_stream_disable(DMA_RX);
    dma_clear_flags(BOARD_VCP_DMA, DMA_RX_NUM, DMA_FLAG_ALL);

    DMA_RX->PAR  = (uint32_t)&VCP->DR;
    DMA_RX->M0AR = (uint32_t)s_rx_dma_buf;
    DMA_RX->NDTR = RX_DMA_SIZE;
    DMA_RX->FCR  = 0U;                                  /* direct mode */
    DMA_RX->CR   = (BOARD_VCP_DMA_CHANNEL << DMA_SxCR_CHSEL_Pos)
                 | DMA_SxCR_PL_1                        /* high priority */
                 | DMA_SxCR_MINC                        /* byte -> next slot */
                 | DMA_SxCR_CIRC                        /* never stops */
                 | DMA_SxCR_HTIE | DMA_SxCR_TCIE | DMA_SxCR_TEIE;
                 /* DIR = 00 periph->mem, PSIZE = MSIZE = 8 bit */
    s_rx_dma_last = 0U;
    DMA_RX->CR |= DMA_SxCR_EN;
}

/* Start a TX DMA transfer for the next contiguous block of the TX ring, if
   the stream is idle. Call with interrupts masked or from the TX ISR. */
static void tx_dma_start_if_idle(void)
{
    const uint8_t *p;

    if (s_tx_dma_busy) {
        return;
    }
    uint32_t n = rb_peek_contig(&s_tx, &p);
    if (n == 0U) {
        return;
    }

    dma_clear_flags(BOARD_VCP_DMA, DMA_TX_NUM, DMA_FLAG_ALL);
    DMA_TX->M0AR = (uint32_t)p;
    DMA_TX->NDTR = n;
    s_tx_dma_len = n;
    s_tx_dma_busy = true;
    DMA_TX->CR |= DMA_SxCR_EN;
}

static void tx_dma_setup(void)
{
    dma_stream_disable(DMA_TX);
    dma_clear_flags(BOARD_VCP_DMA, DMA_TX_NUM, DMA_FLAG_ALL);

    DMA_TX->PAR = (uint32_t)&VCP->DR;
    DMA_TX->FCR = 0U;
    DMA_TX->CR  = (BOARD_VCP_DMA_CHANNEL << DMA_SxCR_CHSEL_Pos)
                | DMA_SxCR_DIR_0                        /* mem -> periph */
                | DMA_SxCR_MINC
                | DMA_SxCR_TCIE | DMA_SxCR_TEIE;        /* low priority */
    s_tx_dma_busy = false;
    s_tx_dma_len = 0U;
}

/* ------------------------------------------------------------------------ */
/* Interrupt handlers                                                       */
/* ------------------------------------------------------------------------ */

void USART2_IRQHandler(void)
{
    uint32_t sr  = VCP->SR;
    uint32_t cr1 = VCP->CR1;

    s_stats.uart_irqs++;

    if (s_mode == SERIAL_MODE_IRQ) {
        if (sr & (USART_SR_RXNE | USART_SR_ORE)) {
            rx_from_dr(sr);
        }
        if ((cr1 & USART_CR1_TXEIE) && (sr & USART_SR_TXE)) {
            uint8_t byte;
            if (rb_get(&s_tx, &byte)) {
                VCP->DR = byte;
                s_stats.tx_bytes++;
            } else {
                VCP->CR1 = cr1 & ~USART_CR1_TXEIE;      /* nothing left */
            }
        }
    } else if (s_mode == SERIAL_MODE_DMA) {
        if (sr & (USART_SR_IDLE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
            /* SR then DR read clears IDLE and the error flags. With DMAR
               set the DMA normally has already taken the data byte, so
               this read does not steal one. */
            (void)VCP->DR;
            count_errors(sr);
            if (sr & USART_SR_IDLE) {
                s_stats.idle_events++;
                rx_dma_process();       /* deliver a short burst now */
            }
        }
    }
    rx_hook_if_new();
}

void DMA1_Stream5_IRQHandler(void)          /* USART2 RX */
{
    uint32_t flags = dma_get_flags(BOARD_VCP_DMA, DMA_RX_NUM);
    dma_clear_flags(BOARD_VCP_DMA, DMA_RX_NUM, flags);
    s_stats.dma_rx_irqs++;

    rx_dma_process();

    if (flags & DMA_FLAG_TE) {
        /* Hardware cleared EN on the error; restart the circular stream */
        s_stats.dma_errors++;
        rx_dma_start();
    }
    rx_hook_if_new();
}

void DMA1_Stream6_IRQHandler(void)          /* USART2 TX */
{
    uint32_t flags = dma_get_flags(BOARD_VCP_DMA, DMA_TX_NUM);
    dma_clear_flags(BOARD_VCP_DMA, DMA_TX_NUM, flags);
    s_stats.dma_tx_irqs++;

    if (flags & DMA_FLAG_TE) {
        s_stats.dma_errors++;
    }
    if (flags & (DMA_FLAG_TC | DMA_FLAG_TE)) {
        /* Free the block only now: until TC the DMA was still reading it */
        rb_advance(&s_tx, s_tx_dma_len);
        if (!(flags & DMA_FLAG_TE)) {
            s_stats.tx_bytes += s_tx_dma_len;
        }
        s_tx_dma_len = 0U;
        s_tx_dma_busy = false;
        tx_dma_start_if_idle();         /* chain the next block, if any */
    }
}

/* ------------------------------------------------------------------------ */
/* Mode control                                                             */
/* ------------------------------------------------------------------------ */

static void irqs_enable(void)
{
    nvic_clear_pending(BOARD_VCP_IRQn);
    nvic_clear_pending(BOARD_VCP_DMA_RX_IRQn);
    nvic_clear_pending(BOARD_VCP_DMA_TX_IRQn);
    nvic_enable(BOARD_VCP_IRQn);
    if (s_mode == SERIAL_MODE_DMA) {
        nvic_enable(BOARD_VCP_DMA_RX_IRQn);
        nvic_enable(BOARD_VCP_DMA_TX_IRQn);
    }
}

static void start_mode(serial_mode_t mode)
{
    /* Throw away anything stale in DR and clear IDLE/error flags */
    (void)VCP->SR;
    (void)VCP->DR;

    s_mode = mode;

    switch (mode) {
    case SERIAL_MODE_IRQ:
        VCP->CR1 |= USART_CR1_RXNEIE;   /* also signals ORE */
        irqs_enable();
        break;

    case SERIAL_MODE_DMA:
        tx_dma_setup();
        rx_dma_start();
        VCP->CR3 |= USART_CR3_DMAR | USART_CR3_DMAT | USART_CR3_EIE;
        VCP->CR1 |= USART_CR1_IDLEIE;
        irqs_enable();
        break;

    case SERIAL_MODE_POLL:
    default:
        s_mode = SERIAL_MODE_POLL;
        break;
    }
}

static void stop_mode(void)
{
    serial_flush();                     /* let queued TX finish first */

    uint32_t pm = critical_enter();
    VCP->CR1 &= ~(USART_CR1_RXNEIE | USART_CR1_TXEIE | USART_CR1_IDLEIE);
    VCP->CR3 &= ~(USART_CR3_DMAR | USART_CR3_DMAT | USART_CR3_EIE);
    if (s_mode == SERIAL_MODE_DMA) {
        rx_dma_process();               /* keep bytes already received */
    }
    s_mode = SERIAL_MODE_POLL;
    critical_exit(pm);

    nvic_disable(BOARD_VCP_IRQn);
    nvic_disable(BOARD_VCP_DMA_RX_IRQn);
    nvic_disable(BOARD_VCP_DMA_TX_IRQn);

    dma_stream_disable(DMA_RX);
    dma_stream_disable(DMA_TX);
    dma_clear_flags(BOARD_VCP_DMA, DMA_RX_NUM, DMA_FLAG_ALL);
    dma_clear_flags(BOARD_VCP_DMA, DMA_TX_NUM, DMA_FLAG_ALL);
    s_tx_dma_busy = false;
    s_tx_dma_len = 0U;
}

void serial_init(uint32_t baud, serial_mode_t mode)
{
    (void)rb_init(&s_rx, s_rx_storage, RX_RING_SIZE);
    (void)rb_init(&s_tx, s_tx_storage, TX_RING_SIZE);
    memset(&s_stats, 0, sizeof s_stats);

    s_baud_actual = uart_init(VCP, rcc_get_pclk1(), baud);

    nvic_set_priority(BOARD_VCP_IRQn, IRQ_PRIO_COMM);
    nvic_set_priority(BOARD_VCP_DMA_RX_IRQn, IRQ_PRIO_COMM);
    nvic_set_priority(BOARD_VCP_DMA_TX_IRQn, IRQ_PRIO_COMM);

    s_mode = SERIAL_MODE_POLL;
    start_mode(mode);
}

void serial_set_mode(serial_mode_t mode)
{
    if (mode == s_mode) {
        return;
    }
    stop_mode();
    start_mode(mode);
}

serial_mode_t serial_get_mode(void)
{
    return s_mode;
}

const char *serial_mode_name(serial_mode_t mode)
{
    switch (mode) {
    case SERIAL_MODE_POLL: return "poll";
    case SERIAL_MODE_IRQ:  return "irq";
    case SERIAL_MODE_DMA:  return "dma";
    default:               return "?";
    }
}

uint32_t serial_actual_baud(void)
{
    return s_baud_actual;
}

/* ------------------------------------------------------------------------ */
/* Data path                                                                */
/* ------------------------------------------------------------------------ */

static void tx_kick(void)
{
    uint32_t pm = critical_enter();
    if (s_mode == SERIAL_MODE_IRQ) {
        VCP->CR1 |= USART_CR1_TXEIE;    /* RMW: ISR may clear it, so masked */
    } else if (s_mode == SERIAL_MODE_DMA) {
        tx_dma_start_if_idle();
    }
    critical_exit(pm);
}

size_t serial_write(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    if (s_mode == SERIAL_MODE_POLL) {
        uart_write(VCP, (const char *)p, len);
        s_stats.tx_bytes += len;
        return len;
    }

    size_t left = len;
    bool waited = false;
    while (left > 0U) {
        uint32_t n = rb_write(&s_tx, p, (uint32_t)left);
        if (n > 0U) {
            p += n;
            left -= n;
            tx_kick();
        } else {
            if (!waited) {
                waited = true;
                s_stats.tx_full_waits++;
            }
            serial_tx_wait_hook();      /* bare-metal: spin until ISR drains */
        }
    }
    return len;
}

size_t serial_read(void *data, size_t max)
{
    if (s_mode == SERIAL_MODE_POLL) {
        poll_rx();
    }
    return rb_read(&s_rx, (uint8_t *)data, (uint32_t)max);
}

bool serial_getc(char *c)
{
    uint8_t b;
    if (s_mode == SERIAL_MODE_POLL) {
        poll_rx();
    }
    if (!rb_get(&s_rx, &b)) {
        return false;
    }
    *c = (char)b;
    return true;
}

void serial_flush(void)
{
    if (s_mode != SERIAL_MODE_POLL) {
        while (!rb_is_empty(&s_tx) || s_tx_dma_busy) {
        }
    }
    uart_flush(VCP);                    /* last frame off the pin (TC) */
}

/* ------------------------------------------------------------------------ */
/* Diagnostics                                                              */
/* ------------------------------------------------------------------------ */

void serial_get_stats(serial_stats_t *out)
{
    uint32_t pm = critical_enter();     /* consistent snapshot */
    *out = s_stats;
    critical_exit(pm);
}

void serial_get_buffers(serial_buffers_t *out)
{
    out->rx_size = RX_RING_SIZE;
    out->rx_used = rb_count(&s_rx);
    out->rx_high_water = s_rx.high_water;
    out->tx_size = TX_RING_SIZE;
    out->tx_used = rb_count(&s_tx);
    out->tx_high_water = s_tx.high_water;
    out->rx_dma_size = RX_DMA_SIZE;
}

void serial_reset_stats(void)
{
    uint32_t pm = critical_enter();
    memset(&s_stats, 0, sizeof s_stats);
    s_rx.high_water = rb_count(&s_rx);
    s_tx.high_water = rb_count(&s_tx);
    critical_exit(pm);
}

bool serial_rx_pending(void)
{
    return !rb_is_empty(&s_rx);
}

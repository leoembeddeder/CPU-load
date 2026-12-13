#ifndef SERIAL_H
#define SERIAL_H

/*
 * Buffered serial port on the ST-LINK virtual COM port (USART2).
 *
 * Three interchangeable transport modes, switchable at run time so they can
 * be compared on the bench:
 *
 *   POLL  RX: main loop reads DR directly. TX: blocking, byte by byte.
 *         Bytes are lost (ORE) if the loop is late by more than 1 char time.
 *   IRQ   RX: RXNE interrupt -> RX ring. TX: TX ring -> TXE interrupt.
 *         One interrupt per byte in each direction.
 *   DMA   RX: DMA1 Stream5 in circular mode into a 128-byte buffer; the
 *         half/full-transfer and USART IDLE interrupts move new bytes into
 *         the RX ring. TX: contiguous blocks of the TX ring handed to
 *         DMA1 Stream6. A few interrupts per burst instead of per byte.
 *
 * The application only ever sees serial_read()/serial_write(), so the mode
 * is invisible above this layer.
 *
 * serial_write() blocks while the TX ring is full. Do not call it with
 * interrupts disabled or from an ISR; use uart_putc() for those cases.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    SERIAL_MODE_POLL = 0,
    SERIAL_MODE_IRQ,
    SERIAL_MODE_DMA,
} serial_mode_t;

typedef struct {
    uint32_t rx_bytes;      /* bytes delivered into the RX ring */
    uint32_t tx_bytes;      /* bytes handed to the USART */
    uint32_t rx_dropped;    /* RX ring full: byte discarded */
    uint32_t tx_full_waits; /* serial_write() had to wait for TX ring space */
    uint32_t uart_irqs;     /* USART2 interrupt entries */
    uint32_t dma_rx_irqs;   /* DMA1 Stream5 interrupt entries */
    uint32_t dma_tx_irqs;   /* DMA1 Stream6 interrupt entries */
    uint32_t idle_events;   /* USART IDLE line detections (DMA mode) */
    uint32_t overrun;       /* USART ORE */
    uint32_t framing;       /* USART FE */
    uint32_t noise;         /* USART NF */
    uint32_t parity;        /* USART PE */
    uint32_t dma_errors;    /* DMA transfer errors */
} serial_stats_t;

typedef struct {
    uint32_t rx_size;
    uint32_t rx_used;
    uint32_t rx_high_water;
    uint32_t tx_size;
    uint32_t tx_used;
    uint32_t tx_high_water;
    uint32_t rx_dma_size;
} serial_buffers_t;

void          serial_init(uint32_t baud, serial_mode_t mode);
void          serial_set_mode(serial_mode_t mode);
serial_mode_t serial_get_mode(void);
const char   *serial_mode_name(serial_mode_t mode);
uint32_t      serial_actual_baud(void);

size_t serial_write(const void *data, size_t len);
size_t serial_read(void *data, size_t max);
bool   serial_getc(char *c);
/* True if received bytes are waiting in the RX ring (IRQ/DMA modes). */
bool   serial_rx_pending(void);
void   serial_flush(void);

/* Hooks with empty weak defaults (overridden by the FreeRTOS build):
   serial_rx_hook()      called at the end of a USART2 / DMA RX interrupt
                         that put at least one byte into the RX ring, so a
                         task can block until input arrives;
   serial_tx_wait_hook() called by serial_write() each time it finds the
                         TX ring full, so the caller can sleep instead of
                         spinning. */
void serial_rx_hook(void);
void serial_tx_wait_hook(void);

void serial_get_stats(serial_stats_t *out);
void serial_get_buffers(serial_buffers_t *out);
void serial_reset_stats(void);

#endif /* SERIAL_H */

#ifndef EVENTLOG_H
#define EVENTLOG_H

/*
 * System event log.
 *
 * A ring of 64 fixed-size 16-byte entries in .noinit RAM, so the history
 * leading up to a soft reset or a fault is still there after the reboot.
 * Entries hold only numbers (no pointers or strings), which means they can
 * be copied to flash as-is and decoded by a later firmware build.
 *
 * eventlog_add() is safe to call from interrupts (short critical section).
 * "log save" copies the ring to flash sector 7 with a CRC-protected header.
 */

#include <stdbool.h>
#include <stdint.h>

#define EVENTLOG_CAPACITY   64U

typedef enum {
    EV_LVL_INFO = 0,
    EV_LVL_WARN,
    EV_LVL_ERROR,
} ev_level_t;

/* Append-only list: codes are stored in RAM and flash, never renumber. */
typedef enum {
    EV_NONE = 0,
    EV_BOOT,                /* value: boot count */
    EV_RESET_CAUSE,         /* value: RCC_CSR reset flags */
    EV_CLOCK_FAIL,          /* value: rcc_status_t */
    EV_FAULT,               /* value: faulting PC (from previous boot) */
    EV_LOG_CLEARED,
    EV_LOG_SAVED,           /* value: entries saved */
    EV_LOG_SAVE_FAIL,       /* value: flash_status_t */
    EV_UART_OVERRUN,        /* value: new ORE count since last check */
    EV_UART_FRAMING,
    EV_UART_NOISE,
    EV_UART_PARITY,
    EV_UART_RX_DROP,        /* RX ring full */
    EV_DMA_ERROR,
    EV_SERIAL_MODE,         /* value: serial_mode_t */
    EV_TIMER_LATE,          /* value: new late TIM6 ticks */
    EV_TIMER_RATE,          /* value: new rate in Hz (0 = stopped) */
    EV_BUTTON,              /* value: new blink period */
    EV_GPIO_WRITE,          /* value: (port << 8) | (pin << 1) | level */
    EV_GPIO_MODE,           /* value: (port << 8) | (pin << 2) | mode */
    EV_STACK_HIGH,          /* value: stack peak in bytes */
    EV_LOOP_STALL,          /* value: longest main loop pass in us */
    EV_DIE_TEMP_HIGH,       /* value: measured die temperature, centi-C */
    EV_SIM_VIB_HIGH,        /* value: simulated vibration RMS, mg */
    EV_RTOS_STACK_OVF,      /* value: first 4 chars of the task name */
    EV_RTOS_ALLOC_FAIL,     /* value: free heap bytes */
    EV_RTOS_ASSERT,         /* value: source line of the failed configASSERT */
    EV_WATCHDOG,            /* value: missing check-ins, bit = watchdog_job_t */
    EV_COUNT
} ev_code_t;

typedef struct {
    uint32_t time_ms;       /* uptime at the event (low 32 bits) */
    uint16_t seq;           /* running number, shows gaps after wrap */
    uint16_t boot;          /* boot count (low 16 bits) */
    uint16_t code;          /* ev_code_t */
    uint8_t  level;         /* ev_level_t */
    uint8_t  reserved;
    uint32_t value;
} ev_entry_t;

typedef struct {
    uint32_t total;         /* events added since the log was cleared */
    uint32_t stored;        /* currently held (<= capacity) */
    uint32_t overwritten;   /* lost to wrap-around */
    uint32_t by_level[3];
    bool     survived_reset;/* contents carried over from previous boot */
} ev_stats_t;

typedef enum {
    EV_SAVED_OK = 0,
    EV_SAVED_EMPTY,         /* sector erased, nothing saved yet */
    EV_SAVED_BAD_HEADER,
    EV_SAVED_BAD_CRC,
} ev_saved_status_t;

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    uint32_t boot;          /* boot count when saved */
    uint32_t time_ms;       /* uptime when saved */
    uint32_t crc;           /* CRC-32/MPEG-2 over words 1..3 + entries */
    uint32_t reserved[3];
} ev_flash_header_t;

/* cold = true clears the log (RAM content not trustworthy). */
void        eventlog_init(bool cold);

void        eventlog_add(ev_code_t code, uint32_t value);
void        eventlog_add_level(ev_code_t code, ev_level_t level, uint32_t value);

/* Copy out the i-th newest entry (0 = newest). Returns false past the end. */
bool        eventlog_get_newest(uint32_t i, ev_entry_t *out);
void        eventlog_get_stats(ev_stats_t *out);
void        eventlog_clear(void);

const char *eventlog_code_name(uint16_t code);
const char *eventlog_level_name(uint8_t level);
const char *eventlog_source_name(uint16_t code);

/* Flash persistence. Save erases sector 7 (~0.85 s measured; the CPU
   stalls on every flash read meanwhile, interrupts included). The time
   SysTick missed is added back to the uptime and returned in *stall_ms.
   Returns a flash_status_t value (0 = OK). */
int                eventlog_save(uint32_t *saved_count, uint32_t *stall_ms);
ev_saved_status_t  eventlog_saved(const ev_flash_header_t **hdr, const ev_entry_t **entries);
const char        *eventlog_saved_status_str(ev_saved_status_t st);

#endif /* EVENTLOG_H */

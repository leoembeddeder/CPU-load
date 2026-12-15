#include "eventlog.h"

#include <stddef.h>
#include <string.h>

#include "crc.h"
#include "critical.h"
#include "flash.h"
#include "sysinfo.h"
#include "systick.h"
#include "tim.h"

_Static_assert(sizeof(ev_entry_t) == 16U, "entry layout is stored in flash");
_Static_assert(sizeof(ev_flash_header_t) == 32U, "header layout is stored in flash");
_Static_assert((EVENTLOG_CAPACITY & (EVENTLOG_CAPACITY - 1U)) == 0U, "power of 2");

#define RAM_MAGIC       0xE7106A01UL    /* change when the layout changes */
#define FLASH_MAGIC     0x474F4C45UL    /* "ELOG" little-endian */
#define FLASH_VERSION   1U
#define STORAGE_SECTOR  7U

extern const uint32_t _storage_start[];     /* from the linker script */

typedef struct {
    uint32_t   magic;
    uint32_t   magic_inv;
    uint32_t   total;               /* free-running write counter */
    uint32_t   by_level[3];
    ev_entry_t entries[EVENTLOG_CAPACITY];
} ev_ram_log_t;

static ev_ram_log_t s_log __attribute__((section(".noinit")));
static bool         s_survived;

/* Snapshot for flash save, oldest first. */
static ev_entry_t   s_save_buf[EVENTLOG_CAPACITY];

typedef struct {
    const char *name;
    const char *source;
    uint8_t     level;
} ev_desc_t;

static const ev_desc_t k_desc[EV_COUNT] = {
    [EV_NONE]          = { "none",          "-",      EV_LVL_INFO  },
    [EV_BOOT]          = { "boot",          "system", EV_LVL_INFO  },
    [EV_RESET_CAUSE]   = { "reset_cause",   "system", EV_LVL_INFO  },
    [EV_CLOCK_FAIL]    = { "clock_fail",    "system", EV_LVL_ERROR },
    [EV_FAULT]         = { "fault",         "fault",  EV_LVL_ERROR },
    [EV_LOG_CLEARED]   = { "log_cleared",   "log",    EV_LVL_INFO  },
    [EV_LOG_SAVED]     = { "log_saved",     "log",    EV_LVL_INFO  },
    [EV_LOG_SAVE_FAIL] = { "log_save_fail", "log",    EV_LVL_ERROR },
    [EV_UART_OVERRUN]  = { "uart_overrun",  "serial", EV_LVL_WARN  },
    [EV_UART_FRAMING]  = { "uart_framing",  "serial", EV_LVL_WARN  },
    [EV_UART_NOISE]    = { "uart_noise",    "serial", EV_LVL_WARN  },
    [EV_UART_PARITY]   = { "uart_parity",   "serial", EV_LVL_WARN  },
    [EV_UART_RX_DROP]  = { "uart_rx_drop",  "serial", EV_LVL_WARN  },
    [EV_DMA_ERROR]     = { "dma_error",     "serial", EV_LVL_ERROR },
    [EV_SERIAL_MODE]   = { "serial_mode",   "serial", EV_LVL_INFO  },
    [EV_TIMER_LATE]    = { "timer_late",    "timer",  EV_LVL_WARN  },
    [EV_TIMER_RATE]    = { "timer_rate",    "timer",  EV_LVL_INFO  },
    [EV_BUTTON]        = { "button",        "board",  EV_LVL_INFO  },
    [EV_GPIO_WRITE]    = { "gpio_write",    "gpio",   EV_LVL_INFO  },
    [EV_GPIO_MODE]     = { "gpio_mode",     "gpio",   EV_LVL_INFO  },
    [EV_STACK_HIGH]    = { "stack_high",    "memory", EV_LVL_WARN  },
    [EV_LOOP_STALL]    = { "loop_stall",    "perf",   EV_LVL_WARN  },
    [EV_DIE_TEMP_HIGH] = { "die_temp_high", "adc",    EV_LVL_WARN  },
    [EV_SIM_VIB_HIGH]  = { "sim_vib_high",  "sim",    EV_LVL_WARN  },
    [EV_RTOS_STACK_OVF]  = { "task_stack_ovf", "rtos", EV_LVL_ERROR },
    [EV_RTOS_ALLOC_FAIL] = { "rtos_alloc_fail", "rtos", EV_LVL_ERROR },
    [EV_RTOS_ASSERT]     = { "rtos_assert",   "rtos",   EV_LVL_ERROR },
    [EV_WATCHDOG]        = { "watchdog",      "system", EV_LVL_ERROR },
};

static bool ram_log_valid(void)
{
    if (s_log.magic != RAM_MAGIC || s_log.magic_inv != ~RAM_MAGIC) {
        return false;
    }
    uint32_t sum = s_log.by_level[0] + s_log.by_level[1] + s_log.by_level[2];
    return sum == s_log.total;
}

static void ram_log_reset(void)
{
    memset(&s_log, 0, sizeof s_log);
    s_log.magic     = RAM_MAGIC;
    s_log.magic_inv = ~RAM_MAGIC;
}

void eventlog_init(bool cold)
{
    s_survived = !cold && ram_log_valid();
    if (!s_survived) {
        ram_log_reset();
    }
}

void eventlog_add_level(ev_code_t code, ev_level_t level, uint32_t value)
{
    if (level > EV_LVL_ERROR) {
        level = EV_LVL_ERROR;
    }
    uint32_t time_ms = systick_millis();
    uint16_t boot    = (uint16_t)sysinfo_boot_count();

    uint32_t key = critical_enter();
    uint32_t n = s_log.total;
    ev_entry_t *e = &s_log.entries[n & (EVENTLOG_CAPACITY - 1U)];
    e->time_ms  = time_ms;
    e->seq      = (uint16_t)n;
    e->boot     = boot;
    e->code     = (uint16_t)code;
    e->level    = (uint8_t)level;
    e->reserved = 0U;
    e->value    = value;
    s_log.by_level[level]++;
    s_log.total = n + 1U;           /* publish after the entry is complete */
    critical_exit(key);
}

void eventlog_add(ev_code_t code, uint32_t value)
{
    ev_level_t level = (code < EV_COUNT) ? (ev_level_t)k_desc[code].level : EV_LVL_ERROR;
    eventlog_add_level(code, level, value);
}

bool eventlog_get_newest(uint32_t i, ev_entry_t *out)
{
    bool ok = false;
    uint32_t key = critical_enter();
    uint32_t total  = s_log.total;
    uint32_t stored = (total < EVENTLOG_CAPACITY) ? total : EVENTLOG_CAPACITY;
    if (i < stored) {
        *out = s_log.entries[(total - 1U - i) & (EVENTLOG_CAPACITY - 1U)];
        ok = true;
    }
    critical_exit(key);
    return ok;
}

void eventlog_get_stats(ev_stats_t *out)
{
    uint32_t key = critical_enter();
    out->total       = s_log.total;
    out->stored      = (s_log.total < EVENTLOG_CAPACITY) ? s_log.total : EVENTLOG_CAPACITY;
    out->overwritten = s_log.total - out->stored;
    out->by_level[0] = s_log.by_level[0];
    out->by_level[1] = s_log.by_level[1];
    out->by_level[2] = s_log.by_level[2];
    critical_exit(key);
    out->survived_reset = s_survived;
}

void eventlog_clear(void)
{
    uint32_t key = critical_enter();
    ram_log_reset();
    critical_exit(key);
    s_survived = false;
    eventlog_add(EV_LOG_CLEARED, 0U);
}

const char *eventlog_code_name(uint16_t code)
{
    return (code < EV_COUNT) ? k_desc[code].name : "unknown";
}

const char *eventlog_source_name(uint16_t code)
{
    return (code < EV_COUNT) ? k_desc[code].source : "?";
}

const char *eventlog_level_name(uint8_t level)
{
    static const char *const k_names[] = { "INFO", "WARN", "ERR " };
    return (level <= EV_LVL_ERROR) ? k_names[level] : "????";
}

/* ---- flash persistence -------------------------------------------------
 *
 * Sector 7 layout:   [header 32 B][entry 0 (oldest)][entry 1]...
 *
 * The entries are programmed first and the header last. If power is lost
 * part-way, the header is still erased (magic = 0xFFFFFFFF) and the saved
 * copy reads as empty rather than as garbage.
 */

static uint32_t header_crc(const ev_flash_header_t *h, const ev_entry_t *entries, uint32_t count)
{
    const uint32_t *hw = (const uint32_t *)h;
    crc32_begin();
    crc32_feed(&hw[1], 3U);                     /* version/count, boot, time */
    crc32_feed((const uint32_t *)entries, count * (sizeof(ev_entry_t) / 4U));
    return crc32_result();
}

int eventlog_save(uint32_t *saved_count, uint32_t *stall_ms)
{
    /* Snapshot oldest-first so interrupts can keep logging meanwhile. */
    uint32_t key = critical_enter();
    uint32_t total = s_log.total;
    uint32_t count = (total < EVENTLOG_CAPACITY) ? total : EVENTLOG_CAPACITY;
    for (uint32_t i = 0; i < count; i++) {
        s_save_buf[i] = s_log.entries[(total - count + i) & (EVENTLOG_CAPACITY - 1U)];
    }
    critical_exit(key);

    ev_flash_header_t h;
    memset(&h, 0xFF, sizeof h);
    h.magic   = FLASH_MAGIC;
    h.version = FLASH_VERSION;
    h.count   = (uint16_t)count;
    h.boot    = sysinfo_boot_count();
    h.time_ms = systick_millis();
    h.crc     = header_crc(&h, s_save_buf, count);

    /* The erase stalls every flash read, including the SysTick handler,
       for close to a second. TIM2 keeps counting in hardware, so use it
       to put the missed milliseconds back into the uptime afterwards. */
    uint32_t us0 = tim2_us();
    uint32_t ms0 = systick_millis();

    uint32_t base = (uint32_t)_storage_start;
    flash_status_t st = flash_erase_sector(STORAGE_SECTOR);
    if (st == FLASH_OK && count != 0U) {
        st = flash_program(base + sizeof h, (const uint32_t *)s_save_buf,
                           count * (sizeof(ev_entry_t) / 4U));
    }
    if (st == FLASH_OK) {
        st = flash_program(base, (const uint32_t *)&h, sizeof h / 4U);
    }

    uint32_t real_ms    = (tim2_us() - us0) / 1000U;
    uint32_t counted_ms = systick_millis() - ms0;
    *stall_ms = (real_ms > counted_ms) ? (real_ms - counted_ms) : 0U;
    systick_add_ms(*stall_ms);

    if (st == FLASH_OK) {
        eventlog_add(EV_LOG_SAVED, count);
    } else {
        eventlog_add(EV_LOG_SAVE_FAIL, (uint32_t)st);
    }
    *saved_count = count;
    return (int)st;
}

ev_saved_status_t eventlog_saved(const ev_flash_header_t **hdr, const ev_entry_t **entries)
{
    const ev_flash_header_t *h = (const ev_flash_header_t *)_storage_start;
    const ev_entry_t *e = (const ev_entry_t *)(h + 1);
    *hdr = h;
    *entries = e;

    if (h->magic == 0xFFFFFFFFUL) {
        return EV_SAVED_EMPTY;
    }
    if (h->magic != FLASH_MAGIC || h->version != FLASH_VERSION
        || h->count > EVENTLOG_CAPACITY) {
        return EV_SAVED_BAD_HEADER;
    }
    if (header_crc(h, e, h->count) != h->crc) {
        return EV_SAVED_BAD_CRC;
    }
    return EV_SAVED_OK;
}

const char *eventlog_saved_status_str(ev_saved_status_t st)
{
    switch (st) {
    case EV_SAVED_OK:         return "ok";
    case EV_SAVED_EMPTY:      return "nothing saved";
    case EV_SAVED_BAD_HEADER: return "bad header";
    case EV_SAVED_BAD_CRC:    return "CRC mismatch";
    default:                  return "?";
    }
}

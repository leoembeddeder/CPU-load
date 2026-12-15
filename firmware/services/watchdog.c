#include "watchdog.h"

#include <stddef.h>

#include "critical.h"
#include "eventlog.h"
#include "iwdg.h"
#include "rcc.h"
#include "systick.h"

#define ALL_JOBS    ((1UL << WD_COUNT) - 1UL)
/* Longer than any healthy gap between check-ins (console: 500 ms idle),
   shorter than the fastest possible timeout (2.7 s). */
#define STALE_MS    1500U
#define WD_MAGIC    0x57444F47UL        /* "WDOG" */

const char *const watchdog_job_names[WD_COUNT] = {
    "sensor", "monitor", "io", "console", "telemetry", "display"
};

static struct {
    uint32_t magic;
    uint32_t seen;              /* check-ins since the last reload */
    uint32_t stamp_ms[WD_COUNT];/* time of each job's last check-in */
    uint32_t last_missing;      /* stuck jobs at the last watchdog reset */
    uint32_t resets;
} s_wd __attribute__((section(".noinit")));

static bool         s_caused_reset;
static volatile int s_hang = -1;

/* Which jobs had stopped when the watchdog fired? 'seen' alone cannot
   tell in the FreeRTOS build: a task that checks in right after a reload
   and then hangs counts as seen, while a slower healthy one does not. */
static uint32_t find_missing(void)
{
    uint32_t newest = 0U, missing = 0U;
    for (uint32_t i = 0U; i < (uint32_t)WD_COUNT; i++) {
        if (s_wd.stamp_ms[i] > newest) {
            newest = s_wd.stamp_ms[i];
        }
    }
    for (uint32_t i = 0U; i < (uint32_t)WD_COUNT; i++) {
        if (newest - s_wd.stamp_ms[i] > STALE_MS) {
            missing |= 1UL << i;
        }
    }
    if (missing != 0U) {
        return missing;
    }
    /* Everything stopped at the same moment. */
#if defined(USE_RTOS) && (USE_RTOS != 0)
    return ALL_JOBS;                    /* top priority task, or interrupts off */
#else
    return ALL_JOBS & ~s_wd.seen;       /* stages run in order: first one not seen */
#endif
}

void watchdog_init(bool cold, uint32_t reset_flags)
{
    if (cold || s_wd.magic != WD_MAGIC) {
        s_wd.magic = WD_MAGIC;
        s_wd.last_missing = 0U;
        s_wd.resets = 0U;
    } else if ((reset_flags & RCC_RST_IWDG) != 0U) {
        s_caused_reset = true;
        s_wd.last_missing = find_missing();
        s_wd.resets++;
        eventlog_add(EV_WATCHDOG, s_wd.last_missing);
    }
    s_wd.seen = 0U;
    for (uint32_t i = 0U; i < (uint32_t)WD_COUNT; i++) {
        s_wd.stamp_ms[i] = 0U;
    }
}

void watchdog_start(void)
{
    iwdg_start(WATCHDOG_TIMEOUT_MS);
}

void watchdog_checkin(watchdog_job_t job)
{
    while (s_hang == (int)job) {
    }
    uint32_t now = systick_millis();
    uint32_t key = critical_enter();
    s_wd.stamp_ms[job] = now;
    s_wd.seen |= 1UL << job;
    if (s_wd.seen == ALL_JOBS) {
        s_wd.seen = 0U;
        iwdg_reload();
    }
    critical_exit(key);
}

bool watchdog_caused_reset(void)
{
    return s_caused_reset;
}

uint32_t watchdog_reset_count(void)
{
    return s_wd.resets;
}

void watchdog_print_last(watchdog_print_t print)
{
    const char *suspect = NULL;
    print("Watchdog reset: no check-in from");
    for (uint32_t i = 0U; i < (uint32_t)WD_COUNT; i++) {
        if ((s_wd.last_missing & (1UL << i)) != 0U) {
            print(" ");
            print(watchdog_job_names[i]);
            if (suspect == NULL) {
                suspect = watchdog_job_names[i];
            }
        }
    }
    print(" (suspect: ");
    print(suspect != NULL ? suspect : "unknown");
    print(")\r\n");
}

void watchdog_hang(watchdog_job_t job)
{
    s_hang = (int)job;
}

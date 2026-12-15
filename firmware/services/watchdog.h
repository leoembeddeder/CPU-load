#ifndef WATCHDOG_H
#define WATCHDOG_H

/*
 * Independent watchdog (IWDG) with per-job supervision.
 *
 * Every job checks in when it has finished a pass. The IWDG is reloaded
 * only when ALL jobs have checked in since the last reload, so one stuck
 * job resets the board even if the others keep running. The check-in times
 * are in .noinit RAM: after the reset they show which jobs had stopped.
 *
 * A job is a main loop stage in the bare-metal build and a task in the
 * FreeRTOS build. The enum order matters: a stuck job also stops the ones
 * after it (later loop stages, lower priority tasks), so the first missing
 * job is the suspect.
 */

#include <stdbool.h>
#include <stdint.h>

#define WATCHDOG_TIMEOUT_MS     4000U   /* nominal; LSI 17..47 kHz: 2.7..7.5 s */

typedef enum {
    WD_SENSOR = 0,
    WD_MONITOR,
    WD_IO,
    WD_CONSOLE,
    WD_TELEMETRY,
    WD_DISPLAY,
    WD_COUNT
} watchdog_job_t;

extern const char *const watchdog_job_names[WD_COUNT];

typedef void (*watchdog_print_t)(const char *s);

/* Early in main(), after eventlog_init(): evaluates the previous run. */
void     watchdog_init(bool cold, uint32_t reset_flags);
void     watchdog_start(void);          /* cannot be stopped until a reset */
void     watchdog_checkin(watchdog_job_t job);

bool     watchdog_caused_reset(void);
uint32_t watchdog_reset_count(void);    /* since power-on */
void     watchdog_print_last(watchdog_print_t print);

void     watchdog_hang(watchdog_job_t job);     /* test: job never returns */

#endif /* WATCHDOG_H */

#ifndef PERF_H
#define PERF_H

/*
 * Performance monitoring for the superloop.
 *
 * CPU load: when the loop has nothing to do it sleeps with WFI until the
 * next interrupt (SysTick wakes it at least every 1 ms). Time spent asleep
 * is measured with TIM2, which keeps counting while the core is stopped.
 *     load = 1 - sleep_time / window,  evaluated every 1 s
 * In POLL serial mode (and with a debug loop delay) the loop never sleeps,
 * since it must keep reading the USART, so the load reads 100 %.
 *
 * Loop timing: the busy part of each pass (everything except the sleep)
 * gives the longest time the loop was unable to react to new input.
 *
 * Command timing: each CLI command is bracketed with TIM2 and the DWT
 * cycle counter.
 */

#include <stdbool.h>
#include <stdint.h>

#define PERF_WINDOW_US      1000000U

typedef struct {
    uint32_t load_permille;     /* last complete window */
    uint32_t load_min, load_max;
    uint32_t windows;
    bool     sleeping;          /* WFI allowed in the current mode */
    uint32_t loop_rate;         /* passes per second, last window */
    uint32_t loop_max_us;       /* longest busy pass since reset */
    char     last_cmd[24];
    uint32_t last_cmd_us;
    uint32_t last_cmd_cycles;
    uint32_t max_cmd_us;
    char     max_cmd[24];
} perf_stats_t;

typedef void (*perf_print_t)(const char *s);

void perf_init(void);
void perf_loop_begin(void);
void perf_loop_end(void);
/* Sleep until the next interrupt if allowed and no input is waiting. */
void perf_idle(bool allowed);
/* Close the CPU load window if it is due. perf_loop_end() does this in the
   superloop; under FreeRTOS a periodic task calls it instead. */
void perf_window_poll(void);
/* Close the CPU load window if it is due. perf_loop_end() does this in the
   superloop; under FreeRTOS a periodic task calls it instead. */
void perf_window_poll(void);

void perf_cmd_begin(void);
void perf_cmd_end(const char *line);

void perf_get(perf_stats_t *out);
void perf_reset(void);
/* Longest busy pass since the previous call (for the health monitor). */
uint32_t perf_take_loop_max_us(void);

/* Small benchmarks, each run with the ART accelerator on and off. */
void perf_bench(perf_print_t print);

#endif /* PERF_H */

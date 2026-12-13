#ifndef RTOS_APP_H
#define RTOS_APP_H

/*
 * FreeRTOS build: objects shared between rtos/main_rtos.c (tasks, hooks)
 * and rtos/cmd_rtos.c (the 'rtos' commands).
 *
 * Task         prio  period / wake-up                 work
 * sensor        4    queue from TIM6 ISR (100 Hz)     vibration RMS, slow signals, alarms
 * monitor       3    every 100 ms                     CPU load window, health checks
 * io            2    every 10 ms                      button debounce, LED blink
 * console       1    notification from UART RX ISR    line editing, CLI commands
 * telemetry     1    every 10 ms                      $TLM stream when due
 * display       1    every 50 ms                      TFT dashboard (draws every 500 ms)
 * IDLE          0    when nothing else is ready       WFI, sleep time for CPU load
 *
 * The console output (UART TX ring, line editor state) is shared by
 * console, io and telemetry and protected by one mutex.
 */

#include <stdbool.h>
#include <stdint.h>

#include "FreeRTOS.h"
#include "queue.h"
#include "semphr.h"
#include "task.h"

#define RTOS_PRIO_SENSOR    4U
#define RTOS_PRIO_MONITOR   3U
#define RTOS_PRIO_IO        2U
#define RTOS_PRIO_CONSOLE   1U
#define RTOS_PRIO_TELEMETRY 1U
#define RTOS_PRIO_DISPLAY   1U
#define RTOS_PRIO_BENCH     5U      /* temporary task of 'rtos bench' */

typedef struct {
    uint32_t samples;       /* received by the sensor task */
    uint32_t dropped;       /* queue full in the ISR */
    uint32_t lat_min;       /* ISR send -> task receive, CPU cycles */
    uint32_t lat_max;
    uint64_t lat_sum;
    uint32_t queue_max;     /* most samples ever waiting */
} rtos_sensor_stats_t;

typedef struct {
    uint32_t takes;         /* console mutex acquisitions */
    uint32_t contended;     /* ... that had to wait for another task */
    uint32_t rx_wakeups;    /* console task woken by the UART RX ISR */
    uint32_t tx_waits;      /* serial_write() slept on a full TX ring */
} rtos_console_stats_t;

extern TaskHandle_t g_task_console;

void console_lock(void);
uint32_t rtos_task_guard_base(void);
void rtos_task_guard_pause(bool pause);
void console_unlock(void);

void rtos_get_sensor_stats(rtos_sensor_stats_t *out);
void rtos_get_console_stats(rtos_console_stats_t *out);
void rtos_reset_stats(void);
UBaseType_t rtos_sample_queue_waiting(void);
uint32_t rtos_sample_queue_length(void);

void cmd_rtos_register(void);

#endif /* RTOS_APP_H */

/*
 * 'rtos' commands: scheduler state, per-task CPU time and stack use,
 * inter-task communication statistics and kernel timing benchmarks.
 */

#include <stdint.h>
#include <string.h>

#include "rtos_app.h"

#include "cli.h"
#include "dwt.h"
#include "rcc.h"

#define MAX_TASKS   10U
#define BENCH_N     1000U

static const char *state_name(eTaskState s)
{
    switch (s) {
    case eRunning:   return "running";
    case eReady:     return "ready";
    case eBlocked:   return "blocked";
    case eSuspended: return "suspended";
    case eDeleted:   return "deleted";
    default:         return "?";
    }
}

static uint32_t cyc_to_ns(uint32_t cycles)
{
    return (uint32_t)(((uint64_t)cycles * 1000000000ULL) / rcc_get_hclk());
}

/* ---- rtos tasks ------------------------------------------------------- */

static TaskStatus_t s_ts[MAX_TASKS];        /* too big for the console stack */

static cli_status_t rtos_tasks(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    configRUN_TIME_COUNTER_TYPE total = 0U;

    /* The high-water scan of our own stack reads the MPU guard bytes. */
    rtos_task_guard_pause(true);
    UBaseType_t n = uxTaskGetSystemState(s_ts, MAX_TASKS, &total);
    rtos_task_guard_pause(false);
    if (n == 0U) {
        return cli_error(CLI_ERR_EXEC, "more than %u tasks", (unsigned)MAX_TASKS);
    }

    /* Order by task number, i.e. creation order. */
    for (UBaseType_t i = 1U; i < n; i++) {
        TaskStatus_t t = s_ts[i];
        UBaseType_t j = i;
        while (j > 0U && s_ts[j - 1U].xTaskNumber > t.xTaskNumber) {
            s_ts[j] = s_ts[j - 1U];
            j--;
        }
        s_ts[j] = t;
    }

    cli_puts("task        state     prio  stack  used max   free min   cpu      run time\r\n");
    for (UBaseType_t i = 0U; i < n; i++) {
        const TaskStatus_t *t = &s_ts[i];
        uint32_t size = (uint32_t)(t->pxEndOfStack - t->pxStackBase + 1) * 4U;
        uint32_t free_min = t->usStackHighWaterMark * 4U;
        uint32_t used = size - free_min;
        uint32_t pm = (total > 0U) ? (uint32_t)((t->ulRunTimeCounter * 1000U) / total) : 0U;
        if (t->uxCurrentPriority != t->uxBasePriority) {      /* inherited */
            cli_printf("%-11s %-9s %lu>%lu", t->pcTaskName, state_name(t->eCurrentState),
                       (unsigned long)t->uxBasePriority, (unsigned long)t->uxCurrentPriority);
        } else {
            cli_printf("%-11s %-9s %-4lu", t->pcTaskName, state_name(t->eCurrentState),
                       (unsigned long)t->uxBasePriority);
        }
        cli_printf("  %5lu  %5lu %3lu%%  %5lu     %3lu.%lu%%  %9lu ms\r\n",
                   (unsigned long)size, (unsigned long)used,
                   (unsigned long)((used * 100U) / size), (unsigned long)free_min,
                   (unsigned long)(pm / 10U), (unsigned long)(pm % 10U),
                   (unsigned long)(t->ulRunTimeCounter / 1000U));
    }
    cli_printf("run time measured with TIM2 (1 us), total %lu ms since start\r\n",
               (unsigned long)(total / 1000U));
    return CLI_OK;
}

/* ---- rtos stats ------------------------------------------------------- */

static uint32_t s_sw_last, s_sw_tick;

static cli_status_t rtos_stats(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    extern volatile uint32_t g_rtos_switches;

    TickType_t now = xTaskGetTickCount();
    uint32_t sw = g_rtos_switches;
    uint32_t rate = 0U;
    if (s_sw_tick != 0U && now != s_sw_tick) {
        rate = (uint32_t)(((uint64_t)(sw - s_sw_last) * configTICK_RATE_HZ) / (now - s_sw_tick));
    }
    s_sw_last = sw;
    s_sw_tick = now;

    cli_printf("Kernel     FreeRTOS %s, %u tasks, tick %lu Hz, tick count %lu\r\n",
               tskKERNEL_VERSION_NUMBER, (unsigned)uxTaskGetNumberOfTasks(),
               (unsigned long)configTICK_RATE_HZ, (unsigned long)now);
    cli_printf("Heap       %lu of %lu bytes free, minimum ever %lu (heap_4)\r\n",
               (unsigned long)xPortGetFreeHeapSize(), (unsigned long)configTOTAL_HEAP_SIZE,
               (unsigned long)xPortGetMinimumEverFreeHeapSize());
    cli_printf("Switches   %lu total", (unsigned long)sw);
    if (rate != 0U) {
        cli_printf(", %lu/s since last 'rtos stats'", (unsigned long)rate);
    }
    cli_puts("\r\n");
    cli_printf("Stack guard  32-byte MPU region at the bottom of the running task's stack (now 0x%08lX)\r\n",
               (unsigned long)rtos_task_guard_base());

    rtos_sensor_stats_t s;
    rtos_get_sensor_stats(&s);
    cli_printf("TIM6 ISR -> sensor task queue: %lu samples, %lu dropped, %lu/%lu max waiting\r\n",
               (unsigned long)s.samples, (unsigned long)s.dropped,
               (unsigned long)s.queue_max, (unsigned long)rtos_sample_queue_length());
    if (s.samples != 0U) {
        uint32_t avg = (uint32_t)(s.lat_sum / s.samples);
        cli_printf("           latency min %lu / avg %lu / max %lu cycles (%lu / %lu / %lu ns)\r\n",
                   (unsigned long)s.lat_min, (unsigned long)avg, (unsigned long)s.lat_max,
                   (unsigned long)cyc_to_ns(s.lat_min), (unsigned long)cyc_to_ns(avg),
                   (unsigned long)cyc_to_ns(s.lat_max));
    }

    rtos_console_stats_t c;
    rtos_get_console_stats(&c);
    cli_printf("UART RX ISR -> console task notifications: %lu\r\n", (unsigned long)c.rx_wakeups);
    cli_printf("Console mutex: %lu takes, %lu had to wait; TX-full sleeps %lu\r\n",
               (unsigned long)c.takes, (unsigned long)c.contended, (unsigned long)c.tx_waits);
    return CLI_OK;
}

static cli_status_t rtos_reset(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    rtos_reset_stats();
    cli_puts("RTOS statistics cleared\r\n");
    return CLI_OK;
}

/* ---- rtos bench ------------------------------------------------------- */

typedef struct {
    uint32_t min, max;
    uint64_t sum;
} span_t;

static void span_init(span_t *s)
{
    s->min = UINT32_MAX;
    s->max = 0U;
    s->sum = 0U;
}

static void span_add(span_t *s, uint32_t v)
{
    if (v < s->min) { s->min = v; }
    if (v > s->max) { s->max = v; }
    s->sum += v;
}

static void span_print(const char *what, const span_t *s, uint32_t n)
{
    uint32_t avg = (uint32_t)(s->sum / n);
    cli_printf("  %-34s %5lu %5lu %6lu   %6lu ns\r\n", what, (unsigned long)s->min,
               (unsigned long)avg, (unsigned long)s->max, (unsigned long)cyc_to_ns(avg));
}

static TaskHandle_t s_bench_main;
static volatile uint32_t s_bench_wake;      /* DWT when the bench task woke */

static void bench_task(void *arg)
{
    (void)arg;
    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        s_bench_wake = dwt_cycles();
        xTaskNotifyGive(s_bench_main);          /* lower priority: no switch yet */
    }
}

static cli_status_t rtos_bench(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    span_t a, b, c, d;
    uint32_t v = 0U;

    cli_printf("%u iterations each, cycles at %lu MHz (min / avg / max):\r\n",
               (unsigned)BENCH_N, (unsigned long)(rcc_get_hclk() / 1000000U));
    cli_puts("                                      min   avg    max      avg\r\n");

    QueueHandle_t q = xQueueCreate(4U, sizeof(uint32_t));
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    if (q == NULL || m == NULL) {
        vQueueDelete(q);
        return cli_error(CLI_ERR_EXEC, "not enough FreeRTOS heap");
    }

    span_init(&a);
    span_init(&b);
    for (uint32_t i = 0U; i < BENCH_N; i++) {
        uint32_t t0 = dwt_cycles();
        (void)xQueueSend(q, &i, 0);
        (void)xQueueReceive(q, &v, 0);
        uint32_t t1 = dwt_cycles();
        (void)xSemaphoreTake(m, 0);
        (void)xSemaphoreGive(m);
        uint32_t t2 = dwt_cycles();
        span_add(&a, t1 - t0);
        span_add(&b, t2 - t1);
    }
    span_print("queue send + receive, no switch", &a, BENCH_N);
    span_print("mutex take + give, uncontended", &b, BENCH_N);
    vQueueDelete(q);
    vSemaphoreDelete(m);

    /* Ping-pong with a higher-priority task: give -> switch to it ->
       it gives back and blocks -> switch back here. */
    TaskHandle_t bt = NULL;
    s_bench_main = xTaskGetCurrentTaskHandle();
    if (xTaskCreate(bench_task, "bench", 160U, NULL, RTOS_PRIO_BENCH, &bt) != pdPASS) {
        return cli_error(CLI_ERR_EXEC, "not enough FreeRTOS heap");
    }
    (void)ulTaskNotifyTake(pdTRUE, 0);
    span_init(&c);
    span_init(&d);
    for (uint32_t i = 0U; i < BENCH_N; i++) {
        uint32_t t0 = dwt_cycles();
        xTaskNotifyGive(bt);                    /* switches to the bench task */
        uint32_t t1 = dwt_cycles();             /* ... and back */
        (void)ulTaskNotifyTake(pdTRUE, 0);
        span_add(&c, s_bench_wake - t0);
        span_add(&d, t1 - t0);
    }
    vTaskDelete(bt);
    span_print("notify -> higher-prio task running", &c, BENCH_N);
    span_print("round trip (two context switches)", &d, BENCH_N);

    rtos_sensor_stats_t s;
    rtos_get_sensor_stats(&s);
    if (s.samples != 0U) {
        cli_printf("  %-34s %5lu %5lu %6lu   %6lu ns   (%lu samples)\r\n",
                   "TIM6 ISR queue send -> task", (unsigned long)s.lat_min,
                   (unsigned long)(s.lat_sum / s.samples), (unsigned long)s.lat_max,
                   (unsigned long)cyc_to_ns((uint32_t)(s.lat_sum / s.samples)),
                   (unsigned long)s.samples);
    }
    cli_puts("max includes interrupts and higher-priority tasks that ran in between\r\n");
    return CLI_OK;
}

static const cli_cmd_t k_cmds[] = {
    { "rtos tasks", "", "tasks: state, priority, stack use, CPU time", 0U, 0U, rtos_tasks },
    { "rtos stats", "", "kernel, heap, queue, mutex and ISR->task statistics", 0U, 0U, rtos_stats },
    { "rtos reset", "", "clear the RTOS communication statistics",  0U, 0U, rtos_reset },
    { "rtos bench", "", "queue, mutex and context switch timing",   0U, 0U, rtos_bench },
    /* Name used in the project specification. */
    { "task list",  "", "same as 'rtos tasks'",                     0U, 0U, rtos_tasks },
};

void cmd_rtos_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

/*
 * STM32 Embedded Diagnostic & Management System - FreeRTOS build
 *
 * Same drivers, services and commands as the bare-metal build (app/main.c);
 * the superloop is replaced by tasks (see rtos_app.h for the table).
 *
 * Communication between interrupts and tasks:
 *   UART RX ISR  --task notification-->  console task     (wake on input)
 *   TIM6 ISR     --queue of samples--->  sensor task      (100 Hz data)
 *   tasks        --mutex-------------->  console output   (shared UART TX)
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "rtos_app.h"

#include "board.h"
#include "cli.h"
#include "commands.h"
#include "console.h"
#include "dwt.h"
#include "eventlog.h"
#include "fault.h"
#include "lcd_dash.h"
#include "led_ctrl.h"
#include "memstat.h"
#include "monitor.h"
#include "mpu.h"
#include "nvic.h"
#include "perf.h"
#include "rcc.h"
#include "serial.h"
#include "simsensor.h"
#include "sysinfo.h"
#include "systick.h"
#include "telemetry.h"
#include "tim.h"
#include "uart.h"
#include "version.h"
#include "watchdog.h"

#define CONSOLE_BAUD    115200UL
#define PROMPT          "STM32> "
#define TIM6_DEFAULT_HZ 100U
#define SAMPLE_QUEUE_LEN 16U

/* Stack sizes in words (4 bytes): about twice the deepest use measured
   with 'rtos tasks' after the full regression (docs/08-freertos.md).
   io was not measured (needs a button press); it runs the same printf
   path as telemetry, so it gets the same size. */
#define STACK_SENSOR    160U        /* measured  280 B */
#define STACK_MONITOR   160U        /* measured  252 B */
#define STACK_IO        512U        /* like telemetry */
#define STACK_CONSOLE   640U        /* measured 1172 B */
#define STACK_TELEMETRY 512U        /* measured  932 B */
#define STACK_DISPLAY   512U        /* snprintf, like telemetry */

typedef struct {
    float    mg;            /* simulated vibration sample */
    uint32_t cycles;        /* DWT timestamp taken in the ISR */
} vib_msg_t;

TaskHandle_t g_task_console;
volatile uint32_t g_rtos_switches;
static volatile uint32_t s_guard_base;      /* active task guard, 0 = none */
static volatile bool     s_guard_paused;

static SemaphoreHandle_t s_console_mutex;
static SemaphoreHandle_t s_lcd_mutex;
static QueueHandle_t     s_sample_q;

static volatile rtos_sensor_stats_t  s_sensor;
static volatile rtos_console_stats_t s_console;

/* ------------------------------------------------------------------------ */
/* Statistics                                                               */
/* ------------------------------------------------------------------------ */

void rtos_reset_stats(void)
{
    taskENTER_CRITICAL();
    memset((void *)&s_sensor, 0, sizeof s_sensor);
    s_sensor.lat_min = UINT32_MAX;
    memset((void *)&s_console, 0, sizeof s_console);
    taskEXIT_CRITICAL();
}

void rtos_get_sensor_stats(rtos_sensor_stats_t *out)
{
    taskENTER_CRITICAL();
    memcpy(out, (const void *)&s_sensor, sizeof *out);
    taskEXIT_CRITICAL();
}

void rtos_get_console_stats(rtos_console_stats_t *out)
{
    taskENTER_CRITICAL();
    memcpy(out, (const void *)&s_console, sizeof *out);
    taskEXIT_CRITICAL();
}

UBaseType_t rtos_sample_queue_waiting(void)
{
    return uxQueueMessagesWaiting(s_sample_q);
}

uint32_t rtos_sample_queue_length(void)
{
    return SAMPLE_QUEUE_LEN;
}

/* 64-bit microsecond counter for the run-time statistics. TIM2 wraps every
   71.6 minutes; the kernel reads this at every context switch and at least
   once per tick, so a wrap can never be missed. */
uint64_t rtos_runtime_us(void)
{
    static uint32_t last;
    static uint32_t high;
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    uint32_t now = tim2_us();
    if (now < last) {
        high++;
    }
    last = now;
    uint64_t v = ((uint64_t)high << 32) | now;
    __set_PRIMASK(primask);
    return v;
}

static uint32_t pack_name(const char *name)
{
    uint32_t v = 0U;
    for (uint32_t i = 0U; i < 4U && name[i] != '\0'; i++) {
        v |= (uint32_t)(uint8_t)name[i] << (8U * i);
    }
    return v;
}

/* ------------------------------------------------------------------------ */
/* Per-task MPU stack guard                                                 */
/* ------------------------------------------------------------------------ */

void rtos_task_switched_in(const void *stack_bottom)
{
    /* Called by the kernel inside PendSV. The 32 bytes at the bottom of
       the incoming task's stack (rounded up to 32-byte alignment) become
       no-access, so an overflow faults on the first write instead of
       silently corrupting the neighbouring heap block. */
    g_rtos_switches++;
    uint32_t base = ((uint32_t)stack_bottom + (MPU_TASK_GUARD_SIZE - 1U))
                  & ~(MPU_TASK_GUARD_SIZE - 1U);
    s_guard_base = base;
    mpu_task_guard_set(s_guard_paused ? 0U : base);
}

uint32_t rtos_task_guard_base(void)
{
    return s_guard_base;
}

void rtos_task_guard_pause(bool pause)
{
    /* Reading a task's own stack high-water mark scans the guard bytes. */
    taskENTER_CRITICAL();
    s_guard_paused = pause;
    mpu_task_guard_set(pause ? 0U : s_guard_base);
    taskEXIT_CRITICAL();
    __DSB();
    __ISB();
}

bool fault_task_guard_hit(uint32_t sp, uint32_t exc_return)
{
    uint32_t g = s_guard_base;
    if ((exc_return & 0x4U) == 0U || g == 0U) {
        return false;                   /* fault was on the main stack */
    }
    bool hit = false;
    uint32_t cfsr = SCB->CFSR;
    if ((cfsr & SCB_CFSR_MMARVALID_Msk) != 0U) {
        uint32_t a = SCB->MMFAR;
        hit = (a >= g && a < g + MPU_TASK_GUARD_SIZE);
    }
    /* Stacking error: the frame would have gone into the guard. */
    if ((cfsr & SCB_CFSR_MSTKERR_Msk) != 0U && sp < g + MPU_TASK_GUARD_SIZE + 0x70U) {
        hit = true;
    }
    if (hit) {
        TaskHandle_t t = xTaskGetCurrentTaskHandle();
        eventlog_add(EV_RTOS_STACK_OVF, (t != NULL) ? pack_name(pcTaskGetName(t)) : 0U);
    }
    return hit;
}

/* ------------------------------------------------------------------------ */
/* Console mutex                                                            */
/* ------------------------------------------------------------------------ */

void console_lock(void)
{
    if (xSemaphoreTake(s_console_mutex, 0) != pdTRUE) {
        s_console.contended++;
        (void)xSemaphoreTake(s_console_mutex, portMAX_DELAY);
    }
    s_console.takes++;
}

void console_unlock(void)
{
    (void)xSemaphoreGive(s_console_mutex);
}

/* ------------------------------------------------------------------------ */
/* Hooks called by the shared drivers                                       */
/* ------------------------------------------------------------------------ */

/* Kernel tick handler in port.c (not declared in a public header) */
extern void xPortSysTickHandler(void);

void systick_tick_hook(void)
{
    if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
        xPortSysTickHandler();
    }
}

void systick_add_hook(uint32_t ms)
{
    /* Flash erase stalls the CPU and the tick interrupt with it; keep the
       kernel tick count in step with the millisecond counter. */
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        (void)xTaskCatchUpTicks(ms);
    }
}

void serial_rx_hook(void)
{
    BaseType_t woken = pdFALSE;
    if (g_task_console != NULL) {
        vTaskNotifyGiveFromISR(g_task_console, &woken);
        s_console.rx_wakeups++;
    }
    portYIELD_FROM_ISR(woken);
}

void serial_tx_wait_hook(void)
{
    /* Sleep instead of spinning while the TX ring drains (about 11 bytes
       per ms at 115200 baud). Only from a task, never before the scheduler
       runs or with the scheduler suspended. */
    if (xTaskGetSchedulerState() == taskSCHEDULER_RUNNING && __get_IPSR() == 0U) {
        s_console.tx_waits++;
        vTaskDelay(1);
    }
}

static void vib_isr(void)                       /* TIM6 callback, 100 Hz */
{
    vib_msg_t msg = { sim_vib_generate(), dwt_cycles() };
    BaseType_t woken = pdFALSE;
    if (xQueueSendFromISR(s_sample_q, &msg, &woken) != pdTRUE) {
        s_sensor.dropped++;
    }
    portYIELD_FROM_ISR(woken);
}

/* ------------------------------------------------------------------------ */
/* Kernel hooks                                                             */
/* ------------------------------------------------------------------------ */

void vApplicationIdleHook(void)
{
    /* Same sleep and CPU-load accounting as the superloop: the time spent
       in WFI here is the time no task had anything to do. */
    perf_idle(serial_get_mode() != SERIAL_MODE_POLL);
}

static void report_and_reset(const char *what, const char *detail)
{
    /* Interrupts are off and the scheduler may be broken: write straight
       to the USART, then reset. The event log survives the reset. */
    __disable_irq();
    uart_puts(BOARD_VCP_UART, "\r\n*** ");
    uart_puts(BOARD_VCP_UART, what);
    uart_puts(BOARD_VCP_UART, detail);
    uart_puts(BOARD_VCP_UART, " - resetting\r\n");
    uart_flush(BOARD_VCP_UART);
    nvic_system_reset();
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name)
{
    (void)task;
    eventlog_add(EV_RTOS_STACK_OVF, pack_name(name));
    report_and_reset("stack overflow in task ", name);
}

void vApplicationMallocFailedHook(void)
{
    eventlog_add(EV_RTOS_ALLOC_FAIL, (uint32_t)xPortGetFreeHeapSize());
    report_and_reset("FreeRTOS heap exhausted", "");
}

void rtos_assert_failed(const char *file, int line)
{
    eventlog_add(EV_RTOS_ASSERT, (uint32_t)line);
    report_and_reset("configASSERT failed in ", file);
}

/* ------------------------------------------------------------------------ */
/* Tasks                                                                    */
/* ------------------------------------------------------------------------ */

static void sensor_task(void *arg)
{
    (void)arg;
    vib_msg_t msg;
    for (;;) {
        /* Block on the queue; the 10 ms timeout keeps the slow signals
           going even if TIM6 is stopped with 'timer stop'. */
        if (xQueueReceive(s_sample_q, &msg, pdMS_TO_TICKS(10)) == pdTRUE) {
            uint32_t lat = dwt_cycles() - msg.cycles;
            UBaseType_t waiting = uxQueueMessagesWaiting(s_sample_q);
            taskENTER_CRITICAL();
            s_sensor.samples++;
            s_sensor.lat_sum += lat;
            if (lat < s_sensor.lat_min) { s_sensor.lat_min = lat; }
            if (lat > s_sensor.lat_max) { s_sensor.lat_max = lat; }
            if (waiting + 1U > s_sensor.queue_max) { s_sensor.queue_max = waiting + 1U; }
            taskEXIT_CRITICAL();
            sim_vib_accumulate(msg.mg);
        }
        sim_poll(systick_millis());
        watchdog_checkin(WD_SENSOR);
    }
}

static void monitor_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(100));
        perf_window_poll();
        monitor_poll(systick_millis());         /* acts every 500 ms */
        watchdog_checkin(WD_MONITOR);
    }
}

static void io_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(10));
        uint32_t now = systick_millis();
        board_button_poll(now);
        if (board_button_take_press()) {
            uint32_t period = led_ctrl_next_preset();
            eventlog_add(EV_BUTTON, period);
            console_lock();
            console_printf("\r\n[B1] blink period %lu ms\r\n" PROMPT, (unsigned long)period);
            console_unlock();
        }
        led_ctrl_poll(now);
        watchdog_checkin(WD_IO);
    }
}

static void console_task(void *arg)
{
    (void)arg;
    for (;;) {
        perf_loop_begin();
        console_lock();
        const char *line;
        while (console_poll_line(&line)) {
            perf_cmd_begin();
            (void)cli_execute(line);
            perf_cmd_end(line);
            console_puts(PROMPT);
        }
        console_unlock();

        uint32_t delay = cmd_debug_loop_delay_ms();
        if (delay != 0U) {
            systick_delay_ms(delay);            /* simulated busy work */
        }
        perf_loop_end();
        watchdog_checkin(WD_CONSOLE);

        if (serial_get_mode() == SERIAL_MODE_POLL) {
            /* Nothing raises an interrupt for input: keep polling, which
               starves the idle task exactly like the superloop does. */
            taskYIELD();
        } else if (!serial_rx_pending()) {
            /* Sleep until the RX interrupt says bytes arrived. The timeout
               is only a safety net (e.g. right after a mode switch). */
            (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
        }
    }
}

void lcd_dash_lock(void)
{
    if (s_lcd_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        (void)xSemaphoreTake(s_lcd_mutex, portMAX_DELAY);
    }
}

void lcd_dash_unlock(void)
{
    if (s_lcd_mutex != NULL && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING) {
        (void)xSemaphoreGive(s_lcd_mutex);
    }
}

static void display_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(50));
        lcd_dash_poll(systick_millis());        /* draws every 500 ms */
        watchdog_checkin(WD_DISPLAY);
    }
}

static void telemetry_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (telemetry_running()) {
            console_lock();
            telemetry_poll(systick_millis(), PROMPT);
            console_unlock();
        }
        watchdog_checkin(WD_TELEMETRY);
    }
}

/* ------------------------------------------------------------------------ */
/* Start-up                                                                 */
/* ------------------------------------------------------------------------ */

static void print_banner(void)
{
    console_puts("\r\n" FW_NAME " v" FW_VERSION " (" FW_VARIANT " " tskKERNEL_VERSION_NUMBER ")\r\n");
    console_puts("Build: " __DATE__ " " __TIME__ "\r\n");
    console_printf("Reset cause: %s (RCC_CSR flags 0x%08lX)\r\n",
                   rcc_reset_cause_str(sysinfo_reset_flags()), (unsigned long)sysinfo_reset_flags());
    console_printf("Boot #%lu%s\r\n", (unsigned long)sysinfo_boot_count(),
                   sysinfo_cold_start() ? " (cold start)" : ", RAM log kept from previous run");
    if (sysinfo_clock_status() != RCC_OK) {
        console_printf("WARNING: clock init failed (%s), running on %s\r\n",
                       rcc_status_str(sysinfo_clock_status()), rcc_sysclk_source_str());
    }
    console_printf("SYSCLK %lu Hz (%s), PCLK1 %lu Hz, PCLK2 %lu Hz\r\n",
                   (unsigned long)rcc_get_sysclk(), rcc_sysclk_source_str(),
                   (unsigned long)rcc_get_pclk1(), (unsigned long)rcc_get_pclk2());
    console_printf("Console %lu baud requested, %lu actual, transport %s\r\n",
                   (unsigned long)CONSOLE_BAUD, (unsigned long)console_actual_baud(),
                   serial_mode_name(serial_get_mode()));
    console_puts("Type 'help' for the command list, 'rtos tasks' for the scheduler.\r\n\r\n");
}

static void create_task(TaskFunction_t fn, const char *name, uint32_t words,
                        UBaseType_t prio, TaskHandle_t *handle)
{
    if (xTaskCreate(fn, name, words, NULL, prio, handle) != pdPASS) {
        rtos_assert_failed("xTaskCreate", (int)words);
    }
}

int main(void)
{
    memstat_init();
    uint32_t reset_flags = rcc_reset_flags_read_and_clear();
    rcc_status_t clock_status = rcc_clock_init_180mhz();

    bool cold = sysinfo_init(reset_flags, clock_status);
    fault_init(cold);
    eventlog_init(cold);
    watchdog_init(cold, reset_flags);

    nvic_set_priority_grouping();
    systick_init(rcc_get_hclk(), 1000U);
    board_init();
    console_init(CONSOLE_BAUD);
    tim2_us_init();
    perf_init();
    sim_init();
    (void)tim6_start(TIM6_DEFAULT_HZ);

    cli_init(console_write);
    cmd_board_register();
    cmd_system_register();
    cmd_serial_register();
    cmd_debug_register();
    cmd_gpio_register();
    cmd_timer_register();
    cmd_log_register();
    cmd_fault_register();
    cmd_mem_register();
    cmd_perf_register();
    cmd_monitor_register();
    cmd_lcd_register();
    cmd_watchdog_register();
    cmd_rtos_register();

    eventlog_add(EV_BOOT, sysinfo_boot_count());
    eventlog_add(EV_RESET_CAUSE, reset_flags);
    if (clock_status != RCC_OK) {
        eventlog_add(EV_CLOCK_FAIL, (uint32_t)clock_status);
    }

    /* All console output before the first kernel object is created: from
       then until the scheduler starts, the kernel keeps interrupts at or
       below configMAX_SYSCALL_INTERRUPT_PRIORITY masked, and the UART
       interrupt that drains the TX ring is one of them. */
    print_banner();
    console_printf("Display: %s\r\n", lcd_dash_init() ? "ILI948x found, dashboard on"
                                                       : "none found");
    (void)fault_boot_report(console_puts);
    if (watchdog_caused_reset()) {
        watchdog_print_last(console_puts);
    }
    monitor_init(systick_millis());
    console_puts(PROMPT);
    serial_flush();
    watchdog_start();

    rtos_reset_stats();
    s_console_mutex = xSemaphoreCreateMutex();
    s_sample_q = xQueueCreate(SAMPLE_QUEUE_LEN, sizeof(vib_msg_t));
    s_lcd_mutex = xSemaphoreCreateMutex();
    configASSERT(s_console_mutex != NULL && s_sample_q != NULL && s_lcd_mutex != NULL);
    tim6_set_callback(vib_isr);                 /* samples now go through the queue */

    create_task(sensor_task,    "sensor",    STACK_SENSOR,    RTOS_PRIO_SENSOR,    NULL);
    create_task(monitor_task,   "monitor",   STACK_MONITOR,   RTOS_PRIO_MONITOR,   NULL);
    create_task(io_task,        "io",        STACK_IO,        RTOS_PRIO_IO,        NULL);
    create_task(console_task,   "console",   STACK_CONSOLE,   RTOS_PRIO_CONSOLE,   &g_task_console);
    create_task(telemetry_task, "telemetry", STACK_TELEMETRY, RTOS_PRIO_TELEMETRY, NULL);
    create_task(display_task,   "display",   STACK_DISPLAY,   RTOS_PRIO_DISPLAY,   NULL);

    vTaskStartScheduler();

    /* Only reached if the idle task could not be created */
    rtos_assert_failed(__FILE__, __LINE__);
    for (;;) {
    }
}

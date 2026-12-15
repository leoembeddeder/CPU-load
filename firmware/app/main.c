/*
 * STM32 Embedded Diagnostic & Management System
 *
 * Bare-metal superloop build (the FreeRTOS build lives in rtos/)
 *
 * main() only brings the system up and runs the loop. Commands live in
 * app/cmd_*.c and are dispatched by the CLI engine in cli/.
 */

#include <stdbool.h>
#include <stdint.h>

#include "board.h"
#include "cli.h"
#include "commands.h"
#include "console.h"
#include "eventlog.h"
#include "fault.h"
#include "lcd_dash.h"
#include "led_ctrl.h"
#include "memstat.h"
#include "monitor.h"
#include "nvic.h"
#include "perf.h"
#include "rcc.h"
#include "serial.h"
#include "simsensor.h"
#include "sysinfo.h"
#include "systick.h"
#include "telemetry.h"
#include "tim.h"
#include "version.h"
#include "watchdog.h"

#define CONSOLE_BAUD    115200UL
#define PROMPT          "STM32> "
#define TIM6_DEFAULT_HZ 100U

static void print_banner(void)
{
    console_puts("\r\n" FW_NAME " v" FW_VERSION " (" FW_VARIANT ")\r\n");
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
    console_puts("Type 'help' for the command list.\r\n\r\n");
}

int main(void)
{
    /* Paint the unused stack and arm the MPU guard before anything else
       has had a chance to use it. */
    memstat_init();

    /* Capture reset cause before anything else clears it */
    uint32_t reset_flags = rcc_reset_flags_read_and_clear();

    /* If this fails we keep running on HSI so the failure can be reported */
    rcc_status_t clock_status = rcc_clock_init_180mhz();

    /* Decide whether .noinit RAM (boot counter, event log, fault record)
       is trustworthy, then arm the fault handlers as early as possible. */
    bool cold = sysinfo_init(reset_flags, clock_status);
    fault_init(cold);
    eventlog_init(cold);
    watchdog_init(cold, reset_flags);

    nvic_set_priority_grouping();           /* before any IRQ is enabled */
    systick_init(rcc_get_hclk(), 1000U);
    board_init();
    console_init(CONSOLE_BAUD);
    tim2_us_init();
    perf_init();                            /* DWT, before TIM6 uses it */
    sim_init();                             /* TIM6 callback: vibration sampling */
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

    eventlog_add(EV_BOOT, sysinfo_boot_count());
    eventlog_add(EV_RESET_CAUSE, reset_flags);
    if (clock_status != RCC_OK) {
        eventlog_add(EV_CLOCK_FAIL, (uint32_t)clock_status);
    }

    print_banner();
    console_printf("Display: %s\r\n", lcd_dash_init() ? "ILI948x found, dashboard on"
                                                       : "none found");
    (void)fault_boot_report(console_puts);
    if (watchdog_caused_reset()) {
        watchdog_print_last(console_puts);
    }
    monitor_init(systick_millis());
    console_puts(PROMPT);
    watchdog_start();

    for (;;) {
        perf_loop_begin();
        uint32_t now = systick_millis();

        /* Same order as watchdog_job_t, see watchdog.h. */
        sim_poll(now);
        watchdog_checkin(WD_SENSOR);
        monitor_poll(now);
        watchdog_checkin(WD_MONITOR);

        board_button_poll(now);
        if (board_button_take_press()) {
            uint32_t period = led_ctrl_next_preset();
            eventlog_add(EV_BUTTON, period);
            console_printf("\r\n[B1] blink period %lu ms\r\n" PROMPT, (unsigned long)period);
        }
        led_ctrl_poll(now);
        watchdog_checkin(WD_IO);

        const char *line;
        if (console_poll_line(&line)) {
            perf_cmd_begin();
            (void)cli_execute(line);
            perf_cmd_end(line);
            console_puts(PROMPT);
        }
        watchdog_checkin(WD_CONSOLE);

        telemetry_poll(now, PROMPT);
        watchdog_checkin(WD_TELEMETRY);
        lcd_dash_poll(now);
        watchdog_checkin(WD_DISPLAY);

        uint32_t delay = cmd_debug_loop_delay_ms();
        if (delay != 0U) {
            systick_delay_ms(delay);        /* simulated busy work */
        }

        perf_loop_end();
        /* Sleep until the next interrupt, unless the USART is being polled
           (bytes would be lost) or a busy loop is being simulated. */
        perf_idle(delay == 0U && serial_get_mode() != SERIAL_MODE_POLL);
    }
}

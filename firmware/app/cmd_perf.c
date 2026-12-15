/* Performance commands: CPU load, loop/command timing, interrupt latency,
   benchmarks. */

#include "commands.h"

#include "cli.h"
#include "perf.h"
#include "tim.h"

static cli_status_t perf_status(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    perf_stats_t s;
    perf_get(&s);

    if (s.windows == 0U) {
        cli_puts("CPU load    (first 1 s window not complete yet)\r\n");
    } else {
        cli_printf("CPU load    %lu.%lu %% (min %lu.%lu, max %lu.%lu, %lu windows of 1 s)%s\r\n",
                   (unsigned long)(s.load_permille / 10U), (unsigned long)(s.load_permille % 10U),
                   (unsigned long)(s.load_min / 10U), (unsigned long)(s.load_min % 10U),
                   (unsigned long)(s.load_max / 10U), (unsigned long)(s.load_max % 10U),
                   (unsigned long)s.windows,
                   s.sleeping ? "" : "\r\n            loop does not sleep in this mode (poll / loop delay)");
    }
    /* FreeRTOS build: the "loop" is one pass of the console task. */
#if defined(USE_RTOS) && (USE_RTOS != 0)
    cli_printf("Console task %lu passes/s, longest busy pass %lu us\r\n",
#else
    cli_printf("Main loop   %lu passes/s, longest busy pass %lu us\r\n",
#endif
               (unsigned long)s.loop_rate, (unsigned long)s.loop_max_us);
    if (s.max_cmd[0] != '\0') {
        cli_printf("Slowest cmd %lu us  '%s'\r\n", (unsigned long)s.max_cmd_us, s.max_cmd);
    }
    if (s.last_cmd[0] != '\0') {
        cli_printf("Last cmd    %lu us, %lu cycles  '%s'\r\n", (unsigned long)s.last_cmd_us,
                   (unsigned long)s.last_cmd_cycles, s.last_cmd);
    }

    tim6_status_t t;
    tim6_get_status(&t);
    if (t.running && t.ticks > 0U) {
        cli_printf("TIM6 IRQ    latency %lu..%lu ns (resolution %lu ns), handler max %lu cycles\r\n",
                   (unsigned long)t.latency_min_ns, (unsigned long)t.latency_max_ns,
                   (unsigned long)t.latency_res_ns, (unsigned long)t.isr_max_cycles);
    }
    return CLI_OK;
}

static cli_status_t perf_reset_cmd(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    perf_reset();
    tim6_reset_stats();
    cli_puts("performance statistics cleared\r\n");
    return CLI_OK;
}

static cli_status_t perf_bench_cmd(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    perf_bench(cli_puts);
    return CLI_OK;
}

#if !defined(USE_RTOS) || (USE_RTOS == 0)
/* 'task list' in the bare-metal build: there is no scheduler, only the jobs
   the main loop calls one after the other. The FreeRTOS build registers the
   real 'task list' in rtos/cmd_rtos.c. */
static cli_status_t task_list_bare(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    perf_stats_t s;
    perf_get(&s);

    cli_puts("Bare-metal build: no RTOS tasks. The main loop calls these jobs in order:\r\n"
             "  sim        die temperature, VDDA; pressure, vibration [SIMULATED]\r\n"
             "  monitor    health checks and alarm events\r\n"
             "  button     debounce B1, step the LED blink preset\r\n"
             "  led        LED blink state machine\r\n"
             "  console    read a line, run the command\r\n"
             "  telemetry  periodic $TLM records\r\n"
             "  lcd        TFT dashboard\r\n"
             "Interrupts: SysTick, USART2, DMA1 stream 5/6, TIM6\r\n");
    cli_printf("Main loop  %lu passes/s, longest busy pass %lu us\r\n",
               (unsigned long)s.loop_rate, (unsigned long)s.loop_max_us);
    cli_puts("Build with 'make RTOS=1' for the FreeRTOS version with real tasks.\r\n");
    return CLI_OK;
}
#endif

static const cli_cmd_t k_cmds[] = {
    { "perf status", "", "CPU load, loop and command timing, IRQ latency", 0U, 0U, perf_status },
    { "perf reset",  "", "clear performance statistics",                 0U, 0U, perf_reset_cmd },
    { "perf bench",  "", "benchmarks with flash ART cache on/off",        0U, 0U, perf_bench_cmd },
    /* Names used in the project specification. */
    { "system statistics", "", "same as 'perf status'",                   0U, 0U, perf_status },
#if !defined(USE_RTOS) || (USE_RTOS == 0)
    { "task list",   "", "main loop jobs (bare-metal build)",            0U, 0U, task_list_bare },
#endif
};

void cmd_perf_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

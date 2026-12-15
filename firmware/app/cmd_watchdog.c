/* Watchdog commands: status and deliberate hangs. */

#include "commands.h"

#include "cli.h"
#include "cli_args.h"
#include "serial.h"
#include "watchdog.h"

static cli_status_t wd_status(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    cli_printf("IWDG   running, timeout %u ms nominal (LSI clock)\r\n", WATCHDOG_TIMEOUT_MS);
    cli_puts("Jobs  ");
    for (uint32_t i = 0U; i < (uint32_t)WD_COUNT; i++) {
        cli_printf(" %s", watchdog_job_names[i]);
    }
    cli_printf("\r\nResets %lu since power-on\r\n", (unsigned long)watchdog_reset_count());
    if (watchdog_reset_count() != 0U) {
        watchdog_print_last(cli_puts);
    }
    return CLI_OK;
}

static cli_status_t wd_test(int argc, char *argv[])
{
    (void)argc;
    size_t idx;
    cli_status_t st = cli_arg_choice("job", argv[0], watchdog_job_names, WD_COUNT, &idx);
    if (st != CLI_OK) {
        return st;
    }
    cli_printf("hanging '%s', the watchdog resets the board in about %u s...\r\n",
               watchdog_job_names[idx], WATCHDOG_TIMEOUT_MS / 1000U);
    serial_flush();
    watchdog_hang((watchdog_job_t)idx);
    return CLI_OK;
}

static const cli_cmd_t k_cmds[] = {
    { "watchdog status", "",      "supervised jobs, last watchdog reset",  0U, 0U, wd_status },
    { "watchdog test",   "<job>", "hang one job on purpose (resets the board)", 1U, 1U, wd_test },
};

void cmd_watchdog_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

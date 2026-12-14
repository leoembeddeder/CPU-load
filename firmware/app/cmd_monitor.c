/* Telemetry stream and simulated sensor commands. */

#include "commands.h"

#include <stdlib.h>

#include "cli.h"
#include "cli_args.h"
#include "simsensor.h"
#include "systick.h"
#include "telemetry.h"

static cli_status_t tlm_start(int argc, char *argv[])
{
    uint32_t period = 1000U;
    if (argc == 1) {
        cli_status_t st = cli_arg_u32("period_ms", argv[0], TELEMETRY_PERIOD_MIN_MS,
                                      TELEMETRY_PERIOD_MAX_MS, &period);
        if (st != CLI_OK) {
            return st;
        }
    }
    telemetry_start(period);
    cli_printf("telemetry every %lu ms\r\n", (unsigned long)period);
    return CLI_OK;
}

static cli_status_t tlm_stop(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    telemetry_stop();
    cli_puts("telemetry stopped\r\n");
    return CLI_OK;
}

static cli_status_t tlm_once(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    char line[160];
    if (telemetry_format(line, sizeof line) == 0U) {
        return cli_error(CLI_ERR_EXEC, "line too long");
    }
    cli_puts(line);
    return CLI_OK;
}

static cli_status_t tlm_status(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    cli_printf("telemetry %s, period %lu ms, %lu lines sent, format version %u\r\n",
               telemetry_running() ? "running" : "stopped",
               (unsigned long)telemetry_period(), (unsigned long)telemetry_sent(),
               TELEMETRY_VERSION);
    return CLI_OK;
}

static cli_status_t sim_status(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    sim_values_t v;
    sim_get(&v);
    int32_t t = v.temp_cc;
    cli_puts("MEASURED on chip (ADC1, factory calibration):\r\n");
    cli_printf("  temperature  %s%ld.%02ld C die%s%s\r\n", (t < 0) ? "-" : "",
               labs(t) / 100L, labs(t) % 100L,
               v.temp_injected ? " (+20 C injected)" : "",
               v.temp_alarm ? "  ALARM" : "");
    cli_printf("  vdda         %lu mV\r\n", (unsigned long)v.vdda_mv);
    cli_puts("SIMULATED (no sensors fitted, generated in firmware):\r\n");
    cli_printf("  pressure     %lu Pa\r\n", (unsigned long)v.pressure_pa);
    cli_printf("  vibration    %lu mg RMS (%lu samples/s from TIM6)%s\r\n",
               (unsigned long)v.vib_rms_mg, (unsigned long)v.vib_samples,
               v.vib_alarm ? "  ALARM" : "");
    cli_printf("  injected     %s", v.inject_name);
    if (v.inject_ms_left != 0U) {
        cli_printf(" (%lu ms left)", (unsigned long)v.inject_ms_left);
    }
    cli_puts("\r\n");
    return CLI_OK;
}

static cli_status_t sim_inject_cmd(int argc, char *argv[])
{
    (void)argc;
    size_t idx;
    cli_status_t st = cli_arg_choice("fault", argv[0], sim_inject_names, SIM_INJECT_COUNT, &idx);
    if (st != CLI_OK) {
        return st;
    }
    sim_inject((sim_inject_t)idx, systick_millis());
    cli_printf("injected simulated '%s' fault\r\n", sim_inject_names[idx]);
    return CLI_OK;
}

static const cli_cmd_t k_cmds[] = {
    { "telemetry start",  "[period_ms]", "stream $TLM lines (100..60000 ms)",   0U, 1U, tlm_start },
    { "telemetry stop",   "",            "stop the stream",                     0U, 0U, tlm_stop },
    { "telemetry once",   "",            "print one $TLM line now",             0U, 0U, tlm_once },
    { "telemetry status", "",            "stream state",                        0U, 0U, tlm_status },
    { "sim status",       "",            "measured and simulated sensor values",             0U, 0U, sim_status },
    { "sim inject",       "<temp|vib>",  "inject a simulated fault",            1U, 1U, sim_inject_cmd },
};

void cmd_monitor_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

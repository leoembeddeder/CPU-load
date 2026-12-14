#include "telemetry.h"

#include <stdio.h>

#include "console.h"
#include "eventlog.h"
#include "memstat.h"
#include "perf.h"
#include "serial.h"
#include "simsensor.h"
#include "systick.h"
#include "tim.h"

static bool     s_running;
static uint32_t s_period_ms = 1000U;
static uint32_t s_last_ms;
static uint32_t s_seq;
static uint32_t s_sent;

void telemetry_start(uint32_t period_ms)
{
    s_period_ms = period_ms;
    s_last_ms   = systick_millis() - period_ms;     /* first line right away */
    s_running   = true;
}

void telemetry_stop(void)
{
    s_running = false;
}

bool telemetry_running(void)
{
    return s_running;
}

uint32_t telemetry_period(void)
{
    return s_period_ms;
}

uint32_t telemetry_sent(void)
{
    return s_sent;
}

size_t telemetry_format(char *buf, size_t size)
{
    perf_stats_t   p;
    serial_stats_t s;
    ev_stats_t     e;
    tim6_status_t  t;
    sim_values_t   v;
    perf_get(&p);
    serial_get_stats(&s);
    eventlog_get_stats(&e);
    tim6_get_status(&t);
    sim_get(&v);

    uint32_t uart_err = s.overrun + s.framing + s.noise + s.parity + s.rx_dropped + s.dma_errors;

    int n = snprintf(buf, size,
        "$TLM,%u,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%ld,%lu,%lu,%lu",
        TELEMETRY_VERSION,
        (unsigned long)s_seq,
        (unsigned long)systick_millis(),
        (unsigned long)p.load_permille,
        (unsigned long)memstat_stack_peak(),
        (unsigned long)p.loop_max_us,
        (unsigned long)s.rx_bytes,
        (unsigned long)s.tx_bytes,
        (unsigned long)uart_err,
        (unsigned long)e.total,
        (unsigned long)e.by_level[EV_LVL_WARN],
        (unsigned long)e.by_level[EV_LVL_ERROR],
        (unsigned long)t.late_ticks,
        (unsigned long)t.ticks,
        (long)v.temp_cc,
        (unsigned long)v.pressure_pa,
        (unsigned long)v.vib_rms_mg,
        (unsigned long)v.vdda_mv);
    if (n < 0 || (size_t)n + 6U > size) {
        return 0U;
    }

    uint8_t cs = 0U;
    for (int i = 1; i < n; i++) {           /* skip '$' */
        cs ^= (uint8_t)buf[i];
    }
    n += snprintf(&buf[n], size - (size_t)n, "*%02X\r\n", cs);
    return (size_t)n;
}

void telemetry_poll(uint32_t now_ms, const char *prompt)
{
    if (!s_running || (now_ms - s_last_ms) < s_period_ms) {
        return;
    }
    if (!console_line_empty()) {
        return;                             /* user is typing: try next pass */
    }
    s_last_ms = now_ms;

    char line[160];
    size_t n = telemetry_format(line, sizeof line);
    if (n == 0U) {
        return;
    }
    /* "\r" puts the line over the prompt that is already on screen; the
       prompt is printed again after it. */
    console_write("\r", 1U);
    console_write(line, n);
    console_puts(prompt);
    s_seq++;
    s_sent++;
}

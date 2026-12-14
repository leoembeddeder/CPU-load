/*
 * Live diagnostics screen on the 480x320 TFT.
 *
 *   header   name, version, build variant, uptime
 *   row 1    CPU load | stack peak | UART errors | log warn/err   (measured)
 *   row 2    die temperature + VDDA (measured) | pressure, vibration
 *            (SIMULATED) | TIM6 late
 *   charts   vibration RMS (SIMULATED), die temperature (measured), last 116 s
 *   footer   newest event-log entry
 *
 * Values are redrawn in place every 500 ms, charts every second. Nothing
 * is cleared first, so there is no flicker. Called from the superloop
 * (bare-metal) or the display task (FreeRTOS); lcd_dash_lock/unlock keep
 * the 'lcd' commands off the bus while a frame is being drawn.
 */

#include "lcd_dash.h"

#include <stdio.h>
#include <string.h>

#include "eventlog.h"
#include "gfx.h"
#include "ili948x.h"
#include "memstat.h"
#include "perf.h"
#include "serial.h"
#include "simsensor.h"
#include "systick.h"
#include "tim.h"
#include "version.h"

#define C_BG      0x0841U       /* near black */
#define C_PANEL   0x18E3U
#define C_HEAD    0x1A6FU       /* dark blue */
#define C_TEXT    0xDEFBU
#define C_DIM     0x8C51U
#define C_ACCENT  0x4D7CU
#define C_WARN    0xFD20U
#define C_ERR     0xF9E7U
#define C_OK      0x5E8DU
#define C_SIM     0xB45CU       /* violet: simulated data */
#define C_GRID    0x2945U

#define UPDATE_MS   500U
#define CHART_MS    1000U
#define CHART_W     228U
#define CHART_H     96U
#define CHART_Y     196U
#define CHART1_X    8U
#define CHART2_X    244U

static bool     s_present;
static bool     s_enabled;
static bool     s_need_full;
static uint32_t s_last_ms, s_last_chart_ms;
static uint32_t s_frames;
static uint32_t s_last_frame_us, s_max_frame_us;

static int16_t  s_vib[CHART_W];         /* mg, -1 = no data yet */
static int16_t  s_temp[CHART_W];        /* centi-C / 10 (0.1 C), INT16_MIN = none */
static uint32_t s_hist_n;

__attribute__((weak)) void lcd_dash_lock(void)
{
}

__attribute__((weak)) void lcd_dash_unlock(void)
{
}

/* ---- layout helpers ------------------------------------------------- */

typedef struct {
    uint16_t x, y, w, h;
    const char *label;
    bool simulated;
} tile_t;

static const tile_t k_tiles[8] = {
    {   8U,  34U, 112U, 72U, "CPU LOAD",    false },
    { 124U,  34U, 112U, 72U, "STACK PEAK",  false },
    { 240U,  34U, 112U, 72U, "UART ERRORS", false },
    { 356U,  34U, 116U, 72U, "LOG WARN/ERR", false },
    {   8U, 110U, 112U, 72U, "DIE TEMP",    false },
    { 124U, 110U, 112U, 72U, "PRESSURE",    true  },
    { 240U, 110U, 112U, 72U, "VIBRATION",   true  },
    { 356U, 110U, 116U, 72U, "TIM6 LATE",   false },
};

static void tile_value(uint32_t i, const char *text, uint16_t color)
{
    const tile_t *t = &k_tiles[i];
    /* scale 3: 18 px per char, 6 chars fit in 112 px */
    gfx_text_padded((uint16_t)(t->x + 6U), (uint16_t)(t->y + 26U), text, 6U, 3U, color, C_PANEL);
}

static void tile_unit(uint32_t i, const char *text)
{
    const tile_t *t = &k_tiles[i];
    gfx_text_padded((uint16_t)(t->x + 6U), (uint16_t)(t->y + 56U), text, 17U, 1U, C_DIM, C_PANEL);
}

static void draw_static(void)
{
    gfx_rect(0U, 0U, LCD_W, LCD_H, C_BG);
    gfx_rect(0U, 0U, LCD_W, 28U, C_HEAD);
    gfx_text(8U, 6U, "STM32 DIAG MANAGER", 2U, C_TEXT, C_HEAD);
    gfx_text(240U, 4U, "v" FW_VERSION " " FW_VARIANT, 1U, C_TEXT, C_HEAD);

    for (uint32_t i = 0U; i < 8U; i++) {
        const tile_t *t = &k_tiles[i];
        gfx_rect(t->x, t->y, t->w, t->h, C_PANEL);
        gfx_text((uint16_t)(t->x + 6U), (uint16_t)(t->y + 6U), t->label, 1U,
                 t->simulated ? C_SIM : C_DIM, C_PANEL);
        if (t->simulated) {
            gfx_text((uint16_t)(t->x + t->w - 30U), (uint16_t)(t->y + 6U), "SIM", 1U, C_BG, C_SIM);
        }
    }

    gfx_text(CHART1_X, (uint16_t)(CHART_Y - 10U), "VIBRATION RMS mg  [SIMULATED]", 1U, C_SIM, C_BG);
    gfx_text(CHART2_X, (uint16_t)(CHART_Y - 10U), "DIE TEMPERATURE C  [MEASURED]", 1U, C_DIM, C_BG);
    gfx_rect(0U, 298U, LCD_W, 22U, C_PANEL);
}

/* ---- charts ------------------------------------------------------------ */

static void chart_push(int16_t *buf, int16_t v)
{
    memmove(&buf[0], &buf[1], (CHART_W - 1U) * sizeof buf[0]);
    buf[CHART_W - 1U] = v;
}

static uint16_t scale_y(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) { v = lo; }
    if (v > hi) { v = hi; }
    return (uint16_t)((CHART_H - 1) - ((v - lo) * (int32_t)(CHART_H - 1)) / (hi - lo));
}

/* Draw a chart column by column: grid, alarm line and the data line
   (a vertical segment joining each point to the previous one). */
static void draw_chart(uint16_t x0, const int16_t *buf, int16_t none,
                       int32_t lo, int32_t hi, int32_t alarm, uint16_t color)
{
    static uint16_t col[CHART_H];
    uint16_t ya = scale_y(alarm, lo, hi);
    for (uint16_t x = 0U; x < CHART_W; x++) {
        for (uint16_t y = 0U; y < CHART_H; y++) {
            col[y] = (y % 24U == 0U || x % 38U == 0U) ? C_GRID : C_BG;
        }
        if ((x & 3U) < 2U) {
            col[ya] = C_ERR;                    /* dashed alarm line */
        }
        int16_t v = buf[x];
        if (v != none) {
            int16_t p = (x > 0U && buf[x - 1U] != none) ? buf[x - 1U] : v;
            uint16_t y1 = scale_y(v, lo, hi), y2 = scale_y(p, lo, hi);
            if (y1 > y2) { uint16_t t = y1; y1 = y2; y2 = t; }
            for (uint16_t y = y1; y <= y2; y++) {
                col[y] = color;
            }
        }
        gfx_column((uint16_t)(x0 + x), CHART_Y, col, CHART_H);
    }
}

/* ---- values -------------------------------------------------------------- */

static void draw_values(uint32_t now)
{
    char b[48];
    perf_stats_t p;
    serial_stats_t s;
    ev_stats_t e;
    tim6_status_t t;
    sim_values_t v;
    perf_get(&p);
    serial_get_stats(&s);
    eventlog_get_stats(&e);
    tim6_get_status(&t);
    sim_get(&v);

    uint32_t sec = now / 1000U;
    snprintf(b, sizeof b, "up %lu:%02lu:%02lu", (unsigned long)(sec / 3600U),
             (unsigned long)(sec / 60U % 60U), (unsigned long)(sec % 60U));
    gfx_text_padded(240U, 16U, b, 20U, 1U, C_DIM, C_HEAD);

    snprintf(b, sizeof b, "%lu.%lu", (unsigned long)(p.load_permille / 10U),
             (unsigned long)(p.load_permille % 10U));
    tile_value(0U, b, p.load_permille > 800U ? C_WARN : C_TEXT);
    tile_unit(0U, "% (WFI sleep time)");

    uint32_t peak = memstat_stack_peak(), usable = memstat_stack_usable();
    snprintf(b, sizeof b, "%lu", (unsigned long)peak);
    tile_value(1U, b, (peak * 4U > usable * 3U) ? C_WARN : C_TEXT);
    snprintf(b, sizeof b, "B of %lu", (unsigned long)usable);
    tile_unit(1U, b);

    uint32_t ue = s.overrun + s.framing + s.noise + s.parity + s.rx_dropped + s.dma_errors;
    snprintf(b, sizeof b, "%lu", (unsigned long)ue);
    tile_value(2U, b, ue ? C_WARN : C_OK);
    snprintf(b, sizeof b, "%s, rx %lu", serial_mode_name(serial_get_mode()), (unsigned long)s.rx_bytes);
    tile_unit(2U, b);

    uint32_t w = e.by_level[EV_LVL_WARN], er = e.by_level[EV_LVL_ERROR];
    snprintf(b, sizeof b, "%lu/%lu", (unsigned long)w, (unsigned long)er);
    tile_value(3U, b, er ? C_ERR : (w ? C_WARN : C_OK));
    snprintf(b, sizeof b, "%lu events", (unsigned long)e.total);
    tile_unit(3U, b);

    int32_t tc = v.temp_cc;
    snprintf(b, sizeof b, "%s%ld.%01ld", tc < 0 ? "-" : "", (long)((tc < 0 ? -tc : tc) / 100),
             (long)(((tc < 0 ? -tc : tc) % 100) / 10));
    tile_value(4U, b, v.temp_alarm ? C_ERR : C_TEXT);
    if (v.temp_alarm) {
        tile_unit(4U, "C  ALARM >= 50.0");
    } else {
        snprintf(b, sizeof b, "C  VDDA %lu mV", (unsigned long)v.vdda_mv);
        tile_unit(4U, b);
    }

    snprintf(b, sizeof b, "%lu", (unsigned long)(v.pressure_pa / 100U));
    tile_value(5U, b, C_TEXT);
    snprintf(b, sizeof b, "hPa (%lu Pa)", (unsigned long)v.pressure_pa);
    tile_unit(5U, b);

    snprintf(b, sizeof b, "%lu", (unsigned long)v.vib_rms_mg);
    tile_value(6U, b, v.vib_alarm ? C_ERR : C_TEXT);
    tile_unit(6U, v.vib_alarm ? "mg RMS  ALARM" : "mg RMS  alarm 200");

    snprintf(b, sizeof b, "%lu", (unsigned long)t.late_ticks);
    tile_value(7U, b, t.late_ticks ? C_WARN : C_OK);
    snprintf(b, sizeof b, "of %lu ticks", (unsigned long)t.ticks);
    tile_unit(7U, b);

    ev_entry_t ev;
    if (eventlog_get_newest(0U, &ev)) {
        snprintf(b, sizeof b, "#%lu %lu.%03lus %-4s %s %s %lu", (unsigned long)ev.seq,
                 (unsigned long)(ev.time_ms / 1000U), (unsigned long)(ev.time_ms % 1000U),
                 eventlog_level_name(ev.level), eventlog_source_name(ev.code),
                 eventlog_code_name(ev.code), (unsigned long)ev.value);
        uint16_t c = (ev.level == EV_LVL_ERROR) ? C_ERR : (ev.level == EV_LVL_WARN) ? C_WARN : C_TEXT;
        gfx_text_padded(8U, 302U, b, 38U, 1U, c, C_PANEL);
        gfx_text(8U, 311U, "last event", 1U, C_DIM, C_PANEL);
    }
}

static void sample_charts(void)
{
    sim_values_t v;
    sim_get(&v);
    chart_push(s_vib, (int16_t)(v.vib_rms_mg > 32000U ? 32000U : v.vib_rms_mg));
    chart_push(s_temp, (int16_t)(v.temp_cc / 10));
    s_hist_n++;
}

/* ---- public ---------------------------------------------------------- */

bool lcd_dash_init(void)
{
    for (uint32_t i = 0U; i < CHART_W; i++) {
        s_vib[i] = -1;
        s_temp[i] = INT16_MIN;
    }
    s_present = ili_init();
    s_enabled = s_present;
    s_need_full = true;
    return s_present;
}

void lcd_dash_enable(bool on)
{
    lcd_dash_lock();
    s_enabled = on && s_present;
    s_need_full = true;
    lcd_dash_unlock();
}

void lcd_dash_poll(uint32_t now)
{
    if (!s_enabled || (now - s_last_ms) < UPDATE_MS) {
        return;
    }
    s_last_ms = now;
    lcd_dash_lock();
    if (!s_enabled) {                   /* switched off while we waited */
        lcd_dash_unlock();
        return;
    }
    uint32_t t0 = tim2_us();
    if (s_need_full) {
        s_need_full = false;
        draw_static();
        s_last_chart_ms = now - CHART_MS;
    }
    draw_values(now);
    if ((now - s_last_chart_ms) >= CHART_MS) {
        s_last_chart_ms = now;
        sample_charts();
        draw_chart(CHART1_X, s_vib, -1, 0, 400, 200, C_SIM);
        draw_chart(CHART2_X, s_temp, INT16_MIN, 200, 600, 500, C_WARN);  /* 20..60 C */
    }
    s_last_frame_us = tim2_us() - t0;
    if (s_last_frame_us > s_max_frame_us) {
        s_max_frame_us = s_last_frame_us;
    }
    s_frames++;
    lcd_dash_unlock();
}

void lcd_dash_get(lcd_dash_stats_t *out)
{
    out->present = s_present;
    out->enabled = s_enabled;
    out->frames = s_frames;
    out->last_frame_us = s_last_frame_us;
    out->max_frame_us = s_max_frame_us;
}

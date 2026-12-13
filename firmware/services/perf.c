#include "perf.h"

#include <stdio.h>
#include <string.h>

#include "crc.h"
#include "critical.h"
#include "dwt.h"
#include "flash.h"
#include "serial.h"
#include "stm32f4xx.h"
#include "tim.h"

static uint32_t s_win_start;        /* TIM2 us */
static uint32_t s_win_sleep;
static uint32_t s_win_passes;
static uint32_t s_pass_start;
static uint32_t s_cmd_us0, s_cmd_cyc0;
static bool     s_sleep_allowed;
static uint32_t s_loop_max_monitor; /* reset by perf_take_loop_max_us() */

static perf_stats_t s_st;

void perf_init(void)
{
    dwt_init();
    /* Keep the debug interface clocked during WFI so SWD still works. */
    DBGMCU->CR |= DBGMCU_CR_DBG_SLEEP;
    perf_reset();
}

void perf_reset(void)
{
    memset(&s_st, 0, sizeof s_st);
    s_st.load_min = 1000U;
    s_win_start  = tim2_us();
    s_win_sleep  = 0U;
    s_win_passes = 0U;
}

void perf_loop_begin(void)
{
    s_pass_start = tim2_us();
}

void perf_loop_end(void)
{
    uint32_t now  = tim2_us();
    uint32_t busy = now - s_pass_start;
    if (busy > s_st.loop_max_us) {
        s_st.loop_max_us = busy;
    }
    if (busy > s_loop_max_monitor) {
        s_loop_max_monitor = busy;
    }
    s_win_passes++;
    perf_window_poll();
}

void perf_window_poll(void)
{
    /* Masked: the idle task adds sleep time, other tasks count passes. */
    uint32_t key = critical_enter();
    uint32_t now = tim2_us();
    uint32_t window = now - s_win_start;
    if (window >= PERF_WINDOW_US) {
        uint32_t sleep = (s_win_sleep < window) ? s_win_sleep : window;
        uint32_t load = 1000U - (uint32_t)(((uint64_t)sleep * 1000U) / window);
        s_st.load_permille = load;
        if (load < s_st.load_min) { s_st.load_min = load; }
        if (load > s_st.load_max) { s_st.load_max = load; }
        s_st.loop_rate = (uint32_t)(((uint64_t)s_win_passes * 1000000U) / window);
        s_st.windows++;
        s_win_start  = now;
        s_win_sleep  = 0U;
        s_win_passes = 0U;
    }
    critical_exit(key);
}

void perf_idle(bool allowed)
{
    s_sleep_allowed = allowed;
    if (!allowed) {
        return;
    }
    /* With PRIMASK set, a pending interrupt still ends WFI but its handler
       only runs after critical_exit(). Checking for input inside the
       critical section closes the race where a byte arrives between the
       check and the WFI. */
    uint32_t key = critical_enter();
    if (!serial_rx_pending()) {
        uint32_t t0 = tim2_us();
        __DSB();
        __WFI();
        s_win_sleep += tim2_us() - t0;
    }
    critical_exit(key);
}

void perf_cmd_begin(void)
{
    s_cmd_us0  = tim2_us();
    s_cmd_cyc0 = dwt_cycles();
}

void perf_cmd_end(const char *line)
{
    uint32_t cyc = dwt_cycles() - s_cmd_cyc0;
    uint32_t us  = tim2_us() - s_cmd_us0;
    if (line[0] == '\0') {
        return;                         /* empty line: nothing ran */
    }
    s_st.last_cmd_us = us;
    s_st.last_cmd_cycles = (us < 23000000U) ? cyc : 0U;    /* DWT wraps at 23.8 s */
    strncpy(s_st.last_cmd, line, sizeof s_st.last_cmd - 1U);
    s_st.last_cmd[sizeof s_st.last_cmd - 1U] = '\0';
    if (us > s_st.max_cmd_us) {
        s_st.max_cmd_us = us;
        memcpy(s_st.max_cmd, s_st.last_cmd, sizeof s_st.max_cmd);
    }
}

void perf_get(perf_stats_t *out)
{
    *out = s_st;
    out->sleeping = s_sleep_allowed;
}

uint32_t perf_take_loop_max_us(void)
{
    uint32_t v = s_loop_max_monitor;
    s_loop_max_monitor = 0U;
    return v;
}

/* ---- benchmarks -------------------------------------------------------- */

#define BENCH_WORDS     256U        /* 1 KB */
#define BENCH_COPY      2048U       /* bytes */
#define BENCH_DOT       256U

static uint32_t s_words[BENCH_WORDS];
static uint8_t  s_src[BENCH_COPY], s_dst[BENCH_COPY];
static float    s_fa[BENCH_DOT], s_fb[BENCH_DOT];
static int32_t  s_ia[BENCH_DOT], s_ib[BENCH_DOT];
static volatile uint32_t s_sink;
static volatile float    s_fsink;

static uint32_t sw_crc32_mpeg2(const uint32_t *w, uint32_t n)
{
    uint32_t crc = 0xFFFFFFFFUL;
    for (uint32_t i = 0; i < n; i++) {
        crc ^= w[i];
        for (int b = 0; b < 32; b++) {
            crc = (crc & 0x80000000UL) ? (crc << 1) ^ 0x04C11DB7UL : (crc << 1);
        }
    }
    return crc;
}

static void bench_sw_crc(void)  { s_sink = sw_crc32_mpeg2(s_words, BENCH_WORDS); }
static void bench_hw_crc(void)  { s_sink = crc32_words(s_words, BENCH_WORDS); }
static void bench_memcpy(void)  { memcpy(s_dst, s_src, BENCH_COPY); s_sink = s_dst[7]; }

static void bench_dot_f32(void)
{
    float acc = 0.0f;
    for (uint32_t i = 0; i < BENCH_DOT; i++) {
        acc += s_fa[i] * s_fb[i];
    }
    s_fsink = acc;
}

static void bench_dot_i32(void)
{
    int32_t acc = 0;
    for (uint32_t i = 0; i < BENCH_DOT; i++) {
        acc += s_ia[i] * s_ib[i];
    }
    s_sink = (uint32_t)acc;
}

typedef struct {
    const char *name;
    void      (*fn)(void);
    uint32_t    bytes;              /* for cycles/byte, 0 = n/a */
} bench_t;

static const bench_t k_bench[] = {
    { "crc32 software, 1 KB", bench_sw_crc,  BENCH_WORDS * 4U },
    { "crc32 hardware, 1 KB", bench_hw_crc,  BENCH_WORDS * 4U },
    { "memcpy 2 KB",          bench_memcpy,  BENCH_COPY },
    { "dot product f32 x256", bench_dot_f32, 0U },
    { "dot product i32 x256", bench_dot_i32, 0U },
};

static uint32_t run_once(void (*fn)(void))
{
    /* Interrupts off so SysTick/TIM6/serial don't land in the measurement.
       The longest case is ~1 ms with caches off. */
    uint32_t key = critical_enter();
    fn();                               /* warm-up: fill caches */
    uint32_t c0 = dwt_cycles();
    fn();
    uint32_t c = dwt_cycles() - c0;
    critical_exit(key);
    return c;
}

void perf_bench(perf_print_t print)
{
    for (uint32_t i = 0; i < BENCH_WORDS; i++) { s_words[i] = i * 0x9E3779B9UL; }
    for (uint32_t i = 0; i < BENCH_COPY; i++)  { s_src[i] = (uint8_t)i; }
    for (uint32_t i = 0; i < BENCH_DOT; i++) {
        s_fa[i] = (float)i * 0.5f;
        s_fb[i] = 1.0f / (float)(i + 1U);
        s_ia[i] = (int32_t)i;
        s_ib[i] = (int32_t)(BENCH_DOT - i);
    }

    char buf[96];
    snprintf(buf, sizeof buf, "%-22s %10s %10s %7s %9s\r\n",
             "benchmark", "ART on", "ART off", "ratio", "cyc/byte");
    print(buf);

    bool was_on = flash_art_enabled();
    for (size_t i = 0; i < sizeof k_bench / sizeof k_bench[0]; i++) {
        flash_art_enable(true);
        uint32_t on = run_once(k_bench[i].fn);
        flash_art_enable(false);
        uint32_t off = run_once(k_bench[i].fn);
        flash_art_enable(was_on);

        uint32_t ratio10 = (on != 0U) ? (off * 10U + on / 2U) / on : 0U;
        if (k_bench[i].bytes != 0U) {
            uint32_t cpb100 = (on * 100U) / k_bench[i].bytes;
            snprintf(buf, sizeof buf, "%-22s %10lu %10lu %4lu.%lux %5lu.%02lu\r\n",
                     k_bench[i].name, (unsigned long)on, (unsigned long)off,
                     (unsigned long)(ratio10 / 10U), (unsigned long)(ratio10 % 10U),
                     (unsigned long)(cpb100 / 100U), (unsigned long)(cpb100 % 100U));
        } else {
            snprintf(buf, sizeof buf, "%-22s %10lu %10lu %4lu.%lux %9s\r\n",
                     k_bench[i].name, (unsigned long)on, (unsigned long)off,
                     (unsigned long)(ratio10 / 10U), (unsigned long)(ratio10 % 10U), "-");
        }
        print(buf);
    }
    print("cycles at 180 MHz (5.56 ns), interrupts masked, after one warm-up run\r\n");
}

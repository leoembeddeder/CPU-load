#include "simsensor.h"

#include <math.h>

#include "adc.h"
#include "critical.h"
#include "eventlog.h"
#include "tim.h"

#define TWO_PI          6.2831853f
#define VIB_FREQ_HZ     10.0f
#define VIB_PERIOD_US   100000U     /* 1 / 10 Hz */
#define VIB_AMP_MG      50.0f
#define VIB_NOISE_MG    8.0f
#define PRESS_PERIOD_S  300.0f
#define WINDOW_MS       1000U
#define SLOW_PERIOD_MS  100U
#define ADC_PERIOD_MS   500U

const char *const sim_inject_names[SIM_INJECT_COUNT] = { "temp", "vib" };

/* Written by the TIM6 ISR, read and reset by sim_poll(). */
static volatile float    s_vib_sumsq;
static volatile uint32_t s_vib_n;
static volatile float    s_vib_gain = 1.0f;

static uint32_t s_rng = 0x12345678UL;
static uint32_t s_window_start, s_slow_last, s_adc_last;
static uint32_t s_inject_until;
static int      s_inject = -1;

static sim_values_t s_val;

/* xorshift32: cheap, deterministic noise. Only touched from one context
   at a time (ISR has its own state below). */
static float noise(uint32_t *state, float amplitude)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    /* uniform in [-1, 1) */
    return amplitude * ((float)(x >> 8) * (2.0f / 16777216.0f) - 1.0f);
}

float sim_vib_generate(void)
{
    static uint32_t isr_rng = 0x9E3779B9UL;
    /* Keep the angle within one period. sinf() of a large argument needs
       an expensive range reduction: with t in seconds since boot the
       handler took up to 4345 cycles after 4 minutes; bounded, 606. */
    float t = (float)(tim2_us() % VIB_PERIOD_US) * 1e-6f;
    float a = s_vib_gain * VIB_AMP_MG * sinf(TWO_PI * VIB_FREQ_HZ * t)
            + noise(&isr_rng, VIB_NOISE_MG);
    return a;
}

void sim_vib_accumulate(float sample_mg)
{
    /* Masked: under FreeRTOS this runs in a task, and sim_poll() in
       another task reads and clears the sums. */
    uint32_t key = critical_enter();
    s_vib_sumsq += sample_mg * sample_mg;
    s_vib_n++;
    critical_exit(key);
}

static void vib_sample(void)
{
    sim_vib_accumulate(sim_vib_generate());
}

void sim_init(void)
{
    tim6_set_callback(vib_sample);
    adc_init();
    adc_measure(&s_val.temp_cc, &s_val.vdda_mv);
}

void sim_inject(sim_inject_t what, uint32_t now_ms)
{
    s_inject = (int)what;
    s_inject_until = now_ms + ((what == SIM_INJECT_TEMP) ? 10000U : 5000U);
    s_vib_gain = (what == SIM_INJECT_VIB) ? 8.0f : 1.0f;
}

void sim_poll(uint32_t now_ms)
{
    if (s_inject >= 0 && (int32_t)(now_ms - s_inject_until) >= 0) {
        s_inject = -1;
        s_vib_gain = 1.0f;
    }

    if ((now_ms - s_slow_last) >= SLOW_PERIOD_MS) {
        s_slow_last = now_ms;
        float tp = (float)(now_ms % (uint32_t)(PRESS_PERIOD_S * 1000.0f)) * 1e-3f;
        float press = 101325.0f + 150.0f * sinf(TWO_PI * tp / PRESS_PERIOD_S) + noise(&s_rng, 10.0f);
        s_val.pressure_pa = (uint32_t)lroundf(press);
    }

    if ((now_ms - s_adc_last) >= ADC_PERIOD_MS) {
        s_adc_last = now_ms;
        int32_t t;
        uint32_t mv;
        adc_measure(&t, &mv);                   /* 32 conversions, ~0.7 ms */
        s_val.temp_injected = (s_inject == SIM_INJECT_TEMP);
        if (s_val.temp_injected) {
            t += 2000;
        }
        s_val.temp_cc = t;
        s_val.vdda_mv = mv;
    }

    if ((now_ms - s_window_start) >= WINDOW_MS) {
        s_window_start = now_ms;
        uint32_t key = critical_enter();
        float sumsq = s_vib_sumsq;
        uint32_t n  = s_vib_n;
        s_vib_sumsq = 0.0f;
        s_vib_n = 0U;
        critical_exit(key);
        s_val.vib_samples = n;
        s_val.vib_rms_mg  = (n != 0U) ? (uint32_t)lroundf(sqrtf(sumsq / (float)n)) : 0U;
    }

    /* Alarms log once on entry, re-arm when the value is back to normal. */
    bool t_alarm = s_val.temp_cc >= DIE_TEMP_ALARM_CC;
    if (t_alarm && !s_val.temp_alarm) {
        eventlog_add(EV_DIE_TEMP_HIGH, (uint32_t)s_val.temp_cc);
    }
    s_val.temp_alarm = t_alarm;

    bool v_alarm = s_val.vib_rms_mg >= SIM_VIB_ALARM_MG;
    if (v_alarm && !s_val.vib_alarm) {
        eventlog_add(EV_SIM_VIB_HIGH, s_val.vib_rms_mg);
    }
    s_val.vib_alarm = v_alarm;

    s_val.inject_ms_left = (s_inject >= 0) ? (s_inject_until - now_ms) : 0U;
    s_val.inject_name    = (s_inject >= 0) ? sim_inject_names[s_inject] : "none";
}

void sim_get(sim_values_t *out)
{
    *out = s_val;
}

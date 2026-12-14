#ifndef SIMSENSOR_H
#define SIMSENSOR_H

/*
 * Sensor values. The board has no external sensors, so most of these are
 * SIMULATED in firmware to give the telemetry path and the dashboards
 * something realistic to carry. Everything that reports them labels them.
 *
 * MEASURED (ADC1, on-chip, drivers/adc.c), every 500 ms:
 *   temperature  die temperature, factory calibrated
 *   vdda         supply voltage computed from VREFINT
 *
 * SIMULATED:
 *   pressure     101325 Pa + 150 Pa sine (period 300 s) + noise
 *   vibration    10 Hz sine of 50 mg amplitude + noise, SAMPLED in the
 *                TIM6 interrupt; the RMS over each 1 s window is the value
 *                reported. The sampling and RMS are real processing, only
 *                the input signal is synthetic.
 *
 * "sim inject" adds a temporary fault (+20 C on top of the measured
 * temperature, or a vibration burst) so alarms and the dashboards can be
 * exercised; while it is active the temperature is flagged as injected.
 */

#include <stdbool.h>
#include <stdint.h>

#define DIE_TEMP_ALARM_CC       5000    /* 50.00 C die temperature */
#define SIM_VIB_ALARM_MG        200U

typedef struct {
    int32_t  temp_cc;           /* MEASURED die temperature, centi-degrees C */
    uint32_t vdda_mv;           /* MEASURED supply voltage */
    uint32_t pressure_pa;
    uint32_t vib_rms_mg;        /* last complete 1 s window */
    uint32_t vib_samples;       /* samples in that window */
    uint32_t inject_ms_left;
    const char *inject_name;
    bool     temp_injected;     /* +20 C 'sim inject temp' active */
    bool     temp_alarm;
    bool     vib_alarm;
} sim_values_t;

typedef enum {
    SIM_INJECT_TEMP = 0,        /* +20 C for 10 s */
    SIM_INJECT_VIB,             /* 8x vibration for 5 s */
    SIM_INJECT_COUNT
} sim_inject_t;

extern const char *const sim_inject_names[SIM_INJECT_COUNT];

void sim_init(void);            /* registers the TIM6 sampling callback */
void sim_poll(uint32_t now_ms); /* main loop: slow signals, RMS window, alarms */
void sim_get(sim_values_t *out);
void sim_inject(sim_inject_t what, uint32_t now_ms);

/* The TIM6 callback registered by sim_init() is
   sim_vib_accumulate(sim_vib_generate()). The FreeRTOS build splits it:
   the ISR generates the sample and queues it, a task accumulates it. */
float sim_vib_generate(void);           /* ISR context */
void  sim_vib_accumulate(float sample_mg);

#endif /* SIMSENSOR_H */

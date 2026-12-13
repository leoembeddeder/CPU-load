#ifndef SIMSENSOR_H
#define SIMSENSOR_H

/*
 * SIMULATED sensor data. The board has no sensors attached; these values
 * are generated in firmware so the telemetry path and the PC dashboard
 * have something realistic to carry. Everything that reports them labels
 * them "sim".
 *
 *   temperature  25 C + 3 C slow sine (period 120 s) + noise
 *   pressure     101325 Pa + 150 Pa sine (period 300 s) + noise
 *   vibration    10 Hz sine of 50 mg amplitude + noise, SAMPLED in the
 *                TIM6 interrupt; the RMS over each 1 s window is the value
 *                reported. The sampling and RMS are real processing, only
 *                the input signal is synthetic.
 *
 * "sim inject" adds a temporary fault (temperature step or vibration
 * burst) so alarms and the dashboard can be exercised.
 */

#include <stdbool.h>
#include <stdint.h>

#define SIM_TEMP_ALARM_CC       3500    /* 35.00 C */
#define SIM_VIB_ALARM_MG        200U

typedef struct {
    int32_t  temp_cc;           /* centi-degrees C */
    uint32_t pressure_pa;
    uint32_t vib_rms_mg;        /* last complete 1 s window */
    uint32_t vib_samples;       /* samples in that window */
    uint32_t inject_ms_left;
    const char *inject_name;
    bool     temp_alarm;
    bool     vib_alarm;
} sim_values_t;

typedef enum {
    SIM_INJECT_TEMP = 0,        /* +12 C for 10 s */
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

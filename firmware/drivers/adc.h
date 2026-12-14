#ifndef ADC_H
#define ADC_H

/*
 * ADC1 for the two on-chip analog sources (no external pins used):
 *   channel 18  temperature sensor (die temperature)
 *   channel 17  VREFINT, 1.21 V typ., used to compute the real VDDA
 * Both are scaled with the factory calibration values stored in system
 * memory, so the results are measurements, not estimates.
 */

#include <stdint.h>

#define ADC_CH_VREFINT  17U
#define ADC_CH_TEMP     18U

/* Factory calibration (DS10693, "Temperature sensor calibration values"
   and "Internal reference voltage calibration values"), measured at
   VDDA = 3.3 V. */
#define ADC_VREFINT_CAL (*(const volatile uint16_t *)0x1FFF7A2AUL)
#define ADC_TS_CAL1     (*(const volatile uint16_t *)0x1FFF7A2CUL)  /* 30 C */
#define ADC_TS_CAL2     (*(const volatile uint16_t *)0x1FFF7A2EUL)  /* 110 C */

void     adc_init(void);
uint32_t adc_read_sum(uint32_t channel, uint32_t samples);  /* sum of raw 12-bit samples */

/* One measurement of both channels. temp_cc in centi-degrees C, vdda in mV. */
void     adc_measure(int32_t *temp_cc, uint32_t *vdda_mv);

#endif /* ADC_H */

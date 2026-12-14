/* ADC1: on-chip temperature sensor and VREFINT, polled single conversions. */

#include "adc.h"

#include "stm32f4xx.h"

#define CAL_VDDA_MV     3300U
#define SAMPLES         16U

void adc_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
    (void)RCC->APB2ENR;                         /* ES0298: let the clock arrive */

    /* PCLK2 90 MHz / 4 = 22.5 MHz (max 36 MHz). TSVREFE powers the
       temperature sensor and VREFINT; VBATE must stay 0, it shares ch 18. */
    ADC->CCR = (ADC->CCR & ~(ADC_CCR_ADCPRE | ADC_CCR_VBATE))
             | ADC_CCR_ADCPRE_0 | ADC_CCR_TSVREFE;

    ADC1->CR1 = 0U;                             /* 12 bit, no scan, no IRQ */
    ADC1->CR2 = 0U;                             /* single conversion, right aligned */
    ADC1->SQR1 = 0U;                            /* L = 0: one conversion */
    /* 480 cycles = 21.3 us; the sensor needs >= 10 us sampling time. */
    ADC1->SMPR1 = (7UL << ADC_SMPR1_SMP17_Pos) | (7UL << ADC_SMPR1_SMP18_Pos);
    ADC1->CR2 = ADC_CR2_ADON;

    /* tSTAB (ADC) 3 us and tSTART (sensor) 10 us before the first sample. */
    for (volatile uint32_t i = 0U; i < 2000U; i++) {
    }
}

uint32_t adc_read_sum(uint32_t channel, uint32_t samples)
{
    uint32_t sum = 0U;
    ADC1->SQR3 = channel;
    for (uint32_t i = 0U; i < samples; i++) {
        ADC1->CR2 |= ADC_CR2_SWSTART;
        while ((ADC1->SR & ADC_SR_EOC) == 0U) {
        }
        sum += ADC1->DR;                        /* reading DR clears EOC */
    }
    return sum;
}

void adc_measure(int32_t *temp_cc, uint32_t *vdda_mv)
{
    /* Sums, not rounded means: averaging 16 samples gives resolution
       below one LSB (1 LSB of the sensor is about 0.3 C). */
    uint32_t vref = adc_read_sum(ADC_CH_VREFINT, SAMPLES);
    uint32_t ts   = adc_read_sum(ADC_CH_TEMP, SAMPLES);
    if (vref == 0U) {
        vref = 1U;
    }
    uint32_t cal = ADC_VREFINT_CAL;
    *vdda_mv = (CAL_VDDA_MV * cal * SAMPLES + vref / 2U) / vref;

    /* Rescale the reading to what it would be at the 3.3 V of the
       calibration: ts * VDDA / 3.3 V = ts * VREFINT_CAL / vref. Same
       sample count on both, so the sums cancel; x16 keeps the fraction. */
    int32_t ts33_x16 = (int32_t)(((uint64_t)ts * cal * 16U + vref / 2U) / vref);
    int32_t c1 = (int32_t)ADC_TS_CAL1;
    int32_t c2 = (int32_t)ADC_TS_CAL2;
    *temp_cc = 3000 + ((ts33_x16 - c1 * 16) * (11000 - 3000)) / ((c2 - c1) * 16);
}

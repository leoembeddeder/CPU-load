/*
 * SysTick time base (Cortex-M4 core peripheral, ARMv7-M ARM B3.3).
 *
 * 24-bit down counter clocked from HCLK (CLKSOURCE = 1). It reloads from
 * LOAD when it reaches 0 and raises the SysTick exception if TICKINT = 1.
 * At 180 MHz, 1 ms = 180 000 counts, well inside the 24-bit limit.
 */

#include "systick.h"
#include "stm32f4xx.h"

static volatile uint32_t s_ticks;
static volatile uint32_t s_wraps;      /* upper 32 bits of the uptime */

void systick_init(uint32_t hclk_hz, uint32_t tick_hz)
{
    uint32_t reload = (hclk_hz / tick_hz) - 1U;

    SysTick->CTRL = 0U;                         /* stop while configuring */
    SysTick->LOAD = reload & SysTick_LOAD_RELOAD_Msk;
    SysTick->VAL  = 0U;                         /* any write clears it */
    NVIC_SetPriority(SysTick_IRQn, (1UL << __NVIC_PRIO_BITS) - 1UL);  /* lowest */
    SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk
                  | SysTick_CTRL_TICKINT_Msk
                  | SysTick_CTRL_ENABLE_Msk;
}

__attribute__((weak)) void systick_tick_hook(void)
{
}

__attribute__((weak)) void systick_add_hook(uint32_t ms)
{
    (void)ms;
}

void SysTick_Handler(void)
{
    if (++s_ticks == 0U) {
        s_wraps++;
    }
    systick_tick_hook();
}

uint32_t systick_millis(void)
{
    /* 32-bit aligned read is atomic on Cortex-M, no need to mask IRQs */
    return s_ticks;
}

uint64_t systick_uptime_ms(void)
{
    /* A 64-bit value can't be read atomically on a 32-bit core. Re-read
       until the high word is the same before and after the low word, so
       an interrupt between the two reads can't give a torn value. */
    uint32_t hi, lo;
    do {
        hi = s_wraps;
        lo = s_ticks;
    } while (hi != s_wraps);
    return ((uint64_t)hi << 32) | lo;
}

void systick_add_ms(uint32_t ms)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    uint32_t before = s_ticks;
    s_ticks = before + ms;
    if (s_ticks < before) {
        s_wraps++;
    }
    __set_PRIMASK(primask);
    systick_add_hook(ms);
}

void systick_delay_ms(uint32_t ms)
{
    uint32_t start = s_ticks;
    /* Unsigned subtraction handles the 49.7-day wrap-around */
    while ((s_ticks - start) < ms) {
    }
}

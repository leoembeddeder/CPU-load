#include "iwdg.h"

#include "stm32f4xx.h"

#define KEY_START   0xCCCCU     /* also switches the LSI on */
#define KEY_UNLOCK  0x5555U
#define KEY_RELOAD  0xAAAAU

void iwdg_start(uint32_t timeout_ms)
{
    /* Freeze the counter while a debugger holds the core. */
    DBGMCU->APB1FZ |= DBGMCU_APB1_FZ_DBG_IWDG_STOP;

    IWDG->KR = KEY_START;
    IWDG->KR = KEY_UNLOCK;
    IWDG->PR = 4U;                              /* 32 kHz / 64 = 500 Hz */
    IWDG->RLR = timeout_ms / 2U - 1U;
    /* The values cross into the LSI clock domain. No timeout needed: if
       this never finishes, the watchdog itself resets the board. */
    while (IWDG->SR != 0U) {
    }
    IWDG->KR = KEY_RELOAD;
}

void iwdg_reload(void)
{
    IWDG->KR = KEY_RELOAD;
}

#ifndef IWDG_H
#define IWDG_H

#include <stdint.h>

/* Independent watchdog, clocked by the LSI (32 kHz nominal, 17..47 kHz).
   Once started only a reset stops it. timeout_ms: 2..8191, nominal. */
void iwdg_start(uint32_t timeout_ms);
void iwdg_reload(void);

#endif /* IWDG_H */

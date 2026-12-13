#ifndef LCD_DASH_H
#define LCD_DASH_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool     present;       /* ILI9486/9488 answered at init */
    bool     enabled;       /* screen being updated */
    uint32_t frames;
    uint32_t last_frame_us;
    uint32_t max_frame_us;
} lcd_dash_stats_t;

bool lcd_dash_init(void);               /* false: no display found, stays off */
void lcd_dash_enable(bool on);          /* on: full redraw at the next poll */
void lcd_dash_poll(uint32_t now_ms);    /* superloop or display task */
void lcd_dash_get(lcd_dash_stats_t *out);

/* Weak, empty by default; the FreeRTOS build uses a mutex so the 'lcd'
   commands (console task) and the display task never share the bus. */
void lcd_dash_lock(void);
void lcd_dash_unlock(void);

#endif /* LCD_DASH_H */

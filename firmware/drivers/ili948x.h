#ifndef ILI948X_H
#define ILI948X_H

/*
 * ILI9486 / ILI9488 480x320 TFT on an Arduino-Uno style shield
 * ("3.5 inch TFT LCD shield", 8-bit parallel 8080 bus), register-level.
 *
 * Shield signal  Arduino  Nucleo-F446RE
 *   LCD_RD         A0       PA0
 *   LCD_WR         A1       PA1
 *   LCD_RS (D/C)   A2       PA4
 *   LCD_CS         A3       PB0
 *   LCD_RST        A4       PC1
 *   LCD_D0         D8       PA9
 *   LCD_D1         D9       PC7
 *   LCD_D2         D2       PA10
 *   LCD_D3         D3       PB3   (SWO; free, the project debugs over SWD)
 *   LCD_D4         D4       PB5
 *   LCD_D5         D5       PB4
 *   LCD_D6         D6       PB10
 *   LCD_D7         D7       PA8
 *
 * The data bits are spread over three ports, so each byte is written as
 * three BSRR stores from precomputed tables, with WR pulsed low around
 * them. Pixels are RGB565 (two bytes).
 */

#include <stdbool.h>
#include <stdint.h>

#define LCD_W 480U
#define LCD_H 320U

typedef struct {
    uint32_t id;            /* from register 0xD3, e.g. 0x9486 / 0x9488; 0 = none */
    uint8_t  id_raw[4];
    bool     present;
    uint8_t  rotation;      /* 0..3, see ili_set_rotation() */
    bool     inverted;
    uint32_t pixels;        /* pixels written since init */
} ili_info_t;

void     ili_bus_init(void);
uint32_t ili_read_id(uint8_t raw[4]);    /* register 0xD3 */
bool     ili_init(void);                 /* reset + init; false if no ILI948x answers */
void     ili_get_info(ili_info_t *out);

void ili_set_rotation(uint8_t rot);      /* 0/2 landscape, 1/3 portrait */
void ili_set_invert(bool on);
void ili_display_on(bool on);
uint16_t ili_width(void);
uint16_t ili_height(void);

void ili_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
/* Open a window and stream pixels into it with ili_push(). */
void ili_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
void ili_push(uint16_t color, uint32_t count);
void ili_end(void);                      /* release CS after ili_push() */

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8U) << 8) | ((g & 0xFCU) << 3) | (b >> 3));
}

#endif /* ILI948X_H */

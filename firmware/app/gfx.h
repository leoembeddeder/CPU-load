#ifndef GFX_H
#define GFX_H

#include <stdbool.h>
#include <stdint.h>

#define GFX_CELL_W 6U   /* 5x7 glyph + 1 px gap, times the scale */
#define GFX_CELL_H 8U

#define GFX_BLACK   0x0000U
#define GFX_WHITE   0xFFFFU

void gfx_text(uint16_t x, uint16_t y, const char *s, uint8_t scale, uint16_t fg, uint16_t bg);
/* Text padded with spaces to 'width' characters (clears old longer values). */
void gfx_text_padded(uint16_t x, uint16_t y, const char *s, uint32_t width,
                     uint8_t scale, uint16_t fg, uint16_t bg);
void gfx_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
/* One vertical line of pixels, top to bottom. */
void gfx_column(uint16_t x, uint16_t y, const uint16_t *colors, uint16_t h);

#endif /* GFX_H */

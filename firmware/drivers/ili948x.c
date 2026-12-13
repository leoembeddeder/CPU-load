#include "ili948x.h"

#include <stddef.h>

#include "gpio.h"
#include "stm32f4xx.h"
#include "systick.h"

/* Control lines */
#define RD_PORT  GPIOA
#define RD_PIN   0U
#define WR_PORT  GPIOA
#define WR_PIN   1U
#define RS_PORT  GPIOA
#define RS_PIN   4U
#define CS_PORT  GPIOB
#define CS_PIN   0U
#define RST_PORT GPIOC
#define RST_PIN  1U

/* Data bit n -> port/pin */
static GPIO_TypeDef *const k_dport[8] = { GPIOA, GPIOC, GPIOA, GPIOB, GPIOB, GPIOB, GPIOB, GPIOA };
static const uint8_t       k_dpin[8]  = { 9U,    7U,    10U,   3U,    5U,    4U,    10U,   8U };

/* BSRR words per byte value: set the 1 bits, reset the 0 bits. */
static uint32_t s_bsrr_a[256], s_bsrr_b[256], s_bsrr_c[256];

static ili_info_t s_info;
static uint16_t   s_w = LCD_W, s_h = LCD_H;

#define WR_LOW   (1UL << (WR_PIN + 16U))
#define WR_HIGH  (1UL << WR_PIN)

static inline void pin_hi(GPIO_TypeDef *p, uint32_t pin) { p->BSRR = 1UL << pin; }
static inline void pin_lo(GPIO_TypeDef *p, uint32_t pin) { p->BSRR = 1UL << (pin + 16U); }

static void short_delay(uint32_t n)
{
    for (volatile uint32_t i = 0U; i < n; i++) {
    }
}

static inline void write8(uint8_t b)
{
    /* WR low together with the port A data bits, then B and C; the two
       extra stores give the >15 ns data setup before the rising edge. */
    GPIOA->BSRR = s_bsrr_a[b] | WR_LOW;
    GPIOB->BSRR = s_bsrr_b[b];
    GPIOC->BSRR = s_bsrr_c[b];
    __NOP();
    GPIOA->BSRR = WR_HIGH;
}

static void write_cmd(uint8_t c)
{
    pin_lo(RS_PORT, RS_PIN);
    write8(c);
    pin_hi(RS_PORT, RS_PIN);
}

static void write_cmd_data(uint8_t c, const uint8_t *d, size_t n)
{
    pin_lo(CS_PORT, CS_PIN);
    write_cmd(c);
    for (size_t i = 0U; i < n; i++) {
        write8(d[i]);
    }
    pin_hi(CS_PORT, CS_PIN);
}

static void data_dir(bool output)
{
    for (uint32_t i = 0U; i < 8U; i++) {
        gpio_set_mode(k_dport[i], k_dpin[i], output ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT);
    }
}

static uint8_t read8(void)
{
    pin_lo(RD_PORT, RD_PIN);
    short_delay(40U);                   /* ID reads need ~ 340 ns access time */
    uint32_t a = GPIOA->IDR, b = GPIOB->IDR, c = GPIOC->IDR;
    pin_hi(RD_PORT, RD_PIN);
    short_delay(20U);
    uint32_t in[3] = { a, b, c };
    uint8_t v = 0U;
    for (uint32_t i = 0U; i < 8U; i++) {
        uint32_t port = (k_dport[i] == GPIOA) ? 0U : (k_dport[i] == GPIOB) ? 1U : 2U;
        if ((in[port] >> k_dpin[i]) & 1U) {
            v |= (uint8_t)(1U << i);
        }
    }
    return v;
}

void ili_bus_init(void)
{
    for (uint32_t v = 0U; v < 256U; v++) {
        uint32_t a = 0U, b = 0U, c = 0U;
        for (uint32_t i = 0U; i < 8U; i++) {
            uint32_t bit = ((v >> i) & 1U) ? (1UL << k_dpin[i]) : (1UL << (k_dpin[i] + 16U));
            if (k_dport[i] == GPIOA) { a |= bit; }
            else if (k_dport[i] == GPIOB) { b |= bit; }
            else { c |= bit; }
        }
        s_bsrr_a[v] = a;
        s_bsrr_b[v] = b;
        s_bsrr_c[v] = c;
    }

    gpio_clock_enable(GPIOA);
    gpio_clock_enable(GPIOB);
    gpio_clock_enable(GPIOC);

    /* Idle levels first, then outputs: no glitch on the strobes. */
    pin_hi(RD_PORT, RD_PIN);
    pin_hi(WR_PORT, WR_PIN);
    pin_hi(RS_PORT, RS_PIN);
    pin_hi(CS_PORT, CS_PIN);
    pin_hi(RST_PORT, RST_PIN);
    GPIO_TypeDef *const cport[5] = { RD_PORT, WR_PORT, RS_PORT, CS_PORT, RST_PORT };
    const uint8_t       cpin[5]  = { RD_PIN, WR_PIN, RS_PIN, CS_PIN, RST_PIN };
    for (uint32_t i = 0U; i < 5U; i++) {
        gpio_set_speed(cport[i], cpin[i], GPIO_SPEED_HIGH);
        gpio_set_mode(cport[i], cpin[i], GPIO_MODE_OUTPUT);
    }
    for (uint32_t i = 0U; i < 8U; i++) {
        gpio_set_speed(k_dport[i], k_dpin[i], GPIO_SPEED_HIGH);
        gpio_set_pull(k_dport[i], k_dpin[i], GPIO_PULL_NONE);
    }
    data_dir(true);
}

uint32_t ili_read_id(uint8_t raw[4])
{
    pin_lo(CS_PORT, CS_PIN);
    write_cmd(0xD3U);
    data_dir(false);
    for (uint32_t i = 0U; i < 4U; i++) {
        raw[i] = read8();               /* dummy, 0x00, 0x94, 0x86/0x88 */
    }
    data_dir(true);
    pin_hi(CS_PORT, CS_PIN);
    return ((uint32_t)raw[2] << 8) | raw[3];
}

void ili_set_rotation(uint8_t rot)
{
    /* MADCTL: MY 0x80, MX 0x40, MV 0x20 (row/column exchange), BGR 0x08 */
    static const uint8_t k_madctl[4] = { 0x28U, 0x48U, 0xE8U, 0x88U };
    rot &= 3U;
    uint8_t m = k_madctl[rot];
    write_cmd_data(0x36U, &m, 1U);
    s_info.rotation = rot;
    s_w = (rot & 1U) ? LCD_H : LCD_W;
    s_h = (rot & 1U) ? LCD_W : LCD_H;
}

void ili_set_invert(bool on)
{
    write_cmd_data(on ? 0x21U : 0x20U, NULL, 0U);
    s_info.inverted = on;
}

void ili_display_on(bool on)
{
    write_cmd_data(on ? 0x29U : 0x28U, NULL, 0U);
}

uint16_t ili_width(void)  { return s_w; }
uint16_t ili_height(void) { return s_h; }

bool ili_init(void)
{
    ili_bus_init();

    pin_lo(RST_PORT, RST_PIN);
    systick_delay_ms(20U);
    pin_hi(RST_PORT, RST_PIN);
    systick_delay_ms(150U);

    s_info.id = ili_read_id(s_info.id_raw);
    s_info.present = (s_info.id == 0x9486U || s_info.id == 0x9488U);

    write_cmd_data(0x01U, NULL, 0U);            /* software reset */
    systick_delay_ms(150U);
    write_cmd_data(0x11U, NULL, 0U);            /* sleep out */
    systick_delay_ms(150U);

    static const uint8_t pix = 0x55U;           /* 16 bit/pixel (RGB565) */
    write_cmd_data(0x3AU, &pix, 1U);
    if (s_info.id == 0x9486U) {
        /* Power and VCOM values used by most ILI9486 shields */
        static const uint8_t pwr1[] = { 0x0DU, 0x0DU };
        static const uint8_t pwr2[] = { 0x43U, 0x00U };
        static const uint8_t pwr3[] = { 0x00U };
        static const uint8_t vcom[] = { 0x00U, 0x48U };
        write_cmd_data(0xC0U, pwr1, sizeof pwr1);
        write_cmd_data(0xC1U, pwr2, sizeof pwr2);
        write_cmd_data(0xC2U, pwr3, sizeof pwr3);
        write_cmd_data(0xC5U, vcom, sizeof vcom);
    }
    ili_set_rotation(0U);
    ili_set_invert(false);
    ili_display_on(true);
    systick_delay_ms(20U);
    return s_info.present;
}

void ili_get_info(ili_info_t *out)
{
    *out = s_info;
}

void ili_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    uint16_t x1 = (uint16_t)(x + w - 1U), y1 = (uint16_t)(y + h - 1U);
    pin_lo(CS_PORT, CS_PIN);
    write_cmd(0x2AU);
    write8((uint8_t)(x >> 8)); write8((uint8_t)x);
    write8((uint8_t)(x1 >> 8)); write8((uint8_t)x1);
    write_cmd(0x2BU);
    write8((uint8_t)(y >> 8)); write8((uint8_t)y);
    write8((uint8_t)(y1 >> 8)); write8((uint8_t)y1);
    write_cmd(0x2CU);                           /* memory write; CS stays low */
}

void ili_push(uint16_t color, uint32_t count)
{
    /* Look the port words up once per call, not once per byte. */
    uint8_t hi = (uint8_t)(color >> 8), lo = (uint8_t)color;
    uint32_t ah = s_bsrr_a[hi] | WR_LOW, bh = s_bsrr_b[hi], ch = s_bsrr_c[hi];
    uint32_t al = s_bsrr_a[lo] | WR_LOW, bl = s_bsrr_b[lo], cl = s_bsrr_c[lo];
    s_info.pixels += count;
    while (count-- > 0U) {
        GPIOA->BSRR = ah;
        GPIOB->BSRR = bh;
        GPIOC->BSRR = ch;
        __NOP();
        GPIOA->BSRR = WR_HIGH;
        GPIOA->BSRR = al;
        GPIOB->BSRR = bl;
        GPIOC->BSRR = cl;
        __NOP();
        GPIOA->BSRR = WR_HIGH;
    }
}

void ili_end(void)
{
    pin_hi(CS_PORT, CS_PIN);
}

void ili_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
    if (x >= s_w || y >= s_h || w == 0U || h == 0U) {
        return;
    }
    if (x + w > s_w) { w = (uint16_t)(s_w - x); }
    if (y + h > s_h) { h = (uint16_t)(s_h - y); }
    ili_window(x, y, w, h);
    ili_push(color, (uint32_t)w * h);
    pin_hi(CS_PORT, CS_PIN);
}

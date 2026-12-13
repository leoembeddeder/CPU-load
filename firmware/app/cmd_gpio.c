/*
 * GPIO commands. Pins are named like the datasheet: PA5, pc13, ...
 *
 * Some pins are refused for writes and mode changes because changing them
 * would cut the console, the debugger or the clock, or fight the board:
 *   PA2/PA3   USART2 to ST-LINK (console)     PA13/PA14  SWD
 *   PC14/PC15 LSE crystal                     PH0/PH1    HSE / ST-LINK MCO
 *   PC13      B1 button (tied to GND when pressed)
 * PA5 (LD2) can be written but goes through the LED controller so the
 * blink logic does not overwrite it.
 */

#include "commands.h"

#include <ctype.h>
#include <stddef.h>

#include "board.h"
#include "cli.h"
#include "cli_args.h"
#include "eventlog.h"
#include "gpio.h"
#include "led_ctrl.h"

#define GPIO_PORTS  8U          /* A..H */

typedef struct {
    GPIO_TypeDef *port;
    uint32_t      index;        /* 0 = A */
    uint32_t      pin;
} pin_ref_t;

typedef struct {
    uint8_t     port;
    uint8_t     pin;
    const char *why;
} protected_pin_t;

static const protected_pin_t k_protected[] = {
    { 0U, 2U,  "console USART2 TX" },
    { 0U, 3U,  "console USART2 RX" },
    { 0U, 13U, "SWDIO" },
    { 0U, 14U, "SWCLK" },
    { 2U, 13U, "B1 button" },
    { 2U, 14U, "LSE oscillator" },
    { 2U, 15U, "LSE oscillator" },
    { 7U, 0U,  "HSE oscillator" },
    { 7U, 1U,  "HSE oscillator" },
    /* 3.5" TFT shield on the Arduino header (drivers/ili948x.h) */
    { 0U, 0U,  "TFT shield LCD_RD" },
    { 0U, 1U,  "TFT shield LCD_WR" },
    { 0U, 4U,  "TFT shield LCD_RS" },
    { 1U, 0U,  "TFT shield LCD_CS" },
    { 2U, 1U,  "TFT shield LCD_RST" },
    { 0U, 9U,  "TFT shield LCD_D0" },
    { 2U, 7U,  "TFT shield LCD_D1" },
    { 0U, 10U, "TFT shield LCD_D2" },
    { 1U, 3U,  "TFT shield LCD_D3" },
    { 1U, 5U,  "TFT shield LCD_D4" },
    { 1U, 4U,  "TFT shield LCD_D5" },
    { 1U, 10U, "TFT shield LCD_D6" },
    { 0U, 8U,  "TFT shield LCD_D7" },
};

static const char *const k_mode_names[] = { "input", "output", "af", "analog" };
static const char *const k_pull_names[] = { "none", "up", "down" };

static GPIO_TypeDef *port_base(uint32_t index)
{
    return (GPIO_TypeDef *)(GPIOA_BASE + index * 0x400UL);
}

static bool parse_pin(const char *s, pin_ref_t *out)
{
    if (toupper((unsigned char)s[0]) != 'P') {
        return false;
    }
    char letter = (char)toupper((unsigned char)s[1]);
    if (letter < 'A' || letter >= (char)('A' + GPIO_PORTS)) {
        return false;
    }
    uint32_t pin;
    if (!cli_parse_u32(&s[2], 0U, 15U, &pin)) {
        return false;
    }
    out->index = (uint32_t)(letter - 'A');
    out->port  = port_base(out->index);
    out->pin   = pin;
    return true;
}

static cli_status_t arg_pin(const char *s, pin_ref_t *out)
{
    if (!parse_pin(s, out)) {
        return cli_error(CLI_ERR_ARG, "pin '%s' invalid (expected PA0..PH15)", s);
    }
    gpio_clock_enable(out->port);       /* registers read as 0 without it */
    return CLI_OK;
}

static const char *protected_reason(const pin_ref_t *p)
{
    for (size_t i = 0; i < sizeof k_protected / sizeof k_protected[0]; i++) {
        if (k_protected[i].port == p->index && k_protected[i].pin == p->pin) {
            return k_protected[i].why;
        }
    }
    return NULL;
}

static bool is_led(const pin_ref_t *p)
{
    return p->port == BOARD_LED_PORT && p->pin == BOARD_LED_PIN;
}

static cli_status_t gpio_read_cmd(int argc, char *argv[])
{
    (void)argc;
    pin_ref_t p;
    cli_status_t st = arg_pin(argv[0], &p);
    if (st != CLI_OK) {
        return st;
    }
    gpio_mode_t mode = gpio_get_mode(p.port, p.pin);
    cli_printf("P%c%lu = %u (%s", (char)('A' + p.index), (unsigned long)p.pin,
               gpio_read(p.port, p.pin) ? 1U : 0U, k_mode_names[mode]);
    if (mode == GPIO_MODE_OUTPUT) {
        cli_printf(", ODR %u", gpio_read_output(p.port, p.pin) ? 1U : 0U);
    }
    cli_puts(")\r\n");
    return CLI_OK;
}

static cli_status_t gpio_write_cmd(int argc, char *argv[])
{
    (void)argc;
    pin_ref_t p;
    cli_status_t st = arg_pin(argv[0], &p);
    if (st != CLI_OK) {
        return st;
    }
    uint32_t level;
    st = cli_arg_u32("level", argv[1], 0U, 1U, &level);
    if (st != CLI_OK) {
        return st;
    }
    const char *why = protected_reason(&p);
    if (why != NULL) {
        return cli_error(CLI_ERR_EXEC, "%s is reserved (%s)", argv[0], why);
    }
    if (gpio_get_mode(p.port, p.pin) != GPIO_MODE_OUTPUT) {
        return cli_error(CLI_ERR_EXEC, "%s is not an output (use 'gpio mode %s output')",
                         argv[0], argv[0]);
    }

    if (is_led(&p)) {
        led_ctrl_set(level != 0U);      /* also stops blinking */
    } else {
        gpio_write(p.port, p.pin, level != 0U);
    }
    eventlog_add(EV_GPIO_WRITE, (p.index << 8) | (p.pin << 1) | level);
    cli_printf("P%c%lu <- %lu\r\n", (char)('A' + p.index), (unsigned long)p.pin,
               (unsigned long)level);
    return CLI_OK;
}

static cli_status_t gpio_mode_cmd(int argc, char *argv[])
{
    pin_ref_t p;
    cli_status_t st = arg_pin(argv[0], &p);
    if (st != CLI_OK) {
        return st;
    }
    /* "af" is listed for status output only; alternate functions belong to
       the drivers that own the peripheral. */
    static const char *const k_settable[] = { "input", "output", "analog" };
    static const gpio_mode_t k_map[] = { GPIO_MODE_INPUT, GPIO_MODE_OUTPUT, GPIO_MODE_ANALOG };
    size_t mi;
    st = cli_arg_choice("mode", argv[1], k_settable, 3U, &mi);
    if (st != CLI_OK) {
        return st;
    }
    size_t pi = GPIO_PULL_NONE;
    if (argc == 3) {
        st = cli_arg_choice("pull", argv[2], k_pull_names, 3U, &pi);
        if (st != CLI_OK) {
            return st;
        }
    }
    const char *why = protected_reason(&p);
    if (why != NULL) {
        return cli_error(CLI_ERR_EXEC, "%s is reserved (%s)", argv[0], why);
    }
    if (is_led(&p) && k_map[mi] != GPIO_MODE_OUTPUT) {
        return cli_error(CLI_ERR_EXEC, "%s drives LD2 and must stay an output", argv[0]);
    }
    if (k_map[mi] == GPIO_MODE_ANALOG && pi != GPIO_PULL_NONE) {
        return cli_error(CLI_ERR_ARG, "analog mode takes no pull resistor");
    }

    if (k_map[mi] == GPIO_MODE_OUTPUT) {
        /* Push-pull, low speed, start low rather than whatever ODR held. */
        gpio_set_otype(p.port, p.pin, GPIO_OTYPE_PUSHPULL);
        gpio_set_speed(p.port, p.pin, GPIO_SPEED_LOW);
        if (!is_led(&p)) {
            gpio_write(p.port, p.pin, false);
        }
    }
    gpio_set_pull(p.port, p.pin, (gpio_pull_t)pi);
    gpio_set_mode(p.port, p.pin, k_map[mi]);
    eventlog_add(EV_GPIO_MODE, (p.index << 8) | (p.pin << 2) | (uint32_t)k_map[mi]);
    cli_printf("P%c%lu: %s, pull %s\r\n", (char)('A' + p.index), (unsigned long)p.pin,
               k_settable[mi], k_pull_names[pi]);
    return CLI_OK;
}

static cli_status_t gpio_status_cmd(int argc, char *argv[])
{
    (void)argc;
    char letter = (char)toupper((unsigned char)argv[0][0]);
    if (argv[0][1] != '\0' || letter < 'A' || letter >= (char)('A' + GPIO_PORTS)) {
        return cli_error(CLI_ERR_ARG, "port '%s' invalid (expected A..H)", argv[0]);
    }
    uint32_t index = (uint32_t)(letter - 'A');
    GPIO_TypeDef *port = port_base(index);

    if (!gpio_clock_is_enabled(port)) {
        cli_printf("GPIO%c clock is off (port unused, reset state)\r\n", letter);
        return CLI_OK;
    }
    static const char *const k_pull_short[] = { "-", "up", "down", "?" };
    static const char *const k_speed[] = { "low", "med", "fast", "high" };
    cli_puts("pin   mode    in out type speed pull af  note\r\n");
    for (uint32_t pin = 0; pin < 16U; pin++) {
        pin_ref_t p = { port, index, pin };
        gpio_mode_t mode = gpio_get_mode(port, pin);
        const char *note = protected_reason(&p);
        if (note == NULL && is_led(&p)) {
            note = "LD2";
        }
        cli_printf("P%c%-2lu  %-7s %u  %u   %-4s %-5s %-4s ",
                   letter, (unsigned long)pin, k_mode_names[mode],
                   gpio_read(port, pin) ? 1U : 0U,
                   gpio_read_output(port, pin) ? 1U : 0U,
                   (gpio_get_otype(port, pin) == GPIO_OTYPE_OPENDRAIN) ? "od" : "pp",
                   k_speed[gpio_get_speed(port, pin)],
                   k_pull_short[gpio_get_pull(port, pin)]);
        if (mode == GPIO_MODE_AF) {
            cli_printf("%-3lu ", (unsigned long)gpio_get_af(port, pin));
        } else {
            cli_puts("-   ");
        }
        cli_printf("%s\r\n", (note != NULL) ? note : "");
    }
    return CLI_OK;
}

static const cli_cmd_t k_cmds[] = {
    { "gpio read",   "<pin>",                       "read a pin, e.g. gpio read PC13",  1U, 1U, gpio_read_cmd },
    { "gpio write",  "<pin> <0|1>",                 "drive an output pin",              2U, 2U, gpio_write_cmd },
    { "gpio mode",   "<pin> <input|output|analog> [none|up|down]",
                                                    "configure a pin",                  2U, 3U, gpio_mode_cmd },
    { "gpio status", "<port>",                      "configuration of all pins, A..H",  1U, 1U, gpio_status_cmd },
};

void cmd_gpio_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

/*
 * 'lcd' commands: bring-up and test of the ILI9486/9488 shield.
 */

#include <stdint.h>

#include "cli.h"
#include "cli_args.h"
#include "commands.h"
#include "ili948x.h"
#include "lcd_dash.h"
#include "tim.h"

static cli_status_t lcd_init_cmd(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    lcd_dash_enable(false);
    lcd_dash_lock();
    bool ok = lcd_dash_init();
    lcd_dash_unlock();
    lcd_dash_enable(ok);
    ili_info_t i;
    ili_get_info(&i);
    cli_printf("ID register 0xD3: %02X %02X %02X %02X -> 0x%04lX (%s)\r\n",
               i.id_raw[0], i.id_raw[1], i.id_raw[2], i.id_raw[3], (unsigned long)i.id,
               ok ? (i.id == 0x9488U ? "ILI9488" : "ILI9486") : "not recognised");
    return CLI_OK;
}

static cli_status_t lcd_test_cmd(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    static const uint16_t bars[8] = { 0xFFFFU, 0xFFE0U, 0x07FFU, 0x07E0U,
                                      0xF81FU, 0xF800U, 0x001FU, 0x0000U };
    lcd_dash_enable(false);                     /* 'lcd dash' brings it back */
    lcd_dash_lock();
    uint16_t w = ili_width(), h = ili_height();
    uint32_t t0 = tim2_us();
    for (uint32_t i = 0U; i < 8U; i++) {
        ili_fill_rect((uint16_t)(i * w / 8U), 0U, (uint16_t)(w / 8U), h, bars[i]);
    }
    uint32_t us = tim2_us() - t0;
    /* Orientation markers: red square top-left, green top-right, blue bottom-left */
    ili_fill_rect(0U, 0U, 40U, 40U, 0xF800U);
    ili_fill_rect((uint16_t)(w - 40U), 0U, 40U, 40U, 0x07E0U);
    ili_fill_rect(0U, (uint16_t)(h - 40U), 40U, 40U, 0x001FU);
    lcd_dash_unlock();
    cli_printf("%ux%u colour bars: white yellow cyan green magenta red blue black\r\n",
               (unsigned)w, (unsigned)h);
    cli_printf("markers: RED top-left, GREEN top-right, BLUE bottom-left\r\n");
    cli_printf("full screen fill took %lu us; 'lcd dash' returns to the dashboard\r\n",
               (unsigned long)us);
    return CLI_OK;
}

static cli_status_t lcd_rot_cmd(int argc, char *argv[])
{
    (void)argc;
    uint32_t r;
    if (!cli_parse_u32(argv[0], 0U, 3U, &r)) {
        return cli_error(CLI_ERR_ARG, "rotation must be 0..3");
    }
    lcd_dash_lock();
    ili_set_rotation((uint8_t)r);
    lcd_dash_unlock();
    /* The dashboard layout is landscape: redraw it, or stop it in portrait. */
    lcd_dash_enable((r & 1U) == 0U);
    cli_printf("rotation %lu: %ux%u\r\n", (unsigned long)r, (unsigned)ili_width(), (unsigned)ili_height());
    return CLI_OK;
}

static cli_status_t lcd_invert_cmd(int argc, char *argv[])
{
    (void)argc;
    uint32_t v;
    if (!cli_parse_u32(argv[0], 0U, 1U, &v)) {
        return cli_error(CLI_ERR_ARG, "use 0 or 1");
    }
    lcd_dash_lock();
    ili_set_invert(v != 0U);
    lcd_dash_unlock();
    cli_printf("colour inversion %s\r\n", v ? "on" : "off");
    return CLI_OK;
}

static cli_status_t lcd_dash_cmd(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    lcd_dash_stats_t d;
    lcd_dash_get(&d);
    if (!d.present) {
        return cli_error(CLI_ERR_EXEC, "no ILI9486/9488 found ('lcd init' to retry)");
    }
    lcd_dash_lock();
    if (ili_width() < ili_height()) {
        ili_set_rotation(0U);
    }
    lcd_dash_unlock();
    lcd_dash_enable(true);
    cli_puts("dashboard on\r\n");
    return CLI_OK;
}

static cli_status_t lcd_status_cmd(int argc, char *argv[])
{
    (void)argc;
    (void)argv;
    ili_info_t i;
    lcd_dash_stats_t d;
    ili_get_info(&i);
    lcd_dash_get(&d);
    cli_printf("Controller  %s (ID 0x%04lX), 8-bit parallel, RGB565\r\n",
               !d.present ? "none" : (i.id == 0x9488U ? "ILI9488" : "ILI9486"), (unsigned long)i.id);
    cli_printf("Screen      %ux%u, rotation %u, inversion %s\r\n", (unsigned)ili_width(),
               (unsigned)ili_height(), (unsigned)i.rotation, i.inverted ? "on" : "off");
    cli_printf("Dashboard   %s, %lu frames, last %lu us, max %lu us\r\n",
               d.enabled ? "on" : "off", (unsigned long)d.frames,
               (unsigned long)d.last_frame_us, (unsigned long)d.max_frame_us);
    cli_printf("Pixels      %lu written\r\n", (unsigned long)i.pixels);
    return CLI_OK;
}

static const cli_cmd_t k_cmds[] = {
    { "lcd status", "",      "display controller and dashboard state", 0U, 0U, lcd_status_cmd },
    { "lcd dash",   "",      "show the live dashboard",              0U, 0U, lcd_dash_cmd },
    { "lcd init",   "",      "reset the display, read its ID",       0U, 0U, lcd_init_cmd },
    { "lcd test",   "",      "colour bars and orientation markers",  0U, 0U, lcd_test_cmd },
    { "lcd rot",    "<0-3>", "rotation (0/2 landscape, 1/3 portrait)", 1U, 1U, lcd_rot_cmd },
    { "lcd invert", "<0|1>", "colour inversion off/on",              1U, 1U, lcd_invert_cmd },
};

void cmd_lcd_register(void)
{
    (void)cli_register(k_cmds, sizeof k_cmds / sizeof k_cmds[0]);
}

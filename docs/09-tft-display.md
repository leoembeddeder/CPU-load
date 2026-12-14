# TFT dashboard (ILI9488 / ILI9486 shield)

This is an addition beyond the eight modules of the original spec. The
board now shows its own live diagnostics on a 3.5" 480x320 TFT shield
plugged into the Arduino header, so you can read the board's state without
a PC.

Files:
- `drivers/ili948x.c/.h`: register-level 8080 parallel bus and controller
  set-up
- `app/gfx.c/.h`: 5x7 font (scalable), rectangles, pixel columns
- `app/lcd_dash.c/.h`: the dashboard screen
- `app/cmd_lcd.c`: the `lcd` commands

## 1. Hardware

The shield is the common "3.5 inch TFT LCD shield for Arduino Uno". Its
8-bit parallel bus maps onto the Nucleo like this:

| Signal | Arduino | Nucleo pin | | Signal | Arduino | Nucleo pin |
|---|---|---|---|---|---|---|
| LCD_RD | A0 | PA0 | | LCD_D0 | D8 | PA9 |
| LCD_WR | A1 | PA1 | | LCD_D1 | D9 | PC7 |
| LCD_RS (D/C) | A2 | PA4 | | LCD_D2 | D2 | PA10 |
| LCD_CS | A3 | PB0 | | LCD_D3 | D3 | PB3 |
| LCD_RST | A4 | PC1 | | LCD_D4 | D4 | PB5 |
| | | | | LCD_D5 | D5 | PB4 |
| | | | | LCD_D6 | D6 | PB10 |
| | | | | LCD_D7 | D7 | PA8 |

None of these collide with the firmware's other pins:
- The console uses PA2/PA3. On the Nucleo they go to the ST-LINK, not to
  D0/D1.
- SWD uses PA13/PA14. PB3 (SWO) is free because the project debugs over
  SWD.
- LD2 (PA5 = D13) only drives the shield's unused SD-card clock line.

All 13 pins are now reserved in the `gpio` commands, like the console and
SWD pins. `diag_check.py` used to borrow PB0 for its GPIO checks, and PB0
is the display's chip select. The checks now use PC8 instead, and a new
check confirms that writing a display pin is refused.

**Identification:**
- At start-up the driver resets the panel and reads register 0xD3. This
  board answers `00 00 94 88`: an **ILI9488**.
- ILI9486 panels are recognised too and get the usual power/VCOM set-up.
- Without a display, or with a different controller, the dashboard stays
  off and the rest of the firmware is unaffected.

## 2. Driver

The eight data bits are spread over three ports (A, B, C), so a byte can't
be written to one ODR. At start-up the driver builds three 256-entry
tables holding the BSRR word for each byte value, one per port. A byte
then costs four stores:
- port A data, with WR pulled low in the same store;
- port B data;
- port C data;
- WR high.

The two stores in between give the data setup time before WR's rising
edge, which latches the data.

Pixels are RGB565, two bytes each. For a solid fill the six BSRR words are
looked up once, outside the loop:

| Operation | Time |
|---|---|
| full screen 480x320 fill, first version (table lookup per byte) | 68.0 ms |
| full screen fill, words hoisted out of the loop | 23.2 ms (151 ns/pixel) |

Colour order (BGR in MADCTL) and orientation were checked on the real
panel with `lcd test`:
- the colour bars come out white, yellow, cyan, green, magenta, red, blue,
  black;
- the markers sit red top-left, green top-right, blue bottom-left.

## 3. Dashboard

```
+--------------------------------------------------------------+
| STM32 DIAG MANAGER          v0.8.0 FreeRTOS   up 0:12:34     |
| CPU LOAD | STACK PEAK | UART ERRORS | LOG WARN/ERR           |  measured
| DIE TEMP | PRESS SIM  | VIBRATION SIM | TIM6 LATE            |  (die temp + VDDA measured, v1.1)
| VIBRATION RMS [SIMULATED]   | DIE TEMPERATURE [MEASURED]     |  116 s history
| #41 37.658s ERR rtos task_stack_ovf ...        (last event)  |
+--------------------------------------------------------------+
```

- **Values** are redrawn in place every 500 ms. Text is drawn as solid
  cells and padded with spaces, so a shorter value overwrites a longer one
  without clearing the area first, and nothing flickers.
- **Charts** are redrawn every second, one pixel column at a time: grid,
  dashed alarm line, then the data as a line joining each point to the
  previous one. Each column is pushed as runs of one colour.
- **Simulated data** is marked in violet everywhere it appears: the SIM
  badges on the tiles and the [SIMULATED] chart titles.

| Measured (`lcd status`) | |
|---|---|
| values only | 12.8 ms per frame |
| values + both charts | 32.2 ms |
| first full redraw (background, tiles, charts) | 74.7 ms |
| CPU load, display task (FreeRTOS, `rtos tasks`) | 4.4 % |
| CPU load, whole system, idle with the dashboard | 5.3 % (was 0.8 %) |

**Bare-metal build:** `lcd_dash_poll()` runs in the superloop, so for up
to 32 ms each second nothing else in the loop runs. Interrupts keep going,
and the serial driver buffers input in IRQ/DMA mode, so nothing is lost.
The cost is slower echo during those 32 ms.

**FreeRTOS build:**
- A `display` task at priority 1 does the drawing.
- Sampling, monitoring and the button/LED task all have higher priorities
  and preempt it.
- The console and telemetry tasks share its priority and get time slices.
- A mutex (`lcd_dash_lock`) keeps the `lcd` commands, which run in the
  console task, off the bus while a frame is being drawn. In the bare-metal
  build the lock functions are empty weak stubs.

## 4. Commands

| Command | Effect |
|---|---|
| `lcd status` | controller ID, rotation, inversion, frame count and timing |
| `lcd init` | reset the panel, read the ID again, restart the dashboard |
| `lcd test` | colour bars and orientation markers, with fill timing (pauses the dashboard) |
| `lcd dash` | back to the dashboard |
| `lcd rot <0-3>` | rotation; the dashboard only runs in landscape (0/2) |
| `lcd invert <0\|1>` | colour inversion, for panels that need it |

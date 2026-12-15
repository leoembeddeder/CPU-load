# STM32 Embedded Diagnostic & Management System

Register-level firmware for the **STM32F446RE (Nucleo-F446RE)** that turns the
board into a small embedded controller. A PC can query, control and diagnose
it over the ST-LINK virtual COM port.

## Why this exists

When firmware crashes or hangs in the field, there is no debugger attached.
This project makes the board explain what went wrong after it restarts:

```
Reset cause: independent watchdog (RCC_CSR flags 0x24000000)
Boot #16, RAM log kept from previous run
Watchdog reset: no check-in from io console telemetry display (suspect: io)
```

It is a learning and reference project for one board, not a product. It may
be useful if you are learning the STM32 without HAL, or want to borrow one
part:

- [a fault handler](docs/06-memory-performance.md) whose report (registers,
  decoded cause, call stack) survives the reset
- [a watchdog](docs/11-watchdog.md) that names the stuck job or task
- [an MPU stack guard](docs/08-freertos.md) for each FreeRTOS task
- [the same drivers with and without FreeRTOS](docs/08-freertos.md), with
  measurements of both

## Features

- Bare-metal C, CMSIS headers only (no HAL)
- Custom startup code and linker script
- UART console with a command interface
- Diagnostics: system info, uptime, memory, faults, event log, performance
- FreeRTOS version built from the same sources (`make RTOS=1`), with a measured comparison
- Python host application for monitoring
- Optional 3.5" ILI9488/ILI9486 TFT shield: live diagnostics on the board itself

The only hardware needed is the Nucleo board and a USB cable. Die temperature
and supply voltage are measured on the chip. Pressure and vibration are
generated in firmware and labelled as simulated.

## Status

| Module | Content | State |
|---|---|---|
| 1 | Startup, linker script, RCC 180 MHz, GPIO, SysTick, debounced button | verified on hardware |
| 2 | Polling USART2 driver, console line editor | verified on hardware (line-editing/overrun tests open) |
| 3 | NVIC, IRQ + DMA serial transport, lock-free ring buffers | verified on hardware |
| 4 | CLI engine: tokenizer, table dispatcher, argument validation, history | verified on hardware |
| 5 | Diagnostic services: system info, uptime, GPIO, timers, event log (RAM + flash), fault capture | verified on hardware |
| 6 | Stack watermark + MPU guard, CPU load, IRQ latency, benchmarks, fault context and call stack | verified on hardware |
| 7 | Telemetry protocol, simulated sensors, Python link library + Tk dashboard | verified on hardware |
| + | TFT dashboard on a 3.5" ILI9488/9486 Arduino shield (both builds) | verified on hardware |
| 8 | FreeRTOS build: tasks, queue, mutex, ISR notifications, per-task MPU stack guard, bare-metal comparison | verified on hardware |
| 1.0 | Command names from the spec (`memory status`, `task list`, `system statistics`), architecture diagram and flowcharts, register reference | verified on hardware |
| 9 | On-chip ADC: measured die temperature and VDDA replace the simulated temperature | verified on hardware |
| 10 | Independent watchdog: all jobs/tasks supervised, the stuck one is named after the reset | verified on hardware |

## Layout

```
firmware/
  app/        main loop, console, command modules (cmd_*.c)
  bsp/        Nucleo-F446RE pin mapping, LED/button/VCP, DMA mapping
  cli/        command engine: tokenizer, dispatcher, argument validation
  comm/       communication layer: ring buffer, serial (poll/irq/dma)
  drivers/    register-level drivers: rcc, gpio, systick, uart, nvic, dma,
              tim, flash, crc, adc, mpu, dwt, iwdg,
              ili948x (TFT)
  services/   sysinfo, event log, health monitor, fault capture,
              memory statistics, performance monitoring
  rtos/       FreeRTOS build: tasks, rtos commands, FreeRTOSConfig.h,
              FreeRTOS-Kernel V11.3.3 (unmodified)
  startup/    vector table + Reset_Handler (C), newlib _sbrk
  cmsis/      CMSIS core + STM32F4 device headers
  STM32F446RETX_FLASH.ld
  .project / .cproject   STM32CubeIDE project (Debug + Release)
  Makefile               same build from the command line / CI
host/         PC monitor: protocol library, Tk dashboard, CSV recorder, tests
tools/        Python test scripts (serial terminal, stress test, diagnostics check)
docs/         module notes, register tables, build guide, test log
```

## Quick start

**Without a toolchain:** download a `.bin` from the
[latest release](https://github.com/sailgadpayle04/stm32-diagnostic-manager/releases/latest)
and write it to address 0x08000000 with STM32CubeProgrammer.

**STM32CubeIDE:** *File > Import > Existing Projects into Workspace*, select
`firmware/` (don't copy it into the workspace), build, then *Debug As > STM32
C/C++ Application*.

**Command line:**

```bash
cd firmware
make && make flash                  # bare-metal superloop
make RTOS=1 && make RTOS=1 flash    # FreeRTOS version
```

Then open the console (115200 8N1):

```bash
python tools/serial_term.py COM5
```

```
STM32 DEVICE MANAGER v0.7.0
Build: Dec  9 2026 22:43:19
Reset cause: software (RCC_CSR flags 0x14000000)
Boot #2, RAM log kept from previous run
SYSCLK 180000000 Hz (PLL), PCLK1 45000000 Hz, PCLK2 90000000 Hz
Console 115200 baud requested, 115089 actual, transport dma
STM32>
```

See [docs/build-and-flash.md](docs/build-and-flash.md) for toolchain setup
and the STM32CubeIDE import steps.

**PC dashboard** (needs only `pyserial`):

```bash
cd host
python -m stm32mon dashboard
```

![dashboard](docs/images/dashboard.png)

Pressure and vibration in the dashboard are **simulated** in firmware (no
sensors are fitted) and labelled as such. Temperature is the chip's own die
temperature and VDDA the supply voltage, both measured with the on-chip ADC
(v1.1). CPU load, stack, timing and error counters are real measurements.
The screenshot predates v1.1.

## Documentation

- [Module 1: hardware initialization](docs/01-hardware-init.md)
- [Module 2: UART polling driver](docs/02-uart-polling.md)
- [Module 3: interrupts, ring buffers and DMA](docs/03-interrupts-dma.md)
- [Module 4: command-line interface](docs/04-cli.md)
- [Module 5: diagnostic services](docs/05-diagnostics.md)
- [Module 6: memory, performance and fault diagnostics](docs/06-memory-performance.md)
- [Module 7: PC monitoring application](docs/07-pc-monitor.md)
- [Module 8: FreeRTOS version and performance comparison](docs/08-freertos.md)
- [TFT dashboard (ILI9488/9486 shield)](docs/09-tft-display.md)
- [Module 9: on-chip measurements (die temperature, VDDA)](docs/10-onchip-sensors.md)
- [Module 10: watchdog supervision](docs/11-watchdog.md)
- [System architecture and flowcharts](docs/architecture.md)
- [Register configuration reference](docs/registers.md)
- [Communication protocol](docs/protocol.md)
- [Test log](docs/test-log.md)
- [Bugs found during development: symptom, cause and fix](docs/test-log.md#issues-found)
  ([GitHub issues](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues?q=is%3Aissue))

## Licence

[MIT](LICENSE). Third-party code keeps its own licence:
[CMSIS core](firmware/cmsis/core/LICENSE.txt) and
[STM32F4 device headers](firmware/cmsis/device/LICENSE.md) (Apache-2.0), and
the [FreeRTOS kernel](firmware/rtos/FreeRTOS-Kernel/LICENSE.md) (MIT).

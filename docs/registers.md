# Register configuration reference

Every peripheral register the firmware writes, with the value used and why.
Values are for the default configuration (180 MHz, console 115200 baud in
IRQ mode, TIM6 at 100 Hz). The module notes explain the reasoning in more
detail; this page is the lookup table.

Reference documents: RM0390 (STM32F446 reference manual), PM0214 (Cortex-M4
programming manual), ES0298 (errata), DS10693 (datasheet).

Live values can be checked on the board with `system clocks`, `timer status`,
`serial status`, `gpio status <port>` and `mem info`.

## Contents

1. [RCC, PWR, FLASH: clock tree](#1-rcc-pwr-flash-clock-tree)
2. [GPIO](#2-gpio)
3. [USART2](#3-usart2)
4. [DMA1 streams 5 and 6](#4-dma1-streams-5-and-6)
5. [NVIC and SCB priorities](#5-nvic-and-scb-priorities)
6. [SysTick](#6-systick)
7. [TIM2 and TIM6](#7-tim2-and-tim6)
8. [Internal flash (event log)](#8-internal-flash-event-log)
9. [CRC](#9-crc)
10. [MPU](#10-mpu)
11. [Fault configuration (SCB)](#11-fault-configuration-scb)
12. [DWT cycle counter and FPU](#12-dwt-cycle-counter-and-fpu)
13. [ADC1](#13-adc1)
14. [IWDG](#14-iwdg)

---

## 1. RCC, PWR, FLASH: clock tree

Source: `drivers/rcc.c`, `rcc_clock_init_180mhz()`. Order matters; the steps
are numbered as in the code.

| Step | Register | Value / bits | Reason |
|---|---|---|---|
| 1 | `RCC_CR.HSION` | 1, wait `HSIRDY` | run from the 16 MHz HSI while reconfiguring |
| 1 | `RCC_CFGR.SW` | 00 (HSI) | the PLL can't be changed while it drives SYSCLK |
| 1 | `RCC_CR.PLLON` | 0, wait `PLLRDY` = 0 | `PLLCFGR` is only writable with the PLL off |
| 2 | `RCC_APB1ENR.PWREN` | 1 | PWR registers need their bus clock |
| 2 | `PWR_CR.VOS` | 11 (scale 1) | needed above 168 MHz |
| 3 | `RCC_PLLCFGR` | M = 8, N = 180, P = 2 (field 00), Q = 8, R = 2, `PLLSRC` = HSI | 16 MHz / 8 = 2 MHz VCO input, x 180 = 360 MHz VCO, / 2 = 180 MHz |
| 3 | `RCC_CR.PLLON` | 1 | start the PLL (lock is waited for in step 7) |
| 4 | `PWR_CR.ODEN`, then `ODSWEN` | 1, wait `ODRDY`, `ODSWRDY` | over-drive mode, required for 180 MHz |
| 5 | `FLASH_ACR` | `LATENCY` = 5 WS, `PRFTEN`, `ICEN`, `DCEN` | 5 wait states at 180 MHz / 3.3 V (RM0390 table 5); ART cache on |
| 6 | `RCC_CFGR` | `HPRE` = /1, `PPRE1` = /4, `PPRE2` = /2 | HCLK 180, PCLK1 45 (max 45), PCLK2 90 (max 90) MHz |
| 7 | `RCC_CFGR.SW` | 10 (PLL), wait `SWS` = 10 | switch SYSCLK to the PLL |

The PLL runs from the HSI, which is factory trimmed to ±1 %. That is good
enough for 115200 baud UART: the receiver tolerates a few percent. The HSE
input (8 MHz from the ST-LINK MCO on the Nucleo) is not used.

Resulting clocks (`system clocks`):

| Clock | Frequency | Used by |
|---|---|---|
| SYSCLK / HCLK | 180 MHz | core, DMA, AHB GPIO, SysTick, DWT |
| PCLK1 | 45 MHz | USART2 |
| APB1 timer clock | 90 MHz | TIM2, TIM6 (APB1 prescaler is not 1, so timers get 2 x PCLK1) |
| PCLK2 | 90 MHz | not used by this project |

Other RCC registers:

| Register | Bits | Where | Purpose |
|---|---|---|---|
| `RCC_AHB1ENR` | `GPIOAEN`, `GPIOBEN`, `GPIOCEN` (one bit per port) | `gpio_enable_port()` | GPIO clocks, enabled on first use |
| `RCC_AHB1ENR` | `DMA1EN` | `board_vcp_init()` | console DMA |
| `RCC_AHB1ENR` | `CRCEN` | `crc32_begin()` | CRC unit for the saved log |
| `RCC_APB1ENR` | `USART2EN`, `TIM2EN`, `TIM6EN` | board / tim drivers | console UART and timers |
| `RCC_APB2ENR` | `ADC1EN` | `adc_init()` | on-chip temperature and VREFINT |
| `RCC_CSR` | read, then `RMVF` = 1 | `rcc_reset_flags_read_and_clear()` | reset cause shown in the banner, then cleared for the next reset |

`gpio_clock_enable()` reads `RCC_AHB1ENR` back after setting the bit.
ES0298 says the peripheral needs two clock cycles after the enable before
its registers respond, and the read-back covers that.

## 2. GPIO

Source: `drivers/gpio.c`, `bsp/board.c`, `drivers/ili948x.c`. Every
configuration function changes only its own pin's field with a
read-modify-write; output levels go through `BSRR` so no read-modify-write
of `ODR` is needed.

| Pin | Function | `MODER` | `OTYPER` | `OSPEEDR` | `PUPDR` | `AFR` |
|---|---|---|---|---|---|---|
| PA5 | LD2 user LED | 01 output | 0 push-pull | 00 low | 00 none | - |
| PC13 | B1 user button (active low) | 00 input | - | - | 00 none (R30 pull-up on the board) | - |
| PA2 | USART2_TX → ST-LINK VCP | 10 AF | 0 push-pull | 01 medium | 00 none | AFRL[2] = 7 |
| PA3 | USART2_RX ← ST-LINK VCP | 10 AF | - | - | 01 pull-up (idle high if the ST-LINK is unpowered) | AFRL[3] = 7 |
| TFT shield pins | 8080 bus, see [09-tft-display.md](09-tft-display.md) | 01 output | 0 push-pull | 10 high | 00 none | - |

The pin order is speed, pull, then `MODER` last. That way the pin only
starts driving once it is fully configured.

`BSRR` writes: bits [15:0] set, bits [31:16] reset. The TFT driver
precomputes one `BSRR` word per port for each data byte (three ports, 256
entries each). A byte then goes out in three stores, with no read-modify-write.

## 3. USART2

Source: `drivers/uart.c` (polling init), `comm/serial.c` (interrupt and DMA modes).

| Register | Value | Meaning |
|---|---|---|
| `CR1` | 0 | `UE` = 0, so the configuration can be changed |
| `CR2` | 0 | 1 stop bit, no clock output |
| `CR3` | 0 | no flow control, no DMA yet |
| `BRR` | 0x187 (391) | 45 000 000 / 115 200 = 390.625, rounded up to 391 (oversampling 16). Actual rate 115 089 baud, error -0.10 % |
| `CR1` | `TE` + `RE`, then `UE` | 8N1, `OVER8` = 0, no parity |

Bits added by each transport mode (`serial mode <poll|irq|dma>`):

| Mode | `CR1` | `CR3` | Interrupts enabled in the NVIC |
|---|---|---|---|
| poll | - | - | none |
| irq | `RXNEIE` (also flags `ORE`), `TXEIE` while the TX ring has data | - | USART2 |
| dma | `IDLEIE` | `DMAR`, `DMAT`, `EIE` | USART2, DMA1_Stream5, DMA1_Stream6 |

Clearing flags: `ORE`, `NF`, `FE`, `PE` and `IDLE` clear when the code
reads `SR` and then `DR`. The F4 has no separate flag-clear register (that is the F0/F3/F7 `ICR`).

If a fault happens with DMA running, the fault handler clears `CR3.DMAT`,
`CR3.DMAR`, `CR1.TXEIE` and `CR1.TCIE`, then prints the report with polled
writes (`services/fault.c`).

## 4. DMA1 streams 5 and 6

USART2 is on DMA1 channel 4: RX on stream 5, TX on stream 6 (RM0390 table 28).

| Register | Stream 5 (RX) | Stream 6 (TX) |
|---|---|---|
| `SxPAR` | `&USART2->DR` | `&USART2->DR` |
| `SxM0AR` | `s_rx_dma_buf` (128 B) | start of the contiguous part of the TX ring |
| `SxNDTR` | 128, reloads automatically | bytes in that chunk, set per transfer |
| `SxFCR` | 0 (direct mode, no FIFO) | 0 |
| `SxCR.CHSEL` | 4 | 4 |
| `SxCR.DIR` | 00 peripheral → memory | 01 memory → peripheral |
| `SxCR.PL` | 10 high | 00 low |
| `SxCR.MINC` | 1 | 1 |
| `SxCR.CIRC` | 1 (never stops) | 0 |
| `SxCR` interrupts | `HTIE`, `TCIE`, `TEIE` | `TCIE`, `TEIE` |
| `SxCR.EN` | set once at mode entry | set per transfer |

The firmware reads new RX data at three events: half transfer, transfer
complete and the USART `IDLE` interrupt. The DMA write position is
`128 - NDTR`. The flag registers (`LISR`/`HISR`, `LIFCR`/`HIFCR`) are
accessed through `dma_get_flags()` / `dma_clear_flags()` with the
per-stream bit offsets {0, 6, 16, 22}.

A stream is disabled by clearing `EN` and then waiting until it reads 0.
The stream finishes the current item first, and `SxCR`, `SxNDTR` and
`SxM0AR` can't be written until `EN` reads 0.

## 5. NVIC and SCB priorities

Source: `drivers/nvic.c`, `drivers/nvic.h`, `rtos/FreeRTOSConfig.h`.

`SCB_AIRCR` = `VECTKEY` 0x05FA | `PRIGROUP` = 3. All 4 implemented priority
bits [7:4] are pre-emption priority, with no sub-priority (16 levels).

| Interrupt | IRQn | Priority (0 = highest) | `NVIC_IPR` byte |
|---|---|---|---|
| USART2 | 38 | 6 | 0x60 |
| DMA1_Stream5 (console RX) | 16 | 6 | 0x60 |
| DMA1_Stream6 (console TX) | 17 | 6 | 0x60 |
| TIM6_DAC | 54 | 8 | 0x80 |
| SysTick | -1 (`SHPR3`) | 15 | 0xF0 |
| PendSV (FreeRTOS build) | -2 (`SHPR3`) | 15 | 0xF0 |
| SVCall (FreeRTOS build) | -5 | 0 (used once, to start the first task) | - |

USART2 and both DMA streams share one priority level, so none of them can
preempt another. The ring-buffer indices they share therefore need no locks
between ISRs.

FreeRTOS build: `configMAX_SYSCALL_INTERRUPT_PRIORITY` = 5 << 4 = 0x50.
`BASEPRI` masks priorities 5 to 15 during kernel critical sections. Every
ISR that calls a `...FromISR` API (USART2, DMA, TIM6) has a priority of 6
or lower urgency, so all of them are masked there. The kernel checks this
with `configASSERT` in `vPortValidateInterruptPriority()`.

Other NVIC registers used: `ISER` / `ICER` (enable/disable), `ICPR`
(clear pending before enabling, so a stale request doesn't fire).
`nvic_system_reset()` writes `AIRCR` = `VECTKEY` | `SYSRESETREQ` and keeps
`PRIGROUP`.

## 6. SysTick

Source: `drivers/systick.c`.

| Register | Value | Meaning |
|---|---|---|
| `CTRL` | 0 | stop while configuring |
| `LOAD` | 179 999 | 180 MHz / 1000 - 1, 1 ms tick |
| `VAL` | 0 | any write clears the counter and `COUNTFLAG` |
| `SHPR3[31:24]` | 0xF0 | lowest priority |
| `CTRL` | `CLKSOURCE` = 1 (HCLK), `TICKINT`, `ENABLE` | |

In the FreeRTOS build the same SysTick drives the kernel tick: the handler
calls `xPortSysTickHandler()` once the scheduler is running.

## 7. TIM2 and TIM6

Source: `drivers/tim.c`. Both timers run from the 90 MHz APB1 timer clock.

**TIM2: 1 MHz free-running time base** (`tim2_us()`; FreeRTOS run-time stats)

| Register | Value | Meaning |
|---|---|---|
| `CR1` | 0 | stop |
| `PSC` | 89 | 90 MHz / 90 = 1 MHz |
| `ARR` | 0xFFFFFFFF | full 32-bit range, wraps after 71.6 minutes |
| `CNT` | 0 | |
| `EGR` | `UG` | load `PSC` now (it is buffered) |
| `SR` | 0 | `UG` set `UIF`; clear it |
| `CR1` | `CEN` | run; no interrupt |

**TIM6: periodic interrupt** (vibration sampling, latency measurement)

f_update = 90 MHz / ((PSC + 1) x (ARR + 1)). `compute_divider()` picks the
smallest PSC that keeps ARR within 16 bits, which gives the finest ARR
resolution.

| Register | Value at 100 Hz | Meaning |
|---|---|---|
| `CR1` | 0 | stop |
| `PSC` | 13 | 900 000 / 65 536 rounds up to 14 |
| `ARR` | 64 284 | 900 000 / 14 - 1, actual rate 100.001 Hz |
| `CNT` | 0 | |
| `EGR` | `UG` | load `PSC` |
| `SR` | 0 | clear the `UIF` set by `UG` |
| `DIER` | `UIE` | update interrupt |
| `CR1` | `ARPE`, `CEN` | buffered `ARR`, run |

In the ISR, `SR` is written with `~UIF`, which clears only `UIF` (rc_w0
bits). The ISR then reads `CNT` to measure interrupt latency: the counter
has been running since the update event, so its value is the latency in
timer ticks (one tick = 155 ns at PSC 13).

## 8. Internal flash (event log)

Source: `drivers/flash.c`, `services/eventlog.c`. Sector 7 (0x08060000,
128 KB) holds the saved event log. The linker script keeps code out of it.

| Step | Register | Value |
|---|---|---|
| Unlock | `FLASH_KEYR` | 0x45670123, then 0xCDEF89AB (only if `CR.LOCK` = 1) |
| Clear old errors | `FLASH_SR` | write 1 to `PGSERR`, `PGPERR`, `PGAERR`, `WRPERR`, `OPERR`, `EOP` |
| Erase | `FLASH_CR` | `PSIZE` = 10 (x32), `SER` = 1, `SNB` = 7, then `STRT`; wait `BSY` = 0 |
| Program | `FLASH_CR` | `PSIZE` = 10, `PG` = 1; one 32-bit store per word; wait `BSY` |
| Lock | `FLASH_CR.LOCK` | 1 |
| After erase/program | `FLASH_ACR` | turn `ICEN`/`DCEN` off, pulse `ICRST`/`DCRST`, then restore the old value. RM0390 3.5.2 says the caches must be reset after flash contents change |

`PSIZE` x32 needs 2.7 to 3.6 V. The Nucleo runs at 3.3 V.

The CPU stalls if it fetches from flash during an erase or program
operation. A `log save` (erase 128 KB plus program) takes about 850 ms, and
during that time code and vector fetches from flash wait, so interrupts are
delayed too.

`perf bench` toggles `FLASH_ACR.ICEN`/`DCEN`/`PRFTEN`, with a cache reset
between runs, to measure the ART accelerator.

## 9. CRC

Source: `drivers/crc.c`. Used to check the event log saved in flash.

| Register | Value | Meaning |
|---|---|---|
| `CRC_CR` | `RESET` | `DR` back to 0xFFFFFFFF |
| `CRC_DR` | data words | CRC-32 (poly 0x04C11DB7), 32-bit input, no reflection, no final XOR |

This is not the zlib CRC-32 (zlib reflects the bits and inverts the
result). The self-test checks it against fixed vectors: one word
0x12345678 gives 0xDF8A8A2B.

## 10. MPU

Source: `drivers/mpu.c`.

| Register | Region 0: main stack guard | Region 1: task stack guard (FreeRTOS build) |
|---|---|---|
| `RNR` | 0 | 1 (via the `RBAR.VALID` + `REGION` fields) |
| `RBAR` | 0x2001F000 (bottom of the main stack) | bottom of the running task's stack, 32-byte aligned |
| `RASR.SIZE` | 7 (2^(7+1) = 256 B) | 4 (32 B) |
| `RASR.AP` | 000 no access | 000 no access |
| `RASR.XN` | 1 | 1 |
| `RASR.S/C/B` | S = 1, C = 1 (normal SRAM) | same |
| `RASR.ENABLE` | 1 | 1, or `RASR` = 0 to disable |
| `MPU_CTRL` | `PRIVDEFENA` = 1, `ENABLE` = 1, `HFNMIENA` = 0 | |

`PRIVDEFENA` keeps the default memory map for everything outside the
regions. `HFNMIENA` = 0 bypasses the MPU in HardFault and NMI, so an
overflow that escalates to HardFault can still push its stack frame. The
code does `DMB` before changing the MPU and `DSB` + `ISB` after it.

In the FreeRTOS build, region 1 moves at every context switch
(`traceTASK_SWITCHED_IN` → `mpu_task_guard_set()`, two register writes).

## 11. Fault configuration (SCB)

Source: `services/fault.c`.

| Register | Bits set | Effect |
|---|---|---|
| `SCB_SHCSR` | `MEMFAULTENA`, `BUSFAULTENA`, `USGFAULTENA` | each fault gets its own handler instead of escalating to HardFault |
| `SCB_CCR` | `DIV_0_TRP` | integer divide by zero traps (UsageFault) instead of returning 0 |

Registers read in the handler and saved in the `.noinit` fault record:
`CFSR` (MMFSR / BFSR / UFSR), `HFSR`, `MMFAR`, `BFAR`, the stacked R0 to R3,
R12, LR, PC and xPSR, `EXC_RETURN`, the stack pointer that holds the frame
(MSP or PSP), and up to 8 return addresses found on the stack. Before
returning, the handler clears `CFSR` and `HFSR` by writing back the value
read (write-1-to-clear).

## 12. DWT cycle counter and FPU

| Register | Value | Source | Purpose |
|---|---|---|---|
| `CoreDebug_DEMCR.TRCENA` | 1 | `drivers/dwt.h` | power the DWT unit |
| `DWT_CYCCNT` | 0 | | 180 MHz cycle counter (wraps after 23.8 s) |
| `DWT_CTRL.CYCCNTENA` | 1 | | start counting |
| `SCB_CPACR` | CP10, CP11 = 11 (full access) | `startup/startup_stm32f446xx.c` | enable the FPU before any float code runs (`-mfloat-abi=hard`) |

`perf` uses `CYCCNT` for command timing, `perf bench` and the CPU-load
idle measurement. The FreeRTOS `rtos bench` command uses it as well.

## 13. ADC1

Source: `drivers/adc.c`. Only the internal channels are used; no pin is
configured as analog. Details and calibration formulas are in
[10-onchip-sensors.md](10-onchip-sensors.md).

| Register | Value | Meaning |
|---|---|---|
| `ADC_CCR.ADCPRE` | 01 (/4) | PCLK2 90 MHz / 4 = 22.5 MHz ADC clock (max 36 MHz) |
| `ADC_CCR.TSVREFE` | 1 | power the temperature sensor (ch 18) and VREFINT (ch 17) |
| `ADC_CCR.VBATE` | 0 | VBAT shares ch 18 and would take priority over the sensor |
| `ADC1_CR1` | 0 | 12-bit, no scan, no interrupts |
| `ADC1_CR2` | `ADON` only | single conversion, software start, right aligned |
| `ADC1_SQR1.L` | 0 | one conversion per start |
| `ADC1_SMPR1` | SMP17 = 7, SMP18 = 7 | 480 cycles = 21.3 µs sampling (sensor needs ≥ 10 µs) |
| `ADC1_SQR3.SQ1` | 17 or 18 | channel for the next conversions |
| `ADC1_CR2.SWSTART` | 1 per sample | start; wait for `SR.EOC`, read `DR` (clears `EOC`) |

After `ADON` the driver waits about 20 µs, which covers the ADC
stabilisation time (3 µs) and the sensor start-up time (10 µs) before the
first sample.

## 14. IWDG

Source: `drivers/iwdg.c`. How it is fed is in [11-watchdog.md](11-watchdog.md).

| Register | Value | Meaning |
|---|---|---|
| `DBGMCU_APB1_FZ` | `DBG_IWDG_STOP` | freeze the counter while a debugger halts the core |
| `IWDG_KR` | 0xCCCC | start; also switches the LSI on. Only a reset stops it |
| `IWDG_KR` | 0x5555 | unlock `PR` and `RLR` |
| `IWDG_PR` | 4 (/64) | 32 kHz LSI / 64 = 500 Hz |
| `IWDG_RLR` | 1999 | 2000 / 500 Hz = 4 s nominal |
| `IWDG_SR` | wait for 0 | `PVU` and `RVU`: new values have reached the LSI clock domain |
| `IWDG_KR` | 0xAAAA | reload |

After a watchdog reset `RCC_CSR.IWDGRSTF` is set; the banner shows it as
the reset cause.

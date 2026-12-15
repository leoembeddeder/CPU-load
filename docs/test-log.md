# Test log

Hardware test results, recorded on the board. Fill in as each module is
verified. Note any bug found and how it was fixed. Those notes are the
most useful part of this file.

Board: Nucleo-F446RE (MB1136 rev __), ST-LINK firmware V2J33M25, target voltage 3.26 V
Toolchain: GNU Tools for STM32 14.3.rel1 (STM32CubeIDE 2.2.0), STM32CubeProgrammer 2.23.0

## Module 1: hardware init

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| | LED blinks after reset | 500 ms toggle | | |
| 2026-12-07 | B1 cycles blink period | 500/250/100 ms | PASS | 9 presses, exactly one step per press, no double events |
| 2026-12-07 | SYSCLK switched to PLL | CFGR.SWS = 10 | PASS | confirmed via `clocks`: source PLL, 180 MHz |
| | FLASH_ACR | 0x0705 | | |

## Module 2: UART polling

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-07 | Banner on reset | visible at 115200 | PASS | COM3, 115089 baud actual |
| 2026-12-07 | Reset cause after programmer reset | software | PASS | flags 0x14000000 (SFT + PIN) |
| | Reset cause (B2 / USB replug) | reset pin / power-on | | |
| 2026-12-07 | `clocks` | 180M / 45M / 90M | PASS | |
| | Line editing (BS, Ctrl-C, overflow) | as documented | | |
| | Overrun with 5 ms loop delay | counter increments | | |

## Module 3: interrupts, ring buffers, DMA

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-07 | `selftest` (ring buffer) | all checks pass | PASS | 58/58 on target |
| 2026-12-07 | Burst 6x60 chars, loopdelay 20, poll | data loss | PASS (lost) | 0/6 lines, 3 ORE events |
| 2026-12-07 | Same burst, irq | 6/6 lines | PASS | 1489 USART IRQs |
| 2026-12-07 | Same burst, dma | 6/6 lines | PASS | 16 USART + 6 DMA-RX + 59 DMA-TX IRQs, RX ring peak 305/512 |
| 2026-12-07 | `txtest 256` irq / dma | ~0 ms blocking | PASS | 0 ms / 0 ms (poll: 22 ms) |
| 2026-12-07 | `txtest 2048` | blocks once ring full | PASS | poll 178, irq 89, dma 95 ms; wire 178 ms |
| 2026-12-07 | Mode switch poll/irq/dma | console keeps working | PASS | |

## Module 4: command-line interface

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-07 | `debug selftest` | all pass | PASS | 100/100 (58 ringbuf + 42 cli) |
| 2026-12-07 | `nosuchcmd` | ERR 1 | PASS | |
| 2026-12-07 | `led` / `led sparkle` | ERR 1 + subcommand list | PASS | |
| 2026-12-07 | `led blink 100 200` / `serial mode` | ERR 2 + usage | PASS | |
| 2026-12-07 | `led blink 10` / `serial mode fast` | ERR 3 | PASS | range / choice messages |
| 2026-12-07 | `debug echo "open` | ERR 5 | PASS | |
| 2026-12-07 | `debug echo "a b" c "q\"t"` | [a b] [c] [q"t] | PASS | |
| 2026-12-07 | `led blink 0x12C`, `LED STATUS` | hex + case-insensitive | PASS | 300 ms |
| 2026-12-07 | Up, up, Enter | re-runs 2nd-last command | PASS | ←/→ swallowed |
| 2026-12-07 | `system reset` | reboot, cause "software" | PASS | |
| 2026-12-07 | Module 3 stress test (regression) | irq/dma 6/6 | PASS | burst now uses `debug echo` |

## Module 5: diagnostic services

All rows run by `tools/diag_check.py COM3` (29/29) unless noted.

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-08 | `system info` | IDs read | PASS | DEV 0x421 rev A, 512 KB, CPUID 0x410FC241 |
| 2026-12-08 | `system uptime` | advances | PASS | matches host clock within 1 % incl. flash saves |
| 2026-12-08 | `gpio read PC13` (released) | 1 | PASS | |
| 2026-12-08 | `gpio write PA2 0` / on an input | ERR 4 | PASS | reserved / not an output |
| 2026-12-08 | PB0 output, write 1/0, read back | 1 / 0 | PASS | |
| 2026-12-08 | `gpio status A` | PA2/PA3 AF7 | PASS | SWD pins AF0 with pulls |
| 2026-12-08 | `timer start 1000` + status | ~1 kHz, low jitter | PASS | PSC 1 / ARR 44999, min = max = 1000 us |
| 2026-12-08 | Overrun in poll mode | `uart_overrun` event | PASS | logged by monitor within 500 ms |
| 2026-12-08 | `system reset` | log kept | PASS | "RAM log kept", stats "kept: yes" |
| 2026-12-08 | `log save` / `log saved` | CRC ok | PASS | erase + program 845 ms |
| 2026-12-08 | Power-cycle | log + boot count cleared | | not yet run (needs USB unplug) |
| 2026-12-08 | `fault test div0` | UsageFault DIVBYZERO | PASS | PC resolves to the division |
| 2026-12-08 | `fault test undef` | UsageFault UNDEFINSTR | PASS | |
| 2026-12-08 | `fault test unaligned` | UsageFault UNALIGNED | PASS | |
| 2026-12-08 | `fault test bus` | BusFault PRECISERR | PASS | BFAR 0x20030000 |
| 2026-12-08 | `fault test null` | UsageFault INVSTATE | PASS | PC 0, LR = caller |
| 2026-12-08 | `fault test hard` | HardFault FORCED | PASS | |
| 2026-12-08 | Fault events + `fault last` | logged, decoded | PASS | 6 faults counted |
| 2026-12-08 | `debug selftest` | all pass | PASS | 121/121 |
| 2026-12-08 | Module 3 stress test (regression) | irq/dma 6/6 | PASS | poll 0/6 (3 ORE), irq 1662 IRQs, dma 22 |

## Module 6: memory, performance, fault diagnostics

All rows run by `tools/diag_check.py COM3` (39/39) unless noted.

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-09 | `mem info` stack watermark | 0 < peak < usable | PASS | peak 876 / 3840 B after full script |
| 2026-12-09 | MPU stack guard | armed | PASS | 256 B at 0x2001F000 |
| 2026-12-09 | `mem read 0x08000000` | vector table | PASS | 20020000 = initial MSP |
| 2026-12-09 | `mem read` guard / peripheral / unaligned | ERR 3 | PASS | |
| 2026-12-09 | CPU load idle, DMA mode | low | PASS | 0.4 – 0.8 %, ~1100 wake-ups/s |
| 2026-12-09 | CPU load, POLL mode | 100 % | PASS | loop never sleeps |
| 2026-12-09 | Burst 6x70 B, irq/dma, loop sleeping | 6/6, no ORE | PASS | manual run |
| 2026-12-09 | TIM6 IRQ latency at 1 kHz | < 2 us | PASS | 177 – 355 ns, handler max 128 cycles |
| 2026-12-09 | `perf bench` | ART off slower | PASS | memcpy 2 KB 12333 vs 32832 cycles; HW CRC 25x software |
| 2026-12-09 | `fault test stack` | MemManage, guard hit | PASS | MSTKERR + DACCVIOL, MMFAR 0x2001F0F8, log intact after reset |
| 2026-12-09 | Module 5 fault tests (regression) | as before | PASS | all 6 plus context line |
| 2026-12-09 | Call stack of `fault test div0` | callers listed | PASS | fault_test, cli_execute, main, Reset_Handler (+1 stale entry) |
| 2026-12-09 | `debug selftest` | all pass | PASS | 129/129 |
| 2026-12-09 | Module 3 stress test (regression) | irq/dma 6/6 | PASS | poll 0/6 (3 ORE), irq 1692 IRQs, dma 22 |

## Module 7: PC monitoring application

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-10 | `sim status` vibration | 50/sqrt(2) = 35.4 mg | PASS | 35-36 mg, 100 samples/s |
| 2026-12-10 | `sim inject vib` | 8x, alarm event | PASS | 283 mg, `sim_vib_high` logged once |
| 2026-12-10 | `telemetry start 500` | $TLM lines, valid checksum | PASS | printed over prompt, prompt restored |
| 2026-12-10 | Host unit tests | all pass | PASS | 19 tests (parser + link with fake board) |
| 2026-12-10 | 270 commands in 6 s during 200 ms telemetry | replies intact | PASS | 32/32 records, 0 bad, 0 gaps |
| 2026-12-10 | `stm32mon cmd` with ERR reply | exit code 1 | PASS | |
| 2026-12-10 | `stm32mon record` 4 s | CSV rows | PASS | 21 rows, 0 bad |
| 2026-12-10 | Dashboard with injected faults | charts, tiles, log refresh | PASS | screenshot in docs/images |
| 2026-12-10 | TIM6 handler max after fix | small | PASS | 4345 -> 606 cycles |
| 2026-12-10 | `debug selftest` | all pass | PASS | 134/134 |
| 2026-12-10 | diag_check + serial stress (regression) | unchanged | PASS | 39/39; irq 1681 IRQs, dma 22 |

## Module 8: FreeRTOS version

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-12 | `make` and `make RTOS=1` | 0 warnings | PASS | kernel builds clean with project flags; CubeIDE build 0 warnings |
| 2026-12-12 | `rtos tasks` | 6 tasks, stacks, CPU % | PASS | IDLE 97-99 % when idle |
| 2026-12-12 | TIM6 ISR -> sensor task queue | no drops | PASS | 3154 samples, 0 dropped, max 1 waiting; 1197 cycles avg |
| 2026-12-12 | `rtos bench` | plausible kernel timing | PASS | notify -> task 706 cycles, round trip 1793 |
| 2026-12-12 | `fault test stack` (console task) | MPU guard catches it | PASS | STACK OVERFLOW (task SP), `task_stack_ovf` "cons" |
| 2026-12-12 | diag_check on FreeRTOS build | 39/39 | PASS | including all fault tests |
| 2026-12-12 | serial stress on FreeRTOS build | same as bare-metal | PASS | poll 0/6, irq 6/6, dma 6/6 |
| 2026-12-12 | `debug selftest` on both builds | all pass | PASS | 134/134 |
| 2026-12-12 | Telemetry 100 ms with 200 ms busy work | on time | PASS (RTOS) | bare-metal 200 ms intervals, FreeRTOS 100 ms |
| 2026-12-12 | Bare-metal regression after shared-code changes | unchanged | PASS | 39/39, stress unchanged, host tests OK |

## TFT dashboard (ILI9488 shield)

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-12 | `lcd init` ID read | 0x9486 or 0x9488 | PASS | `00 00 94 88`: ILI9488 |
| 2026-12-12 | `lcd test` colour bars and markers | correct order and orientation | PASS | checked by eye on the panel |
| 2026-12-12 | Full-screen fill time | | 68.0 -> 23.2 ms | BSRR words hoisted out of the pixel loop |
| 2026-12-12 | Dashboard on FreeRTOS and bare-metal | readable, updating | PASS | checked by eye; 12.8 / 32.2 ms per frame |
| 2026-12-12 | diag_check, both builds | all pass | PASS | 40/40 (new: TFT pin refused) |
| 2026-12-12 | serial stress, both builds | unchanged | PASS | poll 0/6, irq 6/6, dma 6/6 |
| 2026-12-12 | `debug selftest`, host unit tests, CubeIDE build | pass, 0 warnings | PASS | |

## Release 1.0.0: specification commands, documentation

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-13 | `make`, `make RTOS=1`, CubeIDE clean build | 0 warnings | PASS | |
| 2026-12-13 | `memory status`, `system statistics`, `task list`, `help` | spec names work in both builds | PASS | bare-metal `task list` lists the main-loop jobs; FreeRTOS shows the 6 tasks + IDLE |
| 2026-12-13 | diag_check, bare-metal | all pass | 43/44, then PASS | `cpu load busy (poll)` failed once, see issue #9; passed on rerun and after the fix |
| 2026-12-13 | diag_check, FreeRTOS | all pass | PASS | 44/44 |
| 2026-12-13 | `debug selftest`, both builds | all pass | PASS | 141/141 (7 new checks) |
| 2026-12-13 | serial stress, both builds | unchanged | PASS | poll 0/6, irq 6/6, dma 6/6 |
| 2026-12-13 | host unit tests | pass | PASS | 19 tests |
| 2026-12-13 | Mermaid diagrams in architecture.md | render without errors | PASS | all 12 rendered with mermaid 11 |
| 2026-12-13 | register values in registers.md | match the board | PASS | TIM6 PSC 13 / ARR 64284, BRR 391 (115089 baud), clocks from `system clocks` |

## Module 9: on-chip measurements (v1.1.0)

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-14 | `sim status` die temperature, VDDA | plausible, updating | PASS | 32.6–33.4 °C, 3.318–3.321 V |
| 2026-12-14 | Temperature resolution | sub-LSB | 0.32 °C -> ~0.02 °C | first version rounded the 16-sample mean to a whole LSB; now uses the sums |
| 2026-12-14 | `sim inject temp` | alarm + event | PASS | 52.80 °C, `die_temp_high` logged; +12 °C no longer reached the 50 °C alarm, changed to +20 °C |
| 2026-12-14 | `telemetry once` | 17 fields, checksum ok | PASS | `...,3278,101339,35,3319*67`; host test added with this line |
| 2026-12-14 | diag_check, bare-metal and FreeRTOS | all pass | PASS | 45/45 each (new: adc plausible) |
| 2026-12-14 | `debug selftest`, both builds | all pass | PASS | 143/143 |
| 2026-12-14 | FreeRTOS TIM6 -> sensor queue with ADC in the sensor task | no drops | PASS | 2069 samples, 0 dropped, max 1/16 waiting, max latency 257 µs |
| 2026-12-14 | serial stress, both builds | unchanged | PASS | poll 0/6, irq 6/6, dma 6/6 |
| 2026-12-14 | host unit tests | pass | PASS | 20 tests; fw 1.0 records still parse |

## Module 10: watchdog (v1.2.0)

| Date | Test | Expected | Result | Notes |
|---|---|---|---|---|
| 2026-12-15 | diag_check, FreeRTOS, first run | all pass | 51/52 | hanging `sensor` blamed `monitor`, issue #10 |
| 2026-12-15 | FreeRTOS: hang each task, 5 rounds at random moments | right task named | PASS | 30/30 after the fix |
| 2026-12-15 | Bare-metal: hang each stage, 3 rounds | right stage named | PASS | 18/18 |
| 2026-12-15 | Time from command to reset report | about 4 s | PASS | 4.0-4.1 s |
| 2026-12-15 | Heavy legitimate load, both builds | no reset | PASS | loopdelay 1000 for 15 s, txtest 4096, 2x `log save`, `perf bench`, poll mode |
| 2026-12-15 | diag_check, both builds | all pass | PASS | 52/52 (7 new checks) |
| 2026-12-15 | `debug selftest`, both builds | all pass | PASS | 144/144 |
| 2026-12-15 | serial stress, both builds | unchanged | PASS | poll 0/6, irq 6/6, dma 6/6 |
| 2026-12-15 | host unit tests, CubeIDE clean build | pass, 0 warnings | PASS | 20 tests |

## Issues found

| # | Symptom | Root cause | Fix | Commit |
|---|---|---|---|---|
| 10 ([GitHub](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues/7)) | Watchdog report named `monitor` although `sensor` hung (FreeRTOS) | The stuck job was derived from the check-ins since the last reload; a task that checks in right after a reload and then hangs counts as healthy | Store the time of each check-in and compare them after the reset | Module 10 |
| 9 | `diag_check` "cpu load busy (poll)" failed once (no reply parsed) | In poll mode the UART is read once per loop pass; a TFT chart frame (up to 32 ms) is longer than the script's 10 ms character gap, so a command byte was overrun. Expected behaviour of polled RX | The check retries the command up to 3 times in poll mode | 1.0.0 |
| 8 ([GitHub](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues/6)) | `diag_check` GPIO tests failed once the TFT was fitted | The test toggled and floated PB0, which is the shield's LCD_CS | Reserve all 13 TFT pins in `gpio`; test on PC8 instead | TFT |
| 7 ([GitHub](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues/5)) | Fault event / console line showed PC 0xA5A5A5A5 after a task stack overflow | Stale RAM (FreeRTOS stack fill) stored as registers when the frame was not stacked; same bug logged 0 by chance on bare-metal | Zero the registers whenever FRAME_LOST is set | Module 8 |
| 6 ([GitHub](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues/4)) | `rtos` commands: "unknown command" | 13th command table; `CLI_MAX_TABLES` was 12 and `cli_register()` fails silently | Raised to 16 | Module 8 |
| 5 ([GitHub](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues/3)) | TIM6 handler max rose from 128 to 4345 cycles after a few minutes | `sinf(2*pi*10*t)` with t = seconds since boot: large arguments need costly range reduction | Take t modulo the signal period (606 cycles) | Module 7 |
| 4 ([GitHub](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues/2)) | Stack overflow report printed garbage registers ("PC 0x5FA97515", "IRQ 492") | On MSTKERR the core never wrote the exception frame; the words at SP were old RAM | Check CFSR MSTKERR/STKERR: mark the frame as lost and print "not available" instead of registers | Module 6 |
| 3 ([GitHub](https://github.com/sailgadpayle04/stm32-diagnostic-manager/issues/1)) | `log save` reported 2 ms, and uptime fell ~0.85 s behind per save. The command echo was split around the save | Sector erase stalls all flash reads (~845 ms), including the SysTick handler and the serial interrupts | Measure the real time with TIM2 and add the missed ms back (`systick_add_ms`); `serial_flush()` before erasing | Module 5 |
| 2 | Stress test showed 0/6 lines in every mode after the CLI change | Burst lines were no longer echoed (unknown command, ERR 1) | Burst now sends `debug echo <line>` and checks for `[line]` | Module 4 |
| 1 | Stress script got no stats back in poll mode | Not a firmware bug: with loopdelay 20 in poll mode the firmware reads 1 byte per pass, so the script's follow-up commands were themselves overrun | Script now sends Ctrl-C and types recovery commands slowly | Module 3 |

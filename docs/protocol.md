# Communication protocol

The board and the PC use one text protocol over the ST-LINK virtual COM
port. A person can use it from any serial terminal, and a program can parse
it reliably. This document is the reference for both. The PC side is
implemented in `host/stm32mon/protocol.py` and `link.py`.

## 1. Physical layer

| Item | Value |
|---|---|
| Port | USART2 (PA2 TX / PA3 RX) → ST-LINK V2-1 → USB CDC (e.g. COM3) |
| Format | 115200 baud, 8N1, no flow control (actual 115089 baud, −0.09 %) |
| Character set | 7-bit ASCII |
| Line end, PC → board | CR, LF or CR LF (CR LF counts as one) |
| Line end, board → PC | CR LF |

## 2. Console (PC → board)

- **Echo:** every printable character is echoed as it is received. On Enter
  the board sends CR LF, runs the command, prints the reply and then the
  prompt `STM32> ` (with no line end after it).
- **Line length:** at most 80 characters. Further characters are answered
  with BEL (0x07) and dropped.
- **Editing:**

  | Key | Effect |
  |---|---|
  | Backspace / DEL | delete the last character |
  | Ctrl-C (0x03) | discard the line, prints `^C` |
  | ↑ / ↓ (`ESC [ A/B`) | step through the last 8 lines |

  Other escape sequences (←/→) are swallowed.
- **Syntax:** words are separated by spaces. Double quotes group words and
  accept `\"` and `\\` inside. Numbers may be decimal or `0x` hex. Command
  words are not case-sensitive.
- **Matching:** the longest registered command name that matches the
  leading words wins, so `serial mode dma` runs `serial mode` with the
  argument `dma`.

## 3. Replies (board → PC)

A reply is free text that ends with the prompt. Failures are always a
single line:

```
ERR <code>: <message>
```

| Code | Meaning | Example |
|---|---|---|
| 1 | unknown command or subcommand | `ERR 1: unknown command 'foo'` |
| 2 | wrong number of arguments | `ERR 2: usage: serial mode <poll\|irq\|dma>` |
| 3 | argument invalid or out of range | `ERR 3: period_ms must be 50..5000, got 1` |
| 4 | understood but failed | `ERR 4: PA2 is reserved (console USART2 TX)` |
| 5 | line could not be parsed (quote, too long) | `ERR 5: unterminated quote` |

**Finding the end of a reply** (`extract_response()` in the host code):

1. Send `<command>\r`.
2. Wait for the echo `<command>\r\n` in the received text.
3. The reply is everything after the echo, up to the next `STM32> ` that
   starts a line.

## 4. Telemetry stream

`telemetry start [period_ms]` makes the board send one status record every
100–60000 ms (default 1000) until `telemetry stop`. `telemetry once` prints
a single record as an ordinary reply.

```
$TLM,<ver>,<f1>,<f2>,...,<fN>*<CS>\r\n
```

- **CS:** the XOR of all bytes between `$` and `*` (both excluded), as two
  upper-case hex digits. This is the same rule as NMEA-0183.
- **Fields:** decimal integers. Only the temperature can be negative.

Example captured from the board:

```
$TLM,1,0,3900,54,832,75708,16,367,0,2,0,0,0,389,3278,101339,35,3319*67
```

### Version 1 fields

| # | Name | Unit | Source |
|---|---|---|---|
| 1 | seq | – | increments per streamed record; gaps mean lost records |
| 2 | uptime_ms | ms | SysTick (low 32 bits) |
| 3 | cpu_load_pm | ‰ | measured: 1 − WFI sleep time / window |
| 4 | stack_peak | bytes | stack watermark |
| 5 | loop_max_us | µs | longest main loop pass since `perf reset` |
| 6 | rx_bytes | bytes | serial driver |
| 7 | tx_bytes | bytes | serial driver |
| 8 | uart_errors | count | overrun + framing + noise + parity + RX dropped + DMA errors |
| 9 | log_total | count | events since the log was cleared |
| 10 | log_warn | count | WARN events |
| 11 | log_error | count | ERR events |
| 12 | tim6_late | count | TIM6 intervals over 1.5× nominal |
| 13 | tim6_ticks | count | TIM6 interrupts since start or reset |
| 14 | temp_cc | 0.01 °C | **measured** die temperature (ADC1 ch 18) since firmware 1.1; simulated in 1.0 and earlier |
| 15 | sim_pressure_pa | Pa | **simulated** |
| 16 | sim_vib_mg | mg RMS | **simulated** (synthetic signal, really sampled at the TIM6 rate) |
| 17 | vdda_mv | mV | **measured** supply voltage from VREFINT (firmware 1.1+) |

Fields 1–14 and 17 are measurements. Fields 15–16 come from
`services/simsensor.c`, because the board has no pressure or vibration
sensor. Every UI that shows them labels them as simulated. The host parser
treats field 17 as optional, so firmware 1.0 records still parse.

**Versioning:** new fields are only ever added at the end, and a parser
ignores extra trailing fields. If the meaning of an existing field changes,
`<ver>` goes up, and a parser that doesn't know the new version rejects the
record.

### How records and command replies share the port

Records are produced by the main loop, never from an interrupt, so they
can't split a command reply. A record is only sent while the console input
line is empty, so it can't land in the middle of an echo the user is
typing. Records that come out while the prompt is showing are written as:

```
STM32> \r$TLM,...*CS\r\nSTM32> 
```

The leading CR moves the cursor back over the prompt, and the prompt is
printed again afterwards. A person at a terminal still sees a clean
prompt.

The host separates the two on that basis:
- **Streamed record:** a line containing `\r$TLM,`. It goes to the
  telemetry handler and is removed from the console text.
- **Reply to `telemetry once`:** a line starting with `$TLM,`. It counts as
  telemetry and also stays in the reply.

Measured on the board: 270 commands sent back-to-back over 6 s while
records streamed every 200 ms. Every reply was correct, and all 32 records
arrived with no checksum errors and no sequence gaps.

## 5. Command reference

Output of `help`, shortened (firmware 1.2.0):

```
help [command]                 list commands, or the ones starting with [command]
led on | off | toggle | status
led blink [period_ms]          blink LD2, toggle every 50..5000 ms
button                         show B1 state
system info | uptime | clocks | version | reset
serial status | reset
serial mode <poll|irq|dma>     switch serial transport
debug loopdelay [ms]           add a delay to every main loop pass (0..1000)
debug txtest <bytes>           measure how long sending blocks the CPU
debug selftest                 run on-target unit tests
debug echo [args...]           print the arguments as tokenised
gpio read <pin>                read a pin, e.g. gpio read PC13
gpio write <pin> <0|1>         drive an output pin
gpio mode <pin> <input|output|analog> [none|up|down]
gpio status <port>             configuration of all pins, A..H
timer status | stop | reset
timer start [hz]               start TIM6 interrupt (1..10000 Hz)
log read [count]               show the newest events (default 16)
log stats | clear | save | saved
fault last | clear
fault test <div0|undef|unaligned|bus|null|hard|stack>
mem info
mem read <addr> [words]        hex dump of flash/SRAM (1..64 words)
perf status | reset | bench
telemetry start [period_ms] | stop | once | status
sim status
sim inject <temp|vib>          inject a simulated fault
lcd status | dash | init | test
lcd rot <0-3>                  rotation (0/2 landscape, 1/3 portrait)
lcd invert <0|1>               colour inversion off/on
watchdog status
watchdog test <job>            hang one job on purpose (resets the board)
rtos tasks | stats | reset | bench        (FreeRTOS build only)
```

Command names from the project specification are accepted as well:

| Specification name | Same as | Notes |
|---|---|---|
| `memory status` | `mem info` | |
| `system statistics` | `perf status` | |
| `task list` | `rtos tasks` | the bare-metal build lists the main-loop jobs instead |

`help`, `system info`, `system uptime`, `gpio read`, `gpio write`,
`timer status`, `log read` and `system reset` already use the
specification's names.

The output formats of `log read` and the fault report are described in
[05-diagnostics.md](05-diagnostics.md) and
[06-memory-performance.md](06-memory-performance.md).
`parse_log_table()` in the host code reads the `log read` table.

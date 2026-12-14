# Module 7: PC monitoring application

Goal: a PC application that talks to the board over the same serial port
as the console. It sends commands, shows the replies, streams live status
into a dashboard, and displays the event log and statistics.

Files:
- firmware: `app/telemetry.c`, `app/cmd_monitor.c`, `services/simsensor.c`
- host: `host/stm32mon/` (`protocol.py`, `link.py`, `dashboard.py`,
  `__main__.py`), `host/tests/`
- protocol reference: [protocol.md](protocol.md)

![dashboard](images/dashboard.png)

*The dashboard during a simulated vibration fault. The event log tab
refreshed itself when the board logged `sim_vib_high`.*

## 1. Firmware side

### Simulated sensor data

> Since v1.1 the temperature is the **measured** die temperature, not the
> sine model below, and the alarm is at 50 °C. See
> [10-onchip-sensors.md](10-onchip-sensors.md). Pressure and vibration are
> still simulated as described here.

The board has no sensors, so `services/simsensor.c` generates three
signals. They are labelled simulated everywhere they appear: the command
output, the telemetry field names, and the dashboard charts.

| Signal | Model | Where it is computed |
|---|---|---|
| temperature | 25 °C + 3 °C · sin(2πt / 120 s) + noise | main loop, every 100 ms |
| pressure | 101325 Pa + 150 Pa · sin(2πt / 300 s) + noise | main loop, every 100 ms |
| vibration | 50 mg · sin(2π · 10 Hz · t) + noise | **TIM6 interrupt**, 100 samples/s |

The vibration path is real processing on a synthetic input. The ISR
samples the signal and adds up the squares, and the main loop takes the
RMS over each 1 s window. The result, 35–36 mg, matches theory:
50 / √2 = 35.4.

`sim inject vib` multiplies the amplitude by 8 for 5 s, which measured
283 mg (theory 282.8). `sim inject temp` adds 12 °C for 10 s. Crossing
200 mg or 35 °C logs `sim_vib_high` / `sim_temp_high` once, and the alarm
re-arms when the value drops back.

**Issue #5, found through the dashboard:** with the sine evaluated as
`sinf(2π · 10 · t)`, where t is seconds since boot, the TIM6 handler's
maximum time grew from 128 to **4345 cycles** after 4 minutes. A large
argument forces `sinf` into an expensive range reduction. Taking t modulo
the 100 ms period keeps the argument within one turn, and the measured
maximum is now **606 cycles**. The slow signals got the same fix.

The maths functions need `libm` (`-lm`), which is now in both the Makefile
and the CubeIDE linker settings.

### Telemetry

`telemetry start [ms]` streams `$TLM` records. The format, fields,
checksum and the way records and command replies share one port are
described in [protocol.md](protocol.md).

Design points:
- **Sent from the main loop only**, and only while the console input line
  is empty. A record can never split a command reply or a half-typed line.
- **NMEA-style XOR checksum and a sequence number:** the PC can detect both
  corrupted and lost records.
- **Fixed field order and a version number:** a record costs about 70
  bytes. At 200 ms that is 350 B/s, 3 % of the link's capacity.

## 2. Host application

Pure Python 3.10+ with **pyserial** as the only dependency. The charts are
drawn on a Tk canvas, so there's no need for matplotlib.

```
host/stm32mon/
  protocol.py    parse $TLM, ERR lines, log tables, find the reply in a stream
  link.py        Link: one serial port, reader thread, command() + telemetry callback
  dashboard.py   Tkinter window
  __main__.py    command line: dashboard | cmd | record | ports
host/tests/      unittest: parser + link against a fake board
```

### Link

A reader thread splits the incoming bytes into lines:
- A line containing `\r$TLM,` is a streamed record. It is parsed,
  checksum-verified and passed to `on_telemetry`. Bad ones are counted.
- Everything else goes into the console text.

`command(line)` sends the line and waits until `extract_response()` finds
the echo, the reply and the next prompt in that text. A lock serialises
commands, so the dashboard's worker threads can use one `Link` safely.

### Dashboard

```
python -m stm32mon dashboard            # finds the ST-LINK port itself
```

- **Status tiles:** uptime, CPU load, stack peak, longest loop pass, UART
  errors, log warnings/errors and TIM6 late ticks. All of these are
  measured on the board.
- **Charts:** CPU load (measured) and temperature, pressure and vibration
  (marked **[SIMULATED]**), with dashed alarm lines.
- **Console tab:** type any command or use the quick buttons (info, perf,
  mem, inject vib/temp). Error replies are shown in red.
- **Event log tab:** a table of `log read 64`, newest first, coloured by
  level. It refreshes on its own whenever `log_total` in the telemetry
  changes. It also has buttons to save the log to flash and to clear it.
- **System tab:** the output of `system info`, `mem info`, `perf status`,
  `serial status`, `timer status` and `telemetry status`.
- **Status bar:** records received, bad records, lost records (from
  sequence gaps), and the age of the last record. It turns orange if
  records stop arriving.

All serial I/O runs on worker threads. Results reach the Tk thread through
a queue polled every 100 ms, because Tk widgets may only be touched from
the thread that created them.

### Command line

```
python -m stm32mon ports
python -m stm32mon cmd "system info" "mem info"      # exit code 1 if any reply is ERR
python -m stm32mon record --out tlm.csv --period 200 --seconds 60
```

`record` writes one CSV row per record, with the PC's timestamp and all 16
fields, ready for a spreadsheet or pandas.

## 3. Testing

| Test | Result |
|---|---|
| `python -m unittest` in `host/` | 19 tests pass: checksum, versions, negative values, split reads, corrupt records, timeouts, a record arriving before the echo |
| 270 commands in 6 s with records every 200 ms (real board) | every reply correct, 32/32 records, 0 bad, 0 gaps |
| `stm32mon cmd` with an ERR reply | exit code 1 |
| `stm32mon record` 4 s at 200 ms | 21 rows, 0 bad |
| Dashboard: injected vibration and temperature faults | charts, tiles and auto-refreshed event log as in the screenshot |
| Firmware `debug selftest` | 134/134, including the `telemetry once` checksum recomputed on the board |
| `tools/diag_check.py` regression | 39/39 |

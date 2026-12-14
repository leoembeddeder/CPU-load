# Module 9: on-chip measurements (die temperature and VDDA)

Up to v1.0 the temperature on every display was a simulated sine wave. The
STM32F446 has two analog sources inside the chip that need no extra
hardware:

- **channel 18**: the temperature sensor, which measures the die
  temperature;
- **channel 17**: VREFINT, an internal 1.21 V reference. Measuring it gives
  the real supply voltage VDDA.

Since v1.1 the temperature is a measurement and VDDA is reported as well.
Pressure and vibration are still simulated; the board has no way to measure
them.

| Value | v1.0 | v1.1 |
|---|---|---|
| temperature | simulated, 25 °C ± 3 °C sine | **measured** die temperature |
| supply voltage | – | **measured** VDDA |
| pressure | simulated | simulated |
| vibration | simulated input, real RMS processing | unchanged |

## 1. Driver (`drivers/adc.c`)

Register settings are listed in [registers.md](registers.md#13-adc1).
In short:

- ADC clock is PCLK2 90 MHz / 4 = 22.5 MHz (the maximum is 36 MHz).
- `ADC_CCR.TSVREFE` = 1 powers the sensor and VREFINT. `VBATE` must stay 0,
  because VBAT shares channel 18 and would take priority.
- Sampling time is 480 cycles = 21.3 µs. The datasheet needs at least
  10 µs for the temperature sensor.
- Conversions are single, started in software and polled. A measurement
  takes 16 samples of each channel: 32 × (480 + 12) cycles / 22.5 MHz
  ≈ 0.7 ms (calculated, not measured), every 500 ms.

### Calibration

ST measures each chip at the factory and stores the results in system
memory (DS10693, "Temperature sensor calibration values" and "Internal
reference voltage calibration values"):

| Name | Address | Measured at |
|---|---|---|
| VREFINT_CAL | 0x1FFF7A2A | 30 °C, VDDA = 3.3 V |
| TS_CAL1 | 0x1FFF7A2C | 30 °C, VDDA = 3.3 V |
| TS_CAL2 | 0x1FFF7A2E | 110 °C, VDDA = 3.3 V |

```
VDDA      = 3.3 V × VREFINT_CAL / VREFINT_raw
TS_at3V3  = TS_raw × VREFINT_CAL / VREFINT_raw        (reading scaled to 3.3 V)
T         = 30 °C + (TS_at3V3 − TS_CAL1) × 80 °C / (TS_CAL2 − TS_CAL1)
```

Using the calibration values matters: the datasheet's typical slope and
offset (2.5 mV/°C, 0.76 V at 25 °C) vary by several degrees from chip to
chip.

### Resolution

One LSB of the temperature reading is about 0.3 °C on this chip. The first
version averaged 16 samples and then rounded the mean to a whole LSB, so
the value jumped in 0.32 °C steps (32.56, 32.88, 33.20). The driver now
keeps the sums and computes the ratio with 4 extra fraction bits. The
reading now moves in about 0.02 °C steps, with roughly ±0.1 °C of real
noise.

## 2. Integration

`services/simsensor.c` still owns all sensor values, alarms and the
`sim inject` faults, so nothing that reads them had to change structure:

- `sim_init()` calls `adc_init()` and takes a first measurement.
- `sim_poll()` measures every 500 ms. In the bare-metal build that is the
  main loop; in the FreeRTOS build it is the sensor task, which is the only
  code that touches the ADC.
- `sim inject temp` now adds **+20 °C** to the measured value for 10 s. The
  old +12 °C would not reach the new alarm level from a normal die
  temperature. While it is active, `sim status` shows "(+20 C injected)".
- The alarm is at **50 °C die temperature** (was 35 °C simulated), about
  17 °C above the idle reading on this board. The event is now called
  `die_temp_high`, source `adc`.

Where the values appear:

| Place | Change |
|---|---|
| `sim status` | "MEASURED on chip" section with temperature and VDDA, then the simulated values |
| Telemetry `$TLM` | field 14 is now the measured temperature; new field 17 `vdda_mv` ([protocol.md](protocol.md#version-1-fields)) |
| TFT | "DIE TEMP" tile no longer has the SIM badge and shows VDDA on its second line; chart is titled [MEASURED] with a 20–60 °C range and a 50 °C alarm line |
| PC dashboard | "Die temperature (measured)" chart with a 50 °C line; new "Supply VDDA" tile, amber outside 3.0–3.6 V |

The PC parser accepts records with and without field 17, so it still reads
firmware 1.0.

### FreeRTOS timing

The measurement runs in the sensor task (priority 4) and keeps the ADC busy
for about 0.7 ms. A TIM6 sample that arrives during it waits in the queue.
Measured after the change: 2069 samples, **0 dropped**, at most 1 of 16
queue slots in use, and a worst-case ISR → task latency of 257 µs. The
queue can absorb 160 ms.

## 3. Measured values (Nucleo-F446RE on USB, indoor room)

| | Value |
|---|---|
| Die temperature at idle, 180 MHz | 32.6–33.4 °C |
| Short-term noise (12 readings, 6 s) | 32.64–32.86 °C |
| VDDA | 3.318–3.321 V (the Nucleo's 3.3 V regulator) |
| `sim inject temp` | 52.80 °C, alarm and `die_temp_high` event logged |

The room temperature was not measured. The sensor measures the die, which
is warmer than the air around it. Its absolute accuracy with
the factory calibration is a few degrees, so it is useful for trends and
over-temperature alarms, not as a room thermometer.

## 4. Testing

- `debug selftest`: new check that VDDA is 2.7–3.6 V and the die
  temperature 0–85 °C. It reads the cached values, not the ADC, because the
  ADC belongs to the sensor task in the FreeRTOS build.
- `diag_check`: new check "adc die temp + vdda plausible" (10–85 °C,
  3.0–3.6 V).
- Host unit test with a telemetry line captured from v1.1, and the old v1.0
  line still parses (`vdda_mv` is `None`).

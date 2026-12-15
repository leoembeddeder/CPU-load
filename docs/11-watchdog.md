# Module 10: watchdog supervision

The fault handlers (module 5) catch illegal operations. They do not catch
firmware that is still running but stuck, such as an endless loop or a
deadlock. Since v1.2 the independent watchdog (IWDG) resets the board in
that case, and the next boot reports which job had stopped.

## 1. Supervision

Reloading the watchdog from one place, such as a timer interrupt, only
proves that this place still runs. Here six jobs check in:

| Job | Bare-metal | FreeRTOS |
|---|---|---|
| sensor | `sim_poll` stage | sensor task (priority 4) |
| monitor | `monitor_poll` stage | monitor task (3) |
| io | button and LED stage | io task (2) |
| console | line editor and commands | console task (1) |
| telemetry | telemetry stage | telemetry task (1) |
| display | TFT stage | display task (1) |

`watchdog_checkin(job)` sets the job's bit. The IWDG is reloaded only when
all six bits are set, then the bits are cleared. One stuck job is enough to
stop the reloads.

```mermaid
flowchart TD
    A["job finished a pass:<br/>watchdog_checkin(job)"] --> B["store time, set the job's bit"]
    B --> C{"all 6 bits set?"}
    C -->|no| D["return"]
    C -->|yes| E["clear bits, reload IWDG (4 s)"]
    F["a job hangs"] --> G["its bit stays 0, no reload"]
    G --> H["IWDG resets the chip"]
    H --> I["next boot: compare the check-in times<br/>kept in .noinit RAM"]
    I --> J["banner line + 'watchdog' event<br/>with the stopped jobs"]
```

### Timeout

4 s nominal. The IWDG runs from the LSI oscillator, which is specified as
17 to 47 kHz (32 kHz typical), so the real timeout is between 2.7 and 7.5 s.
On this board the reset and report arrive 4.0 to 4.1 s after the command.
The longest legitimate block is the flash sector erase of `log save`, about
0.85 s here and 2 s at most according to the datasheet.

The counter is frozen while a debugger halts the core
(`DBGMCU_APB1_FZ.DBG_IWDG_STOP`), so breakpoints don't cause resets.

## 2. Finding the stuck job

Each check-in stores its time in `.noinit` RAM, which survives the reset.
At the next boot, a job is listed as stopped when its last check-in is more
than 1.5 s older than the newest one. If all jobs stopped together:

- bare-metal: the loop stages run in a fixed order, so the first stage
  without a bit is the one that hung;
- FreeRTOS: the top-priority task is named. Interrupts left disabled look
  the same, so that report is not proof against the sensor task.

A stuck job also stops others: the later loop stages, or the tasks with a
lower priority. The list is in that order, so the first name is the
suspect:

```
Reset cause: independent watchdog (RCC_CSR flags 0x24000000)
...
Watchdog reset: no check-in from io console telemetry display (suspect: io)
```

**Issue #10, found by the hang test:** the first version derived the stuck
job from the bits alone. In the FreeRTOS build, a task that checks in right
after a reload and then hangs has its bit set, while a slower healthy task
does not. Hanging `sensor` was sometimes reported as `monitor`. The stored
times fixed it: 30 of 30 hangs at random moments were then named correctly.

## 3. Commands

| Command | |
|---|---|
| `watchdog status` | timeout, supervised jobs, number of watchdog resets since power-on, last report |
| `watchdog test <job>` | hang that job on purpose; the board resets |

The event is `watchdog` (source `system`, level ERR). Its value has one bit
per stopped job, bit 0 = sensor.

## 4. Limits

- Supervision starts just before the main loop or the scheduler. A hang
  during initialisation is not covered.
- The check-in proves that a job runs, not that its results are right.
- `watchdog test` makes the job spin. A task that blocks forever instead
  (deadlock) also stops checking in, but that case was not tested.
- The debugger freeze was not tested.

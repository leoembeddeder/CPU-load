# Module 8: FreeRTOS version

Goal: run the same system on FreeRTOS. That means tasks with priorities,
queues, a mutex, and interrupt-driven communication with the kernel. Then
measure what the RTOS costs and what it gains compared with the bare-metal
superloop.

Both versions are built from the same drivers, services and commands. Only
the top level differs:

| | bare-metal | FreeRTOS |
|---|---|---|
| entry point | `app/main.c` (superloop) | `rtos/main_rtos.c` (tasks) |
| build | `make` → `build/stm32-diag.elf` | `make RTOS=1` → `build-rtos/stm32-diag-rtos.elf` |
| STM32CubeIDE | Debug / Release configurations | Makefile only (`rtos/` is not a CubeIDE source folder) |
| version string | `v0.8.0 (bare-metal)` | `v0.8.0 (FreeRTOS V11.3.3)` |

The kernel is FreeRTOS-Kernel **V11.3.3** (MIT licence), copied unchanged
into `rtos/FreeRTOS-Kernel/`; see [rtos/README.md](../firmware/rtos/README.md).
It builds with no warnings under the project's strict flags.

## 1. Tasks

| Task | Prio | Wakes on | Work | Stack (measured peak) |
|---|---|---|---|---|
| sensor | 4 | queue from the TIM6 ISR, 100 Hz | vibration RMS, slow signals, alarms | 640 B (280) |
| monitor | 3 | every 100 ms (`vTaskDelayUntil`) | CPU-load window, health checks every 500 ms | 640 B (252) |
| io | 2 | every 10 ms | button debounce, LED blink | 2048 B (not measured¹) |
| console | 1 | notification from the UART RX ISR | line editing, CLI commands | 2560 B (1172) |
| telemetry | 1 | every 10 ms | `$TLM` record when due | 2048 B (932) |
| display | 1 | every 50 ms | TFT dashboard, draws every 500 ms (added later) | 2048 B (804) |
| IDLE | 0 | nothing else ready | `WFI`, sleep time for the CPU load | 640 B (64) |

¹ The io task prints through the same `printf` path as telemetry only after
a button press, which the automated tests can't do. It gets the same size
as telemetry.

**Priorities:**
- The work with a deadline gets the higher priorities: 100 Hz samples, then
  health monitoring, then the 10 ms button/LED work.
- The console is low priority on purpose. A slow command (`perf bench`,
  `log save`) must never delay sampling or monitoring.
- Telemetry shares priority 1 with the console. Time slicing gives it the
  CPU every tick even while a command is busy.

**Stack sizes:** about twice the deepest use seen in `rtos tasks` after the
full regression (`diag_check.py`, `serial_stress.py`, `rtos bench`,
telemetry streaming).

**Heap:** heap_4, 16 KB. After start-up 6.8 KB is left. `rtos bench`
briefly creates a task, a queue and a mutex and frees them again.

## 2. Communication

```
TIM6 ISR (prio 8) ──xQueueSendFromISR──▶ [16 x {sample, DWT stamp}] ──▶ sensor task
USART2 / DMA RX ISR (prio 6) ──vTaskNotifyGiveFromISR──▶ console task
console / telemetry / io tasks ──console mutex──▶ line editor + UART TX ring
serial_write() with a full TX ring ──vTaskDelay(1)──▶ other tasks run while it drains
```

- **Queue (TIM6 → sensor task).** The ISR generates the simulated
  vibration sample, stamps it with the DWT cycle counter and queues it.
  The sensor task computes the RMS. Each sample carries its timestamp, so
  the ISR-to-task latency is measured continuously, not only in a
  benchmark.
- **Task notification (UART RX → console).** The console task blocks until
  the RX interrupt says bytes arrived. The superloop instead polled the
  ring every pass. The serial driver calls a weak `serial_rx_hook()` once
  per interrupt that delivered bytes; the bare-metal build leaves it empty.
- **Mutex (console output).** The line editor and the TX ring are used by
  three tasks. The console task holds the mutex while it echoes input and
  runs a command. Telemetry and the io task take it to print. Being a
  FreeRTOS mutex, it also gives priority inheritance: if the io task (2)
  waits for the console task (1), the console task runs at 2 until it lets
  go. `rtos tasks` shows an inherited priority as `1>2`.
- **TX back-pressure.** When the TX ring is full, `serial_write()` used to
  spin. Under FreeRTOS it now sleeps for 1 ms through `serial_tx_wait_hook()`.
  During the regression run this happened 146 times without a single
  spin.

**Interrupt priorities:**
- `configMAX_SYSCALL_INTERRUPT_PRIORITY` is 5.
- The UART/DMA (6) and TIM6 (8) interrupts sit below it, so they may call
  `...FromISR` functions.
- Kernel critical sections mask them through BASEPRI.
- `configASSERT` checks this at run time (`vPortValidateInterruptPriority`).

## 3. Integration details

**One SysTick for both.**
- `drivers/systick.c` keeps its millisecond counter. Every interrupt calls
  `systick_tick_hook()`, which runs `xPortSysTickHandler()` once the
  scheduler has started.
- Flash erases stall the CPU, so `log save` adds the missed milliseconds
  back (issue #3). Under FreeRTOS that also calls `xTaskCatchUpTicks()`, so
  the kernel tick count stays in step.

**No console output between creating the first kernel object and starting
the scheduler.**
- From `xQueueCreate` until `vTaskStartScheduler`, FreeRTOS keeps BASEPRI
  raised.
- That masks the UART interrupt that drains the TX ring.
- So the banner, the fault report and the first prompt are printed and
  flushed before anything is created.

**CPU load.**
- The idle hook calls the same `perf_idle()` as the superloop: `WFI` with
  the sleep time measured by TIM2.
- The monitor task closes each 1 s window.
- Per-task CPU time comes from FreeRTOS run-time statistics, using TIM2
  extended to 64 bits.

**Per-task MPU stack guard.**
- The main stack already had a 256-byte no-access MPU region (Module 6).
  Task stacks are on the heap, so they need their own guard.
- At every context switch, `traceTASK_SWITCHED_IN()` moves a second MPU
  region (32 bytes, no access) to the bottom of the incoming task's stack.
  That costs two register writes.
- An overflow now faults on its first write into the guard.
- `fault_task_guard_hit()` recognises the fault, sets the STACK OVERFLOW
  flag in the fault record and logs `task_stack_ovf` with the task name.
- Because of the guard, `configCHECK_FOR_STACK_OVERFLOW` is 1 (stack
  pointer check). Method 2 would read its check pattern from inside the
  guard.

Measured with `fault test stack` on the FreeRTOS build:

```
*** Fault in previous run: MemManage (fault #8, boot 9, uptime 37658 ms)
  PC/LR/R0-R3/R12/xPSR not available: the exception frame was not stacked
  SP   0x20004D18 (PSP)  EXC_RETURN 0xFFFFFFFD
  -> STACK OVERFLOW: task SP 0x20004D18 reached its MPU guard (task name in the event log)
  -> MMFSR.DACCVIOL: data access violation (MPU)
  -> MMFSR.MSTKERR: MPU fault while stacking (stack overflow?)
  MMFAR 0x20004D38 (faulting address)
  Call stack (heuristic, innermost first): 0x08002DC6(x7)
...
   41    9      37658 ERR  rtos   task_stack_ovf 0x736E6F63      <- "cons" (console)
```

The value packs the first four characters of the task name, low byte
first.

**Other kernel hooks:** malloc failure, `configASSERT` and the kernel's own
stack check each log an event and print a line straight to the USART, then
reset. The event log survives the reset.

## 4. Commands (FreeRTOS build only)

| Command | Shows |
|---|---|
| `rtos tasks` | per task: state, priority (`base>inherited`), stack size / peak / free, CPU %, run time |
| `rtos stats` | kernel version, tick, heap free and minimum, context switches, active stack guard, queue and ISR→task latency, notifications, mutex contention, TX-full sleeps |
| `rtos reset` | clear those communication statistics |
| `rtos bench` | queue / mutex / context-switch timing (below) |

## 5. Performance evaluation

These measurements were taken before the TFT dashboard was added. The
dashboard adds a `display` task (priority 1) and about 4.5 % CPU in both
builds; see [09-tft-display.md](09-tft-display.md).

`tools/rtos_compare.py` measures whichever build is flashed. Both builds
were measured on the same board, back to back, with the serial port in DMA
mode.

| | bare-metal | FreeRTOS | |
|---|---|---|---|
| Flash | 55 772 B | 70 456 B | +14.7 KB (kernel ≈ 12 KB, rtos commands) |
| RAM, static | 22 464 B | 39 760 B | +17.3 KB, of which 16 KB is the kernel heap |
| CPU load, idle | 0.6 % | 0.8 % | tick interrupt + periodic tasks |
| CPU load, telemetry every 100 ms | 0.8 % | 1.0 % | |
| TIM6 IRQ latency | 311 ns | 311 ns | at 100 Hz, nothing else happening |
| TIM6 handler max | 633 cycles | 1083 cycles | ISR also queues the sample (`xQueueSendFromISR` + yield) |
| Command round trip from the PC | 10.44 ms | 10.43 ms | dominated by USB/UART; same |
| Telemetry at 100 ms, idle | 100 / 100 / 100 ms | 100 / 100 / 100 ms | min / mean / max interval |
| Telemetry at 100 ms, **200 ms busy work** | **200 / 200 / 200 ms** | **100 / 100 / 100 ms** | `debug loopdelay 200` |

**The busy-work test** shows the main difference.
- `debug loopdelay 200` adds 200 ms of busy waiting to each pass of the
  command path.
- **Bare-metal:** that path *is* the superloop, so telemetry, sensor
  processing, the LED and the button all wait for it. Records came every
  200 ms instead of 100.
- **FreeRTOS:** the busy wait runs in the console task. The sensor, monitor
  and io tasks have higher priorities and preempt it. Telemetry has the
  same priority and gets its time slices. All 62 records came exactly
  100 ms apart.

The CPU load is not the same in that test (100 % against 32 %), and that is
expected:
- In the superloop the delay runs on every pass.
- The console task only makes a pass when it is woken: by input, or by its
  500 ms safety timeout.
- So the comparison is about who gets delayed, not about equal work.

**Kernel timing** (`rtos bench`, 1000 iterations, cycles at 180 MHz):

| Operation | min | avg | max | avg time |
|---|---|---|---|---|
| queue send + receive, no switch | 405 | 422 | 3989 | 2.3 µs |
| mutex take + give, uncontended | 362 | 378 | 4246 | 2.1 µs |
| notify → higher-priority task running | 699 | 706 | 1869 | 3.9 µs |
| round trip (two context switches) | 1772 | 1793 | 5353 | 10.0 µs |
| TIM6 ISR queue send → sensor task | 1176 | 1197 | 1913 | 6.7 µs |

The maximums include interrupts and higher-priority tasks that ran during
the measurement. The ISR-to-task path costs more than a task-to-task
notify for three reasons:
- the rest of the TIM6 handler still runs after the sample is queued;
- the exception return and PendSV come on top of the switch;
- both the ISR and the sensor task use the FPU, so lazy stacking saves the
  FPU registers.

**Conclusion.** The RTOS costs about 15 KB of flash, 17 KB of RAM (mostly a
heap that could shrink to about 10 KB) and a few microseconds per event.
In return, timing no longer depends on the slowest piece of code. In the
superloop, one long command delays everything. Under FreeRTOS it only
delays the console. Interrupt latency, idle CPU load and command response
time are unchanged within the measurement resolution.

## 6. Issues found

- **#6** The `rtos` commands answered `ERR 1: unknown command`.
  `cli_register()` returned false because 12 command tables were already
  registered, the limit `CLI_MAX_TABLES`. Raised to 16. A failed
  registration is silent, and that is worth remembering.
- **#7** After a stack overflow, the `fault` event and the
  `*** MemManage pc=` line showed `0xA5A5A5A5`, FreeRTOS's stack fill
  pattern. The report already said the frame was not stacked, but the
  stale words were still stored as registers. The bare-metal build had the
  same bug: there it logged `0x00000000` only by chance. Registers are now
  zeroed whenever the frame is lost.

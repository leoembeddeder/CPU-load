# rtos/: FreeRTOS build

| File | |
|---|---|
| `main_rtos.c` | start-up, tasks, ISR→task hooks, kernel hooks, per-task MPU stack guard |
| `cmd_rtos.c` | `rtos tasks / stats / reset / bench` |
| `rtos_app.h` | priorities and objects shared by the two |
| `FreeRTOSConfig.h` | kernel configuration (interrupt priorities explained at the top) |
| `FreeRTOS-Kernel/` | the kernel, unmodified |

Build with `make RTOS=1` from `firmware/`. The design and measurements are
in [docs/08-freertos.md](../../docs/08-freertos.md).

## Kernel source

FreeRTOS-Kernel **V11.3.3** from https://github.com/FreeRTOS/FreeRTOS-Kernel
(tag `V11.3.3`, commit `89592801dd8b73329a7583719b7e3567b50910e5`), MIT
licence (`FreeRTOS-Kernel/LICENSE.md`).

The folder holds only what this port needs:
- the kernel sources: `tasks.c`, `queue.c`, `list.c`, `timers.c`,
  `event_groups.c`, `stream_buffer.c`;
- `include/`;
- `portable/GCC/ARM_CM4F/`;
- `portable/MemMang/heap_4.c`.

The Makefile compiles `tasks.c`, `queue.c`, `list.c`, the port and
heap_4. Timers, event groups and stream buffers are switched off in the
configuration, and their files are kept so that turning them on doesn't
need a new download.

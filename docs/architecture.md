# System architecture and flowcharts

The diagrams are written in Mermaid, which GitHub renders directly. In a
local editor, use a Mermaid preview such as VS Code's "Markdown Preview
Mermaid Support".

## Contents

1. [System overview](#1-system-overview)
2. [Firmware layers](#2-firmware-layers)
3. [Start-up sequence](#3-start-up-sequence)
4. [Bare-metal main loop](#4-bare-metal-main-loop)
5. [Serial receive path](#5-serial-receive-path)
6. [Serial transmit path](#6-serial-transmit-path)
7. [Command processing](#7-command-processing)
8. [Fault handling](#8-fault-handling)
9. [Event log: RAM, reset, flash](#9-event-log-ram-reset-flash)
10. [FreeRTOS tasks and communication](#10-freertos-tasks-and-communication)
11. [PC application](#11-pc-application)

---

## 1. System overview

```mermaid
flowchart LR
    subgraph PC["PC (Windows)"]
        TERM["serial terminal<br/>(PuTTY / tools/serial_term.py)"]
        DASH["host/stm32mon<br/>Tk dashboard"]
        TOOLS["tools/*.py<br/>diag_check, serial_stress, rtos_compare"]
    end
    subgraph NUCLEO["Nucleo-F446RE"]
        STLINK["ST-LINK/V2-1<br/>USB ↔ UART bridge, SWD"]
        MCU["STM32F446RE<br/>180 MHz Cortex-M4F"]
        LED["LD2 (PA5)"]
        BTN["B1 (PC13)"]
    end
    TFT["3.5&quot; ILI9488/9486<br/>Arduino shield (optional)"]

    TERM & DASH & TOOLS <-->|"USB CDC, COM port"| STLINK
    STLINK <-->|"USART2 PA2/PA3<br/>115200 8N1"| MCU
    STLINK -->|"SWD: flash, debug"| MCU
    MCU --> LED
    BTN --> MCU
    MCU -->|"8-bit 8080 bus<br/>13 GPIO"| TFT
```

Everything the PC sees goes through one serial link. Command replies and
telemetry records share it. Section 4 of [protocol.md](protocol.md) shows
how the PC tells them apart.

## 2. Firmware layers

```mermaid
%%{init: {"flowchart": {"wrappingWidth": 560}}}%%
flowchart TB
    L6["<b>PC application layer</b> · host/stm32mon, tools/<br/>link.py: framing, checksums, command/reply matching<br/>Tk dashboard, CSV recorder, test scripts"]
    L5["<b>RTOS layer</b> · rtos/ (FreeRTOS build only)<br/>6 tasks: sensor, monitor, io, console, telemetry, display<br/>queue ISR → sensor · mutexes: console, LCD · notification UART ISR → console<br/>per-task MPU stack guard · run-time stats"]
    L2["<b>Command processing layer</b> · cli/, app/cmd_*.c<br/>console.c: line editor, history<br/>cli.c: tokenizer → table lookup → arg-count check<br/>cli_args.c: number / pin / keyword validation<br/>cmd_*.c: 13 command tables (+1 in the FreeRTOS build)"]
    L3["<b>Firmware services layer</b> · services/, app/<br/>sysinfo, uptime · eventlog (RAM + flash) · fault capture and report<br/>memstat: stack paint, heap, MPU guard · perf: CPU load, timing, benchmarks<br/>monitor: thresholds → events · watchdog: job supervision · simsensor: die temp + VDDA via ADC, pressure + vibration [SIMULATED] · telemetry · lcd_dash"]
    L1["<b>Communication layer</b> · comm/<br/>serial.c: poll / IRQ / DMA transport<br/>ringbuf.c: lock-free SPSC rings, RX 512 B, TX 1024 B<br/>protocol: ERR lines, $TLM records with XOR checksum"]
    L4["<b>Hardware interface layer</b> · drivers/, bsp/, startup/<br/>rcc · gpio · uart · dma · nvic · systick · tim (TIM2, TIM6) · adc · iwdg<br/>flash · crc · mpu · dwt · ili948x (TFT)<br/>board.c: pin map · startup.c: vector table, Reset_Handler"]
    HW[("STM32F446RE peripherals<br/>CMSIS register definitions")]

    L6 <-.->|"serial link"| L1
    L5 --> L2
    L5 --> L3
    L2 --> L3
    L2 --> L1
    L3 --> L4
    L1 --> L4
    L4 --> HW
```

Rules the code follows:

- A layer calls only downwards. A driver never calls a service. Upward
  notifications use weak hook functions, which the RTOS build overrides
  (`systick_tick_hook`, `serial_rx_hook`, `fault_task_guard_hit`, ...).
  That is how the same drivers and services build into both firmware variants.
- Only `drivers/`, `bsp/` and `startup/` touch peripheral registers.
  Exceptions: `fault.c` writes USART2 directly to print with interrupts off,
  and `perf.c` reads DWT.
- Command modules own their tables and register them at start-up, so adding
  a command never touches the CLI engine.

## 3. Start-up sequence

```mermaid
flowchart TD
    A([Power-on / reset]) --> B["Core loads MSP from 0x08000000<br/>and PC from 0x08000004"]
    B --> C["Reset_Handler<br/>enable FPU (CPACR)<br/>copy .data, zero .bss<br/>(.noinit left alone)"]
    C --> D["memstat_init<br/>paint free stack 0xA5A5A5A5<br/>arm MPU guard (256 B, region 0)"]
    D --> E["read + clear RCC_CSR reset flags"]
    E --> F{"rcc_clock_init_180mhz<br/>HSI → PLL 180 MHz"}
    F -->|ok| G
    F -->|timeout| F2["stay on HSI 16 MHz<br/>remember the error"] --> G
    G{"sysinfo_init:<br/>.noinit magic valid and<br/>not a power-on reset?"}
    G -->|yes: warm| H1["keep boot counter, event log,<br/>fault record"]
    G -->|no: cold| H2["clear them"]
    H1 & H2 --> I["fault_init: enable MemManage/<br/>BusFault/UsageFault, DIV_0_TRP"]
    I --> J["NVIC PRIGROUP 3, SysTick 1 kHz,<br/>LED/button, USART2 + DMA, TIM2, DWT,<br/>TIM6 100 Hz"]
    J --> K["register command tables"]
    K --> L["log boot + reset cause events"]
    L --> M["banner, display init,<br/>previous fault or watchdog report if any,<br/>start the watchdog"]
    M --> N{"build"}
    N -->|bare-metal| O["main loop (section 4)"]
    N -->|FreeRTOS| P["create mutexes, queue, 6 tasks<br/>vTaskStartScheduler (section 10)"]
```

## 4. Bare-metal main loop

```mermaid
flowchart TD
    S([loop pass]) --> A["perf_loop_begin: DWT timestamp"]
    A --> D["sim_poll: die temp + VDDA (ADC, 500 ms),<br/>[SIMULATED] pressure, vibration RMS"]
    D --> E["monitor_poll: thresholds,<br/>UART errors, stack, TIM6 late ticks<br/>→ alarm events"]
    E --> B["button debounce<br/>press → next blink preset + event"]
    B --> C["LED blink state machine"]
    C --> F{"console_poll_line:<br/>complete line?"}
    F -->|yes| G["cli_execute(line)<br/>timed by perf_cmd_begin/end"] --> H["print prompt"]
    F -->|no| I
    H --> I["telemetry_poll: $TLM record due?"]
    I --> J["lcd_dash_poll: values 2 Hz, charts 1 Hz"]
    J --> K{"debug loopdelay set?"}
    K -->|yes| K2["busy wait (overload demo)"] --> L
    K -->|no| L["perf_loop_end"]
    L --> M{"serial mode poll<br/>or busy demo?"}
    M -->|no| N["WFI: sleep until next interrupt<br/>(SysTick wakes it at least every 1 ms)"]
    M -->|yes| S
    N --> S
```

Each stage ends with a watchdog check-in (see [11-watchdog.md](11-watchdog.md)).

CPU load is measured from the time spent outside WFI. In poll mode the loop
can't sleep, because a byte arriving while it sleeps would be lost, so the
load reads 100 %.

## 5. Serial receive path

```mermaid
flowchart TD
    subgraph POLL["mode poll"]
        P1["console_poll_line"] --> P2{"USART2 SR.RXNE?"}
        P2 -->|yes| P3["read DR → line editor"]
        P2 -->|no| P4["return"]
    end

    subgraph IRQ["mode irq"]
        I1(["USART2 IRQ (prio 6)"]) --> I2["read SR"]
        I2 --> I3{"RXNE or ORE?"}
        I3 -->|yes| I4["read DR (also clears ORE/FE/NF)<br/>count errors"]
        I4 --> I5{"RX ring full?"}
        I5 -->|no| I6["push byte"]
        I5 -->|yes| I7["count dropped"]
    end

    subgraph DMA["mode dma"]
        D0["DMA1 Stream5 writes into a 128 B<br/>circular buffer without CPU help"]
        D1(["half transfer / transfer complete /<br/>USART IDLE interrupt"]) --> D2["write position = 128 - NDTR"]
        D2 --> D3["copy new bytes since last position<br/>into the RX ring"]
    end

    I6 & D3 --> R["RX ring (512 B, single producer/single consumer)"]
    R --> H{"FreeRTOS build?"}
    H -->|yes| H1["serial_rx_hook:<br/>vTaskNotifyGiveFromISR(console)"]
    H -->|no| H2["main loop wakes from WFI"]
    H1 & H2 --> C["console_poll_line pops bytes,<br/>line editor: echo, backspace,<br/>history, Ctrl-C"]
    C --> E{"CR or LF?"}
    E -->|yes| X["complete line → section 7"]
    E -->|no| C
```

## 6. Serial transmit path

```mermaid
flowchart TD
    A["cli_printf / console_puts"] --> B["serial_write: copy into TX ring (1 KB)"]
    B --> C{"ring full?"}
    C -->|yes| C1["wait: bare-metal spins,<br/>FreeRTOS vTaskDelay(1)<br/>count 'waits'"] --> B
    C -->|no| D{"mode"}
    D -->|poll| E["write each byte to DR,<br/>waiting for TXE"]
    D -->|irq| F["set CR1.TXEIE"] --> F1(["USART2 IRQ: TXE"]) --> F2{"ring empty?"}
    F2 -->|no| F3["pop byte → DR"] --> F1
    F2 -->|yes| F4["clear TXEIE"]
    D -->|dma| G{"Stream6 idle?"}
    G -->|yes| G1["NDTR = contiguous bytes in ring,<br/>M0AR = their address, EN = 1"]
    G1 --> G2(["Stream6 TC IRQ"]) --> G3["advance ring tail"] --> G
    G -->|no| G4["running transfer will<br/>pick it up on TC"]
```

## 7. Command processing

```mermaid
flowchart TD
    A["complete line from console"] --> B{"length ≤ 96?"}
    B -->|no| E5["ERR 5: line too long"]
    B -->|yes| C["cli_tokenize in place:<br/>split on spaces, &quot;quoted strings&quot;"]
    C --> C1{"unterminated quote or<br/>more than 12 words?"}
    C1 -->|yes| E5b["ERR 5: parse error"]
    C1 -->|no| D["search all registered tables,<br/>longest matching command name wins<br/>(case-insensitive)"]
    D --> F{"match?"}
    F -->|no| G{"first word is a group?<br/>e.g. 'serial'"}
    G -->|yes| E1["ERR 1: unknown subcommand<br/>+ list the group's subcommands"]
    G -->|no| E1b["ERR 1: unknown command"]
    F -->|yes| H{"argument count within<br/>min_args..max_args?"}
    H -->|no| E2["ERR 2: missing / too many arguments<br/>+ usage"]
    H -->|yes| I["handler(argc, argv)<br/>gets only its own arguments"]
    I --> J{"cli_args validation:<br/>range, pin name, keyword"}
    J -->|bad| E3["ERR 3: invalid argument"]
    J -->|ok| K["execute"]
    K --> L{"result"}
    L -->|ok| OK["output lines, return CLI_OK"]
    L -->|refused / failed| E4["ERR 4: e.g. pin reserved,<br/>flash erase failed"]
```

Every error is exactly one line `ERR <code>: <message>`. That makes it easy
for `host/stm32mon/link.py` and the test scripts to detect failures.

## 8. Fault handling

```mermaid
flowchart TD
    A(["HardFault / MemManage /<br/>BusFault / UsageFault"]) --> B["naked asm stub:<br/>EXC_RETURN bit 2 → frame on MSP or PSP<br/>switch to a private 1 KB fault stack"]
    B --> C["fault_capture"]
    C --> C1["MPU off (frame may sit in a guard)"]
    C1 --> C2{"SP inside SRAM and aligned?"}
    C2 -->|no| C3["flag SP_INVALID, registers = 0"]
    C2 -->|yes| C4["copy R0-R3, R12, LR, PC, xPSR<br/>scan stack for return addresses (max 8)"]
    C4 --> C5{"CFSR.MSTKERR / STKERR?<br/>(frame could not be pushed)"}
    C5 -->|yes| C6["flag FRAME_LOST, registers = 0,<br/>keep backtrace"]
    C5 -->|no| C7
    C3 & C6 --> C7{"SP at main-stack guard, or<br/>task guard (FreeRTOS)?"}
    C7 -->|yes| C8["flag STACK_OVF<br/>(FreeRTOS: log task name)"]
    C7 -->|no| C9
    C8 --> C9["save CFSR, HFSR, MMFAR, BFAR,<br/>uptime, boot no. in .noinit record"]
    C9 --> D["stop USART DMA/IRQs,<br/>print one line with polled writes"]
    D --> E["NVIC_SystemReset"]
    E --> F(["reboot: warm start, .noinit kept"])
    F --> G["fault_boot_report:<br/>decode CFSR bits, registers, call stack<br/>log EV_FAULT, mark reported"]
    G --> H["'fault last' shows it again,<br/>'fault clear' forgets it"]
```

The full report is printed after the reset, not inside the handler. By then
the clocks, UART and stack are known to be good, while the handler itself
may be running on a corrupted stack.

## 9. Event log: RAM, reset, flash

```mermaid
flowchart LR
    SRC["eventlog_add(code, value)<br/>boot, reset cause, button,<br/>UART errors, alarms, faults,<br/>RTOS errors"] --> RAM["RAM ring, 64 entries<br/>.noinit section<br/>(ms timestamp, code, value)"]
    RAM -->|"soft reset / fault reset:<br/>kept (magic + inverted magic)"| RAM
    RAM -->|"power-off: lost"| X((" "))
    RAM -->|"'log save': erase sector 7,<br/>program entries + CRC-32 (CRC unit)"| FL["Flash sector 7<br/>0x08060000, 128 KB"]
    FL -->|"'log saved': verify CRC,<br/>print entries"| OUT["console"]
    RAM -->|"'log read [n]'"| OUT
```

## 10. FreeRTOS tasks and communication

```mermaid
flowchart LR
    subgraph ISR["Interrupts"]
        T6(["TIM6 100 Hz<br/>prio 8"])
        U2(["USART2 / DMA1 S5,S6<br/>prio 6"])
        ST(["SysTick 1 kHz<br/>prio 15 → kernel tick"])
    end

    Q[["sample queue<br/>16 × {mg, cycles}"]]
    MC{{"console mutex"}}
    ML{{"LCD mutex"}}

    T6 -->|"xQueueSendFromISR<br/>[SIMULATED] vibration sample"| Q
    Q --> SEN["sensor (prio 4)<br/>RMS, latency stats, sim_poll"]
    U2 -->|"vTaskNotifyGiveFromISR"| CON["console (prio 1)<br/>line editor, cli_execute"]

    MON["monitor (prio 3)<br/>100 ms: CPU load window,<br/>thresholds → events"]
    IO["io (prio 2)<br/>10 ms: button, LED"]
    TEL["telemetry (prio 1)<br/>$TLM records"]
    DSP["display (prio 1)<br/>50 ms: TFT dashboard"]
    IDLE["IDLE (prio 0)<br/>perf_idle → WFI"]

    CON --- MC
    TEL --- MC
    IO --- MC
    CON -. "lcd commands" .- ML
    DSP --- ML
```

Task priorities follow deadline tightness. The sensor task must drain the
queue before 16 samples (160 ms) pile up, and the console only has to keep
up with typing. The console mutex keeps whole lines from different tasks
from interleaving on the UART. Priority inheritance stops a low-priority
holder from blocking io indefinitely.

Console task state machine:

```mermaid
stateDiagram-v2
    [*] --> Waiting
    Waiting --> Running: notify from UART ISR<br/>or 500 ms timeout
    Running --> Running: take console mutex,<br/>process available bytes,<br/>run complete lines
    Running --> Waiting: no more bytes,<br/>give mutex
    Running --> Yield: serial mode poll
    Yield --> Running: taskYIELD
```

## 11. PC application

```mermaid
flowchart TD
    A["link.py: open COM port 115200"] --> B["reader thread stm32-rx:<br/>split incoming lines"]
    B --> C{"line starts with $TLM?"}
    C -->|yes| D{"checksum ok,<br/>version 1?"}
    D -->|yes| E["parse fields → telemetry queue"]
    D -->|no| F["count bad record"]
    C -->|no| G["reply text → command queue<br/>(ends at the 'STM32> ' prompt)"]
    E --> H["dashboard: tiles, charts,<br/>SIM values labelled, CSV recorder"]
    G --> I["terminal pane, log viewer,<br/>'ERR n' highlighted"]
    J["user command"] --> K["write line + CR"] --> B
```

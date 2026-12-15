#!/usr/bin/env python3
"""Hardware check for the diagnostic services (Modules 5 and 6).

Runs a fixed sequence of commands on the board and checks the replies:
  * system info / uptime, gpio, timer commands
  * event log: entries survive 'system reset', save to flash, read back
  * the health monitor logs UART overruns (provoked in POLL mode)
  * memory and performance monitoring: stack watermark and MPU guard,
    CPU load from WFI sleep time, IRQ latency, benchmarks
  * every 'fault test' type: the board resets, prints the fault decode on
    boot and logs a 'fault' event; 'stack' must be caught by the MPU guard

    python tools/diag_check.py COM3            # everything
    python tools/diag_check.py COM3 --no-faults
"""

import argparse
import re
import sys
import time

import serial

from serial_stress import cmd, read_quiet

FAULTS = {
    # test name: (fault type, text expected in the decode)
    "div0":      ("UsageFault", "DIVBYZERO"),
    "undef":     ("UsageFault", "UNDEFINSTR"),
    "unaligned": ("UsageFault", "UNALIGNED"),
    "bus":       ("BusFault",   "PRECISERR"),
    "null":      ("UsageFault", "INVSTATE"),
    "hard":      ("HardFault",  "FORCED"),
    "stack":     ("MemManage",  "STACK OVERFLOW"),
}

results: list[tuple[str, bool, str]] = []


def check(name: str, ok: bool, detail: str = "") -> bool:
    results.append((name, ok, detail))
    print(f"[{'PASS' if ok else 'FAIL'}] {name}" + (f"  ({detail})" if detail else ""))
    return ok


def reset_and_boot(port: serial.Serial, line: str) -> str:
    """Send a command that resets the board; return everything up to the prompt."""
    port.write(line.encode() + b"\r")
    return read_quiet(port, quiet_s=1.5, max_s=8.0)


def boot_number(text: str) -> int:
    m = re.search(r"Boot #(\d+)", text)
    return int(m.group(1)) if m else -1


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("--no-faults", action="store_true")
    args = ap.parse_args()

    with serial.Serial(args.port, 115200, timeout=0.05) as port:
        port.write(b"\x03")
        read_quiet(port)
        cmd(port, "serial mode irq")

        out = cmd(port, "system info")
        check("system info", "UID" in out and "Flash     512 KB" in out and "CPUID 0x410FC241" in out,
              re.search(r"Device.*", out).group(0).strip() if "Device" in out else out[:60])

        u1 = cmd(port, "system uptime")
        time.sleep(1.2)
        u2 = cmd(port, "system uptime")
        s1 = re.search(r"\((\d+) s\)", u1)
        s2 = re.search(r"\((\d+) s\)", u2)
        check("system uptime advances", bool(s1 and s2 and int(s2.group(1)) > int(s1.group(1))))

        # On-chip ADC (die temperature, VDDA)
        out = cmd(port, "sim status")
        m = re.search(r"temperature\s+(-?[\d.]+) C die.*\n\s+vdda\s+(\d+) mV", out)
        check("adc die temp + vdda plausible",
              bool(m) and 10 < float(m.group(1)) < 85 and 3000 <= int(m.group(2)) <= 3600,
              f"{m.group(1)} C, {m.group(2)} mV" if m else out[:60])

        # Command names from the project specification
        check("spec: memory status", "MPU no-access" in cmd(port, "memory status"))
        check("spec: system statistics", "CPU load" in cmd(port, "system statistics"))
        out = cmd(port, "task list")
        check("spec: task list", "console" in out and ("IDLE" in out or "Bare-metal" in out))
        out = cmd(port, "help")
        check("spec: help lists them", all(n in out for n in
              ("memory status", "task list", "system statistics", "log read", "system reset")))

        # GPIO
        check("gpio read button released", "PC13 = 1" in cmd(port, "gpio read PC13"))
        check("gpio write reserved pin refused", "ERR 4" in cmd(port, "gpio write PA2 0"))
        check("gpio write TFT pin refused", "ERR 4" in cmd(port, "gpio write PB0 0"))
        check("gpio write input refused", "ERR 4" in cmd(port, "gpio write PC8 1"))
        check("gpio mode output", "PC8: output" in cmd(port, "gpio mode PC8 output"))
        cmd(port, "gpio write PC8 1")
        check("gpio readback 1", "PC8 = 1" in cmd(port, "gpio read PC8"))
        cmd(port, "gpio write PC8 0")
        check("gpio readback 0", "PC8 = 0" in cmd(port, "gpio read PC8"))
        cmd(port, "gpio mode PC8 input")
        out = cmd(port, "gpio status A")
        check("gpio status shows AF7 on PA2", re.search(r"PA2\s+af\s.*\b7\s", out) is not None)
        cmd(port, "led on")
        check("gpio write LED pin", "PA5 <- 0" in cmd(port, "gpio write PA5 0"))

        # Timer
        check("timer start 1000", "1000 Hz" in cmd(port, "timer start 1000"))
        time.sleep(1.0)
        out = cmd(port, "timer status")
        m = re.search(r"ticks (\d+).*min (\d+) us, max (\d+) us", out)
        ok = bool(m) and int(m.group(1)) > 900 and 990 <= int(m.group(2)) <= 1000 <= int(m.group(3)) <= 1010
        check("timer 1 kHz ticks and jitter", ok, m.group(0) if m else out[:80])
        check("timer stop", "stopped" in cmd(port, "timer stop"))
        cmd(port, "timer start 100")

        # Event log + monitor
        cmd(port, "log clear")
        cmd(port, "serial mode poll")
        cmd(port, "debug loopdelay 50")
        port.write(b"x" * 40)                       # overrun the polled USART
        time.sleep(0.3)
        cmd(port, "\x03", quiet_s=0.5, char_gap_s=0.15)
        cmd(port, "debug loopdelay 0", char_gap_s=0.15)
        cmd(port, "serial mode irq", char_gap_s=0.15)
        time.sleep(0.7)                             # one monitor period
        out = cmd(port, "log read 64")
        check("monitor logged uart_overrun", "uart_overrun" in out)

        out = reset_and_boot(port, "system reset")
        check("reset banner keeps RAM log", "RAM log kept" in out, f"boot #{boot_number(out)}")
        out = cmd(port, "log read 64")
        check("log survived reset", "uart_overrun" in out and "log_cleared" in out)
        check("log stats says kept", "kept across last reset: yes" in cmd(port, "log stats"))

        out = cmd(port, "log save", quiet_s=1.0)
        m = re.search(r"saved (\d+) entries .* in (\d+) ms", out)
        check("log save", bool(m), m.group(0) if m else out.strip()[:80])
        out = cmd(port, "log saved")
        check("log saved CRC ok", "CRC 0x" in out and "ok" in out and "uart_overrun" in out)

        # Memory and performance (Module 6)
        out = cmd(port, "mem info")
        m = re.search(r"(\d+) usable, peak (\d+)", out)
        check("stack watermark", bool(m) and 0 < int(m.group(2)) < int(m.group(1)),
              m.group(0) if m else out[:60])
        check("stack guard armed", "MPU no-access: armed" in out)
        check("mem read vector table", "08000000: 20020000" in cmd(port, "mem read 0x08000000 2"))
        check("mem read guard refused", "ERR 3" in cmd(port, "mem read 0x2001F000"))
        check("mem read peripheral refused", "ERR 3" in cmd(port, "mem read 0x40004400"))

        cmd(port, "serial mode dma")
        cmd(port, "timer start 1000")
        cmd(port, "perf reset")
        time.sleep(3.2)
        out = cmd(port, "perf status")
        m = re.search(r"CPU load\s+(\d+)\.(\d) %", out)
        load = int(m.group(1)) + int(m.group(2)) / 10 if m else -1
        check("cpu load idle (dma)", 0 <= load < 10, f"{load} %")
        m = re.search(r"latency (\d+)\.\.(\d+) ns", out)
        check("tim6 irq latency", bool(m) and int(m.group(2)) < 2000, m.group(0) if m else "")
        cmd(port, "serial mode poll")
        time.sleep(2.2)
        # Polled RX: a byte that arrives while the loop is drawing a TFT frame
        # (up to 32 ms) is overrun, so the command may need another try.
        for _ in range(3):
            out = cmd(port, "perf status", char_gap_s=0.01)
            m = re.search(r"CPU load\s+(\d+)\.(\d) %", out)
            if m:
                break
        check("cpu load busy (poll)", bool(m) and int(m.group(1)) >= 99, m.group(0) if m else "")
        cmd(port, "serial mode irq", char_gap_s=0.01)
        cmd(port, "timer start 100")

        out = cmd(port, "perf bench", quiet_s=1.0)
        m = re.search(r"memcpy 2 KB\s+(\d+)\s+(\d+)", out)
        check("perf bench ART speed-up", bool(m) and int(m.group(2)) > int(m.group(1)),
              f"memcpy {m.group(1)} vs {m.group(2)} cycles" if m else "")

        # Faults
        if not args.no_faults:
            for name, (ftype, bit) in FAULTS.items():
                out = reset_and_boot(port, f"fault test {name}")
                ok = (f"*** {ftype} pc=" in out and "Fault in previous run" in out
                      and bit in out)
                pc = re.search(r"PC   (0x[0-9A-F]{8})", out)
                check(f"fault test {name}", ok, f"{ftype}, {bit}, PC {pc.group(1) if pc else '?'}")
            out = cmd(port, "log read 64")
            check("fault events logged", out.count(" fault ") >= len(FAULTS))
            check("fault last", "STACK OVERFLOW" in cmd(port, "fault last"))
            m = re.search(r"Faults\s+(\d+) since power-on", cmd(port, "system info"))
            check("faults counted", bool(m) and int(m.group(1)) >= len(FAULTS),
                  m.group(0) if m else "")

            # Hangs: each job in turn must be named as the suspect
            for job in ("sensor", "monitor", "io", "console", "telemetry", "display"):
                port.write(f"watchdog test {job}\r".encode())
                out, t0 = "", time.monotonic()
                while "(suspect:" not in out and time.monotonic() - t0 < 12.0:
                    out += port.read(4096).decode("ascii", "replace")
                took = time.monotonic() - t0
                out += read_quiet(port, quiet_s=1.5, max_s=8.0)
                check(f"watchdog test {job}",
                      "independent watchdog" in out and f"(suspect: {job})" in out,
                      f"reset and report after {took:.1f} s")
            check("watchdog events logged", cmd(port, "log read 64").count(" watchdog ") >= 6)

        out = cmd(port, "debug selftest", quiet_s=1.0)
        m = re.search(r"(\d+) checks, (\d+) failed", out)
        check("selftest", bool(m) and m.group(2) == "0", m.group(0) if m else "")

    failed = [r for r in results if not r[1]]
    print(f"\n{len(results) - len(failed)}/{len(results)} passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())

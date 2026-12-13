"""Measure the firmware that is currently flashed, for the bare-metal vs
FreeRTOS comparison in docs/08-freertos.md.

    python rtos_compare.py COM3            # prints a result block
    python rtos_compare.py COM3 --json out.json

Flash one build, run this, flash the other, run it again.

Measurements
    idle CPU load            perf status after 5 s with nothing to do
    CPU load, 100 ms tlm     same while telemetry streams every 100 ms
    TIM6 IRQ latency         timer status after 5 s at 100 Hz
    command round trip       50 x 'system uptime' from the PC
    busy-work isolation      'debug loopdelay 200' makes the console path
                             (superloop pass / console task) busy for
                             200 ms; telemetry is asked for every 100 ms.
                             Intervals come from the board's own uptime
                             field, so PC/USB timing does not matter.
"""

import argparse
import json
import re
import statistics
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "host"))
from stm32mon.link import Link  # noqa: E402


def load(link):
    text = link.command("perf status").text
    m = re.search(r"CPU load\s+([\d.]+) %", text)
    return float(m.group(1)) if m else None


def measure_load(link, seconds=5.0):
    link.command("perf reset")
    time.sleep(seconds)
    return load(link)


def tlm_intervals(link, period_ms, seconds):
    got = []
    link.on_telemetry = got.append
    link.command(f"telemetry start {period_ms}")
    time.sleep(seconds)
    link.command("telemetry stop")
    link.on_telemetry = None
    up = [t.uptime_ms for t in got]
    gaps = [b - a for a, b in zip(up, up[1:])]
    if not gaps:
        return {"records": len(got)}
    return {"records": len(got), "mean_ms": round(statistics.mean(gaps), 1),
            "min_ms": min(gaps), "max_ms": max(gaps)}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("port")
    ap.add_argument("--json")
    args = ap.parse_args()

    res = {}
    with Link(args.port) as link:
        link.interrupt()
        time.sleep(0.2)
        link.command("telemetry stop")
        link.command("debug loopdelay 0")
        link.command("serial mode dma")
        ver = link.command("system version").text.strip()
        res["version"] = ver
        res["rtos"] = "FreeRTOS" in ver

        res["load_idle_pct"] = measure_load(link)

        link.command("telemetry start 100")
        res["load_tlm100_pct"] = measure_load(link)
        link.command("telemetry stop")

        link.command("timer reset")
        time.sleep(5)
        t = link.command("timer status").text
        m = re.search(r"latency (\d+)\.\.(\d+) ns.*handler max (\d+) cycles", t)
        if m:
            res["tim6_latency_ns"] = [int(m.group(1)), int(m.group(2))]
            res["tim6_handler_max_cycles"] = int(m.group(3))
        m = re.search(r"min (\d+) us, max (\d+) us, late (\d+)", t)
        if m:
            res["tim6_period_us"] = [int(m.group(1)), int(m.group(2))]
            res["tim6_late"] = int(m.group(3))

        rt = []
        for _ in range(50):
            rt.append(link.command("system uptime").elapsed_s * 1000)
        res["cmd_roundtrip_ms"] = {"mean": round(statistics.mean(rt), 2),
                                   "max": round(max(rt), 2)}

        res["tlm100_normal"] = tlm_intervals(link, 100, 5)
        link.command("debug loopdelay 200")
        res["tlm100_busy200"] = tlm_intervals(link, 100, 6)
        busy_load = load(link)
        link.command("debug loopdelay 0")
        res["load_busy200_pct"] = busy_load

        if res["rtos"]:
            res["rtos_bench"] = link.command("rtos bench", timeout=10).text.replace("\r", "")
            res["rtos_tasks"] = link.command("rtos tasks").text.replace("\r", "")

    for k, v in res.items():
        if isinstance(v, str) and "\n" in v:
            print(f"{k}:\n{v}")
        else:
            print(f"{k:22} {v}")
    if args.json:
        Path(args.json).write_text(json.dumps(res, indent=2))


if __name__ == "__main__":
    main()

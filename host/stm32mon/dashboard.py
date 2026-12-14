"""Tkinter monitoring dashboard.

    python -m stm32mon dashboard [--port COM3]

Layout:
    connection bar
    status tiles      (measured on the board)
    charts            CPU load and die temperature (measured) +
                      pressure / vibration (SIMULATED, labelled as such)
    tabs              Console | Event log | System

All serial I/O runs on worker threads; results come back to the Tk thread
through a queue polled with after(), because Tk widgets must only be
touched from the thread that created them.
"""

from __future__ import annotations

import queue
import threading
import time
import tkinter as tk
from collections import deque
from tkinter import ttk

import serial.tools.list_ports

from .link import Link, LinkError, find_stlink_ports
from .protocol import Telemetry, parse_log_table

HISTORY = 240           # points per chart
POLL_MS = 100           # UI queue poll interval

BG = "#16191d"
PANEL = "#1f2328"
FG = "#d8dde3"
DIM = "#8b949e"
ACCENT = "#4fa3e0"
WARN = "#e0a44f"
ERR = "#e05f4f"
OK = "#5fbf6f"
SIM = "#b48ae0"


class StripChart(tk.Canvas):
    """Scrolling line chart with an optional alarm threshold."""

    def __init__(self, master, title, unit, color, lo=None, hi=None,
                 threshold=None, simulated=False, fmt="{:.1f}", min_span=0.0):
        super().__init__(master, height=120, bg=PANEL, highlightthickness=0)
        self.min_span = min_span
        self.title, self.unit, self.color = title, unit, color
        self.lo, self.hi, self.threshold = lo, hi, threshold
        self.simulated, self.fmt = simulated, fmt
        self.data: deque[float] = deque(maxlen=HISTORY)
        self.bind("<Configure>", lambda e: self.redraw())

    def push(self, value: float) -> None:
        self.data.append(value)
        self.redraw()

    def clear(self) -> None:
        self.data.clear()
        self.redraw()

    def redraw(self) -> None:
        self.delete("all")
        w, h = self.winfo_width(), self.winfo_height()
        left, right, top, bottom = 52, 10, 24, 18
        pw, ph = max(w - left - right, 10), max(h - top - bottom, 10)

        label = self.title + ("  [SIMULATED]" if self.simulated else "")
        self.create_text(8, 4, anchor="nw", text=label, fill=SIM if self.simulated else FG,
                         font=("Segoe UI", 9, "bold"))
        if not self.data:
            self.create_text(w / 2, h / 2, text="no data", fill=DIM)
            return

        values = list(self.data)
        lo = self.lo if self.lo is not None else min(values)
        hi = self.hi if self.hi is not None else max(values)
        if self.threshold is not None and self.hi is None:
            hi = max(hi, self.threshold * 1.1)
        if hi - lo < max(self.min_span, 1e-9):
            mid, half = (hi + lo) / 2, max(self.min_span, 2.0) / 2
            lo, hi = mid - half, mid + half
        pad = (hi - lo) * 0.08
        if self.lo is None:
            lo -= pad
        if self.hi is None:
            hi += pad

        def y(v):
            return top + ph - (v - lo) / (hi - lo) * ph

        for i in range(5):                                  # grid + labels
            v = lo + (hi - lo) * i / 4
            yy = y(v)
            self.create_line(left, yy, left + pw, yy, fill="#2c323a")
            self.create_text(left - 6, yy, anchor="e", text=self.fmt.format(v),
                             fill=DIM, font=("Consolas", 8))
        if self.threshold is not None and lo <= self.threshold <= hi:
            yy = y(self.threshold)
            self.create_line(left, yy, left + pw, yy, fill=ERR, dash=(4, 3))
            self.create_text(left + pw, yy - 2, anchor="se", text="alarm",
                             fill=ERR, font=("Segoe UI", 7))

        step = pw / (HISTORY - 1)
        x0 = left + pw - (len(values) - 1) * step
        pts = []
        for i, v in enumerate(values):
            pts += [x0 + i * step, y(min(max(v, lo), hi))]
        if len(pts) >= 4:
            self.create_line(*pts, fill=self.color, width=2)
        last = values[-1]
        color = ERR if self.threshold is not None and last >= self.threshold else self.color
        self.create_text(w - 8, 4, anchor="ne", text=f"{self.fmt.format(last)} {self.unit}",
                         fill=color, font=("Consolas", 11, "bold"))


class Tile(tk.Frame):
    def __init__(self, master, title, simulated=False):
        super().__init__(master, bg=PANEL, padx=10, pady=6)
        tk.Label(self, text=title + (" (sim)" if simulated else ""), bg=PANEL,
                 fg=SIM if simulated else DIM, font=("Segoe UI", 8)).pack(anchor="w")
        self.value = tk.Label(self, text="-", bg=PANEL, fg=FG, font=("Consolas", 14, "bold"))
        self.value.pack(anchor="w")

    def set(self, text: str, color: str = FG) -> None:
        self.value.config(text=text, fg=color)


class Dashboard:
    def __init__(self, root: tk.Tk, port: str | None = None, period_ms: int = 500):
        self.root = root
        self.link: Link | None = None
        self.q: queue.Queue = queue.Queue()
        self.period_ms = period_ms
        self.last_seq: int | None = None
        self.lost = 0

        root.title("STM32 Diagnostic Monitor")
        root.configure(bg=BG)
        # Fit the screen (taskbar and DPI scaling included).
        sw, sh = root.winfo_screenwidth(), root.winfo_screenheight()
        w, h = min(1180, sw - 40), min(860, sh - 90)
        root.geometry(f"{w}x{h}+{(sw - w) // 2}+10")
        root.minsize(820, 560)
        self._style()
        self._build(port)
        root.protocol("WM_DELETE_WINDOW", self.on_close)
        root.after(POLL_MS, self._poll_queue)
        root.after(1000, self._tick)

    # ---- layout -----------------------------------------------------------

    def _style(self) -> None:
        s = ttk.Style(self.root)
        s.theme_use("clam")
        s.configure(".", background=BG, foreground=FG, fieldbackground=PANEL)
        s.configure("TNotebook", background=BG, borderwidth=0)
        s.configure("TNotebook.Tab", background=PANEL, foreground=DIM, padding=(12, 4))
        s.map("TNotebook.Tab", background=[("selected", BG)], foreground=[("selected", FG)])
        s.configure("Treeview", background=PANEL, fieldbackground=PANEL, foreground=FG,
                    rowheight=20, font=("Consolas", 9))
        s.configure("Treeview.Heading", background=BG, foreground=DIM)
        s.configure("TButton", background=PANEL, foreground=FG, padding=(8, 3))
        s.map("TButton", background=[("active", "#2c323a")])
        s.configure("TCombobox", fieldbackground=PANEL, background=PANEL, foreground=FG)

    def _build(self, port: str | None) -> None:
        bar = tk.Frame(self.root, bg=BG, padx=10, pady=8)
        bar.pack(fill="x")
        tk.Label(bar, text="Port", bg=BG, fg=DIM).pack(side="left")
        ports = [p.device for p in serial.tools.list_ports.comports()]
        self.port_var = tk.StringVar(value=port or (find_stlink_ports() or ports or [""])[0])
        ttk.Combobox(bar, textvariable=self.port_var, values=ports, width=10).pack(side="left", padx=6)
        self.conn_btn = ttk.Button(bar, text="Connect", command=self.toggle_connect)
        self.conn_btn.pack(side="left")
        tk.Label(bar, text="Telemetry (ms)", bg=BG, fg=DIM).pack(side="left", padx=(16, 4))
        self.period_var = tk.StringVar(value=str(self.period_ms))
        ttk.Combobox(bar, textvariable=self.period_var, values=["200", "500", "1000", "2000"],
                     width=6).pack(side="left")
        ttk.Button(bar, text="Apply", command=self.apply_period).pack(side="left", padx=4)
        self.status = tk.Label(bar, text="disconnected", bg=BG, fg=DIM, font=("Segoe UI", 9))
        self.status.pack(side="right")

        tiles = tk.Frame(self.root, bg=BG, padx=10)
        tiles.pack(fill="x")
        names = [("uptime", "Uptime"), ("cpu", "CPU load"), ("stack", "Stack peak"),
                 ("loop", "Longest loop pass"), ("uart", "UART errors"),
                 ("log", "Log warn / err"), ("late", "TIM6 late ticks"),
                 ("vdda", "Supply VDDA")]
        self.tiles: dict[str, Tile] = {}
        for i, (key, title) in enumerate(names):
            t = Tile(tiles, title)
            t.grid(row=0, column=i, sticky="nsew", padx=3, pady=3)
            tiles.columnconfigure(i, weight=1)
            self.tiles[key] = t

        charts = tk.Frame(self.root, bg=BG, padx=10)
        charts.pack(fill="both", expand=True)
        self.c_cpu = StripChart(charts, "CPU load (measured)", "%", ACCENT, lo=0, hi=100)
        self.c_temp = StripChart(charts, "Die temperature (measured)", "C", WARN, threshold=50.0,
                                 fmt="{:.2f}", min_span=4.0)
        self.c_press = StripChart(charts, "Pressure", "hPa", OK, simulated=True, fmt="{:.2f}",
                                  min_span=4.0)
        self.c_vib = StripChart(charts, "Vibration RMS", "mg", SIM, lo=0, threshold=200,
                                simulated=True, fmt="{:.0f}")
        for i, c in enumerate([self.c_cpu, self.c_temp, self.c_press, self.c_vib]):
            c.grid(row=i // 2, column=i % 2, sticky="nsew", padx=3, pady=3)
        for i in range(2):
            charts.columnconfigure(i, weight=1)
            charts.rowconfigure(i, weight=1)

        nb = ttk.Notebook(self.root)
        nb.pack(fill="both", expand=False, padx=10, pady=(4, 10))
        nb.add(self._build_console(nb), text="Console")
        nb.add(self._build_log(nb), text="Event log")
        nb.add(self._build_system(nb), text="System")

    def _build_console(self, nb) -> tk.Frame:
        f = tk.Frame(nb, bg=BG)
        self.console = tk.Text(f, height=8, bg=PANEL, fg=FG, insertbackground=FG,
                               font=("Consolas", 9), relief="flat", wrap="none")
        self.console.pack(fill="both", expand=True, padx=4, pady=4)
        self.console.tag_config("cmd", foreground=ACCENT)
        self.console.tag_config("err", foreground=ERR)
        row = tk.Frame(f, bg=BG)
        row.pack(fill="x", padx=4, pady=(0, 4))
        self.cmd_var = tk.StringVar()
        e = tk.Entry(row, textvariable=self.cmd_var, bg=PANEL, fg=FG, insertbackground=FG,
                     font=("Consolas", 10), relief="flat")
        e.pack(side="left", fill="x", expand=True)
        e.bind("<Return>", lambda ev: self.send_entry())
        ttk.Button(row, text="Send", command=self.send_entry).pack(side="left", padx=4)
        for label, cmd in [("info", "system info"), ("perf", "perf status"),
                           ("mem", "mem info"), ("inject vib", "sim inject vib"),
                           ("inject temp", "sim inject temp")]:
            ttk.Button(row, text=label, command=lambda c=cmd: self.send(c)).pack(side="left", padx=2)
        return f

    def _build_log(self, nb) -> tk.Frame:
        f = tk.Frame(nb, bg=BG)
        cols = ("seq", "boot", "time", "level", "source", "event", "value")
        self.log_tree = ttk.Treeview(f, columns=cols, show="headings", height=7)
        widths = (60, 50, 90, 60, 80, 150, 120)
        for c, w in zip(cols, widths):
            self.log_tree.heading(c, text=c)
            self.log_tree.column(c, width=w, anchor="w")
        self.log_tree.tag_configure("WARN", foreground=WARN)
        self.log_tree.tag_configure("ERR", foreground=ERR)
        self.log_tree.pack(fill="both", expand=True, side="left", padx=4, pady=4)
        side = tk.Frame(f, bg=BG)
        side.pack(side="left", fill="y", padx=4)
        ttk.Button(side, text="Refresh", command=self.refresh_log).pack(fill="x", pady=2)
        ttk.Button(side, text="Save to flash", command=lambda: self.send("log save")).pack(fill="x", pady=2)
        ttk.Button(side, text="Clear", command=lambda: self.send("log clear", then=self.refresh_log)).pack(fill="x", pady=2)
        self.auto_log = tk.BooleanVar(value=True)
        tk.Checkbutton(side, text="auto refresh", variable=self.auto_log, bg=BG, fg=DIM,
                       selectcolor=PANEL, activebackground=BG).pack(anchor="w", pady=6)
        return f

    def _build_system(self, nb) -> tk.Frame:
        f = tk.Frame(nb, bg=BG)
        self.sys_text = tk.Text(f, height=8, bg=PANEL, fg=FG, font=("Consolas", 9),
                                relief="flat", wrap="none")
        self.sys_text.pack(fill="both", expand=True, side="left", padx=4, pady=4)
        ttk.Button(f, text="Refresh", command=self.refresh_system).pack(side="left", anchor="n",
                                                                        padx=4, pady=4)
        return f

    # ---- connection -------------------------------------------------------

    def toggle_connect(self) -> None:
        if self.link:
            self.disconnect()
        else:
            self.connect()

    def connect(self) -> None:
        port = self.port_var.get().strip()
        try:
            self.link = Link(port, on_telemetry=lambda t: self.q.put(("tlm", t)))
        except Exception as exc:                        # noqa: BLE001 - show any open error
            self.status.config(text=f"cannot open {port}: {exc}", fg=ERR)
            return
        self.conn_btn.config(text="Disconnect")
        self.status.config(text=f"connected to {port}", fg=OK)
        for c in (self.c_cpu, self.c_temp, self.c_press, self.c_vib):
            c.clear()
        self.last_seq, self.lost = None, 0
        self.link.interrupt()
        self.apply_period()
        self.refresh_log()
        self.refresh_system()

    def disconnect(self) -> None:
        link, self.link = self.link, None
        if link:
            def worker():
                try:
                    link.command("telemetry stop", timeout=1.0)
                except LinkError:
                    pass
                link.close()
            threading.Thread(target=worker, daemon=True).start()
        self.conn_btn.config(text="Connect")
        self.status.config(text="disconnected", fg=DIM)

    def on_close(self) -> None:
        self.disconnect()
        self.root.after(300, self.root.destroy)

    def apply_period(self) -> None:
        try:
            ms = int(self.period_var.get())
        except ValueError:
            return
        self.send(f"telemetry start {ms}", echo=False)

    # ---- commands (worker threads) ------------------------------------------

    def send_entry(self) -> None:
        cmd = self.cmd_var.get().strip()
        if cmd:
            self.cmd_var.set("")
            self.send(cmd)

    def send(self, cmd: str, echo: bool = True, then=None, sink: str = "console") -> None:
        link = self.link
        if not link:
            return

        def worker():
            try:
                r = link.command(cmd, timeout=8.0)
                self.q.put(("reply", sink, cmd, r.text, r.ok, echo, then))
            except LinkError as exc:
                self.q.put(("reply", sink, cmd, f"{exc}\n", False, True, None))
        threading.Thread(target=worker, daemon=True).start()

    def refresh_log(self) -> None:
        self.send("log read 64", echo=False, sink="log")

    def refresh_system(self) -> None:
        link = self.link
        if not link:
            return

        def worker():
            parts = []
            for c in ("system info", "system uptime", "mem info", "perf status",
                      "serial status", "timer status", "telemetry status"):
                try:
                    parts.append(f"> {c}\n" + link.command(c, timeout=5.0).text.replace("\r", ""))
                except LinkError as exc:
                    parts.append(f"> {c}\n{exc}\n")
            self.q.put(("system", "\n".join(parts)))
        threading.Thread(target=worker, daemon=True).start()

    # ---- UI thread ----------------------------------------------------------

    def _poll_queue(self) -> None:
        try:
            while True:
                msg = self.q.get_nowait()
                kind = msg[0]
                if kind == "tlm":
                    self._on_tlm(msg[1])
                elif kind == "reply":
                    self._on_reply(*msg[1:])
                elif kind == "system":
                    self.sys_text.delete("1.0", "end")
                    self.sys_text.insert("end", msg[1])
        except queue.Empty:
            pass
        self.root.after(POLL_MS, self._poll_queue)

    def _on_reply(self, sink, cmd, text, ok, echo, then) -> None:
        text = text.replace("\r", "")
        if sink == "log":
            self._show_log(text)
        elif echo:
            self.console.insert("end", f"> {cmd}\n", "cmd")
            self.console.insert("end", text, () if ok else ("err",))
            self.console.see("end")
        if then:
            then()

    def _show_log(self, text: str) -> None:
        self.log_tree.delete(*self.log_tree.get_children())
        for e in reversed(parse_log_table(text)):          # newest first
            self.log_tree.insert("", "end", tags=(e.level,), values=(
                e.seq, e.boot, f"{e.time_ms / 1000:.3f} s", e.level, e.source, e.event,
                f"{e.value} (0x{e.value:X})"))

    def _on_tlm(self, t: Telemetry) -> None:
        if self.last_seq is not None and t.seq != self.last_seq + 1:
            self.lost += max(t.seq - self.last_seq - 1, 0)
        prev_log = self.last_tlm_log if hasattr(self, "last_tlm_log") else None
        self.last_seq = t.seq
        self.last_tlm_log = t.log_total

        s = t.uptime_ms // 1000
        self.tiles["uptime"].set(f"{s // 3600:d}:{s // 60 % 60:02d}:{s % 60:02d}")
        self.tiles["cpu"].set(f"{t.cpu_load:.1f} %", WARN if t.cpu_load > 80 else FG)
        self.tiles["stack"].set(f"{t.stack_peak} B")
        self.tiles["loop"].set(f"{t.loop_max_us / 1000:.1f} ms",
                               WARN if t.loop_max_us > 100000 else FG)
        self.tiles["uart"].set(str(t.uart_errors), WARN if t.uart_errors else FG)
        self.tiles["log"].set(f"{t.log_warn} / {t.log_error}",
                              ERR if t.log_error else (WARN if t.log_warn else FG))
        self.tiles["late"].set(str(t.tim6_late), WARN if t.tim6_late else FG)

        self.c_cpu.push(t.cpu_load)
        self.c_temp.push(t.temp_c)
        if t.vdda_mv is not None:
            self.tiles["vdda"].set(f"{t.vdda_mv / 1000:.3f} V",
                                   WARN if not 3000 <= t.vdda_mv <= 3600 else FG)
        self.c_press.push(t.sim_pressure_hpa)
        self.c_vib.push(t.sim_vib_mg)

        if prev_log is not None and t.log_total != prev_log and self.auto_log.get():
            self.refresh_log()                          # new events on the board

    def _tick(self) -> None:
        link = self.link
        if link:
            age = time.monotonic() - link.last_tlm_time if link.last_tlm else None
            txt = f"connected  |  telemetry {link.tlm_ok} ok, {link.tlm_bad} bad, {self.lost} lost"
            if age is not None:
                txt += f"  |  last {age:.1f} s ago"
            stale = age is None or age > 3 * max(int(self.period_var.get() or 500), 200) / 1000
            self.status.config(text=txt, fg=WARN if stale or link.tlm_bad else OK)
        self.root.after(1000, self._tick)


def run(port: str | None = None, period_ms: int = 500, autoconnect: bool = True,
        screenshot_after: float | None = None) -> None:
    root = tk.Tk()
    app = Dashboard(root, port, period_ms)
    if autoconnect and app.port_var.get():
        root.after(200, app.connect)
    if screenshot_after is not None:
        root.after(int(screenshot_after * 1000), app.on_close)
    root.mainloop()

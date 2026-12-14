"""Text protocol spoken by the firmware console (see docs/protocol.md).

Everything here is pure parsing, no I/O, so it can be unit-tested
without a board.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, fields

PROMPT = "STM32> "

# Field order of $TLM version 1, after "$TLM,<ver>". Append-only.
TLM_FIELDS_V1 = (
    "seq",
    "uptime_ms",
    "cpu_load_pm",      # CPU load in per mille
    "stack_peak",       # bytes
    "loop_max_us",
    "rx_bytes",
    "tx_bytes",
    "uart_errors",      # overrun + framing + noise + parity + dropped + DMA
    "log_total",
    "log_warn",
    "log_error",
    "tim6_late",
    "tim6_ticks",
    "temp_cc",          # centi-degrees C: die temperature MEASURED (fw >= 1.1),
                        # simulated before
    "sim_pressure_pa",  # SIMULATED
    "sim_vib_mg",       # SIMULATED, RMS
    "vdda_mv",          # MEASURED supply voltage, fw >= 1.1 (optional)
)
TLM_REQUIRED = len(TLM_FIELDS_V1) - 1     # fw 1.0 lines end before vdda_mv


class ProtocolError(ValueError):
    pass


@dataclass(frozen=True)
class Telemetry:
    version: int
    seq: int
    uptime_ms: int
    cpu_load_pm: int
    stack_peak: int
    loop_max_us: int
    rx_bytes: int
    tx_bytes: int
    uart_errors: int
    log_total: int
    log_warn: int
    log_error: int
    tim6_late: int
    tim6_ticks: int
    temp_cc: int
    sim_pressure_pa: int
    sim_vib_mg: int
    vdda_mv: int | None = None

    @property
    def cpu_load(self) -> float:
        return self.cpu_load_pm / 10.0

    @property
    def temp_c(self) -> float:
        return self.temp_cc / 100.0

    @property
    def sim_pressure_hpa(self) -> float:
        return self.sim_pressure_pa / 100.0

    def as_dict(self) -> dict:
        return {f.name: getattr(self, f.name) for f in fields(self)}


def nmea_checksum(body: str) -> int:
    """XOR of all characters (the part between '$' and '*')."""
    cs = 0
    for ch in body.encode("ascii"):
        cs ^= ch
    return cs


def parse_telemetry(line: str) -> Telemetry:
    """Parse one '$TLM,...*XX' line. Text before '$' (e.g. a prompt) and
    trailing CR/LF are ignored. Raises ProtocolError on any problem."""
    start = line.find("$TLM,")
    if start < 0:
        raise ProtocolError("not a $TLM line")
    line = line[start:].strip()
    star = line.rfind("*")
    if star < 0 or len(line) != star + 3:
        raise ProtocolError("missing checksum")
    body = line[1:star]
    try:
        expected = int(line[star + 1:], 16)
    except ValueError as exc:
        raise ProtocolError("bad checksum digits") from exc
    actual = nmea_checksum(body)
    if actual != expected:
        raise ProtocolError(f"checksum mismatch: got {actual:02X}, line says {expected:02X}")

    parts = body.split(",")
    try:
        values = [int(p) for p in parts[1:]]
    except ValueError as exc:
        raise ProtocolError("non-numeric field") from exc
    version = values[0]
    if version != 1:
        raise ProtocolError(f"unsupported telemetry version {version}")
    data = values[1:]
    if len(data) < TLM_REQUIRED:
        raise ProtocolError(f"expected {TLM_REQUIRED} fields, got {len(data)}")
    # Extra trailing fields from a newer firmware are ignored (append-only).
    return Telemetry(version, *data[: len(TLM_FIELDS_V1)])


_ERR_RE = re.compile(r"^ERR (\d+): (.*)$", re.MULTILINE)


def parse_error(text: str) -> tuple[int, str] | None:
    """Return (code, message) if the response contains an ERR line."""
    m = _ERR_RE.search(text)
    return (int(m.group(1)), m.group(2).strip()) if m else None


@dataclass(frozen=True)
class LogEntry:
    seq: int
    boot: int
    time_ms: int
    level: str
    source: str
    event: str
    value: int


_LOG_RE = re.compile(
    r"^\s*(\d+)\s+(\d+)\s+(\d+)\s+(INFO|WARN|ERR)\s+(\S+)\s+(\S+)\s+0x([0-9A-Fa-f]{8})"
)


def parse_log_table(text: str) -> list[LogEntry]:
    """Parse the table printed by 'log read' / 'log saved'."""
    out = []
    for line in text.splitlines():
        m = _LOG_RE.match(line)
        if m:
            out.append(LogEntry(int(m.group(1)), int(m.group(2)), int(m.group(3)),
                                m.group(4), m.group(5), m.group(6), int(m.group(7), 16)))
    return out


def extract_response(stream: str, command: str) -> str | None:
    """Find the reply to `command` in console output.

    The firmware echoes the command, prints the reply, then the prompt:
        <command>\\r\\n<reply...>STM32>
    Returns the reply text, or None if it is not complete yet.
    """
    echo = command + "\r\n"
    i = stream.find(echo)
    if i < 0:
        return None
    body_start = i + len(echo)
    # The reply ends at a prompt at the start of a line.
    j = stream.find(PROMPT, body_start)
    while j >= 0:
        if j == body_start or stream[j - 1] == "\n":
            return stream[body_start:j]
        j = stream.find(PROMPT, j + 1)
    return None

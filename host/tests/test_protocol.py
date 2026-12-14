"""Unit tests for the protocol parser and the link's stream handling.

    cd host
    python -m unittest -v
"""

import threading
import time
import unittest

from stm32mon.link import Link, LinkError
from stm32mon.protocol import (
    PROMPT, ProtocolError, extract_response, nmea_checksum, parse_error,
    parse_log_table, parse_telemetry,
)

# Captured from the board (firmware v0.7.0).
REAL_TLM = "$TLM,1,0,3933,6,828,161,26,509,0,2,0,0,0,393,2561,101338,35*7D"
REAL_TLM_STREAM = "STM32> \r$TLM,1,6,7379,8,1032,266,61,1140,0,3,1,0,0,737,2611,101341,241*49\r"


def make_tlm(values, version=1):
    body = "TLM," + ",".join(str(v) for v in [version] + list(values))
    return f"${body}*{nmea_checksum(body):02X}"


class TelemetryTests(unittest.TestCase):
    def test_real_line(self):
        t = parse_telemetry(REAL_TLM)
        self.assertEqual(t.seq, 0)
        self.assertEqual(t.uptime_ms, 3933)
        self.assertEqual(t.stack_peak, 828)
        self.assertEqual(t.temp_cc, 2561)
        self.assertAlmostEqual(t.temp_c, 25.61)
        self.assertEqual(t.sim_pressure_pa, 101338)
        self.assertEqual(t.sim_vib_mg, 35)
        self.assertAlmostEqual(t.cpu_load, 0.6)
        self.assertIsNone(t.vdda_mv)                    # fw 1.0 line: no VDDA field

    def test_real_line_fw_1_1(self):
        # Captured from the board (firmware v1.1.0): measured die temperature + VDDA.
        t = parse_telemetry("$TLM,1,0,3900,54,832,75708,16,367,0,2,0,0,0,389,3278,101339,35,3319*67")
        self.assertAlmostEqual(t.temp_c, 32.78)
        self.assertEqual(t.vdda_mv, 3319)
        self.assertEqual(t.sim_vib_mg, 35)

    def test_prompt_before_line_is_ignored(self):
        t = parse_telemetry(REAL_TLM_STREAM)
        self.assertEqual(t.seq, 6)
        self.assertEqual(t.sim_vib_mg, 241)
        self.assertEqual(t.log_warn, 1)

    def test_checksum_mismatch(self):
        bad = REAL_TLM.replace(",35*", ",36*")
        with self.assertRaises(ProtocolError):
            parse_telemetry(bad)

    def test_missing_checksum(self):
        with self.assertRaises(ProtocolError):
            parse_telemetry(REAL_TLM.split("*")[0])

    def test_wrong_version(self):
        with self.assertRaises(ProtocolError):
            parse_telemetry(make_tlm(range(16), version=2))

    def test_too_few_fields(self):
        with self.assertRaises(ProtocolError):
            parse_telemetry(make_tlm(range(10)))

    def test_extra_fields_are_ignored(self):
        t = parse_telemetry(make_tlm(list(range(16)) + [99, 98]))
        self.assertEqual(t.sim_vib_mg, 15)

    def test_negative_temperature(self):
        values = list(range(16))
        values[13] = -512
        self.assertAlmostEqual(parse_telemetry(make_tlm(values)).temp_c, -5.12)


class ReplyParsingTests(unittest.TestCase):
    def test_error_line(self):
        self.assertEqual(parse_error("ERR 3: count must be 1..64\r\n"), (3, "count must be 1..64"))
        self.assertIsNone(parse_error("LED on\r\n"))

    def test_extract_response(self):
        stream = "junk\r\nsystem uptime\r\nUptime 0 d 00:00:05.000 (5 s), boot #1\r\n" + PROMPT
        self.assertEqual(extract_response(stream, "system uptime"),
                         "Uptime 0 d 00:00:05.000 (5 s), boot #1\r\n")

    def test_extract_response_incomplete(self):
        self.assertIsNone(extract_response("system uptime\r\nUptime 0 d", "system uptime"))

    def test_prompt_inside_text_does_not_end_reply(self):
        stream = "debug echo STM32>\r\n1 argument(s): [STM32>]\r\n" + PROMPT
        self.assertEqual(extract_response(stream, "debug echo STM32>"),
                         "1 argument(s): [STM32>]\r\n")

    def test_log_table(self):
        text = ("  seq boot    time_ms lvl  source event          value\r\n"
                "    0    1          0 INFO system boot           0x00000001 (1)\r\n"
                "    2    1       7000 WARN sim    sim_vib_high   0x000000F1 (241)\r\n")
        rows = parse_log_table(text)
        self.assertEqual(len(rows), 2)
        self.assertEqual(rows[1].event, "sim_vib_high")
        self.assertEqual(rows[1].value, 241)
        self.assertEqual(rows[1].level, "WARN")


class FakeBoard:
    """Stands in for serial.Serial: echoes commands and replies like the
    firmware, and can inject telemetry lines at awkward moments."""

    def __init__(self, *args, **kwargs):
        self.out = bytearray()
        self.lock = threading.Lock()
        self.replies = {"system uptime": "Uptime 0 d 00:00:05.000 (5 s), boot #1\r\n",
                        "led blink 1": "ERR 3: period_ms must be 50..5000\r\n"}
        self.tlm_before_echo = False
        self.silent = False

    def _push(self, s):
        with self.lock:
            self.out += s.encode()

    @property
    def in_waiting(self):
        return len(self.out)

    def read(self, n):
        time.sleep(0.002)
        with self.lock:
            data = bytes(self.out[:n])
            del self.out[:n]
        return data

    def write(self, data):
        cmd = data.decode().rstrip("\r")
        if self.silent:
            return
        if self.tlm_before_echo:
            # telemetry printed over the idle prompt just before the command arrives
            self._push("\r" + REAL_TLM + "\r\n" + PROMPT)
        for ch in cmd:                       # echo arrives byte by byte
            self._push(ch)
        self._push("\r\n" + self.replies.get(cmd, "") + PROMPT)
        self._push("\r" + REAL_TLM + "\r\n" + PROMPT)   # and once more afterwards

    def close(self):
        pass


class LinkTests(unittest.TestCase):
    def setUp(self):
        self.board = FakeBoard()
        self.tlm = []
        self.link = Link("FAKE", on_telemetry=self.tlm.append,
                         serial_factory=lambda *a, **k: self.board)

    def tearDown(self):
        self.link.close()

    def test_command_reply(self):
        r = self.link.command("system uptime", timeout=2)
        self.assertTrue(r.ok)
        self.assertIn("boot #1", r.text)
        self.assertNotIn("$TLM", r.text)

    def test_error_reply(self):
        r = self.link.command("led blink 1", timeout=2)
        self.assertFalse(r.ok)
        self.assertEqual(r.error[0], 3)

    def test_telemetry_interleaved(self):
        self.board.tlm_before_echo = True
        r = self.link.command("system uptime", timeout=2)
        self.assertEqual(r.text, self.board.replies["system uptime"])
        time.sleep(0.1)
        self.assertGreaterEqual(len(self.tlm), 2)
        self.assertEqual(self.link.tlm_bad, 0)

    def test_split_reads(self):
        self.link.feed("STM32> \r$TLM,1,0,3933,6,828,161,26,5")
        self.assertEqual(len(self.tlm), 0)
        self.link.feed("09,0,2,0,0,0,393,2561,101338,35*7D\r\n")
        self.assertEqual(len(self.tlm), 1)

    def test_corrupt_telemetry_counted(self):
        self.link.feed("\r" + REAL_TLM.replace("*7D", "*00") + "\r\n")
        self.assertEqual(self.link.tlm_bad, 1)
        self.assertEqual(len(self.tlm), 0)

    def test_timeout(self):
        self.board.silent = True
        with self.assertRaises(LinkError):
            self.link.command("system uptime", timeout=0.3)


if __name__ == "__main__":
    unittest.main()

"""Tests for the laptop app, no board needed:
    .venv/bin/python -m unittest discover host
"""

import json
import queue
import threading
import time
import unittest

import serial

import shock_host as sh


class ParseLine(unittest.TestCase):
    def test_message(self):
        msg = sh.parse_line(b'{"type":"status","state":"armed","uptime_ms":1500}')
        self.assertEqual(msg, {"type": "status", "state": "armed", "uptime_ms": 1500})

    def test_debug_text_before_the_message(self):
        # Seen in Wokwi: debug printf output running into a JSON line
        msg = sh.parse_line(b'CAPTURED peak 837 mg{"type":"event","kind":"tip","t_ms":5,"peak_mg":837}')
        self.assertEqual(msg["kind"], "tip")

    def test_lines_without_a_message(self):
        for line in (b"", b"I (332) boot: Loaded app", b'{"type":"status","sta',
                     b"{not json}", b'{"cmd":"arm"}', b"[1,2]"):
            self.assertIsNone(sh.parse_line(line), line)

    def test_bad_bytes_do_not_raise(self):
        self.assertIsNone(sh.parse_line(b'\xff\xfe{"type"\xff}'))


class SplitLines(unittest.TestCase):
    def test_crlf_and_lf(self):
        s = sh.LineSplitter()
        self.assertEqual(s.feed(b"one\r\ntwo\nthr"), [b"one", b"two"])
        self.assertEqual(s.feed(b"ee\r\n"), [b"three"])

    def test_line_split_across_reads(self):
        s = sh.LineSplitter()
        line = b'{"type":"window","mg":[' + b"1000," * 399 + b"1000]}"
        got = []
        for i in range(0, len(line), 7):
            got += s.feed(line[i:i + 7])
        got += s.feed(b"\r\n")
        self.assertEqual(got, [line])

    def test_overlong_line_dropped_and_next_line_survives(self):
        s = sh.LineSplitter()
        self.assertEqual(s.feed(b"x" * (sh.MAX_LINE + 1)), [])
        self.assertEqual(s.feed(b"x" * 100 + b"\nnext\n"), [b"next"])


class ParseCommand(unittest.TestCase):
    def test_simple_commands(self):
        for cmd in ("arm", "reset", "status"):
            self.assertEqual(sh.parse_command(cmd), {"cmd": cmd})
        self.assertEqual(sh.parse_command("  ARM "), {"cmd": "arm"})

    def test_set(self):
        self.assertEqual(sh.parse_command("set impact_mg 3000"),
                         {"cmd": "set", "param": "impact_mg", "value": 3000})

    def test_negative_values_go_to_the_board(self):
        # The board decides what values it accepts, and acks false
        self.assertEqual(sh.parse_command("set tilt_deg -5")["value"], -5)

    def test_overload(self):
        self.assertEqual(sh.parse_command("overload on"), {"cmd": "overload", "value": 1})
        self.assertEqual(sh.parse_command("overload OFF"), {"cmd": "overload", "value": 0})
        for text in ("overload", "overload 1", "overload on now"):
            with self.assertRaises(ValueError, msg=text):
                sh.parse_command(text)

    def test_empty_line(self):
        self.assertIsNone(sh.parse_command("   "))

    def test_rejected(self):
        for text in ("fire", "arm now", "set", "set impact_mg", "set speed 5",
                     "set impact_mg lots", "set impact_mg 2.5", "set impact_mg 1 2"):
            with self.assertRaises(ValueError, msg=text):
                sh.parse_command(text)


STATS = {
    "type": "stats", "uptime_ms": 10000, "period_ms": 5000, "overload": True,
    "tasks": [{"name": "IDLE0", "cpu": 6.0, "stack_free": 600},
              {"name": "sampling", "cpu": 3.2, "stack_free": 1840},
              {"name": "hog0", "cpu": 90.8, "stack_free": 1500},
              {"name": "IDLE1", "cpu": 4.0, "stack_free": 600}],
    "sampling": {"period_min_us": 4999, "period_max_us": 5019, "wake_max_us": 37,
                 "work_max_us": 1250, "overruns": 0, "drops": 0, "i2c_errors": 0,
                 "alarm_last_us": 85, "alarm_max_us": 240},
    "cmds": {"ok": 3, "bad": 1, "dropped": 0},
}


class Stats(unittest.TestCase):
    def test_cpu_load_from_the_idle_tasks(self):
        self.assertAlmostEqual(sh.cpu_load(STATS), 95.0)

    def test_cpu_load_without_idle_tasks(self):
        self.assertIsNone(sh.cpu_load({"tasks": []}))

    def test_table_lists_the_busiest_task_first(self):
        text = sh.format_stats(STATS)
        rows = [line.split()[0] for line in text.splitlines()[2:6]]
        self.assertEqual(rows, ["hog0", "IDLE0", "IDLE1", "sampling"])
        self.assertIn("overload test ON", text)
        self.assertIn("CPU load 95.0 %", text)
        self.assertIn("overruns 0", text)
        self.assertIn("alarm decision to LED: last 85 us, max 240 us", text)

    def test_incomplete_stats_raise(self):
        # App.handle turns this into "ignored a malformed stats message"
        with self.assertRaises(KeyError):
            sh.format_stats({"type": "stats", "tasks": []})


class Encode(unittest.TestCase):
    def test_compact_single_line(self):
        self.assertEqual(sh.encode({"cmd": "arm"}), b'{"cmd":"arm"}\n')

    def test_longest_command_fits_the_board_buffer(self):
        # PROTO_LINE_MAX in include/host_proto.h is 128
        line = sh.encode(sh.parse_command("set freefall_mg -2147483648"))
        self.assertLessEqual(len(line) - 1, 128)


# ---- Reconnecting --------------------------------------------------------

class FakePort:
    """Gives the scripted chunks to read(), then raises if fail_after is set,
    or else idles like a quiet port."""

    def __init__(self, chunks, fail_after=False):
        self.chunks = list(chunks)
        self.fail_after = fail_after
        self.written = b""
        self.in_waiting = 0
        self.closed = False

    def read(self, n):
        if self.chunks:
            return self.chunks.pop(0)
        if self.fail_after:
            raise serial.SerialException("device unplugged")
        time.sleep(0.01)
        return b""

    def write(self, data):
        self.written += data

    def close(self):
        self.closed = True


class ScriptedLink(sh.Link):
    """A link whose open() follows a script: an exception or a FakePort."""

    def __init__(self, script, rx):
        super().__init__("fake://", rx)
        self.script = list(script)

    def open(self):
        step = self.script.pop(0) if self.script else serial.SerialException("gone")
        if isinstance(step, Exception):
            raise step
        return step


class Reconnect(unittest.TestCase):
    def setUp(self):
        self.saved_retry = sh.RETRY_S
        sh.RETRY_S = 0.01

    def tearDown(self):
        sh.RETRY_S = self.saved_retry

    def events(self, rx, until, timeout=2.0):
        """Collect (kind, data) from rx until one has kind until."""
        got, end = [], time.monotonic() + timeout
        while time.monotonic() < end:
            try:
                got.append(rx.get(timeout=0.05))
            except queue.Empty:
                continue
            if got[-1][0] == until:
                return got
        self.fail(f"no {until} event; got {got}")

    def test_retries_until_the_port_opens_then_after_an_unplug(self):
        status = b'{"type":"status","state":"armed","uptime_ms":1}\r\n'
        first = FakePort([b"boot log\r\n", status], fail_after=True)
        second = FakePort([status])
        rx = queue.Queue()
        link = ScriptedLink([serial.SerialException("no such port"),
                             serial.SerialException("no such port"),
                             first,
                             serial.SerialException("no such port"),
                             second], rx)
        link.start()
        try:
            got = self.events(rx, "up")
            self.assertEqual([k for k, _ in got], ["down", "up"])  # failure reported once

            got = self.events(rx, "down")
            self.assertEqual([k for k, _ in got], ["text", "msg", "down"])
            self.assertEqual(got[1][1]["state"], "armed")
            self.assertIn("unplugged", got[2][1])
            self.assertTrue(first.closed)
            self.assertFalse(link.send({"cmd": "arm"}))           # nothing open now

            got = self.events(rx, "up")
            self.assertEqual([k for k, _ in got], ["up"])
            self.assertEqual(self.events(rx, "msg")[-1][1]["state"], "armed")
            self.assertTrue(link.send({"cmd": "arm"}))
        finally:
            link.stop()

        # Each connection starts by ending any half line, then asks for status
        hello = b'\n{"cmd":"status"}\n'
        self.assertEqual(first.written, hello)
        self.assertEqual(second.written, hello + b'{"cmd":"arm"}\n')

    def test_stop_ends_the_thread(self):
        rx = queue.Queue()
        link = ScriptedLink([FakePort([])], rx)
        link.start()
        self.events(rx, "up")
        link.stop()
        self.assertFalse(link.thread.is_alive())


if __name__ == "__main__":
    unittest.main()

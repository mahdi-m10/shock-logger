#!/usr/bin/env python3
"""Shock Logger laptop app (task A3).

Prints the board's state changes, events and command replies, plots the
2 s window around the latest event, and sends commands typed in the
terminal. After an unplug it retries the port every second and asks for a
status once it is back. The protocol is in docs/protocol.md.

    .venv/bin/python host/shock_host.py                           # Wokwi
    .venv/bin/python host/shock_host.py /dev/cu.usbserial-0001    # a real board

Quit with quit, Ctrl-D or Ctrl-C, or by closing the plot window.
Tests: .venv/bin/python -m unittest discover host
"""

import argparse
import json
import queue
import sys
import threading
import time

import serial

DEFAULT_PORT = "rfc2217://localhost:4000"   # Wokwi's serial port, set in wokwi.toml
BAUD = 115200
RETRY_S = 1.0       # how often to retry the port after it fails
STALE_S = 3.0       # the board sends status every second, so this much silence is a problem
MAX_LINE = 8192     # longer than any message: a window line is about 2.5 KB
PARAMS = ("freefall_mg", "impact_mg", "tilt_deg")

HELP = """commands:
  arm                   re-arm after an event, like the button
  reset                 re-arm from any state
  status                print the board's state now
  set <param> <value>   change a threshold: freefall_mg, impact_mg or tilt_deg
  overload on|off       start or stop the overload test (busy tasks on both cores)
  stats                 print the latest CPU, stack and timing figures (sent every 5 s)
  help                  this list
  quit                  exit"""


# ---- Protocol: pure functions, tested in test_shock_host.py --------------

def parse_line(line):
    """Return the message in a line (bytes) as a dict, or None if there is
    none. Reads from the first '{', because debug text can come before it."""
    start = line.find(b"{")
    if start < 0:
        return None
    try:
        msg = json.loads(line[start:].decode("utf-8", "replace"))
    except ValueError:
        return None
    return msg if isinstance(msg, dict) and "type" in msg else None


class LineSplitter:
    """Splits the byte stream from the port into lines without their line
    endings. A line longer than MAX_LINE is dropped, up to its end."""

    def __init__(self):
        self.buf = bytearray()
        self.dropping = False

    def feed(self, data):
        self.buf += data
        lines = []
        while (end := self.buf.find(b"\n")) >= 0:
            line = bytes(self.buf[:end]).rstrip(b"\r")
            del self.buf[:end + 1]
            if self.dropping:
                self.dropping = False        # the end of the overlong line
            else:
                lines.append(line)
        if len(self.buf) > MAX_LINE:
            self.buf.clear()
            self.dropping = True
        return lines


def parse_command(text):
    """Turn a typed command into the message to send. Returns None for an
    empty line. Raises ValueError, with the reason, for anything else that is
    not a command. Threshold values are checked by the board, which acks
    false if it refuses one."""
    words = text.split()
    if not words:
        return None
    cmd, args = words[0].lower(), words[1:]
    if cmd in ("arm", "reset", "status"):
        if args:
            raise ValueError(f"{cmd} takes no arguments")
        return {"cmd": cmd}
    if cmd == "set":
        if len(args) != 2:
            raise ValueError("usage: set <param> <value>")
        param = args[0].lower()
        if param not in PARAMS:
            raise ValueError(f"unknown param {args[0]}: use {', '.join(PARAMS)}")
        try:
            value = int(args[1])
        except ValueError:
            raise ValueError(f"value must be a whole number, not {args[1]}") from None
        return {"cmd": "set", "param": param, "value": value}
    if cmd == "overload":
        if len(args) != 1 or args[0].lower() not in ("on", "off"):
            raise ValueError("usage: overload on|off")
        return {"cmd": "overload", "value": 1 if args[0].lower() == "on" else 0}
    raise ValueError(f"unknown command {words[0]}: type help")


SAMPLING_ERRORS = ("overruns", "drops", "i2c_errors")


def cpu_load(stats):
    """Average load of the two cores in percent, from the idle tasks' share,
    or None if the idle tasks are missing."""
    idle = [t["cpu"] for t in stats["tasks"] if t["name"].startswith("IDLE")]
    if len(idle) != 2:
        return None
    return max(0.0, 100 - sum(idle) / 2)


def format_stats(stats):
    """The stats message as a table for the terminal, busiest task first."""
    s, c = stats["sampling"], stats["cmds"]
    lines = [f"stats over {stats['period_ms'] / 1000:.1f} s, "
             f"overload test {'ON' if stats['overload'] else 'off'}:",
             f"  {'task':<16}{'cpu %':>7}{'stack free (bytes)':>21}"]
    for t in sorted(stats["tasks"], key=lambda t: (-t["cpu"], t["name"])):
        lines.append(f"  {t['name']:<16}{t['cpu']:>7.1f}{t['stack_free']:>21}")
    load = cpu_load(stats)
    if load is not None:
        lines.append(f"  CPU load {load:.1f} % (both cores)")
    lines.append(f"  sampling, last {stats['period_ms'] / 1000:.1f} s: "
                 f"period {s['period_min_us']}-{s['period_max_us']} us, "
                 f"wake max {s['wake_max_us']} us, work max {s['work_max_us']} us")
    lines.append(f"  sampling, since boot: overruns {s['overruns']}, drops {s['drops']}, "
                 f"i2c errors {s['i2c_errors']}")
    lines.append(f"  alarm decision to LED: last {s['alarm_last_us']} us, "
                 f"max {s['alarm_max_us']} us")
    lines.append(f"  commands: {c['ok']} ok, {c['bad']} bad, {c['dropped']} dropped")
    return "\n".join(lines)


def encode(msg):
    """A message as one line of compact JSON, as the board expects."""
    return (json.dumps(msg, separators=(",", ":")) + "\n").encode()


# ---- Serial link ---------------------------------------------------------

class Link:
    """Owns the serial port on a background thread. Puts what it receives on
    the queue rx as (kind, data) pairs:
      ("up", None)     the port opened
      ("down", text)   the port failed or would not open; retrying
      ("msg", dict)    a message from the board
      ("text", bytes)  a line without a message: boot log or debug output
    """

    def __init__(self, url, rx):
        self.url = url
        self.rx = rx
        self.port = None
        self.lock = threading.Lock()     # guards self.port between the threads
        self.stopping = threading.Event()
        self.thread = threading.Thread(target=self.run, daemon=True)

    def start(self):
        self.thread.start()

    def stop(self):
        self.stopping.set()
        self.thread.join(timeout=2)

    def send(self, msg):
        """Send a message. Returns False if the port is not open."""
        with self.lock:
            if self.port is None:
                return False
            try:
                self.port.write(encode(msg))
                return True
            except (serial.SerialException, OSError):
                return False             # the reader thread notices and reconnects

    def open(self):
        port = serial.serial_for_url(self.url, baudrate=BAUD, timeout=0.2,
                                     do_not_open=True)
        port.dtr = False   # with both lines off, the board's auto-reset
        port.rts = False   # circuit leaves it running
        port.open()
        return port

    def run(self):
        reported = False                 # report a failure once, not every second
        while not self.stopping.is_set():
            try:
                port = self.open()
            except (serial.SerialException, OSError, ValueError) as e:
                if not reported:
                    self.rx.put(("down", str(e)))
                    reported = True
                self.stopping.wait(RETRY_S)
                continue

            with self.lock:
                self.port = port
            self.rx.put(("up", None))
            try:
                port.write(b"\n")        # ends any half line left in the board's buffer
                port.write(encode({"cmd": "status"}))
                self.read(port)
                reported = False         # stopping: not a failure
            except (serial.SerialException, OSError) as e:
                self.rx.put(("down", str(e)))
                reported = True
            with self.lock:
                self.port = None
            try:
                port.close()
            except (serial.SerialException, OSError):
                pass
            self.stopping.wait(RETRY_S)

    def read(self, port):
        lines = LineSplitter()
        while not self.stopping.is_set():
            for line in lines.feed(port.read(port.in_waiting or 1)):
                msg = parse_line(line)
                self.rx.put(("msg", msg) if msg else ("text", line))


# ---- App: terminal and plot ----------------------------------------------

def log(text):
    print(time.strftime("%H:%M:%S"), text, flush=True)


class App:
    def __init__(self, url, verbose):
        import matplotlib.pyplot as plt  # here, so the tests need no display
        self.plt = plt
        self.url = url
        self.verbose = verbose
        self.rx = queue.Queue()
        self.link = Link(url, self.rx)
        self.quitting = threading.Event()

        self.connected = False
        self.state = None                # board state from the latest status
        self.uptime_ms = 0
        self.last_rx = 0.0               # time.monotonic() of the latest message
        self.want_status = False         # print the next status: it answers a status command
        self.last_event = None
        self.last_stats = None

        self.fig, self.ax = plt.subplots(figsize=(9, 4.5))
        self.fig.canvas.manager.set_window_title("Shock Logger")
        self.ax.set_xlabel("time from trigger (ms)")
        self.ax.set_ylabel("total acceleration (mg)")
        self.ax.axvline(0, color="grey", linestyle="--", linewidth=1)
        self.ax.axhline(1000, color="grey", linestyle=":", linewidth=1)   # 1 g: still
        (self.trace,) = self.ax.plot([], [], linewidth=1.2)
        self.ax.set_title("waiting for an event")
        self.ax.set_xlim(-1000, 1000)
        self.ax.set_ylim(0, 3000)
        self.ax.grid(True, alpha=0.3)
        self.fig.subplots_adjust(bottom=0.18)                              # room for the footer
        self.status_text = self.fig.text(0.01, 0.01, "", fontsize=9, color="dimgrey")

    # Messages from the board

    def handle(self, kind, data):
        if kind == "up":
            self.connected = True
            self.last_rx = time.monotonic()
            log(f"connected to {self.url}")
        elif kind == "down":
            if self.connected:
                log(f"disconnected ({data}); retrying every {RETRY_S:g} s")
            else:
                log(f"cannot open {self.url} ({data}); retrying every {RETRY_S:g} s")
            self.connected = False
        elif kind == "text":
            if self.verbose and data.strip():
                log("board: " + data.decode("utf-8", "replace"))
        elif kind == "msg":
            self.last_rx = time.monotonic()
            handler = getattr(self, "on_" + str(data.get("type")), None)
            if handler:
                try:
                    handler(data)
                except (KeyError, TypeError, ValueError):
                    log(f"ignored a malformed {data.get('type')} message")

    def on_status(self, m):
        if m["state"] != self.state:
            log(f"state: {m['state']}")
        elif self.want_status:
            log(f"state: {m['state']}, board up {m['uptime_ms'] / 1000:.1f} s")
        self.want_status = False
        self.state = m["state"]
        self.uptime_ms = m["uptime_ms"]

    def on_event(self, m):
        self.last_event = m
        log(f"EVENT {m['kind'].upper()} at board time {m['t_ms'] / 1000:.3f} s, "
            f"peak {m['peak_mg']} mg")

    def on_window(self, m):
        mg, pre, rate = m["mg"], m["pre"], m["rate_hz"]
        x = [(i - pre) * 1000 / rate for i in range(len(mg))]
        self.trace.set_data(x, mg)
        self.ax.set_xlim(x[0], x[-1])
        self.ax.set_ylim(0, max(max(mg) * 1.1, 1500))
        e = self.last_event
        if e and e["t_ms"] == m["t_ms"]:
            self.ax.set_title(f"{e['kind']} at {e['t_ms'] / 1000:.3f} s, peak {e['peak_mg']} mg")
        else:
            self.ax.set_title(f"window at {m['t_ms'] / 1000:.3f} s")
        log(f"window plotted: {len(mg)} samples")

    def on_stats(self, m):
        format_stats(m)                  # check it is complete before keeping it
        prev = self.last_stats
        if prev is not None and m["uptime_ms"] >= prev["uptime_ms"]:   # same boot
            for key in SAMPLING_ERRORS:
                if m["sampling"][key] > prev["sampling"][key]:
                    log(f"WARNING: sampling {key} went from {prev['sampling'][key]} "
                        f"to {m['sampling'][key]}")
        if m["overload"] != (prev["overload"] if prev else False):
            log(f"overload test {'ON' if m['overload'] else 'off'}")
        self.last_stats = m

    def on_ack(self, m):
        if m["cmd"] == "?":
            log("board could not read a command line")   # e.g. a half line from before a reconnect
        elif m["cmd"] == "status" and m["ok"]:
            pass                                         # the status message that follows is the answer
        else:
            log(f"{m['cmd']}: {'ok' if m['ok'] else 'REJECTED by the board'}")

    def footer(self):
        if not self.connected:
            return f"not connected: retrying {self.url} every {RETRY_S:g} s"
        silent = time.monotonic() - self.last_rx
        if silent > STALE_S:
            return f"connected to {self.url}, but no data for {silent:.0f} s"
        text = f"connected to {self.url} · {self.state or '?'} · board up {self.uptime_ms / 1000:.0f} s"
        load = cpu_load(self.last_stats) if self.last_stats else None
        if load is not None:
            text += f" · CPU {load:.0f} %"
            if self.last_stats["overload"]:
                text += " (overload test on)"
        return text

    # Commands from the terminal

    def read_terminal(self):
        for text in sys.stdin:
            text = text.strip()
            if text.lower() in ("quit", "exit"):
                break
            if text.lower() == "help":
                print(HELP, flush=True)
                continue
            if text.lower() == "stats":
                print(format_stats(self.last_stats) if self.last_stats
                      else "no stats yet: the board sends them every 5 s", flush=True)
                continue
            try:
                msg = parse_command(text)
            except ValueError as e:
                print(e, flush=True)
                continue
            if msg is None:
                continue
            if msg["cmd"] == "status":
                self.want_status = True
            if not self.link.send(msg):
                log("not connected: command not sent")
        self.quitting.set()

    def run(self):
        print(HELP, flush=True)
        self.link.start()
        threading.Thread(target=self.read_terminal, daemon=True).start()
        self.plt.show(block=False)
        try:
            while not self.quitting.is_set() and self.plt.fignum_exists(self.fig.number):
                while True:
                    try:
                        self.handle(*self.rx.get_nowait())
                    except queue.Empty:
                        break
                self.status_text.set_text(self.footer())
                self.fig.canvas.draw_idle()
                # Not plt.pause, which raises the window over the terminal each time
                self.fig.canvas.start_event_loop(0.1)
        except KeyboardInterrupt:
            pass
        self.link.stop()


def main():
    ap = argparse.ArgumentParser(description="Shock Logger laptop app")
    ap.add_argument("port", nargs="?", default=DEFAULT_PORT,
                    help=f"serial port or pyserial URL (default {DEFAULT_PORT}, Wokwi)")
    ap.add_argument("-v", "--verbose", action="store_true",
                    help="also print the board's non-JSON lines (boot log, debug output)")
    args = ap.parse_args()
    App(args.port, args.verbose).run()


if __name__ == "__main__":
    main()

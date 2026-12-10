#!/usr/bin/env python3
"""Exercise a real R1 over the factory CP serial console (requires pyserial)."""

import argparse
import math
import re
import secrets
import statistics
import time
from datetime import datetime, timezone
from pathlib import Path

import serial

FAULT = re.compile(rb"\bpanic\b|assertion failed|\bhard\s*fault\b", re.I)
BANNER = b"NuttShell (NSH)"
AP_START = b"reset_cpu1_core at:"


def validate_boot(data):
    if FAULT.search(data) or data.count(AP_START) != 1 or data.count(BANNER) != 1:
        raise RuntimeError("fault or multiple AP starts during a software reset")


class Bench:
    def __init__(self, port, raw, events):
        self.port, self.raw, self.events = port, raw, events
        self.origin = time.monotonic()
        self.partial = b""
        self.points = []

    def log(self, message):
        print(f"{time.monotonic() - self.origin:.3f} {message}",
              file=self.events, flush=True)

    def send(self, cmd):
        self.log("TX " + cmd)
        self.port.write((cmd + "\r\n").encode("ascii"))
        self.port.flush()

    def until(self, pattern, timeout, *, check_reset=True):
        end = time.monotonic() + timeout
        buf = bytearray()
        while time.monotonic() < end:
            first = self.port.read(1)
            if not first:
                continue
            chunk = first + self.port.read(self.port.in_waiting)
            self.raw.write(chunk)
            buf.extend(chunk)
            lines = (self.partial + chunk).split(b"\n")
            self.partial = lines.pop()
            for line in lines:
                pos = line.find(b"PERF,")
                if pos >= 0:
                    value = line[pos:].strip().decode("ascii", "replace")
                    self.points.append((time.monotonic(), value))
                    self.log(value)
            if FAULT.search(buf) or (check_reset and (BANNER in buf or AP_START in buf)):
                raise RuntimeError("unexpected reset or kernel fault; see console.uart")
            if re.search(pattern, buf, re.S):
                return bytes(buf)
        raise TimeoutError(f"missing {pattern!r}; last UART bytes: {buf[-500:]!r}")

    def command(self, cmd, output, timeout=12):
        self.send("cpu1 " + cmd)
        return self.until(output + rb".*?nsh> ", timeout)

    def alive(self):
        token = "PB-" + secrets.token_hex(6)
        # Only an independent output line counts (not either console's echo).
        self.command("echo " + token, rb"(?:\r|\n)" + token.encode() + rb"\r?\n")
        self.log("RX standalone echo " + token + " + nsh>")

    def boots(self, count):
        host, ap = [], []
        for i in range(count):
            start = time.monotonic()
            self.send("reset")
            data = self.until(rb"reset_cpu1_core at:.*?NuttShell \(NSH\).*?nsh> ",
                              20, check_reset=False)
            host.append((time.monotonic() - start) * 1000)
            validate_boot(data)
            data = self.command("perfbench boot", rb"PERF,boot,result,0,errno,finished")
            ap.append(float(re.search(rb"PERF,boot,ap_to_prompt,([\d.]+),ms,", data)[1]))
            self.log(f"PERF,boot,reset_to_uart_prompt,{host[-1]:.3f},ms,"
                     f"software_reset;sample={i + 1}")
        metrics = {}
        for path, values in [("ap_systick_to_prompt_tx", ap), ("cp_reset_to_uart", host)]:
            if values:
                for metric, fn in [("median", statistics.median), ("max", max)]:
                    key = f"boot,{metric},ms,{path}"
                    metrics[key] = fn(values)
                    self.log(f"PERF,boot,{metric},{fn(values):.3f},ms,{path};n={count}")
        return metrics

    def uptime(self):
        data = self.command("cat /proc/uptime", rb"[\r\n] *\d+\.\d+\r?\n")
        value = float(re.search(rb"[\r\n] *(\d+\.\d+)\r?\n", data)[1])
        self.log(f"RX /proc/uptime {value:.2f} s + nsh>")
        return value

    def run(self, seconds):
        before = self.uptime()
        start = time.monotonic()
        self.points.clear()
        data = self.command(f"perfbench all {seconds}", rb"PERF,all,result,\d+,errno,finished",
                            seconds * 1.1 + 90)
        if b"PERF,all,result,0,errno,finished" not in data:
            raise RuntimeError("perfbench returned an error; see events.txt")
        metrics, wall = measurements(self.points, seconds)
        self.log(f"PERF,mem,observed_wall,{wall:.3f},s,host_monotonic")
        after = self.uptime()
        host_elapsed = time.monotonic() - start
        if abs(after - before - host_elapsed) > max(3, host_elapsed * 0.01):
            raise RuntimeError("board uptime disagrees with the host monotonic clock")
        self.command("ps", rb"nsh_main")
        self.command("free", rb"Umem")
        self.alive()
        return metrics


def measurements(points, seconds):
    """Validate one board-side 'all' response, independent of USB chunking."""
    metrics, checks, curve = {}, {}, []
    for timestamp, line in points:
        prefix, case, measure, value, unit, condition = line.split(",", 5)
        value = float(value)
        if prefix != "PERF" or not math.isfinite(value) or value < 0:
            raise ValueError(f"invalid measurement: {line}")
        fields = dict(f.split("=", 1) for f in condition.split(";") if "=" in f)
        if case == "mem" and measure == "max_free":
            ms, phase = int(fields["t_ms"]), fields["phase"]
            curve.append((phase, ms, timestamp))
            condition = f"minute={ms // 60000:02d}" if phase == "loaded" else phase
        elif case == "sched":
            nworkers = int(fields["workers"])
            if int(fields["n"]) != 128 * (nworkers if measure.startswith("wake_") else 1):
                raise ValueError(f"wrong scheduler sample count: {line}")
        elif case == "mem" and measure == "alloc_mean" and int(fields["n"]) < 1:
            raise ValueError(f"missing allocator samples: {line}")
        # n is the sample count, not a test condition.
        condition = ";".join(f for f in condition.split(";") if not f.startswith("n="))
        key = f"{case},{measure},{unit},{condition}"
        target = (checks if case in ("all", "boot", "clock") or measure == "tested"
                  else metrics)
        if key in target:
            raise ValueError(f"duplicate measurement: {key}")
        target[key] = value

    expected = {f"sched,{s}_{m},us,workers={n}" for s in ("wake", "period_late")
                for m in ("mean", "p99", "max") for n in (1, 2, 4, 8)}
    expected |= {f"mem,alloc_{m},us,bytes={16 << k}"
                 for m in ("mean", "max") for k in range(10)}
    expected |= {f"mem,max_free,B,minute={i:02d}" for i in range(1, seconds // 60 + 1)}
    expected |= {"copy,bandwidth,MB/s,sram_to_sram;bytes=4096;copies=4096",
                 "mem,max_free,B,start", "mem,max_free,B,released"}
    if metrics.keys() != expected:
        raise RuntimeError(f"incomplete measurement set: {expected ^ metrics.keys()}")
    if (checks.get("all,result,errno,finished") != 0 or
            checks.get("boot,ap_to_prompt,ms,systick_start_to_first_prompt_tx", 0) <= 0 or
            not 0 < checks.get("clock,min_read_step,cycles,reads=256", 0) <= 48000 or
            not 95000 <= checks.get("clock,busy_reference,us,systick_window_us=100000", 0) <= 105000 or
            any(checks.get(f"copy,tested,bool,{path};unverified") != 0
                for path in ("sram_to_psram", "psram_to_psram"))):
        raise RuntimeError(f"invalid clock, boot, PSRAM status or final result: {checks}")
    if ([phase for phase, _, _ in curve] !=
            ["start"] + ["loaded"] * (seconds // 60) + ["released"] or
            curve[0][1] != 0 or curve[-1][1] < seconds * 1000 or
            any(a[1] > b[1] for a, b in zip(curve, curve[1:]))):
        raise RuntimeError(f"incomplete heap history: {curve}")
    wall = curve[-1][2] - curve[0][2]
    if seconds >= 1800 and wall < 1800:
        raise RuntimeError("host did not observe 30 full minutes of memory load")
    return metrics, wall


def compare(a, b, log):
    failed = []
    for key in sorted(a):
        first, second = a[key], b[key]
        deviation = (abs(second - first) * 100 / first if first else
                     (float("inf") if second else 0))
        log(f"REPEAT {key} first={first:g} second={second:g} delta_pct={deviation:.3f}")
        if deviation >= 5:
            failed.append(key)
    return failed


def repeat_result(results, log):
    if len(results) == 2:
        if results[0].keys() != results[1].keys():
            raise RuntimeError("repeat runs used different conditions")
        failed = compare(*results, log)
        log(f"REPEAT outside_5pct={len(failed)}/{len(results[0])}")
        return 2 if failed else 0
    return 0


def audit_uart(raw, resets, tokens, expected_rows):
    """Cross-check host events against the unmodified CP/AP byte stream."""
    # NSH's readline can clear the rest of its line while the CP is echoing
    # "reset". Ignore that display operation for recognition only; the UART
    # file and the comparison of its metric rows remain byte-for-byte intact.
    terminal = raw.replace(b"\x1b[K", b"")
    segments = re.split(rb"reset\r+\n", terminal)
    if (FAULT.search(terminal) or len(segments) != resets + 1 or
            AP_START in segments[0] or BANNER in segments[0]):
        raise ValueError("unexpected reset count or fault in raw UART")
    for segment in segments[1:]:
        validate_boot(segment)
        if not re.search(rb"reset_cpu1_core at:.*?NuttShell \(NSH\).*?nsh> ", segment, re.S):
            raise ValueError("incomplete software boot in raw UART")
    rows = [line[line.index(b"PERF,"):].strip().decode("ascii")
            for line in raw.split(b"\n") if b"PERF," in line]
    if rows != expected_rows:
        raise ValueError("event metrics differ from the raw UART")
    # Each post-load token must follow its own successful 'all' result.
    parts = raw.split(b"PERF,all,result,0,errno,finished")
    if len(parts) != len(tokens) or any(
            not re.search(rb"[\r\n]" + token.encode() + rb"\r?\nnsh> ", part)
            for token, part in zip(tokens, parts)):
        raise ValueError("missing standalone, post-workload NSH echo in raw UART")


def recheck(events):
    """Replay metrics from completed captures; never open or reset a board."""
    results, metrics, points = [], {}, None
    tokens, rx_rows = [], []
    with events.open(encoding="utf-8") as stream:
        header = next(stream)
        settings = re.search(r"boots=(\d+) runs=(\d+) seconds=(\d+)", header)
        if not settings:
            raise ValueError("invalid capture header")
        boots, runs, seconds = map(int, settings.groups())
        for row in stream:
            timestamp, message = row.rstrip().split(" ", 1)
            if m := re.fullmatch(r"RX standalone echo (PB-[0-9a-f]+) \+ nsh>", message):
                tokens.append(m[1])
            if (message.startswith("PERF,") and not message.startswith((
                    "PERF,boot,reset_to_uart_prompt,", "PERF,boot,median,",
                    "PERF,boot,max,", "PERF,mem,observed_wall,"))):
                rx_rows.append(message)
            if message == f"RUN {len(results) + 1}":
                metrics, points = {}, None
                observed = None
                samples = {"ap_systick_to_prompt_tx": [], "cp_reset_to_uart": []}
            elif points is None and message.startswith("PERF,boot,ap_to_prompt,"):
                samples["ap_systick_to_prompt_tx"].append(float(message.split(",")[3]))
            elif points is None and (m := re.fullmatch(
                    r"PERF,boot,reset_to_uart_prompt,([\d.]+),ms,software_reset;sample=(\d+)", message)):
                times = samples["cp_reset_to_uart"]
                if int(m[2]) != len(times) + 1:
                    raise ValueError("missing software reset sample")
                times.append(float(m[1]))
            elif points is None and (m := re.fullmatch(
                    r"PERF,boot,(median|max),([\d.]+),ms,([^;]+);n=(\d+)", message)):
                if int(m[4]) != boots:
                    raise ValueError("boot sample count does not match capture header")
                metrics[f"boot,{m[1]},ms,{m[3]}"] = float(m[2])
            elif message == f"TX cpu1 perfbench all {seconds}":
                for path, times in samples.items():
                    if len(times) != boots:
                        raise ValueError("missing boot timings")
                    if times and any(abs(metrics[f"boot,{name},ms,{path}"] - fn(times)) > 0.0011
                                     for name, fn in (("median", statistics.median), ("max", max))):
                        raise ValueError("boot summary disagrees with its samples")
                points = []
            elif points is not None and (m := re.fullmatch(
                    r"PERF,mem,observed_wall,([\d.]+),s,host_monotonic", message)):
                observed = float(m[1])
            elif points is not None and message.startswith("PERF,"):
                points.append((float(timestamp), message))
            elif message == f"RUN {len(results) + 1} completed; post-load NSH verified":
                if points is None or len(metrics) != (4 if boots else 0):
                    raise ValueError("missing boot series or workload")
                result, wall = measurements(points, seconds)
                # The two logged endpoints are individually rounded to ms.
                if observed is None or abs(observed - wall) > 0.0011:
                    raise ValueError("recorded wall duration disagrees with its endpoints")
                print(f"RUN {len(results) + 1} observed_wall_s={observed:.3f}")
                results.append({**metrics, **result})
                points = None
    if len(results) != runs or len(tokens) != runs + 1 or len(set(tokens)) != len(tokens):
        raise ValueError("capture is incomplete")
    uart = events.with_name("console.uart")
    if uart.is_file():
        audit_uart(uart.read_bytes(), runs * boots, tokens, rx_rows)
        print(f"UART verified: {runs * boots} software resets, {runs} post-load shells")
    return repeat_result(results, print)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="/dev/ttyUSB0")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=Path, help="new evidence directory")
    mode.add_argument("--recheck", type=Path, metavar="EVENTS", help="recheck saved metrics offline")
    parser.add_argument("--boots", type=int, default=10, help="software resets before each run")
    parser.add_argument("--runs", type=int, choices=(1, 2), default=2)
    # Margin for the ppm difference between the host and AP oscillators.
    parser.add_argument("--seconds", type=int, default=1805)
    args = parser.parse_args()
    if args.recheck:
        return recheck(args.recheck)
    if not 0 <= args.boots <= 100 or not 1 <= args.seconds <= 3600:
        parser.error("--boots must be 0..100; --seconds must be 1..3600")
    args.output.mkdir()
    with (args.output / "console.uart").open("xb", buffering=0) as raw, (
        args.output / "events.txt"
    ).open("x", encoding="utf-8") as events, serial.Serial(
        args.port, 115200, timeout=0.05, write_timeout=2, exclusive=True
    ) as port:
        bench = Bench(port, raw, events)
        bench.log(f"START utc={datetime.now(timezone.utc).isoformat()} "
                  f"boots={args.boots} runs={args.runs} seconds={args.seconds}")
        bench.alive()
        results = []
        for i in range(args.runs):
            bench.log(f"RUN {i + 1}")
            metrics = bench.boots(args.boots)
            metrics.update(bench.run(args.seconds))
            results.append(metrics)
            bench.log(f"RUN {i + 1} completed; post-load NSH verified")
        return repeat_result(results, bench.log)


if __name__ == "__main__":
    raise SystemExit(main())

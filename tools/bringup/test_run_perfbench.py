"""Serial acceptance must distinguish an executed command from two echoes."""

import io
import unittest
from unittest.mock import patch

from run_perfbench import Bench, audit_uart, compare, measurements, validate_boot


class Port:
    def __init__(self, *chunks):
        self.chunks = list(chunks)
        self.pending = b""

    def write(self, data):
        self.last_command = data

    def flush(self):
        pass

    @property
    def in_waiting(self):
        return len(self.pending)

    def read(self, size):
        if size and not self.pending:
            if not self.chunks:
                raise TimeoutError("end of simulated UART")
            self.pending = self.chunks.pop(0)
        result, self.pending = self.pending[:size], self.pending[size:]
        return result


class SerialEvidence(unittest.TestCase):
    def bench(self, *chunks):
        return Bench(Port(*chunks), io.BytesIO(), io.StringIO())

    @patch("run_perfbench.secrets.token_hex", return_value="123abc")
    def test_two_echoes_and_prompt_are_not_execution(self, _):
        b = self.bench(b"cpu1 echo PB-123abc\r\n$echo PB-123abc\r\nnsh> ")
        with self.assertRaises(TimeoutError):
            b.alive()

    @patch("run_perfbench.secrets.token_hex", return_value="123abc")
    def test_standalone_result_and_new_prompt(self, _):
        b = self.bench(b"cpu1 echo PB-123abc\r\n$echo PB-123abc\r\nPB-",
                       b"123abc\r\nns", b"h> ")
        b.alive()
        self.assertIn("standalone echo", b.events.getvalue())
        self.assertEqual(b.port.last_command, b"cpu1 echo PB-123abc\r\n")

    def test_unplanned_restart_fails_even_with_later_prompt(self):
        b = self.bench(b"NuttShell (NSH)\r\nPERF,all,result,0,errno,finished\r\nnsh> ")
        with self.assertRaisesRegex(RuntimeError, "unexpected reset"):
            b.until(rb"PERF,all,result,0.*nsh> ", 1)

    def test_expected_reset_cannot_hide_a_fault_or_second_ap_start(self):
        boot = b"reset_cpu1_core at: 022b0000\r\nNuttShell (NSH)\r\nnsh> "
        validate_boot(boot)
        for prefix in (b"PANIC!!!\r\n", b"reset_cpu1_core at: 022b0000\r\n"):
            with self.assertRaises(RuntimeError):
                validate_boot(prefix + boot)

    def test_raw_audit_needs_a_fresh_echo_after_the_result(self):
        row = "PERF,all,result,0,errno,finished"
        first, last = b"\r\nPB-a\r\nnsh> ", b"\r\nPB-b\r\nnsh> "
        raw = first + row.encode() + b"\r\n" + last
        audit_uart(raw, 0, ["PB-a", "PB-b"], [row])
        with self.assertRaisesRegex(ValueError, "post-workload"):
            audit_uart(first + last + row.encode() + b"\r\n", 0, ["PB-a", "PB-b"], [row])
        with self.assertRaisesRegex(ValueError, "event metrics"):
            audit_uart(raw, 0, ["PB-a", "PB-b"], ["PERF,all,result,1,errno,finished"])

    def test_line_clear_can_split_the_cp_reset_echo(self):
        raw = (b"\r\nPB-a\r\nnsh> r\x1b[Keset\r\r\nreset_cpu1_core at: 022b0000\r\n"
               b"NuttShell (NSH)\r\nnsh> ")
        audit_uart(raw, 1, ["PB-a"], [])

    def test_raw_capture_and_split_metrics(self):
        chunks = (b"$abc\r\nPE", b"RF,mem,max_free,42,B,t_ms=0;phase=start\r",
                  b"\nnsh> ")
        b = self.bench(*chunks)
        b.until(rb"nsh> ", 1)
        self.assertEqual(b.raw.getvalue(), b"".join(chunks))
        self.assertEqual([s for _, s in b.points],
                         ["PERF,mem,max_free,42,B,t_ms=0;phase=start"])

    def test_five_percent_is_exclusive_and_zero_is_not_a_pass(self):
        b = self.bench()
        a = dict(exact=100, below=100, zero=0, stayed_zero=0)
        c = dict(exact=105, below=104.99, zero=1, stayed_zero=0)
        self.assertEqual(compare(a, c, b.log), ["exact", "zero"])


def fixture(seconds):
    """Synthetic protocol rows only; board results live under evidence/."""
    rows = [
        "PERF,clock,min_read_step,42,cycles,reads=256",
        "PERF,clock,busy_reference,100001,us,systick_window_us=100000",
        "PERF,boot,ap_to_prompt,105,ms,systick_start_to_first_prompt_tx",
        "PERF,copy,bandwidth,1.23,MB/s,sram_to_sram;bytes=4096;copies=4096",
        "PERF,copy,tested,0,bool,sram_to_psram;unverified",
        "PERF,copy,tested,0,bool,psram_to_psram;unverified",
    ]
    rows += [f"PERF,sched,{s}_{m},123,us,workers={n};n={128 * (n if s == 'wake' else 1)}"
             for s in ("wake", "period_late") for m in ("mean", "p99", "max")
             for n in (1, 2, 4, 8)]
    for k in range(10):
        rows += [f"PERF,mem,alloc_mean,12,us,bytes={16 << k};n=42",
                 f"PERF,mem,alloc_max,24,us,bytes={16 << k}"]
    data = [(0, row) for row in rows]
    data.append((0, "PERF,mem,max_free,39072,B,t_ms=0;phase=start"))
    for minute in range(1, seconds // 60 + 1):
        data.append((minute * 60, f"PERF,mem,max_free,38000,B,t_ms={60000 * minute};phase=loaded"))
    data.append((seconds, f"PERF,mem,max_free,39072,B,t_ms={1000 * seconds};phase=released"))
    data.append((seconds, "PERF,all,result,0,errno,finished"))
    return data


class MetricEvidence(unittest.TestCase):
    def test_each_minute_is_in_the_repeat_comparison(self):
        values, span = measurements(fixture(125), 125)
        self.assertEqual(values["mem,max_free,B,minute=02"], 38000)
        self.assertEqual(span, 125)

    def test_missing_boot_or_wrong_thread_sample_count_fails(self):
        sample = fixture(3)
        with self.assertRaisesRegex(RuntimeError, "boot"):
            measurements([p for p in sample if ",boot," not in p[1]], 3)
        with self.assertRaisesRegex(ValueError, "scheduler sample count"):
            measurements([(t, s.replace("n=1024", "n=128")) for t, s in sample], 3)

    def test_board_duration_does_not_substitute_for_host_time(self):
        with self.assertRaisesRegex(RuntimeError, "30 full minutes"):
            measurements([(t * 0.95, s) for t, s in fixture(1805)], 1805)


if __name__ == "__main__":
    unittest.main()

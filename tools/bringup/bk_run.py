#!/usr/bin/env python3
"""Run bk_loader with a handshake that works on the reset-less BK7258 DevKit.

The DevKit's CH340 is not wired to the chip's reset pin, so the stock DTR/RTS
reset never fires.  The running firmware does honour its own `reset` command, so
the link-check is sprayed into that window instead.

Two protocol details matter and the stock timings are too tight for this board:
the LinkCheck reply is eight bytes and the bootrom abandons the handshake if it
is not consumed whole within about two milliseconds, and the flash-MID query
needs a three second window rather than the stock tenth of a second.
"""
import os
import sys
import time

default_loader = os.path.expanduser("~/tools/bk_loader")
sys.path.insert(0, os.environ.get("BK7258_BK_LOADER", default_loader))

from bkutils.chip_controller.base_controller import BaseController
from bkutils.chip_controller.serial_helper import SerialHelper
from bkutils.common.common import LINKCHECK

LINK_CHECK = bytes([0x01, 0xE0, 0xFC, 0x01, 0x00])
LINK_REPLY = bytes([0x04, 0x0E, 0x05, 0x01, 0xE0, 0xFC, 0x01, 0x00])
REPLY_WINDOW = 0.002

# A previous session can leave the bootrom parked at a raised baud rate, so the
# handshake has to find whatever rate it is actually listening on.
CANDIDATE_BAUDS = (115200, 460800, 230400, 1000000, 1500000, 2000000, 921600)


def read_exact(ser, count, timeout):
    buf = b""
    end = time.time() + timeout
    while len(buf) < count and time.time() < end:
        chunk = ser.read(count - len(buf))
        if chunk:
            buf += chunk
    return buf


def probe_rate(ser, baud):
    ser.baudrate = baud
    for _ in range(60):
        ser.reset_input_buffer()
        ser.write(LINK_CHECK)
        ser.flush()
        if read_exact(ser, len(LINK_REPLY), REPLY_WINDOW) == LINK_REPLY:
            return True
    return False


def get_bus(self, reset_type=None, linkcheck_obj=None, reset_baudrate=115200,
            max_try_count=100, link_key=None):
    ser = self.serial_instance.ser
    ser.timeout = REPLY_WINDOW

    # Already parked in the bootrom (possibly at a raised rate): no reset needed.
    for baud in CANDIDATE_BAUDS:
        if probe_rate(ser, baud):
            print(f"[handshake] bootrom already resident at {baud}", flush=True)
            self.setStaticLinkcheckobj(LINKCHECK.BOOTROM)
            return True, LINKCHECK.BOOTROM

    for attempt in range(1, 6):
        ser.baudrate = 115200
        ser.reset_input_buffer()
        ser.write(b"reset\r\n")
        ser.flush()
        time.sleep(0.05)
        deadline = time.time() + 3.0
        frames = 0
        while time.time() < deadline:
            frames += 1
            if probe_rate(ser, 115200):
                print(f"[handshake] bootrom ready on attempt {attempt} "
                      f"after {frames} frames", flush=True)
                self.setStaticLinkcheckobj(LINKCHECK.BOOTROM)
                return True, LINKCHECK.BOOTROM
        print(f"[handshake] attempt {attempt}: no reply in {frames} frames",
              flush=True)

    return False, None


_orig_wait = SerialHelper.write_cmd_and_wait_response


def wait_with_floor(self, cmd, expect_length, timeout_sec=0.1):
    """Stock 0.1 s drops flash replies; the bootrom needs up to 3 s."""
    return _orig_wait(self, cmd, expect_length, max(timeout_sec, 3.0))


BaseController.get_bus = get_bus
BaseController.get_bus_v3 = get_bus
SerialHelper.write_cmd_and_wait_response = wait_with_floor

import bk_loader  # noqa: E402

if __name__ == "__main__":
    sys.argv[0] = "bk_loader.py"
    bk_loader.cli()

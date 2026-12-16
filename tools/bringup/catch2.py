#!/usr/bin/env python3
"""Reboot the chip out of the bootrom and capture 30 s of console to a file."""
import os
import sys
import time

import serial

PORT = os.environ.get("BK7258_PORT", "/dev/ttyUSB0")
LINK_CHECK = bytes([0x01, 0xE0, 0xFC, 0x01, 0x00])
LINK_REPLY = bytes([0x04, 0x0E, 0x05, 0x01, 0xE0, 0xFC, 0x01, 0x00])
REBOOT = bytes([0x01, 0xE0, 0xFC, 0x02, 0x0E, 0xA5])
BAUDS = (115200, 460800, 230400, 1000000, 1500000, 2000000, 921600)


def find():
    for baud in BAUDS:
        try:
            s = serial.Serial(PORT, baud, timeout=0.002, write_timeout=1.0)
        except Exception:
            continue
        s.setDTR(False)
        s.setRTS(False)
        for _ in range(40):
            s.reset_input_buffer()
            s.write(LINK_CHECK)
            s.flush()
            buf = b""
            end = time.time() + 0.002
            while len(buf) < 8 and time.time() < end:
                c = s.read(8 - len(buf))
                if c:
                    buf += c
            if buf == LINK_REPLY:
                return s, baud
        s.close()
    return None, None


s, baud = find()
if s is None:
    print("bootrom not found; listening directly")
    s = serial.Serial(PORT, 115200, timeout=0.2)
    s.setDTR(False)
    s.setRTS(False)
else:
    print(f"bootrom at {baud}, sending reboot")
    s.write(REBOOT)
    s.flush()
    time.sleep(0.2)
    s.baudrate = 115200
    s.timeout = 0.2
    s.reset_input_buffer()

print("listening 30s at 115200")
buf = b""
start = time.time()
while time.time() - start < 30:
    c = s.read(4096)
    if c:
        buf += c
s.close()

text = buf.decode("utf-8", "replace")
with open("/tmp/bootlog.txt", "w", encoding="utf-8") as f:
    f.write(text)
print(f"captured {len(buf)} bytes -> /tmp/bootlog.txt")
print("=" * 60)
print(text)
print("=" * 60)
for marker in ("[AP]", "NuttShell", "nsh>", "NuttX"):
    if marker in text:
        print(f"FOUND: {marker!r}")

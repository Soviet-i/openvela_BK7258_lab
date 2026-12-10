#!/usr/bin/env python3
import pathlib
import struct
import subprocess
import sys

HOME = pathlib.Path.home()
DUMP = HOME / "flashdump/FACTORY_BACKUP_8MB.bin"
OUT = HOME / "flashdump/factory_parts"
OUT.mkdir(exist_ok=True)
data = DUMP.read_bytes()

OBJDUMP = HOME / "bk7258-ws/prebuilts/gcc/linux-x86_64/arm-none-eabi/bin/arm-none-eabi-objdump"


def decode(off, size):
    out = bytearray()
    pos = off
    end = off + size
    while pos < end:
        out += data[pos:pos + 32]
        pos += 34
    return bytes(out)


parts = {
    "cp": (0x11000, 0x2CA000, 0x02010000),
    "ap": (0x2DB000, 0x176000, 0x022B0000),
}

for name, (enc, size, xip) in parts.items():
    payload = decode(enc, size)
    path = OUT / f"{name}.bin"
    path.write_bytes(payload)
    sp, rv = struct.unpack("<II", payload[:8])
    print(f"{name}: payload={len(payload)} SP=0x{sp:08x} RV=0x{rv:08x} base=0x{xip:08x}")

ap = (OUT / "ap.bin").read_bytes()
print("\n=== AP vector table (first 32 entries) ===")
for i in range(0, 32, 2):
    print(f"  [{i:3d}] {ap[i*4:i*4+8].hex()}")

rv = 0x022CA9C8
off = rv - 0x022B0000
print(f"\n=== vendor AP reset handler @0x{rv:08x} ===")
res = subprocess.run(
    [str(OBJDUMP), "-D", "-b", "binary", "-m", "arm", "--adjust-vma=0x022b0000",
     f"--start-address=0x{rv:08x}", f"--stop-address=0x{rv+0x120:08x}", str(OUT / "ap.bin")],
    capture_output=True, text=True)
print(res.stdout[-6000:])

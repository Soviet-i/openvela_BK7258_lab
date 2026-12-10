#!/usr/bin/env python3
"""Diagnostic only: have the AP set the byte the CP's boot_cp1 watchdog polls,
as its very first instruction.  Proving CPU1 executes our image is what this
answers; the UART probes are gone because the chip header's UART base is not
the console."""
import pathlib

p = pathlib.Path.home() / "bk7258-ws/nuttx/arch/arm/src/bk7258/bk7258_start.c"
orig = p.with_suffix(".c.probe_orig")
src = orig.read_text()

old = '''      "cpsid i\\n"
      "movs r0, #0\\n"
      "ldr r1, =0x20000000\\n"
      "str r0, [r1]\\n"'''
new = '''      "cpsid i\\n"
      "movs r0, #1\\n"
      "ldr r1, =0x28008d54\\n"
      "strb r0, [r1]\\n"
      "movs r0, #0\\n"
      "ldr r1, =0x20000000\\n"
      "str r0, [r1]\\n"'''
assert old in src
p.write_text(src.replace(old, new, 1))
print("patched", p)

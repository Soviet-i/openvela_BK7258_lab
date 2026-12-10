#!/usr/bin/env python3
"""Move the CP boot flag from __start into the top of bk7258_start, i.e. past
the 0x20000000 store and the MSPLIM write.  If the CP stops timing out, the AP
survives __start and the remaining problem is only console visibility."""
import pathlib

p = pathlib.Path.home() / "bk7258-ws/nuttx/arch/arm/src/bk7258/bk7258_start.c"
src = p.read_text()

old = '''  ap_probe("\\n[AP]1 bk7258_start\\n");'''
new = '''  *(volatile uint8_t *)0x28008d54u = 1;
  ap_probe("\\n[AP]1 bk7258_start\\n");'''
assert old in src
src = src.replace(old, new, 1)

old2 = '''      "movs r0, #1\\n"
      "ldr r1, =0x28008d54\\n"
      "strb r0, [r1]\\n"
'''
assert old2 in src
src = src.replace(old2, "", 1)

p.write_text(src)
print("patched")

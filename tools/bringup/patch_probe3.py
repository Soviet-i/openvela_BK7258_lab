#!/usr/bin/env python3
"""Diagnostic build: trace startup on UART0 with the CP boot flag forced."""
import pathlib

p = pathlib.Path.home() / "bk7258-ws/nuttx/arch/arm/src/bk7258/bk7258_start.c"
orig = p.with_suffix(".c.probe_orig")
src = p.read_text()
if src != orig.read_text():
    raise SystemExit(f"startup source differs from {orig}; leaving {p} untouched")

helper = '''
/* TEMPORARY BRING-UP PROBE -- remove before committing upstream.
 * Reuse UART0 if the CP has enabled its transmitter. Leave the clock,
 * pinmux and interrupt configuration with the CP.
 */

#define AP_PROBE_UART_BASE    0x44820000u
#define AP_PROBE_FIFO_STATUS  (AP_PROBE_UART_BASE + 0x18u)
#define AP_PROBE_FIFO_PORT    (AP_PROBE_UART_BASE + 0x1cu)

static void __attribute__((noinline, target("general-regs-only")))
ap_probe(const char *s)
{
  while (*s != '\\0')
    {
      int guard = 1000000;
      while ((getreg32(AP_PROBE_FIFO_STATUS) & BK7258_UART_FIFO_WR_READY) == 0)
        {
          if (--guard == 0)
            {
              return;
            }
        }

      putreg32((uint32_t)(unsigned char)*s++, AP_PROBE_FIFO_PORT);
    }
}

'''

src = src.replace('#include "hardware/bk7258_psram.h"',
                  '#include "hardware/bk7258_psram.h"\n#include "hardware/bk7258_uart.h"', 1)

anchor = ("void __attribute__((noinline, target(\"general-regs-only\")))\n"
          "bk7258_cpu_private_initialize(bool primary)")
assert anchor in src
src = src.replace(anchor, helper.lstrip("\n") + anchor, 1)

old = '''      "cpsid i\\n"
      "movs r0, #0\\n"
      "ldr r1, =0x20000000\\n"
      "str r0, [r1]\\n"
      "ldr r0, =__idle_stack_base\\n"
      "msr msplim, r0\\n"
      "b bk7258_start\\n"'''
new = '''      "cpsid i\\n"
      "movs r0, #1\\n"
      "ldr r1, =0x28008d54\\n"
      "strb r0, [r1]\\n"
      "movs r0, #0\\n"
      "ldr r1, =0x20000000\\n"
      "str r0, [r1]\\n"
      "ldr r0, =__idle_stack_base\\n"
      "msr msplim, r0\\n"
      "b bk7258_start\\n"'''
assert old in src
src = src.replace(old, new, 1)

subs = [
    ("  arm_fpuconfig();\n  UP_DSB();\n  UP_ISB();\n  for (src = _eronly",
     '  ap_probe("\\n[AP]1 bk7258_start\\n");\n  arm_fpuconfig();\n  UP_DSB();\n  UP_ISB();\n  for (src = _eronly'),
    ("  bk7258_cpu_private_initialize(true);\n  arm_initialize_stack();",
     '  ap_probe("[AP]2 copies done\\n");\n  bk7258_cpu_private_initialize(true);\n  ap_probe("[AP]3 mpu done\\n");\n  arm_initialize_stack();\n  ap_probe("[AP]4 stack ok\\n");'),
    ("  (void)bk7258_syslog_initialize();",
     '  ap_probe("[AP]5 pre syslog\\n");\n  (void)bk7258_syslog_initialize();\n  ap_probe("[AP]6 syslog ok\\n");'),
    ("  nx_start();\n  for (; ; )",
     '  ap_probe("[AP]7 nx_start\\n");\n  nx_start();\n  for (; ; )'),
]
for old, new in subs:
    assert old in src, old
    src = src.replace(old, new, 1)

p.write_text(src)
print("patched", p)

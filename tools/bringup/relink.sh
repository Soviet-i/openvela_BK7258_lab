#!/bin/bash
# The linker script is consumed through a generated .tmp copy, so touching it
# alone does not force a relink.  Drop the ELF and rebuild.
set -u
cd /home/ubuntu/bk7258-ws || exit 1
OUT=cmake_out/configs_nsh
ls -l $OUT/nuttx 2>/dev/null
rm -f $OUT/nuttx $OUT/nuttx.bin $OUT/nuttx.hex $OUT/System.map
echo "=== rebuild ==="
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/nsh --cmake -j3 2>&1 | tail -n 20
echo "RC=$?"
echo "=== artifacts ==="
ls -l $OUT/nuttx.bin $OUT/nuttx.hex 2>&1
sha256sum $OUT/nuttx.bin 2>&1
echo "=== reset vector check ==="
python3 - <<'PY'
data = open('/home/ubuntu/bk7258-ws/cmake_out/configs_nsh/nuttx.bin','rb').read()
import struct
sp, rv = struct.unpack('<II', data[:8])
print(f"size={len(data)} SP=0x{sp:08x} RESET=0x{rv:08x}")
print(f"reset inside application1 XIP 0x022db000..0x02451000: {0x022db000 <= rv < 0x02451000}")
PY

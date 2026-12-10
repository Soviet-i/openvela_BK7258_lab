#!/bin/bash
# Package and verify. A failed check must reach the caller.
set -euo pipefail
DUMP=/home/ubuntu/flashdump/FACTORY_BACKUP_8MB.bin
LAB=/home/ubuntu/bk7258-ws/openvela_BK7258_lab
AP=/home/ubuntu/bk7258-ws/cmake_out/configs_nsh/nuttx.bin
OUT=/home/ubuntu/flashdump/openvela-bk7258-8MB.bin
UPD=/home/ubuntu/flashdump/openvela-ap-update.bin

rm -f "$OUT" "$UPD"
echo "=== partition constants now in the packer ==="
grep -E "^(CP|AP)_(START|SIZE)" "$LAB/tools/build_image/make_bk7258_linear_crc_image.py"

echo
echo "=== pack ==="
python3 "$LAB/tools/build_image/make_bk7258_linear_crc_image.py" \
  --factory "$DUMP" --ap "$AP" --output "$OUT" --update-output "$UPD"

echo
echo "=== verify ==="
python3 "$LAB/tools/build_image/verify_bk7258_linear_crc_image.py" \
  --base "$DUMP" --ap "$AP" --image "$OUT" --update "$UPD"

echo
echo "=== self test ==="
cd "$LAB/tools/build_image" && python3 test_linear_crc_image.py 2>&1 | tail -n 5

#!/bin/bash
# Flash the corrected image and immediately capture the boot log.
set -u
cd /home/ubuntu/tools/bk_loader || exit 1
OUT=/home/ubuntu/flashdump/openvela-bk7258-8MB.bin

echo "=== flashing ==="
timeout 2400 python3 -u /tmp/bk_run.py download -p /dev/ttyUSB0 -b 460800 \
  -s 0x0 -i "$OUT" -d 3 2>&1 \
  | grep -viE "SERIAL EXPECT|Progress|Writing Flash|Erasing Flash" | tail -n 12

echo
echo "=== waiting for reboot, then capturing boot log ==="
sleep 3
timeout 40 python3 -u /tmp/recover.py 2>&1 | tail -n 60

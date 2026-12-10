#!/bin/bash
# Put the factory firmware back so the board is left in a usable state.
set -u
cd /home/ubuntu/tools/bk_loader || exit 1
timeout 900 python3 -u /tmp/bk_run.py download -p /dev/ttyUSB0 -b 460800 \
  -s 0x0 -i /home/ubuntu/flashdump/FACTORY_BACKUP_8MB.bin -d 3 2>&1 \
  | grep -viE "SERIAL EXPECT|Progress" | tail -n 8

echo
echo "=== verify the vendor firmware runs again ==="
sleep 3
timeout 40 python3 -u /tmp/recover.py 2>&1 | tail -n 25

#!/bin/bash
# defconfig changes need a fresh configure; the CMake cache keeps the old values.
set -u
cd /home/ubuntu/bk7258-ws || exit 1
rm -rf cmake_out/configs_nsh
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/nsh --cmake -j3 2>&1 | tail -n 22
echo "RC=$?"
ls -l cmake_out/configs_nsh/nuttx.bin 2>&1
sha256sum cmake_out/configs_nsh/nuttx.bin 2>&1

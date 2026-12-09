# bk7258_devkit — BK7258 DevKit 板级适配

目标硬件：声网 & 博通「对话式 AI 开发套件 R1」（Beken BK7258，双核 Armv8-M）。

板级骨架派生自 470 队公开适配 `open-vela/contest2026_470_huanledoudizhu`，本仓在其基础上加入屏幕、摄像头与性能压测。

## 目录结构

```text
board/bk7258_devkit/
├── Kconfig                     # 板级选项 ARCH_BOARD_BK7258_DEVKIT
├── CMakeLists.txt              # 板级构建入口
├── include/board.h             # 晶振、UART0 引脚、状态灯引脚、GPIO 寄存器掩码
├── scripts/bk7258_flash.ld     # AP Flash XIP @0x022db000 + SRAM @0x28010000
├── src/
│   ├── board_boot.c            # 板级早期初始化、CP/AP 握手、PSRAM 启动、procfs
│   └── CMakeLists.txt          # 板级源文件登记与链接脚本传递
└── configs/bk7258-devkit/nsh/defconfig
```

板级目录通过 `CONFIG_ARCH_BOARD_CUSTOM_DIR="../openvela_BK7258_lab/board/bk7258_devkit"` 挂载，芯片层通过 `CONFIG_ARCH_CHIP_CUSTOM_DIR="arch/arm/src/bk7258"` 使用 nuttx 内的 BK7258 芯片实现。

## 硬件要点

| 项 | 值 |
| --- | --- |
| 应用核 | CPU1（AP），Cortex-M33F @480 MHz；CPU0 为 CP，跑厂商固件 |
| 片上 SRAM | 336 KB @ `0x28010000`，`0x28000000-0x2800ffff` 为 AP spinlock 保留区 |
| PSRAM | `0x60000000` 起，容量待实测确认（470 记录 8 MB，方案中记为 16 MB） |
| Flash | 8 MB；AP 分区（`application1`）物理 `0x2db000`、长 `0x176000`，XIP 虚拟地址 `0x022db000` |
| 控制台 | UART0 @115200 8N1，TX=GPIO11、RX=GPIO10 |
| UART 时钟 | 26 MHz 晶振，`baud = 26MHz / (clk_div + 1)` |
| 状态灯 | 红灯 GPIO40、绿灯 GPIO41，高电平点亮 |
| 中断 | NVIC 64 条外设中断线，`CONFIG_BK7258_NR_IRQS=80` |

## 构建与烧录

```bash
# 1. 拉取工作区（workspace 为 openvela 工作目录，本仓会被拉到其下 openvela_BK7258_lab/）
repo init -u https://github.com/Soviet-i/openvela_BK7258_lab -b main -m openvela_BK7258_lab.xml
repo sync -c -j8

# 2. 编译 NSH 配置
cd <workspace>
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/nsh --cmake
# 产物：cmake_out/configs_nsh/nuttx.bin

# 3. 打包烧录镜像（BK7258 要求 CP/AP 分区按 32+2 字节 CRC16 编码）
python3 openvela_BK7258_lab/tools/build_image/make_bk7258_linear_crc_image.py \
  --factory bk7258_original_8MB_backup.bin \
  --cp app.bin --ap app1.bin --output openvela-bk7258-8MB.bin

# 4. 烧录，BKFIL 握手 1500000，控制台 115200
bk_loader download -p 0 -b 1500000 -s 0x0 -i openvela-bk7258-8MB.bin
```

`nuttx.bin` 不能直接当完整 Flash 镜像烧，必须走第 3 步；镜像保留原厂 bootloader，只替换 CP/AP 分区。

## 已知约束

1. Custom chip/board 的关键布尔开关必须原文写在 defconfig 里，`savedefconfig` 会删掉被 `select` 的项，导致重新配置失败。
2. 板级 Kconfig 不能加 `if` 守卫：它以 `boards/dummy/Kconfig` 方式挂载，选项必须全局可见。
3. `board` 库由 `boards/CMakeLists.txt` 预先创建，板级 `src/CMakeLists.txt` 只能 `target_sources(board ...)` 追加。
4. 链接脚本靠 `set_property(GLOBAL PROPERTY LD_SCRIPT ...)` 传递，且必须在对应 Kconfig 项被选中时执行。
5. vela 分支移除了全局 `OK` 宏，芯片/板级代码用 `return 0` 代替。

# BK7258 DevKit R1 板级适配

CPU1 运行 openvela，CPU0 保留原厂固件并管理 USB 串口。打开 115200、8N1 的串口，
在原厂 `$` 后输入 `cpu1 uname -a`，会看到 NuttX 返回 `arm bk7258-devkit` 和 `nsh>`。
每条发给 NSH 的命令都加 `cpu1 ` 前缀；直接输入的命令交给原厂控制台。

## 构建 NSH 与 perfbench

以下命令在 Linux 的 openvela 工作区根目录执行。板级仓库和芯片补丁需要来自同一版。
首次准备工作区时用本仓的 `openvela_BK7258_lab.xml` 初始化 `repo` 并同步。

```bash
set -e
lab="${lab:-$PWD/openvela_BK7258_lab}"
out="${out:-cmake_out/r1_nsh_perf}"
test -f apps/examples/perfbench/perfbench_main.c
patch="$lab/board/bk7258_devkit/patches/nuttx-r1-mailbox.patch"
test "$(git -C nuttx rev-parse HEAD)" = ebd2bba1677d695586860ee7050f987b60bdfe06
if ! git -C nuttx apply --reverse --check "$patch" 2>/dev/null; then
  git -C nuttx apply --check "$patch"
  git -C nuttx apply "$patch"
fi
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/nsh --cmake -b "$out" -j3
grep -x 'CONFIG_EXAMPLES_PERFBENCH=y' "$out/.config"
```

产物是 `$out/nuttx.bin`。更改板级配置后，给 `out` 选一个新的构建目录，避免旧配置覆盖新值。
R1 的芯片补丁选择原厂命令转发通道；串口缓冲、命令行和延迟回执由板级驱动处理。

## 构建 LCD 测试与 /dev/lcd0、/dev/lcd1

左屏 GC9D01 由 `bk7258_gc9d01.c` 通过 GPIO 位操作驱动，右屏通过 SPI1 驱动，启动时初始化为 `/dev/lcd0` 和 `/dev/lcd1`，共用 3.3 V 电源与背光。
`lcd` 配置在 `nsh` 基础上打开 `CONFIG_LCD`、`CONFIG_LCD_DEV`、`CONFIG_BK7258_LCD` 和 `lcdtest`，并启用编译器优化以缩短整屏刷新时间。

```bash
set -e
out="${out:-cmake_out/r1_lcd}"
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/lcd --cmake -b "$out" -j3
```

打包和烧录沿用下面流程，把 `out` 改为 `cmake_out/r1_lcd`。启动日志出现两屏初始化和注册信息后，在原厂串口运行 `cpu1 lcdtest info`、`cpu1 lcdtest power 1`、`cpu1 lcdtest bars`；指定右屏时在命令前加 `-d 1`。
运行 `cpu1 lcdtest calib` 会在左屏（`/dev/lcd0`）绘制从半径 40 按 4 像素步进扩大到 80 的圆环，并在右屏（`/dev/lcd1`）显示当前半径，便于核对圆形可见区域；可选参数是每个半径的停留毫秒数，默认 700。
其他应用可通过标准 NuttX LCD 设备接口访问 `/dev/lcd0`、`/dev/lcd1`：视频信息、`PUTAREA`/`PUTRUN`、电源和旋转 ioctl；左屏位操作整屏约 1.4 秒，适合低速界面，右屏 SPI1 整屏约 118 毫秒，摄像头预览可直接写入原始 RGB565 帧；驱动暂不支持 `getrun` 回读、异步刷新和 VSYNC。

## 屏幕选用建议

两块 GC9D01 面板规格相同（160×160、RGB565），但主机接口速率差异明显：左屏 `/dev/lcd0` 采用 GPIO 位操作，裸驱动整帧刷新约 1.42 秒，LVGL 首次整屏刷新约 1.73 秒；右屏 `/dev/lcd1` 采用 SPI1 6.5 MHz（`CONFIG_BK7258_LCD_SPI_CLK_DIV=3`），裸驱动整帧刷新约 118 毫秒，将时钟提高到 13 MHz（DIV=1）时约 45 毫秒，LVGL 首次整屏刷新约 0.42 秒。右屏整帧耗时约为左屏的 1/12。

据此，界面选屏遵循以下原则：

- 静态或低频界面（文字、状态、进度条、圆环校准及约 1 秒级刷新）在 `/dev/lcd0` 与 `/dev/lcd1` 上均可正常使用，可按左右布局需要分配。
- 高频刷新界面、动画和实时图像预览推荐使用 `/dev/lcd1`（SPI1 右屏），以获得更高的刷新帧率；实时图像应绕过 LVGL，直接通过 `PUTAREA`/`PUTRUN` 写入 RGB565 帧或较大条带。
- `/dev/lcd0`（位操作左屏）受总线速率限制，整帧约 1.4 秒，仅适用于低速界面，不宜承担实时图像刷新。

上述结论基于阶段 4 性能实验和阶段 6 界面、校准验证的实测数据，见 `evidence/lcd-stage4/` 与 `evidence/lcd-stage6/`。

## 构建双屏 LVGL 界面

`ui` 配置在 `lcd` 基础上打开 `CONFIG_GRAPHICS_LVGL`、LVGL 的 NuttX LCD 适配和 `lcdui`，
用 16 行局部缓冲同时刷新 `/dev/lcd0` 与 `/dev/lcd1`，退出时释放显示缓冲并保留 `lcdtest`。

```bash
set -e
out="${out:-cmake_out/r1_ui}"
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/ui --cmake -b "$out" -j3
```

打包和烧录沿用下面流程，把 `out` 改为 `cmake_out/r1_ui`。启动后运行 `cpu1 lcdui 8`
显示 8 秒双屏界面并打印左右屏首次刷新耗时；省略秒数默认 10 秒，0 表示持续运行直到终止。
`lcdui` 会自动打开两屏显示与共用背光，退出后保留最后画面。
两屏均为圆形可见区，界面元素放在中心安全圆内；左右屏初始化完成后从零开始按 1 秒同步刷新，结束时补画一次最终秒数。

默认右屏使用 6.5 MHz SPI 时钟；追求吞吐时可在 `ui/defconfig` 将
`CONFIG_BK7258_LCD_SPI_CLK_DIV` 改为 1（13 MHz）并用新构建目录重测。

## 打包和烧录

继续在同一个终端执行。这套固件与当前 R1 的原厂 CP 配套，烧写范围是一个 AP 分区。
`factory_sha256` 默认是作者同板备份的校验值，换板时导出本板备份的 SHA-256；先检查原厂备份，再生成并核对即将交给烧录器的文件：

```bash
set -e
lab="${lab:-$PWD/openvela_BK7258_lab}"
out="${out:-cmake_out/r1_nsh_perf}"
factory="${factory:-$HOME/flashdump/FACTORY_BACKUP_8MB.bin}"
factory_sha256="${factory_sha256:-3f9e0e41da53f8675225f035cf49df9a3c02498c0746a24fd06ebcbe43cfe39c}"
image_dir="${image_dir:-$(mktemp -d "$HOME/flashdump/nsh-r1.XXXXXX")}"
nuttx_image="${nuttx_image:-$PWD/$out/nuttx.bin}"
port="${port:-${BK7258_PORT:-/dev/ttyUSB0}}"
echo "$factory_sha256  $factory" | sha256sum -c -
python3 "$lab/tools/build_image/make_bk7258_linear_crc_image.py" \
  --factory "$factory" --ap "$nuttx_image" --output "$image_dir/full.bin" --ap-output "$image_dir/ap-only.bin"
python3 "$lab/tools/build_image/verify_bk7258_linear_crc_image.py" \
  --base "$factory" --ap "$nuttx_image" --image "$image_dir/full.bin" --ap-update "$image_dir/ap-only.bin"
loader="${BK7258_BK_LOADER:-$HOME/tools/bk_loader}"
export BK7258_BK_LOADER="$loader"
cd "$loader"
python3 -u "$lab/tools/bringup/bk_run.py" download \
  -p "$port" -b 460800 -s 0x2db000 -i "$image_dir/ap-only.bin" -d 3
BK7258_PORT="$port" python3 "$lab/tools/bringup/catch2.py"
```

`catch2.py` 让芯片退出烧录模式，采集 30 秒日志后释放串口。板子的测试结果、启动诊断和恢复入口见 [perfbench 测试结果](../../evidence/r1-perfbench/README.md)、[启动经验](../../docs/experience/bk7258-r1-bringup.md)、[烧录和恢复 skill](../../.agents/skills/bk7258-flash-recover/SKILL.md)。

在原厂串口运行 `cpu1 perfbench all 3` 可短测四项；最后的数字是内存负载秒数，省略时为 1800。
要做两轮完整验收，先退出串口终端，再在虚拟机运行：

```bash
python3 "$lab/tools/bringup/run_perfbench.py" --output "$image_dir/perf-results"
```

每轮会软件复位 10 次，然后测调度、片上 RAM 拷贝及连续 1805 秒的内存分配。启动分别从 AP 系统计时开始量到提示符进入发送队列、从主机发送复位量到串口收到提示符。每轮结束后再验证新的 Shell 命令。

调度测试由一个 20 毫秒周期任务同时唤醒一组工作线程。唤醒延迟从发信号量前量到线程恢复执行；周期任务的迟到量还包含系统 10 毫秒节拍对半节拍截止时间的取整。短间隔用 CPU 周期计数，长测同时核对主机时间。

`console.uart` 保留原始字节，`events.txt` 记录主机单调时间和指标。用同一脚本的 `--recheck "$image_dir/perf-results/events.txt"` 可离线复核。退出码 2 表示两轮均跑完，但有指标偏差达到或超过 5%；最大空闲块按相同分钟比较。

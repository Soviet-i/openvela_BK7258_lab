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
`cpu1 lcdtest dual [right_frames]` 同时刷新两屏（左屏 1 帧、右屏 `right_frames` 帧，默认 10），用于验证独立锁和发送缓冲下两屏传输可以重叠。
`cpu1 lcdtest teprobe [pin[,pin...]]` 轮流开关两屏的 TE 输出（0x35/0x34），在 200 ms 窗口内统计空闲 GPIO 的跳变次数；不带引脚时跳过已占用引脚，显式给出引脚时强制探测。R1 上全部非保留 GPIO 均未测到 TE 脉冲，记录见 `evidence/lcd-teprobe/console.txt`。
`cpu1 lcdtest keys [seconds]` 将 P13/P12/P8 配置为上拉输入并每 20 ms 轮询，打印 S1/S2/S3 按下/松开（默认 10 秒）。
其他应用可通过标准 NuttX LCD 设备接口访问 `/dev/lcd0`、`/dev/lcd1`：视频信息、`PUTAREA`/`PUTRUN`、电源和旋转 ioctl；两屏各有独立互斥锁和 512 字节发送缓冲，可并发刷新，左屏位操作整屏约 1.1 秒，适合低速界面，右屏 SPI1（默认 13 MHz）整屏约 51 毫秒，摄像头预览可直接写入原始 RGB565 帧；两屏共用 3.3 V 电源与背光；驱动暂不支持 `getrun` 回读、异步刷新和 VSYNC。

## 屏幕选用建议

两块 GC9D01 面板规格相同（160×160、RGB565），但主机接口速率差异明显：左屏 `/dev/lcd0` 采用 GPIO 位操作，裸驱动整帧刷新约 1.07 秒（阶段 4 为约 1.42 秒），LVGL 首次整屏刷新约 1.40 秒；右屏 `/dev/lcd1` 采用 SPI1 13 MHz（`CONFIG_BK7258_LCD_SPI_CLK_DIV=1`），裸驱动整帧刷新约 51 毫秒（约 984 KB/s），LVGL 首次整屏刷新约 0.36 秒；回退到 6.5 MHz（DIV=3）时裸驱动整帧约 118 毫秒。右屏裸驱动整帧耗时约为左屏的 1/21。

据此，界面选屏遵循以下原则：

- 静态或低频界面（文字、状态、进度条、圆环校准及约 1 秒级刷新）在 `/dev/lcd0` 与 `/dev/lcd1` 上均可正常使用，可按左右布局需要分配。
- 高频刷新界面、动画和实时图像预览推荐使用 `/dev/lcd1`（SPI1 右屏），以获得更高的刷新帧率；实时图像应绕过 LVGL，直接通过 `PUTAREA`/`PUTRUN` 写入 RGB565 帧或较大条带。
- `/dev/lcd0`（位操作左屏）受总线速率限制，整帧约 1.1 秒，仅适用于低速界面，不宜承担实时图像刷新。

R1 没有把 TE 接到 BK7258 GPIO，运行期按脏区局部刷新限制撕裂范围；需要整屏更新时先关闭显示、写完 GRAM 再打开。

上述结论基于阶段 4、阶段 6 的性能与界面实测和阶段 7 双屏并发验证，见 `evidence/lcd-stage4/`、`evidence/lcd-stage6/` 与 `evidence/lcd-stage7/`。

## 双屏并发与共享电源语义

两屏各自持有互斥锁和 512 字节发送缓冲，同一面板的像素写入与旋转、电源命令串行，两屏之间的刷新可以重叠；发送缓冲拆分后右屏整帧由约 45 毫秒变为约 51 毫秒，SRAM 占用保持不变。
3.3 V 电源在驱动初始化时统一打开，背光（GPIO25）由两屏共用：任一面板通过 `SETPOWER(1)` 保持显示时背光保持点亮，只有两屏都 `SETPOWER(0)` 后背光才熄灭；`GETPOWER` 只反映本面板的显示开关状态，关闭一屏不会改变另一屏的显示与背光。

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
`lcdui` 启动时关闭显示与共用背光，首帧完整写入两屏 GRAM 后再打开；退出后保留最后画面。
两屏均为圆形可见区，界面元素放在中心安全圆内；左右屏初始化完成后从零开始按 1 秒同步刷新，结束时补画一次最终秒数。

默认右屏使用 13 MHz SPI 时钟（`CONFIG_BK7258_LCD_SPI_CLK_DIV=1`）；若遇到信号完整性问题，可在 `ui/defconfig` 将 `CONFIG_BK7258_LCD_SPI_CLK_DIV` 改为 3（6.5 MHz）并用新构建目录重测。

## 构建摄像头双缓冲与实时预览

`camera` 配置在 `lcd` 基础上打开 `CONFIG_BK7258_PSRAM`、`CONFIG_BK7258_CAMERA`、`CONFIG_EXAMPLES_CAMTEST`
与 `CONFIG_ARMV8M_ICACHE`，驱动 GC2145 DVP 摄像头（640×480 VYUY），在 CPU1 专用 AP PSRAM 堆分配两块
64 字节对齐的乒乓帧缓（约 1.2 MB），通过 16 行片上 SRAM 条带转 RGB565 并水平镜像输出至高速右屏 `/dev/lcd1`。

```bash
set -e
out="${out:-cmake_out/r1_cam}"
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/camera --cmake -b "$out" -j2
```

打包和烧录沿用下面流程，把 `out` 改为 `cmake_out/r1_cam`。启动后在原厂串口运行：

- `cpu1 camtest id`：确认传感器 ID（`GC2145 = 0x2145`）。
- `cpu1 camtest init` / `cpu1 camtest stream 60`：实测纯采集 **27.6 fps**，60/60 乒乓切换，0 丢帧、0 错误。
- `cpu1 camtest preview 250 1`：在 `/dev/lcd1` 实时预览，开启 I-Cache 后转码由 151.4 ms 降至 **4.7 ms**，
  刷屏 **40.2 ms**，预览帧率由 4.6 fps 提升至 **13.8 fps**。
- `cpu1 camtest cycle 10 15`：10 轮连续初始化—采集—停流均通过，停流后 PSRAM 回落至堆元数据 392 B（0 泄漏）。
- 10 分钟连续预览压测（`cpu1 camtest preview 8300 1`）：8300/8300 帧稳跑 13.8 fps，无花屏或崩溃，
  原始日志见 [evidence/cam-stage1/](../../evidence/cam-stage1/console.txt)。

## 双屏摄像头界面

`camui` 配置同时启用摄像头、PSRAM、I-Cache 和 LVGL，新增 `app/camui`：左屏 `/dev/lcd0` 用 LVGL 每秒显示预览帧率，右屏 `/dev/lcd1` 由摄像头预览直接刷新 160×160 画面。摄像头驱动新增 `bk7258_camera_preview_run()` 帧回调接口，供应用线程统计已显示帧数；板级 `bk7258_keys.c` 以 20 ms 轮询和消抖读取 R1 按键 S1=P13、S2=P12、S3=P8（低电平有效），camui 按键线程优先级 150、每 10 ms 采样并在首次按下时锁存，避免摄像头刷屏忙等期间漏按；退出时停止采集并释放 PSRAM 双缓冲。

```bash
set -e
out="${out:-cmake_out/r1_camui}"
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/camui --cmake -b "$out" -j3
```

启动后在原厂串口运行 `cpu1 camui [seconds]`（不带参数或 0 持续运行，正数运行指定秒数）。运行中短按 S1 暂停（右屏清黑、左屏显示 `00.0`），再按恢复预览，短按 S3 退出（时长到期同样退出），退出时先关闭两屏、将左右 GRAM 清黑后再同时点亮，S2 为电源键不处理。不带参数经 S1 暂停/恢复后由 S3 退出、以及定时 5 秒 62 帧（12.0 fps）的实测记录见 [evidence/camui-keys/](../../evidence/camui-keys/console.txt)；10 秒 129 帧（12.7 fps）与连续运行记录见 [evidence/camui-stage1/](../../evidence/camui-stage1/console.txt)，退出后 PSRAM 仅 392 B 堆元数据、Umem 占用 20448 B。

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

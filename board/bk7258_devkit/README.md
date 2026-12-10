# BK7258 DevKit R1 板级适配

CPU1 运行 openvela，CPU0 保留原厂固件并管理 USB 串口。打开 115200、8N1 的串口，
在原厂 `$` 后输入 `cpu1 uname -a`，会看到 NuttX 返回 `arm bk7258-devkit` 和 `nsh>`。
每条发给 NSH 的命令都加 `cpu1 ` 前缀；直接输入的命令交给原厂控制台。

## 构建最小 NSH

以下命令在 Linux 的 openvela 工作区根目录执行。板级仓库和芯片补丁需要来自同一版。
首次准备工作区时用本仓的 `openvela_BK7258_lab.xml` 初始化 `repo` 并同步。

```bash
set -e
lab="$PWD/openvela_BK7258_lab"
patch="$lab/board/bk7258_devkit/patches/nuttx-r1-mailbox.patch"
test "$(git -C nuttx rev-parse HEAD)" = ebd2bba1677d695586860ee7050f987b60bdfe06
if ! git -C nuttx apply --reverse --check "$patch" 2>/dev/null; then
  git -C nuttx apply --check "$patch"
  git -C nuttx apply "$patch"
fi
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/nsh --cmake -b cmake_out/configs_nsh_r1_verified -j3
```

产物是 `cmake_out/configs_nsh_r1_verified/nuttx.bin`。更改板级配置后，给 `-b` 选一个新的构建目录，避免旧配置覆盖新值。
R1 的芯片补丁选择原厂命令转发通道；串口缓冲、命令行和延迟回执由板级驱动处理。

## 打包和烧录

继续在同一个终端执行。这套固件与当前 R1 的原厂 CP 配套，烧写范围是一个 AP 分区。
先检查原厂备份，再生成并核对即将交给烧录器的文件：

```bash
factory=/home/ubuntu/flashdump/FACTORY_BACKUP_8MB.bin
echo "3f9e0e41da53f8675225f035cf49df9a3c02498c0746a24fd06ebcbe43cfe39c  $factory" | sha256sum -c -
image_dir=$(mktemp -d /home/ubuntu/flashdump/nsh-r1.XXXXXX)
ap="$PWD/cmake_out/configs_nsh_r1_verified/nuttx.bin"
python3 "$lab/tools/build_image/make_bk7258_linear_crc_image.py" \
  --factory "$factory" --ap "$ap" --output "$image_dir/full.bin" --ap-output "$image_dir/ap-only.bin"
python3 "$lab/tools/build_image/verify_bk7258_linear_crc_image.py" \
  --base "$factory" --ap "$ap" --image "$image_dir/full.bin" --ap-update "$image_dir/ap-only.bin"
cd /home/ubuntu/tools/bk_loader
python3 -u "$lab/tools/bringup/bk_run.py" download \
  -p /dev/ttyUSB0 -b 460800 -s 0x2db000 -i "$image_dir/ap-only.bin" -d 3
python3 "$lab/tools/bringup/catch2.py"
```

`catch2.py` 让芯片退出烧录模式，采集 30 秒日志后释放串口。板子的验证记录和恢复入口见[现场交接](../../docs/HANDOFF.md)。

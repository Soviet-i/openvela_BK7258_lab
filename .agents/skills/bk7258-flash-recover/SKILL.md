---
name: bk7258-flash-recover
description: 用 Beken UART Downloader、pyserial 和 R1 串口把 BK7258 的 nuttx.bin 打包成 AP 单分区镜像并烧录，验证可交互 NSH；烧录失败或启动无输出时恢复原厂 AP。
---

# 烧录和恢复

## 输入

- `nuttx_image`：待烧录的 `nuttx.bin`，由 `bk7258-env-build` 或同版本构建产生，与当前 R1 的原厂 CP 配套。
- `port`：R1 的 CH340 在虚拟机中通常为 `/dev/ttyUSB0`，用 `ls /dev/ttyUSB*` 确认；控制台为 115200、8N1。
- `workspace`，本仓在 `$workspace/openvela_BK7258_lab`。
- `factory`：原厂整片备份，8 MiB，**板卡专属，不能换板使用**；获取方式见下面“原厂备份”；作者同板备份的 SHA-256 必须是 `3f9e0e41da53f8675225f035cf49df9a3c02498c0746a24fd06ebcbe43cfe39c`。
- `image_dir`：空目录，用于生成镜像和保存烧录、启动日志。
- 烧录库目录 `bk_loader_dir`：Beken UART Downloader `bk_flash` v1.1.0.2；本 skill 自带源码副本 `scripts/bk_loader/`（含 `bk_loader.py`、`bkutils`、`config`，`bk_loader.py --version` 应为 `v1.1.0.2`）。`bk_run.py` 从该目录导入 `bkutils`，按下面的“准备烧录库”复制，换版本前先验证握手。
- `python3-serial`、`python3-click`、`python3-yaml`、`psmisc`（`fuser`），由 `bk7258-env-build` 安装；`pycryptodome` 用 pip 安装，系统包 `python3-pycryptodome` 提供的是 `Cryptodome` 命名空间，`bk_loader` 不能识别。

## 原厂备份

- 与项目作者使用同一块板：从[网盘](https://pan.baidu.com/s/1ZPFRCJt3ZmDj_XmxPWBOdQ?pwd=1234)下载 `FACTORY_BACKUP_8MB.bin`（提取码 `1234`），或向作者索取，放入 `~/flashdump/`。
- 使用其他板：自行备份本板的整片 8 MiB 镜像，放入 `~/flashdump/`，并将 `factory` 指向该文件；不能使用上面的备份。本 skill 和板级 README 里的固定校验值只对应作者的板子，换板后按本板备份核对。

### 备份本板

在能响应 `reset` 的固件上，用 `bk_run.py read` 备份整片 8 MiB。整片一次读取会在中途失败；本板按 1 MiB 分 8 段、`230400` 波特、`--retrycnt 20` 逐段读取，单段日志出现 `Test complete, all pass` 且文件大小为 1048576 才保留，最后拼接并计算 SHA-256。

```bash
set -euo pipefail
: "${lab:?}" "${port:?}" "${BK7258_BK_LOADER:?}"
backup="${backup:-$HOME/flashdump/FACTORY_BACKUP_8MB.bin}"
chunk_dir="$HOME/flashdump/chunks"
test ! -e "$backup"
mkdir -p "$chunk_dir"
for i in $(seq 0 7); do
  raw="$chunk_dir/chunk$i.raw"
  if [ -s "$raw" ] && [ "$(stat -c%s "$raw")" = 1048576 ]; then
    continue
  fi
  start=$(printf '0x%x' $((i * 0x100000)))
  ok=0
  for attempt in 1 2 3; do
    log="$chunk_dir/chunk$i.$attempt.log"
    if python3 "$lab/tools/bringup/bk_run.py" read -p "$port" -b 230400 \
        --retrycnt 20 -o "$chunk_dir" -f "chunk$i.bin@$start-0x100000" > "$log" 2>&1 \
      && grep -q "Test complete, all pass" "$log"; then
      f=$(ls -t "$chunk_dir"/chunk${i}_*.bin 2>/dev/null | head -1 || true)
      if [ -n "$f" ] && [ "$(stat -c%s "$f")" = 1048576 ]; then
        mv "$f" "$raw"
        ok=1
        break
      fi
    fi
  done
  test "$ok" = 1 || { echo "chunk$i failed, see $chunk_dir"; exit 1; }
done
cat "$chunk_dir"/chunk{0,1,2,3,4,5,6,7}.raw > "$backup.tmp"
test "$(stat -c%s "$backup.tmp")" = 8388608
mv "$backup.tmp" "$backup"
sha256sum "$backup"
```

分段日志中的 `chip response truncated` 警告可能仍出现，以 `Test complete, all pass`、段大小和最终 SHA-256 为准；读取期间不要移动板子或占用串口。把最终 SHA-256 记录到本机，打包和恢复时分别用 `factory_sha256` 和 `factory_ap_sha256` 传入。

## 准备烧录库

skill 自带已验证的 `scripts/bk_loader/`。在仓库根执行：

```bash
mkdir -p "$HOME/tools/bk_loader"
cp -a .agents/skills/bk7258-flash-recover/scripts/bk_loader/. "$HOME/tools/bk_loader/"
python3 -c 'import Crypto' 2>/dev/null || python3 -m pip install --user pycryptodome
python3 "$HOME/tools/bk_loader/bk_loader.py" --version
```

看到 `v1.1.0.2` 后，用 `bk_loader_dir="$HOME/tools/bk_loader"`。不复制也可以，直接把 `bk_loader_dir` 指向 skill 内的 `scripts/bk_loader` 的绝对路径。这个目录只有源码，运行日志和缓存没有复制。

`docs/path/local.md` 记录当前开发机路径；换机器时不要把其中的绝对路径当成自己的，按本机实际路径设置 `workspace` 和 `factory`。

在 `$workspace` 下用同一个 shell 设置变量，并在同一 shell 中执行 README 的命令块；不要拆到两个终端。

```bash
workspace="<虚拟机工作区>"   # 本机实际路径；示例见 docs/path/local.md
lab="$workspace/openvela_BK7258_lab"
nuttx_image="$workspace/cmake_out/r1_nsh_perf/nuttx.bin"   # 换成实际镜像；若 skill 1 改过 out，这里同步改
factory="<原厂备份>"   # 本机实际路径；示例见 docs/path/local.md
image_dir=$(mktemp -d)
port=/dev/ttyUSB0   # 换成实际串口
bk_loader_dir="$HOME/tools/bk_loader"   # 由 skill 的 scripts/bk_loader 拷贝到这里
export workspace lab nuttx_image factory image_dir port bk_loader_dir
export BK7258_PORT="$port"
export BK7258_BK_LOADER="$bk_loader_dir"
```

README 的命令块读取 `lab`、`factory`、`image_dir`、`nuttx_image`、`port`；`catch2.py` 读取 `BK7258_PORT`，`bk_run.py` 读取 `BK7258_BK_LOADER`。

输出：串口出现 `nsh>`，执行 `cpu1 uname -a` 返回 `arm bk7258-devkit`。恢复时原厂 AP 片段校验值一致，烧录后串口回到原厂 `$`。

## 正常流程

1. 确认串口存在且没有程序占用：

```bash
ls -l "$port"
fuser -v "$port" || true
id -nG | grep -qw dialout
```

`fuser` 有输出时先关闭占用程序（例如 miniterm、catch2 或其他烧录进程）。没有 `dialout` 组时，执行 `sudo usermod -aG dialout "$USER"` 后重新登录。

2. 核对输入：

```bash
test -s "$nuttx_image"
test -d "$lab"
test -f "$factory"
test -d "$image_dir"
test -d "$BK7258_BK_LOADER"
```

README 的打包块会用 `sha256sum -c` 校验 `factory`，必须通过；不一致时停止。

3. 按[板级说明](../../../board/bk7258_devkit/README.md)的“打包和烧录”生成 `full.bin` 和 `ap-only.bin`，并运行镜像校验。校验必须输出 `AP-only update verified`，退出码非 0 时停止。

4. 只把 `ap-only.bin` 写到 AP 分区 `0x2db000`。不要烧 `full.bin`，不要写 CP 或引导程序；README 块中的 `-p "$port"`、`-b 460800`、`-s 0x2db000`、`-i "$image_dir/ap-only.bin"` 必须保持一致。

5. README 块中的 `catch2.py` 退出烧录模式并采集 30 秒日志；它只监听并释放串口，不是交互终端。确认日志出现 `nsh>` 后，在同一个终端执行：

```bash
python3 -m serial.tools.miniterm "$port" 115200
```

在提示符下输入 `cpu1 uname -a`；必须返回 `arm bk7258-devkit`，`Ctrl+]` 退出 miniterm。每条发给 NSH 的命令都带 `cpu1 ` 前缀，不带前缀的命令交给原厂控制台；只看到原厂 `$` 或原厂命令回显，不能算进入 NSH。

## 复位

板子正在运行、需要重启时，在 115200 控制台的原厂 `$` 下输入 `reset`（不带 `cpu1 ` 前缀）。原厂 Shell 的 `help` 列出 `reset: reboot device (software reset)`；正常会看到 `reset_cpu1_core at: 022b0000`、`NuttShell (NSH)` 和 `nsh>`。`bk_run.py` 在烧录握手前会自动发送同一个 `reset`，`catch2.py` 只在 bootrom 阶段发送 REBOOT，`run_perfbench.py` 的软件复位也使用它；CH340 的 DTR/RTS 没有接芯片复位，不要依赖。

## 预期证据

- 镜像校验通过，记录 `ap-only.bin` 和 `full.bin` 的 SHA-256。
- `bk_run.py download` 退出码为 0，日志中有 bootrom 握手成功和写入 AP 分区的内容。
- `catch2.py` 的日志包含 `nsh>`；miniterm 中 `cpu1 uname -a` 返回 `arm bk7258-devkit`。
- 恢复原厂后，串口回到原厂 `$`，日志包含 `cpu0 receive the cpu1 boot success event`，原厂 AP 片段校验值一致。

## 失败分支

### 串口不存在或被占用

- 设备不存在时换数据线，确认是 CH340 的 USB 串口，并检查 `/dev/ttyUSB*` 是否出现。
- 串口打不开、报 EIO 或节点消失时，先重新确认 `/dev/ttyUSB*`；CH340 可能重新枚举成另一个编号（实测 `/dev/ttyUSB1` 变成 `/dev/ttyUSB0`），用新节点继续，不要改板子。
- `fuser` 显示占用时关闭占用程序；不要同时开两个终端操作同一端口。
- 权限不足时补齐 `dialout` 组并重新登录。端口不是 `/dev/ttyUSB0` 时，改上面的 `port` 和 `BK7258_PORT`。

### 烧录失败

- 先确认镜像校验通过、`factory` 校验值正确、`nuttx_image` 与当前 CP 配套；不要用 `full.bin` 代替。
- 查看 `bk_run.py` 是否出现 `[handshake] bootrom ready` 或 `[handshake] bootrom already resident`。没有握手时，确认 CP 仍在运行，然后最多重试一次；连续失败不要反复写，转恢复流程。
- 出现 `import bkutils` 或找不到 `bk_loader` 时，检查 `BK7258_BK_LOADER`、`bk_loader_dir`、目录中的 `bkutils` 和版本；不要只拷 `bk_loader.py`。

### 启动无输出

- 先看 `/tmp/bootlog.txt` 是否包含 `cpu0 receive the cpu1 boot success event`。没有该行时先查 CP 对 CPU1 的启动握手；有该行但没有 `nsh>` 时查 AP 向量和内核初始化。
- 按[启动经验](../../../docs/experience/bk7258-r1-bringup.md)的“启动依据”，用**同一次构建**的 ELF 比较向量并查 `g_nx_initstate`（`06` 表示进入空闲循环，`08` 表示进入致命错误处理）；只改 CP 的启动标志字节不能建立握手，不能作为修复。无法定位时先刷回原厂 AP，恢复可启动状态后再分析；不要在无输出的板上继续改固件。

### 刷回原厂

1. 准备原厂 AP 片段并校验：

```bash
set -euo pipefail
: "${factory:?}" "${image_dir:?}"
factory_ap="$image_dir/factory-ap-only.bin"
if [ ! -f "$factory_ap" ]; then
  dd if="$factory" of="$factory_ap" bs=1 skip=$((0x2db000)) count=$((0x176000)) status=none
fi
factory_ap_sha256="${factory_ap_sha256:-5d183221537fce4bb4c91b24186d2415d88001d8dde94e89ee83c75fe1c2f4d7}"
echo "$factory_ap_sha256  $factory_ap" | sha256sum -c -
```

校验失败时 `set -e` 会停止，不要继续执行写入。已有的、校验值相同的原厂 AP 片段也可直接使用。其他板把 `factory_ap_sha256` 设为从本板备份提取出的片段 SHA-256；不要把其他板子的备份或 AP 片段写进来。

2. 用 README 中相同的 `bk_run.py download` 参数，只把 `-i` 换成 `$factory_ap`，地址仍为 `0x2db000`。写入后运行 `catch2.py`，确认原厂 `$` 和 CP 启动日志恢复。

3. 恢复后仍无串口输出时，停止烧录；问题已不在 AP，检查供电、串口和 CP，不要整片擦除。

## 适用边界

- 适用于 BK7258 DevKit R1 的原厂 CP 配合 openvela AP 的场景；换板、换 CP 或分区布局变化后要重新验证。
- 原厂整片备份是板卡专属数据；恢复必须使用本板备份或其 AP 片段。
- 只烧 AP 分区；整片擦除、CP 更新和厂商 SDK 烧录不在本 skill 内。串口、烧录库路径和 `bk_loader` 版本以现场为准。

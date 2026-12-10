# 交接文档：BK7258 上的 openvela 启动（给 Codex）

本文件记录一个人的工作现场：做到了哪一步、卡在哪、哪些结论已经用真实硬件验证过。
读完后应能直接接手，不需要重新推导地址。

## 一、任务是什么

把 openvela（NuttX）跑在 BK7258 DevKit R1 v1.1 上，让串口出现 `nsh>` 提示符，
作为课程期末实验的基础。后续再按 `docs/BK7258-实时图像通路优化方案.md` 做 W1–W5 的
图像通路优化。

当前处于「最小 NSH 系统第一次上板」阶段，还没进过 shell。

## 二、结论速览

| 项 | 状态 |
| --- | --- |
| 镜像打包格式 | 已验证正确，回读逐字节一致 |
| AP 镜像位置与链接地址 | 已验证正确，CP 打印的启动地址与我们镜像吻合 |
| AP 的 RAM 布局 | 已验证正确，不再压 CP |
| 芯片层编译 | 通过，产物 210752 字节 |
| CPU1 是否执行我们的代码 | 已验证**是** |
| AP 的控制台输出 | **看不到，卡点之一** |
| AP ↔ CP 的 mailbox 握手 | **没建立，卡点之二** |
| `nsh>` | 没出现过 |

板子现在是**原厂固件**，能正常启动到 `$` 提示符，随时可以重新烧。

## 三、路径索引

### Windows 侧（本仓库）

```
D:\233\code\openvelaLab\openvela_BK7258_lab     ← 板级/应用仓库（本仓），工作区根
  board\bk7258_devkit\scripts\bk7258_flash.ld   ← 链接脚本，地址基准
  board\bk7258_devkit\src\board_boot.c          ← 板级启动，PWC 握手在这里
  board\bk7258_devkit\configs\bk7258-devkit\nsh\defconfig
  tools\build_image\make_bk7258_linear_crc_image.py
  tools\build_image\verify_bk7258_linear_crc_image.py
  tools\build_image\test_linear_crc_image.py
  docs\ARCHITECTURE.md
  docs\BK7258-实时图像通路优化方案.md
  docs\reference\课程实验指导手册.md
```

### 虚拟机侧

```
ubuntu@192.168.40.128
~/bk7258-ws/                         openvela 源码树（repo 管理）
~/bk7258-ws/nuttx/                   nuttx，钉在 ebd2bba167
~/bk7258-ws/apps/                    apps，钉在 dcc6a95c3
~/bk7258-ws/openvela_BK7258_lab/     本仓库在虚拟机里的克隆
~/bk7258-ws/cmake_out/configs_nsh/   构建输出，nuttx.bin 在这里
~/tools/bk_loader/                   烧录工具 v1.1.0.2
~/flashdump/                         镜像与备份
```

SSH 连接（Windows 侧 `~/.ssh` 不可写，必须指定已知主机文件）：

```powershell
ssh -o BatchMode=yes -o StrictHostKeyChecking=accept-new `
    -o UserKnownHostsFile="D:\233\code\openvelaLab\openvela_BK7258_lab\.vm_known_hosts" `
    ubuntu@192.168.40.128 "<命令>"
```

注意：这个虚拟机的 ping 是不通的（NAT 屏蔽 ICMP），只能用 SSH 测连通性。
串口是 `192.168.40.128` 里的 `/dev/ttyUSB0`（CH340，`1a86:7523`）。
SSH 偶尔会报 `kex_exchange_identification: Connection closed`，重试即可，虚拟机本身没挂。

### 虚拟机内的辅助脚本

仓库里 `tools/bringup/` 存了权威副本，虚拟机 `/tmp` 里跑的那份重启会丢。
下表按用途说明，拷到虚拟机后 `chmod +x` 即可。

| 脚本 | 作用 |
| --- | --- |
| `relink.sh` | 删掉 ELF/bin 后全量重建，改链接脚本或改源码后用 |
| `cleanbuild.sh` | 删 `cmake_out/configs_nsh` 后重新 configure，改 defconfig 后用 |
| `pack2.sh` | 按真实分区表打包 + 校验 + 跑自测 |
| `flash2.sh` | 烧录并采集启动日志 |
| `restore2.sh` | 恢复原厂固件并验证 |
| `catch2.py` | 找到 bootrom、发重启帧、抓 30 秒控制台到 `/tmp/bootlog.txt` |
| `bk_run.py` | bk_loader 的包装补丁（握手修正），**烧录必须用它，不能用原版** |
| `disasm.py` | 把 CP/AP 分区解码成载荷视图，供反汇编 |
| `patch_flag.py` | 探针：往 CP 的启动标志写 1，用来验证 CPU1 是否在跑 |
| `patch_bisect.py` | 把启动标志的写入点从 `__start` 挪到 `bk7258_start()` |
| `patch_probe3.py` | 全套 UART 探针 + 启动标志，记录 AP 走到了哪一步 |

`bk_run.py` 修补了三处，缺一不可：

1. 先探测候选波特率 `(115200, 1000000, 1500000, 2000000, 921600, 460800)`，
   因为上一次会话可能把 bootrom 留在高波特率上。
2. LinkCheck 必须匹配**完整 8 字节** `04 0e 05 01 e0 fc 01 00`，窗口 2 ms。
   只匹配前 4 字节会让握手不完整，芯片随即跳回固件。
3. `write_cmd_and_wait_response` 超时下限抬到 3.0 秒（读 flash MID 需要）。

板子的 CH340 的 DTR/RTS **没有**接到芯片复位脚，所以不需要手按 RST；
用软件 `reset` 命令进 bootrom。

## 四、已经验证过的硬事实

以下数值全部来自真机回读或真机日志，**不要重新推导**。

### 4.1 真实分区表

在 8 MB 镜像的物理地址 `0x8c28c`，20 字节步长的条目：

| 分区 | 起始 | 大小 | 结束 |
| --- | --- | --- | --- |
| `bootloader` | `0x0` | `0x11000` | `0x11000` |
| `application`（CP） | `0x11000` | `0x2ca000` | `0x2db000` |
| `ota` | `0x4c8000` | `0x31f000` | `0x7e7000` |
| `application1`（AP） | `0x2db000` | `0x176000` | `0x451000` |

**分区表里的地址是编码地址，载荷/XIP 地址 = 编码地址 ÷ 34 × 32。**
（每 32 字节载荷后跟 2 字节大端 CRC16。）

AP：`0x2db000 ÷ 34 × 32 = 0x2b0000`，XIP 即 `0x022b0000`。
`0x2db000 mod 34 == 0`，整除。CP 日志打印的 `reset_cpu1_core at: 022b0000`
与此精确吻合，这是最强的一致性证据。

**参考实现（470 那套）的打包脚本是错的**：它把 AP 写到 `0x165000`，
而 CP 占 `0x11000..0x2db000`，等于把 CP 从中间斩断。症状是烧完串口全静默。
本仓库已经把常量改对了。

### 4.2 内存布局

芯片 640 KiB SRAM，窗口 `0x28000000`–`0x280a0000`。

官方布局顺序：`|spinlock|hardware acc|ap sram|cp sram|pwr-mng|swap|`

实测：厂商 CP 的向量表 SP = `0x2803c800`；厂商 AP 的向量表 SP = `0x28090000`。
按 1 KiB 直方图统计厂商固件的访存，CP 占 `0x28010000..0x2805f800`，
AP 占 `0x28058400..0x28061c00`。

最终选定 **AP RAM = `0x28058000`，长 `0x1b800`（110 KiB）**，SWAP 在 `0x2809f800`。
原来用 `0x28010000` 会压掉 CP 288 KB，症状是 `stack overflow: main` 和 `malloc_risk`。

### 4.3 芯片内的其它关键地址

| 名字 | 值 | 来源 |
| --- | --- | --- |
| flash XIP 基址 | `0x02000000` | — |
| AP XIP 基址 | `0x022b0000` | 分区表推算，CP 日志印证 |
| CP XIP 基址 | `0x02010000` | CP 向量表 RV `0x020dafa1` 反推 |
| CPU1 启动地址寄存器 | CP 打印 `reset_cpu1_core at: 022b0000` | 串口 |
| `0x20000000` | `BK7258_DTCM_CPU_ID` | 芯片头文件 |
| 控制台 UART（疑似） | `0x44810000` | 见下方「卡点一」 |
| 其它 UART 基址 | `0x44820000`、`0x45830000`、`0x45840000` | 固件里搜出的常量 |
| 芯片 ID | `0x72360101` | 串口 |
| flash MID | `0x1765c8` = GD25WQ64E，8 MB | 串口 |
| flash UID | `3136165330` | 串口 |

**注意一个已确认的坑**：芯片层
`nuttx/arch/arm/src/bk7258/hardware/bk7258_memorymap.h` 里
`BK7258_UART1_BASE` 写的是 `0x45830000`，但厂商固件中真正被大量引用的控制台
UART 基址是 `0x44810000`。`hardware/bk7258_uart.h` 里的寄存器偏移
（`+0x10` CONFIG、`+0x14` FIFO_CONFIG、`+0x18` FIFO_STATUS、`+0x1c` FIFO_PORT、
`+0x20` INT_ENABLE、`+0x24` INT_STATUS）与厂商驱动结构一致，只有基址可疑。

### 4.4 镜像格式与打包

```bash
python3 ~/bk7258-ws/openvela_BK7258_lab/tools/build_image/make_bk7258_linear_crc_image.py \
  --factory ~/flashdump/FACTORY_BACKUP_8MB.bin \
  --ap ~/bk7258-ws/cmake_out/configs_nsh/nuttx.bin \
  --output ~/flashdump/openvela-bk7258-8MB.bin \
  --update-output ~/flashdump/openvela-ap-update.bin
```

打包脚本的常量必须是：

```
CP_START, CP_SIZE = 0x11000, 0x2CA000
AP_START, AP_SIZE = 0x2DB000, 0x176000
```

`tools/bringup/pack2.sh` 会顺带调用校验脚本和 4 个自测用例，全部通过才继续。

### 4.5 原厂备份

`~/flashdump/FACTORY_BACKUP_8MB.bin`，8388608 字节，
sha256 `3f9e0e41da53f8675225f035cf49df9a3c02498c0746a24fd06ebcbe43cfe39c`。
任何把板子搞坏的情况都可以用它 120 秒恢复。已被反复验证有效。

## 五、仓库与虚拟机的改动

### 5.1 本仓库（代码改动在 `23b5b2e`，其后只有文档提交）

1. `tools/build_image/make_bk7258_linear_crc_image.py`：分区常量改成真实值。
2. `board/bk7258_devkit/scripts/bk7258_flash.ld`：
   - `FLASH ORIGIN = 0x022b0000, LENGTH = 0x00160000`
   - `RAM ORIGIN = 0x28058000, LENGTH = 0x0001b800`
   - `SWAP = 0x2809f800 / 0x800`
   - `.cpu1_stack (NOLOAD)`（`0x400`）挪到 `.idle_stack`（`0x1000`）**之前**，
     因为 `__heap_start` 是按 `.idle_stack` 末尾推出来的，原来堆和 CPU1 栈重叠。
3. `board/bk7258_devkit/configs/bk7258-devkit/nsh/defconfig`：
   裁掉全部 `CONFIG_NET*`、`CONFIG_MBEDTLS*`、`CONFIG_NETUTILS_CJSON`、
   `CONFIG_NETUTILS_NTPCLIENT*`、`CONFIG_IOB_*`、`CONFIG_WIRELESS*`；
   `CONFIG_RAM_START=0x28058000`、`CONFIG_RAM_SIZE=112640`。
   裁剪原因：RAM 只有 110 KiB，不裁的话需求 159680 字节放不下。
4. `board/bk7258_devkit/src/board_boot.c`：
   `board_early_initialize()` 里补了一句
   `(void)bk7258_mailbox_send_pwc(0x05, 1, 0, 0);`，
   `#define BK7258_BOARD_PWC_CPU1_BOOT_READY 0x05u`。
5. `README.md`、`docs/ARCHITECTURE.md` 里的地址同步更新。

远端 `https://github.com/Soviet-i/openvela_BK7258_lab` 的 `main`/`develop`
**还停在 `0a5dd03`，`23b5b2e` 没有推上去**。Windows 侧没有 GitHub 凭据，
推送必须走虚拟机（私钥 `~/.ssh/id_ed25519_github`，`~/.ssh/config` 把
`github.com` 指向 `ssh.github.com:443`，因为本网络 22 端口不通）：

```
git bundle create lab.bundle --all
scp lab.bundle → 虚拟机
虚拟机内 git fetch ./lab.bundle 之后 push
```

### 5.2 虚拟机里的 nuttx 改动（唯一一处，**没有**进本仓库）

`~/bk7258-ws/nuttx/arch/arm/src/bk7258/hardware/bk7258_memorymap.h`
（原文件备份为同目录 `bk7258_memorymap.h.orig`）：

```diff
-#define BK7258_AP_FLASH_BASE       0x02150000u
-#define BK7258_AP_FLASH_SIZE       0x003d0000u
+#define BK7258_AP_FLASH_BASE       0x022b0000u
+#define BK7258_AP_FLASH_SIZE       0x00160000u

-#define BK7258_AP_RAM_BASE         0x28010000u
-#define BK7258_AP_RAM_SIZE         0x00054000u
+#define BK7258_AP_RAM_BASE         0x28058000u
+#define BK7258_AP_RAM_SIZE         0x0001b800u
```

这处改动只影响 MPU 区域表。**但当前 `CONFIG_ARM_MPU` 没打开**，所以它其实没生效
（见卡点三）。

`bk7258_start.c` 已恢复原样，探针版本另存为同目录
`bk7258_start.c.probe_keep`，需要时可以直接用。

### 5.3 构建产物的基准值

干净重建后：`nuttx.bin` 210752 字节，
sha256 `879c0326d7d55c7e0a16ff5710075f8cf5e51f12ba3e68efcf032b404cb2069b`，
向量 `SP=0x280600c8 RV=0x022b0341`，FLASH 14.62%，RAM 29.27%。
如果重建后 hash 变了而你没改源码，说明构建缓存没清干净。

## 六、卡在哪

有三个卡点，按重要性排序。

### 卡点一：看不到 AP 的任何输出

**已确认的事实**：CPU1 确实在跑我们的代码（见卡点二里的验证方法），
但无论怎么插桩，串口上都没有一个字节来自 AP。

试过两种 UART 基址都不通：

- `0x45830000 + 0x18/0x1c`（芯片头文件里写的 `BK7258_UART1_BASE`）
- `0x44810000 + 0x18/0x1c`（厂商固件里引用最多的那个 UART）

探针函数是这样写的（`bk7258_start.c` 里，直接从 FIFO_PORT 轮询写入，
不配置任何寄存器，所以不会破坏 CP 的运行）：

```c
#define AP_PROBE_UART_BASE    0x44810000u
#define AP_PROBE_FIFO_STATUS  (AP_PROBE_UART_BASE + 0x18u)
#define AP_PROBE_FIFO_PORT    (AP_PROBE_UART_BASE + 0x1cu)

static void ap_probe(const char *s)
{
  while (*s != '\0')
    {
      int guard = 1000000;
      while ((getreg32(AP_PROBE_FIFO_STATUS) & (1u << 20)) == 0 && --guard > 0)
        {
        }

      putreg32((uint32_t)(unsigned char)*s++, AP_PROBE_FIFO_PORT);
    }
}
```

一个字节都没出来。所以要么基址还是不对，要么 `FIFO_STATUS` 的
「可写」位不是 bit 20，要么写 `FIFO_PORT` 前还需要别的条件。

**建议的下一步**：不要继续猜。用反汇编确定真值。厂商 CP 固件里
`0x44810000` 有 4 处引用（`0x20e02d8`、`0x20e030c`、`0x20e0340`、`0x20e1ab0`），
把包含这几处引用的函数整体反汇编出来，找到「把参数字节写进某个偏移」的那条
`strb`，那个偏移就是 TX 口。反汇编方法见第 7.4 节。

另一条更省事的路：**放弃物理 UART，改走 AP 自己的 MB-UART 控制台**。
AP 的控制台本来就是 `CONFIG_BK7258_MB_UART0_CONSOLE=y`，
输出经 mailbox 的 UART0 通道转给 CP 打印。把这条链路打通，控制台自然就有了。
代价是要先解决卡点二。

### 卡点二：AP 与 CP 的 mailbox 握手建不起来

这是主卡点。现象（烧好固件后 30 秒日志）：

```
(382):boot_cp1 2 0 0x0 [0][0x28008d74]E_1
(382):boot_cp1 2 0 0x0 [0]E_2
(382):reset_cpu1_core at: 022b0000, start=1
(882):cp0 boot cp1[0] time out, boot cp1 fail!!!
(1382):cp0 boot cp1[1] time out, boot cp1 fail!!!
(1882):cp0 boot cp1[2] time out, boot cp1 fail!!!
```

CP 引导 CPU1 后等 500 ms，看不到 AP 的「启动就绪」就报超时，重试 3 次后放弃，
再往后每 500 ms 打一条
`media_app:E(...):media_app_mailbox_check_cpu1_state, wait timeout`，
2382 ms 时打 `hrt:E(...):IPC retry to start core1`，
10384 ms 时用 `boot_cp1 2 0 0x4` 再引导一次，最后整颗芯片重启，进入循环。

**已经查清 CP 侧的判据**（从原厂固件反汇编，函数在 `0x02131500` 附近）：

1. `boot_cp1` 先打印 `boot_cp1 get sema[%d][0x%x]`，然后在 `0x28008d74`
   这个信号量上等，超时值 20000（实际观测 500 ms）。
2. 醒来后读 **`0x28008d54` 这一个字节**：
   - 非 0 → 判定 CPU1 启动成功，不打印任何东西，继续往下走；
   - 为 0 → 打印 `cp0 boot cp1[%d] time out, boot cp1 fail!!!`，
     重试，第 3 次失败后调用 `0x020dbd90` 放弃。
3. 写这个字节的代码在 `0x021312d0`：`ldr r3, [pc, #4]`（`0x28008d54`）+ `strb r0, [r3]`，
   说明 CP 内部有个函数负责置位，正常应该由 mailbox 收到 AP 的消息后调用。

**已经用它验证出的关键结论：CPU1 在执行我们的镜像。**

把
```c
*(volatile uint8_t *)0x28008d54u = 1;
```
放进我们的启动代码后，`cp0 boot cp1[...] time out` 这三行**消失了**。
整个 30 秒只出现 `reset_cpu1_core`，没有超时。因为这个字节只有 CPU1 会写，
所以 CPU1 必然执行到了那一行。

进一步做了二分：把这行从 `__start` 的最前面挪到 `bk7258_start()` 的第一句，
也就是放到

```asm
str r0, [r1]        ; r1 = 0x20000000 (BK7258_DTCM_CPU_ID)
msr msplim, r0      ; r0 = __idle_stack_base = 0x2805f0c8
```

之后，**超时依然没有出现**。所以这两条指令和 MSPLIM 的设置都是安全的，
AP 能走到 `bk7258_start()`。

**但把这个 hack 留在里面会造成重启循环**：CP 认为 CPU1 已经起来了，
可 media mailbox 和 hrt IPC 从来没握手成功，10 秒后 CP 重新引导 CPU1，
最后整颗芯片重启。所以这是诊断手段，不是解决方案。

**正常的设计意图**（芯片层源码里的注释已经写清楚）：

- `bk7258_mailbox_channel.c:51` 附近定义 `MB_PWC_CPU1_BOOT_READY 0x05u`，
  注释说「CP 在把 CPU1 标记为就绪之前会等这个 AP 启动通知」。
- `is_boot_ready_message()` 让这条 PWC 帧在链路还在 PROBING 时就允许发出，
  专门用来打破循环依赖。
- `arm_serialinit()`（在 `up_initialize()` 里被调用）依次执行
  `bk7258_mailbox_init()` → `bk7258_mb_uart_init()` → `bk7258_mailbox_start()`。
- `board_early_initialize()`（在 `up_initialize()` 之后、`nx_bringup()` 之前）
  发 `bk7258_mailbox_send_pwc(0x05, 1, 0, 0)`。

所以正常路径应该是通的。**怀疑点在 `arm_serialinit()` 里某一步失败了**：
`bk7258_mailbox_init()` 会调两次 `kthread_create()`，
失败就走 `syslog(LOG_ERR, ...)` 然后 `return`——而此时 syslog 还没有输出通道，
一个字都不会显示，`g_initialized` 保持 false，之后 `bk7258_mailbox_send_pwc`
直接返回 `-EAGAIN`，帧被静默丢弃。**全部症状与这一条完全吻合。**

`bk7258_mailbox_send_wire()` 的门槛是：
```c
if (!g_initialized || !g_physical_started || message == NULL)
  {
    return -EAGAIN;
  }
```

**建议的下一步**：用同一个诊断手法（往 `0x28008d54` 写 1，看 CP 还超不超时）
做二分，把写标志的位置依次挪到：

1. `bk7258_start()` 第一句 —— **已做，通过**
2. `bk7258_cpu_private_initialize()` 之后
3. `bk7258_start()` 里 `nx_start()` 之前
4. `board_early_initialize()` 里，`openvela_board_initialize()` 之后
5. `board_late_initialize()` 里，`bk7258_mailbox_wait_link_ready(8000)` 之后

哪一步开始超时，问题就在它和上一步之间。每次大约 4 分钟（重建 20 秒 +
打包 10 秒 + 烧录 120 秒 + 抓日志 30 秒）。

同时建议直接读一遍 `arm_serialinit()` 的返回值处理，确认
`bk7258_mailbox_init()` 里的 `kthread_create()` 在 `up_initialize()` 阶段能否成功。
`nx_start()` 里 `g_nx_initstate = OSINIT_MEMORY` 在 646 行，
`up_initialize()` 在 714 行，所以任务列表和内存管理器都已就绪，
`kthread_create` 理论上可用，但值得用第 3 步的二分来证实。

### 卡点三：`CONFIG_ARM_MPU` 和 `CONFIG_ARMV8M_ICACHE` 都没打开

`.config` 里：

```
# CONFIG_ARM_MPU is not set
# CONFIG_ARMV8M_ICACHE is not set
```

后果：

- `bk7258_cpu_private_initialize()` 里整块 `#ifdef CONFIG_ARM_MPU` 不编译，
  MPU 从不初始化，`g_bk7258_mpu_regions` 被优化掉（ELF 里查不到这个符号）。
- 编译时会警告 `bk7258_start.c:159: warning: unused variable 'region_count'`，
  这就是证据。**看到这个警告就说明 MPU 是关的。**
- I-Cache 也不会打开，代码在 flash 上 XIP 执行，每条指令一次 flash 访问。
  芯片层注释里说实测慢到「每个像素约 1 ms」，差四个数量级。
- 更重要的是：源码里大量关于 SWAP/CP RAM 必须保持 non-cacheable 的推理
  （因为 CP 直接读这些内存，而 AP 的 cache 不会回写）都建立在这张 MPU 表上。
  MPU 关掉时这些内存是默认的 cacheable Normal 属性，
  **等链路通了以后很可能出现「AP 写了 CP 读不到旧值」的数据损坏**。

不过要注意：这是**第二优先**的问题。现在 AP 连输出都没有，先解决可见性。
等链路通了，再把 `CONFIG_ARM_MPU`（以及 `CONFIG_ARMV8M_ICACHE`）打开，
那时 `bk7258_memorymap.h` 的改动才会真正生效。

## 七、怎么干活

### 7.1 一轮改动的标准流程

```bash
# 0. 在虚拟机里设一次脚本目录
B=~/bk7258-ws/openvela_BK7258_lab/tools/bringup

# 1. 传文件（Windows 侧）
scp <改动文件> ubuntu@192.168.40.128:~/bk7258-ws/<对应路径>

# 2. 重建（二选一）
bash $B/relink.sh        # 改了源码或链接脚本
bash $B/cleanbuild.sh    # 改了 defconfig，必须用这个

# 3. 打包 + 校验
bash $B/pack2.sh

# 4. 烧录 + 抓 30 秒日志
cd ~/tools/bk_loader && python3 -u $B/bk_run.py download \
  -p /dev/ttyUSB0 -b 460800 -s 0x0 \
  -i /home/ubuntu/flashdump/openvela-bk7258-8MB.bin -d 3
sleep 3
python3 -u $B/catch2.py      # 结果写到 /tmp/bootlog.txt
```

### 7.2 两个会让改动「看起来没生效」的坑

- **改 defconfig 后必须 `rm -rf cmake_out/configs_nsh`**，否则 CMake 缓存里的旧值
  会覆盖新配置。
- **改链接脚本后必须删掉 `nuttx`/`nuttx.bin`**，否则不会重新链接。
  `relink.sh` 已经处理了。

### 7.3 恢复原厂固件

```bash
bash tools/bringup/restore2.sh
```

看到 `FOUND: '$'` 就说明原厂固件跑起来了。

### 7.4 反汇编厂商固件

```bash
python3 tools/bringup/disasm.py      # 把 CP/AP 分区解码到 ~/flashdump/factory_parts/
```

解码后的文件是**载荷视图**（已去掉 CRC），偏移 0 对应 XIP 基址：

- `cp.bin` 基址 `0x02010000`
- `ap.bin` 基址 `0x022b0000`

反汇编命令（**必须强制 thumb**，`-m arm` 会得到垃圾）：

```bash
~/bk7258-ws/prebuilts/gcc/linux-x86_64/arm-none-eabi/bin/arm-none-eabi-objdump \
  -D -b binary -m arm -M force-thumb \
  --adjust-vma=0x02010000 \
  --start-address=0x02131500 --stop-address=0x02131720 \
  ~/flashdump/factory_parts/cp.bin
```

找字符串引用的套路：先 `cp.find(b"字符串")` 得到虚拟地址，
再把该地址按小端 4 字节打包去 `cp.find()`，命中的位置就是文字池里的字面量；
紧邻它前面的代码就是要分析的函数。

### 7.5 烧录相关的硬约束

- 读整片 8 MB 最慢也要用 460800。1 Mbaud 会截断回复，读出来的数据是错的。
- 完整 8 MiB 烧录约 120–150 秒。
- 烧完芯片停在 bootrom（460800），要给重启帧 `01 e0 fc 02 0e a5` 或者
  `reset\r\n` 才会跑固件。`tools/bringup/catch2.py` 已经做了这件事。
- 写文件时不要引入 UTF-8 BOM 或 CRLF。之前 `.sh` 和 `Kconfig` 都因为这个炸过
  （`Kconfig:1: error: couldn't parse '\xef\xbb\xbf#...'`）。
  用 `write` 工具而不是 PowerShell 的 `Set-Content` 生成文件。
- 通过 `ssh "多行命令"` 传含 `"` 的字符串很容易被转义搞坏。
  稳妥做法：写一个 `.sh` 文件，`scp` 过去，再 `bash 文件`。

## 八、下一步的优先级建议

1. **先解决 AP 的可见性**（卡点一）。两条路选一条：
   - 反汇编厂商 CP 里 `0x44810000` 的 4 处引用，确定控制台 UART 基址和 TX 偏移；
   - 或者接受没有物理 UART，改为让 `arm_serialinit()` 成功、走 MB-UART 控制台。
   建议先花 20 分钟试第一条，失败就转第二条。
2. **用 `0x28008d54` 二分定位 `arm_serialinit()` 卡在哪**（卡点二）。
   这一步一旦定位，握手大概率就能修好，`nsh>` 会跟着出来。
3. 链路通了以后，删掉 `0x28008d54` 的临时写入，
   确认 `board_early_initialize()` 里的 `bk7258_mailbox_send_pwc(0x05, 1, 0, 0)`
   自己能清掉 CP 的看门狗。
4. 打开 `CONFIG_ARM_MPU` 和 `CONFIG_ARMV8M_ICACHE`，确认
   `region_count` 的警告消失、MPU 表进了 ELF，再验证一遍启动。
5. 逐步把裁掉的 `CONFIG_NET*` 和 `CONFIG_MBEDTLS*` 加回来。
6. 之后再进入 `docs/BK7258-实时图像通路优化方案.md` 的 W1–W5。

## 九、接手时的当前状态

- 板子：**原厂固件，正常运行**，串口有 `$` 提示符和 `sd_card`。
- 本仓库：`git status` 干净。代码改动停在 `23b5b2e`，
  其后只有一个只加本文档和 `tools/bringup/` 的提交，没有改任何源码。
  未推远端。
- 虚拟机 nuttx：`bk7258_start.c` 已恢复原样，
  只剩 `hardware/bk7258_memorymap.h` 一处改动（另有 `.orig` 备份）。
- 构建产物：干净重建，210752 字节，
  sha256 `879c0326d7d55c7e0a16ff5710075f8cf5e51f12ba3e68efcf032b404cb2069b`。
- 探针版本保存在 `~/bk7258-ws/nuttx/arch/arm/src/bk7258/bk7258_start.c.probe_keep`。
- 排查期间在工作区生成的临时脚本已经删掉，有用的那几个收进了 `tools/bringup/`。

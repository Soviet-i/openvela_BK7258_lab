# 交接：BK7258 DevKit R1 的 NSH 与基础压测

板上是原厂 CPU0（CP）和带 perfbench 的 openvela CPU1（AP）。使用、构建、AP 单分区烧录和长测命令见[板级说明](../board/bk7258_devkit/README.md)。
最早的 NSH 交互记录见[串口摘录](../evidence/r1-nsh-console.txt)。

## 接手现场

- Windows 仓库：`D:\233\code\openvelaLab\openvela_BK7258_lab`。
- 编译机：`ubuntu@192.168.40.128`，工程在 `~/bk7258-ws/`；板子接在虚拟机的 `/dev/ttyUSB0`（CH340）。Windows 侧 SSH 使用仓库根目录的 `.vm_known_hosts`。
- perfbench 构建目录：`~/bk7258-ws/cmake_out/configs_nsh_perfbench_dwt/`（历史目录；当前按板级说明用 `cmake_out/r1_nsh_perf`）。apps 提交为 `dcc6a95c3b323e533c98fde8fb209f99e24f0fdd`，固件未启用编译优化。`nuttx.bin` 为 212800 字节，链接时使用 32872 字节片上 RAM。
- 本轮镜像、ELF 和烧录日志在 `~/flashdump/perfbench.N3586F/w1.Yn9bvw/`，其中 `acceptance/` 存放原始串口与主机时间记录。AP 烧录文件的 SHA-256 为 `85eb8e10cf3b1a2875cf1ca742f5a203bb1fa495345e5a1b9c1353c09fcf9ae1`。
- 可回退的最小 NSH 镜像为 `~/flashdump/nsh-shell.ir246z/accepted/ap-only.bin`，SHA-256 为 `41d8c485dd6fd04b496dd2b45f41213011d854c4fef29f8de9e83a42b72a07af`。

[两轮实测事件](../evidence/r1-perfbench/events.txt)记录了共 20 次软件复位和两次长测。每轮校验并释放 224512 个内存块；主机分别观察到 1805.472 秒和 1805.477 秒的内存负载。两轮都返回 0，随后 `ps`、`free` 和带不同标记的 `echo` 均由 NSH 执行。原始 `console.uart` 共 84385 字节，SHA-256 为 `19a4a74c46e8676e9af72a2a779b3cd31596e280318a717786a381a01e8dd6a6`。

按第一轮为基准复算，81 个比较项中 23 个偏差达到或超过 5%：7 个分配耗时峰值、10 个带载空闲块快照、6 个调度指标。交互和持续负载已通过，性能重复性门槛未通过。长测结束后单独连续两次跑调度的串口记录在同级 `postcheck/`。

需要操作板子时，先确认没有别的程序占用串口。在虚拟机运行
`python3 -m serial.tools.miniterm /dev/ttyUSB0 115200` 即可接入，`Ctrl+]` 退出。

## 这块板的启动依据

8 MiB Flash 每 32 字节载荷附 2 字节大端 CRC16。原厂分区表在物理地址 `0x8c28c`，
引导程序位于 `0..0x11000`，CP 位于 `0x11000..0x2db000`，
AP 位于 `0x2db000..0x451000`（均为左闭右开）。AP 向量的执行地址是
`0x02000000 + 0x2db000 / 34 * 32 = 0x022b0000`，与 CP 的启动日志一致。
AP 的片上 RAM 从 `0x28058000` 起共 110 KiB，交换区在 `0x2809f800`。

原厂 CP 的电源通知、命令转发走不同的邮箱通道。只有先按本机实测的 FIFO 深度和
两个接收地址取到消息，CPU1 的启动通知才会得到回应。CP 的
`cpu0 receive the cpu1 boot success event` 证明引导握手成功；
板级驱动另外处理原厂 Shell 的输入与输出回执，才能进入可交互的 NSH。
诊断时段里见到的原厂 `$` 或主核回显的命令本身，都不能代替 NSH 的执行结果。

如果后续改动又造成静默，可先在 CP 的 `$` 下读 `memdump 0x022b0000 8`，
与**同次构建**的 ELF 向量比较。用工作区 `prebuilts/gcc/linux-x86_64/arm-none-eabi/bin/arm-none-eabi-nm`（arm64 主机把 `linux-x86_64` 换成 `linux-aarch64`）执行 `-nS nuttx` 找
`g_nx_initstate`：`06` 是内核进入空闲循环，`08` 是内核已进入致命错误处理。
CP 的启动标志字节在 `0x28008d54`；直接改这个字节只适合诊断，不能建立握手。
UART0 和 TIMER0 的基址分别为 `0x44820000`、`0x44810000`，可对照[厂商地址表](https://github.com/bekencorp/bk_avdk_smp/blob/4ca389311a7ef641f10b94d298dc07ee16b0f79c/ap/include/soc/bk7258/reg_base.h)。

## 恢复原厂 AP

原厂整片备份在 `~/flashdump/FACTORY_BACKUP_8MB.bin`，其校验值见板级说明。
本轮只烧 AP，恢复时用同一地址写回已验证的原厂 AP 片段：

```bash
set -e
factory_ap=/home/ubuntu/flashdump/nsh-clean.wSkvNt/factory-ap-only.bin
echo "5d183221537fce4bb4c91b24186d2415d88001d8dde94e89ee83c75fe1c2f4d7  $factory_ap" | sha256sum -c -
lab=/home/ubuntu/bk7258-ws/openvela_BK7258_lab
cd /home/ubuntu/tools/bk_loader
python3 -u "$lab/tools/bringup/bk_run.py" download -p /dev/ttyUSB0 -b 460800 -s 0x2db000 -i "$factory_ap" -d 3
python3 "$lab/tools/bringup/catch2.py"
```

原厂 AP 的向量前八字节为 `00 00 09 28 c9 a9 2c 02`。烧录工具通过运行中固件的
`reset` 命令进入 bootrom，CH340 的 DTR/RTS 未接芯片复位。本次 AP 全分区回读使用
230400，逐字节与烧录输入一致。

## 接下来

当前 NSH 和压测使用片上 RAM；原厂媒体服务仍会报告等待 CPU1 超时，外部 RAM 的
上电回包尚未核对。MPU 和指令缓存仍处于关闭状态。虚拟机芯片头文件里已有的
AP 地址改动属于此前的 MPU 准备工作，开启 MPU 前要连同 CP 共享区重新验证。
进入[图像实验](BK7258-实时图像通路优化方案.md)前，先在这版可交互固件上验证外部 RAM 的上电与读写。

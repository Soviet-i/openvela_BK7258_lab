# BK7258 R1 上电启动经验

板上是原厂 CPU0（CP）和带 perfbench 的 openvela CPU1（AP）。构建、烧录和交互步骤见[板级说明](../../board/bk7258_devkit/README.md)，恢复原厂 AP 见[烧录和恢复 skill](../../.agents/skills/bk7258-flash-recover/SKILL.md)，两轮实测结果见[perfbench 测试结果](../../evidence/r1-perfbench/README.md)。最早的 NSH 交互记录见[串口摘录](../../evidence/r1-nsh-console/console.txt)。

## 启动依据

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

## 当前边界

当前 NSH 和压测使用片上 RAM；原厂媒体服务仍会报告等待 CPU1 超时，外部 RAM 的
上电回包尚未核对。MPU 和指令缓存仍处于关闭状态。虚拟机芯片头文件里已有的
AP 地址改动属于此前的 MPU 准备工作，开启 MPU 前要连同 CP 共享区重新验证。
进入[图像实验](../BK7258-实时图像通路优化方案.md)前，先在这版可交互固件上验证外部 RAM 的上电与读写。

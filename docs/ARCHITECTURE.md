# 仓库索引

本仓是 openvela 的 BK7258 DevKit 板级仓库，随 `repo` 拉取到 openvela 工作区根目录，只保存板级代码、应用、工具与文档；openvela 全量源码由 `openvela.xml` 固定版本后拉取，不进本仓。

## 根目录

| 路径 | 内容 |
| --- | --- |
| `openvela.xml` | openvela 基线工程清单，固定 nuttx、apps 提交 |
| `openvela_BK7258_lab.xml` | 工作区入口清单，包含上一项并把本仓拉取到工作区根目录 |
| `board/bk7258_devkit/` | BK7258 DevKit 板级适配，详见下表 |
| `app/perfbench/` | NSH 基础压测，由工作区清单接入 apps 的 examples 目录 |
| `app/lcdtest/` | 双屏 GC9D01 命令行测试，由工作区清单接入 apps 的 examples 目录 |
| `app/lcdui/` | 双屏 LVGL 界面示例，由工作区清单接入 apps 的 examples 目录 |
| `app/camui/` | 左屏帧率与右屏摄像头预览应用，由工作区清单接入 apps 的 examples 目录 |
| `tools/build_image/` | 生成 BK7258 CRC 烧录镜像的脚本与自测 |
| `tools/bringup/` | 虚拟机串口、烧录与启动诊断工具 |
| `evidence/` | 构建日志、串口日志、xTS 原始输出 |
| `evidence/r1-nsh-console/` | 最早进入 NSH 的串口摘录 |
| `evidence/r1-perfbench/` | perfbench 两轮压测结果与原始串口 |
| `evidence/lcd-stage1/` | 左屏 GC9D01 初始化与测试输出 |
| `evidence/lcd-stage2/` | 双屏 GC9D01 初始化与测试输出 |
| `evidence/lcd-stage3/` | 双屏 LVGL 界面与刷新、内存测试输出 |
| `evidence/lcd-stage4/` | 界面性能实验与 lcdtest 修复验证输出 |
| `evidence/lcd-stage5/` | 圆形屏幕校准、左右屏映射与 1 秒同步刷新验证输出 |
| `evidence/lcd-stage6/` | 界面最终帧与单窗口圆环校准验证输出 |
| `evidence/lcd-stage7/` | 双屏独立锁/缓冲与共用背光语义验证输出 |
| `evidence/lcd-stage8/` | 启动先写 GRAM 后开显示的防撕裂验证输出 |
| `evidence/lcd-stage9/` | 校准圆环 16 行条带刷新验证输出 |
| `evidence/lcd-stage10/` | 探测表移出静态区后内存与测试命令回归输出 |
| `evidence/cam-stage1/` | GC2145 摄像头双缓冲功能自检、10 轮启停压测与 10 分钟连续预览日志 |
| `evidence/camui-stage1/` | camui 双屏摄像头界面运行、重入与退出内存记录 |
| `evidence/camui-keys/` | 板级按键探测、camui S1 暂停/恢复、S3 退出清黑、连续按键与定时运行内存记录 |
| `.agents/skills/` | 可复用操作指导与脚本 |
| `docs/` | 设计、方案、经验与报告 |

## 板级 `board/bk7258_devkit/`

| 文件 | 职责 |
| --- | --- |
| `Kconfig` | 板级选项 `ARCH_BOARD_BK7258_DEVKIT` 与 LCD 参数 |
| `CMakeLists.txt` | 板级构建入口 |
| `include/board.h` | 晶振频率、UART0/状态灯/按键/双屏引脚、旋转/TE ioctl 与 GPIO 寄存器掩码 |
| `include/factory_shell.h`、`src/factory_shell.c` | R1 原厂 Shell 通道、按行收命令和串口输出回执 |
| `patches/nuttx-r1-mailbox.patch` | 让固定版本的芯片层按 R1 的 FIFO、邮箱地址和通道表收发 |
| `scripts/bk7258_flash.ld` | 链接脚本：AP XIP `0x022b0000` + AP SRAM `0x28058000` |
| `src/board_boot.c` | 板级早期初始化、CP/AP 握手与 PSRAM 启动、procfs 挂载、LCD 注册 |
| `src/bk7258_gc9d01.c` | GC9D01 SPI1/位操作驱动、`/dev/lcd0` 与 `/dev/lcd1` 设备接口 |
| `src/CMakeLists.txt` | 板级源文件登记与链接脚本传递 |
| `configs/bk7258-devkit/nsh/defconfig` | NSH 配置 |
| `configs/bk7258-devkit/lcd/defconfig` | 双屏 LCD 与 lcdtest 配置 |
| `configs/bk7258-devkit/ui/defconfig` | 双屏 LCD、LVGL 与 lcdui 配置 |
| `include/bk7258_camera.h`、`src/bk7258_camera.c` | GC2145 SCCB/DVP/YUV_BUF 驱动、PSRAM 乒乓双缓冲与右屏实时预览 |
| `include/bk7258_keys.h`、`src/bk7258_keys.c` | R1 按键 S1/S2/S3 轮询驱动（低电平有效、上拉输入） |
| `configs/bk7258-devkit/camera/defconfig` | 摄像头双缓冲、camtest 与 I-Cache 配置 |
| `configs/bk7258-devkit/camui/defconfig` | 摄像头、LVGL 与 camui 联合配置 |

## 文档

| 文件 | 内容 |
| --- | --- |
| `docs/ARCHITECTURE.md` | 本索引 |
| `docs/PROVENANCE.md` | 代码来源、提交号与许可 |
| `docs/experience/bk7258-r1-bringup.md` | CP/AP 启动、握手和诊断经验 |
| `docs/BK7258-实时图像通路优化方案.md` | 项目方案：基础通路、双屏、摄像头、性能优化 |
| `docs/reference/课程实验指导手册.md` | 课程验收要求、xTS 子集与评分表 |
| `docs/path/local.example.md` | 本机路径模板，复制为同目录 `local.md` 后填写 |

## 参考仓库

以下目录在 openvela 工作区之外，仅供阅读，不进本仓、不参与编译。

| 目录 | 可参考的内容 |
| --- | --- |
| `contest2026_470_huanledoudizhu` | BK7258 芯片层与板级层的出处在 nuttx 的 `arch/arm/src/bk7258/`，本仓板级代码由它派生 |
| `contest2026_098_zhanshangxingguang` | 同款 160×160 GC9D01 屏驱动、GC2145 摄像头与预览转换 |
| `contest2026_264_VelaSightsuixingAIzhinengyanjing` | 硬件 JPEG、YUV 缓冲、DMA、mailbox |
| `mods/470-nuttx`、`mods/098-nuttx` | 上述仓库对应 nuttx 分支的芯片层快照 |
| `manifests` | openvela 官方清单与标签 |

## 版本固定

nuttx 固定在 `YangMaxpro/nuttx@ebd2bba1677d695586860ee7050f987b60bdfe06`，apps 固定在 `open-vela/nuttx-apps@dcc6a95c3b323e533c98fde8fb209f99e24f0fdd`。R1 的适配随板级仓库维护，应用补丁和编译命令见[板级说明](../board/bk7258_devkit/README.md)。

首次 `repo sync` 成功后立即保存 `version-lock.txt` 与 `manifest-pinned.xml`（课程手册 2.1 要求）。

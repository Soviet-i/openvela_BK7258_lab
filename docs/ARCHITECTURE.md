# 仓库索引

本仓是 openvela 的 BK7258 DevKit 板级仓库，随 `repo` 拉取到 openvela 工作区根目录，只保存板级代码、应用、工具与文档；openvela 全量源码由 `openvela.xml` 固定版本后拉取，不进本仓。

## 根目录

| 路径 | 内容 |
| --- | --- |
| `openvela.xml` | openvela 基线工程清单，固定 nuttx 提交 |
| `openvela_BK7258_lab.xml` | 工作区入口清单，包含上一项并把本仓拉取到工作区根目录 |
| `board/bk7258_devkit/` | BK7258 DevKit 板级适配，详见下表 |
| `app/` | 板上应用（性能压测、显示、摄像头示例） |
| `tools/build_image/` | 生成 BK7258 CRC 烧录镜像的脚本与自测 |
| `evidence/` | 构建日志、串口日志、xTS 原始输出 |
| `skills/` | 可复用操作指导 |
| `docs/` | 设计、方案与报告 |

## 板级 `board/bk7258_devkit/`

| 文件 | 职责 |
| --- | --- |
| `Kconfig` | 板级选项 `ARCH_BOARD_BK7258_DEVKIT` |
| `CMakeLists.txt` | 板级构建入口 |
| `include/board.h` | 晶振频率、UART0 引脚、状态灯引脚与 GPIO 寄存器掩码 |
| `scripts/bk7258_flash.ld` | 链接脚本：AP XIP `0x02150000` + AP SRAM `0x28010000` |
| `src/board_boot.c` | 板级早期初始化、CP/AP 握手与 PSRAM 启动、procfs 挂载 |
| `src/CMakeLists.txt` | 板级源文件登记与链接脚本传递 |
| `configs/bk7258-devkit/nsh/defconfig` | NSH 配置 |

## 文档

| 文件 | 内容 |
| --- | --- |
| `docs/ARCHITECTURE.md` | 本索引 |
| `docs/PROVENANCE.md` | 代码来源、提交号与许可 |
| `docs/BK7258-实时图像通路优化方案.md` | 项目方案：基础通路、双屏、摄像头、性能优化 |
| `docs/reference/课程实验指导手册.md` | 课程验收要求、xTS 子集与评分表 |

## 同级参考仓库

以下目录在 openvela 工作区之外，仅供阅读，不进本仓、不参与编译。

| 目录 | 可参考的内容 |
| --- | --- |
| `contest2026_470_huanledoudizhu` | BK7258 芯片层与板级层的出处在 nuttx 的 `arch/arm/src/bk7258/`，本仓板级代码由它派生 |
| `contest2026_098_zhanshangxingguang` | 同款 160×160 GC9D01 屏驱动、GC2145 摄像头与预览转换 |
| `contest2026_264_VelaSightsuixingAIzhinengyanjing` | 硬件 JPEG、YUV 缓冲、DMA、mailbox |
| `mods/470-nuttx`、`mods/098-nuttx` | 上述仓库对应 nuttx 分支的芯片层快照 |
| `manifests` | openvela 官方清单与标签 |

## 版本固定

nuttx 固定在 `YangMaxpro/nuttx@ebd2bba1677d695586860ee7050f987b60bdfe06`，即 470 队完成 BK7258 芯片层适配的那个提交。板级代码与 defconfig 只在本仓演进，芯片层改动到 W1 后期再决定是提 fork 还是就地维护。

首次 `repo sync` 成功后立即保存 `version-lock.txt` 与 `manifest-pinned.xml`（课程手册 2.2 要求）。

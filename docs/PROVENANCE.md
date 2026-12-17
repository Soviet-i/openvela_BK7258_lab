# 代码来源与许可

本仓的板级、驱动代码和随 skill 分发的工具来源如下，便于验收时说明每一部分的出处。

| 来源仓库 | 提交 | 用在本仓的位置 |
| --- | --- | --- |
| `open-vela/contest2026_470_huanledoudizhu` | `047f2827` | `board/bk7258_devkit/` 板级骨架、`tools/build_image/` 全部脚本 |
| `YangMaxpro/nuttx` | `ebd2bba1` | 芯片层 `arch/arm/src/bk7258/`，由 `openvela.xml` 固定 |
| `open-vela/contest2026_098_zhanshangxingguang` | `65da7e24` | GC9D01 双屏驱动、GC2145 摄像头与预览转换 |
| `open-vela/contest2026_264_VelaSightsuixingAIzhinengyanjing` | `cdc88286` | 硬件 JPEG、YUV 缓冲、DMA、mailbox |
| Beken UART Downloader `bk_flash` | `v1.1.0.2` | `.agents/skills/bk7258-flash-recover/scripts/bk_loader/` |

`contest2026_264_VelaSightsuixingAIzhinengyanjing` 采用 Apache License 2.0，仓库内有 `LICENSE` 与 `NOTICE`。另外两个竞赛仓库没有单独声明许可，按 openvela 赛事仓的 Apache-2.0 引用，并保留原作者署名。

`bk_loader` 及其 `bkutils`、`config` 按包内文件原样随 flash skill 分发，仅用于烧录；保留 `README.md`、`setup.py` 和 `requirements.txt`，版本、许可见包内声明。

## 派生文件的写法

从上述来源复制的源文件保留原始版权头，并在文件头补一行出处：

```c
/* Derived from: open-vela/contest2026_470_huanledoudizhu@047f2827
 *               board/contest_board/src/board_boot.c
 */
```

改动过的部分不单独标注行号，改写在提交说明里说明动机和影响范围。

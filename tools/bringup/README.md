# 上板调试脚本

当前 NSH 的构建、校验和单分区烧录以[板级说明](../../board/bk7258_devkit/README.md)为准。
其中 `bk_run.py` 修正 R1 的 bootrom 握手，`catch2.py` 从烧录模式重启并采集日志。
`bk_run.py` 用 `BK7258_BK_LOADER` 指定烧录库目录，`catch2.py` 用 `BK7258_PORT` 指定串口；设置后覆盖脚本内的默认值。
串口接入和原厂 AP 恢复见[烧录和恢复 skill](../../.agents/skills/bk7258-flash-recover/SKILL.md)，启动诊断见[启动经验](../../docs/experience/bk7258-r1-bringup.md)。

目录中还留有定位首次启动时的工具：`disasm.py` 读取原厂分区的载荷，
`patch_*.py` 用于启动探针，`relink.sh` 和 `cleanbuild.sh` 使用早期的
`configs_nsh` 构建目录。`pack2.sh` 的更新片段同时覆盖 CP、AP；
`flash2.sh` 与 `restore2.sh` 操作整片 Flash。

---
name: bk7258-env-build
description: 在 Ubuntu 22.04 上用 git、repo、git-lfs 和 CMake 拉取 BK7258 的 openvela 工程，核对固定版本并编译出 nuttx.bin；适用于新成员配环境、重建工作区和编译前自检。
---

# 环境配置和编译

## 输入

- 可登录的 Ubuntu 22.04 编译机（物理机或 VMware 虚拟机）；手册建议 16 GB 内存，本项目的 8 GB 虚拟机编译时用 `-j3`，可用磁盘至少 40 GB。
- 工作区路径 `workspace`，取 `docs/path/local.md` 的“虚拟机工作区”，目录应为空或不存在。
- 构建目录 `out`，默认 `cmake_out/r1_nsh_perf`；改目录时后续命令同步使用。
- 仓库 `https://github.com/Soviet-i/openvela_BK7258_lab.git`，分支 `main`。

输出：`$workspace/$out/nuttx.bin`，以及工作区根目录的 `version-lock.txt` 和 `manifest-pinned.xml`。

## 步骤

1. 安装工具：

```bash
sudo apt update
sudo apt install -y git curl cmake python3 python3-serial python3-click python3-yaml libc++abi-dev build-essential psmisc
curl -s https://packagecloud.io/install/repositories/github/git-lfs/script.deb.sh | sudo bash
sudo apt-get install -y git-lfs
git lfs install
curl -sSL https://storage.googleapis.com/git-repo-downloads/repo -o /tmp/repo
sudo install -m 755 /tmp/repo /usr/local/bin/repo
repo --version
```

2. 用本仓清单初始化工作区，不要用 openvela 官方清单代替：

```bash
workspace="<虚拟机工作区>"   # 取 docs/path/local.md
out=cmake_out/r1_nsh_perf     # 换构建目录时同步改
mkdir -p "$workspace"
cd "$workspace"
repo init -u https://github.com/Soviet-i/openvela_BK7258_lab.git \
  -b main -m openvela_BK7258_lab.xml \
  --repo-url=https://mirrors.tuna.tsinghua.edu.cn/git/git-repo/ \
  --git-lfs
repo sync -c -j8
```

后续命令都在 `$workspace` 下执行，并沿用同一 shell 中的 `out`；换 shell 时先重新设置这两个变量。

3. 核对 apps 和板级应用是否到位；nuttx 提交由下一步的构建块检查：

```bash
test "$(git -C apps rev-parse HEAD)" = dcc6a95c3b323e533c98fde8fb209f99e24f0fdd
test -f apps/examples/perfbench/perfbench_main.c
```

4. 打开[板级说明](../../../board/bk7258_devkit/README.md)的“构建 NSH 与 perfbench”，在同一工作区执行其中全部命令；不要跳过 nuttx 提交检查、补丁检查和 `grep -x 'CONFIG_EXAMPLES_PERFBENCH=y'` 配置检查。

5. 确认产物并记录校验值：

```bash
test -s "$workspace/$out/nuttx.bin"
sha256sum "$workspace/$out/nuttx.bin"
```

6. 按 `$workspace/openvela_BK7258_lab/docs/reference/课程实验指导手册.md` 的“版本固定与基线保存”保存 `version-lock.txt` 和 `manifest-pinned.xml`；文件生成在工作区根目录，提交交付物前复制到 `$workspace/openvela_BK7258_lab/`。

## 预期证据

- `repo sync` 和编译以 0 退出；apps 提交、perfbench 链接检查通过，构建块中的 nuttx 提交和配置检查通过。
- `$workspace/$out/nuttx.bin` 非空，已记录 SHA-256。
- `version-lock.txt` 和 `manifest-pinned.xml` 存在，并已复制到本仓根目录。

## 失败分支

- `repo sync` 慢或中断：原命令重跑，`repo` 会增量续传；继续失败时把 `-j8` 降到 `-j2`，检查网络和磁盘。不要删除 `.repo`。
- LFS 文件只有几百字节：重跑 `git lfs install` 和 `repo sync`，用 `git -C nuttx lfs ls-files -s` 查看文件大小。
- `repo init` 找不到清单：核对仓库 URL、分支 `main` 和 `-m openvela_BK7258_lab.xml`；官方 `openvela` 清单不含本仓。
- `nuttx` 提交不符：构建块会停下，不要编译；清单不是本仓版本，按本 skill 重新初始化。
- `apps` 提交不符：清单被改动或工作区有手动提交；执行 `git -C apps reset --hard dcc6a95c3b323e533c98fde8fb209f99e24f0fdd` 回到固定提交（先确认没有要保留的 apps 本地改动），不要用移动的分支头编译。
- 编译内存不足：确认使用 `-j3`；仍失败时降到 `-j2` 或增加交换空间。
- `CONFIG_EXAMPLES_PERFBENCH=y` 检查失败：不要烧录；给构建目录换新路径，并把后续命令中的 `out` 指向新目录。
- 只有 WSL 或 Docker：不能用于本工程，改用 Ubuntu 虚拟机或裸机。

## 适用边界

- 只覆盖到 `nuttx.bin`；烧录、进入 NSH 和恢复原厂见 `bk7258-flash-recover`。
- 固定于 BK7258 DevKit R1 和上述 nuttx、apps 提交；其他板卡、分支和厂商 SDK 的构建未验证。
- 需要宿主机可访问 GitHub 和所用软件源；网络不可达时先解决网络，不要改用未核对的清单。

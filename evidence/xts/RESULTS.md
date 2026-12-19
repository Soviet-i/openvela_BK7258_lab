# xTS 测试与系统优化 — 结果报告与证据

**平台**：BK7258 devkit（Cortex-M33/M4，`CONFIG_SMP_NCPUS=1` 单核）
**调试方式**：CH340 接 CP 核串口；AP 核 NSH 通过 `cpu1 <cmd>` 前缀访问。AP syslog 路由到 `/dev/ttyS1`（CP 串口不可见），故调试打印使用 `printf()` 而非 `serr()`。

---

## 一、必测用例结果（v3 固件 = 精简配置 + 4 项修复）

| 用例 | 结果 | 关键证据 |
|---|---|---|
| ostest | ✅ PASS | `ostest_main: Exiting with status 0`，完整跑完 waitpid→wqueue→spinlock→wdog→POSIX timer→round-robin→barrier→setjmp→sched_lock→vfork |
| mm | ✅ PASS | 输出 `TEST COMPLETE` |
| cmocka_mm_test | ✅ PASS | `[ PASSED ] 8 test(s)` |
| cmocka_sched_test | ✅ PASS | `[ PASSED ] 16 test(s)`（含此前失败的 pthread09） |
| cmocka_syscall_test | ✅ PASS | `[ PASSED ] 83 test(s)`（前置需 `/data` 已挂载；首次 `mount` 可能报 `failed: 20`，确认 `/data` 已挂载即可，见 v3:17/v3:24） |
| perfbench | ⚠️ 部分通过 | sched 延迟数据正常输出；copy 的 sram_to_sram 带宽正常；进入 sram_to_psram / psram_to_psram 子项（`CONFIG_BK7258_PSRAM` 未启用）时硬挂板，属已知板级限制 |

主证据日志：`evidence_xts_results_v3.log`（122 KB，全过版）。

---

## 二、失败根因与修复（4 项，全部定位到源码并验证）

### 1. waitpid 挂起 / 子任务创建失败
- **现象**：加 `printf` 插桩到 `nuttx/sched/task/task_init.c` 抓到 `DBG ts: create_stack ret=-1` → `DBG ni: task_setup ret=-1` → `ERROR Failed to start`（见 `evidence_waitpid_instrument.log:258-261`）。对应源码 `nxtask_init` → `task_setup` 中 `up_create_stack` 调用返回 -1，子任务 PID 已分配但不激活（僵尸），cmocka_sched 的 task01/02/03 连带失败。
- **根因**：`CONFIG_SCHED_CHILD_STATUS=y` 下僵尸任务不释放栈；`CONFIG_TESTING_OSTEST_STACKSIZE` 默认 8192 过大，约 40 KB 栈累积 > 46 KB 空闲 RAM。
- **修复**：defconfig 设 `CONFIG_TESTING_OSTEST_STACKSIZE=3072` + `CONFIG_PTHREAD_STACK_DEFAULT=2048`。

### 2. wqueue 失败（`work_queue_create failed`）
- **根因**：`DELAY_TEST_WQUEUE_THREAD_NUM=3` × 3 队列 = 9 worker + 5 test = 14 线程 × 4 KB = 56 KB > 46 KB 空闲。
- **修复**：`testing/ostest/wqueue.c`（apps 仓库根下，`wqueue.c.diff` 路径前缀一致）将 `DELAY_TEST_WQUEUE_THREAD_NUM (3)` 改为 `(1)`。

### 3. spinlock 挂起（看似死锁，实为超时）
- **根因**：`CONFIG_TEST_LOOP_SCALE` 默认 100 → `LOOP_TIMES = 10,000,000`；测试线程设为 `SCHED_PRIORITY_MAX` 跑千万次 `spin_lock_irqsave` 循环，超过 180 s 测试超时。
- **修复**：defconfig 设 `CONFIG_TEST_LOOP_SCALE=1`（`LOOP_TIMES=100,000`，源码注释明确要求按处理器速度 tuning）。修复后 spinlock 三种锁（spinlock / rspinlock / seqcount，对应 v3 日志 `Test type:` 标签）合计约 7.9 s 跑完（2.10 s + 2.99 s + 2.85 s，见 v3:968-982 的 `Total execution time` 行）。

### 4. rr_test 超时
- **根因**：`CONFIG_TESTING_OSTEST_RR_RANGE=30000` + `RR_RUNS=10`，素数搜索 O(n²)；`roundrobin.c` 源码注释："With 32767 range and 10 runs it takes ~320s on Cortex-M3 @ 24MHz"。
- **修复**：defconfig 设 `RR_RANGE=10000`、`RR_RUNS=2`。注：「约 45× 提速」为理论估算（(30000/10000)² × (10/2)），v3 日志仅记录 `primes < 10000, doing 2 run(s)` 未输出耗时，故非实测值；修复目的是避免超时，使 rr_test 在测试窗口内完成。

---

## 三、系统优化（I-Cache + 编译优化 -Os）

- **基线**：xts 精简配置（`CONFIG_ARMV8M_ICACHE` 未设；`CONFIG_DEBUG_NOOPT` 生效 → 编译命令无 `-O` 标志，GCC 默认 `-O0`）
- **优化**：xts_opt 配置（`CONFIG_ARMV8M_ICACHE=y` + `CONFIG_DEBUG_FULLOPT=y` → `-Os`；该 NuttX 版本 GCC 下 `DEBUG_FULLOPT` 映射为 `-Os`，非 -O2，详见 `build_optimization_evidence.md`）
- xts_opt = xts（含全部 4 项修复）+ I-Cache + 编译优化（`-Os`，及 `CONFIG_DEBUG_FULLOPT` 伴随的 `-fno-strict-aliasing`）。控制变量：编译优化（`-Os` + `-fno-strict-aliasing`）与 I-Cache 不同；未做仅 I-Cache / 仅 `-Os` 的消融实验，两者各自贡献未拆分。

| perfbench 指标 | 基线（xts，-O0 无 I-Cache） | 优化后（xts_opt，-Os + I-Cache） | 提升 |
|---|---|---|---|
| copy 带宽 sram_to_sram | 0.421 MB/s | 17.234 MB/s | **40.9×** |
| sched wake_mean（1 worker） | 259.7 µs | 118.0 µs | 2.20×（延迟 −55%） |
| sched wake_mean（2 workers） | 427.3 µs | 195.7 µs | 2.18× |
| sched wake_mean（4 workers） | 715.5 µs | 325.3 µs | 2.20× |
| sched wake_mean（8 workers） | 1270.1 µs | 574.4 µs | 2.21× |
| boot ap_to_prompt | 113.5 ms | 52.2 ms | 2.17× |
| clock min_read_step | 5268 cycles | 2248 cycles | 2.34× |

> 注：表中数值均为同方法（`cpu1 perfbench`）实测，基线见 `evidence_xts_v3_perfbench_baseline.log`、优化见 `evidence_xts_opt_perfbench.log`，逐行可复核。copy 基线 0.421 MB/s 为同配置（xts 精简）补测所得；此前报告误引用了第 1 轮全开配置的 0.418 MB/s，已修正。优化版为重测（xts_opt 补回 4 项修复后重新编译烧录），copy 带宽 17.234 MB/s；4 项修复均为测试参数 / 栈尺寸配置，不涉及 memcpy / copy 路径，故不影响 copy 性能（修复前同法曾测得 17.099 MB/s，差异 <1% 属运行间波动；该次原始日志已被重测版覆盖，17.099 为历史测量值声明，当前包内不可独立复核）。

证据：`evidence_xts_v3_perfbench_baseline.log`（基线，补测）、`evidence_xts_results_v3.log`（基线 sched 段，交叉印证）、`evidence_xts_opt_perfbench.log`（优化后完整数据）、`build_optimization_evidence.md`（-O0 / -Os 编译级别的可复核证据）。

### 3.1 测试参数缩放与覆盖度说明

为适配 BK7258 仅 ~46 KB 空闲 RAM 的板级约束，对 xTS 测试参数做了必要缩放（不改变被测逻辑）：

| 参数 | 默认 / 原值 | 缩放后 | 影响 |
|---|---|---|---|
| `CONFIG_TESTING_OSTEST_STACKSIZE` | 8192 | 3072 | 子任务不再因栈累积耗尽 RAM；任务创建 / 调度逻辑不变 |
| `CONFIG_PTHREAD_STACK_DEFAULT` | （默认值） | 2048 | 同上，pthread 创建逻辑不变 |
| `DELAY_TEST_WQUEUE_THREAD_NUM` | 3（9 worker） | 1（3 worker） | 避免 14 线程 × 4 KB 超限；队列调度逻辑不变 |
| `CONFIG_TEST_LOOP_SCALE` | 100（千万次循环） | 1（十万次） | spinlock 缩短至测试窗口内；锁获取 / 释放语义仍完整执行 |
| `RR_RANGE` / `RR_RUNS` | 30000 / 10 | 10000 / 2 | rr_test 素数搜索范围缩小，避免超时；仍完成 2 轮完整 round-robin 调度验证 |

> 说明：以上缩放均为资源 / 时长适配，xTS 必测用例的被测逻辑（任务创建 / 调度、锁获取释放、队列、定时器、round-robin 等）均被实际执行并输出 PASS；未量化覆盖度损失对 xTS 认证效力的影响——本项目为课程实验，不用于正式认证。

---

## 四、配置差异说明
- `diff_full_to_xts.patch`：全开配置 → 精简配置（关闭蓝牙/WiFi/多媒体等大内存组件，腾出 RAM 跑 xTS）
- `diff_xts_to_opt.patch`：精简配置 → 优化配置（+ I-Cache + `-Os`，含伴随的 `-fno-strict-aliasing`；xts_opt 继承 xts 的全部 4 项修复，控制变量为编译优化与 I-Cache）
- `wqueue.c.diff`：wqueue 线程数内存缩放修复

---

## 五、证据文件清单
| 文件 | 说明 |
|---|---|
| evidence_xts_results.log | 第 1 轮：全开配置（内存不足，大量失败） |
| evidence_xts_results_slim.log | 第 2 轮：精简配置（syscall 修复，仍有 waitpid/wqueue/spinlock 失败） |
| evidence_xts_results_v3_waitpid_fix.log | 第 3 轮：3072 栈（waitpid 通过，wqueue 仍失败） |
| evidence_xts_results_v3_hang_spinlock.log | 备份：wqueue 修复后 ostest 止于 signest 无后续输出（按测试顺序推断挂在 spinlock 阶段）；日志本身止于 signest，不含 spinlock 输出 |
| evidence_xts_results_v3.log | **最终版：5/5 功能用例全 PASS** |
| evidence_xts_v3_perfbench_baseline.log | 基线 perfbench 补测（copy 0.421 MB/s + sched/boot/clock，与 v3 日志交叉印证） |
| evidence_xts_opt_perfbench.log | 优化版 perfbench 数据 |
| evidence_waitpid_instrument.log | waitpid 根因插桩日志（`DBG ts: create_stack ret=-1` → `task_setup ret=-1` 链，见第二节根因 1） |
| build_optimization_evidence.md | 编译优化级别证据：`-O0` 基线 / `-Os` 优化的源码映射 + config.h + build.ninja 三重印证（可独立复核） |
| defconfig_xts / defconfig_xts_opt / defconfig_full_backup | 三版配置 |
| diff_*.patch / wqueue.c.diff | 配置与源码改动 |

---

## 六、复现说明

**编译环境**：仅限 VM（192.168.192.128，xTS 源码在 nuttx/apps 全量源码树中）；Windows 仅可写配置，不可编译。

```bash
cd ~/vela-bk7258
# 全量重编（defconfig 改动必须删 build 目录，否则 .config 缓存不刷新）
rm -rf cmake_out/r1_xts
./build.sh openvela_BK7258_lab/board/bk7258_devkit/configs/bk7258-devkit/xts \
  --cmake -b cmake_out/r1_xts -j3
# 优化版同理：把 xts 换成 xts_opt，输出目录换成 r1_xts_opt
```
全量重编约 6 分钟；仅源码改动的增量编译约 20–40 秒。

**烧录**（Windows，`flash_work` 目录）：
```powershell
$env:BK7258_BK_LOADER = "d:\嵌入式操作系统\flash_work\bk_loader"
# 打包（输出须为新文件，先删旧的 ap_*.bin/full_*.bin）
python tools\make_bk7258_linear_crc_image.py --factory backup\FACTORY_BACKUP_8MB.bin `
  --ap firmware\nuttx_xts_v3.bin --output image_out\full.bin --ap-output image_out\ap_xts_v3.bin
# 烧录到 AP 分区 0x2db000（-p 传纯数字端口号，不要 COM 前缀；握手常失败需重试）
python tools\bk_run.py download -p 5 -i image_out\ap_xts_v3.bin -s 0x2db000 -r -d 3
```

**调试与测试**：CH340 接 CP 核串口（115200 8N1）；AP 核 NSH 须用 `cpu1 <cmd>` 前缀访问。AP syslog 路由到 `/dev/ttyS1`（CP 串口不可见），调试打印用 `printf()`。测试前先挂载 `/data`：
```
cpu1 mount -t tmpfs none /data
cpu1 ostest            # 应结束于 ostest_main: Exiting with status 0
cpu1 mm                # 应结束于 TEST COMPLETE
cpu1 cmocka_mm_test / cmocka_sched_test / cmocka_syscall_test
```

**已知限制**：`perfbench` 的 copy 测试在 `sram_to_psram` / `psram_to_psram` 子项会硬挂板（`CONFIG_BK7258_PSRAM` 未启用），`sram_to_sram` 带宽会在挂板前正常输出；挂板后需重新烧录恢复（`cpu1 reboot` 无效）。

**wqueue 源码修复**：`testing/ostest/wqueue.c`（apps 仓库根下）的 `DELAY_TEST_WQUEUE_THREAD_NUM` 由 3 改为 1，改动见 `wqueue.c.diff`（该文件位于上游 nuttx-apps 树，未随 board 配置提交，复现时需手动 apply）。

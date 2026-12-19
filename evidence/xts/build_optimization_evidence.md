# 编译优化级别证据（可独立复核）

本文档证明：基线 r1_xts 编译为 -O0，优化版 r1_xts_opt 编译为 -Os + -fno-strict-aliasing + I-Cache。
所有数据来自 VM 上的实际编译产物，非推断。

## 1. 源码映射：NuttX 中 DEBUG_FULLOPT / DEBUG_NOOPT 对应的 -O 级别

### 1.1 GCC CMake 工具链 (nuttx/arch/arm/src/cmake/gcc.cmake:105-123)
```
add_compile_options(-fno-common -Wall -Wshadow -Wundef -nostdlib)

if(CONFIG_DEBUG_CUSTOMOPT)
  add_compile_options(${CONFIG_DEBUG_OPTLEVEL})
elseif(CONFIG_DEBUG_FULLOPT)
  add_compile_options(-Os)
endif()

if(NOT CONFIG_DEBUG_NOOPT)
  add_compile_options(-fno-strict-aliasing)
endif()
```

### 1.2 Make 工具链 (nuttx/arch/arm/src/common/Toolchain.defs:33-44)
```
ifeq ($(CONFIG_DEBUG_CUSTOMOPT),y)
  ARCHOPTIMIZATION += $(CONFIG_DEBUG_OPTLEVEL)
else ifeq ($(CONFIG_DEBUG_FULLOPT),y)
  ...
  else
    ARCHOPTIMIZATION += -Os
  endif
endif

ifneq ($(CONFIG_DEBUG_NOOPT),y)
  ARCHOPTIMIZATION += -fno-strict-aliasing
```

**结论**：该 NuttX 版本中，`CONFIG_DEBUG_FULLOPT` 在 GCC 下映射为 `-Os`（非 -O2）；
且只要非 `CONFIG_DEBUG_NOOPT`，就会额外添加 `-fno-strict-aliasing`。`CONFIG_DEBUG_NOOPT`
开启时两个分支均不命中，不添加任何 `-O` 标志，GCC 默认为 -O0。

## 2. 生成后配置 config.h（权威配置，非 defconfig 文本）

### 2.1 基线 r1_xts (cmake_out/r1_xts/include/nuttx/config.h)
```
33:#define CONFIG_DEBUG_NOOPT 1
```
→ `CONFIG_DEBUG_NOOPT=1`，无 `DEBUG_FULLOPT`，无 `ARMV8M_ICACHE`。

### 2.2 优化版 r1_xts_opt (cmake_out/r1_xts_opt/include/nuttx/config.h)
```
33:#define CONFIG_DEBUG_FULLOPT 1
55:#define CONFIG_ARMV8M_ICACHE 1
```
→ `CONFIG_DEBUG_FULLOPT=1`，`CONFIG_DEBUG_NOOPT` 未定义，`CONFIG_ARMV8M_ICACHE=1`。

## 3. 实际编译命令 FLAGS（build.ninja 全量统计 + 代表性样本）

以下为 build.ninja 中的实际编译命令，确认 -O 级别应用于 nuttx 主体全部 C 编译单元，而非 host 工具。

### 3.1 全量统计（build.ninja 中所有 `  FLAGS =` 行，实测）

| 配置 | C 编译单元数 | 含任一 `-O` 标志 | 含 `-Os` | 含 `-fno-strict-aliasing` |
|---|---|---|---|---|
| 基线 r1_xts（-O0） | 1456 | **0** | 0 | 0 |
| 优化 r1_xts_opt（-Os） | 1456 | **1456** | 1456 | 1456 |

→ 基线 1456 个 C 编译单元**全部**无任何 `-O` 标志 → GCC 默认 `-O0`；优化版 1456 个**全部**带
`-Os` + `-fno-strict-aliasing`。两个配置的其余 FLAGS 完全一致（见 3.2 代表样本），故编译命令层
的控制变量差异即为 `-Os` + `-fno-strict-aliasing`。

### 3.2 代表性 FLAGS 样本（`libs/libc/sched/sched_getprioritymax.c.o`）

- 基线 r1_xts（无 `-O`、无 `-fno-strict-aliasing`）：
  `FLAGS = -mtune=cortex-m33 -march=armv8-m.main -mfpu=fpv5-sp-d16 -mfloat-abi=hard --param=min-pagesize=0 -Wno-alloc-size-larger-than -fno-common -Wall -Wshadow -Wundef -nostdlib -fomit-frame-pointer -mthumb -Wa,-mthumb -Wa,-mimplicit-it=always -ffunction-sections -fdata-sections -g3 -Wno-attributes -Wno-unknown-pragmas -Wstrict-prototypes -Wno-psabi -fdiagnostics-color=always -fmacro-prefix-map=/home/ubuntu/vela-bk7258/nuttx= -fmacro-prefix-map=/home/ubuntu/vela-bk7258/apps= -fmacro-prefix-map=/home/ubuntu/vela-bk7258/openvela_BK7258_lab/board/bk7258_devkit= -fmacro-prefix-map=/home/ubuntu/vela-bk7258/nuttx/arch/arm/src/bk7258= -Wno-cpp -Wno-deprecated-declarations -DNDEBUG`
- 优化 r1_xts_opt（仅多了 `-Os -fno-strict-aliasing`，其余逐字一致）：
  `FLAGS = -mtune=cortex-m33 -march=armv8-m.main -mfpu=fpv5-sp-d16 -mfloat-abi=hard --param=min-pagesize=0 -Wno-alloc-size-larger-than -fno-common -Wall -Wshadow -Wundef -nostdlib -Os -fno-strict-aliasing -fomit-frame-pointer -mthumb -Wa,-mthumb -Wa,-mimplicit-it=always -ffunction-sections -fdata-sections -g3 -Wno-attributes -Wno-unknown-pragmas -Wstrict-prototypes -Wno-psabi -fdiagnostics-color=always -fmacro-prefix-map=/home/ubuntu/vela-bk7258/nuttx= -fmacro-prefix-map=/home/ubuntu/vela-bk7258/apps= -fmacro-prefix-map=/home/ubuntu/vela-bk7258/openvela_BK7258_lab/board/bk7258_devkit= -fmacro-prefix-map=/home/ubuntu/vela-bk7258/nuttx/arch/arm/src/bk7258= -Wno-cpp -Wno-deprecated-declarations -DNDEBUG`

## 4. 复核结论

- 基线：1456 个 C 编译单元均无任何 `-O` 编译标志 → GCC 默认 `-O0`（由 `CONFIG_DEBUG_NOOPT=1` 导致）。
- 优化：1456 个 C 编译单元均带 `-Os` + `-fno-strict-aliasing`（由 `CONFIG_DEBUG_FULLOPT=1` 触发 gcc.cmake 的两个分支），且 I-Cache 使能。
- 编译命令层控制变量差异 = `-Os` + `-fno-strict-aliasing`（两配置 1456 个 C 单元的其余 FLAGS 逐字一致）；加上 defconfig 层的 `CONFIG_ARMV8M_ICACHE=y`。未做仅 I-Cache / 仅 `-Os` 的消融实验，两者各自贡献未拆分。
- 注：NuttX 该版本 `DEBUG_FULLOPT` 的 Kconfig 描述为 "Full optimization"，但 GCC 实现映射为 `-Os`（尺寸+速度平衡），这是源码既定行为，ui/lcd/camera 配置均同。

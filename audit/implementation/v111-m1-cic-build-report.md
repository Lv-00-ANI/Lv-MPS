# lv-MPS M1.3 external CIC 构建接入报告

| 项 | 内容 |
|---|---|
| 任务 | task-20：M1.3 构建接入——external CIC 只读编译为独立库并链接 v111 测试（lead 裁定 A） |
| 执行者 | m0-contract（L0 构建 owner） |
| 日期 | 2026-12-18 |
| 状态 | **完成（CIC 构建接入与链接已交付；后续 task-21 在其上扩展初材/示例与 whole-archive）**；未提交、未推送 |
| 依据 | lead task-20 指示；[v111-cic-plan.md](v111-cic-plan.md) §3（CIC 构建事实）；[v111-m0-build-report.md](v111-m0-build-report.md)；m1-cic 实测构建事实；CIC-001 |
| 写区 | `Makefile`、`scripts/**`、`tests/v111/harness/**`、`audit/implementation/v111-m1-cic-build-report.md` |
| 未改动 | `external/level-cic-kernel`（只读；构建仅读取）；`include/lvmps/**`（M1 契约由 m1-contract 改，本代理未改）；旧 `src/tests/examples`；D13/提案正文；未 commit/push |

## 0 结论摘要

1. Makefile 新增 CIC 独立构建：`CIC_ROOT ?= external/level-cic-kernel`；`CIC_CFLAGS = -std=c11 -O2 -g -Wall -Wextra -Werror -fPIC -I$(CIC_ROOT)/src`（独立于 `V111_CFLAGS` C17；不继承 `-Wswitch-enum`，否则 CIC `rewrite.c` 失败）；`$(CIC_ROOT)/src/*.c`（20 个）→ `$(BUILD)/v111/obj/cic/*.o` → `$(BUILD)/v111/libcic.a`。
2. 新公共目标 `v111-cic`（经构建锁）；`v111-test` 等测试二进制链接顺序 `test.o → liblvmps_v111.a → libcic.a → -ldl -lm`（`-pthread` 随 CFLAGS）；`contract_check` 同样带 `libcic.a`；`v111-harness` 依赖 CIC 构建。
3. `V111_SRC` 仍只自动发现 `src/v111/**/*.c`（不混旧树、不含 external CIC）；lv-MPS CIC adapter `src/v111/cic/*.c` 的对象映射到 `obj/cic_adapter/*.o`，与 external CIC 的 `obj/cic/*.o` 分离；v111 源码/测试编译仅新增 `-I$(CIC_ROOT)/src` 头路径，公共头 `V111_INC` 不变。
4. external 缺失/空：`scripts/cic-check.sh` 以 CIC-001 指引清晰报错（含 `CIC_ROOT`），退出 2，不产生空 `libcic.a`；`v111-cic`/`v111-check`/`v111-*`/`v111-harness` 均经此检查；构建从不写 `external/`。
5. harness 扩到 20 项（CIC 源列表、无 CIC 对象进入 v111 归档、`libcic.a` 20 对象精确、CIC 仅 C11 flags、缺 `CIC_ROOT` 报 CIC-001、测试二进制链接 `liblvmps_v111.a`+`libcic.a`+`-ldl/-lm`）。
6. 现有 43 项在变更前为 43/43；CIC 接入后自动发现 m1-cic 的 `cic_*` 测试并链接 `libcic.a`（最终计数与结果见 §4）。
7. 未修改 external/CIC 源码；无 CIC `LZ2_TEST_BUILD` 宏；`external/level-cic-kernel` 工作树的 190 个 CRLF 差异为既有状态（mtime 12-10；本次构建未写入）。

## 1 Makefile 变更

### 1.1 CIC 变量与规则

```make
CIC_ROOT ?= external/level-cic-kernel
CIC_CFLAGS := -std=c11 -O2 -g -Wall -Wextra -Werror -fPIC -I$(CIC_ROOT)/src
CIC_SRC := $(sort $(wildcard $(CIC_ROOT)/src/*.c))
CIC_HEADERS := $(sort $(wildcard $(CIC_ROOT)/src/*.h) $(wildcard $(CIC_ROOT)/src/*/*.h))
CIC_OBJ := $(patsubst $(CIC_ROOT)/src/%.c,$(V111_BUILD)/obj/cic/%.o,$(CIC_SRC))
CIC_LIB := $(V111_BUILD)/libcic.a
```

- `$(V111_BUILD)/obj/cic/%.o: $(CIC_ROOT)/src/%.c $(CIC_HEADERS)`：`$(CC) $(CIC_CFLAGS) $(DEPFLAGS) -c $< -o $@`。
- `$(CIC_LIB): _cic-check $(CIC_OBJ)`：`ar rcs`；`_cic-check` 调 `scripts/cic-check.sh`（CIC_ROOT 缺/空 → 明确报错退出 2）。
- `v111-cic` 公共目标 → `_v111_cic` → `$(CIC_LIB)`；`_print-cic-src` 供 harness 精确比对。
- 校准：`-fPIC` 加入 `CIC_CFLAGS`（PIE 测试/未来 .so 可用；20 源 0 警告）；不定义 `LZ2_TEST_BUILD`；不加 `-D_POSIX_C_SOURCE`（生产源不需要）；不加 `-Wswitch-enum`（CIC `rewrite.c:187` 部分枚举 switch 会失败）。

### 1.2 与 V111_SRC / 适配层的隔离

- `V111_SRC := $(sort $(shell find src/v111 -type f -name '*.c'))` 不变；`_print-v111-src` 与 archive 只含 `src/v111` 对象。
- `V111_SRC_CIC := $(filter src/v111/cic/%,$(V111_SRC))`；`V111_OBJ` 把 `src/v111/cic/*.c` 映射到 `$(V111_BUILD)/obj/cic_adapter/*.o`（其余仍 `obj/<rel>.o`），独立规则用 `V111_CFLAGS`+C17 并带 `-I$(CIC_ROOT)/src`；external CIC 独占 `obj/cic/*.o`。避免 m1-cic adapter（如 `cic_model.c`）与 external CIC 同名对象或目录混用。
- `V111_SRC_INC := -Iinclude -Isrc/v111 -I$(CIC_ROOT)/src`；`V111_TEST_INC := -Iinclude -Isrc/v111 -Itests/v111 -I$(CIC_ROOT)/src`；`V111_INC`/公共头检查不变（公共头不可包含 CIC）。
- 若 `V111_SRC_CIC` 非空，`$(V111_LIB)` 以 `_cic-check` 为前置：adapter 存在时 external 缺失会在编译前以 CIC-001 报错；无 adapter 时 `v111-build` 不依赖 CIC。

### 1.3 链接与目标

- 测试规则：`$(CC) $(V111_CFLAGS) $(V111_TEST_INC) $(V111_TEST_DEFS) $< $(V111_LIB) $(CIC_LIB) $(V111_TEST_LDLIBS) -o $@`；`V111_TEST_LDLIBS := -ldl -lm`，`-pthread` 在 `V111_CFLAGS`。依赖 `$(V111_LIB) $(CIC_LIB) $(V111_FIXTURE_SO)`。
- `contract_check`：`$< $(V111_LIB) $(CIC_LIB) $(V111_TEST_LDLIBS) -o $@`（自带 CIC，防 adapter 符号变化；m1-cic 建议）。
- `_v111_test_bins`：仅编译全部测试二进制/夹具，不运行；harness 用其链接日志验证 `liblvmps_v111.a + libcic.a + -ldl/-lm`。
- `_v111_harness: _v111_check $(CIC_LIB)`；`v111-harness` 缺 external 时先以 CIC-001 失败。
- `scripts/cic-check.sh`：只读检查 `<CIC_ROOT>/src` 存在且 `*.c` 非空；失败打印 `[cic] ERROR` + CIC-001 + `docs/proposals/CIC-001-cic-kernel-requirements.md` + `CIC_ROOT` 指引；从不写 external。
- 未把 `libcic.a` 合入 `liblvmps_v111.a`；未将 external 源码编入 v111 归档。

## 2 Harness 更新（`tests/v111/harness/run-build-checks.sh` → 20 项）

新增：
1. CIC 源列表自动发现（`_print-cic-src`）非空、不含 `src/v111`；
2. v111 归档不含 external CIC 对象（与 CIC 对象名集合求交）；
3. `make v111-cic` 在独立 BUILD 成功，`libcic.a` 对象列表 == CIC 源（20）且 `obj/cic/*.o` 数量一致；
4. CIC 编译日志只含 `-std=c11`（无 `-std=c17`、无 `src/v111` 编译）；
5. `CIC_ROOT=/nonexistent` 时 `v111-cic` 非零、输出含 CIC-001 + CIC_ROOT + 路径、且不产生 `libcic.a`；
6. 测试二进制链接日志含 `liblvmps_v111.a`、`libcic.a`、`-ldl`、`-lm`（经 `_v111_test_bins`，不执行测试）。

保留原有：V111_SRC 自动发现/对象精确、v111-build/check、legacy 精确 27 对象且无 v111 编译、自定义 clean、clean 拒绝、裸产物/内部目标拒绝、4 个 v111 测试目标、v111 行无 legacy runner/oracle、runner 自检（25 场景）。

配套：`scripts/README.md` 增加 external CIC 说明与 `cic-check.sh`；`tests/v111/harness/README.md` 更新检查项与复跑；`scripts/check-doc.sh` 必需项加入 CIC-001 与本报告；`tests/v111/README.md` 未由本任务修改（写区不含；约定仍适用）。

## 3 与 m1-cic / m1-contract 对接

- m1-cic 事实确认：20 生产源全编、不定义 `LZ2_TEST_BUILD`、`-I$(CIC_ROOT)/src`、C11 干净、不用 `V111_CFLAGS`/`-Wswitch-enum`、链接序 `test → liblvmps_v111.a → libcic.a`、符号 `lz2_*`/无冲突。
- 已通知 m1-cic：adapter 对象落 `obj/cic_adapter/`；CIC 头路径已加入 v111 源码/测试编译；`v111-cic` 存在；测试自动发现 `tests/v111/{unit,negative,adversarial}/cic_*` 并自动链接 `libcic.a`。
- m1-contract（M1 契约）与 task-20 相邻：其新增公共头/check-headers/contract_check 在 17:0x 为 WIP，本代理未修改；其完成后 `v111-check` 通过（25 头、89 checks）。其提出的**初材/用户插件 .so 构建与共享 liblvmps 状态**需求超出 task-20 写区/范围；已转报 lead 待定（当前 v111 库仍为静态 `liblvmps_v111.a`，不能分别链入 .so 与可执行而共享状态）。

## 4 验证记录（WSL；独立 BUILD）

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；HEAD `e1f1a39`（工作树未提交）。
CIC 源：`external/level-cic-kernel/src/*.c` 20 个（commit `3f81a322b1881086e651fc4f9873e602d112b9a3`；external 工作树 190 个既有 CRLF 差异 mtime 12-10，构建只读、未写 external）。

### 4.1 变更前基线

- `make BUILD=/var/tmp/lv-mps-m0.2-evidence v111-test`：`unit:17/17,negative:17/17,adversarial:9/9 total=43 passed=43 failed=0`（日志 `/var/tmp/lv-mps-task20-baseline.log`）。

### 4.2 CIC 源与 flags 试验（只读；/var/tmp）

- `gcc -std=c11 -O2 -g -Wall -Wextra -Werror -Iexternal/level-cic-kernel/src -c` 全部 20 源（另测加 `-pedantic` 亦干净）：**20/20 对象，0 警告/0 错误**（日志 `/var/tmp/cic-flagtest.log`）。`CIC_CFLAGS` 采 `-std=c11 -O2 -g -Wall -Wextra -Werror -fPIC -I$(CIC_ROOT)/src`（`-fPIC` 为 PIE 测试/未来 .so 的校准；不继承 `V111_CFLAGS` 的 `-Wswitch-enum`）；不定义 `LZ2_TEST_BUILD`。

### 4.3 CIC-only 集成复跑（2026-12-18 17:22–17:5x，独立 BUILD `/var/tmp/lv-mps-task20-evidence`；日志 `/var/tmp/lv-mps-task20-final.log`）

计数：unit=21、negative=30、adversarial=12（含 m1-cic 落盘的 `cic_*` 20 项；m1-cic 同期自测亦报 63/63）。

| 命令 | 退出码 | 结果 |
|---|---:|---|
| `make check-ascii` | 0 | 通过（当时 57 files 快照） |
| `make BUILD=... v111-cic` | 0 | 20 个 CIC 源 → `obj/cic/*.o` → `libcic.a` 20 对象；日志为 `-std=c11`，无 `-std=c17`、无 `src/v111` 编译 |
| `make BUILD=... v111-build` | 0 | 仅 v111 源对象；`liblvmps_v111.a` 无 CIC/无 wrapper 对象 |
| `make BUILD=... v111-check` | 0 | 80→当时 89 checks + 25 headers（m1-contract 新头）；`contract_check` 链接 v111+CIC |
| `make BUILD=... v111-unit` | 0 | **21/21** |
| `make BUILD=... v111-negative` | 0 | **30/30**（LVMPS-NEG 协议；含 `neg_cic_*`） |
| `make BUILD=... v111-adversarial` | 0 | **12/12**（含 `adv_cic_*`） |
| `make BUILD=... v111-test` | 0 | **63/63**（`unit:21/21,negative:30/30,adversarial:12/12`） |
| `make CIC_ROOT=.../no-such-cic BUILD=... v111-cic` | 2 | `[cic] ERROR` + `CIC-001` + `CIC_ROOT` 指引；未产生 `libcic.a` |

该轮 `v111-harness` 曾退出 2，暴露并定位两处 **harness 自身缺陷**（非 CIC 构建缺陷），已在 task-21 修复并验证：
1. 缺 CIC 的负向子 `make v111-cic` 未传 `LV_MPS_INTERNAL=0`，在持锁 harness 继承 `LV_MPS_INTERNAL=1` 下报 “No rule to make target 'v111-cic'” 而非 CIC-001；
2. CIC flag 检查在 `v111-check` 之后运行，CIC 对象已编好导致 `v111-cic` 日志无编译行 → 误报 0 行；已改为 CIC 构建先于 `v111-check`。
另该轮 `make lock-test` 因并行 lane 长时间持锁（与 `_v111_harness`/`_v111_test` 争用）在 clean 阶段超时失败；单独复跑/沙箱（无外部争用）通过。上述修复后的 harness 24/24（含 CIC 全部检查）与 `v111-plugins/examples`、whole-archive 链接验证见 [v111-m1-build-report.md](v111-m1-build-report.md) §4。

### 4.4 与 task-21 的关系

- task-21 在 CIC 构建之上（同一 `V111_LIB`/`CIC_LIB`）将测试/契约检查链接增强为 `-Wl,--whole-archive $(V111_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic`（并加 `kplug/*.so`、`examples/*.so`、`V111_SRC` 排除 plugins）；CIC 对象路径、CIC_CFLAGS、缺 CIC 报错、`v111-cic` 语义保持不变。
- 未完成/边界：task-20 本身不实现 CIC/decider；CIC 判定语义、初材装配与 M1 闭环由实现 lane 与独立验证负责，本报告不作 M1/MPS 通过结论。

## 5 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make check-ascii
make check-doc
make BUILD=/var/tmp/lv-mps-task20 v111-cic
make BUILD=/var/tmp/lv-mps-task20 v111-build
make BUILD=/var/tmp/lv-mps-task20 v111-check
make BUILD=/var/tmp/lv-mps-task20 v111-unit
make BUILD=/var/tmp/lv-mps-task20 v111-negative
make BUILD=/var/tmp/lv-mps-task20 v111-adversarial
make BUILD=/var/tmp/lv-mps-task20 v111-test
make BUILD=/var/tmp/lv-mps-task20 v111-harness
make CIC_ROOT=/var/tmp/no-such-cic BUILD=/var/tmp/lv-mps-missing v111-cic  # expect exit 2 + CIC-001
make lock-test
```

## 6 变更文件

- `Makefile`：CIC 变量/规则/目标；adapter 对象映射；测试/contract_check 链接；harness 依赖；help/注释。
- `scripts/cic-check.sh`（新增）、`scripts/README.md`、`scripts/check-doc.sh`。
- `tests/v111/harness/run-build-checks.sh`、`tests/v111/harness/README.md`。
- `audit/implementation/v111-m1-cic-build-report.md`（本文件）。
- 临时证据脚本/日志：`.tmp/`（gitignored，不交付）；日志在 `/var/tmp/lv-mps-task20-*`。

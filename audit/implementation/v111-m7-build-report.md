# lv-MPS M7.2 CPython 构建接入报告

| 项 | 内容 |
|---|---|
| 任务 | task-37：M7 CPython 构建接入（CPython 3.10 桥源/测试编译与链接、c_business 示例、harness/文档） |
| 执行者 | m0-contract（L0 构建 owner） |
| 日期 | 2026-12-19 |
| 状态 | **完成（冻结快照 277/277 全绿：lead 复跑 v111-test 277/277、harness 31/31、legacy 309、lock-test ALL PASS、check-ascii/doc OK；见 §4.6）**；未提交、未推送 |
| 依据 | lead task-37；m7-bridge 构建需求；[v111-m6b-contract-report.md](v111-m6b-contract-report.md) §7（Python.h 阻断）；[v111-m1-build-report.md](v111-m1-build-report.md)（M1 链接口径） |
| 写区 | `Makefile`、`scripts/**`、`tests/v111/harness/**`、`audit/implementation/v111-m7-build-report.md` |
| 未改动 | `include/lvmps/**`（公共头保持 Python-free）；`src/v111/kernel/bridge/**`（m7-bridge 写区）；旧 `src/tests/examples`（仅读取 examples/v111/python）；`external/level-cic-kernel`（只读）；D13；未 commit/push |

## 0 结论摘要

1. 复用顶层 `PY_CONFIG ?= python3-config` / `PY_INC := $(PY_CONFIG) --includes` / `PY_LIB := $(PY_CONFIG) --embed --ldflags`（stderr 抑制）；`v111` 侧定义 `V111_PY_INC`/`V111_PY_LIB` 并接入 `V111_SRC_INC`/`V111_TEST_INC`（`-I/usr/include/python3.10`），桥源 `bridge_python.c`/`bridge_python_plugin.c`/`bridge_python_roles.c`（`<Python.h>`/`<structmember.h>`）与 m7 测试不再缺头。
2. `V111_TEST_LDLIBS = $(PY_LIB) -ldl -lm -pthread`；测试与 `contract_check` 在 whole-archive 之后链接 CPython embed 库（`-L... -lpython3.10 -lcrypt -ldl -lm`），whole-archive 拉入的 `bridge_python*.o` 的 `Py_*` 符号可解析；fixtures/kplug/examples 不链 `PY_LIB`（不 whole-archive 宿主库）。
3. 新增 `scripts/py-check.sh`（只读校验 `--includes`/`--embed --ldflags` 与 `Python.h`+`structmember.h` 语法编译）与 `_py-check`；当 `src/v111/kernel/bridge/*.c` 存在时，`_py-check` 以 order-only 先于首批 v111 对象编译、并作为 `$(V111_LIB)` 前置；缺/坏 `PY_CONFIG` 在编译前以 `[py] ERROR`+`PY_CONFIG` 失败，不产归档；`v111-harness` 依赖 `_py-check`。
4. `examples/v111/python/c_business.c` 由 `v111-examples`（及 `v111-plugins`）编为 `$(BUILD)/v111/examples/c_business.so`（`-fPIC -shared -Iinclude`，不链宿主/PY_LIB）；`nm -D --undefined-only` 显示 `lvmps_bridge_value_encode_int/decode_int` 由宿主解析；`NEEDED` 仅 `libc.so.6`。`V111_TEST_DEFS` 增加 `LVMPS_M7_EXAMPLE_DIR=examples/v111/python`（绝对路径）。
5. `tests/v111/{unit/m7_bridge_*,negative/neg_m7_bridge_*,adversarial/adv_m7_bridge_*}.c` 仍由既有自动发现覆盖，无需 Makefile 列表；当前 137 测试保持。
6. harness 扩到 30 项（新增 CPython 配置/bridge 编译/PY_INC/PY_LIB/NEEDED libpython/缺 PY_CONFIG/c_business 等）；保留 CIC、kplug、whole-archive、legacy、clean、runner 自检。
7. 公共头与 `check-headers.sh` 不引入 CPython include；legacy 构建配置不变。
8. 未改实现、旧树、external、D13；未提交。

## 1 Makefile 变更

### 1.1 配置

```make
PY_CONFIG ?= python3-config
PY_INC := $(shell $(PY_CONFIG) --includes 2>/dev/null)
PY_LIB := $(shell $(PY_CONFIG) --embed --ldflags 2>/dev/null)
...
V111_PY_INC := $(PY_INC)
V111_PY_LIB := $(PY_LIB)
V111_SRC_INC := -Iinclude -Isrc/v111 -I$(CIC_ROOT)/src $(V111_PY_INC)
V111_TEST_INC := -Iinclude -Isrc/v111 -Itests/v111 -I$(CIC_ROOT)/src $(V111_PY_INC)
V111_BASE_LDLIBS := -ldl -lm -pthread
V111_TEST_LDLIBS := $(V111_PY_LIB) $(V111_BASE_LDLIBS)
```

- 不把 `$(PY_INC)` 放进 `V111_CFLAGS`：`V111_CFLAGS` 被 `export` 给 `check-headers.sh`，公共头必须保持 Python-free；桥源/test 编译经 `V111_SRC_INC`/`V111_TEST_INC` 获得 `PY_INC`，其余 v111 源同路径无副作用。
- `PY_CONFIG` 可覆盖：`make PY_CONFIG=<path> ...`；`PY_INC/PY_LIB` 计算抑制 stderr，由 `py-check` 报清晰错误。
- `V111_PY_SRC := $(filter src/v111/kernel/bridge/%,$(V111_SRC))`；桥源存在时启用 `_py-check` 前置。

### 1.2 检查与链接

- 新增 `_py-check: @bash scripts/py-check.sh "$(PY_CONFIG)"`；`$(V111_OBJ): | _py-check`（order-only，先于对象编译）与 `$(V111_LIB): _py-check`（增量场景）；`_v111_harness` 依赖 `_py-check`。
- `$(V111_CHECK)` 与 `$(V111_BUILD)/tests/%` 继续使用 `$(V111_TEST_LDFLAGS) $(V111_TEST_LDLIBS)`：`-Wl,--whole-archive $(V111_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic` 后接 `$(PY_LIB) -ldl -lm -pthread`。
- fixture 规则改用 `$(V111_BASE_LDLIBS)`（不链 `PY_LIB`）。
- `V111_TEST_DEFS` 增加 `-DLVMPS_M7_EXAMPLE_DIR='"$(abspath examples/v111/python)"'`。

### 1.3 示例

- `V111_EXAMPLE_BASE_SRC := examples/v111/*.c`；`V111_EXAMPLE_PY_SRC := examples/v111/python/*.c`；产物统一平铺到 `$(V111_BUILD)/examples/<name>.so`（`-std=c17 -O2 -g -Wall -Wextra -Werror -fPIC -shared -Iinclude`，不链接宿主/PY_LIB）。
- 新增 python 子目录 pattern 规则；`v111-examples` 现在产出 8 个 .so（7 个原示例/夹具 + `c_business.so`）。

## 2 Scripts / Harness / 文档

- `scripts/py-check.sh`（新增）：校验命令存在、`--includes` 非空、`--embed --ldflags` 含 `-lpython`、`Python.h`+`structmember.h` 可编译；失败退出 2 并给 `[py] ERROR` + `PY_CONFIG` 指引；只读。
- `scripts/README.md`：新增 py-check 行与 "CPython bridge (M7)" 节；更新 examples/link 描述。
- `scripts/check-doc.sh`：必需报告加入本文件。
- `tests/v111/harness/run-build-checks.sh`（24 → 30 项；后续 task-42 入口矩阵检查扩为 31 项）：见 §3；README 同步。
- `Makefile` 头注释/help 增加 CPython/PY_CONFIG 说明。

## 3 Harness 新增检查（引入时 30 项；task-42 后 31 项）

1. `python3-config --includes` 非空（输出首个 include flag）。
2. `scripts/py-check.sh` 通过（Python.h/structmember.h/embed flags）。
3. `v111-build` 编译 `bridge_python.c`/`bridge_python_plugin.c`/`bridge_python_roles.c` 且日志含 `PY_INC`。
4. 缺 `PY_CONFIG` 的 `v111-build` 非零、输出 `[py] ERROR`+`PY_CONFIG`+`python3-config/CPython`、不产 `liblvmps_v111.a`。
5. `v111-examples` 覆盖 `examples/v111/**/*.c`（8 个，含 `python/c_business.c`→`c_business.so`）；`c_business.so` 未定义符号含 `lvmps_bridge_value_`。
6. 样例测试链接：`-lpython`、`PY_INC`、`--no-whole-archive` 之后出现 `-lpython`、`NEEDED libpython`、`LVMPS_M7_EXAMPLE_DIR=`；保留 whole-archive/-rdynamic/lvmps_*/lz2_*/KPLUG 检查。
7. `v111-check` 日志：`contract_check` 链接含 whole-archive + `-lpython`（在 `--no-whole-archive` 后）。

## 4 验证记录

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；\`python3-config --includes = -I/usr/include/python3.10\`；\`--embed --ldflags = -L/usr/lib/python3.10/config-3.10-x86_64-linux-gnu -L/usr/lib/x86_64-linux-gnu -lpython3.10 -lcrypt -ldl -lm\`。

### 4.1 变更前基线（Python.h 阻断）

- \`make BUILD=/var/tmp/lv-mps-m7-baseline v111-build\` 失败：\`src/v111/kernel/bridge/bridge_python.c:40:10: fatal error: Python.h: No such file or directory\`（日志 \`/var/tmp/lv-mps-m7-baseline-build.log\`；与 M6b 报告 §7 一致）。

### 4.2 已执行验证

| 命令 | 退出码 | 结果 | 证据 |
|---|---:|---|---|
| \`bash scripts/py-check.sh\` | 0 | 校验 includes/embed/Python.h+structmember.h 通过 | \`/var/tmp/lv-mps-m7-*\` |
| \`make BUILD=/var/tmp/lv-mps-m7-a v111-build\` | 0 | 成功：\`bridge_python.c/bridge_python_plugin.c/bridge_python_roles.c\` 等用 \`-I/usr/include/python3.10\` 编过；\`liblvmps_v111.a\` 37 个非插件对象（当时 37）；无 warning | \`/var/tmp/lv-mps-m7-build-a.log\` |
| \`make BUILD=/var/tmp/lv-mps-m7-a v111-check\` | 0 | \`[contract-check] PASS: 104 checks\`、\`[headers] PASS: 41 public headers\`；\`contract_check\` 链接 whole-archive + \`PY_LIB\`（\`-lpython3.10 ...\`） | \`/var/tmp/lv-mps-m7-check-a.log\` |
| \`make BUILD=/var/tmp/lv-mps-m7-a v111-examples\` | 0 | 8 个 .so（7 原示例/夹具 + \`c_business.so\`）；\`c_business.so\` NEEDED 仅 \`libc.so.6\`，未定义 \`lvmps_bridge_value_encode_int/decode_int\` 由宿主解析 | \`/var/tmp/lv-mps-m7-examples-a.log\` |
| \`make BUILD=/var/tmp/lv-mps-m7-a v111-test\`（01:05 轮） | 2 | 142 项：negative **65/65**、adversarial **29/29**；unit 45/48；3 失败 = 2 个并发新增测试（\`m7_bridge_interp_test\`/\`m7_bridge_roles_test\` 在 01:04–01:05 落盘，晚于该轮 make 解析）+ \`m7_bridge_plugin_test\` SIGSEGV（已由 m7-bridge 修复，见 §4.3） | \`/var/tmp/lv-mps-m7-test-a.log\`、\`/var/tmp/lv-mps-m7-gdb.log\` |
| \`make BUILD=/var/tmp/lv-mps-m7-h v111-harness\`（01:13 轮） | 2 | 30 项中 **27 PASS**；CPython 5 项（includes/py-check/bridge PY_INC/缺 PY_CONFIG/c_business）与 examples 全 PASS；3 项失败（sample test/\`v111-check\`/contract link）仅因 m3-protocol \`protocol_system.c\` WIP（unused static，-Werror），非 M7 构建 | \`/var/tmp/lv-mps-m7-harness.log\` |
| \`make BUILD=/var/tmp/lv-mps-m7-legacy test\` | 0 | legacy v1.2：unit **27** + negative **234** + adversarial **48** = **309，failures: 0** | \`/var/tmp/lv-mps-m7-legacy.log\` |
| \`make check-doc\` / \`make check-ascii\` | 0 / 0 | docs OK；ascii 117 files OK（M7 报告入 check-doc） | \`/var/tmp/lv-mps-task42-checkdoc.log\` |

### 4.3 外部阻塞与未完成项（如实）

- \`m7_bridge_plugin_test\` 曾 SIGSEGV：gdb 显示 \`bridge_py_call_with_budget\`（bridge_python.c:1525）在 fini/无参路径以 args=NULL 调 \`PyVectorcall_Call\`；m7-bridge 已定位并修复（helper 将 NULL 转空 tuple 并 DECREF），并通知其独立脚本下 67/67 通过。随后 m7 单测增到 6 个（含 \`m7_bridge_crosslang_test\`），**m7-bridge 已全部落盘**（01:40 通知）：6 unit / 7 negative / 3 adversarial；独立脚本 M7 16/16 + 独立探针 3/3 + 静态 6/6 全过（`/var/tmp/lv-mps-m7`，`failures=0`），报告 `audit/implementation/v111-m7-bridge-report.md`。
- M7 构建项本身（\`v111-build/check/examples\`、harness 中 CPython/c_business 检查、\`py-check\`、缺 \`PY_CONFIG\` fail-closed）均已通过；全量 \`v111-test\`/\`v111-harness\` 最终绿需等待并行 lane：m3-protocol \`protocol_system.c\`（01:36 仍在写）、m4-auth \`auth_model.c\`（01:29 落盘，\`auth_model_internal.h\` 嵌套注释/unused static WIP，01:46 已编过 auth；01:52 复跑越过 `lifecycle_control.c`，停在 m3-lifecycle `retire_guard.c`（unused-function WIP））。
- 01:29 复跑 \`v111-build\` 在 m4-auth \`auth_model.c\` 失败（日志 \`/var/tmp/lv-mps-task42-build.log\`）；该失败与本任务构建接入无关，本报告不将其计为 M7 结果。
- 上述 WIP 收敛后，复跑命令见 §5；以该次结果为准。本报告不宣称 M7 完成或 MPS 通过。

### 4.4 02:13 构建/检查复跑（m3-lifecycle 阻断清除后）

- \`make BUILD=/var/tmp/lv-mps-task42-full v111-build\` **EXIT=0**：57 个 v111 对象（含 M7 桥源）；\`v111-plugins\` **EXIT=0**：10 kplug + 8 examples（含 c_business.so）；\`v111-check\` **EXIT=0**：143 checks + 41 headers；\`check-ascii\`/\`check-doc\` EXIT=0（日志 \`/var/tmp/lv-mps-task42-full.log\`）。
- \`v111-test\`：当前树 255 项测试（unit 69、negative 147、adversarial 39）编译中；首轮 700s 预算用于编译未及运行，已按增量 BUILD 续跑（\`/var/tmp/lv-mps-task42-final2.log\`，随后 \`v111-harness\`/\`legacy\`/\`lock-test\`）；M7 6 unit/7 neg/3 adv 将自动纳入。结果以续跑日志为准。
- legacy 309（01:35 已跑）与本轮复跑一致；最终以续跑日志为准。

### 4.5 最终全量绿（03:01）

- \`make BUILD=/var/tmp/lv-mps-task42-full v111-test\` **EXIT=0**：\`summary suites=unit:73/73,negative:153/153,adversarial:47/47 total=273 passed=273 failed=0\`（含 M7 6 unit/7 negative/3 adversarial；日志 \`/var/tmp/lv-mps-task42-test4.log\`）。
- \`v111-harness\` **31/31 PASS**（\`/var/tmp/lv-mps-task42-final2.log\`）；\`v111-build\` 57 对象、\`v111-plugins\` 10 kplug+8 examples、\`v111-check\` 143/41、legacy 309、\`lock-test\` ALL PASS、check-ascii/doc OK。
- M7 测试均在最终 273 项内通过；M7 无残余失败。task-37/42 据此置 completed。

### 4.6 冻结快照 lead 复跑（post-03:11，277 测试）

lead 以 \`/var/tmp/lv-mps-lead-m4-final\` 复跑（日志 \`/var/tmp/lead-m4-final.log\`，03:25–03:38）：\`v111-test\` **277/277**（unit 76/76、negative 154/154、adversarial 47/47，含 M7 6/7/3 与新增 m4_modes 测试）、\`v111-harness\` **31/31**、\`v111-plugins\` 10 kplug + 8 examples、\`v111-check\` 143/41、legacy failures 0、check-ascii 123 OK、check-doc OK、lock-test ALL PASS。M7 无残余失败；冻结证据以 lead 日志为准。

## 5 复跑命令

```sh
# WSL Ubuntu；仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
bash scripts/py-check.sh
make BUILD=/var/tmp/lv-mps-m7 v111-build
make BUILD=/var/tmp/lv-mps-m7 v111-check
make BUILD=/var/tmp/lv-mps-m7 v111-examples
make BUILD=/var/tmp/lv-mps-m7 v111-test
make BUILD=/var/tmp/lv-mps-m7 v111-harness
make BUILD=/var/tmp/lv-mps-m7-legacy test      # legacy v1.2 回归（非 v1.11 证据）
make check-ascii
make check-doc
```

## 6 变更文件

- `Makefile`（PY_INC/PY_LIB、_py-check、examples/python、KPLUG/M7 宏、help/注释）。
- `scripts/py-check.sh`（新增）、`scripts/README.md`、`scripts/check-doc.sh`。
- `tests/v111/harness/run-build-checks.sh`、`tests/v111/harness/README.md`。
- `audit/implementation/v111-m7-build-report.md`（本文件）。
- 日志：`/var/tmp/lv-mps-m7-*`；基线失败 `/var/tmp/lv-mps-m7-baseline-build.log`。

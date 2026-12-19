# lv-MPS M1.3 构建接入报告（kplug 初材 .so、导出符号链接、plugins/initial 排除）

| 项 | 内容 |
|---|---|
| 任务 | task-21：M1.3 构建接入——kplug 初材 .so、whole-archive/-rdynamic 宿主链接、plugins/initial 排除、示例插件（lead 冻结 [v111-m1-contract-review.md](v111-m1-contract-review.md) §2） |
| 执行者 | m0-contract（L0 构建 owner） |
| 日期 | 2026-12-18 |
| 状态 | **构建规则与沙箱验证完成（24/24 harness、63/63 测试）；真实仓库全量复跑待 M1 实现 lane 收敛（见 §4.3）**；未提交、未推送 |
| 依据 | [v111-m1-contract-review.md](v111-m1-contract-review.md) §2；lead task-21 指示；[v111-m1-cic-build-report.md](v111-m1-cic-build-report.md)（task-20 CIC 构建） |
| 写区 | `Makefile`、`scripts/**`、`tests/v111/harness/**`、`tests/v111/README.md`、`audit/implementation/v111-m1-build-report.md` |
| 未改动 | `external/level-cic-kernel`（只读）；`include/lvmps/**`（m1-contract 冻结/改动）；旧 `src/tests/examples`（仅新增 examples/v111 由 m1-loop）；D13/提案正文；未 commit/push |

## 0 结论摘要

1. `V111_SRC` 保持仅自动发现 `src/v111/**/*.c`，**排除 `src/v111/plugins/**`**（wrapper 不入 `liblvmps_v111.a`）；其余服务实现（`kernel/{type,auth,constraint,protocol}`、`initial`、`cic` 等）自动入库。
2. 新增 `v111-plugins`：`src/v111/plugins/initial/kplug_*.c` → `$(BUILD)/v111/kplug/kplug_<name>.so`（`-fPIC -shared`，不链接 `liblvmps_v111.a`/`libcic.a`）；自动发现，7 个 wrapper 齐全时全部构建；同时构建 `examples/v111/*.c` → `$(BUILD)/v111/examples/<name>.so`。
3. 新增 `v111-examples`（单独构建 examples；`-fPIC -shared -Iinclude`，不链接宿主库）。
4. 测试与 `contract_check` 链接改为 `-Wl,--whole-archive $(V111_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic -ldl -lm -pthread`（`V111_LIB`=`liblvmps_v111.a`，`CIC_LIB`=`libcic.a`）；验证 `lvmps_*`/`lz2_*` 进入动态符号表（`contract_check` nm -D 84/248；样例测试二进制 86/248），供 `kplug_*.so` dlopen 解析。
5. `LVMPS_V111_KPLUG_DIR` 编译期宏默认 `$(abspath $(V111_BUILD)/kplug)`；测试运行环境变量优先（`${LVMPS_V111_KPLUG_DIR:-<default>}`），可由探针指向 `/var/tmp` 副本做失败注入；`LVMPS_V111_FIXTURE_DIR`/`LVMPS_V111_BUILD_DIR` 同理运行期可覆盖。
6. `_v111_unit/_v111_negative/_v111_adversarial/_v111_test/_v111_test_bins` 依赖 `kplug .so` + `examples .so` + fixtures；测试规则只依赖两库/公共头（fixtures 由套件目标统一依赖，避免单样例触发全部夹具编译）。
7. harness 扩到 **24 项**：V111_SRC 排除 plugins、7 wrapper 完整、v111 归档无 CIC/kplug 对象、v111-cic 20 对象 C11、缺 CIC-001、v111-plugins 7 个 ELF shared 无宿主 NEEDED/导出 `lvmps_kernel_plugin_v1`、v111-examples、样例链接 whole-archive/-rdynamic/动态符号/KPLUG 宏、clean/锁绕过/旧树/runner 自检等。
8. **沙箱验证（已知良好源 + 真实 decider wrapper + 6 个合成 wrapper + 1 示例 + 63 测试）全绿**：`v111-cic/build/plugins/examples/check/unit/negative/adversarial/test` EXIT=0，harness **24/24 PASS**（日志 `/var/tmp/lv-mps-task21-sandbox.log`、`/var/tmp/lv-mps-task21-sandbox-harness.log`）。
9. 真实仓库：7 个 `kplug_*.c` 与 7 个 `examples/v111/*.c` 已由 lane 落盘；`v111-plugins`/`v111-examples` 真实构建结果见 §4.2；M1 服务源/测试仍在 lane WIP，全量 `v111-test`/`v111-harness` 待收敛复跑（§4.3）。

## 1 Makefile 变更

### 1.1 源码发现与排除

```make
V111_SRC := $(sort $(shell find src/v111 -type f -name '*.c' ! -path 'src/v111/plugins/*' 2>/dev/null))
```

- 保持“仅 `src/v111` 自动发现”；不混旧树、不含 external CIC、不含 `plugins/**`。`_print-v111-src` 输出该列表；harness 对比 `find src/v111 -name '*.c' ! -path 'src/v111/plugins/*'`。
- 服务实现（`src/v111/{abi,boot,cic,fp,initial,kernel,internal}` 下 `.c`）仍自动入库；CIC adapter `src/v111/cic/*.c` 仍映射 `obj/cic_adapter/*.o`（与 external `obj/cic/*.o` 分离，task-20 约定不变）。

### 1.2 kplug / examples 变量与规则

```make
V111_PLUGIN_SRC := $(sort $(wildcard src/v111/plugins/initial/kplug_*.c))
V111_KPLUG_NAMES := $(patsubst src/v111/plugins/initial/kplug_%.c,%,$(V111_PLUGIN_SRC))
V111_PLUGIN_SO := $(patsubst src/v111/plugins/initial/kplug_%.c,$(V111_BUILD)/kplug/kplug_%.so,$(V111_PLUGIN_SRC))
V111_KPLUG_DIR := $(abspath $(V111_BUILD)/kplug)
V111_PLUGIN_CFLAGS := $(filter-out -Wmissing-prototypes,$(V111_CFLAGS))
V111_EXAMPLE_SRC := $(sort $(wildcard examples/v111/*.c))
V111_EXAMPLE_SO := $(patsubst examples/v111/%.c,$(V111_BUILD)/examples/%.so,$(V111_EXAMPLE_SRC))
V111_EXAMPLE_CFLAGS := -std=c17 -O2 -g -Wall -Wextra -Werror -fPIC -shared -Iinclude
```

- kplug 规则：`$(CC) $(V111_PLUGIN_CFLAGS) $(V111_SRC_INC) -fPIC -shared $< -o $@`；`V111_SRC_INC = -Iinclude -Isrc/v111 -I$(CIC_ROOT)/src`；依赖 `$(V111_HEADERS)` 与 `$(V111_INTERNAL_HEADERS)`（`src/v111/**/*.h`，含 `kernel/protocol/meta_loader.h`、`cic/*.h`）——头变化自动重建。**不链接** `liblvmps_v111.a`/`libcic.a`；仅对 wrapper 放宽 `-Wmissing-prototypes`（导出入口 `lvmps_kernel_plugin_v1` 可由包装源直接定义；`cic_plugin.h` 等已声明者照常），其余 `-Werror` 保留。
- example 规则：`$(CC) $(V111_EXAMPLE_CFLAGS) $< -o $@`；仅 `-Iinclude`（公共 user ABI），不链接宿主库。
- `_v111_plugins: $(V111_PLUGIN_SO) $(V111_EXAMPLE_SO)`：无 `kplug_*.c` 则报错退出 2（列出 M1 期望 7 名）；否则输出已构建数量。`_v111_examples: $(V111_EXAMPLE_SO)`；无示例时打印“none present (optional)”并成功（示例可选）。
- 公共目标：`v111-plugins`、`v111-examples`（均经 `scripts/build-lock.sh run`）。

### 1.3 链接（整库导出宿主符号）

```make
V111_TEST_LDFLAGS := -Wl,--whole-archive $(V111_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic
V111_TEST_LDLIBS  := -ldl -lm -pthread
```

- 测试规则：`$(CC) $(V111_CFLAGS) $(V111_TEST_INC) $(V111_TEST_DEFS) $< $(V111_TEST_LDFLAGS) $(V111_TEST_LDLIBS) -o $@`；`contract_check` 同 flags。
- 效果：`liblvmps_v111.a` 与 `libcic.a` 全部对象（含未被测试直接引用的对象）进入可执行文件，`-rdynamic` 将其 `lvmps_*`/`lz2_*` 符号写入动态符号表；`kplug_*.so` 的未定义 `lvmps_*` 在 `dlopen` 时由宿主解析，同一进程只有一份静态状态（不把库分别链进 `.so` 与可执行）。M1 不引入共享库（M8 再评估）。
- `V111_TEST_DEFS` 增加 `-DLVMPS_V111_KPLUG_DIR='"$(V111_KPLUG_DIR)"'`；测试运行 recipe 以 `LVMPS_V111_KPLUG_DIR="${LVMPS_V111_KPLUG_DIR:-<default>}"` 传 env，操作者/探针可覆盖。
- `_v111_test_bins` 继续用于 harness 检查样例链接；其依赖增加 `$(V111_EXAMPLE_SO)`；测试规则本身不再依赖全部 fixtures（避免单样例触发 21 个夹具编译，harness 保持快速）。

## 2 Harness 更新（24 项）

在 task-20 的 20 项基础上新增/调整：

- `V111_SRC` 自动发现对比排除 `src/v111/plugins/**`，并显式断言列表无 `src/v111/plugins/`；M1 必需 7 个 wrapper 完整性检查（缺失即 FAIL，列出缺失名）。
- v111 归档不含 kplug wrapper 对象（`kplug_*.o` 与归档对象求交）。
- `v111-plugins`：每个 `kplug_<name>.c` 产出 `kplug_<name>.so`，数量一致；`readelf -h` 为 DYN；`readelf -d` 无 `NEEDED liblvmps/libcic`；`nm -D --defined-only` 导出 `lvmps_kernel_plugin_v1`。
- `v111-examples`：存在 `examples/v111/*.c` 时每个产出 ELF shared、无宿主 NEEDED；不存在时显式 PASS（可选，pending lane）。
- 样例测试二进制：日志含 `--whole-archive`、`--no-whole-archive`、`-rdynamic`、`-ldl/-lm/-pthread`、`liblvmps_v111.a`、`libcic.a`、`LVMPS_V111_KPLUG_DIR=`；`nm -D --defined-only` 含 `lvmps_` 与 `lz2_`。
- 修复 harness 自身缺陷：`set -o pipefail` 下 `nm ... | grep -q` 触发 SIGPIPE 误报（改为先落临时文件再 grep）；缺 CIC 负向子 make 传 `LV_MPS_INTERNAL=0`；CIC 构建先于 `v111-check`（保证 flag 检查看到编译行）；legacy 混编改用 `_print-legacy-src` 精确对象列表（修 basename 合法重名）。
- 目标存在检查扩为 `v111-unit/negative/adversarial/test/plugins/examples`。

## 3 与 lane 对接

- **m1-cic**：`src/v111/cic/*.c` 自动入库（adapter 对象 `obj/cic_adapter/`）；`kplug_decider_cic.c` 由 `v111-plugins` 构建；`cic_plugin_test` 直接 include 包装源方式不受影响；测试链接 whole-archive 两库 + `-rdynamic`。
- **m1-loop**：`v111-plugins` 同时构建 `examples/v111/*.c`；测试目标依赖 `V111_EXAMPLE_SO`；wrapper 可 `#include "kernel/protocol/meta_loader.h"`（`-Isrc/v111`）；host-only 符号由 whole-archive/-rdynamic 解析；`LVMPS_V111_KPLUG_DIR`/`LVMPS_V111_BUILD_DIR` 宏+env 可用。
- **m1-init**：`lvmps_plugin_loader_resolve` 实现不属 task-21（构建侧无阻塞；插件 loader 源自动入库）；其 `boot.c` group 事务增量同步自动生效；已回复。
- **m1-types/m1-auth**：`kernel/{type,auth,constraint}` 源与 7 个 wrapper 自动覆盖；未改其写区。
- **m1-verifier**：已同步 whole-archive/-rdynamic 链接口径、`v111-plugins/examples`、`LVMPS_V111_KPLUG_DIR` 宏/env；其探针链接命令按 review §2。

## 4 验证记录

### 4.1 沙箱验证（规则验证；非 M1 证据）

沙箱 `/var/tmp/lv-mps-task21-sandbox`：已知良好的 17 个 v111 源（abi/boot/cic/fp/kernel-cell）+ 真实 `kplug_decider_cic.c` + 6 个合成 `kplug_*.c` + 1 个合成 `user_plugin_demo.c` + 63 个已有测试 + 21 夹具 + CIC 副本。结果（日志 `/var/tmp/lv-mps-task21-sandbox.log`、`/var/tmp/lv-mps-task21-sandbox-harness.log`）：

| 命令 | 退出码 | 结果 |
|---|---:|---|
| `v111-cic` / `v111-build` | 0 / 0 | CIC 20 对象；v111 17 对象（不含 plugins） |
| `v111-plugins` | 0 | **7** 个 kplug .so + 1 个 example .so |
| `v111-examples` | 0 | 1 个 example .so |
| `v111-check` | 0 | 89 checks + 25 headers |
| `v111-unit` / `v111-negative` / `v111-adversarial` | 0 / 0 / 0 | 21/21、30/30、12/12 |
| `v111-test` | 0 | **63/63**（`unit:21/21,negative:30/30,adversarial:12/12`） |
| `v111-harness` | 0 | **24/24 PASS**（含 CIC、7 kplug、example、whole-archive/-rdynamic、KPLUG 宏、旧树、clean、runner 自检） |

### 4.2 真实仓库（构建/规则实测）

- 7 个真实 wrapper 已落盘：`kplug_{meta_loader,kernel_auth,type_system,decider_cic,base_checkers,base_types,constraint}.c`；`examples/v111/` 有 `user_plugin_demo.c` + 负例夹具 6 个。
- `kplug_decider_cic.so` 早期单 wrapper 实测：ELF DYN，`NEEDED` 仅 `libc.so.6`，导出 `lvmps_kernel_plugin_v1`/`lvmps_decider_cic_v1`。
- `contract_check`（whole-archive + `-rdynamic`）实测：动态符号表定义 `lvmps_*` 84 个、`lz2_*` 248 个。
- **真实仓库 `v111-plugins` 已成功产出 7 个 .so**（m1-auth 于 18:23–18:24 实跑，BUILD=`/var/tmp/lv-mps-m1-auth`）：`kplug_{base_checkers,base_types,constraint,decider_cic,kernel_auth,meta_loader,type_system}.so`；`v111-plugins` 同时产出 `examples/v111/` 7 个示例/夹具 .so（`user_plugin_demo.so` 等）。抽检 `kplug_meta_loader.so`：`nm -D --defined-only` 导出 `lvmps_kernel_plugin_v1`、`lvmps_meta_loader_ops_v1`；`readelf -d` 仅 `libc.so.6` NEEDED（无 `liblvmps`/`libcic`）。此前在隔离副本试构建时 `kplug_constraint` 曾因 `constraint_internal.h` 嵌套注释失败（m1-auth 已修，属 WIP 非规则缺陷）。
- 我本机的真实 `v111-plugins` 复跑多次因并行 lane 长时间持锁（`_v111_unit`/`_v111_test`/`_v111_lib`）在 180s/110s 等待超时；真实产物以 m1-auth 的上述 BUILD 与 lane 后续复跑为准。
- 真实 `v111-test`/`v111-harness` 全量结果待 lane 收敛、锁释放后复跑（§4.3）。

### 4.3 真实仓库全量复跑（待 lane 收敛，最后更新）

截至本报告写入（19:10），M1 实现 lane（m1-init/types/auth/loop）仍在落盘/修复服务源与测试（src 非插件源 25 个、7 wrapper，tests 79 项且仍在增长）；真实仓库构建锁被各 lane 的 `v111-test`/`v111-harness` 长时间占用。

**19:05 真实全量复跑尝试**（BUILD=`/var/tmp/lv-mps-task21-final`，日志 `/var/tmp/lv-mps-task21-final-test.log`）：`v111-build` 成功编译 **25 个非插件 v111 对象** → `liblvmps_v111.a`（不含 wrapper），`v111-cic` 成功产 `libcic.a`（20 对象）；随后测试编译停在 m1-auth 的 WIP 测试（`m1_auth_test_util.h:150` 使用不存在成员 `reserved0`；`m1_auth_service_test.c:194` 对 `lv_cell_id` 用 `==`），已转告 m1-auth；该轮尚未到达 `v111-plugins` 构建步骤。真实 7 个 wrapper + 7 个 examples 的 `.so` 已由 m1-auth 在 `/var/tmp/lv-mps-m1-auth` 用本 Makefile 规则构建成功（18:23–18:24）。

本报告不把 WIP 结果计为通过；沙箱 24/24 与 63/63 证明构建规则正确，真实仓库的 `v111-test`/`v111-harness` 全量以 lead/lane 收敛后复跑为准。

## 5 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make check-ascii
make check-doc
make BUILD=/var/tmp/lv-mps-m1 v111-cic
make BUILD=/var/tmp/lv-mps-m1 v111-build
make BUILD=/var/tmp/lv-mps-m1 v111-plugins
make BUILD=/var/tmp/lv-mps-m1 v111-examples
make BUILD=/var/tmp/lv-mps-m1 v111-check
make BUILD=/var/tmp/lv-mps-m1 v111-unit
make BUILD=/var/tmp/lv-mps-m1 v111-negative
make BUILD=/var/tmp/lv-mps-m1 v111-adversarial
make BUILD=/var/tmp/lv-mps-m1 v111-test
make BUILD=/var/tmp/lv-mps-m1 v111-harness
make CIC_ROOT=/var/tmp/no-such-cic BUILD=/var/tmp/lv-mps-missing v111-cic  # expect 2 + CIC-001
make lock-test
```

## 6 变更文件

- `Makefile`：V111_SRC 排除 plugins；kplug/examples 变量/规则/目标；whole-archive/-rdynamic 链接；KPLUG 宏与 env；测试依赖与 example 依赖；help/注释。
- `scripts/README.md`、`scripts/run-v111-tests.py`（默认 KPLUG env）、`scripts/check-doc.sh`（新增本报告/CIC 报告/CIC-001 必需项）。
- `tests/v111/harness/run-build-checks.sh`（24 项）、`tests/v111/harness/README.md`。
- `tests/v111/README.md`（plugins/examples/链接/KPLUG 约定）。
- `audit/implementation/v111-m1-build-report.md`（本文件）、`audit/implementation/v111-m1-cic-build-report.md`（task-20 收尾更新）。
- 临时沙箱/证据脚本在 `.tmp/`（gitignored）；日志在 `/var/tmp/lv-mps-task21-*`。

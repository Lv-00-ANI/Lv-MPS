# tests/v111 — v1.11 测试目录与约定

本目录只承载 **D13 v1.11** 的测试，与旧 `tests/unit|negative|adversarial`（v1.2 历史回归，309 项）完全分离。旧测试与 `tests/negative/expected.json` **不是** v1.11 证据，也不被 v111 构建/运行入口读取。独立验证在 [independent/](independent/) 与 `audit/verification/v111/`，由 m0-verifier 维护；本目录其余部分是实现侧测试与构建 harness。

## 1 目录

| 目录 | 内容 | 归属 |
|---|---|---|
| `unit/*.c` | 正例单元测试；每个 `.c` 一个自检可执行文件 | 实现 lane（M0：m0-fp/m0-gate/m0-boot） |
| `negative/*.c` | 负例测试；必须按 §3 协议声明期望并以约定拒绝码退出 | 实现 lane |
| `adversarial/*.c` | 对抗/单点变异测试；exit 0 = 未找到反例（通过） | 实现 lane |
| `fixtures/*.c` | 可选测试夹具插件；自动编译为 `.so`（见 §5） | 实现 lane |
| `../src/v111/plugins/initial/kplug_*.c` | 初材内核插件包装源；**不进入** `V111_SRC`/库，由 `v111-plugins` 编为 `$(BUILD)/v111/kplug/kplug_<name>.so`（见 §5） | 实现 lane |
| `../examples/v111/*.c` | 用户 C 插件示例；由 `v111-examples` 编为 `$(BUILD)/v111/examples/<name>.so`（见 §5） | 实现 lane（m1-loop） |
| `harness/` | 契约/头/构建/运行器自检（非机制证据；M1 25 头 + M2 `kernel/cic.h` = 26 头，contract_check 含 M2 常量/布局/符号/token 断言） | L0 |
| `independent/` | 独立验收探针与模型（非实现方预期表） | m0-verifier |

测试源文件单文件自包含（含 `main`）；辅助声明可放头文件，不建议多 `.c` 链接。**自动发现**：`tests/v111/{unit,negative,adversarial}/*.c` 任意 `.c` 都会进入对应套件并在下一次 `make` 自动编译，无需修改 Makefile；`tests/v111/fixtures/*.c` 自动编为 `.so`。旧树与 `tests/v111/independent/` 不进入这些套件。

## 2 构建与运行入口

```sh
make BUILD=/var/tmp/lv-mps-m0 v111-unit
make BUILD=/var/tmp/lv-mps-m0 v111-negative
make BUILD=/var/tmp/lv-mps-m0 v111-adversarial
make BUILD=/var/tmp/lv-mps-m0 v111-test        # v111-check + 三个套件 + 初材/示例 .so
make BUILD=/var/tmp/lv-mps-m0 v111-build       # 仅 v111 库（含 CPython 桥源）
make BUILD=/var/tmp/lv-mps-m0 v111-check       # contract_check（whole-archive+PY_LIB）+ 53 头自包含/隔离
make BUILD=/var/tmp/lv-mps-m0 v111-plugins     # 初材 kplug_*.c -> kplug/*.so + examples/**/*.so
make BUILD=/var/tmp/lv-mps-m0 v111-examples    # examples/v111/**/*.c -> examples/*.so（含 c_business.so）
make BUILD=/var/tmp/lv-mps-m0 v111-cic         # external CIC -> libcic.a（只读）
make BUILD=/var/tmp/lv-mps-m0 v111-harness     # 构建系统 + CIC + kplug + CPython + 运行器自检
```

- 所有入口经 `scripts/build-lock.sh run` 取锁；使用独立 `BUILD`（WSL ext4）。测试二进制位于 `$(BUILD)/v111/tests/<suite>/<name>`，夹具在 `$(BUILD)/v111/tests/fixtures/`；初材在 `$(BUILD)/v111/kplug/`；示例在 `$(BUILD)/v111/examples/`；CIC 在 `$(BUILD)/v111/libcic.a`。公共入口全集见 `tests/v111/independent/config/entrypoints.conf`（含 `v111-cic`/`v111-plugins`/`v111-examples` 等）。
- 编译口径：`-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread`；`-Iinclude -Isrc/v111 -Itests/v111 -I$(CIC_ROOT)/src` 及 CPython 桥 `$(PY_INC)`（`PY_CONFIG ?= python3-config`；公共头/header 检查不用 PY_INC）。测试/契约检查链接：`$< -Wl,--whole-archive $(V111_LIB) $(CIC_LIB) -Wl,--no-whole-archive -rdynamic $(PY_LIB) -ldl -lm -pthread`（whole-archive 把全部 `lvmps_*`/`lz2_*`/`Py_*` 引用与符号带入；`PY_LIB=$(PY_CONFIG) --embed --ldflags` 解析 CPython；宿主进程内只有一份状态）。
- 测试宏：`LVMPS_V111_FIXTURE_DIR`、`LVMPS_V111_BUILD_DIR`、`LVMPS_V111_KPLUG_DIR`（默认 `$(abspath $(V111_BUILD)/kplug)`；绝对路径字符串）、`LVMPS_M7_EXAMPLE_DIR`（`examples/v111/python` 绝对路径）。运行环境另设 `LVMPS_V111_ROOT`、`LVMPS_V111_BUILD_DIR`、`LVMPS_V111_FIXTURE_DIR`、`LVMPS_V111_KPLUG_DIR`（**环境变量优先**，可指向 `/var/tmp` 副本做失败注入）；测试内用 `getenv(...)` 或宏。
- M5/M6a 契约（48 头）：M5 依赖视图/撤销/补偿适配与 M6a 效果/outbox/处置/完整故障事实头均由 `v111-check` 的 48 头自包含/user-surface 检查覆盖；相应实现与测试 `tests/v111/{unit,negative,adversarial}/*` 仍自动发现（详见 `include/lvmps/README.md` 与 `audit/implementation/v111-m5m6a-integration-report.md`）。
- M6c 契约（52 头）：`kernel/{update,process,host,trust}.h` 为 kernel-only（不加入 user-surface）；非初材 kplug `kplug_boot_update.c`/`kplug_control.c`/`kplug_deps.c` 由既有 `v111-plugins` 自动发现（`src/v111/plugins/initial/kplug_*.c`，当前 13 个 wrapper）编译为 `$(BUILD)/v111/kplug/kplug_<name>.so`，无新增公开 BUILD 目标；详见 `include/lvmps/README.md` 与 `audit/implementation/v111-m6c-integration-report.md`。
- M10 契约（53 头）：`kernel/ownership.h` 为 kernel-only（不加入 user-surface），`fault/gate/assembly/update/type/initial/auth/unit.h` 追加（C1–C6 + WP-13）；`LVMPS_UPDATE_API_VERSION=2`、`LVMPS_TYPE_SYSTEM_API_VERSION=3`；C6 WP-07 `kplug_resource.c` 已落盘（当前 14 个 wrapper），仍由既有 `v111-plugins` 自动发现 `src/v111/plugins/initial/kplug_*.c`，无新增公开 BUILD 目标；详见 `include/lvmps/README.md` 与 `audit/implementation/v111-m10-integration-report.md`。
- M7 CPython：`scripts/py-check.sh` 只读校验 CPython 3.10 配置；`src/v111/kernel/bridge/*.c` 存在时 `_py-check` 先于对象编译并在缺/坏 `PY_CONFIG` 时以 `[py] ERROR` 失败（不产归档）；`examples/v111/python/c_business.c` 编为 `$(BUILD)/v111/examples/c_business.so`，测试经 `LVMPS_V111_BUILD_DIR`/`LVMPS_M7_EXAMPLE_DIR` 定位。
- 运行器：`scripts/run-v111-tests.py --suite unit|negative|adversarial|all --build <V111_BUILD> [--timeout N]`；默认单测超时 60s（`make ... V111_TEST_TIMEOUT=N` 可覆盖）。
- 运行器退出码：**0** 全部通过；**1** 至少一个测试失败；**2** 配置错误（空套件、用法错误、目录缺失）。**空套件不是通过**：`v111-test` 要求三个套件都非空；某套件为空时打印 `no test sources ...` 并返回 2。实现 lane 还没落测试时，对应目标会显式失败而不是假绿。
- 运行器输出：每项 `PASS <suite>/<name> <detail>` 或 `FAIL ... <原因>`；末尾 `summary suites=... total=... passed=... failed=...`。

## 3 负例约定（与 T5 §1.4 / m0-verifier 的 `classify_negative` 对齐）

负例通过的必要条件（全部满足，缺一不可）：

1. 进程**正常启动**并**正常退出**（非超时、非信号终止、非启动失败；崩溃不算拒绝）；
2. 退出码等于**声明的精确拒绝码**（默认 1；允许 1..125；0 不是拒绝）；
3. 输出/结构化记录含**指定具名原因**（错误名或 `lv_reason` 名，见下）；
4. 目标副作用为零（测试断言并声明 `side_effect=0`；独立验证另行核对真实零效果）；
5. 前置状态与后置状态已核对（测试内部断言；失败即非零退出）。

**文件首行**（第一个非空行）必须是单行指令：

```c
/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
```

- `reason=`：必填；必须是 D13 附录 B 错误名（如 `E_OUT_OF_SCOPE`、`E_UNJUDGED`、`E_STALE_HANDLE`、`E_CONSTRAINT_CHANGED`、`E_LEASE_EXPIRED`、`E_POOL_FULL`、`E_ARENA_FULL`、`E_NOT_READY`、`E_DRAINING`、`E_DESTROYED`、`E_TYPE_MISMATCH`、`E_OWNER_MISMATCH`、`E_DEPTH_EXCEEDED`、`E_POOL_GONE`、`E_POOL_EPOCH`、`E_NOT_POOLABLE`、`E_INTERNAL`）或 `lv_reason` 名（如 `MODE_VIOLATION`、`VERSION_MISMATCH`、`BUDGET_EXHAUSTED`、`CHECKER_UNAVAILABLE`、`AUTH_MISSING`、`DISPOSAL_UNAVAILABLE`、`FAULT_LOG_FULL`、`FINISH_CONFLICT`、`SLOW_PATH_DISALLOWED` 等，完整集合见运行器 `ALLOWED_REASONS`）。不接受 `OK`/`NONE`/未知 token。
- `exit=`：必填；1..125 的整数；实际进程退出码必须与之相等。
- `side_effect=`：必填；只能为 `0`。
- 不允许未知键、重复键、多行指令。

**正确拒绝时**，程序必须向 stdout 输出**恰好一行**规范结果（可在此之前输出诊断）：

```text
LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0
```

并 `return 1`（或声明码）。示例：

```c
/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
#include <stdio.h>
#include <lvmps/...>
int main(void) {
    /* 触发违规；断言 API 返回 E_OUT_OF_SCOPE，目标回调计数为 0，状态未变 */
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}
```

**运行器判定**（`scripts/run-v111-tests.py`）：
- 启动失败、超时、信号终止（`returncode < 0`）、实际退出码 ≠ 声明码、缺少/多行/畸形 `LVMPS-NEG-RESULT`、`reason` 与声明不符、`side_effect` 非 0、指令缺失/非法、二进制缺失 —— 全部 `FAIL`，绝不算“成功拒绝”。
- 运行器校验的是**协议**（退出码/具名原因/副作用声明/正常退出）；具体 API 返回码与零副作用由测试断言，并由 m0-verifier 的独立探针另行验证。不要用“仅非零退出”当负例。
- 测试必须自行确保不留下仓库内文件/进程；临时文件放 `TMPDIR` 或 `LVMPS_V111_BUILD_DIR` 下并在退出前清理；不要写仓库根（避免并发探针污染）。

**正例/对抗**：`unit` 与 `adversarial` 中每个 `.c` 自行断言；**exit 0 = 通过**，非零/信号/超时 = 失败。对抗测试表示“未找到反例”；找到反例应返回非零并打印反例。与旧 309 不同，v111 负例不要求测试二进制自行“失败退出 0”；负例程序本身以约定拒绝码退出，运行器把该约定拒绝视为 PASS。

## 3.1 M2 测试口径（类型快照/检查视图/CIC 池缓存）

- **公共契约**：`include/lvmps/type.h`、`kernel/type.h`（追加式 M2 增量）、`kernel/cic.h`（新）；M1 25 头与 M1 测试/探针保持兼容；“保持 M1 测试/独立探针全绿”是 M2 实现的硬约束。实现 lane 测试命名建议 `m2_type_*`/`m2_cic_*`（unit/negative/adversarial），不覆盖/改动 M1 断言（除为适配 `LVMPS_TYPE_SYSTEM_API_VERSION=2`、`LVMPS_CIC_EVIDENCE_VERSION=2` 与新增 ownership 字段的编译期同步；语义断言应保留）。
- **M2 观测口径**：快照导出/导入（规范字节可复算：`payload_hash=FNV(payload)`、`snapshot_hash=FNV(header[0..55]||payload)`；失败零副作用、原子导入、`VERIFY_ONLY`）；编译检查视图（`compile/get/invalidate/revalidate/stats`，同绑定同 content_hash、失效→门 `E_CONSTRAINT_CHANGED`、新类型版本不使旧视图失效）；TypePin 精确核验；CIC 池/缓存（`lvmps_decider_cic_ops_v1` 可选符号；默认单实例/缓存关闭；`evidence.version=2`；缓存失效 scope 仅 `ALL/BY_MODEL_HASH/BY_KEY_DIGEST/BY_CONFIG`）。
- **负例/反例**：M2 新操作的拒绝断言以 `(status, reason, diag.detail token)` 为准（token 见 `type.h` `LVMPS_DETAIL_*` 与 `kernel/cic.h`）；M1 负例仍按原 M1 口径。独立验证（m2-verifier）只使用公共头 + 真实库 + 真实 kplug + 自编用户插件夹具，不读内部头/实现预期表，见 `tests/v111/independent/m2/` 与 `audit/verification/v111/M2/`。
- **显式未覆盖（M2 切片外）**：类型/检查器 unregister/retire/delete、引用保护的插件卸载（M3/MPS-45）；持久快照存储/结构库/git/恢复编排/首差异存储对账（M6b）；跨进程/隔离/性能（M8）；Lean/GPU 执行（外部 U）；CIC 内核自身改动（external 只读，CIC-001）。M2 通过不关闭任何 MPS 整项或 G3。

## 4 与独立验证的关系

- 独立验证（`tests/v111/independent/`、`audit/verification/v111/M0/`）不复用本目录的测试断言、`tests/negative/expected.json` 或实现预期表；其负例同样要求“正常启动 + 约定退出码 + 具名原因 + 零副作用 + 前后状态”。
- 本目录测试通过不构成 MPS/G1 通过证据；M0 出口仍需独立验证。m0-verifier 的 `entrypoints.conf` 是入口锁矩阵的独立配置；新增 `v111-unit`/`v111-negative`/`v111-adversarial`/`v111-test` 均为经构建锁的 build 入口，空套件会返回 2（配置错误），不应被当作通过。

## 5 夹具插件（可选）

需要 `.so` 夹具（例如 loader 的 ok/bad-ABI/init-fail 插件）时，将源文件放在 `tests/v111/fixtures/*.c`（无 `main` 也可；导出内核插件入口 `lvmps_kernel_plugin_v1` 等）。Makefile 自动编译为 `$(V111_BUILD)/tests/fixtures/<name>.so`；测试可用：

- 编译期：`LVMPS_V111_FIXTURE_DIR`（绝对路径字符串）；
- 运行期：`getenv("LVMPS_V111_FIXTURE_DIR")`。

夹具 `.c` 不进入 unit/negative/adversarial 套件，也不会被当作测试可执行文件。若夹具必须放在别处，请先与 L0/lead 对齐路径约定。

**初材 kplug 与示例（M1 冻结裁定）**：`src/v111/plugins/initial/kplug_*.c` 被 `V111_SRC` 排除，由 `make v111-plugins` 编为 `$(BUILD)/v111/kplug/kplug_<name>.so`（`-fPIC -shared`，不链接宿主库；未定义 `lvmps_*`/`lz2_*` 在 dlopen 时由宿主解析）；M1 必需 7 个（`meta_loader kernel_auth type_system decider_cic base_checkers base_types constraint`）。`examples/v111/*.c` 与 `examples/v111/python/*.c` 由 `make v111-examples`（及 `v111-plugins`）平铺编为 `$(BUILD)/v111/examples/<name>.so`（`-fPIC -shared -Iinclude`，仅公共 user ABI，不链宿主/PY_LIB）；M7 `c_business.c` → `c_business.so`（`lvmps_bridge_value_*` 宿主解析）。测试用 `getenv("LVMPS_V111_KPLUG_DIR")` 或宏 `LVMPS_V111_KPLUG_DIR` 定位 kplug `.so`；运行期环境变量优先于默认目录。

**M7 CPython 测试**：`tests/v111/{unit/m7_bridge_*,negative/neg_m7_bridge_*,adversarial/adv_m7_bridge_*}.c` 与其它 v111 测试一样自动发现、自动链接 whole-archive + `PY_LIB`；`examples/v111/python/*.py` 为示例/夹具脚本，经 `LVMPS_M7_EXAMPLE_DIR` 或相对路径 `examples/v111/python` 定位；CPython 解释器单实例/生命周期与桥语义由 m7-bridge 与独立验证负责，本目录只保证构建/链接与套件协议。

## 6 运行器自检

`python3 tests/v111/harness/runner-selftest.py`（也由 `make v111-harness` 调用）在临时 root 中验证运行器：正例通过/失败、信号、超时、负例正确拒绝、错误退出码、错误原因、缺结果行、多结果行、`side_effect=1`、缺/坏指令、缺二进制、空套件、`suite=all` 缺套件、混合通过/失败。它只验证运行器协议，不声称任何机制实现通过。

## 7 证据与命令

```sh
# WSL Ubuntu，仓库根；独立 BUILD
make BUILD=/var/tmp/lv-mps-m0 v111-test
make BUILD=/var/tmp/lv-mps-m0 v111-harness
make BUILD=/var/tmp/lv-mps-m0 v111-check
```

M0.2 构建/tests 入口的证据见 `audit/implementation/v111-m0-build-report.md`；CIC 构建见 `audit/implementation/v111-m1-cic-build-report.md`；初材 `.so`/whole-archive 链接/示例见 `audit/implementation/v111-m1-build-report.md`；M7 CPython 构建见 `audit/implementation/v111-m7-build-report.md`；M3/M4/M6b 头/README/harness/contract_check 整合见 `audit/implementation/v111-m3m4m6b-integration-report.md`；M5/M6a（48 头）整合见 `audit/implementation/v111-m5m6a-integration-report.md`；M6c（52 头）整合见 `audit/implementation/v111-m6c-integration-report.md`；M10（53 头）整合见 `audit/implementation/v111-m10-integration-report.md`。旧 `make test` 仍是 legacy v1.2 回归，不计入 v1.11。

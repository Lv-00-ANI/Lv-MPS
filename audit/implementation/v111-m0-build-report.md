# lv-MPS M0.2 构建与测试入口扩展报告

| 项 | 内容 |
|---|---|
| 任务 | task-11：M0.2 扩展 v111 构建与测试入口（L0 构建 owner） |
| 执行者 | m0-contract |
| 日期 | 2026-12-18 |
| 状态 | 完成（WSL 独立 BUILD 最终复跑全绿）；**待 lead 复核；未提交、未推送** |
| 依据 | task-11 任务说明；lead 审核冻结记录 [v111-m0-contract-review.md](v111-m0-contract-review.md)；lead 裁定 A（严格空套件）；v111-verification-plan §1.4（负例通过条件）；tests/v111/independent/scripts/m0v_common.py `classify_negative` |
| 写区 | `Makefile`、`scripts/**`、`tests/v111/harness/**`、`tests/v111/README.md`、`.gitignore`、`audit/implementation/v111-m0-build-report.md` |
| 未改动 | m0-contract 未改公共头（任务期间 lead/L0 显式契约变更 **L0-01** 修改 `include/lvmps/kernel/git.h`，已登记 review；本报告按新签名复跑）；旧 `src/`、`tests/`、`examples/`；`external/`；D13/提案正文；未 commit/push/reset/checkout |

## 0 结论摘要

1. `V111_SRC` 改为**仅自动发现** `src/v111/**/*.c`（`find src/v111 -type f -name '*.c'`，排序）；不含 legacy `src/`；新增源码免改 Makefile 即进入库与构建。
2. 新增 v111 测试自动发现与公共目标：`v111-unit`、`v111-negative`、`v111-adversarial`、`v111-test`（= `v111-check` + 三套件）；运行器 `scripts/run-v111-tests.py`；夹具 `tests/v111/fixtures/*.c` 自动编为 `.so`。
3. 按 lead 裁定 **A（严格）**：单套件目标空套件返回 2；`v111-test` 任一 suite 为空返回 2，不 SKIP、不计通过；超时/信号/启动失败/错退出码/错原因/缺结果行一律 FAIL。
4. 负例协议与 T5 §1.4 / m0-verifier `classify_negative` 对齐并落 `tests/v111/README.md`：首行 `LVMPS-NEG:` 指令 + stdout 恰好一行 `LVMPS-NEG-RESULT` + 精确退出码 + 具名原因 + `side_effect=0`；运行器强制“正常退出/非信号/非超时”。
5. `tests/v111/harness` 扩到 14 项构建检查 + 运行器自检（25 场景）；修复新/旧对象 basename 合法重名（arena.o/boot.o/handle.o）导致的误报，改用 `LEGACY_SRC` 精确对象列表 + 编译日志无 `src/v111`。
6. `.gitignore` 增 `__pycache__/`、`*.py[cod]`、`.pytest_cache/` 等；`check-ascii` 纳入 `.py`；`check-doc` 纳入 `tests/v111/README.md` 与本报告；`scripts/README.md` 更新。
7. 沙箱副本（隔离于三路 WIP）中 task-11 全部入口已实跑通过（`v111-check`/`v111-harness`/`v111-unit`/`v111-negative`/`v111-adversarial`/`v111-test`、自动发现新源码/新测试、fixtures、空套件严格语义）。
8. **真实仓库最终复跑（2026-12-18 15:39，HEAD `e1f1a39`，独立 BUILD `/var/tmp/lv-mps-m0.2-evidence`）全绿**：`check-ascii` 0（45 files）、`check-doc` 0、`v111-check` 0（80 checks + 19 headers）、`v111-build` 0（13 源文件）、`v111-unit` 0（**17/17**）、`v111-negative` 0（**17/17**）、`v111-adversarial` 0（**9/9**）、`v111-test` 0（**43/43**）、`v111-harness` 0（**14/14**）、`lock-check` 0、`lock-test` 0。日志 `/var/tmp/lv-mps-m0.2-final.log`。
9. m0-contract 未修改公共头/旧树/external/D13；期间 lead/L0 执行显式契约变更 **L0-01**（`include/lvmps/kernel/git.h` 的 `lvmps_git_read_file` 输出参数改为 `lv_bytes_out *`，已登记于 review 并通知 lane/verifier），本报告构建/测试按新签名复跑通过；未提交。

## 1 构建变更（`Makefile`）

### 1.1 源码自动发现

```make
V111_SRC := $(sort $(shell find src/v111 -type f -name '*.c' 2>/dev/null))
V111_OBJ := $(patsubst src/v111/%.c,$(V111_BUILD)/obj/%.o,$(V111_SRC))
V111_LIB := $(V111_BUILD)/liblvmps_v111.a
```

- 仅 `src/v111/**`；旧 `src/` 永不被匹配。`V111_HEADERS` 仍为 `include/lvmps/**/*.h`；对象规则用 `-Iinclude -Isrc/v111`（内部头位于 `src/v111/internal/`，由 `-Isrc/v111` 解析，`-MMD -MP` 跟踪）。
- 保留 `_print-v111-src`（独立探针/verifier 的 T2 使用）；新增 `_print-legacy-src` 供 harness 精确比对 legacy 对象。
- 自动发现是 fail-closed：任一 `src/v111/**/*.c` 编译失败会使整个 v111 构建失败（不静默跳过）；新增文件在下一次 `make` 即生效。

### 1.2 测试/夹具发现与编译

- `V111_UNIT_SRC := $(sort $(wildcard tests/v111/unit/*.c))`；negative、adversarial 同理；每个 `.c` 一个可执行，产物在 `$(V111_BUILD)/tests/<suite>/<stem>`。
- 夹具：`V111_FIXTURE_SRC := $(sort $(wildcard tests/v111/fixtures/*.c))` → `$(V111_BUILD)/tests/fixtures/<stem>.so`；夹具专用 `V111_FIXTURE_CFLAGS = $(filter-out -Wmissing-prototypes,$(V111_CFLAGS)) -Wno-unused-function -fPIC`（插件入口符号原型由 loader 契约给定、共享 fixture 头含未使用静态辅助；其余 `-Werror` 保留）。
- 测试编译：`-Iinclude -Isrc/v111 -Itests/v111`；`V111_TEST_DEFS` 注入 `LVMPS_V111_FIXTURE_DIR`、`LVMPS_V111_BUILD_DIR` 绝对路径宏；链接 `$(V111_LIB) -ldl -lm`。运行环境另设同名环境变量与 `LVMPS_V111_ROOT`。
- 测试二进制依赖 `$(V111_LIB)`、公共头与全部夹具 `.so`；任一夹具编译失败会使测试目标失败（不静默跳过）。

### 1.3 公共目标与内部目标

| 公共目标 | 内部目标 | 行为 |
|---|---|---|
| `v111-unit` | `_v111_unit` | 编译并运行 `tests/v111/unit/*.c`；exit 0=pass；空套件 2 |
| `v111-negative` | `_v111_negative` | 编译并运行 `tests/v111/negative/*.c`；按 LVMPS-NEG 协议判定；空套件 2 |
| `v111-adversarial` | `_v111_adversarial` | 编译并运行 `tests/v111/adversarial/*.c`；exit 0=pass；空套件 2 |
| `v111-test` | `_v111_test` | `v111-check` + 三套件 + 夹具；任一 suite 空 → 2；全部通过 → 0 |
| `v111-check` / `v111-build` / `v111` / `v111-harness` | 原样保留 | 契约/头/库/构建 harness |
| `clean` / `lock-*` / `check-*` / legacy `all|lib-only|test|unit|negative|adversarial|demo` | 保留 | 原语义 |

所有新目标经 `scripts/build-lock.sh run` 取锁；裸产物/内部目标仍被拒绝；`v111-test` 在一次持锁内完成 build+run（避免套件间锁竞争/交错输出）。`V111_TEST_TIMEOUT`（默认 60s）可覆盖单测超时。

## 2 运行器与负例协议

### 2.1 `scripts/run-v111-tests.py`

- 参数：`--suite unit|negative|adversarial|all --build <V111_BUILD> [--root <dir>] [--timeout N]`（`--root` 供 runner 自检；默认仓库根）。
- 发现：`<root>/tests/v111/<suite>/*.c`（排序）；二进制 `<build>/tests/<suite>/<stem>`；`cwd=root`。
- 正例/对抗：正常退出且 `returncode == 0` → PASS；非零/信号/超时/启动失败 → FAIL。
- 负例：解析首行指令；运行后要求正常退出（`rc >= 0`）、实际 `rc == 声明 exit`、stdout 恰好一行合法 `LVMPS-NEG-RESULT`、结果行 `exit`/`reason`/`side_effect` 与声明一致；否则 FAIL。
- 退出码：**0** 全部通过；**1** 至少一个测试失败；**2** 配置错误（空套件/用法/目录）。空套件在任何模式下都不是通过。
- 不读取旧 `tests/negative/expected.json`、不调用 `scripts/run-tests.py`、不读取实现内部状态表。

### 2.2 负例约定（`tests/v111/README.md` §3）

必需条件（与 T5 §1.4 及 m0-verifier `classify_negative` 一致）：

1. 正常启动、正常退出（超时/信号/启动失败不算拒绝）；
2. 退出码等于声明精确拒绝码（1..125；0 不算拒绝）；
3. stdout 含声明具名原因（错误名或 `lv_reason` 名）；
4. 零副作用（测试断言 + 声明 `side_effect=0`；独立验证另行核对真实零效果）；
5. 前后状态已核对（测试内部断言）。

文件首行（第一个非空行）：

```c
/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
```

正确拒绝时 stdout 恰好一行：

```text
LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0
```

并以声明 exit 退出。`reason` 允许 D13 附录 B 错误名与 `lv_reason` 名；`side_effect` 只能为 0；不允许未知/重复键。运行器强制协议；具体 API 错误码与真实零效果由测试断言 + 独立验证核对。

### 2.3 运行器自检（`tests/v111/harness/runner-selftest.py`）

在临时 root/build 中构造最小 C 用例，验证 25 个场景：正例 pass/fail、信号；负例正确拒绝、另一合法 exit/reason、错误退出码、信号、超时、错误 reason、缺结果行、多结果行、`side_effect=1`（指令/结果）、缺指令、exit=0 指令、非法 reason token、缺二进制；空套件（unit/negative）、`suite=all` 全通过/缺 negative、混合 pass/fail。结果：**25/25 PASS**；由 `make v111-harness` 调用。仅验证运行器协议，不声称机制通过。

## 3 Harness / 文档 / ignore

- `tests/v111/harness/run-build-checks.sh`：14 项检查（自动发现一致；独立 BUILD 的 v111-build；对象列表；无 legacy 对象；v111-check；legacy lib-only 精确 `LEGACY_SRC` 对象且编译日志无 `src/v111`；自定义 clean 精确；clean 拒绝仓库根/仓库内非 build；裸产物/内部目标拒绝；4 个 v111 测试目标存在；v111 Makefile 行无 legacy runner/oracle 引用；runner 自检）。
  - **修复**：新/旧树存在合法同名对象（`arena.o`、`boot.o`、`handle.o`），旧实现按 basename 比对会误报“legacy 含 v111 对象”；现以 `_print-legacy-src` 的精确对象列表 + 编译日志 `grep -c 'src/v111/'` 判定。
- `tests/v111/harness/README.md`、`tests/v111/README.md`、`scripts/README.md` 更新。
- `tests/v111/harness/check-headers.sh` 未变（仍只查公共头；M0 契约冻结）。
- `.gitignore` 增加 `__pycache__/`、`*.py[cod]`、`*.pyo`、`.pytest_cache/`、`.mypy_cache/`、`.ruff_cache/`、`.coverage`、`core`、`core.*`、`vgcore.*`（`.tmp/` 已有）。
- `scripts/check-ascii.sh` 纳入 `scripts/*.py`、`tests/v111/harness/*.py`；`scripts/check-doc.sh` 必需项加入 `tests/v111/README.md` 与本报告。
- 公共头 `include/lvmps/**` 未改；旧树/external/D13 未改。

## 4 验证记录（WSL，独立 BUILD）

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；HEAD `e1f1a39`（工作树未提交，含三路 WIP 文件）。

### 4.1 沙箱验证（隔离于三路 WIP；验证 task-11 全部入口）

将当前 `Makefile`/`scripts`/`include`/`tests/v111/harness`/`tests/v111/README.md` 与 legacy `src/` + 仅 `src/v111/abi/contract.c` 复制到 `/var/tmp/lv-mps-m0.2-sandbox`，加入最小真实测试（unit×2、negative×1、adversarial×1、fixture×1），实跑（日志 `/var/tmp/lv-mps-m0.2-sandbox.log`）：

| 命令（沙箱内，BUILD=/var/tmp/lv-mps-m0.2-sandbox-build） | 退出码 | 结果 |
|---|---:|---|
| `make v111-check` | 0 | 80 contract checks + 19 headers |
| `make v111-harness` | 0 | 14 build-system checks（含 runner selftest 25） |
| `make v111-unit` | 0 | PASS unit/smoke_contract、unit/smoke_fixture（fixture .so 检查） |
| `make v111-negative` | 0 | PASS negative/neg_smoke exit=1 reason=E_TYPE_MISMATCH side_effect=0 |
| `make v111-adversarial` | 0 | PASS adversarial/adv_smoke |
| `make v111-test` | 0 | `v111-check` + unit(2) + negative(1) + adversarial(1) 全过 |
| 新增 `src/v111/abi/smoke_extra.c` 后 `make v111-build` | 0 | 未改 Makefile，归档自动含 `smoke_extra.o`（AUTODISCOVER_SRC=OK） |
| 新增 `tests/v111/unit/smoke_extra.c` 后 `make v111-unit` | 0 | 自动发现并运行 `unit/smoke_extra`（AUTODISCOVER_TEST=OK） |

沙箱证明构建/测试入口、自动发现、夹具、严格空套件与负例协议按设计工作；不是机制/M0 证据。

### 4.2 真实仓库最终结果（2026-12-18 15:39 +08:00）

环境：Linux 6.18.33.2-microsoft-standard-WSL2；GCC 11.4.0；GNU Make 4.3；Python 3.10.12；git 2.34.1；HEAD `e1f1a39`（工作树未提交）。计数：unit=17、negative=17、adversarial=9、fixtures=21、src/v111 `*.c`=13。独立 BUILD：`/var/tmp/lv-mps-m0.2-evidence`；完整日志：`/var/tmp/lv-mps-m0.2-final.log`（`FAILED=0`）。

| 命令 | 退出码 | 结果 |
|---|---:|---|
| `make check-ascii` | 0 | 45 files OK（Makefile、scripts/*.sh|*.py、公共头、src/v111 *.c、harness） |
| `make check-doc` | 0 | 当前 v1.11 文档布局/版本/提案登记/无待审块/无旧路径 + 新必需项（tests/v111/README.md、本报告）均 OK（报告落盘后复跑通过；日志 `/var/tmp/lv-mps-m0.2-checkdoc.log`） |
| `make BUILD=... v111-check` | 0 | `[contract-check] PASS: 80 checks`；`[headers] PASS: 19 public headers` |
| `make BUILD=... v111-build` | 0 | 自动发现 13 个 `src/v111/**/*.c` 全部编译归档；归档对象 = 发现列表（无 legacy） |
| `make BUILD=... v111-unit` | 0 | **17/17 PASS**（boot_stage0、cell_core、channel、fault_log、fp_arena、fp_clock、fp_handle、gate_admit、gate_concurrency、gate_finish、git_readonly、image_rules、judge_decide、loader_basic/cleanup/failure/nolock） |
| `make BUILD=... v111-negative` | 0 | **17/17 PASS**：按 LVMPS-NEG 协议精确退出码/具名原因/side_effect=0；覆盖 E_OUT_OF_SCOPE、E_ARENA_FULL、E_LEASE_EXPIRED、E_POOL_FULL、E_STALE_HANDLE、E_INTERNAL、E_NOT_READY、CHECKER_UNAVAILABLE 等 |
| `make BUILD=... v111-adversarial` | 0 | **9/9 PASS**（fp 4 + gate 1 + cell 1 + fault 1 + boot 1 + loader 1） |
| `make BUILD=... v111-test` | 0 | `v111-check`（80 + 19） + unit 17 + negative 17 + adversarial 9 = **43/43**；summary `unit:17/17,negative:17/17,adversarial:9/9 total=43 passed=43 failed=0` |
| `make BUILD=... v111-harness` | 0 | **14/14 PASS**：自动发现 13 files、v111-build、对象列表、无 legacy 对象、v111-check、legacy lib-only 精确 27 objects 且无 v111 编译、自定义 clean、clean 拒绝根/非 build、裸产物/内部目标拒绝、4 个测试目标存在、v111 行无 legacy runner/oracle、runner self-test 25 场景 |
| `make lock-check` | 0 | `[lock] free` |
| `make lock-test` | 0 | 互斥/owner-pid/status/check PASS；`make lib-only` 等待 2785ms；`make clean` 等待 2142ms |

**16:02 复跑**：同一 BUILD 再跑 `v111-test` 仍为 **43/43**（`unit:17/17,negative:17/17,adversarial:9/9`；日志 `/var/tmp/lv-mps-m0.2-recheck.log`），三路实现/测试在该快照后未再改动。

### 4.3 中间 WIP 快照与排障记录（说明入口能真实暴露问题）

三路实现并行期间，入口按设计**实际失败**并暴露了 WIP 问题，随后由各 lane 修复（m0-contract 未改其源码/测试）：

- m0-fp 对抗 4 项曾报 counterexample（arena rewind、channel 并发、handle 容量/ABA、judge fail-closed）→ m0-fp 修正实现/测试断言后 7/7，最终 9/9（含 gate/boot/loader 对抗）。
- m0-gate unit 3 项（gate_admit/gate_concurrency/gate_finish）曾失败 → m0-gate 修复后全过；gate negative 4 项与 cell/fault negative 2 项按协议通过。
- m0-boot fixtures 曾因共享头未使用静态函数与 loader_bad_api 重复定义入口失败；调整夹具编译口径（仅 fixtures 关闭 `-Wmissing-prototypes`/`-Wunused-function`）并由 m0-boot 修复重复定义后 21 个 fixtures 全编译通过。
- m0-boot `git_readonly` 曾因 `t_write_file` 不建父目录失败；修复后通过。
- **L0-01**：lead/L0 在任务期间显式修改 `include/lvmps/kernel/git.h`，将 `lvmps_git_read_file` 输出参数改为 `lv_bytes_out *`（lead 确认并登记于 review；非 m0-contract 修改）。`git_readonly`/`git_path_escape` 先后出现旧签名编译失败，m0-boot 对齐后通过；本报告最终复跑基于 L0-01 后签名。
- 一次 `v111-test` 运行在 `git_readonly` 上失败、一次在编译阶段被工具 120s 上限中断（并行持锁/编译）；最终独立 BUILD 全量复跑为 §4.2 的全绿结果。

**证据边界**：以上是**实现侧测试/构建入口**证据，不构成 M0 出口、G1 或 MPS 通过证据；M0 出口尚需 m0-verifier 的独立验证与 lead 复核。旧 `make test` 309 项是 v1.2 历史回归，不计入 v1.11。

## 5 与 m0-verifier / lead 对齐

- lead 裁定 **A（严格）**：已按此实现；`v111-test` 任一 suite 空返回 2，不标 SKIP、不计通过；单套件目标空套件返回 2。M0 出口要求三类测试均非空且通过。
- 与 T5 §1.4 / `classify_negative` 对齐：正常启动/不崩溃/不超时、约定退出码、具名原因、零副作用、前后状态；运行器强制前四项的协议侧（含 signal/timeout 拒绝），零副作用真实性与前后状态由测试断言与独立验证另行核对。
- 已通知 m0-verifier：新目标名称/语义、V111_SRC 自动发现（`find`，非 wildcard；其 T1/T2/T3 探针仍适用）、basename 合法重名导致旧“legacy 含 v111 对象”判据需调整、fixtures 约定、严格空套件；`entrypoints.conf` 由其维护，建议待三类测试非空且稳定后将 `v111-unit`/`v111-negative`/`v111-adversarial`/`v111-test` 加入 build 入口矩阵（完成后应成功）。
- 已通知 m0-fp/m0-gate/m0-boot 负例/夹具/测试约定与当前失败项；未修改其源码/测试/写区。最终真实仓库三类测试非空且通过（17/17、17/17、9/9），`v111-test` 43/43；m0-verifier 可据此把新目标加入 `entrypoints.conf` 并扩展 P06/P07/P08 探针（若其余测试仍在变化，以最新复跑为准）。
- L0-01：lead 确认 `git.h` 变更为 lead/L0 显式契约变更，已登记 review 并通知 m0-boot/m0-verifier；本任务未修改该头。
- m0-verifier 已确认无约定冲突：其 P07 已适配 `find src/v111` 自动发现与 `_print-v111-src`，并新增 T8 校验 4 个 v111 测试目标经 `$(LOCK_SH) run` 持锁；`entrypoints.conf` 已加入 `v111-unit/negative/adversarial/test`（build 类，当前 complete=no，held-phase 检查）；P06 29/29、P07 8/8、P08 5/5、P09 5/5；P12–P15 真实 ABI 探针通过；Stage-0 boot A0 独立验证（P16）待 m0-boot 后补，M0 证据目前只覆盖 loader 不覆盖 Stage-0 启动/回滚。P06 可将 4 目标改为 complete=yes（当前快照全绿）由 m0-verifier/lead 决定。

## 6 未完成项与风险

1. **实现侧已全绿，但 M0 出口未完成**：最终 `v111-test` 43/43（unit 17、negative 17、adversarial 9）、`v111-harness` 14/14、`check-ascii`/`check-doc` 均通过；但 M0 出口/G1/MPS 仍需 m0-verifier 独立验证与 lead 复核，本报告不宣称通过。三路实现测试仍在各自写区推进（task-14 在任务板上尚未标 completed），后续若再增测试应以新一次复跑为准。
2. **负例/对抗覆盖范围**：当前 negative 17 项、adversarial 9 项均非空且通过（覆盖 fp/gate/cell/fault/boot/loader）；后续覆盖扩展由实现 lane/lead 安排；严格空套件语义保留（任一 suite 空则 `v111-test` 返回 2）。
3. **并发写入竞态**：`v111-unit` 运行期间若 lane 新增测试文件，Make 源列表与 runner 发现可能不一致，表现为 `binary missing`；属并发写测试的暂态，WIP 收敛后重跑即消失。
4. **fixtures 编译放宽**：仅对 `tests/v111/fixtures/*.c` 关闭 `-Wmissing-prototypes` 与 `-Wunused-function`（插件入口原型由 loader 契约给出；共享夹具头含未使用静态辅助）；其余 `-Werror` 保留。如 lead 要求 fixtures 也全严格，可改为要求 fixture 自声明原型/消除未使用函数后移除放宽。
5. **自动发现 fail-closed**：任何 `src/v111/**/*.c`/夹具编译失败都会使相关目标失败（不静默跳过）；这是预期。
6. **未更新 entrypoints.conf**：属 m0-verifier 写区；需其将新目标纳入 P06 矩阵。
7. **未提交**：按规则无 commit/push；`check-doc` 已在本报告落盘后复跑通过（§4.2）。m0-contract 未改公共头；任务期间 lead/L0 的显式契约变更 L0-01（`git.h` 输出指针化）已登记于 review，本报告按新签名复跑。
8. **旧树/legacy**：`make test` 309 项仍为 v1.2 历史回归，不计入 v1.11；本轮未重跑 309 项（task-11 未改 legacy 规则/源码；harness 每次验证 legacy `lib-only` 编译 27 个对象且不混 v111）。
9. **杂项**：仓库根空文件 `9`（0 字节，mtime 14:43:51，untracked）在 task-11 期间再次出现，16:0x 已再次清理（截至 16:02 不存在）；非本任务/本代理产物（m0-verifier 亦确认非其探针命令；本代理脚本仅 `exec 9>"$LOCK_FILE"` 操作 `.buildlock/lock`、无裸数字重定向；已检索 `scripts/` 未见其他 `> 9` 重定向），建议 lead 排查其他 lane 的 shell 重定向并统一 `TMPDIR=/var/tmp`。`docs/README.md`、`docs/proposals/{README,register}.md` 的既有修改亦非本代理所为。

## 7 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make check-ascii
make check-doc
make BUILD=/var/tmp/lv-mps-m0.2 v111-check
make BUILD=/var/tmp/lv-mps-m0.2 v111-build
make BUILD=/var/tmp/lv-mps-m0.2 v111-unit
make BUILD=/var/tmp/lv-mps-m0.2 v111-negative
make BUILD=/var/tmp/lv-mps-m0.2 v111-adversarial
make BUILD=/var/tmp/lv-mps-m0.2 v111-test
make BUILD=/var/tmp/lv-mps-m0.2 v111-harness
python3 tests/v111/harness/runner-selftest.py
make lock-test
```

## 8 本次变更文件

- `Makefile`：V111_SRC 自动发现；v111 测试/夹具发现与规则；`_v111_unit/_v111_negative/_v111_adversarial/_v111_test`；公共 `v111-unit/v111-negative/v111-adversarial/v111-test`；`_print-legacy-src`；help/注释。
- `scripts/run-v111-tests.py`（新增）、`scripts/README.md`、`scripts/check-ascii.sh`、`scripts/check-doc.sh`。
- `tests/v111/harness/runner-selftest.py`（新增）、`tests/v111/harness/run-build-checks.sh`、`tests/v111/harness/README.md`。
- `tests/v111/README.md`（新增）。
- `.gitignore`。
- `audit/implementation/v111-m0-build-report.md`（本文件）。
- 临时沙箱脚本/日志：`.tmp/`（gitignored，不交付）；证据日志在 `/var/tmp/lv-mps-m0.2-*`。

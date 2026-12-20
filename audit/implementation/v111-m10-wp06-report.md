# lv-MPS M10.WP06 gate-origin 全字段故障 observer 实现报告（C1）

| 项 | 内容 |
|---|---|
| 任务 / owner | task-87 / m10-wp06-fault（M10.WP06，MPS-52 主；50/44/49/16 联动） |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | 实现与实现侧测试完成；**未提交、未推送**；不宣称 MPS-52 整项或任何 G 门通过（独立验证由 verifier 执行） |
| 唯一写区 | `src/v111/kernel/cell/gate.c`、`src/v111/kernel/fault/**`、`src/v111/internal/fault/**`、`src/v111/internal/cell/**`、`tests/v111/unit/m10_gate_fault_*` / `m10_observer_*`、`tests/v111/negative/neg_m10_gate_fault_*` / `neg_m10_observer_*`、`tests/v111/adversarial/adv_m10_gate_fault_*`、本报告 |
| 未改 | 公共头 `include/lvmps/**`、Makefile、scripts、harness、旧树、`external/`、D13/提案、既有测试文件；未 `git commit/push`；未动其他 lane 的未提交改动 |
| 实现基线 | 当前工作区（HEAD `4963737` + 其他 lane 未提交改动）；本任务开始时 gate.c 已含 task-73/m8-hotpath 的无锁重构（1445 行），本任务在其上增量修改到 1771 行 |

## 1 结论摘要

1. **C1 全字段 observer 已落地**：gate 在两类失败路径——admission 拒绝（phase BLOCKED）与 UNKNOWN 结算（phase UNKNOWN）——先完成 containment（拒绝：无 ticket/无预留/target 不调用；UNKNOWN：释放预留、结算完成、责任保留），再在 gate 锁外、同步、以栈上有界 `lv_fault_fact` 调用 `lv_gate_config.fault_observer->observe`。成功 admit/invoke/finish 热路径不读 observer、不新增分配/锁/取钟。
2. **一事件一事实**：observer 返回 `LV_OK` 时 gate 只交付全字段事实，**不**写 M0 最小日志；`fault_full_emits++`。observer 为 NULL 或返回非 `LV_OK` 时 gate 写 M0 最小记录并置 `LV_FAULT_FLAG_MINIMAL_PROJECTION`（bit3）、`out_diag.flags |= LV_DIAG_FLAG_FALLBACK_USED`、`fault_minimal_fallbacks++`；非 NULL observer 返回非 OK 时另计 `fault_observer_failures++`。最小写入也失败（日志满）时 `LV_DIAG_FLAG_FAULT_UNRECORDED`、`fault_emit_failures++`、`fault_minimal_emit_failures++`；原错误码/reason/拒绝语义不变。
3. **observer 不可删除/不可抑制**：`lv_gate_config.fault_observer` 在 `lvmps_gate_create` 一次校验并**复制**进 gate（不是 hook kind，无 setter/remove API）；非法 `api_version`/`struct_size`/`observe==NULL` 在 create 返回 `LV_E_INTERNAL` 且零 arena 分配；用户 hook/插件不能删除、替换或抑制；observer 的 `lv_diag` 与 fact 写入不影响 gate 的判决/诊断。
4. **host/M6a 适配器**：新增内部（非公共 ABI）`internal/fault/gate_fault_bridge.h` + `kernel/fault/gate_fault_bridge.c`：`lvmps_gate_fault_bridge_open/init` 打开/借用 `lvmps_faults_ops_v1`，为 gate-origin 预留事实槽（及 2×审计槽），初始化 observer；`lvmps_gate_fault_bridge_inject` 注入 `lv_gate_config.fault_observer`；`observe` 转发到内置 `emit`（走预留容量）或外部 ops->emit（不预留）；emit 失败原样返回给 gate → 显式最小回退。
5. **容量预留**：fault_service 增加内部 `lvmps_faults_internal_reserve_gate` / `lvmps_faults_internal_emit_gate`：预留事实/审计槽仅 gate-origin emit 可用；普通 `emit`/`append_audit` 只能用剩余容量，满时 `E_ARENA_FULL/FAULT_LOG_FULL/fault.capacity`；预留只允许在服务尚未追加任何事实/审计时配置，晚配置 `E_NOT_READY/fault.not_ready`，超容量 `E_ARENA_FULL/CAPACITY/fault.capacity`，非内置 ops 带预留 `E_INTERNAL/fault.args`。
6. **测试**：新增 3 个 unit、2 个 negative、2 个 adversarial，共 **664 checks 通过 + 2 个负例正常拒绝（exit=1、具名 reason、side_effect=0）**；关键既有 gate/fault 回归子集 15 项全部通过（见 §5）。

## 2 实现改动

### 2.1 `src/v111/kernel/cell/gate.c`（+ 内部宏 `gate_internal.h`）

- `struct lv_gate`：新增 `lv_fault_observer fault_observer`（create 时按值复制）与 `has_fault_observer`；新增 4 个原子计数 `fault_full_emits`/`fault_minimal_fallbacks`/`fault_observer_failures`/`fault_minimal_emit_failures`。
- `lvmps_gate_create`：入口清零 `*out`；非 NULL observer 必须 `api_version==LVMPS_FAULT_OBSERVER_API_VERSION`、`struct_size==sizeof(lv_fault_observer)`、`observe!=NULL`，否则 `LV_E_INTERNAL`（在任何 arena 分配前）；合法则复制；NULL 合法（显式最小回退）。
- 新增 stack-only 辅助：`gate_fault_context`（决定 hook 指针 + 256B 证据缓冲）、`gate_capture_hook`、`gate_copy_evidence`（kind 闭集/len≤256/非空 data/reserved=0/digest=FNV）、`gate_failure_now`（仅失败路径取钟一次，失败则退回 gate boot generation）、`gate_fault_category`、`gate_build_reject_fact`、`gate_build_unknown_fact`。
- `gate_run_hooks`：在 hook 导致拒绝的每个出口（evaluate 返回非 OK、dec.status≠OK、非法 verdict、PROBLEM、UNDECIDABLE）捕获决定 hook 的 id_hash/version/path_class/API 与证据；strict-hot 提前拒绝/缺 hook 等无决定 hook 的路径保持零身份/空证据。
- `gate_reject`：先计数 `rejected`；有合法 subject 时，有 observer 则构建全字段 BLOCKED 事实并同步调用（锁外、containment 已固定）；成功 `fault_full_emits++` 且不写最小日志；否则写最小回退记录（flags 加 `LV_FAULT_FLAG_MINIMAL_PROJECTION`，含 hook 证据/Hook 无关则为空），按结果更新 diag flags 与计数器；最后 `lvmps_mk_diag_set` 使用原 `err`/`safe_reason`/`where`。
- `lvmps_gate_finish`：UNKNOWN 结算路径在抢占者释放 Cell 预留、更新计数、置票 SETTLED 并跳出循环之后（锁外）处理：有 observer 则构建全字段 UNKNOWN 事实并调用；成功不写最小记录；否则置 `MINIMAL_PROJECTION` 写最小记录并按结果置 flags/计数；`finish` 始终返回 `LV_OK`（结算完成），同一 ticket 同 report 幂等重复不重复调用 observer，conflict 不调用。
- `lvmps_gate_stats`：补齐 4 个追加计数。
- `gate_fault_category`（BLOCKED 时的类别选择）：决定 hook 为 CHECK→`CHECK_REJECT`、AUTH→`AUTH_DENY`、DISPOSAL→`DISPOSAL_PLUGIN_FAILED`；无决定 hook 时 `MODE_VIOLATION→MODE_VIOLATION`，`AUTH_DENIED/AUTH_MISSING/AUTH_UNAVAILABLE→AUTH_DENY`，`CHECKER_FAILED/CHECKER_UNAVAILABLE/UNDECIDABLE/TYPE_MISMATCH→CHECK_REJECT`，`DISPOSAL_UNAVAILABLE/DISPOSAL_FAILED→DISPOSAL_PLUGIN_FAILED`，其余→`CONSTRAINT`。UNKNOWN 固定 `EFFECT_UNKNOWN`。
- `internal/cell/gate_internal.h`：新增 `LVMPS_GATE_COMPONENT_ID "lvmps.kernel.gate"`、`LVMPS_GATE_COMPONENT_VERSION 1u`（用于 full fact 的 component_id_hash/version）。

### 2.2 `src/v111/kernel/fault/fault_service.c`

- 仅内部行为扩展，不改 `lvmps_faults_ops` 公共表/结构与 `fault.h`：`struct lv_faults` 增 `gate_reserved_facts`/`gate_reserved_audits`；`fs_fact_limit`/`fs_audit_limit` 对普通调用使用 `max - reserved`、对内部 gate emit 使用全量。
- `fs_append_audit_locked`/`fs_attempt_report_locked`/`emit_locked` 增内部 `use_reserved` 参数并逐层传递；`op_emit`/`op_append_audit`/`flush_reports`/`ingest_minimal` 等普通入口固定 0；内部 `lvmps_faults_internal_emit_gate` 固定 1。
- 新增 `lvmps_faults_internal_reserve_gate(faults, reserved_facts, reserved_audits, diag)`：在服务未追加任何事实/审计前设置预留；`reserved_facts > max_facts` 或 `reserved_audits > max_audits` → `E_ARENA_FULL/CAPACITY/fault.capacity`；`reserved_facts>0 && reserved_audits<reserved_facts` → `E_INTERNAL/INTERNAL/fault.args`；已有记录后配置 → `E_NOT_READY/NOT_READY/fault.not_ready`；成功清零 diag。
- 新增内部 `lvmps_faults_internal_emit_gate`：与 `ops.emit` 相同的校验/赋值/审计/本地报告/失败关闭语义，仅容量上限含预留槽。
- 预留计数未新增公共 stats 字段（公共头冻结）；普通 emit 撞到普通容量上限时原 `emit_rejected_full` 仍递增。

### 2.3 `src/v111/internal/fault/*` + `src/v111/kernel/fault/gate_fault_bridge.c`（host/M6a 适配器）

- `internal/fault/fault_internal.h`：仅内部声明 `lvmps_faults_ops_v1`、`lvmps_faults_internal_reserve_gate`、`lvmps_faults_internal_emit_gate`（不属于公共 ABI）。
- `internal/fault/gate_fault_bridge.h`：`lvmps_gate_fault_bridge`（内嵌 `lv_fault_observer`、ops/faults、预留计数、原子 `observe_calls`/`observe_failures`），`lvmps_gate_fault_bridge_open`（打开服务+预留+初始化 observer）、`lvmps_gate_fault_bridge_init`（借用已打开服务）、内联 `lvmps_gate_fault_bridge_inject(cfg, bridge)`（仅写 `cfg->fault_observer`）。
- `gate_fault_bridge.c`：`bridge_observe` 校验上下文后 `observe_calls++`；内置 ops 走 `lvmps_faults_internal_emit_gate`（预留容量），外部 ops 仅在预留为 0 时走 `ops->emit`；非 OK 返回原样传播且 `observe_failures++`；不修改/删除/抑制事实。`open` 失败时关闭已打开服务并清零 bridge；所有失败路径桥归零。
- 启动注入序列（host 侧，或测试夹具）：`ops->open`/`lvmps_gate_fault_bridge_open` → `lvmps_gate_fault_bridge_inject(&gate_cfg, &bridge)` → `lvmps_gate_create(&gate_cfg, &gate)`；bridge 与 faults 服务须存活至 gate 关闭。当前仓库没有负责创建 gate 的独立 host `.c`（gate 均由各测试/夹具直接创建）；本任务在写区内的 `kernel/fault/gate_fault_bridge.c` 提供可链接的真实适配器（Makefile 自动发现 `src/v111/**.c` 已编入 lib），未改 host 文件。与真实用户 `.so` 处置插件的联调仍属 WP-16。

### 2.4 公共头/ABI 边界

- 未改任何 `include/lvmps/**`；C1 头（`fault.h` observer/flag、`gate.h` fault_observer/4 统计）按冻结原样使用。未新增 `lv_err`/`lv_reason`/detail token。
- 无 observer setter/remove/disable/suppress API；无 fault delete/clear API；`lv_fault_log` M0 五函数与 v1 记录布局未改；`lvmps_fault_fact` v2 未改；只把 gate 写入的 M0 最小记录显式标 `MINIMAL_PROJECTION`。

## 3 契约口径与实现裁定（供 lead/verifier 审查）

1. **类别映射受 `default_action` 冻结口径约束**：冻结头 `fault.h` 规定 gate-origin BLOCKED fact 的 `default_action/actual_action` 为 BLOCK，且 M6a `emit` 校验 `default_action == 内核表(category,mode,phase)`；内核表对 BLOCKED 的 `CHECKER_UNAVAILABLE`/`AUTH_UNAVAILABLE`/`STORAGE_DEGRADED` 给 FAIL_CLOSED，`LIFECYCLE` 给 TERMINATE，`HANDOVER` 给 PENDING。为使所有 gate 拒绝都能全字段成功 emit（不因类别选择被服务拒掉而退化），gate 只选表默认 BLOCK 的类别；不可用类原因用相位前的 `CHECK_REJECT`/`AUTH_DENY` 表达，精确 cause 保留在 `reason`（如 CHECKER_UNAVAILABLE/AUTH_MISSING/DISPOSAL_UNAVAILABLE）与 `detail`/`location` token 中。此为对两处冻结文字的折中，已写入 gate.c 注释；若 verifier 要求类别必须是 CHECKER_UNAVAILABLE/AUTH_UNAVAILABLE 等，则与该 fact 的 default_action=BLOCK 及 emit 表校验冲突，需 lead 裁定。
2. **NULL observer 的计数**：NULL = 显式最小回退：`fault_minimal_fallbacks++`、`out_diag` 置 `FALLBACK_USED`（`gate.h` “Observer failure/unavailability”），但 `fault_observer_failures` 仅对非 NULL observer 返回非 OK 递增（按 `gate.h` 字段注释 “observer returned non-LV_OK”）。最小记录写入失败时 `fault_minimal_fallbacks` 不递增（字段注释为 “minimal records written”），而 `fault_emit_failures`/`fault_minimal_emit_failures` 递增。
3. **component 身份**：`lv_gate_config` 无 component id/version 字段，gate 使用固定 `LVMPS_GATE_COMPONENT_ID="lvmps.kernel.gate"`（与既有 diag component 一致）与 `LVMPS_GATE_COMPONENT_VERSION=1`；`component_id_hash=FNV1a64(id)`。宏在内部 `gate_internal.h` 暴露给测试复算。
4. **detail/location**：full fact 的 `detail` 取既有 gate 诊断 token（`where`，如 `lvmps_gate_admit.hook_problem`/`lvmps_gate_admit.target`/`lvmps_gate_admit.versions`）；UNKNOWN 取 `lvmps_gate_finish`。gate 的 `lv_diag` 仍按既有 `lvmps_mk_diag_set` 把 `where` 放 `location`、`detail` 为 NULL（未改 M0 诊断语义）。
5. **observer 生命周期**：create 时复制 observer 结构体（api/struct/ctx/observe），其后调用方改写原结构体不影响 gate；`ctx` 指向的对象与回调本身仍须由 host 保证存活。`lv_gate_config.fault_observer` 注释允许借用/更严格复制。
6. **失败路径有界性**：gate 自身仅在失败路径用栈上 `lv_fault_fact`/`lv_fault_record`/256B 证据缓冲/`lv_diag`，无堆分配、不持 gate 锁；失败路径取钟一次（仅配置 observer 时）。同步 observer 可自行分配/加锁（真实 M6a 服务 `emit` 内部用互斥与报告编码分配，阻塞在失败路径，允许）；gate 不重试/不等待无界。
7. **容量预留口径**：桥 `reserved_facts=N` 同时预留 `2N` 审计槽（每事实 DETECTED + 本地报告结果审计）；默认 `reserved_facts=0` 时完全保持旧服务容量/行为。预留是内部启动配置，不写公共头；verifier 若用自建 observer 直接调 `ops->emit`，不配置预留时仍按普通容量工作并在满时由 gate 显式最小回退。

## 4 新增测试与覆盖

| 文件 | 类型 | checks | 覆盖 |
|---|---|---:|---|
| `tests/v111/unit/m10_gate_fault_test.c` | unit | 193 | create 非法 observer（api/size/NULL observe，无 arena 分配、*out 清零、NULL 合法）；hook 拒绝全字段（mode/phase/reason/category/effect/action/fallback=0、subject/domain/task/exec gen/op/commit_ref=0、refs=0、affected 计数、evidence digest、决定 hook id/version/path/api、component、detail/hash、boot/time、fault_id=0）；非 hook 映射（MODE_VIOLATION/CONSTRAINT/结构拒绝/非法 subject 无 fact/缺 required checker→CHECK_REJECT）；observer 失败→最小回退（MINIMAL_PROJECTION、FALLBACK_USED、原 err/reason、stats）；NULL observer；证据保留；最小日志满（FALLBACK_USED+FAULT_UNRECORDED、首记录不变、NULL/失败 observer 计数）；UNKNOWN 全字段（phase/category/effect/actions、commit_ref=ticket id、in-flight 释放后计数、report evidence、detail、幂等/冲突不重复）；UNKNOWN 失败/NULL/满日志回退；无 remove/set/suppress API 头扫描；create 后改写调用方 observer 副本不能抑制；late add_hook 不能替换 observer |
| `tests/v111/unit/m10_observer_bridge_test.c` | unit | 116 | 真实 `lvmps_faults_ops_v1` + bridge open/init/inject：hook 拒绝与 UNKNOWN 全字段持久化（含 v2 字段、非 MINIMAL、service 赋 id/boot/time/report 字段、find_fact 一致、DETECTED 审计、ingest_minimal 不重复）；容量预留（普通 emit 限 `max-reserved` 满拒、gate 占用预留槽、预留耗尽 emit 失败→显式最小回退且服务事实数不变）；`stats`/bridge 计数；`ingest_minimal` 不覆盖/不重复既有全字段事实；bridge 参数/ops/晚预留/超预留错误（`E_INTERNAL`、`E_ARENA_FULL/CAPACITY`、`E_NOT_READY`）、外部 fake ops 转发与失败计数 |
| `tests/v111/unit/m10_gate_fault_hotpath_test.c` | unit | 166 | 本地 interpose `pthread_mutex_lock/unlock`、`clock_gettime`、`malloc/calloc/realloc/free`：无 observer 与有 observer 的 64 次成功 `gate_invoke` 均为 64 clock/op、0 锁、0 堆分配、observer 0 次、无最小事实；有 observer 的拒绝路径 1 次取钟、0 锁、0 分配、observer 1 次、无最小记录；NULL observer 拒绝 1 次取钟（最小日志 emit 内）；UNKNOWN finish 失败路径 1 次取钟、0 锁、0 分配 |
| `tests/v111/negative/neg_m10_gate_fault_invalid_observer.c` | negative | — | `E_INTERNAL`：api_version/struct_size/observe NULL 三类非法 observer 在 create 拒绝；`*out==NULL`、arena 未增长、fault 数 0、observer 0 次；exit=1 reason=E_INTERNAL side_effect=0 |
| `tests/v111/negative/neg_m10_observer_bridge_contract.c` | negative | — | `E_INTERNAL`：bridge NULL/ops api 错/无 emit、非内置 ops 带预留拒绝、错误 forward 全字段事实→`E_INTERNAL/INTERNAL/fault.args` 且 facts=0、minimal=0、bridge 失败计数 1；exit=1 side_effect=0 |
| `tests/v111/adversarial/adv_m10_gate_fault_concurrency.c` | adversarial | 163 | 8 线程×32 轮并发 mode 拒绝 + UNKNOWN finish（每线程类 256+256 事件）：observer 恰 512 次、blocks/unknowns 各 256、无 torn/坏字段、stats 全量 reconcile、无最小记录；另 8 线程×8 轮并发 observer 失败 + minimal 日志容量 20：恰 20 recorded/44 unrecorded、每拒绝原 err/reason、stats 精确、后续 16 次溢出后 20 条记录逐字节不变 |
| `tests/v111/adversarial/adv_m10_gate_fault_observer_hostile.c` | adversarial | 26 | observer 强改 fact/诊断并返回 OK 或错误：判决/diag/location/flags 不变、下一事件拿到全新未污染 fact、observer 假称 FAULT_UNRECORDED 被忽略、失败时仍写 MINIMAL_PROJECTION 最小记录 |

测试辅助头：`tests/v111/unit/m10_gate_fault_test_util.h`（仅测试内使用；复用 `gate_test_common.h` 的真实 CellCore/handle/fault_log 夹具，新增测试 observer/capture/hook/请求辅助）。

## 5 执行证据（WSL Ubuntu 22.04，GCC 11.4.0）

环境：`wsl.exe -d Ubuntu`，仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`，HEAD `4963737`（dirty，含其他 lane 未提交修改）。所有命令在 `BUILD=/var/tmp/lv-mps-m10-wp06`。

| # | 命令/方法 | 结果 |
|---:|---|---|
| 1 | `make -j8 BUILD=/var/tmp/lv-mps-m10-wp06 v111-build`（09:03，官方目标；编入 `gate.o`/`fault_service.o`/`gate_fault_bridge.o`） | RC=0，`liblvmps_v111.a` 17328156 bytes；gate.o 09:03:05 晚于最终 gate.c 09:02:34、bridge.o 09:03:06 晚于 bridge.c 08:58 |
| 2 | 官方 `make` 测试目标：`LOCK_SECS=900 bash scripts/build-lock.sh run -- make --no-print-directory LV_MPS_INTERNAL=1 BUILD=/var/tmp/lv-mps-m10-wp06 <7 个目标路径>` | `MAKE_TARGETS_RC=0`；生成 `$BUILD/v111/tests/{unit,negative,adversarial}/...` 7 个二进制（同款 V111 flags/错误选项，链接官方 `liblvmps_v111.a` 与 `libcic.a`）。另以同款 flags 直接 `cc` 链接官方库复算一次，7/7 编译成功 |
| 3 | 逐个运行上述官方 make 产物（`LVMPS_V111_ROOT/BUILD_DIR/KPLUG_DIR/FIXTURE_DIR` 指向 `$BUILD/v111`） | unit `m10_gate_fault_test` PASS 193 checks；`m10_observer_bridge_test` PASS 116；`m10_gate_fault_hotpath_test` PASS 166；adv `adv_m10_gate_fault_concurrency` PASS 163；`adv_m10_gate_fault_observer_hostile` PASS 26；negative 2 个均 exit=1 且输出 `LVMPS-NEG-RESULT exit=1 reason=E_INTERNAL side_effect=0`；日志 `/var/tmp/wp06-official-tests.log` |
| 4 | 独立 scratch 复算：从官方 `lib.a` 副本用与 Makefile 相同 flags 重编 3 个实现 object 替换成员（`/var/tmp/wp06-scratch/lib.a`，sha256 `7ce1b0d2…`）后重编重跑 7 个新测试 | 与 #3 相同：664 checks PASS + 2 negative exit=1 |
| 5 | 既有回归子集（同款 flags 直接编译链接并运行；用上述官方/ scratch lib） | 15/15 通过：`gate_admit_test` 641、`gate_finish_test` 232、`gate_concurrency_test` 837、`fault_log_test` 808、`m8_hotpath_lockfree_test` 83、`m8_hotpath_stress_test` 74、`m6a_fault_service_test` 43/0、`m6a_effect_flow_test` 76/0；negative `neg_gate_hook_deny`/`neg_gate_quota_exhausted`/`neg_gate_mode_laundering`/`neg_gate_strict_hot` 均 exit=1 具名；adv `adv_fault_concurrent_overflow` 966、`adv_m6a_fault_capacity_test` PASS、`adv_cell_destroy_race` 655 |
| 6 | `bash scripts/check-ascii.sh`；`git diff --check`（写区）；三个实现文件 `-fsyntax-only` | ASCII OK（205 files）；diff --check 无输出；语法 OK |

> 官方 make 测试目标完成于 2026-12-20 09:04（Asia/Shanghai）。未执行完整 `v111-test`（其他 lane 正在并行运行/修改测试，全量结果不由本报告声称）。

### 5.1 关键复跑命令（示例）

```sh
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make -j8 BUILD=/var/tmp/lv-mps-m10-wp06 v111-build'
# 测试二进制（Makefile 同款 flags；-Iinclude -Isrc/v111 -Itests/v111；链接 liblvmps_v111.a --whole-archive）
./tests/v111/unit/m10_gate_fault_test / m10_observer_bridge_test / m10_gate_fault_hotpath_test
./tests/v111/negative/neg_m10_gate_fault_invalid_observer / neg_m10_observer_bridge_contract  # expect exit=1 + result line
./tests/v111/adversarial/adv_m10_gate_fault_concurrency / adv_m10_gate_fault_observer_hostile
bash scripts/check-ascii.sh
```

## 6 残余、风险与未覆盖（诚实边界）

1. **未做独立验证**：本报告仅实现侧自测；MPS-52 的独立 oracle/探针（pos_fault_fact_fields、pos_phase_block_vs_bypass、neg_plugin_deletes_fact、neg_plugin_allows、neg_report_lies、fault_storage_full 等）、真实用户 `.so` 处置插件联调（WP-16）、断电/崩溃切面（U3）均未由本任务执行或声称通过。
2. **类别折中**：见 §3.1；若要严格把 missing checker/auth 记为 `CHECKER_UNAVAILABLE`/`AUTH_UNAVAILABLE`，需 lead 就 C1 的 `default_action=BLOCK` 与 M6a 表校验冲突作裁定（当前实现保证全字段交付成功）。
3. **未改 host 启动代码**：仓库无独立 host 创建 gate 的 `.c`；适配器/启动注入以内核 fault 模块内部 API 提供并由测试验证真实链路。生产 host 需在打开 faults 后调用 `lvmps_gate_fault_bridge_open/init` 并 `inject`；若 WP-07 host 集成另有 owner，由其接线。
4. **预留为内部配置**：无公共 ABI 读取预留计数/预留状态；verifier 无法从公共头直接配置预留，只能用桥内部 API 或普通 `ops.emit` 容量测试。预留审计槽按 `2*reserved_facts` 固定，不走 `max_audits` 的额外策略；若 store 报告或 disposed 后续审计需要更多槽，由部署配置 `max_audits` 留余量。
5. **observer 同步回调契约**：要求 observer 有界、不重入同一 gate（冻结头约束）；gate 不检测/不防御恶意 observer 无限阻塞或重入（无重试/无锁，重入由 observer 自身负责；冻结头已禁止）。用户插件无路径替换/删除 observer；但 host 内存若被进程内任意代码任意改写当然超出 C ABI 模型。
6. **`affected_inflight` 语义**：full fact 取 emit 时 gate 原子 in_flight 计数（并发下可能包含其他在途 op）；UNKNOWN 结算后该 ticket 的预留已释放；`affected_outbox/pending=0` 表示 gate 无该账，不声明外部无责任（冻结头注释）。
7. **测试环境共享**：执行期间其他 lane 正在并行构建/运行；官方 build 锁曾由 a1/wp07 等持有，本任务以 `v111-build` + 排队官方测试目标得到官方 make 产物与运行结果，并用同款 flags 直接链接官方库做独立复算；全量 v111-test 未完成，不计为通过。
8. **静态可达/性能预算**：成功热路径新增代码仅 struct 字段/分支（有 observer 时成功路径不取该指针）；失败路径新增一次间接调用 `observer->observe`；静态图会多一个不可解析间接调用点（与既有 hook/target 同类）；本任务不宣称 M8/MPS-17 预算或 U9。

## 7 交付文件清单

- 修改：`src/v111/kernel/cell/gate.c`、`src/v111/kernel/fault/fault_service.c`、`src/v111/kernel/fault/README.md`、`src/v111/internal/cell/gate_internal.h`。
- 新增：`src/v111/internal/fault/fault_internal.h`、`src/v111/internal/fault/gate_fault_bridge.h`、`src/v111/kernel/fault/gate_fault_bridge.c`。
- 新增测试：`tests/v111/unit/m10_gate_fault_test.c`、`tests/v111/unit/m10_gate_fault_test_util.h`、`tests/v111/unit/m10_observer_bridge_test.c`、`tests/v111/unit/m10_gate_fault_hotpath_test.c`、`tests/v111/negative/neg_m10_gate_fault_invalid_observer.c`、`tests/v111/negative/neg_m10_observer_bridge_contract.c`、`tests/v111/adversarial/adv_m10_gate_fault_concurrency.c`、`tests/v111/adversarial/adv_m10_gate_fault_observer_hostile.c`。
- 本报告：`audit/implementation/v111-m10-wp06-report.md`。


## 8 task-96 并发 flake 排查（adv_m10_gate_fault_concurrency）

- **现象（m0-m1-verifier final6 证据）**：`audit/verification/v111/M0/m10-4-flaky-evidence/isolated-adversarial-repeat-run2-gate-fault-concurrency-fail.log`：`all workers observed expected results (1 errors)`、`blocks/unknowns exactly once (257/255 want 256)`、`no torn/invalid fact ever observed (1)`、`gate counters reconcile (257/255/255/0/0)`；约 1/5 复现。
- **复现**：用 final6 产物（`/var/tmp/lv-mps-lead-final6/v111/liblvmps_v111.a`，lib SHA 85f461b0…）链接原测试二进制，在 final6 BUILD 环境顺序运行 60 次：1 次失败（run 2），输出与 verifier 证据逐行一致（errors=1，blocks/unknowns=257/255，bad=1，rejected/admitted/finished=257/255/255）。另用临时调试副本（仅加打印，未入库）运行到失败（第 84 次）打印：`DEBUG valid admit rejected: err=42(E_POOL_FULL) reason=27(CAPACITY) flags=0x0 loc=lvmps_gate_admit.commit_reserve`。
- **根因（测试夹具容量不足，非实现竞态）**：`test_env_default_opts()` 给 child Cell 默认 `max_inflight=4, quota_units=8`；本测试 8 个线程各自执行“合法 admit→UNKNOWN finish”，在 admit 与 finish 之间可同时持有 1 个在途预留。并发重叠 >4 时，CellCore `lvmps_cell_internal_reserve` 在 `commit_reserve` 合法返回 `E_POOL_FULL`（reason=CAPACITY），gate 因此产生一条**真实且完整的** BLOCKED/CONSTRAINT/CAPACITY 全字段事实并恰交付 observer 一次。测试 observer 把所有 BLOCKED 事实都按 MODE_VIOLATION 断言，于是把该合法容量拒绝计成 `bad/torn`；同时该线程未进入 UNKNOWN finish，导致 blocks=257、unknowns=255、rejected=257、admitted/finished=255。事实本身无撕裂、无丢失/重复、无 observer/fault 预留竞态。
- **修复（仅测试）**：在 `test_concurrent_delivery_exactly_once` 中把夹具容量设为 `o.child_quota = 64u; o.child_max_inflight = 64u;`（≥8 并发 worker），并加注释说明原因。断言未弱化（仍要求 errors=0、blocks/unknowns 恰 total、bad=0、stats 精确相等），无重试、无实现改动（gate.c/fault_service.c/bridge 无需修改）。
- **修复后验证**：
  - 对 final6 lib 重编修复后的 adv：顺序 150 次 + 并行 8×25=200 次，共 **350/350 pass**；
  - 官方 make 目标重编（`BUILD=/var/tmp/lv-mps-m10-wp06`，当前树）7 个 WP-06 测试全部通过（counts 不变：193/116/166/163/26 + 2 negative exit=1/E_INTERNAL）；该官方 adv 二进制再顺序压力 **100/100 pass**；
  - 相关 gate/fault 回归（链接 final6 lib）：`adv_m10_gate_fault_observer_hostile`、`m10_gate_fault_test`、`m10_observer_bridge_test`、`m10_gate_fault_hotpath_test`、2 个 m10 negative、`gate_admit_test`、`gate_finish_test`、`gate_concurrency_test`、`fault_log_test`、`m8_hotpath_lockfree_test`、`m8_hotpath_stress_test`、`m6a_fault_service_test`、`adv_fault_concurrent_overflow`、`adv_m6a_fault_capacity_test`、`adv_cell_destroy_race` 共 18 项全部通过；
  - `check-ascii` OK（205 files）。

结论：task-96 的失败是测试夹具 Cell 在途容量（4）小于并发 worker 数（8）导致的合法 `E_POOL_FULL/CAPACITY` 拒绝被测试 observer 误判为 torn fact；已在不弱化断言的前提下修正夹具容量，压力复跑与相关回归全部通过，保持停写等待 lead/独立复验。

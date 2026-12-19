# lv-MPS M0.A2 CellCore / 调用门 / 最小故障日志 实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-13：M0.A2 CellCore/调用门/最小故障实现（A lane） |
| 执行者 | m0-gate |
| 日期 | 2026-12-18（WSL 实跑时间 15:00–15:20 +08:00） |
| 状态 | **实现与自测完成**；待 lead 复核与独立验证（m0-verifier）对齐；未提交、未推送 |
| 依据 | AGENTS.md；P-013 D1/D3/D7/D9；D13 v1.11 §6/§8/§12.5/§16/§18；架构报告 §3.4/§4/§6/§14/§15/§18/§19；冻结公共头 `kernel/cell.h`、`kernel/fault.h`、`kernel/gate.h`（未修改） |
| 写区（实际只写这些） | `src/v111/kernel/cell/{cell_core.c,fault_log.c,gate.c,README.md}`、`src/v111/internal/cell/cell_internal.h`、`tests/v111/unit/{cell_core_test.c,fault_log_test.c,gate_admit_test.c,gate_finish_test.c,gate_concurrency_test.c,gate_test_common.h}`、`tests/v111/negative/{neg_gate_mode_laundering.c,neg_gate_hook_deny.c,neg_gate_quota_exhausted.c,neg_gate_strict_hot.c,neg_fault_full.c,neg_cell_mode_escalation.c,neg_gate_support.h}`、`tests/v111/adversarial/{adv_gate_commit_revalidation.c,adv_fault_concurrent_overflow.c,adv_cell_destroy_race.c}`、本报告 |
| 未改动 | `include/lvmps/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、`tests/v111/README.md`、旧 `src/tests/examples`、`external/`、`src/v111/fp/**`、`src/v111/boot/**`、D13/提案；未 `git commit/push/reset/checkout` |

## 0. 结论摘要

1. 三个 MK 模块以真实实现落盘，无桩、无占位、无静默降级：
   - `src/v111/kernel/cell/cell_core.c`（526 行）：CellCore 8 态守卫、父子、模式、配额/在途、快照、子列表、并发线性化与 ABA 槽复用；内部准入钩子仅供门调用。
   - `src/v111/kernel/cell/fault_log.c`（299 行）：append-only 有界故障日志，capacity+reserved、证据 256B 有界拷贝、无删除/清空/覆盖 API、并发 emit/get/find。
   - `src/v111/kernel/cell/gate.c`（1192 行）：admit/finish/invoke 全流水线，版本/代际复核、配额/在途预留、一次性票据、hook/目标回调全锁外、拒绝零回调+故障事实、UNKNOWN 记事实、finish 幂等/冲突、严格热路径拒绝 slow hook、STATE/EXTERNAL 需 disposal_ref/version/hook、无锁重入、错误映射。
2. 测试真实断言（非假通过）：
   - 单元 5 个（2803 checks）：`cell_core_test` 285、`fault_log_test` 808、`gate_admit_test` 641、`gate_finish_test` 232、`gate_concurrency_test` 837。
   - 负例 6 个（严格 LVMPS-NEG 协议，退出码/原因/零副作用）；对抗 3 个（2283 checks；竞态/篡改/容量/并发失败）。
3. WSL 实跑（独立 BUILD、真实 fp 文件、真实构建锁与 runner）：
   - `make BUILD=/var/tmp/lv-mps-gate v111-test` → **exit 0**，`summary suites=unit:15/15,negative:13/13,adversarial:7/7 total=35 passed=35 failed=0`（其中本 lane 5 unit + 6 negative + 3 adversarial 全部 PASS；含 fp/boot 的其余 20 项亦 PASS）。
   - 直编严格 flags（`-Werror` 全套）逐文件编译+链接真实 `src/v111/fp/*.c`、`contract.c` 后运行 14 个本 lane 测试：全部符合预期（5 unit exit 0；6 negative 精确拒绝码；3 adversarial exit 0）。
   - `make check-ascii` → `OK ascii: 45 files` exit 0。
4. 未覆盖/边界见 §6；契约解释点见 §5（需 lead/独立验证对齐，均不改变冻结头语义）。

## 1. 交付文件

| 文件 | 行数 | 职责 |
|---|---:|---|
| `src/v111/kernel/cell/cell_core.c` | 526 | CellCore（`cell.h` 全部 6 个公共入口）+ 3 个内部准入钩子 |
| `src/v111/kernel/cell/fault_log.c` | 299 | 最小故障日志（`fault.h` 全部 5 个公共入口） |
| `src/v111/kernel/cell/gate.c` | 1192 | 调用门（`gate.h` 全部 9 个公共入口） |
| `src/v111/kernel/cell/README.md` | — | 模块状态、实现要点、契约解释点、测试清单 |
| `src/v111/internal/cell/cell_internal.h` | 65 | 门→CellCore 内部入口（check_admit/reserve/release）与 diag 助手；不进入公共 ABI |
| `tests/v111/unit/gate_test_common.h` | 397 | 门测试夹具（池化 arena、环境构建、hook/target 辅助）；仅公共头 |
| `tests/v111/unit/cell_core_test.c` | 807 | CellCore 单元/并发测试（285 checks） |
| `tests/v111/unit/fault_log_test.c` | 752 | 故障日志单元/并发测试（808 checks） |
| `tests/v111/unit/gate_admit_test.c` | 1749 | 门准入侧测试（641 checks） |
| `tests/v111/unit/gate_finish_test.c` | 893 | 门结算/invoke 测试（232 checks） |
| `tests/v111/unit/gate_concurrency_test.c` | 825 | 门并发/锁自由测试（837 checks） |
| `tests/v111/negative/neg_gate_support.h` | 270 | 负例静默夹具（不打印；NEG_CHECK 汇总） |
| `tests/v111/negative/neg_gate_mode_laundering.c` | 60 | 非受限能力入受限域 → `E_OUT_OF_SCOPE` |
| `tests/v111/negative/neg_gate_hook_deny.c` | 58 | hook PROBLEM（AUTH_DENIED）→ `E_OUT_OF_SCOPE`、零回调 |
| `tests/v111/negative/neg_gate_quota_exhausted.c` | 61 | 配额耗尽 → `E_POOL_FULL`、不超卖 |
| `tests/v111/negative/neg_gate_strict_hot.c` | 54 | 严格热路径 slow hook → `E_NOT_READY/SLOW_PATH_DISALLOWED`、不调用 |
| `tests/v111/negative/neg_fault_full.c` | 82 | 故障日志满 → `E_ARENA_FULL/FAULT_LOG_FULL`、旧记录不变 |
| `tests/v111/negative/neg_cell_mode_escalation.c` | 82 | Cell 模式升级 → `E_OUT_OF_SCOPE`、不占槽 |
| `tests/v111/adversarial/adv_gate_commit_revalidation.c` | 352 | hook 改版本/退役目标/停 Cell + 配额屏障 16 轮竞态（662 checks） |
| `tests/v111/adversarial/adv_fault_concurrent_overflow.c` | 297 | 8×16 写 37 槽 + 并发读 3 轮（966 checks） |
| `tests/v111/adversarial/adv_cell_destroy_race.c` | 261 | 父子销毁竞态 40 轮 + 顺序守卫（655 checks） |

符号导出（`nm -g --defined-only` 于 liblvmps_v111.a）：仅公共 API + `lvmps_cell_internal_{check_admit,reserve,release}`（内部入口，未在公共头声明；如需收紧可后续加 hidden/可见性约定，当前构建为静态库）。

## 2. 实现要点与不变量

### 2.1 CellCore

- **身份/容量**：create 时从 arena 一次性分配槽表；`add` 不分配。槽满 → `E_ARENA_FULL`；`DESTROYED` 槽可复用，`generation` 严格递增、`instance` 递增（`next_instance`），旧 ID 永久 `E_STALE_HANDLE`（ABA 防护）。
- **8 态守卫**：允许边严格按 `cell.h`（`CREATED→LOADING`、`LOADING→READY|FAILED`、`READY→RUNNING|DRAINING|FAILED`、`RUNNING→DRAINING|FAILED`、`DRAINING→DRAINED|FAILED`、`DRAINED→DESTROYED|FAILED`、`FAILED→DESTROYED`）；同态/越级 → `E_NOT_READY`；`DESTROYED` 吸收（→ `E_DESTROYED`）；非法枚举报 `E_INTERNAL`。`DESTROYED` 额外要求 `in_flight==0 && reserved_units==0` 且无 `state != DESTROYED` 的直接子项，否则 `E_DRAINING`。
- **父子/模式**：子创建要求父 `READY|RUNNING`，并按父态映射 `E_DRAINING/E_DESTROYED/E_NOT_READY`；M0 仅接受受限域（`UNRESTRICTED` → `E_OUT_OF_SCOPE`；非法模式 → `E_INTERNAL`）；受限父不能产生非受限子。
- **快照/子列表**：`get` 返回拷贝（无内部指针）；`children` 返回直接子项（`parent` 全零列出根）；`cap` 不足时填充 cap 项、`out_count` 给总数并返回 `E_ARENA_FULL`；`cap==0` 且无匹配 → `LV_OK`。
- **并发**：每 core 一把互斥锁，临界区短、无回调；`add`/`transition`/内部预留/释放线性化。
- **内部准入钩子**：`check_admit`/`reserve` 从 actor 沿父链逐级要求 `RUNNING`；`reserve` 在同一临界区复核祖先链并检查 `max_inflight` 与 `quota_units`，全部通过才同时 `in_flight+=1`、`reserved_units+=units`（否则不改）；`release` 不看当前状态（`DRAINING/FAILED` 仍可结算在途票据），下溢返回 `E_INTERNAL` 且不改。

### 2.2 故障日志

- arena 预分配记录数组与证据区；`emit` 不分配、不覆盖既有记录；`fault_id` 从 1 递增、`boot_generation` 与 `occurred_at` 由 emit 赋值；证据拷贝到日志自有存储（`<=256B`）并按字节重算 FNV-1a digest；调用方记录在成功后得到日志自有证据指针。
- 校验：phase(1..4)、default/actual disposition(0..4)、mode(RESTRICTED/UNRESTRICTED)、subject 有效、op 全零或完整有效、flags 仅低 3 位、evidence.kind 合法、`len<=256`、`len>0` 时 data 非空 → 否则 `E_INTERNAL`，不追加、记录不变。
- 槽位：非关键最多 `C-R`，关键（`LV_FAULT_FLAG_CRITICAL`）可用全部 `C`；满 → `E_ARENA_FULL` + `LV_REASON_FAULT_LOG_FULL`（diag）。
- `count` 单调不减；`get` 越界 → `E_OUT_OF_SCOPE`；`find` 缺失/零 id → `E_STALE_HANDLE`；无 delete/clear/truncate/suppress/overwrite 入口（公共头与库均无）。

### 2.3 调用门

- **流水线**（`gate.h` 头注释）：结构校验 → actor/祖先存活 → 版本绑定 → deadline → 目标句柄解析/类型/模式 → effect/disposal 与 required hook 存在性 → hooks（锁外）→ 提交临界区 → 目标回调（invoke，锁外）→ finish 结算。
- **结构校验**：NULL 参数、无效 op/actor、非法 mode/effect、`flags/reserved != 0` → `E_INTERNAL`；请求版本四项代（view/service/binding/task）任一为 0 → `E_NOT_READY/VERSION_MISMATCH`。
- **版本复核**：未安装 → `E_NOT_READY/NOT_READY`；service/binding/task 代不符 → `E_STALE_HANDLE/BINDING_STALE`；view/type/auth/constraint/disposal 不符 → `E_CONSTRAINT_CHANGED/VERSION_MISMATCH`；提交点在 gate 锁内**再次**复核（hook 内 `set_versions` 必被拒）。
- **期限**：`lvmps_deadline_expired(now, deadline)`：boot 代不符或 `now >= deadline` → `E_LEASE_EXPIRED/LEASE_EXPIRED`；提交点重新取时复核（hook 期间到期被拒）。
- **目标/模式**：`lvmps_handle_require(..., expected_type=request.target_type, expected_mode=MODE_ANY, actor=NULL, ...)`；stale/篡改/退役 → `E_STALE_HANDLE/HANDLE_STALE`；类型不符 → `E_TYPE_MISMATCH`；`request.mode != target.mode` 或受限 actor 使用非受限目标 → `E_OUT_OF_SCOPE/MODE_VIOLATION`（无模式洗白）。提交点再次解析（hook 内退役被拒）。
- **effect/disposal**：`STATE/EXTERNAL` 要求 `disposal_ref != 0`、`versions.disposal_version != 0` 且存在 DISPOSAL hook，否则 `E_NOT_READY/DISPOSAL_UNAVAILABLE`（先于 hook 存在性判断与 hook 调用）；`required_hook_kinds` 缺失 → `E_UNJUDGED` + `CHECKER_UNAVAILABLE/AUTH_MISSING/DISPOSAL_UNAVAILABLE`。
- **hooks**：注册顺序评估；初始化 decision（UNDECIDABLE/status OK）；返回非 OK → 传播该码；返回 OK 但 `decision.status != OK` → 传播该码；非法 verdict → `E_UNJUDGED/UNDECIDABLE`；PROBLEM → `E_OUT_OF_SCOPE`；UNDECIDABLE → `E_UNJUDGED`；reason 优先取 `decision.reason` 再 `decision.diag.reason`，否则默认。STRICT_HOT 在任何 hook 调用前扫描已注册 hook，遇 slow → `E_NOT_READY/SLOW_PATH_DISALLOWED`（不调用任何 hook）。slow hook 每次实际调用计入 `stats.slow_hook_calls`，票据置 `LV_TICKET_FLAG_SLOW_HOOK_USED`。
- **提交**：gate 锁内复核版本/期限/目标/effect+hook → 票据容量（outstanding+tombstone < `max_tickets`，否则 `E_POOL_FULL/CAPACITY`）→ CellCore 原子预留（quota/in-flight 不足 → `E_POOL_FULL/CAPACITY`；状态类 → `E_DRAINING/E_DESTROYED/E_NOT_READY`）→ 填票据（`ticket_id` 递增、`nonce` 由 seq/issuance_domain/boot_generation 派生非零、全部字段来自请求与提交时刻）→ 计数。预留后到票据落表之间无失败路径；若出现槽定位异常则回滚预留并 `E_INTERNAL`。
- **票据校验**：`ticket_equal` 逐字段比较 ticket_id/nonce/cell/op/versions/issued_at/deadline/reserved_units/mode/effect_kind/flags/reserved；未知/篡改/错配 → `E_STALE_HANDLE/HANDLE_STALE`。
- **finish**：校验报告（outcome 0..3、flags/reserved 为 0、evidence.kind 合法、`len>0` 需 data 非空；否则 `E_INTERNAL` 且不结算）；首次结算：UNKNOWN 则准备事实（证据截断 256B）→ 释放 CellCore 预留 → 标记 tombstone 并保存报告（outcome/flags/target_status/disposition_ref/evidence kind,version,flags,reserved,len,重算 digest）→ `stats.finished++`、`in_flight--`、`reserved_units-=ticket.reserved_units`；释放后可解锁再追加 UNKNOWN 事实（失败 → diag `FAULT_UNRECORDED` + `fault_emit_failures++`，仍返回 `LV_OK`）。已结算同票：同报告 → `LV_OK`（不重复释放/计数/记事实）；异报告 → `E_TYPE_MISMATCH/FINISH_CONFLICT`。过期仍可结算；actor 处于 `DRAINING/DRAINED/FAILED` 仍可结算。
- **invoke**：先清零 `out_report`；admit 失败直接返回（目标不调用）；成功后 `stats.callbacks_invoked++`，回调收到预置 `outcome=UNKNOWN`、`target_status=LV_OK`、其余为零的报告；回调返回后 `*out_report = report`；返回码：finish 错 → finish 错误；否则 target 错 → target 错误；否则 `LV_OK`；若 target 错且 finish OK，`out_diag.status` 置为 target 错误（保留 flags）。
- **拒绝事实**：`gate_reject` 置 `stats.rejected++`；subject 有效（actor 为合法 cell ID，即使 Cell 不存在）时追加 `phase=BLOCKED`、`default/actual disposition=BLOCK`、`reason=同 diag`、`mode=请求模式`、`op=请求 op（若有效）` 的事实；事实满时置 `LV_DIAG_FLAG_FAULT_UNRECORDED`、`stats.fault_emit_failures++`，返回码与 reason 不变。
- **锁规则**：gate 锁 → CellCore 锁（固定顺序；CellCore 不回调 gate）；handle table 锁仅在 gate 锁内/外短调用、无回调；hook/target 回调时无任何 gate/cell 锁持有；`stats.slow_hook_calls`、`callbacks_invoked`、`fault_emit_failures`、`rejected` 用短暂 gate 锁增量，避免与快照竞态。

## 3. 测试覆盖矩阵（真实断言）

| 需求点 | 覆盖测试 |
|---|---|
| CellCore 8 态全部合法边/非法边/吸收态 | `cell_core_test::test_state_guard`（逐边断言 `E_NOT_READY/E_DESTROYED`；6 种前态→FAILED→DESTROYED） |
| 创建校验/模式/快照/父子/子列表/容量/ABA 复用 | `test_add_and_snapshot`、`test_parent_child`、`test_children_list`、`test_capacity_and_reuse` |
| 销毁守卫（在途/子代/FAILED 子代非终态） | `test_destroy_guard`；在途阻断经门测试（`gate_finish_test::test_settle_after_expiry_and_stop` 中 DRAINING/FAILED 结算后可销毁） |
| CellCore 并发线性化（add/transition/子 add 屏障竞态） | `test_concurrency`（8 线程：4/4、1/7、4/4） |
| 故障日志字段/证据拷贝/digest/op/证据空/多实例 | `fault_log_test::test_emit_get_find`、`test_multi_instance` |
| 满时拒绝、旧记录逐字节不变、重复满不删不缩 | `test_full_append_only`、`neg_fault_full`、`adv_fault_concurrent_overflow` |
| capacity+reserved（非关键 `C-R`、关键 `C`、R=0、C=3/R=1） | `test_reserved_slots` |
| 证据 256/257、NULL data、无效字段、越界/缺失 id | `test_evidence_bounds`、`test_invalid_fields`、`fault_log_test` 其余断言 |
| 并发 append/get/find 线性化与 id 唯一/顺序 | `test_concurrency`（160→100、读者）、`adv_fault_concurrent_overflow`（3 轮 128→37 + 读者） |
| gate create/add_hook 校验、after-admission 禁加 hook | `gate_admit_test::test_create_validation`、`test_add_hook_validation` |
| 版本未安装/不完整/八项不符/替换后旧 tuple 拒绝 | `test_versions`（6 个代/版本类断言 + 替换） |
| deadline 过期/边界/boot 代不符/零值/hook 期间到期 | `test_deadline`（含 30ms hook sleep 提交点拒绝） |
| 结构校验 + 拒绝故障事实字段 | `test_structural_and_target` |
| 目标 stale/篡改/退役/类型/模式洗白（含非受限目标） | `test_structural_and_target`、`neg_gate_mode_laundering` |
| required hooks 缺失/DISPOSAL 缺失/STATE/EXTERNAL | `test_effect_and_disposal`、`neg_gate_strict_hot` |
| hook 判决矩阵（PROBLEM/UNDECIDABLE/非法 verdict/error/status/显式 reason） | `test_hook_decisions`、`test_multi_hook` |
| 无锁重入（hook 内 admit+finish；target 内 invoke） | `test_reentrant_hooks`、`gate_finish_test::test_invoke` |
| hook 内改版本/停 Cell/退役目标 → 提交点拒绝 | `test_hook_side_effects_rejected_at_commit`、`adv_gate_commit_revalidation`（40+20+16 轮） |
| 严格热路径 fast/slow、slow flag、计数 | `test_strict_hot`、`neg_gate_strict_hot` |
| actor/祖先状态映射、unknown actor | `test_actor_and_ancestor_states` |
| 配额/在途/票据容量（含 tombstone、跨 Cell 独立、0 配额） | `test_quota_and_inflight`、`neg_gate_quota_exhausted` |
| 故障满时拒绝仍失败关闭 + FAULT_UNRECORDED + 统计 | `test_fault_full_and_invoke`、`gate_concurrency_test::test_concurrent_rejections_fault_full`（160 拒绝/100 记录/60 未记录） |
| invoke：零回调、报告预置、target 错误/UNKNOWN/finish 错误优先级、重入 | `gate_finish_test::test_invoke` |
| finish 幂等/冲突/篡改字段/无效报告/过期结算/停止态结算 | `test_finish_idempotent_conflict`、`test_ticket_token_and_validation`、`test_settle_after_expiry_and_stop`、`test_multi_ticket_order` |
| UNKNOWN 事实（字段、证据截断、幂等不重复、满时 flag） | `test_unknown_outcome`、`test_concurrent_unknown_once` |
| 检查+占用同提交（quota=1 屏障恰一赢家）、并发 finish 幂等/冲突 | `gate_concurrency_test`（8 线程同报告全 OK、4/4 冲突、8 并发 UNKNOWN 只 1 事实）、`adv_gate_commit_revalidation` 16 轮 |
| hook/target 回调期间不持门锁 | `test_no_lock_during_hook`、`test_no_lock_during_target`（辅助线程在 2s 界限内完成；超时即失败；实测无超时） |

## 4. 实跑证据（WSL Ubuntu，独立 BUILD）

环境：WSL2 Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；GCC 11.4.0（Ubuntu 11.4.0-1ubuntu1~22.04.3）；GNU Make 4.3；Python 3.10.12；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`，HEAD `e1f1a39dc7b5057e27a200eda804ed88c39ea408`（工作树未提交，多 lane 并行改动）。

### 4.1 构建系统全量（独立 BUILD，经构建锁与 runner）

```sh
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make BUILD=/var/tmp/lv-mps-gate v111-test'
```

结果：**exit 0**；完整日志 `/var/tmp/lv-mps-gate-test.log`。关键行：

```text
[v111] contract check
[contract-check] PASS: 80 checks (contract helpers only; no mechanism claimed)
[v111] header self-containment check
[headers] PASS: 19 public headers compile standalone (C17, -Werror)
PASS unit/cell_core_test exit=0 (31ms)
PASS unit/fault_log_test exit=0 (27ms)
PASS unit/gate_admit_test exit=0 (61ms)
PASS unit/gate_finish_test exit=0 (39ms)
PASS unit/gate_concurrency_test exit=0 (20ms)
... (fp/boot 其余 unit 亦 PASS；image_rules 首轮曾由 m0-boot 修复后 PASS)
PASS negative/neg_cell_mode_escalation exit=1 reason=E_OUT_OF_SCOPE side_effect=0
PASS negative/neg_fault_full exit=1 reason=E_ARENA_FULL side_effect=0
PASS negative/neg_gate_hook_deny exit=1 reason=E_OUT_OF_SCOPE side_effect=0
PASS negative/neg_gate_mode_laundering exit=1 reason=E_OUT_OF_SCOPE side_effect=0
PASS negative/neg_gate_quota_exhausted exit=1 reason=E_POOL_FULL side_effect=0
PASS negative/neg_gate_strict_hot exit=1 reason=E_NOT_READY side_effect=0
PASS adversarial/adv_cell_destroy_race exit=0 (45ms)
PASS adversarial/adv_fault_concurrent_overflow exit=0 (17ms)
PASS adversarial/adv_gate_commit_revalidation exit=0 (10ms)
[run-v111-tests.py] summary suites=unit:15/15,negative:13/13,adversarial:7/7 total=35 passed=35 failed=0
MAKE_EXIT=0
```

### 4.2 直编严格 flags（真实 fp + contract，不经 Makefile；验证本 lane 独立可构建）

命令（等价于 `cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -Isrc/v111 -Itests/v111`；脚本 `.tmp/gate-test.sh`，不交付）：

```sh
# 先编 src/v111/fp/*.c src/v111/abi/contract.c src/v111/kernel/cell/*.c，再链接并运行下列 14 个二进制
wsl.exe -d Ubuntu -- bash /mnt/c/Users/xingg/Desktop/lv-MPS/.tmp/gate-final.sh
```

结果（**exit 0**；日志 `/var/tmp/lv-mps-gate-direct.log`）：

| 用例 | 输出 | 退出码 |
|---|---|---:|
| `cell_core_test` | `PASS cell_core_test: 285 checks` | 0 |
| `fault_log_test` | `PASS fault_log_test: 808 checks` | 0 |
| `gate_admit_test` | `PASS gate_admit_test: 641 checks` | 0 |
| `gate_finish_test` | `PASS gate_finish_test: 232 checks` | 0 |
| `gate_concurrency_test` | `PASS gate_concurrency_test: 837 checks` | 0 |
| `neg_gate_mode_laundering` | `LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0` | 1 |
| `neg_gate_hook_deny` | `LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0` | 1 |
| `neg_gate_quota_exhausted` | `LVMPS-NEG-RESULT exit=1 reason=E_POOL_FULL side_effect=0` | 1 |
| `neg_gate_strict_hot` | `LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0` | 1 |
| `neg_fault_full` | `LVMPS-NEG-RESULT exit=1 reason=E_ARENA_FULL side_effect=0` | 1 |
| `neg_cell_mode_escalation` | `LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0` | 1 |
| `adv_gate_commit_revalidation` | `PASS adv_gate_commit_revalidation: 662 checks` | 0 |
| `adv_fault_concurrent_overflow` | `PASS adv_fault_concurrent_overflow: 966 checks` | 0 |
| `adv_cell_destroy_race` | `PASS adv_cell_destroy_race: 655 checks` | 0 |

合计：单元 2803 checks，对抗 2283 checks，负例 6（均按协议精确拒绝码/零副作用/前后状态），全部 PASS。

### 4.3 其他检查

| 命令 | 退出码 | 结果 |
|---|---:|---|
| `make check-ascii` | 0 | `OK ascii: 45 files (Makefile, scripts, include/lvmps/*.h, src/v111/**/*.c, tests/v111/harness)` |
| `git diff --check -- <lane paths>` | 0 | 无空白错误（新文件为 untracked；逐文件 ASCII 检查仅 README 中文，符合仓库约定） |
| `nm -g --defined-only` | 0 | 导出仅公共 API + 3 个 `lvmps_cell_internal_*`（见 §1） |

说明：首轮 `make v111-test` 曾 34/35（唯一失败 `unit/image_rules`，属 m0-boot 写区；已通知 m0-boot）；m0-boot 修复后重跑 35/35。

## 5. 契约解释点（需 lead / 独立验证对齐；均未改冻结头）

1. **children 计数/列表含已 DESTROYED 子项**：依据 `cell.h` “no non-terminal children” 的措辞，注册表保留历史子项；`DESTROYED` 守卫单独要求无未终态子代。根列表同理列出仍占槽的已销毁根。若独立验证期望“仅存活子项”，属契约口径变更，请 lead 裁定（改动仅在 `cell_core.c` 的两处匹配条件）。
2. **`control_gen`**：初始为 1；M0 无交接/元进程重建入口，不递增；非零可观察。
3. **拒绝事实的 `mode`**：记请求尝试模式（非受限能力入受限域 → `UNRESTRICTED`），与“将发生什么”一致；若需记 actor 模式可调整。
4. **UNKNOWN 事实 disposition**：`default_disposition=actual_disposition=LV_FAULT_DISPOSITION_REPORT`（`lv_fault_disposition` 无“待定”枚举值；`commit_ref=ticket_id` 关联票据；`fallback_used=0`；非 CRITICAL）。
5. **finish 报告等价性**：比较 outcome/flags/target_status/disposition_ref 与 evidence 的 kind/version/flags/reserved/len + 按字节重算的 FNV-1a digest（忽略调用方传入 digest；相同字节即同报告）。超过 256B 的 evidence 仍完整参与 digest 比较；仅 UNKNOWN 事实的证据截断到 256B。
6. **`max_tickets` 为总票据容量**（outstanding + tombstone）；M0 tombstone 不回收，因此总成功准入次数上限为 `max_tickets`；`finish` 仍可对已结算票据幂等/冲突判定。
7. **非 required 的已注册 hook 仍被评估**；按注册顺序，首个非 LEGAL/非 OK 立即失败关闭；未继续调用后续 hook（slow hook 计数只计实际调用）。
8. **结构性非法（valid actor 但 op/mode/effect/flags 非法）也追加 BLOCKED 事实**（reason=`INTERNAL`）；actor 非法/缺失不追加。
9. **`gate_add_hook` 之后不可再加**：任何一次 `admit` 调用（即使因参数/期限/拒绝失败）都置 `admission_started`；`set_versions` 在 admission 开始后仍允许（hook 内改版本测试依赖此点，提交点复核拒绝）。
10. **fault 日志为 M0 内存日志**：无 flush/reopen/持久化（属 M6a `kplug.faults`）；`lvmps_fault_find(0)` 返回 `E_STALE_HANDLE`。
11. **`lvmps_cell_internal_*` 符号可见**：静态库中导出但不在公共头；若后续要求符号级隐藏（`-fvisibility=hidden` + 显式导出）需 L0 构建口径配合，当前未改 Makefile。
12. **error code 22/50**：22 仅由版本复核产生；50（深度）本 lane 不使用（重入无深度上限，M0 以单次调用链为界；深度限制可后续在门内加计数器并以 `E_DEPTH_EXCEEDED` 具名失败）。

## 6. 未完成 / 未覆盖 / 风险

1. **独立验证未执行**：本报告是实施方自测；M0 出口与 MPS-16/17/18/29/30/35/44/50/52 是否通过由 m0-verifier/lead 判定。独立 probe §10.2 关注的 `admit/invoke/finish` 真实 ABI 项均可用；若其 `probe` 对 children/UNKNOWN disposition 等有不同口径，按 §5 对齐。
2. **M0 范围外**：持久化故障事实/完整故障记录版本/处置插件（M6a）；授权/类型/检查插件真实绑定（M1/M4）；模式授予与非受限域（M4，本实现默认拒绝）；跨进程门/远程票据（M6c/M8）；性能分位、热路径可达图/禁入符号（MPS-17 完整验收，本实现未做性能采样）；崩溃/断电切面。
3. **门重入深度**：未实现 `E_DEPTH_EXCEEDED` 限额；恶意无限递归重入由调用方/栈限制兜底，属 M0 已知边界（§5.12）。票据容量与配额可限制并发但不限制递归深度。
4. **finish 无效报告导致票据悬挂**：若回调给出非法 outcome（如 99），`invoke` 返回 `E_INTERNAL`、票据保持 outstanding（在途不释放，诚实不伪造完成）；该票据句柄不返回给调用方，调用方只能经外部重置/销毁路径（Cell FAILED 后仍可结算但需正确报告）收尾。此为契约“finish 错误返回”的直接后果，属已知边界。
5. **回归与并发压力**：单机多核（12 核）短时并发测试（8 线程、40 轮等）；未跑 TSan/ASan（构建口径未含，且与其他 lane 共用 BUILD 风险）；未做超大规模 `max_cells/max_tickets` 压测。
6. **证据落盘位置**：完整日志在 `/var/tmp/lv-mps-gate-test.log`、`/var/tmp/lv-mps-gate-direct.log`（WSL ext4，重启可能丢失）；本报告已固化关键行与退出码，可复跑命令见 §7。
7. **并行 lane 依赖**：测试链接真实 `src/v111/fp/*.c`、`src/v111/abi/contract.c` 及同 BUILD 构建的全量 v111 库；若 fp/boot 后续改动导致构建失败，需重跑确认。首轮 `image_rules` 失败即为他 lane 并发修复中的瞬态，现已 PASS。

## 7. 复跑命令

```sh
# 在 WSL Ubuntu、仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 BUILD；经构建锁
make BUILD=/var/tmp/lv-mps-gate v111-test        # 全量：contract/headers + 35 测试（本 lane 14 项）
make BUILD=/var/tmp/lv-mps-gate v111-unit        # 仅单元套件
make BUILD=/var/tmp/lv-mps-gate v111-negative    # 仅负例（LVMPS-NEG 协议）
make BUILD=/var/tmp/lv-mps-gate v111-adversarial # 仅对抗
make check-ascii
```

直编复现（可选；不经 Makefile）：按 §4.2 的严格 flags 编译 `src/v111/fp/*.c`、`src/v111/abi/contract.c`、`src/v111/kernel/cell/*.c` 为对象，再以 `-Iinclude -Isrc/v111 -Itests/v111` 链接 `tests/v111/unit/{cell_core_test,fault_log_test,gate_admit_test,gate_finish_test,gate_concurrency_test}.c`、`tests/v111/negative/neg_{gate_mode_laundering,gate_hook_deny,gate_quota_exhausted,gate_strict_hot,fault_full,cell_mode_escalation}.c`、`tests/v111/adversarial/adv_{gate_commit_revalidation,fault_concurrent_overflow,cell_destroy_race}.c` 并运行。

## 8. 交付清单

- 实现：`src/v111/kernel/cell/cell_core.c`、`fault_log.c`、`gate.c`；`src/v111/internal/cell/cell_internal.h`；`src/v111/kernel/cell/README.md`。
- 测试：`tests/v111/unit/{cell_core_test,fault_log_test,gate_admit_test,gate_finish_test,gate_concurrency_test}.c`、`gate_test_common.h`；`tests/v111/negative/neg_gate_support.h` + 6 个 `neg_*.c`；`tests/v111/adversarial/adv_*.c` 3 个。
- 报告：本文件。
- 未提交（按规则不 `git commit/push`）；临时脚本位于 `.tmp/`（不入库）。

# src/v111/kernel/cell/ — CellCore / 最小故障日志 / 调用门（M0.A2 已实现）

- **状态**：M0.A2 真实实现已落盘（无桩、无静默降级）；WSL 实跑单元/负例/对抗测试通过（证据见 `audit/implementation/v111-m0-gate-report.md`）。
- **归属 lane**：A（task-13，m0-gate）。写区：`src/v111/kernel/cell/**`、`src/v111/internal/cell/**`、`tests/v111/unit/{cell,gate,fault}_*`、`tests/v111/negative/neg_gate_*|neg_fault_*|neg_cell_*`、`tests/v111/adversarial/adv_gate_*|adv_fault_*|adv_cell_*`。
- **公共契约**（冻结，只读）：`kernel/cell.h`、`kernel/fault.h`、`kernel/gate.h`；实现只包含 `include/lvmps/` 公共头，内部头在 `src/v111/internal/cell/cell_internal.h`。

## 文件

| 文件 | 内容 |
|---|---|
| `cell_core.c` | CellCore：固定槽表 + 每核互斥；`create/add/transition/get/children`；8 态守卫与允许边、父子关系、M0 仅受限模式、配额/在途计数、只读快照。内部准入钩子（仅供 gate）：`lvmps_cell_internal_check_admit/reserve/release`（祖先链 RUNNING 校验 + 原子预留/结算释放）。 |
| `fault_log.c` | 最小故障日志：arena 内固定记录数组 + 证据区；`create/emit/count/get/find`；append-only、无删除/清空/覆盖 API；`capacity/reserved` 槽位；证据有界拷贝（<=256B，digest 重算）；并发互斥线性化。 |
| `gate.c` | 调用门：`create/add_hook/set_versions/get_versions/op_id/admit/finish/invoke/stats`；版本/代际复核、配额/在途预留、一次性票据（全字段参与校验）、tombstone 幂等/冲突、UNKNOWN 事实、拒绝零回调 + BLOCKED 事实、严格热路径拒绝 slow hook、错误映射。 |
| `src/v111/internal/cell/cell_internal.h` | 门对 CellCore 的四个内部入口声明 + 共享 diag 初始化（不进入公共 ABI）。 |

## 实现要点（与冻结头一致）

- **CellCore 8 态**：允许边严格按 `cell.h`；`DESTROYED` 吸收（任何到 `DESTROYED` 之外的请求 → `E_DESTROYED`）；非法边 → `E_NOT_READY`；`DESTROYED` 目标额外要求零在途/预留且无未终态（非 `DESTROYED`）子代，否则 `E_DRAINING`。`FAILED` 子代仍属非终态。
- **父子**：子创建要求父 `READY/RUNNING`；父 `DRAINING/DRAINED` → `E_DRAINING`；父 `DESTROYED/FAILED` → `E_DESTROYED`；父 `CREATED/LOADING` → `E_NOT_READY`。M0 只接受受限域；父受限不能产生非受限子；`UNRESTRICTED` 请求 → `E_OUT_OF_SCOPE`。
- **容量/复用**：槽表在 create 时从 arena 一次性分配，add 不分配；满 → `E_ARENA_FULL`。`DESTROYED` 槽可复用，`generation` 严格递增、`instance` 递增且旧 ID 永久 stale（ABA）。
- **children 语义**：`children()` 与 `lv_cell_info.children` 统计并列出注册表中所有直接子项（含已 `DESTROYED` 的历史子项）；`DESTROYED` 守卫单独要求“无非终态子代”。根列表（parent 全零）同理含仍占槽的已销毁根。
- **祖先停止**：`internal_check_admit/reserve` 从 actor 沿父链逐级检查，全部 `RUNNING` 才通过；任一祖先 `DRAINING/DRAINED` → `E_DRAINING`，`DESTROYED/FAILED` → `E_DESTROYED`，`CREATED/LOADING/READY` → `E_NOT_READY`（先看 actor 自身再看祖先）。
- **故障日志**：每次成功 emit 分配非零递增 `fault_id`、`boot_generation`、`occurred_at`；证据拷贝到日志自有存储（`<= LVMPS_FAULT_EVIDENCE_MAX`；超长/空指针/非法字段 → `E_INTERNAL` 且不追加，调用方记录不变）；满（非关键限 `C-R`，关键可用全部 `C`）→ `E_ARENA_FULL` + `LV_REASON_FAULT_LOG_FULL`，旧记录逐字节不变。
- **调用门流水线**：结构校验 → actor/祖先存活 → 版本绑定（未安装/不完整 → `E_NOT_READY`；service/binding/task 代不符 → `E_STALE_HANDLE/BINDING_STALE`；view/type/auth/constraint/disposal 版本不符 → `E_CONSTRAINT_CHANGED/VERSION_MISMATCH`）→ 期限（boot 代不符或 `now >= deadline` → `E_LEASE_EXPIRED`）→ 目标句柄解析/类型/模式（无模式洗白）→ effect/disposal 与必需 hook 存在性（`E_NOT_READY/DISPOSAL_UNAVAILABLE`，必需 hook 缺失 → `E_UNJUDGED`）→ hooks（锁外；严格热路径先扫描 slow hook，发现即 `E_NOT_READY/SLOW_PATH_DISALLOWED` 且不调用任何 hook）→ 提交临界区（gate 锁内复核版本/期限/目标/effect+hook、票据容量、CellCore 原子预留、签发票据）→ 锁外目标回调 → finish 结算。
- **锁与重入**：gate 锁只保护票据表/版本绑定/计数器；提交与结算时持 gate 锁再取 CellCore 锁（固定顺序 gate → cell；CellCore 不回调 gate）。hook 与 target 回调期间不持任何 gate 锁，允许重入（新票据/新线性化点）；hook 内改版本/停 Cell/退役目标都会在提交点被复核拒绝。
- **票据**：`lv_ticket` 全字段参与校验（任一字段被改 → `E_STALE_HANDLE`）；票据表为 outstanding + settled tombstone，`max_tickets` 计两者总和，耗尽 → `E_POOL_FULL`。finish 首次结算释放预留/在途并保存报告；同票同报告 → `LV_OK` 幂等（不双释放、不重复计数/记账）；同票异报告 → `E_TYPE_MISMATCH/FINISH_CONFLICT`；过期票据仍可结算（结算不续权）；actor 处于 `DRAINING/DRAINED/FAILED` 时仍可结算。
- **UNKNOWN**：首次以 `LV_FINISH_UNKNOWN` 结算时追加 phase=`UNKNOWN`、reason=`UNKNOWN_OUTCOME`、`commit_ref=ticket_id` 的事实（default/actual disposition=`REPORT`；证据超 256B 截断到 256B），并释放预留；日志满时结算仍完成，`out_diag` 置 `LV_DIAG_FLAG_FAULT_UNRECORDED` 且 `stats.fault_emit_failures` 递增；幂等重复不再追加/重试。
- **拒绝事实**：任何带合法 subject cell ID 的拒绝（含结构性 `E_INTERNAL`）追加 phase=`BLOCKED`、disposition=`BLOCK` 的事实，`reason` 同 `out_diag`，`mode` 记请求尝试的模式；日志满时拒绝仍失败关闭（返回原拒绝码），`out_diag.flags |= FAULT_UNRECORDED`，`stats.fault_emit_failures` 递增。
- **invoke**：admit 失败 → 不调用 target，`out_report` 清零（outcome=`NOT_PERFORMED`）；成功 → 报告预置 outcome=`UNKNOWN`、target_status=`LV_OK`，回调后可显式设置；返回值：finish 失败 → finish 错误，否则 target 错误，否则 `LV_OK`；`out_report` 始终保留观察到的报告。
- **错误码**：严格使用闭集；`22` 仅由版本复核（`E_CONSTRAINT_CHANGED`）发出；`50`（深度）M0 未使用。

## 契约解释点（供 lead / 独立验证对齐；不改语义，仅记录口径）

1. `children`/children() 含已销毁子项（见上）；若独立验证要求“仅存活子项”，需 lead 裁定并走契约变更。
2. `control_gen` 初始为 1，M0 无交接/重建入口，不递增。
3. 拒绝事实的 `mode` 记请求尝试模式（如非受限能力入受限域记 `UNRESTRICTED`）；UNKNOWN 事实 disposition 记 `REPORT`（无“待定”枚举值）。
4. finish 报告等价性：比较 outcome/flags/target_status/disposition_ref 与 evidence 的 kind/version/flags/reserved/len 及按字节重算的 FNV-1a digest（忽略调用方传入的 digest；相同字节即同报告）。
5. `max_tickets` 为总票据（outstanding + tombstone）容量，M0 tombstone 不回收。
6. 已注册但非 required 的 hook 仍被评估（注册即有约束力）；按注册顺序，首个非 LEGAL/非 OK 的 hook 立即失败关闭。
7. 结构性非法（valid actor 但 op/mode/effect 非法）也追加 BLOCKED 事实；actor 非法/缺失时不追加。
8. 故障日志为 arena 内存日志（M0），无持久化/重开；持久化/上报属 M6a。

## 测试与证据

- 单元：`tests/v111/unit/cell_core_test.c`（285 checks）、`fault_log_test.c`（808）、`gate_admit_test.c`（641）、`gate_finish_test.c`（232）、`gate_concurrency_test.c`（837）；共享辅助 `gate_test_common.h`。
- 负例（LVMPS-NEG 协议）：`neg_gate_mode_laundering.c`、`neg_gate_hook_deny.c`、`neg_gate_quota_exhausted.c`、`neg_gate_strict_hot.c`、`neg_fault_full.c`、`neg_cell_mode_escalation.c`（辅助 `neg_gate_support.h`）。
- 对抗：`adv_gate_commit_revalidation.c`（hook 改版本/退役目标/停 Cell/配额屏障 40+20+16 轮）、`adv_fault_concurrent_overflow.c`（8 线程×16 次写 37 槽 + 并发读，3 轮）、`adv_cell_destroy_race.c`（父子销毁竞态 40 轮 + 顺序守卫）。
- 完整运行与退出码见 `audit/implementation/v111-m0-gate-report.md`。

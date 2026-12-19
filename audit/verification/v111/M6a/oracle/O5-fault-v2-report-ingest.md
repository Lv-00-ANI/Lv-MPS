# Oracle O5 — 完整故障 v2：全字段、默认动作表、append-only、报告/flush、最小投影

关联：MPS-07 / MPS-08 / MPS-15 / MPS-38 / MPS-52 / MPS-53 / MPS-54 的 M6a 切片。
依据：D13 §8.7、§9.5、§10.3、§12.5；P-013 D3/D7；T5 MPS-52/54；M6a 契约评审 D-3（M0 gate 最小记录不得冒充全字段；M6a 通过 emit 产生全字段事实；仅最小记录投影标 MINIMAL_PROJECTION）、L0-M6a-01（事实满 FAULT_LOG_FULL，审计满 CAPACITY）；冻结 `kernel/fault.h`（v2 字段/默认表文字/报告策略/错误映射）、`kernel/store.h`、`plugin/disposal.h`。探针：M6a-P05。

## 规则（oracle）

1. **全字段 emit**（store 可用，策略 required_durability=AT2）：`LV_OK`；服务赋 fault_id≠0、record_version=2、boot_generation=now.boot_generation、occurred_at.boot_generation=当前 boot 且 occurred_at.ns≠0（occurred_wall 可非零）；调用方提供的全字段原样保留：mode/phase/reason/category/effect_state/default_action/actual_action/fallback_used、subject/domain/task、execution_generation、op、commit_ref、boundary_ref、rule_ref、type_id/version/content_hash、checker_id_hash/version/flags、constraint_view_id/version、auth_ref/effect_ref/disposal_ref/outbox_ref/pending_ref、affected_inflight/outbox/pending、disposition_plugin_id_hash/version/path/api、component_id_hash/version；evidence：len/digest 正确、data 被复制（≠调用方指针）且字节相等；detail：被复制（≠调用方指针、NUL 终止、内容一致）、detail_hash=FNV(detail)；report_state=PERSISTED、report_required=AT2、report_durability≥AT2、report_op≠0、无 REPORT_UNRECORDED、无 MINIMAL_PROJECTION。重读 `find_fact` 得同一事实（fault_id/category/default_action/detail/evidence.digest 一致）。
2. **默认动作表**（`default_action(category,mode,phase)` 纯查询；oracle 由 fault.h 文字独立转写）：
   - 遍历 16 个内核类别位 + 用户位(1<<20)，phase∈{BLOCKED(1),EFFECTIVE(2),UNKNOWN(3),BYPASS(4)}，mode∈{RESTRICTED,UNRESTRICTED}；期望：
     * KERNEL_COMPONENT→RECOVER；METAPROCESS→REBUILD（所有 phase，优先级先于其它）；
     * BLOCKED：AUTH_UNAVAILABLE/CHECKER_UNAVAILABLE/STORAGE_DEGRADED→FAIL_CLOSED；LIFECYCLE→TERMINATE；HANDOVER→PENDING；其余（含 DISPOSAL_PLUGIN_FAILED、用户类、未知位）→BLOCK；
     * EFFECTIVE/BYPASS：其余→ISOLATE；UNKNOWN：其余→PENDING；
     * mode 不放宽表。
   - 任一类/相位/模式不符 → 该 phase 检查失败（4 条按 phase 汇总，覆盖 2 mode×17 类）。
   - `default_action` invalid phase 0 / category 0 → `LV_E_INTERNAL/LV_REASON_INTERNAL/fault.args`。
3. **emit 校验**（失败零追加）：BLOCKED + effect OCCURRED → `LV_E_INTERNAL/INTERNAL/fault.args`；EFFECTIVE + effect NO → 同；default_action 与表不符 → 同；fallback_used=1 且 actual≠default → 同；related_fault_id 不存在 → 同；类别 0/未知 flag/非法 reason/record_version≠2/超长 detail 等按头同样 args。失败的 emit 不改变事实计数（只计成功者）。
4. **append-only 审计**：`append_audit`（evidence/detail/source）→ `LV_OK`、audit_id≠0、fault_id 一致、sequence 较前一次递增、boot_generation 当前；`list_audit(fid)` 第 1 条 kind=DETECTED、sequence 严格递增；未知 fault id → `LV_E_STALE_HANDLE/LV_REASON_HANDLE_STALE/fault.unknown`；`report_status` 未知 id 同（V-M6a-01 裁定后；实现已修）。追加审计后事实字段不变、事实数不减（无删除/覆盖）；EXTERNAL_QUEUED 审计（report_state=EXTERNAL_QUEUED、outbox_ref≠0）→ report_status external_queued=1、state=EXTERNAL_QUEUED、outbox_ref 回显、persisted=0；EXTERNAL_RESULT + EXTERNAL_CONFIRMED → external_confirmed=1、state=EXTERNAL_CONFIRMED。
5. **disposition→action 辅助**：`lvmps_fault_action_from_disposition`：NONE→NONE、BLOCK→BLOCK、TERMINATE→TERMINATE、REPORT→REPORT、RECOVER→RECOVER、其它→NONE。
6. **无 store 的报告策略**：emit 成功（事实在内存）但 report_state=UNRECORDED、flags 含 REPORT_UNRECORDED；report_status：persisted=0、state UNRECORDED、required=AT2；`flush_reports` → `LV_E_NOT_READY/LV_REASON_NOT_READY/fault.report_unrecorded`、persisted=0、attempted≤batch_limit(1)、pending≥1；绝不 LV_OK+persisted=0 冒充成功。
7. **容量**：max_facts=2 的服务 emit 2 条成功后第 3 条 → `LV_E_ARENA_FULL`、detail fault.capacity、reason=FAULT_LOG_FULL 或 CAPACITY（L0-M6a-01 接受事实满 FAULT_LOG_FULL / 审计满 CAPACITY）、out.fault_id=0，既有事实数仍 2（不覆盖/不回收）；审计满（若发生）→ E_ARENA_FULL + CAPACITY + fault.capacity，不覆盖。
8. **ingest_minimal（D-3）**：用 `lvmps_fault_log_create` + `lvmps_fault_emit` 构造 2 条 M0 最小记录（BLOCKED/BLOCK disposition；EFFECTIVE/REPORT disposition）；`ingest_minimal(fx.faults, log, &ingested, &diag)` → `LV_OK`、ingested=2、事实数=2；每条 flags 含 MINIMAL_PROJECTION，fault_id 保留（=M0 id），无法提供的全字段为 0（type_id/type_content_hash/checker_id_hash/constraint_view_id=0），detail="minimal_projection"，domain=subject、task=0；effect_state 按 phase 派生（BLOCKED→NO，EFFECTIVE→OCCURRED）；default_action=表(category,mode,phase)；EFFECTIVE 投影 category 含 BYPASS，actual_action=disposition→action 映射（REPORT→REPORT）；再次 ingest → ingested=0、事实数仍 2（按 fault_id 幂等）；NULL log → `LV_E_INTERNAL/INTERNAL/fault.args`。
9. **D-3 区分**：全字段 emit 的事实不带 MINIMAL_PROJECTION；最小投影事实带 flag 且缺字段为 0，不得宣称 MPS-52 全字段已由 M0 gate-origin 提供。

## 负例与反例（必须出现）

- 阻断阶段带 occurred effect；生效/旁路记成正常阻断；默认动作表被 mode/插件放宽；事实被审计/删除/覆盖；报告失败仍称 PERSISTED/flush LV_OK；容量满覆盖旧事实；最小投影被当全字段；repeat ingest 重复导入。

## 歧义/裁定

- 事实表满的 reason：实现返回 LV_REASON_FAULT_LOG_FULL（detail fault.capacity）；头文字原写 LV_REASON_CAPACITY。lead 裁定 L0-M6a-01 接受与 M0 对齐并更新注释；oracle 接受 FAULT_LOG_FULL 或 CAPACITY。
- report_status 未知 fault：冻结头映射为 E_STALE_HANDLE/HANDLE_STALE/fault.unknown；V-M6a-01 已按头修并复跑。
- `flush_reports` 的 attempted/batch 语义按头：每次调用受 policy.batch_limit 与 max_pending 限定；探针只断言 attempted≤batch_limit、persisted=0、NOT_READY、pending≥1。

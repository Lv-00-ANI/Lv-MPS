# O7 待定账本、2x2 只读探测、外部回填、对账与责任移交（M6b-P07）

| 项 | 内容 |
|---|---|
| 条款 | D13 §12.3（恢复判定/2x2/故障切面）、§12.4（待定清单/对账/归档）、§12.5（outbox 责任）；P-013 D7；T5 MPS-15/54/12；kernel/recovery.h（lv_pending_item、lv_recovery_probe、lv_recovery_backfill、lv_recovery_transfer、lv_reconcile_finding） |
| 观察面 | run 输入的 pending[] 与 probes[]、返回的 report 计数/状态/next_responsible、list_pending（含 action/resolution/responsible/handover_ref）、backfill 返回与冲突隔离、transfer 返回与 flags、list_reconcile、持久账本重开后可查、外部 provider 调用次数/入参（只读契约） |
| 独立生成 | 2x2 枚举（可查/幂等 × 探测结果）；独立探测 provider 记录调用并返回约定 outcome；回填序列（幂等/冲突/未知/批原子）；对账四类构造；移交正负例 |

## 独立预期

### T1 2x2 决策与只读探测
- 探测 provider：探针实现只读 provider（记录调用次数、入参 op/task/execution_generation/resource_ref/expected_version/query_basis；不修改日志；不取得执行权限）；可返回 NOT_HAPPENED/COMPLETED/PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE，或返回 E_OUT_OF_SCOPE/probe.not_handled（拒答→尝试下一个），或其他非 OK（→按 EVIDENCE_UNAVAILABLE，不当作未发生）。全部拒答 → EVIDENCE_UNAVAILABLE（非“未发生”）。
- 2x2 矩阵（对每个 pending 项按可查性/幂等性及探测结果判定动作/状态，任何非确认/非“未发生”均不能关闭为完成）：
  1. 可查+幂等 → 调探测；NOT_HAPPENED → action=NOT_PERFORMED（可结清为未发生，不是“完成”；confirmed 不计或按头约定）；COMPLETED → CONFIRMED；PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE → AWAIT_EVIDENCE（保持 pending，不 COMPLETE）。
  2. 可查+非幂等 → 先查；COMPLETED → CONFIRMED；NOT_HAPPENED → NOT_PERFORMED（或按配置，不重放）；PARTIAL → 保持 pending（不自动前滚/撤回，不重放）；INDETERMINATE/EVIDENCE_UNAVAILABLE → AWAIT_EVIDENCE。
  3. 不可查+幂等 → 仅记下一步（REPLAY_REAUTH：幂等范围+有效去重键，且须**重新授权**；恢复器**不**重放）；不得 CONFIRMED/COMPLETED；保持 pending（skip/handover 亦不完成）。
  4. 不可查+非幂等 → 待定；默认 SKIP_PENDING 或 HANDOVER（跳过≠完成）；保持 pending/skipped，绝不 COMPLETE。
- 可查但暂不可达（EVIDENCE_UNAVAILABLE）≠永久不可查、≠未执行：保持 pending（AWAIT_EVIDENCE），不跳过/不完成、不当作“未发生”。
- 探测只读：provider 观察不到任何日志/结构修改；调用期间无结构提交；不得传授权/句柄；不得因探测而签发授权（报告 NO_TASK_AUTH_GRANTED）。
- 探测调用次数：每个可查 pending 项至少调用一次（或按实现去重）；不可查项不得被“查询成功”；provider 拒答时尝试下一 provider（≤probe_count）。

### T2 待定账本合并与持久化
- 输入 pending[]（op 非零、execution_generation、block_reason、resolution 初 UNKNOWN、target_ref/expected_version、responsible 等）与恢复持久账本合并：同 op 相同字段（幂等重复）合并为一条；同 op 冲突（不同 target/version/内容）→ 隔离并报告（pending 保留/不互相覆盖）；无输入时 run 后 list_pending 仍含未解决条目。
- 报告计数：pending 数≥未解决条目；skipped 为其中被跳过的（skipped≤pending）；confirmed 为已确认/已证明未发生（按实现口径）；residual 为残留；unresolved>0 → 非 COMPLETE、run 返回非 LV_OK（E_NOT_READY/UNKNOWN_OUTCOME 或头表 recovery.pending/skipped/residual）。
- 持久化：账本写入日志（journal）；run 后 close 恢复句柄、重开同一 store/root、打开新恢复句柄并 list_pending 可读到未解决条目（op/action/resolution/responsible/next_responsible/evidence 保留）；重开不复活已解决项为 pending。
- 账本持久化失败：若 store 只读/耐久不足/故障注入使账本写失败 → recovery 失败关闭（非 LV_OK、不报 COMPLETE）；不得“已解决但未持久却报完成”；失败后原待定仍在（按可观察面）。
- 不自行重放/不执行原操作：探针记录无外部效果（无 provider 以外的发送/写）；恢复器不调用重放/补偿执行（仅记录下一步）。

### T3 外部回填（backfill）
- 合法回填：COMMITTED 或 ROLLED_BACK，带 source/evidence；对已知 pending（op/task/execution_generation/target_ref/expected_version 一致）→ LV_OK；accepted 计数；该条目 resolution 变为对应值、不再 pending（后续 run → COMPLETE，若其它项均已解决）；重复相同回填（同 resolution+evidence）→ 幂等（idempotent 计数、accepted 不重复、账本不重复追加/不冲突）；结果 flags 不含 CONFLICT_ISOLATED。
- ROLLED_BACK 语义：resolution=ROLLED_BACK（外部已补偿/撤回），**绝不**被记录/报告为“原动作从未发生”（不得把 resolution 改成“未发生”/action=NOT_PERFORMED 或文字/证据改写成未发生；仅表示已补偿；后续 run 中该条目为已解决但语义仍是 rolled_back）。
- 整批原子校验：批中任一条 op 未知、target_ref/expected_version/execution_generation 与 pending 不符、resolution=UNKNOWN/非法 → `E_OUT_OF_SCOPE/recovery.backfill_unknown`（或头表映射），**整批零变更**（同批中原本合法的记录也不应用）。
- 冲突：对已解决条目再回填不同 resolution 或不同 evidence → `LV_E_TYPE_MISMATCH/VERSION_MISMATCH/recovery.backfill_conflict`；flags 含 CONFLICT_ISOLATED；conflicted 计数；原 resolution/证据保持（被隔离不被覆盖）；同批一致记录仍应用（按头）；first_conflict_op 正确。
- 批内重复：同批同 op 同 resolution/evidence 一致 → 幂等；同批同 op 冲突 → 冲突处理（不被静默覆盖）。
- 缺 pending/空批/坏参数 → 头表映射（args/unknown），零副作用。

### T4 结构-日志对账（四类观察）
构造 lv_recovery_txn_observation（flags 组合）并检查 list_reconcile 输出的 finding（case/disposition/flags/op/字段）与报告计数：
- 有意图无提交（HAS_INTENT，无 HAS_COMMIT）：case=INTENT_WITHOUT_COMMIT，disposition=VERIFY_TXN，flags OPEN（未提供 RESOLVED）；**不得**仅凭缺声明判“未执行”/结清；影响 COMPLETE。
- 有提交缺结果（HAS_COMMIT+HAS_INTENT，无 HAS_RESULT）：case=COMMIT_WITHOUT_RESULT，disposition=RECORD_RESULT（核对归属/写集/内容，不重复提交）；OPEN 阻止 COMPLETE。
- 结果引用缺失（HAS_RESULT + REF_MISSING 或引用不存在）：case=RESULT_REF_MISSING，disposition=BLOCK_WRITES，flags BLOCKS_WRITES|OPEN；受影响写入须被阻断（观察：报告/标志；恢复不得继续相关写）；不重复提交。
- 两侧摘要不一致（HAS_INTENT+HAS_COMMIT+HAS_RESULT 且 write_set_digest≠actual_digest，非空）：case=DIGEST_MISMATCH，disposition=ISOLATE，flags ISOLATED|OPEN；state=ISOLATED（或头表），不 COMPLETE。
- 已解决（观察带 RESOLVED 且有证据）：finding flags RESOLVED、非 OPEN；报告 reconcile_open 不计该条；无其它未结项时可 COMPLETE；disposition 仍反映处理类别。
- 计数：reconcile_findings==list_reconcile 总数；四类计数各自准确；reconcile_open==flags OPEN 的条数；任何 open>0 → 不 COMPLETE、非 LV_OK；恢复不写结构提交（run 前后 git head 不变）；不得以“缺声明”自行前滚/补偿。
- 一致性观察（无不一致）不产生 OPEN finding。

### T5 责任移交（transfer）
- 正例：存在待定项（scope 内，op 集合或 op_count==0 全部）；new_control_generation > old_control_generation；receiver 接受证据（acceptance_ref 非空或 takeover_evidence.len>0）→ LV_OK；flags 含 ACCEPTED、OLD_LOST_WRITE；transferred 计数>0；handover_ref 非零；每个被移交项 list_pending 中 responsible/next 记录为新责任方、handover_ref=结果值、保留接管证据（evidence 可观察）；remaining 为未移交数；持久化（重开后可查）；原待定/证据不丢；不转移任务授权/资源/效果所有权/内核绑定（无此类 API；静态/行为观察）；不签发授权。
- 未确认：无 acceptance_ref 且 takeover_evidence.len==0 → 拒绝（`recovery.handover_unconfirmed`，E_NOT_READY/NOT_READY 或头表），零变更（旧责任保留、handover_ref 不变、无新证据）。
- 代际/范围：new<=old → 拒绝（handover_unconfirmed 或 writers_not_isolated/handover）；未知 op（显式 ops 含不存在项）→ `E_OUT_OF_SCOPE/recovery.handover_unknown_op`，整次零变更（不部分移交）；空移交（op_count==0 且无待定/已全部移交）→ 拒绝/零变更（按头）。
- 失败前失败保持旧责任：账本持久化失败/只读 → 非 LV_OK；旧 responsible/items 不变（不得半移交）。
- 移交后旧方失权：概念上由恢复账本记录；本切片观察移交后项 handover_ref 非零、responsible 为新方，且再次由旧方对同一项回填？按实现/头验证是否拒绝（若实现提供约束）；不臆造。

### T6 tombstone/retirement 不复活（D-4）
- 按 m6b-store/m6b-recovery 报告的结构层 retirement record（如 STRUCTURE 对象 `retire/<type_id_hex>`）与 M3 retire 语义：先注册类型 T 并导出快照 A（含 T）；写入 retirement 记录（按实现公开构造面；若无则记 blocked/未覆盖）；恢复导入 A 后，T 不得处于可注册/可解析/可复活状态（查询 type_system：T 不存在或为 retired/tombstone；不得成为 current/REGISTERED；不得因快照导入而重新激活）；报告/返回不得 COMPLETE 若存在未处理冲突（或按实现：已 retirement 则阻断/跳过并记录）；**不复活**为硬条件；旧快照重导入/新快照不含 T 均不得复活；恢复不删除 retirement 记录。
- 若公开 ABI 无法构造/观察 retirement 记录，则该项记 blocked 并在报告中显式列为未覆盖/可验证性缺口，不伪装通过。

## 判定
- 跳过/未知/未确认/冲突/开放对账任一被当完成、未知操作被回填、冲突覆盖原解决、ROLLED_BACK 被记为未发生、探测导致副作用或取得权限、责任移交未确认成功、未结清仍 COMPLETE → 失败。
- 2x2 判定以 D13 §12.3 表与 recovery.h 为准；实现若引入额外动作仅在不改变“未确认不完成、不重放、不签发授权”不变量时接受，并在报告登记差异。

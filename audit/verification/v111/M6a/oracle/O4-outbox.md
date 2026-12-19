# Oracle O4 — outbox 九态、外发/查询/补偿适配、待定与移交

关联：MPS-07 / MPS-08 / MPS-15 / MPS-38 / MPS-52 / MPS-53 / MPS-54 的 M6a 切片。
依据：D13 §8.3–8.4、§10.2、§12.3–12.5；T5 MPS-15/53；冻结 `kernel/outbox.h`（状态机/错误 token/结构）、`plugin/disposal.h`（适配器 ABI/结果枚举/flags）、`kernel/recovery.h`（lv_pending_item）。探针：M6a-P04。

## 规则（oracle）

1. **submit**：flags 必须含 ALLOWED_EFFECT 或 FAULT_REPORT。BLOCKED_ATTEMPT（即使同时带 ALLOWED_EFFECT）→ `LV_E_OUT_OF_SCOPE/LV_REASON_OUT_OF_SCOPE/outbox.blocked_not_allowed`、零记录（stats.records 不变、out.record_id=0）。无 ALLOWED/FAULT_REPORT → `…/outbox.not_allowed`；缺 auth_ref → `…/outbox.not_authorized`；FAULT_REPORT 缺 fault_id → 非 OK 零记录。required_durability=AT3（>AT2）→ `LV_E_OUT_OF_SCOPE/LV_REASON_MISSING_COVERAGE/outbox.durability_insufficient`；0 用 config 默认（AT2）。FAULT_REPORT（fault_id=既有 fact、auth_ref≠0、contribution_id=0）→ `LV_OK`、state=INTENT、fault_id 保持、persisted=1；INTENT 可 withdraw→WITHDRAWN。
2. **INTENT 记录**：`LV_OK`、state INTENT、persisted=1、record_id≠0、op 回显、idempotent/queryable 回显、auth_ref 回显、responsible_hash=FNV、payload_len/payload_digest=FNV(payload)、adapter_id_hash=FNV(id)、adapter_version 回显、record_digest≠0、record_generation=1、attempts=0、payload 字节可读回。同 op 同内容重复 submit → 同 record_id；同 op 异内容 → 非 OK `outbox.op_conflict`、零新记录。
3. **arm/send 单发送权**：arm INTENT→ARMED，send_claim_owner=传入 execution_generation、send_claim_id≠0、record_generation=2、persisted=1。另一 execution_generation 对已 ARMED 记录 arm → `LV_E_OWNER_MISMATCH/LV_REASON_OWNER_MISMATCH/outbox.send_claimed`（V-M6a-02 裁定后唯一口径）；记录的 claim 不变。错 claim_id send → 非 OK、零适配器调用。回调内另一代 arm 同样被拒（单发送权在调用期间持有）。
4. **SENT 先行**：adapter `send` 回调内通过公共 `get_record` 读取自身记录，必须见 state=SENT、persisted=1（证明持久 SENT 在适配器调用前）；适配器看到的是持久化后的记录。
5. **发送结果映射**（脚本化适配器经公共 ABI 驱动）：
   - EXECUTED + RECEIPT_VERIFIED + EXTERNAL_REF、receipt evidence 可解码且非空 → `LV_OK`、state=CONFIRMED、SEND_FLAG_CONFIRMED、adapter_outcome=EXECUTED、attempts=1、record.receipt.len=4、external_ref 回显、RECEIPT_VERIFIED flag；发送前后 send_calls+1。
   - UNKNOWN → `LV_E_NOT_READY`、state=UNKNOWN、flags SEND_FLAG_UNKNOWN、非 CONFIRMED/RESOLVED、persisted=1、pending_reason=EXTERNAL_UNKNOWN。
   - FAILED 且无 NO_EFFECT_GUARANTEED → `LV_E_NOT_READY`、state=UNKNOWN（非 NOT_SENT）。
   - FAILED + NO_EFFECT_GUARANTEED → state=NOT_SENT。NOT_CONNECTED / NOT_SENT → `LV_OK`、state=NOT_SENT。
   - EXECUTED 无 RECEIPT_VERIFIED → state=SENT（非 CONFIRMED/RESOLVED）、flags EXTERNAL_EXECUTED。
   - 适配器返回非 OK 状态 → 非 OK、state=UNKNOWN（不丢记录、不完成）。
6. **withdraw**：INTENT→WITHDRAWN（`LV_OK`，之后 arm 非 OK）；ARMED→WITHDRAWN；NOT_SENT→WITHDRAWN；SENT/UNKNOWN 后 → `LV_E_NOT_READY/NOT_READY/outbox.withdraw_after_send`（状态不变）；INTENT 直接 send 非 OK 且零适配器调用；终态（CONFIRMED/RESOLVED/WITHDRAWN）retry → ALREADY_SETTLED 且零发送。
7. **查询**：read-only，不触发发送。非 queryable → `LV_E_NOT_READY/…/outbox.query_unavailable`，状态保持 UNKNOWN/PENDING（绝不 NOT_SENT）。queryable 适配器 EVIDENCE_UNAVAILABLE → `LV_E_NOT_READY/…/outbox.query_unresolved`，状态 UNKNOWN/PENDING（不确认、不 NOT_SENT）。query NOT_HAPPENED + EVIDENCE → `LV_OK`、state=NOT_SENT、flags QUERY_FLAG_PROVEN_NOT_HAPPENED、record flag QUERY_PROVEN_NOT_HAPPENED。query COMPLETED + EVIDENCE → `LV_OK`、state=CONFIRMED、flags QUERY_FLAG_CONFIRMED、outcome=COMPLETED、零新增发送。
8. **retry（D13 12.3 表）**：
   - 不可查+非幂等（UNKNOWN）→ `LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE/outbox.blind_retry_disallowed`、flags REFUSED、零发送。
   - 任何 replay 都需新授权 auth_ref≠0（0 → 非 OK、零发送）。
   - 可查+幂等（UNKNOWN->查询 NOT_HAPPENED 后 NOT_SENT）：新授权后 query-first/按证据 replay → `LV_OK`、flags REPLAYED、send_calls+1、state CONFIRMED。
   - 不可查+幂等（NOT_SENT）：新授权后按幂等 scope+dedup 范围 replay → REPLAYED、send_calls+1、state CONFIRMED。
   - 终态 → ALREADY_SETTLED 零发送。
   - 过期 deadline → `LV_E_LEASE_EXPIRED/LEASE_EXPIRED/outbox.deadline_expired`、零适配器调用。
9. **compensate**：CONFIRMED + 新授权 auth_ref≠0；适配器 COMPENSATED+VERIFIED → `LV_OK`、flags COMPENSATED、state=RESOLVED、resolution=ROLLED_BACK、flag RESOLVED_BY_COMPENSATION；≠WITHDRAWN。补偿是前向动作；不称“从未发生”。
10. **backfill**：批量先校验；任一未知/不匹配 → 整批非 OK（`LV_E_STALE_HANDLE` 或 `LV_E_OUT_OF_SCOPE`，`outbox.backfill_unknown`）、零变更（原记录仍 UNKNOWN/PENDING、resolution UNKNOWN）。单条 COMMITTED → RESOLVED、resolution COMMITTED、flag RESOLVED_BY_BACKFILL；ROLLED_BACK → RESOLVED、resolution ROLLED_BACK（发生且已补偿）。
11. **handover**：未确认接受（acceptance_ref 空且 takeover_evidence 空）→ `LV_E_NOT_READY/NOT_READY/outbox.handover_unconfirmed`、transferred=0；控制代非严格增大 → `LV_E_CONSTRAINT_CHANGED/CONSTRAINT_CHANGED/outbox.handover_control`；合法 → `LV_OK`、transferred≥1、handover_ref≠0、flags ACCEPTED|OLD_LOST_WRITE；记录 responsible=bob、handover_ref 一致、flag RESPONSIBILITY_TRANSFERRED、state 保持 UNKNOWN；旧方（alice）retry → `LV_E_OWNER_MISMATCH/OWNER_MISMATCH/outbox.not_responsible`（零发送）；新方（bob）仍受盲重试策略约束（UNKNOWN 非幂等不可查 → blind_retry_disallowed、零发送）。
12. **适配器不可用**：unregister → hold release；send → `LV_E_NOT_READY/…/outbox.adapter_unavailable`、flags ADAPTER_UNAVAILABLE、状态非 CONFIRMED/RESOLVED、零新增调用、记录保留；faults 中出现 OUTBOX_UNAVAILABLE 类别事实（不静默丢）。
13. **export_pending**：默认 filter（state_mask=0）只导出未结（SENT/UNKNOWN/PENDING 等），不导出 CONFIRMED/RESOLVED/WITHDRAWN；每项 action=0、next_responsible=NULL、resolution=UNKNOWN；含已移交的 UNKNOWN 记录（op=70）且不含已 CONFIRMED 的 op（10/30）；cap=0 → `LV_E_ARENA_FULL` 且 out_count=total。

## 负例与反例（必须出现）

- 被阻断尝试入 outbox/产生记录；未知报已确认；非幂等不可查盲重发；查询超时=未执行；无新授权 replay；错误/过期 claim 发送；未持久 SENT 就调适配器；适配器失效/未知丢记录或标完成；未验证 receipt 的 EXECUTED 当确认；WITHDRAWN 后仍 arm/send；旧责任方仍 retry；冲突回填覆盖；补抵当从未发生。

## 歧义/裁定

- V-M6a-02/L0：另一代 arm 已 ARMED 记录必须返回 OWNER_MISMATCH/send_claimed（lead 裁定；实现已修；P04 严格断言）。
- query 不可用/未决后记录状态实现为 PENDING（头允许 “stays pending/unknown”）；oracle 接受 UNKNOWN 或 PENDING，并断言非 NOT_SENT/CONFIRMED。
- CONFIRMED 记录的 `resolution` 实现在 receipt 确认时置 COMMITTED；头未禁止；oracle 不强制其为 UNKNOWN。
- 查询 NOT_HAPPENED 已获证据后，新授权 retry 直接 replay 不再重复 query（REPLAYED、无需 QUERYED 位）；oracle 只要求 REPLAYED+发送+1+CONFIRMED（“query first” 已在证据缺失路径被 query 流程验证）。
- 已移交记录 retry 的 execution_generation：实现要求等于记录 execution_generation（“transferred 后新方须以记录执行代重试”）；探针用记录执行代 9 验证新方仍受盲重试策略约束。
- backfill 未知条目实现返回 LSTALE_HANDLE/detail `outbox.backfill_unknown`（头允许 E_OUT_OF_SCOPE 或 E_STALE_HANDLE）；oracle 接受两者。

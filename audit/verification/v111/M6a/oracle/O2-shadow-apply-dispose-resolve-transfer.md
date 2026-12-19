# Oracle O2 — 影子九步、apply、逆/补偿、resolve、移交与待定导出

关联：MPS-07 / MPS-08 / MPS-15 / MPS-38 / MPS-52 / MPS-53 / MPS-54 的 M6a 切片。
依据：D13 §8.3–8.6、§10.1、§12.4；T5 MPS-08/15/38；冻结 `kernel/effect.h`（影子步骤位、结果 flags、请求/结果结构、错误 token）、`kernel/gate.h`、`kernel/recovery.h`。探针：M6a-P01、M6a-P02。

## 规则（oracle）

1. **影子前置**：IN_BOUND apply 前必须成功 `shadow_validate`，shadow_ref 绑定同一贡献/记录/目标/期望版本；apply 在未 shadow（或 shadow_ref 不匹配/记录代变化）→ 非 OK（预期 `E_NOT_READY/NOT_READY/effect.shadow_required` 或 `E_CONSTRAINT_CHANGED/…/effect.shadow_stale`），贡献状态/代数/shadow_ref 不变。
2. **影子零真实写与失败零状态**：探针用独立副本模型实现 `lv_shadow_probe`（isolate=复制 baseline，apply_forward 只改副本并回报 real_writes，snapshot/compare 逐字节，fingerprint 先/后，release 释放）。
   - real_writes≠0 → 非 OK、`passed=0`、`shadow_ref=0`、flags 含 `REAL_WRITES_NONZERO`、贡献 REGISTERED/shadow_ref=0/代数 1 不变。
   - 试验逆不可调用（invoke 返回错误/不可调用 outcome）→ 非 OK、flags 含 `INVERSE_NOT_CALLABLE`、零状态。
   - 逆后副本恢复≠baseline → 非 OK、flags 含 `BASELINE_MISMATCH`、零状态。
   - 未声明区指纹变化 → 非 OK、flags 含 `UNBOUND_CHANGED`、零状态。
   - 成功 → `LV_OK`、passed=1、shadow_ref≠0、real_writes=0、inverse_callable=1、baseline_matched=1、unbound_unchanged=1、flags PASSED、steps_done 含 `REQUIRED_SHADOW` 全部七步且不含 REAL_APPLY/PUBLISH；贡献 shadow_ref=shadow_ref、record_generation=2、flags SHADOW_PASSED；逐操作记录 SHADOW_VALIDATED。
   - 影子阶段不得对真实目标产生改变：探针只通过公开结果/状态观察（贡献/记录/代数/回调计数）；真实目标由探针副本模型自持，真实回调不触及真实目标。
3. **apply**：IN_BOUND 通过影子、`outcome=LV_FINISH_PERFORMED` + `postcondition=VERIFIED` → `LV_OK`、state APPLIED、record_state APPLIED、persisted=1、shadow_ref 保持；重复同 outcome → `LV_OK` + `APPLY_RESULT_FLAG_IDEMPOTENT`、状态不变；重复异 outcome → `LV_E_TYPE_MISMATCH / LV_REASON_VERSION_MISMATCH / effect.state_conflict` 且 out 清零（失败不改状态）。UNKNOWN → UNKNOWN/PENDING，不报 APPLIED；POSTCONDITION_FAILED/RESIDUAL → APPLIED 但保留 residual/PENDING。
4. **dispose**：仅当前 responsible 可调用；错责任人 → `LV_E_OWNER_MISMATCH/OWNER_MISMATCH/effect.not_responsible`、attempts=0、零入口调用、状态仍 APPLIED。正确调用 → 入口被调用（real_calls 1 次）；入口前已持久 DISPOSING（由实现保证，探针以回调内成功重入读取贡献记录间接验证“回调在锁外”）；in-bound 入口返回 UNDONE+VERIFIED → outcome UNDONE、state UNDONE、record_state DISPOSED、flags VERIFIED；再次 dispose → `LV_OK`、outcome ALREADY_DONE、flags ALREADY_DONE、入口调用次数不增；记录 resolution 仍 UNKNOWN。
5. **界外补偿**：OUT_OF_BOUND 模板 begin 不要求 shadow；apply（无 shadow）→ APPLIED；dispose 入口返回 COMPENSATED+VERIFIED → outcome COMPENSATED、state COMPENSATED、record_state DISPOSED，绝不记为 UNDONE；不回滚为“未发生”。
6. **resolve**：仅 COMMITTED / ROLLED_BACK（UNKNOWN 解决值 → `LV_E_INTERNAL/INTERNAL/effect.args`）。批量先整体校验：任一条目不可解析（未知 contribution/dummy op 不匹配/目标/代）→ 整批非 OK、零变更（贡献仍 UNKNOWN、resolution UNKNOWN、accepted=0）。单条 COMMITTED → 贡献 APPLIED、resolution=COMMITTED、resolution_source=source、flags RESOLVED_COMMITTED、清 PENDING_RESPONSIBILITY、逐操作记录回到 APPLIED（之后可 dispose → UNDONE）。一致重复 resolve → 幂等（idempotent≥1）。ROLLED_BACK → 贡献 UNDONE（in-bound）且 resolution=ROLLED_BACK、flags RESOLVED_ROLLED_BACK、≠CANCELLED；其后 dispose → ALREADY_DONE 且不调用入口（补偿已在外部发生，不重复）。冲突 resolve（已有 COMMITTED 再 ROLLED_BACK/不同 source）→ `LV_E_TYPE_MISMATCH / LV_REASON_VERSION_MISMATCH / effect.resolve_conflict`、conflicted=1、flags CONFLICT_ISOLATED、原 resolution 与 source 保留、贡献 ISOLATED+flag ISOLATED；随后 dispose → 非 OK（effect.isolated）且零调用。
7. **责任移交**：`transfer_responsibility` 必须确认接受（acceptance_ref 非空或 takeover_evidence.len>0），否则 `LV_E_NOT_READY/NOT_READY/effect.handover_unconfirmed`、transferred=0；控制代必须严格更大，否则 `LV_E_CONSTRAINT_CHANGED/CONSTRAINT_CHANGED/effect.handover_control`；合法 → `LV_OK`、transferred≥1、handover_ref≠0、flags ACCEPTED|OLD_LOST_WRITE、贡献 responsible=bob/handover_ref=…/flags TRANSFERRED（id/op 不变）；旧责任人 dispose → `effect.not_responsible`；新责任人 resolve COMMITTED 后 dispose → UNDONE。
8. **待定导出**：UNKNOWN/PENDING/ISOLATED/PENDING_RESPONSIBILITY/APPLIED+RESIDUAL 导出为 `lv_pending_item`；未结项在关域后仍可导出；不将任何项标 done（action=0、next_responsible=NULL、resolution=UNKNOWN）；cap 不足返回 `LV_E_ARENA_FULL` 且 out_count=total。

## 负例与反例（必须出现）

- 影子阶段真实写=0 被破坏；影子失败后真实目标/状态已变；试验逆不可调用仍放行；基线不等仍放行；未声明区变化未检出。
- 未 shadow 就 apply；重复同 outcome 二次执行；错责任人 dispose 仍执行；重复成功逆二次调用；未知/PENDING 被 dispose（盲重试）；界外补偿冒充 undo；ROLLED_BACK 被记 CANCELLED；冲突回填覆盖先前 resolution；旧责任方移交后仍可 dispose。

## 歧义/裁定

- `shadow.steps_done` 成功时要求包含 REQUIRED_SHADOW 全部位且不含 REAL_APPLY/PUBLISH（九步中 8/9 由 apply_effect 的调用方/记录体现；本探针以 apply 状态迁移验证）。
- apply 的 `expected_record_generation=0` 语义为 current；探针用默认值。

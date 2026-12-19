# O5 交接全程 / fence / commit 重验 / 旧引用 / 残留 / 普通 vs 受控（M3-P05）

依据：D13 §10.2、§10.5、§5.4、§6.3；kernel/handover.h 头注释与错误表；T5 MPS-11/47/10；m3-slots 对齐回信（实现约定，不替代头）。oracle 独立于实现。

## 1 状态机与回调点

INIT（prepare 瞬时）→ DRAINING → DRAINED → FENCED → COMMITTED → RETIRED；INIT..FENCED 可 → ABORTED；abort 恢复/重验/清理失败 → ISOLATED。

| 步骤 | 前置/输入 | 成功可观察 | 违反期望 |
|---|---|---|---|
| prepare | 槽位 BOUND；expected_binding_gen == 当前；candidate 存活、不同旧者、同 realm；class 合法；compat 校验通过；baseline 声明合法；control 合法；revalidate(PREPARE) LEGAL/OK；SERIALIZABLE old 需 state_export 回调 | phase=DRAINING；槽位 DRAINING（旧绑定仍记录）；旧准入关闭；未切换；revalidate 调用 1 次 | 旧准入未关/槽位未 DRAINING；candidate==old/未知/跨域；expected gen 不符；class UNKNOWN；compat 违反；重验非 LEGAL 保持原状态（BOUND/EMPTY 等）且无切换 |
| drain（轮询） | phase=DRAINING；probe 调用；old in_flight=max(probe.old_in_flight, 该槽 live lease 数)；pending_writes/background 取 probe | 三者全 0 时才 phase=DRAINED 并冻结基线（SERIALIZABLE 调 state_export）；未清返回 LV_OK + phase=DRAINING + 有效 counts | 有 live lease/未清计数时宣称 DRAINED 或 phase 前进；probe 非 OK 仍前进；仅超时/静默即 DRAINED |
| fence | phase=DRAINED；重验(FENCE) LEGAL/OK；候选存活；new=SERIALIZABLE 调 state_restore；takeover_evidence 存在 | 唯一原子发布点：槽位 BOUND、provider=candidate、binding_gen=old+1、binding_flags=TRIAL_ONLY；phase=FENCED；旧 binding_gen 新 acquire 被拒；旧 lease 归旧代 | 旧代仍发新准入/旧代 acquire 成功；binding_gen 不变或跳变；无 TRIAL_ONLY；重验失败仍切换；state_restore 失败仍切换 |
| commit | phase=FENCED；decision_op 有效且 decision_evidence 非空；重验(COMMIT) LEGAL/OK | phase=COMMITTED；TRIAL_ONLY 清除；允许外部效果（flag 可观察）；之后 abort 拒绝 | 重验失败仍 COMMITTED；decision 缺失仍提交；未知决议被猜为提交；commit 后 abort 成功 |
| abort | phase DRAINING/DRAINED/FENCED；FENCED 时：candidate_stopped_evidence 存在、候选侧 in_flight/pending/background 全 0（否则 E_DRAINING，phase 仍 FENCED 可重试，slot DRAINING）；重验(ABORT) LEGAL/OK；需要时 state_restore；旧 provider 存活 | 旧者以新 binding_gen 重新发布（FENCED abort：g+1→g+2；未 fence abort：g→g+1；new_binding_gen 保持 0 若未 fence）；slot BOUND；phase=ABORTED；restored_binding_gen 非零；旧代 lease 仍归旧代直至 release | 提交后 abort 成功；FENCED 候选未停仍恢复；重验/恢复失败却报 ABORTED；旧 binding_gen 复活；旧代 lease 被清零/复用 |
| ISOLATED | abort 中重验/state_restore/旧 provider 存活/恢复失败 | phase=ISOLATED；槽位不再接新（DRAINED 或等价停止状态）；返回错误；残留责任记录；无虚拟回滚；后续 abort/commit 拒绝 | 失败后仍报 ABORTED/成功；槽位继续接新；残留未记录 |
| retire | phase=COMMITTED；旧侧 in_flight=max(probe.old_in_flight, binding_gen<new_binding_gen 的 live lease) 与 pending/background 任一非 0 → E_DRAINING/handover.retire + retire_pending=1 + residual_items=1 + cleanup_ref=handover_id，phase 保持 COMMITTED，可重试；成功后 phase=RETIRED，旧代归档 | 旧 lease 未 release 即退休成功；retire_pending 未置位；丢弃旧代残留 | — |

- prepare.handover_class 必须等于槽位当前（旧）binding 的 handover_class；新 class 由 compat.new_handover_class 表达（fence 后槽位 binding.handover_class 变为 new class）；handover info.handover_class 记录旧 class。失败步骤的 out 记录可只给部分字段（oracle 以 get(handover_id) 读取 phase/last_revalidate）。abort 失败（含重验失败）返回原错误码且 detail=handover.abort（重验失败时 last_revalidate 记录非 LEGAL）；ISOLATED 后槽位 DRAINED。
- 回调：revalidate 在 prepare/fence/commit/abort 各恰调用 1 次（point=PREPARE/FENCE/COMMIT/ABORT；retire 不再调用）；probe 在 drain 每次轮询、abort@FENCED、retire 调用；state_export 在 drain 转 DRAINED（old SERIALIZABLE）；state_restore 在 fence（new SERIALIZABLE）与 abort 恢复（baseline_len>0）。回调在锁外（不能从回调再入同一 handover；探针在回调内调用 get(handover_id) 验证不死锁为可选）。
- 幂等：同一 control.op 成功步骤重复调用返回 LV_OK + 既有 info（不重复回调/变更）；不同 op 用于已终态 → E_NOT_READY/handover.phase；prepare 重放同 op+slot+candidate 返回既有 handover_id；同 op 不同 slot/candidate/actor → E_TYPE_MISMATCH/handover.control。
- 兼容性（普通交接）要求 old==new：type pin 全等（全零视为无 pin）、auth_version、constraint_version、disposal_version、mode、content_hash、interface_hash（old_protocol_* 必须等于槽位当前绑定，否则 E_STALE_HANDLE/handover.slot）、handover class 规则：UNKNOWN 拒（E_NOT_READY/handover.class）；new=REINIT_ONLY 或 old=SERIALIZABLE 且 new!=SERIALIZABLE 需 STATE_LOSS_ACK（否则 E_TYPE_MISMATCH/handover.compat）；old=SERIALIZABLE 需 state_export 回调、new=SERIALIZABLE 需 state_restore 回调（prepare 缺回调 → E_NOT_READY/handover.baseline）；old=SERIALIZABLE 要求 baseline.format!=0、digest_algo==1、scope!=0、exclusions 非空；非 SERIALIZABLE old 要求 digest_algo==0；exclusions 始终必填非空。
- 受控与加法：
  - CONTROLLED_UPDATE：允许 type pin/auth/constraint/disposal/mode 变化；需有效 controlled_update_op 与非空 evidence（缺失 → E_NOT_READY/handover.control）；旧实例保持旧 pin、新实例用新 pin；fence/commit 重验当前绑定。
  - interface_hash 变化：任何交接（含 CONTROLLED_UPDATE）都拒 → E_OUT_OF_SCOPE/handover.compat。
  - content_hash 变化：仅 DEFINITION_ADDITIVE + 非空 evidence 允许；否则拒（E_TYPE_MISMATCH 或 E_OUT_OF_SCOPE/handover.compat，按头）。
  - 普通交接 type pin 变化 → E_TYPE_MISMATCH/handover.compat；auth/constraint/disposal/mode 变化 → E_CONSTRAINT_CHANGED/handover.compat。
- control 记录：struct_size/flags/auth_version!=0/op 各非零/actor 存活；结构坏/零值 → E_INTERNAL/handover.control；actor 未知/非存活 → E_OUT_OF_SCOPE/handover.control；control_gen 仅记录不比较。
- 残留/诚实：fence/commit 成功但 state/transfer 失败不得谎报；abort 失败必须 ISOLATED；retire 残留保持 COMMITTED+retire_pending=1；stats（prepared/drained/fenced_total/committed_total/retired_total/aborted_total/isolated_total/revalidate_rejects/drain_pending_observations/abort_rejects）非空且与操作一致；get handover 记录 last_counts/last_revalidate/decision_op/evidence/时间戳。
- 边界：handover 只转移槽位服务权，不改生命周期所有权/控制权/类型定义/授权记录（以 lifecycle/owner、protocol controller 不变观察；M3 用公开服务交叉观察或记录未覆盖）。

## 2 对应探针用例（M3-P05）

H1 完整 commit 流程（STATELESS）：prepare→drain→fence→commit→retire；每步 phase/槽位/binding_gen/TRIAL_ONLY/回调次数；H2 drain 未清：lease 未释放→LV_OK+DRAINING；release→DRAINED；probe pending/background 非 0→DRAINING（注入计数）；H3 fence 旧代零新准入 + 新代唯一：fence 后旧 binding_gen acquire 拒、新 binding_gen acquire 成功、TRIAL_ONLY 可见；H4 commit 重验非 LEGAL（PROBLEM）失败关闭保持 FENCED、旧/新状态不变；H5 commit 缺 decision 拒绝；H6 commit 后 abort 拒绝；H7 abort@FENCED：候选未停→E_DRAINING 可重试；停后成功旧者新 binding_gen 恢复、旧 lease 仍归旧代、restored_binding_gen 非零、phase ABORTED；H8 abort@DRAINING/DRAINED：新代恢复；H9 abort 恢复失败（state_restore 返回错误或重验失败）→ ISOLATED + 槽位停止接新 + 无虚拟回滚；H10 retire 有旧 lease→E_DRAINING/retire_pending=1/COMMITTED，release 后重试成功；H11 普通交接 type pin 变化/auth 变化/mode 变化/interface 变化拒绝；H12 CONTROLLED_UPDATE 允许 type pin 变化但 interface 变化仍拒、缺 op/evidence 拒；H13 DEFINITION_ADDITIVE（content 变化+evidence）接受；无 evidence 拒；H14 REINIT_ONLY 需 STATE_LOSS_ACK；SERIALIZABLE 需 state_export/restore 真实调用且 baseline_digest 与导出字节一致；H15 幂等同 op 重复步骤；错误映射（未知 id、参数、控制代、未知槽位）。

# O6 生命周期 / 任务 / stop / drain / END / 移交（M3-P06）

依据：D13 §6.3、§6.6、§8.2、§9.3–9.5；kernel/lifecycle.h 头注释与错误表；T5 MPS-01/10/11/45；m3-lifecycle 对齐回信。oracle 独立于实现。

## 1 任务与计划

- create_task：parent 为 READY/RUNNING Cell（CellCore 规则；CREATED/LOADING/DESTROYED 等 → E_NOT_READY/E_DESTROYED/lifecycle.phase 或 E_STALE_HANDLE/lifecycle.unknown）；创建受限子 Cell（继承映像；mode 不得超父级；独立 quota_source/quota_units；独立效果域/停止/退役）；返回 task cell + task info（plan_version、task_set_id、view、quota、services、disposal、deadline、subject/output_contract/goal/completion_criteria 等）；parent 变为 child_count 增加；初次状态 CREATED（按 CellCore 初始态；activate 前非 RUNNING）；激活路径经 activate（或 create 后 ready/running 规则以头为准：activate READY→RUNNING；未 activate 前 gate 要求 RUNNING）。
- 字段校验：subject/goal/output_contract 非空、plan_version/task_set_id/quota_source 非零、max_inflight>=1、mode 不超父级、allowed_effects 合法位、required/optional services 上限与空名、disposal 上限、on_expiry 合法；违反 → E_INTERNAL/lifecycle.args 或 E_OUT_OF_SCOPE/lifecycle.scope（mode 升级）。
- activate：仅 READY→RUNNING；否则 E_NOT_READY/lifecycle.phase；产生 ACTIVATED 事件（若 observe）。
- get_task 仅 task Cell（非 task → E_OUT_OF_SCOPE/lifecycle.unknown 或 lifecycle.phase）；get_info/get_owner 任意 Cell。
- revise_plan：new_plan_version 必须大于当前（更低/相同 → E_TYPE_MISMATCH/lifecycle.plan）；纯增量（add services/effects quota/children）；不能删除安全字段或降低限制；非法 effect 位/未知服务/超限 → 拒绝。空增量（无任何添加但版本更大）按实现可接受或拒绝（oracle 记录实际，不单独判失败）；成功 plan_version 增加、plan_revisions 递增、TASK_REVISED 事件；失败无变化。
- 任务不继承父授权：task_set_id 独立（公开记录可见差异）；M3 只验证字段与任务 Cell 独立；真实授权由 M4。

## 2 stop / drain / fail / destroy

- request_stop：对 READY/RUNNING → DRAINING（关闭新准入）；对 DESTROYED → 拒绝（E_NOT_READY 或 E_DESTROYED/lifecycle.phase）；返回 report：admission_closed=1、cancel_requested/completion_withdrawn 按 flags、work_stopped 恒 0（禁止把 stop 当排空）；children_stopping 按 PROPAGATE_CHILDREN；in_flight/pending_writes/background 来自观察；事件 STOP_REQUESTED/ADMISSION_CLOSED；对已 DRAINING 重复 stop 幂等/保持（记录实际）。
- drain：仅 DRAINING → DRAINED（非 DRAINING → E_NOT_READY/lifecycle.phase 或 E_DRAINING）；probe 必填（缺失/失败 → E_NOT_READY/lifecycle.probe 或 probe status）；计数：in_flight=max(CellCore in_flight, probe.in_flight)、pending_writes、background、active_children、pending_end_items、refs。**DRAINED 条件 = in_flight、pending_writes、background 三类全零**（头注原文）；active_children/pending_end_items/refs 是报告计数与 reasons 位，非零时只令 ready_to_destroy=0 并在 destroy 阻断，不阻断 DRAINED（D13 §8.2 允许 END 先关准入再 drain；否则 end_begin 于 RUNNING 会与 end_finish 要求 DRAINED 死锁）。三类任一非零 → LV_OK + state=DRAINING + reasons 对应位 + counts；超时/静默/取消不构成排空；DRAINED 事件仅成功时；ready_to_destroy 仅全部计数为零时为 1。DRAINED 重复 drain 幂等（LV_OK，保持 DRAINED，不重复事件）。
- fail：非终止 Cell → FAILED（冻结普通入口；保留未结责任）；对 DESTROYED → 拒绝；返回 info state=FAILED；FAILED 事件。
- destroy：DRAINED → DESTROYED；FAILED → DESTROYED 需 settled/takeover evidence（缺失 → E_DRAINING/lifecycle.drain）；CellCore 许可（零 in-flight、无未终止子 Cell）；probe 报 pending_writes/background/pending_end_items/refs 全零；有未终态 END 项 → 拒绝（E_DRAINING/lifecycle.end，优先；或 lifecycle.drain）；probe 非零/pending/refs → E_DRAINING/lifecycle.drain；probe 缺失/失败 → E_NOT_READY/lifecycle.probe；非 DRAINED/FAILED（含 DRAINING）→ E_NOT_READY/lifecycle.phase；DESTROYED → E_DESTROYED/lifecycle.phase；DESTROYED 吸收（再次操作拒绝不复活）；DESTROYED 事件；destroy 后 get_info state=DESTROYED。
- 终身不谎报：fail/destroy 不把 pending 责任清零；probe 非零时不得 DRAINED/DESTROYED。

## 3 同代移交（transfer）

- 前置：from_owner 当前 owner；to_owner 不同且存活 Cell（未知/死 → E_STALE_HANDLE/lifecycle.unknown 或 E_OUT_OF_SCOPE）；from_confirm_op/to_confirm_op 非零且 both evidence；有 pending obligations/children/END/effects 时对应 LV_TRANSFER_* 标志与证据或已结清，否则拒绝（E_DRAINING/lifecycle.transfer 或 lifecycle.owner），不丢责任。
- 成功：lifecycle_owner=to_owner；owner_gen 递增；previous_owner=from_owner；identity/generation/image 保持不变；无双主（同一 Cell 仅一个 owner；from 不再 owner）；事件 OWNER_TRANSFERRED + REAUTH_REQUIRED（SAME_GENERATION；OWNER_TRANSFER_PENDING 可选/本实现不发）；服务权不随之转移（槽位绑定不变，以 slots 交叉观察）。子任务：其直接 lifecycle owner 是创建者（父任务）；带 LV_TRANSFER_CHILDREN 成功时子任务 owner 或移交 to_owner 或保持其直接创建者，但必须单一有效 owner、无孤儿/双主、责任不丢（oracle 接受两种并记录实际）。
- 失败：owner 不变、owner_gen 不变、无部分转移。
- 边界：新代/新映像不走同代移交（由新 Cell/REAUTH_REQUIRED 表达；M3 只验证 transfer 保留 generation/image 与同代语义，不验证 M4 重授权）。

## 4 END 两阶段

- end_begin：cell 存在且非 DESTROYED（否则 lifecycle.unknown/phase）；item_count 1..MAX；每项恰一动作（RELEASE/TRANSFER/POOL）；item_id 唯一非零、op 唯一非零；TRANSFER 需存活 receiver + 非零 receiver_confirm_op + receiver evidence；POOL 需非空 pool_key（+pool_gen 记录）；RELEASE 不得带 receiver；冲突/重复在产生效果前拒绝（E_TYPE_MISMATCH 或 E_OUT_OF_SCOPE/lifecycle.end），无状态变化。成功：关闭新准入（cell → DRAINING 若尚未）、冻结清单、写 END 意图 state=DECLARED、冻结记录 items（PENDING）、不执行资源动作、不宣称结束；END_ISSUED 事件；end_id 分配；get_end 可查。
- end_begin 可在 DRAINED 上调用（正常顺序：stop→drain→DRAINED→end_begin→end_finish）或在 READY/RUNNING 上调用（关闭准入→DRAINING，冻结清单；随后 drain 仅由三类计数决定 DRAINED，pending_end_items 不阻断；end_finish 仍需 DRAINED）；DESTROYED 上 end_begin → E_DESTROYED/lifecycle.phase；FAILED 上 → E_NOT_READY/lifecycle.phase。
- end_finish：需 Cell DRAINED（否则 E_NOT_READY/lifecycle.phase 或 lifecycle.end）；逐项结果：item_id/action/op 必须匹配声明；terminal 态（RELEASED/TRANSFERRED/POOLED）或 residual 态（REFUSED/RESIDUAL/PENDING）；TRANSFER 终态需声明时记录的 receiver confirmation；同 item 重复相同终态结果幂等（不重复计数/不冲突）；同 item 不同 op/结果 → E_TYPE_MISMATCH/lifecycle.end（冲突拒绝）。
  - 全部项终态 → state=TERMINAL、terminal_at 非零、END_TERMINAL 事件；END terminal 后仍可 destroy（END≠内存释放），且 destroy 需另行调用；TERMINAL 后 destroy 成功。
  - 全 PENDING → DECLARED；有终态但未全终态 → FINALIZING；至少一项 REFUSED/RESIDUAL → state=FAILED（保留责任）；均不得宣称 TERMINAL；FAILED/FINALIZING 后 Cell 不可 destroy（有未终态 END 项 → 拒绝）。已 TERMINAL 后重复相同结果 → LV_OK 幂等（即使 Cell 已 DESTROYED）；不同 op/结果 → E_TYPE_MISMATCH/lifecycle.end。
  - 未终态项即使有“超时/取消”也不得自动终态；refused/residual 保留在 END 记录中可查。
  - POOL：记录 pool_key/pool_gen；同号池资源不当作旧资源（新 END/新 pool_gen 独立）。
  - END record：item_count/terminal_items/pending_items/refused_items/residual_items/cleanup_ref 一致；items 逐项 state/action/op/receiver/evidence。
- 责任保留：end_begin 后未 finish 前 destroy 拒绝（lifecycle.end/drain）；end_finish 未全终态不 TERMINAL；REFUSED/RESIDUAL/PENDING 保留（不清零、不销毁）。

## 5 观察与统计

- observe 回调（如配置）在锁外收到事件（TASK_CREATED/PLAN_REVISED/STOP_REQUESTED/ADMISSION_CLOSED/DRAINED/OWNER_TRANSFER_PENDING/OWNER_TRANSFERRED/REAUTH_REQUIRED/END_ISSUED/END_TERMINAL/FAILED/DESTROYED/ACTIVATED）；事件顺序与状态一致；observe 不改变判定/状态（配置观察者仅记录，不注册/拒绝）；flags 合理（SAME_GENERATION/NEW_GENERATION/CHILD/PARENT_STOP/TERMINAL）。
- stats 非空且与操作一致：task_creates/plan_revisions/stops/drains_completed/drain_incomplete/destroys/fails/transfers_done/transfer_rejects/end_declares/end_finishes/end_terminals/end_conflicts/phase_rejects/owner_rejects；负例计数递增。

## 6 对应探针用例（M3-P06）

L1 create_task/字段/父状态/模式升级/activate/get_task/get_info/get_owner（create_task 子 Cell 落 READY，activate 才 RUNNING）；L2 revise_plan 合法增量与非法（降额/版本不增/移除）；L3 stop 四事实（flags 组合）与 work_stopped=0（DESTROYED → E_DESTROYED/lifecycle.phase；FAILED → E_NOT_READY/lifecycle.phase；DRAINING/DRAINED 重复 stop 幂等）；L4 drain：三类任一非零→DRAINING+reasons；三类全零→DRAINED（children/END/refs 非零时仍 DRAINED 但 ready_to_destroy=0）；probe 缺失 fail-closed；L5 fail→FAILED 保留责任；destroy 仅 DRAINED/FAILED+证据、DESTROYED 吸收；L6 END begin 冻结/动作冲突/唯一 item/op/TRANSFER 无确认/POOL 无 key 拒绝且零副作用；L7 end_finish 未 DRAINED 拒绝；部分终态→FINALIZING 非 TERMINAL；REFUSED/RESIDUAL→FAILED 非 TERMINAL；全终态→TERMINAL；重复幂等/冲突拒绝；TERMINAL 后 destroy 成功；未终态 END 时 destroy 拒绝；L8 END 后 destroy 仍需单独调用（END≠释放）；L9 transfer 成功/失败/未结责任未显式转移拒绝/无双主/owner_gen 递增；L10 observe 事件序列与不改变判定；L11 错误映射/统计/容量。

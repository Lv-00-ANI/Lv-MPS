# O5 控制代唯一 / 交接 6 步 / 重建 6 步 oracle

依据：D13 §10.4/§10.6（元进程重建）；P-013 D6；T5 MPS-12/48；冻结 `process.h` L22–L132、L761–L1050 与 lead D-7/D-8/D-9。

## 1 控制代

- allocate_generation 持久、每 realm/boot 单调递增、永不复用；失败/未知不返回代（不猜）。
- 任一时刻至多一个 published/valid 控制代；`get_control` 的 record 只反映当前已发布代；未发布的新代其命令被拒（`control.not_published`）。
- 初始化：首次 allocate 后（kB 的可观察行为）gen1 成为 published（以实现/头说明为准；oracle 只断言不出现两个有效代）。
- 控制代 ≠ 实例代/执行代/服务绑定代：更换控制进程不重启存活实例、不重载映像、不转移业务资源所有权、不改变内核绑定（`kernel_bindings_changed=0`）。

## 2 计划交接 6 步（旧控制存活）

prepare（旧仍服务；候选只读取得 takeover list；不发布）→ inner_stable（存活实例确认本地代/映像/引用；未变更绑定不重建）→ transfer（控制端点与所需描述符经受验证通道移交；未确认保持旧态）→ switch（**唯一原子发布点**：新代发布，存活者拒绝旧代，旧代对已移交部分只读）→ release（仅新代独立服务且责任完整后）。abort 仅 switch 前：保持旧代有效；若某代已被失效，旧控制只能以**新**控制代恢复（不复用失效代）；switch 后只能反向交接/新提交。

Oracle 断言：
- 顺序错误（跳过步骤/重复步骤/用旧 txn_id/错误 gov.control_gen）拒绝，phase 不变。
- inner_stable 无确认证据→`LV_E_NOT_READY` + `control.handover_unconfirmed`，phase 仍 PREPARED；transfer 无回执→`control.handover_unconfirmed`，phase 仍 INNER_STABLE，旧端点/旧代继续有效。
- switch 前 abort→phase HANDOVER_ABORTED，旧代仍为当前（authorize_command 接受旧代/旧端点/旧 holder）；准备阶段不发布新代（get_control 仍旧代）。
- prepare 要求 takeover list 完整（instances 计数/list_ref/digest 非零），缺失/不匹配→拒绝。
- switch 成功后：get_control 显示新代、previous_generation=旧代、endpoint/holder 为新值、old_isolated=1、old_released=0；旧代命令被拒（accepted=0，flags 含 OLD_GENERATION，`control.old_generation`，status OUT_OF_SCOPE/OUT_OF_SCOPE）；新代命令 accepted=1；endpoint 不符→`control.endpoint_mismatch`；holder/发送方不符→`control.identity_mismatch`；release 前已 switch 后新代有效。
- release 后 record.old_released=1 且 flags 含 OLD_RELEASED；旧代永不恢复为当前。
- 旧代命令计数：switch/fence 后 `old_command_accepts` 不增长；`old_command_rejects` 增长。

## 3 重建 6 步（旧控制突然死亡）

begin（**先**隔离旧控制代：旧命令被拒；无法证明隔离则拒绝且不发布新控制）→ classify（从持久登记+存活事实把每个实例分为 ALIVE/LOST/UNVERIFIABLE）→ recover（经 recovery.h：锚点/快照/绑定/登记/制品/pending/只读探测）→ publish（唯一新代；条件见下）→ finish（新代独立服务且责任完整后释放旧引用）→ abort（仅 publish 前）。

- begin 无隔离证明（isolation_ref 空或 isolation_evidence 空）→ `LV_E_NOT_READY` + `rebuild.old_not_isolated`，当前控制代不变、旧命令仍被接受（未 fence 前不得半失效）。
- begin 成功后：旧代命令立即被拒（OLD_GENERATION）；新代未 publish 前命令被拒（`control.not_published`）；txn.phase=REBUILD_FENCED、flags_observed 含 OLD_ISOLATED；takeover list 缺失→`rebuild.registration_list_missing`（D-9），不得进入 recover/publish。
- classify：计数必须与输入实例逐项一致（ALIVE/LOST/UNVERIFIABLE 个数）；缺失/未知 liveness 不得默认 ALIVE；ALIVE 实例须有有效 process 身份与 image_commit 核验输入；UNVERIFIABLE 不得被计为 LOST 或 ALIVE；ALIVE 不产生重启/重新授权（只读分类，无新独占权）。
- recover 需要真实 `lv_recovery_ops`；无 recovery 服务→`LV_E_NOT_READY` + `control.not_ready`，phase 不前进到 RECOVERED。
- publish 前置：phase 必须 RECOVERED（否则 `rebuild.phase`）；takeover list 完整；recovery report：
  - report ISOLATED → 拒绝发布（`rebuild.isolated` 类；不发布）；
  - report INCOMPLETE/BLOCKED → 仅当 step.flags 含 ALLOW_BLOCKED_AFFECTED 才可发布，且 affected 实例保持 blocked（blocked ≠ success；blocked_instances>0；pending 保留，不标解决）；无该 flag→拒绝；
  - 分类不完整→不发布；
  - 发布后：新代成为唯一 published，previous=旧代，new_holder/endpoint 生效；old_command_accepts 不再增长；kernel_bindings_changed=0；txn.flags_observed 含 OLD_ISOLATED/SURVIVORS_KEPT/PENDING_RECONCILED（按实际）；仅 LOST 才可累加 reauthorized_lost（不重授 ALIVE，UNVERIFIABLE 不得 reauth）；regrant_survivors_rejected 计数反映拒绝。
- finish：仅新代独立服务且责任完整后；释放旧引用不改写历史/不复活旧代。abort publish 前：phase REBUILD_ABORTED，旧代保持 fenced（不复活；未发布的新代永不生效）。
- takeover list：`takeover_list_ref` 非空、digest 非零、instances 非空/计数一致；缺失或不完整时不得发布；`list_instances` 返回的登记集合与 takeover 输入一致。
- pending：recover 的只读探测结果只用于登记/责任保留，不执行原操作、不重放；pending_items/residual_items 如实计数；未解决不报完成。
- 控制/重建不撤销存活实例的 provider retire holds；不释放自己不持有的 hold；不 retire 旧内核材料（那是 update.h 路径）。

## 4 命令准入

authorize_command 的 sender 来自 transport 推导；比较 claimed control（realm/boot/generation）、endpoint_id、holder 身份、target/target_generation、deadline、kind。旧代/未发布/错误端点/错误身份/过期分别拒绝并给出对应 detail；accepted=1 仅表示"可被当前控制代处理"，不表示业务执行。

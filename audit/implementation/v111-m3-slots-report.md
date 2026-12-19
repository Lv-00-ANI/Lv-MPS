# lv-MPS M3.B 槽位 / 稳定代理 / 交接实现报告（task-39）

| 项 | 内容 |
|---|---|
| 任务 | task-39：M3.B 槽位/稳定代理/交接实现（D13 v1.11 §5.4/§6/§9/§10.2/§10.3/§10.5/§15/§18；T5 MPS-01/04/10/11/25/26/27/30/45/47） |
| 执行者 | m3-slots（M3.B lane） |
| 日期 | 2026-12-19（WSL Ubuntu，GCC 11.4.0） |
| 状态 | **实现与实现侧测试完成，待独立验证（m3-verifier / M3.V）与 lead 复核**；未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11；P-013；`audit/implementation/v111-m3-contract-review.md`（M3 头冻结）；`v111-m3-contract-report.md`；`v111-m3-unit-report.md`；`v111-architecture-plan.md` §5.4/§6/§9/§15/§18；`v111-verification-plan.md`（T5）；M1/M2 冻结头与实现约定 |
| 写区 | `src/v111/kernel/slots/**`、`src/v111/kernel/handover/**`、`src/v111/internal/slots/**`、`src/v111/internal/handover/**`、`src/v111/plugins/initial/kplug_slots_handover.c`、`tests/v111/{unit,negative,adversarial}/*m3_slots*`、`*m3_handover*`、本报告 |
| 未改动 | 公共头 `include/lvmps/**`；`Makefile`；`scripts/**`；`tests/v111/harness/**`；旧树 `src/runtime`/`tests/`；`external/`；D13 正文与提案；其他 lane 写区（protocol/assembly/unit/lifecycle/m4/m6b/m7）；未执行 git commit/push/reset/checkout |
| 边界 | 仅实现与实现侧测试；MPS 整项/G 门关闭由独立验证与 lead 判定；旧 309 与 M1/M2 证据不计入 M3 |

## 0 结论摘要

1. **槽位（slots）**：完整实现 `include/lvmps/kernel/slots.h` 全部 16 个 ops（configure/create_slot/get_slot/get_binding/resolve/bind/acquire/release/unbind/list_slots/broker_add_backend/broker_remove_backend/broker_select/broker_get_current/broker_list_backends/stats）。五态 EMPTY/BOUND/DRAINING/DRAINED/UNBOUND、单调 `binding_gen`（首次发布=1，每次 bind/fence/abort 重发布 +1）、`slot_epoch`（初始 1；UNBOUND 复用 bind 时 +1）、lease（非 gate 票据/非权限，旧代 lease 归原代，一次性 release，重复 release 拒绝）、稳定代理 backend（组级单调 `backend_gen`，add/remove/select 推进；backend 变化不改 `binding_gen`；identity-sensitive/required_backend_gen lease 固定 backend 并阻止其移除）。
2. **交接（handover）**：完整实现 `include/lvmps/kernel/handover.h` 全部 10 个 ops（configure/prepare/drain/fence/commit/abort/retire/get/export_baseline/stats）。六相 INIT→DRAINING→DRAINED→FENCED→COMMITTED→RETIRED + ABORTED/ISOLATED；prepare 关闭旧准入（槽位→DRAINING），drain 以 probe + 旧侧 live lease 全零为唯一 DRAINED 依据并冻结基线，fence 为唯一原子发布点（候选绑定代=g+1、TRIAL_ONLY、旧代零新准入），commit 重验并清 TRIAL_ONLY，abort 仅提交前且以**新 binding_gen** 恢复旧者，失败→ISOLATED（槽位→DRAINED，不发新权）；retire 要求旧引用/旧 pending/background 归零，残留→`retire_pending=1` 保持 COMMITTED 可重试。
3. **兼容性（MPS-47）**：普通交接要求 type pin、auth/constraint/disposal version、mode、协议 `content_hash`、`interface_hash` 一致与 handover class 规则；`CONTROLLED_UPDATE` 允许 type/auth/constraint/disposal/mode 变化（需受治理 op+证据+重验），旧 pin 保留在记录、新 pin 供候选；`DEFINITION_ADDITIVE` 允许同接口内容变化（需证据）；**`interface_hash` 变化任何交接都拒绝**（需重新分类/新装配）；UNKNOWN class 拒绝；REINIT_ONLY/降级需 `STATE_LOSS_ACK`；SERIALIZABLE 走 state_export（drain 冻结）/state_restore（fence 候选、abort 旧者）。
4. **重验/回调**：`revalidate` 在 prepare/fence/commit/abort 各调用恰一次（retire 不调用），`probe` 在 drain 轮询、FENCED abort、retire 调用；回调均在**无锁**状态执行（对抗测试在回调内做读写与冲突 mutation 验证无死锁）；非 LEGAL/非 OK 一律失败关闭；`state_export` 两段式、`export_baseline` 遵循 `lv_bytes_out` 语义；基线摘要为 FNV-1a 64。
5. **kplug 包装**：`kplug_slots_handover.so`（id `kplug.slots_handover`，FNV `0xabb7924f91a856bd`，version 1，kind GENERIC，无内核插件依赖）导出一个实例的 `lvmps_slots_ops_v1` 与 `lvmps_handover_ops_v1`（共享槽位/绑定/lease/backend 注册表）；init 创建、fini 销毁；第二个加载映射（复制 .so + 独立 loader）拥有独立状态。另提供 host 侧内部入口 `lvmps_slots_default_ops()` 与 `lvmps_slots_ops_for(arena,cells,gate)` 供 assembly stage 9 绑定（m3-protocol 已以 weak 符号接入）。
6. **测试（实现侧，公开 ABI + 真实 kplug）**：7 个 unit（194 checks）、19 个 negative（精确拒绝码/具名原因/零副作用）、3 个 adversarial（并发 lease、回调重入、fence/abort 竞争）。**在完整 v1.11 构建产物上 29/29 全部通过**；在独立 mini host 构建上同样 29/29 通过；race 测试额外 15 次连跑全绿。
7. **完整构建/套件现状**：`make BUILD=/var/tmp/lv-mps-m3-slots v111-build` 成功；`v111-test` 本次运行 summary `unit:63/69 negative:130/147 adversarial:37/40 total=256 passed=230 failed=26`——其中本 lane 29 项全 PASS；其余 26 项失败位于其他 lane 写区（m3-protocol/m3-lifecycle/m3-assembly/m4/m3-verifier 等相关：缺失二进制或断言失败，构建期间其他 lane 仍在落盘），**不属于本任务写区，未据以宣称 M3/任何 MPS 通过**。
8. **静态检查**：`make check-ascii` RC=0（123 files）；`check-headers.sh` PASS 41 公共头；本 lane 35 个文件 ASCII、无 stub/placeholder/TODO。
9. 未运行：`v111-harness`、独立验证 M3.V、真实 type/checker/auth 服务接入的 revalidate 集成（M4/M6a/M6b 后续）；不宣称任何 MPS 整项或 G 门通过。

## 1 交付物（全部在写区内；均未提交）

| 文件 | 行数 | 说明 |
|---|---:|---|
| `src/v111/kernel/slots/slots_service.c` | 1762 | 槽位/lease/稳定代理后端服务；host 默认/按实例 ops 注册表；handover 内部访问器 |
| `src/v111/kernel/handover/handover_service.c` | 2383 | 交接状态机、兼容性、重验/探测/基线/恢复、幂等/冲突、错误映射；组合服务 init/fini |
| `src/v111/internal/slots/slots_internal.h` | 198 | 槽位表/lease/backend 结构、内部访问器、默认 ops 注册表声明 |
| `src/v111/internal/handover/handover_internal.h` | 165 | 交接记录/服务结构、证据拷贝缓冲、组合 host 入口声明 |
| `src/v111/plugins/initial/kplug_slots_handover.c` | 120 | kplug 包装：descriptor + 两个 ops 导出 + init/fini |
| `tests/v111/unit/m3_slots_test_util.h` | 888 | 实现侧测试夹具：真实 loader/kplug/configure、真实回调桩、cell/op/evidence 辅助（仅公开头） |
| `tests/v111/unit/m3_slots_*`、`m3_handover_*` | 2361 | 7 个 unit 测试 |
| `tests/v111/negative/neg_m3_slots_*`、`neg_m3_handover_*` | 1289 | 19 个负例（LVMPS-NEG 协议） |
| `tests/v111/adversarial/adv_m3_slots_*`、`adv_m3_handover_*` | 606 | 3 个对抗测试 |
| `audit/implementation/v111-m3-slots-report.md` | — | 本报告 |

## 2 实现语义与契约落点

### 2.1 槽位、绑定代与 lease（slots.h）

- **身份/状态**：槽位由 `(realm, service_key)` 唯一（不删除）；`slot_id` 单调分配；`create_slot` 后 EMPTY、`slot_epoch=1`、`binding_gen=0`。`bind` 仅允许 EMPTY/UNBOUND；绑定后 BOUND 且 `binding_gen` 单调 +1（首次=1）。EMPTY 首次 bind 不改 epoch；UNBOUND 复用 bind 先校验 `expected_slot_epoch`（0=任意，否则必须等于**当前** epoch）再推进 epoch+1。`unbind` 仅 BOUND、零 live lease（**跨所有代**，旧代 lease 仍钉住 provider 上下文）、`expected_binding_gen` 匹配；之后 UNBOUND，`provider_kind=0`、provider 清零，保留死代 `binding_gen` 供诊断。BOUND/DRAINING/DRAINED 上 bind → `E_DRAINING/slot.state`。
- **resolve**：精确按 `(realm, service_key)` 查找；跨域裸键不可表达（未知→`E_OUT_OF_SCOPE/MISSING_COVERAGE/slot.unknown`）；仅 BOUND 成功；DRAINING/DRAINED→`E_DRAINING/slot.state`；EMPTY/UNBOUND→`E_NOT_READY/slot.state`。`get_slot/get_binding` 在任意槽位状态下返回快照（state 字段表达）；未知槽位→`E_STALE_HANDLE/slot.unknown`。
- **lease（非 gate 票据/非权限）**：`acquire` 在槽位锁内一次完成：校验 consumer/provider 存活（READY/RUNNING）、同 realm、槽位 BOUND、`expected_binding_gen`、`required_provider`、`expected_content_hash`、broker 当前 backend 与 `required_backend_gen`；分配唯一 lease_id 并登记到该 `(slot, binding_gen)`。`lease.op` 恒为 0（acquire 无 op 输入；明确不是票据）；受治理效果仍须过 gate。`release` 一次性：按 lease 表记录校验全部字段（slot/epoch/gen/provider/backend/consumer/协议身份）；旧代 lease 在新代发布后仍可 release；重复 release→`E_STALE_HANDLE/slot.lease` 且 `double_release_rejects++`。`lease_count` = 该结构所描述 binding_gen 的 live lease 数；`unbind`/broker remove 采用跨代/固定 backend 计数。
- **稳定代理**：`(broker, protocol_version, content_hash)` 组维护单调 `backend_gen`；`broker_add_backend` 仅登记、不自动设为 current（必须 `broker_select`），每次成功 add/remove/select 递增组代；`broker_current.backend_gen` 为当前组代；`broker_backend_record.backend_gen` 为登记时组代；`pinned_leases` 实时扫描 live lease 得出。`acquire` 时无 current→`E_NOT_READY/slot.broker`；`required_backend_gen` 不符→`E_STALE_HANDLE/BINDING_STALE/slot.broker`。identity-sensitive（或 `required_backend_gen!=0`）lease 固定 `backend/backend_gen` 并计 pinned，移除被固定 backend→`E_DRAINING/slot.broker`；非敏感 lease `backend=0/backend_gen=0`、不阻止 backend 移除。任何 backend 变化不改槽位 `binding_gen`（消费者无须整体重装）；identity-sensitive 消费者看到 backend 变化。
- **域隔离**：provider 与 broker/backend 必须与槽位/ broker 同 realm（否则 `E_OUT_OF_SCOPE/slot.scope` 或 `E_STALE_HANDLE/slot.provider`）；consumer 必须与槽位同 realm。跨域解析/绑定被拒。
- **FENCED 期间的槽位**：FENCED/COMMITTED/RETIRED 槽位保持 BOUND（只换 provider/生成代/绑定标志）；FENCED 时 `binding_flags=TRIAL_ONLY`，commit 清 0；FENCED 期间 `unbind` 被拒（`E_DRAINING/slot.state`，须先 commit/abort）。
- **容量/列表/统计**：`configure` 的 max_* 按契约常量上限钳制（slots≤128、leases≤256、每 broker backend≤64、总 backend/组=slots×每broker）；耗尽→`E_POOL_FULL/CAPACITY/slot.capacity`；`list_*` 短缓冲填 cap 项返回 `E_ARENA_FULL/CAPACITY/slot.capacity`，`*out_count` 为总数；`list_slots(realm=0)` 列出全部 realm。统计字段全部计数或实时扫描。

### 2.2 交接状态机与回调（handover.h）

- **prepare**：校验参数/控制记录/槽位 BOUND/`expected_binding_gen`/兼容性/基线声明/候选（存活、同 realm、≠旧 provider；BROKER 候选需存在 current backend 且 backend 存活）→ **调用 revalidate(PREPARE)**（无锁；info.phase=DRAINING、handover_id=0）→ 再锁复核槽位仍 BOUND 且代未变 → 建记录、槽位→DRAINING。失败不关旧准入、不建记录、不调用其它回调。
- **drain（轮询）**：每次调用 probe（无锁）；old_in_flight = max(probe.old_in_flight, 该槽全部 live lease)（DRAINING 时尚未 fence，所有 live lease 均属旧侧）；old_pending_writes/old_background 取 probe；三者全零才转 DRAINED 并把槽位→DRAINED、冻结基线（SERIALIZABLE 调用 state_export 两段式；非 SERIALIZABLE 空基线）；否则返回 `LV_OK` + phase DRAINING + 有效 counts（`drain_pending_observations++`）。probe 失败保持 DRAINING 并返回其错误。
- **fence**：仅 DRAINED；要求 `takeover_evidence` 非空；候选存活/同 realm/BROKER current backend 复核；**revalidate(FENCE)**（无锁）；new class=SERIALIZABLE 时先 state_restore（info.phase=DRAINED、abort_ctl 零、state=冻结基线）；成功后单次原子发布：槽位 BOUND、provider=candidate、binding_gen=old+1、binding_flags=TRIAL_ONLY、协议/class 换为 new、`new_binding_gen` 记录；phase=FENCED。任何失败保持 DRAINED 且无发布。
- **commit**：仅 FENCED；要求有效 `decision_op` 与非空 `decision_evidence`（否则 `E_NOT_READY/handover.decision`，未知决议不猜测）；复核槽位仍为候选代 BOUND；**revalidate(COMMIT)**（无锁）；成功清 TRIAL_ONLY、phase=COMMITTED。失败保持 FENCED（仍可 abort）。
- **abort**：仅 DRAINING/DRAINED/FENCED；FENCED 时先关闭候选新准入（槽位→DRAINING），要求 `candidate_stopped_evidence` 非空且 new 侧 in_flight=max(probe.new_in_flight, new_binding_gen 上 live lease)+pending/background 全零（否则 `E_DRAINING/handover.drain`，phase 仍 FENCED、槽位保持 DRAINING，可重试；期间 commit 被拒）；**revalidate(ABORT)**；冻结基线且旧 class=SERIALIZABLE 时 state_restore（info.abort_ctl.op 非零标识 abort 目标为旧 provider）；旧 provider 存活检查；成功以 `binding_gen+1` 重发布旧者（FENCED abort：g→g+1→旧者 g+2；未 fence abort：g→g+1，`new_binding_gen=0`），phase=ABORTED、`restored_binding_gen` 非零。重验/恢复/旧 provider 不可用任一失败→phase=ISOLATED、槽位→DRAINED、`residual_items=1/cleanup_ref=id`、返回错误；ISOLATED 无自动恢复。
- **retire**：仅 COMMITTED；probe 旧侧 in_flight=max(probe.old_in_flight, binding_gen<new_binding_gen 的 live lease)+pending/background 全零才转 RETIRED（槽位继续服务候选）；否则 `E_DRAINING/handover.retire`、`retire_pending=1/residual_items=1/cleanup_ref=id`、保持 COMMITTED 可重试、旧代不重开。cleanup_evidence 可选（无 cleanup 回调；残留以计数判定）。
- **CALLBACK 约定**：revalidate 的 `info` 在 prepare 为 DRAINING/handover_id=0；fence/commit 为对应阶段；abort 为 DRAINING/DRAINED/FENCED。state_restore：fence 调用时 info.phase=DRAINED 且 `abort_ctl.op` 全零（恢复到候选）；abort 调用时 `abort_ctl.op` 非零且 info.phase 为当前阶段（恢复到旧 provider）。probe 每次 drain 轮询、FENCED abort、retire 调用；绝不持锁调用回调。
- **幂等与 op 冲突**：记录 `prepare/drain/fence/commit/abort/retire_ctl` 的 op。相同 control.op + 同 actor 重放已成功步骤 → `LV_OK` + 既有 info（不重复回调/变更；prepare 还要求同 slot/candidate/expected_binding_gen）；同 op 用于不同步骤/不同 handover/不同 actor → `E_TYPE_MISMATCH/handover.control`；终态后不同 op → `E_NOT_READY/handover.phase`；ISOLATED 同 op 重放返回记录的 last_error。
- **单活跃交接**：同一槽位存在 DRAINING/DRAINED/FENCED 记录时拒绝新 prepare（`E_DRAINING/handover.phase`）；COMMITTED 后允许新交接（旧记录仍可 retire）。

### 2.3 兼容性与 class 规则（lv_handover_compat）

- 校验 `compat/baseline` 结构、flags、reserved；`old_handover_class/old_protocol_version/old_content_hash/old_interface_hash` 必须等于槽位当前绑定（否则 `E_STALE_HANDLE/handover.slot`）；`prepare.handover_class` 必须等于槽位当前 class；`old_handover_class` 同。
- **普通交接**（无 CONTROLLED_UPDATE）：type pin（`type_id/type_version/content_hash`；全零视为无 pin）必须完全相等；auth/constraint/disposal version、mode 必须相等；否则 type pin→`E_TYPE_MISMATCH/handover.compat`，auth/constraint/disposal/mode→`E_CONSTRAINT_CHANGED/handover.compat`。
- **CONTROLLED_UPDATE**：允许 type pin/auth/constraint/disposal/mode 变化；必须携带有效 `controlled_update_op` 与非空 `controlled_update_evidence`（缺失→`E_NOT_READY/handover.control`）。旧 pin 保留于 `info.compat.old_*`，新 pin 于 `new_*`；fence/commit 重验。
- **DEFINITION_ADDITIVE**：`content_hash` 变化仅在该标志 + 非空 `definition_additive_evidence` 下允许（且 protocol_version 必须变化）；否则 `E_TYPE_MISMATCH/handover.compat`；`content_hash` 相同而 version 不同→`E_TYPE_MISMATCH/handover.compat`。**`interface_hash` 变化任何交接（含 CONTROLLED_UPDATE）→`E_OUT_OF_SCOPE/handover.compat`**（须重新分类/新装配）。
- **class**：UNKNOWN 任一→`E_NOT_READY/handover.class`；`new=REINIT_ONLY` 或 `old=SERIALIZABLE 且 new!=SERIALIZABLE` 需 `STATE_LOSS_ACK`，否则 `E_TYPE_MISMATCH/handover.compat`；old=SERIALIZABLE 要求 `state_export`+`state_restore` 回调且 baseline `format!=0, digest_algo=1, scope!=0`；new=SERIALIZABLE 要求 `state_restore` 回调；非 SERIALIZABLE old 要求 `digest_algo=0`；`exclusions` 始终必填非空（≤256）；结构/格式问题→`E_INTERNAL/handover.args` 或 `E_TYPE_MISMATCH/handover.baseline`。
- **控制记录**：`struct_size`、`flags=0`、`auth_version!=0`、有效 `op`（全字段非零）、合法 `actor`；结构/零值→`E_INTERNAL/handover.control`；actor 未知/非存活→`E_OUT_OF_SCOPE/handover.control`；`control_gen` 仅记录不比较（M3 无控制代注册表）。evidence “存在”= kind!=NONE 或 data!=NULL 或 len>0 或 digest!=0；takeover/candidate_stopped 缺失→`E_NOT_READY/handover.state`，decision 缺失→`E_NOT_READY/handover.decision`。

### 2.4 并发、锁与资源

- 槽位服务独立互斥锁；交接服务互斥锁；锁序固定 handover → slots；CellCore 查询在槽位锁内进行（CellCore 不回调 slots/handover）。所有回调（revalidate/probe/state_export/state_restore）在**无任何锁**时调用。
- 每交接记录 `busy` 标志串行化“取快照→回调→提交”窗口；并发的 fence/abort/commit 在 busy 窗口内被拒（`E_DRAINING/handover.phase` 等），并在提交前重新锁定复核 phase/槽位状态/代际/候选，保证单发布点。
- 记录/表容量：槽位/lease/backend/group 由 configure 一次性分配；交接记录表为 `min(max_handovers, LVMPS_HANDOVER_MAX=32)` 且历史记录不回收（用尽→`E_POOL_FULL/handover.capacity`）；证据负载复制入记录自有缓冲（最多 64 字节，超出截断但保留 digest/kind/version）；基线字节为堆缓冲，服务销毁时释放。
- 失败路径不产生部分状态：prepare/fence/commit 失败不发布；drain 导出失败不标 DRAINED；abort 失败按 ISOLATED 记残留；retire 残留保持 COMMITTED。

### 2.5 kplug 包装与 host 集成

- `kplug_slots_handover.c`：`plugin_id="kplug.slots_handover"`、`plugin_id_hash=0xabb7924f91a856bd`、version 1、kind GENERIC、无依赖；`lvmps_kernel_plugin_v1`、`lvmps_slots_ops_v1`、`lvmps_handover_ops_v1`；init 调用 `lvmps_slots_handover_service_init` 创建组合状态（slots+handover 共享注册表；env->cells 必需）；fini 销毁并清空导出指针；init 失败不保留半状态；每个加载映射一个实例。
- host 内部入口（`internal/slots/slots_internal.h`，供 assembly 等 M3 lane）：`lvmps_slots_default_ops()`（首个已 configure 的活动实例，否则 NULL）；`lvmps_slots_ops_for(arena,cells,gate)`（按 slots.configure 时保存的三指针精确匹配；0 或多于 1 匹配返回 NULL，fail closed）。m3-protocol 已在 `assembly_service.c` 以 weak 符号调用 `lvmps_slots_ops_for` 实现 stage 9 槽位绑定；本 lane 已与其对齐“未配置/无匹配→stage 9 失败关闭、不半发布”。
- configure 顺序：slots 与 handover 各自 configure，顺序不限；`handover.prepare` 要求 slots 已 configure（否则 `E_NOT_READY/handover.slot`）；configure 均要求传入的 cells 与 env->cells 相同；缺 cells/revalidate/probe → `E_NOT_READY`；重复 configure → `E_NOT_READY`；无部分初始化。

## 3 头未钉死处的实现裁定（需 lead/独立验证知悉）

| # | 事项 | 实现选择 | 理由/影响 |
|---:|---|---|---|
| 1 | `prepare.handover_class` | 必须等于槽位当前 class（= compat.old_handover_class）；新 class 由 compat.new 表达 | 与 slots 绑定 class 语义一致；已告知 m3-verifier |
| 2 | `info.handover_class` | 交接开始时槽位（旧）class；新 class 看 compat.new 或 fence 后槽位绑定 | 记录保留旧视角；测试按此断言 |
| 3 | FENCED/COMMITTED 槽位状态 | 保持 BOUND；仅 binding_flags TRIAL_ONLY/0 与 provider/gen 变化 | slots.h 只有五态，handover phase 独立变量 |
| 4 | ISOLATED 槽位状态 | 置 DRAINED（不接新准入） | “停止发新权”；可观察且无新状态 |
| 5 | FENCED 期间 unbind | 拒绝（E_DRAINING/slot.state） | 防绕过 handover；须先 commit/abort |
| 6 | 单活跃交接 | DRAINING/DRAINED/FENCED 记录存在时拒绝同槽新 prepare；COMMITTED 后允许 | 对齐“commit 后允许新交接” |
| 7 | abort@FENCED 关闭候选准入 | 进入 abort 即把槽位 DRAINING；失败（候选未清）时保持 FENCED+DRAINING，commit 被拒、可重试 abort | “冻结候选新工作/失败停止发新权” |
| 8 | ISOLATED 重试 | 同 op 返回记录 last_error；不同 op→E_NOT_READY/handover.phase；无自动恢复 | 不虚报撤回、不静默恢复 |
| 9 | 幂等重放 | 同 op+同 actor 成功步骤重放返回既有 info；同 op 异参/异步骤/异 actor 冲突 | D13 §10.5 同操作标识去重 |
| 10 | 旧代 lease 计数 | drain 计该槽全部 live lease；retire 计 binding_gen<new 的 live lease；abort@FENCED 计 new_binding_gen 上 live lease | 覆盖 abort 重发布后残留旧代 lease 的场景 |
| 11 | retire cleanup_evidence | 可选；残留仅由 probe/lease 计数判定 | 无 cleanup 回调；计数即可观察失败注入 |
| 12 | `lv_slot_lease.op` | 恒为 0 | acquire 请求无 op；lease 非票据/非权限 |
| 13 | 槽位/交接拒绝的 fault fact | 不自动 emit；同步返回 diag（gate 层负责门拒绝事实） | 契约未要求 slots/handover 写故障事实；避免共享 fault log 容量副作用 |
| 14 | 交接记录容量 | 总记录数 ≤ min(max_handovers,32)，不回收历史 | 保留 get/幂等；用尽 E_POOL_FULL；后续如需长运行可扩大/回收（L0 或实现优化） |
| 15 | 证据拷贝 | 记录内复制 ≤64B；超出截断并保留 digest/kind/version/len 截断值 | 证据非授权依据；防悬空借用指针 |
| 16 | broker add 不自动选中 | 必须显式 broker_select | 契约“current backend”需显式选择；无 current→acquire E_NOT_READY |
| 17 | required_backend_gen!=0 | 作为固定 backend 的 pin（即使未置 IDENTITY_SENSITIVE） | 消费者已观察代，固定以免 backend 被移除 |
| 18 | 跨 realm consumer/backend | consumer 必须同槽位 realm；broker/backend 必须同 realm | MPS-03 域隔离；已告知 m3-verifier |
| 19 | revalidate 在 retire | 不调用（枚举保留 RETIRE 但头注释只列 prepare/fence/commit/abort） | 匹配头注释与测试口径；retire 不授予新权 |
| 20 | revalidate 回调可见相位 | prepare=info.phase DRAINING/id=0；其余为当前 phase；abort restore 以 abort_ctl.op 非零区分 | state_restore 回调据此区分候选/旧者目标 |

## 4 T5 MPS 覆盖映射（本 lane 证据边界）

| MPS | 本 lane 覆盖 | 证据/测试 | 未由本 lane 覆盖 |
|---|---|---|---|
| 01 | 槽位/交接提供同一计划/固化模板可重复实例化的服务发布与旧/新代切换基础 | slots lifecycle、handover commit/abort、plugin 多实例 | 任务模板动态展开/固化、授权/额度不继承（lifecycle/protocol lane） |
| 04 | assembly stage 9 通过 `lvmps_slots_ops_for` 绑定槽位；bind 校验既有槽位/协议身份/不可半发布；失败保留旧服务 | plugin 测试、slots bind 负例；m3-protocol assembly 集成测试（他 lane） | 九阶段逆向撤回/四段配置/协议先于实现（m3-protocol） |
| 10 | 旧代 lease 计入排空；旧代 acquire 拒绝；旧 lease 在 abort 后仍归原代并阻止 unbind；retire 等旧侧归零；失败不复活旧代 | commit/abort/serializable、`neg_m3_slots_stale_binding`、`neg_m3_handover_drain_pending` | 依赖视图/索引/清理（M5）、恢复（M6b） |
| 11 | 全状态机、单发布点、旧代零新准入、排空三类（probe+lease）、abort 仅提交前且新代恢复、commit 重验、幂等/冲突、fence/abort 竞争、abort 后 ISOLATED、retire 残留 | commit/abort/serializable/broker、6 个 handover 负例、race/callback-reentry | 崩溃切面持久性（M6b）、真实 gate 票据（M0/assembly 集成） |
| 25 | 每 realm 独立槽位/解析；稳定代理隐藏 backend 更换（不改 binding_gen）；identity-sensitive 固定 backend；backend 移除受 pin 约束 | broker 测试、compat（broker 候选）、`neg_m3_slots_broker_pinned_remove` | 协议实例定义/模块组（m3-protocol） |
| 26 | 槽位解析/服务条件与“提供者存在/协议内容/当前 backend”分别校验；未就绪不返回绑定 | slots resolve/acquire/broker 负例 | 协议系统 vs 模块组职责、三条件调用闭环（m3-protocol） |
| 27 | 交接不改变控制权；control_gen 仅记录 | 实现约定 + compat/commit 测试（控制记录） | 元协议 install_meta/控制代切换（m3-protocol） |
| 30 | `kplug.slots_handover.so` 经真实内核插件 loader 装载（id/hash/version/ABI/符号）；两 ops 同实例；第二映射独立；无隐式特权 | plugin 测试、负例 `configure_missing` | 内核清单=实际装载、初始材料顺序（m1-init/lead） |
| 45 | 交接 retire 清理旧引用/残留；wrapper unload；无桩 | commit（retire 残留/重试）、`neg_m3_handover_retire_residual` | live 引用 guard/type/checker tombstone（m3-lifecycle/MPS-45 其他 lane） |
| 47 | 普通 vs CONTROLLED_UPDATE、DEFINITION_ADDITIVE、interface 变化一律拒、type pin/auth/constraint/disposal/mode 一致性、class 规则、fence/commit/abort 重验、失败关闭、旧/新 pin 保留、双准入防护（单发布点/旧代零准入）、服务权不改变生命周期 | compat、serializable、commit/abort、8 个兼容/重验/class 负例 | 真实 type/checker/CIC/auth 绑定查询接入 revalidate（M4/M6a/assembly 后续实现与独立验证） |

**不宣称**：任何 MPS 整项、G1–G7 门或 M3 切片通过；需 m3-verifier 独立探针（不复用本报告预期表）与 lead 复核。

## 5 测试与证据（WSL Ubuntu 22.04，GCC 11.4.0；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`，HEAD `e1f1a39` + 未提交工作树）

### 5.1 测试清单（29 项）

**unit（7 个，194 checks，全部 PASS）**

| 测试 | checks | 覆盖要点 |
|---|---:|---|
| `m3_slots_lifecycle_test` | 31 | create/duplicate/EMPTY→BOUND→UNBOUND 复用、epoch/binding_gen、resolve/跨域、旧代 acquire、lease/重复 release、unbind 需零 lease、list 短缓冲、stats |
| `m3_slots_broker_test` | 37 | 无 backend→E_NOT_READY、add 不选中、重复/select/add-remove 代际、binding_gen 稳定、identity-sensitive 固定 backend、pinned remove 拒绝、required_backend_gen、current 清除、重加 backend |
| `m3_slots_handover_plugin_test` | 25 | 真实 loader 装载、descriptor/id-hash、两 ops 同实例/共享注册表、configure 缺 revalidate/probe/cells/struct 失败关闭、重复 configure、第二映射独立状态 |
| `m3_handover_commit_test` | 36 | 全流程、probe/lease 排空门、fence 前拒绝、TRIAL_ONLY、旧代拒绝、commit 清 trial、重验三点、幂等/op 冲突、prepare 重放、abort@commit 拒、retire 残留与重试、生命周期不变、回调内只读重入 |
| `m3_handover_abort_test` | 27 | FENCED abort 候选 lease 阻塞/关准入/重验一次/旧者新代恢复；DRAINING abort；旧 lease 阻止 unbind；幂等/异 op 拒；retire@ABORTED 拒 |
| `m3_handover_serializable_test` | 20 | state_export 两段式/基线摘要/export_baseline 语义、export 失败不冻结可重试、fence restore 到候选（abort_ctl 零）、abort restore 到旧者（abort_ctl 非零）、SERIALIZABLE→REINIT+ACK 无 restore |
| `m3_handover_compat_test` | 18 | CONTROLLED_UPDATE 改 type/auth/constraint/disposal/mode、DEFINITION_ADDITIVE 新内容/版本、旧 content_hash 拒绝、broker 候选 + identity-sensitive trial lease |

**negative（19 个，全部按 LVMPS-NEG 协议精确拒绝/零副作用 PASS）**

`neg_m3_slots_bind_bound`(E_DRAINING/slot.state)、`neg_m3_slots_unbind_lease`(E_DRAINING/slot.lease)、`neg_m3_slots_stale_binding`(BINDING_STALE/slot.binding)、`neg_m3_slots_cross_realm`(E_OUT_OF_SCOPE/MISSING_COVERAGE/slot.unknown)、`neg_m3_slots_broker_pinned_remove`(E_DRAINING/slot.broker)、`neg_m3_slots_duplicate`(E_TYPE_MISMATCH/slot.duplicate)、`neg_m3_handover_abort_after_commit`(E_NOT_READY/handover.phase)、`neg_m3_handover_compat_type`(E_TYPE_MISMATCH/handover.compat)、`neg_m3_handover_interface_change`(E_OUT_OF_SCOPE/handover.compat)、`neg_m3_handover_revalidate_problem`(E_OUT_OF_SCOPE/handover.revalidate)、`neg_m3_handover_drain_pending`(E_DRAINING/handover.drain)、`neg_m3_handover_abort_isolated`(E_OUT_OF_SCOPE→ISOLATED)、`neg_m3_handover_retire_residual`(E_DRAINING/handover.retire+retire_pending)、`neg_m3_handover_commit_unknown_decision`(E_NOT_READY/handover.decision)、`neg_m3_handover_class_unknown`(E_NOT_READY/handover.class)、`neg_m3_handover_controlled_auth`(E_CONSTRAINT_CHANGED/handover.compat)、`neg_m3_handover_serializable_missing_ack`(E_TYPE_MISMATCH/handover.compat)、`neg_m3_handover_retire_before_commit`(E_NOT_READY/handover.phase)、`neg_m3_handover_configure_missing`(E_NOT_READY/handover.args)。

**adversarial（3 个，全部 PASS）**

| 测试 | checks | 覆盖要点 |
|---|---:|---|
| `adv_m3_slots_concurrent_lease` | 9 | 3 worker 并发 acquire/release + controller 反复 unbind(零 lease)/rebind；绑定代单调不复用、lease id 唯一、acq=rel、零 double release、终态 UNBOUND |
| `adv_m3_handover_callback_reentry` | 9 | 回调内只读 get/get_binding 成功；FENCE 回调内 commit、ABORT 回调内 fence 均被 busy 窗拒绝且不记录；外层转换完成、无死锁 |
| `adv_m3_handover_fence_abort_race` | 3 | 20 轮 fence/abort 竞争（交替先后、revalidate 延时扩大窗口）：恰一方获胜、旧代不复用、槽位绑定与记录一致、终态可准入；15 次连跑全绿 |

### 5.2 执行记录

| # | 命令 | 结果 |
|---:|---|---|
| 1 | `make BUILD=/var/tmp/lv-mps-m3-slots v111-build`（全树整合构建） | RC=0；生成 `liblvmps_v111.a`；本 lane 源文件无警告（`-Werror` 全开） |
| 2 | `make BUILD=/var/tmp/lv-mps-m3-slots v111-test` | 运行完成；summary `unit:63/69 negative:130/147 adversarial:37/40 total=256 passed=230 failed=26`；**本 lane 29 项全部 PASS**；26 项失败均在其它 lane 写区/在途文件：negative 17 项中尾部可见 14 项（m3-lifecycle 1 断言失败 + m3-protocol 4 缺失二进制 + m4 9 缺失二进制），另 3 项未在截断输出中显示、未核对；adversarial 3 项（m3-assembly 1 缺失二进制 + m3-lifecycle 1 断言失败 + m4 1 缺失二进制）；unit 6 项失败不在本 lane 7 个 unit（已逐一在完整构建上复跑 7/7 通过），系在途 lane 文件；本 lane 29 项全部复跑通过；其余失败非本任务写区，未修改、未据以宣称通过 |
| 3 | 在 #1/#2 的完整构建产物上直接运行本 lane 29 个测试二进制（`/var/tmp/lv-mps-m3-slots/v111/tests/{unit,negative,adversarial}`，`LVMPS_V111_KPLUG_DIR=/var/tmp/lv-mps-m3-slots/v111/kplug`） | `M3SLOTS_FULL_BUILD pass=29 fail=0`；unit 194 checks、adv 21 checks、negative 19 精确拒绝（每条恰 1 行 `LVMPS-NEG-RESULT exit=1 reason=<declared> side_effect=0`） |
| 4 | 独立 mini host 构建（`/var/tmp/m3build`：arena/handle/CellCore/loader + 本 lane 源码；重新编译全部对象与 `kplug_slots_handover.so` 后运行 29 项） | 29/29 PASS（同上 checks）；用于排除其它 lane 在途改动影响 |
| 5 | race 测试连跑 15 次 | 15/15 PASS（`adv_m3_handover_fence_abort_race` 并发窗口） |
| 6 | `make check-ascii` | RC=0：`OK ascii: 123 files` |
| 7 | `bash tests/v111/harness/check-headers.sh` | RC=0：`PASS: 41 public headers compile standalone ...`（lead 已整合 M3 头） |
| 8 | 本 lane 35 个文件 ASCII/关键字扫描 | 全 ASCII；无 placeholder/stub/TODO/FIXME |
| 9 | 未执行（显式） | `v111-harness`；M3 独立验证（m3-verifier）；真实 type/checker/CIC/auth 绑定的 revalidate 集成；崩溃持久性/恢复（M6b）；跨进程/性能（M8） |

### 5.3 说明

- 测试夹具（`m3_slots_test_util.h`）仅使用公开头（`include/lvmps/kernel/{slots,handover,plugin,cell,...}.h`）与真实 `kplug_slots_handover.so`（经 `lvmps_plugin_loader_load/resolve`）；不读实现内部头、不复用实现预期表；handover 回调为测试配置的真实回调函数，可注入返回值/计数/失败。
- 负例均校验：精确错误码 + 精确 `diag.reason` + `diag.detail` token、零副作用（绑定/槽位/记录状态部分或全部回读核对）、正常退出码 1 与单行结果。
- 完整 `v111-test` 的 26 项失败非本 lane 引入；在汇总时已与 M3 其它 lane 在途状态区分。最终全绿由 lead 在冻结快照重跑。

## 6 未覆盖 / 风险 / 显式保留

1. **无独立验证**：本报告仅为实现侧测试；M3.V 独立探针（m3-verifier）尚未对本实现出结论；不宣称 MPS-11/25/47 等通过。
2. **revalidate 的真实绑定查询**：契约要求重验当前授权/类型/检查器/配额/模式绑定，但 M3 头把 revalidate 定义为调用方配置回调；本实现对其 fail-closed 并与 gate 形 `lv_hook_decision` 对接，测试以受控回调注入 PROBLEM/UNDECIDABLE/错误码/重入。真实 type_system/checker/CIC/auth 的查询接线属于 assembly/后续 M4/M6a 集成，未在本 lane 验证；若真实回调恒 LEGAL 则是集成层假通过风险，需独立验证注入撤销/版本变化/检查器不可用。
3. **TRIAL_ONLY 未由 gate 强制**：仅在 `binding_flags`/`lease.binding_flags` 暴露；M3 gate 不解释 slot flags。fence↔commit 之间外部效果约束依赖 M6a effects/disposal 或调用方遵守；独立验证可检查可见性，不能据本实现声称 MK 级强制。
4. **持久性/恢复**：基线字节、交接记录、backend 注册、lease 均内存态；无崩溃恢复/持久化（M6b）。恢复集成可读 `lv_handover_info.cleanup_ref/residual_items/retire_pending/last_counts` 与 `lv_lifecycle_event`，但本 lane 未实现崩溃后重建；M2 快照/retirement record 不在本 lane。
5. **控制代**：`control_gen` 仅记录；M3 无控制代注册表，无法拒绝“过期 control_gen”；由 meta protocol/控制面（M3 protocol/M6c）校验。
6. **容量与回收**：交接历史记录不回收（≤32）；长运行多次交接需增大上限或后续实现回收策略；槽位/lease/backend 容量由 configure 决定并受契约常量钳制。
7. **证据大小**：记录内证据最多复制 64 字节；更大证据保留截断长度与 digest（不用于安全判定）；如需完整证据由调用方/持久层保存。
8. **无 fault fact**：slots/handover 拒绝不写 fault log；若验证期望拒绝产生故障事实，应由 gate/调用门层记录（本 lane 未越权代写）。
9. **跨 realm**：本实现要求 consumer/backend 与 realm 一致；如后续允许跨域代理/远程面孔（M8），需扩展契约与实现。
10. **class 升级/降级矩阵**：REINIT_ONLY→SERIALIZABLE 视为升级（需 state_restore、无需 ACK）；SERIALIZABLE→STATELESS 需 ACK；REINIT_ONLY→STATELESS 需 ACK（因 new=REINIT 规则外，old=REINIT→STATELESS 无状态损失，不要求 ACK）。头注释未穷举所有组合，已按“任何声明状态损失的新 REINIT 或从 SERIALIZABLE 降级需 ACK”实现；如 lead 有更严格口径请裁定（L0/实现可调）。
11. **真实 kplug 初始材料清单**：`kplug.slots_handover.so` 已可被 v111-plugins 构建/被 loader 装载；是否加入初始材料 7 件套清单/顺序由 lead/m3-init 统一（本 lane 未改 initial plan/Makefile）。
12. **完整套件未全绿**：当前树其它 lane 仍在落盘；本报告只对 29 项本 lane 测试与已述静态检查负责。

## 7 复跑命令（WSL Ubuntu，仓库根）

```sh
make BUILD=/var/tmp/lv-mps-m3-slots v111-build
make BUILD=/var/tmp/lv-mps-m3-slots v111-test     # 当前树其它 lane 在途，全绿待 lead 冻结快照
# 本 lane 29 项（完整构建产物）：
B=/var/tmp/lv-mps-m3-slots/v111
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/unit/m3_slots_lifecycle_test
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/unit/m3_slots_broker_test
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/unit/m3_slots_handover_plugin_test
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/unit/m3_handover_commit_test
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/unit/m3_handover_abort_test
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/unit/m3_handover_serializable_test
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/unit/m3_handover_compat_test
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/adversarial/adv_m3_slots_concurrent_lease
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/adversarial/adv_m3_handover_callback_reentry
LVMPS_V111_KPLUG_DIR=$B/kplug $B/tests/adversarial/adv_m3_handover_fence_abort_race
# 负例：$B/tests/negative/neg_m3_{slots,handover}_* 期望 exit=1 + 单行 LVMPS-NEG-RESULT
make check-ascii
bash tests/v111/harness/check-headers.sh
```

## 8 协调记录与交付清单

- **lead**：task-39 写区与目标；按 M3 冻结头实现；未改公共头/Makefile/scripts/harness/旧树/external/D13；未提交。
- **m3-protocol**：约定 `lvmps_slots_default_ops()` 与按实例 `lvmps_slots_ops_for(arena,cells,gate)`（0/多匹配→NULL fail closed）；已告知 kplug id/hash、configure 顺序、stage 9 绑定/撤回约定；其 `assembly_service.c` 已以 weak 符号接入 `lvmps_slots_ops_for`。
- **m3-verifier**：已告知全部头未钉死约定（prepare/info class、单活跃交接、op 冲突、abort@FENCED/ISOLATED、retire 残留、evidence 判定、回调调用点与相位、真实行为）；待其独立黑盒验证反馈。
- **m3-lifecycle**：写区互斥（slots/handover vs lifecycle/assembly/retire）；交接不改变生命周期所有权/状态（commit 测试断言旧/候选 Cell 保持 RUNNING）；retire guard/type tombstone 归其写区（handover retire 只清理交接自身旧引用/残留）。
- **交付清单**：上述 5 个源码/内部头文件 + 7 unit + 19 negative + 3 adversarial + 测试夹具 + 本报告；均在写区内，未提交。
- **待 lead/独立验证**：§3 裁定的确认（尤其 class 矩阵、handover_class 语义、单活跃交接、ISOLATED 后行为）；TRIAL_ONLY 强制点归属；是否将 `kplug_slots_handover` 纳入初始材料清单；真实 revalidate 绑定接线与独立故障注入。

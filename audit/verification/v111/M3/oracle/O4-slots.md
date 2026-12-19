# O4 槽位五态 / lease / 稳定代理 / 身份敏感（M3-P04）

依据：D13 §10.1、§10.3、§10.5；kernel/slots.h 头注释与错误表；T5 MPS-10/11/25/26；m3-slots 对齐回信（作为实现约定，不替代头）。oracle 独立于实现。

## 1 状态与代际

- 槽位身份 (realm, service_key) 唯一；create_slot 后 EMPTY（slot_epoch 初始 1，binding_gen 0）；protocol_id 稳定。
- bind：仅 EMPTY/UNBOUND；首次 bind → BOUND，binding_gen=1；UNBOUND 再次 bind 前 slot_epoch+1，binding_gen+1；expected_slot_epoch 非 0 且不等于当前 → E_STALE_HANDLE/BINDING_STALE/slot.binding，无状态变化；BOUND/DRAINING/DRAINED 上 bind → E_DRAINING/slot.state。
- provider 校验：provider 存在且存活（否则 E_STALE_HANDLE/slot.provider）；同 realm（跨 realm → E_OUT_OF_SCOPE/slot.scope）；协议/接口/content 不匹配 → E_OUT_OF_SCOPE/slot.protocol 或 E_TYPE_MISMATCH/slot.protocol；未知槽位 → E_STALE_HANDLE/slot.unknown。
- resolve(realm, service_key)：仅 BOUND 成功（EMPTY/UNBOUND → E_NOT_READY/slot.state；DRAINING/DRAINED → E_DRAINING/slot.state）；未知 → E_OUT_OF_SCOPE/MISSING_COVERAGE/slot.unknown；跨域同名键不命中；API 无裸名称跨域解析。
- get_binding：EMPTY/UNBOUND 也返回 LV_OK（state 表明）；返回 state/provider_kind/binding_gen/slot_epoch/provider/content_hash/interface_hash/handover_class/binding_flags/lease_count。
- unbind：仅 BOUND 且零 live lease（所有代）；有 lease → E_DRAINING/slot.lease，状态保持；成功 → UNBOUND（provider_kind=0；binding_gen 保留死代，不重置）；旧 binding_gen 不再接受 acquire；slot_epoch 在下次 bind 递增。
- 槽位复用：unbind 后重新 bind 的新 binding_gen 严格大于旧值（单调）；旧 lease 归旧代，可在新代发布后 release，且不增加新代 lease_count。

## 2 lease（acquire/release）

- acquire 在一个同步边界内：选当前绑定→确认可接收→取存活引用→登记在途；返回 lease（slot/epoch/binding_gen/provider/backend/backend_gen/binding_flags/content/interface/consumer/op）。
- 校验：EMPTY/UNBOUND → E_NOT_READY/slot.state；DRAINING/DRAINED → E_DRAINING/slot.state；expected_binding_gen 非 0 且 != 当前 → E_STALE_HANDLE/BINDING_STALE/slot.binding；expected_content_hash 非 0 不符 → E_TYPE_MISMATCH/slot.protocol；required_provider 不符 → E_OUT_OF_SCOPE/slot.provider；consumer/provider 未知/死 → E_STALE_HANDLE/slot.provider；容量 → E_POOL_FULL/slot.capacity。
- lease 非 gate 票据/非权限：仅 API 记录与计数；不能凭 lease 产生受治理效果（由 gate 层另验；M3 只验证 lease 不创建 gate 票据/不改 gate 版本）。
- release：一次性；重复 release → E_STALE_HANDLE/slot.lease（stats.double_release_rejects 递增）；未知 lease 同；release 后 lease_count 减一、对应代在途减一；不改变 binding_gen/槽位状态。
- 旧代 lease：fence/abort 产生新 binding_gen 后，旧 lease 仍计入旧代；旧 binding_gen 的 acquire 被拒；旧 lease 可 release 且只清旧代计数。
- unbind/broker 移除受 lease 约束：有等价 live lease（对应代/被固定 backend）→ E_DRAINING/slot.lease 或 slot.broker。
- identity-sensitive：flags 含 IDENTITY_SENSITIVE（或 required_backend_gen 非 0）时，lease 固定当前 backend 与 backend_gen，lease.backend/backend_gen 非零并计入 pinned；非敏感 lease backend=0/backend_gen=0。identity-sensitive 消费者不得被代理隐藏后端变化：backend 切换后旧 lease 仍指向原 backend；新 acquire 返回新 backend/新 backend_gen。
- 统计：acquires/releases/double_release_rejects/stale_binding_rejects/state_rejects/capacity_rejects 等与操作一致；计数非空。

## 3 稳定代理（broker）

- 槽位绑定 provider_kind=BROKER（broker cell）时，broker 注册后端（broker_add_backend）：每 (broker, protocol_version, content_hash) 组维护后端集与单调 backend_gen；add/remove/select 每次成功都推进 backend_gen。
- 关键不变量：backend 变化（add/select/remove）不改变槽位 binding_gen；普通消费者 acquire 仍看到相同 binding_gen；identity-sensitive 消费者看到 backend/backend_gen 变化并固定到观察时的 backend（租约 pin）。
- add 只登记不自动 current；select 才成为 current；acquire 时无 current → E_NOT_READY/slot.broker；重复 add → E_TYPE_MISMATCH/slot.broker；未知 remove/select → E_STALE_HANDLE/slot.broker；backend 跨 realm/未知 → E_OUT_OF_SCOPE/slot.scope 或 E_STALE_HANDLE；required_backend_gen 非 0 不符 → E_STALE_HANDLE/BINDING_STALE/slot.broker。
- 移除被 lease 固定的 backend → E_DRAINING/slot.broker，保持后端与 lease；移除未被固定的后端允许（若为 current 则 current 变化，后续 acquire 按新情况）。
- broker 不替后端授予权限：后端访问仍过 gate/类型/约束（M3 只验证槽位层不引入权限；跨服务调用 M4/M6a）。
- broker_get_current/broker_list_backends：current 的 backend/backend_gen 与记录一致；列表短缓冲 E_ARENA_FULL、总数正确。

## 4 错误映射

- 参数/struct_size/flags/reserved/零 id：E_INTERNAL/slot.args。
- 未知 slot/lease/epoch：E_STALE_HANDLE/slot.unknown / slot.lease / slot.binding。
- 未知 (realm,service_key)：E_OUT_OF_SCOPE/MISSING_COVERAGE/slot.unknown。
- 重复槽位：E_TYPE_MISMATCH/TYPE_MISMATCH/slot.duplicate。
- bind 于非 EMPTY/UNBOUND：E_DRAINING/slot.state；acquire 于 DRAINING/DRAINED：E_DRAINING/slot.state；acquire 于 EMPTY/UNBOUND：E_NOT_READY/slot.state。
- unbind 有 lease：E_DRAINING/slot.lease；broker 移除被固定：E_DRAINING/slot.broker。
- 容量：E_POOL_FULL/CAPACITY/slot.capacity。

## 5 对应探针用例（M3-P04）

S1 槽位五态与非法转换（bind/acquire/resolve/unbind 各状态）；S2 binding_gen 单调、epoch 复用、旧 expected 拒绝；S3 lease 生命周期/计数/重复 release/旧代 lease 归属/旧代 acquire 拒绝；S4 unbind live lease 拒绝→release 后成功；S5 跨域 resolve 隔离与 get_binding EMPTY/UNBOUND；S6 broker backend add/select/remove：backend_gen 推进而 binding_gen 不变；S7 identity-sensitive 固定 backend、后端切换可见/旧 lease 仍原 backend；S8 移除被固定 backend 拒绝；S9 非敏感 acquire 不固定；S10 列表/统计/错误映射/容量。

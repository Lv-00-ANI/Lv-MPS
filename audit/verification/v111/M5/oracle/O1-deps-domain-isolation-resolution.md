# O1 依赖目录、域隔离与解析状态（M5-P01）

依据：`include/lvmps/kernel/deps.h` L20–215（D/R/V、域隔离、发布、解析顺序、错误映射）、`kernel/views.h` L38–119/L154–282；架构 §9.1–9.3；T5 MPS-03/37。

## 1 域隔离与无裸名
- 所有 API（declare/resolve/announce/get_provider/candidate_index/refresh/view/actual_refs）都要求非零 realm；探针不调用任何“裸名解析”入口（头中不存在此类操作）。
- realm A: (realmA, "svc") 发布 provider PA；realm B 没有发布。消费者 CB 在 realm B 声明并 refresh：required 边必须 `UNSATISFIED` + `deps.provider_absent`，不能解析到 PA，provider/user 字段不得指向 A 的发布。
- 对照：在 realm B 发布 PB 后再次 refresh，CB 变 SATISFIED 且 provider==PB、provider_gen==PB 发布的代。
- 同键异协议：realm A 当前发布 content_hash=H1；消费者要求 content_hash=H2（protocol_id 相同）：state CONFLICT + `deps.protocol_conflict`，绝不合并绑定。

## 2 解析判定顺序（首失败决定 state/detail）
必需边：
1. 无当前发布 → UNSATISFIED / `deps.provider_absent`，last_error=E_NOT_READY / NOT_READY。
2. 提供者 Cell 的 committed 视图未就绪（由 deps 已发布视图驱动；例如提供者自己有一条 required 等待边且未 publish/或 committed 不满足）→ UNSATISFIED / `deps.provider_not_ready`。
3. protocol content_hash 不同 → CONFLICT / `deps.protocol_conflict`，E_TYPE_MISMATCH/TYPE_MISMATCH。
4. 同 content_hash、边 interface_hash 非零且不同 → CONFLICT / `deps.interface_conflict`。
5. 边 required capability 不在发布 capabilities → UNRESOLVABLE / `deps.capability_missing`，E_UNJUDGED/MISSING_COVERAGE。
6. PIN_PROVIDER 且 provider/gen 与 pin 不符 → CONFLICT / `deps.pin_conflict`（required_provider_gen 0 接受该 provider 任意代）。
7. broker 且 backend 为零 → 必需 UNSATISFIED / `deps.backend_absent`（可选 → OPTIONAL_ABSENT）。
8. PIN_BACKEND 且 backend/backend_gen 与发布不符 → CONFLICT / `deps.backend_pin_conflict`。
9. (IDENTITY_SENSITIVE 或 PIN_BACKEND) 且发布 backend_visible==0 → UNRESOLVABLE / `deps.identity_hidden`，E_OUT_OF_SCOPE/OUT_OF_SCOPE，且不暴露 backend 字段（backend=0/backend_gen=0/backend_visible=0）。
10. 以上全过 → SATISFIED，last_error=LV_OK、state_detail=NULL；源/kind 与发布一致；DIRECT 的 backend/backend_gen/backend_visible 全零。

可选边：无发布或 backend 缺失 → OPTIONAL_ABSENT；按 views.h 字段注释 last_error=LV_OK、state_detail=NULL（deps.h L68 的 `deps.optional_absent` 注释与 views.h L233–236 字段规则冲突；契约报告 §4 裁定以 views.h 字段规则为准，oracle 采用裁定并在报告登记歧义）。可选边其他失败按同一判定顺序。

## 3 提供者发布规则
- DIRECT：backend/backend_gen 必须 0、backend_visible=0、flags 无 REVALIDATED；否则 E_TYPE_MISMATCH/TYPE_MISMATCH/`deps.publication_conflict`（非 broker backend 字段）。
- 首次发布成功：publication_id 非零、published_at 非零、provider_gen 原样。相同请求重复公告幂等（publication_id/代不变，不新建当前项）。
- 替换当前发布：provider_gen 不大于当前（同 provider 新代、或不同 provider 未前进代）→ E_TYPE_MISMATCH/TYPE_MISMATCH/`deps.provider_gen`，旧发布保持；更大 → 成功并更新当前项。
- 同 (provider,provider_gen) 改协议内容/能力且无后端切换 → E_TYPE_MISMATCH/TYPE_MISMATCH/`deps.publication_conflict`，旧发布保持。
- broker 后端切换（同 provider/provider_gen）：非零新 backend 要求 backend_gen 严格大于历史且 flags 含 BACKEND_REVALIDATED 且 evidence.len>0；否则 E_NOT_READY/NOT_READY/`deps.revalidation_missing`，旧发布保持；成功则当前 backend/backend_gen 更新、provider_gen 不变。切到零后端（backend=0/backend_gen=0）允许（不要求 revalidation）。
- 迟到旧 provider_gen 公告（小于当前或小于墓碑历史）→ E_TYPE_MISMATCH/TYPE_MISMATCH/`deps.provider_gen`。
- withdraw_provider：expected_provider_gen 非零不符 → E_CONSTRAINT_CHANGED/BINDING_STALE/`deps.provider_gen`；成功后 get_provider → E_NOT_READY/NOT_READY/`deps.provider_absent`；再次 withdraw → 同 absent（或幂等处理由头判断；oracle 只断言未命中旧发布/现项为空）；不影响已 committed 视图。

## 4 边/列表/错误映射
- 缺协议身份（protocol_id 空或 content_hash 0）→ E_OUT_OF_SCOPE/MISSING_COVERAGE/`deps.protocol_required`；零 realm/空 key/空 role/超长 → E_INTERNAL/INTERNAL/`deps.args`。
- 重复活跃 (consumer,role,realm,key) → E_TYPE_MISMATCH/TYPE_MISMATCH/`deps.edge_duplicate`。
- withdraw 未知 edge → E_STALE_HANDLE/HANDLE_STALE/`deps.edge_unknown`；已撤回报 `deps.edge_withdrawn`；expected_edge_gen 不符 → E_CONSTRAINT_CHANGED/BINDING_STALE/`deps.edge_gen`。
- 列表/索引短缓冲：返回 E_ARENA_FULL/CAPACITY/`deps.list`，仍写总计数且只填 cap 项。
- candidate_index(realm,key) 返回该 key 的全部 active 边（含等待者），不返回其他 key；短缓冲同上。
- 访问未配置/cfg 外：configure 二次 → E_NOT_READY/NOT_READY/`deps.config`；未 configure 调 ops → 同。
- 统计：declarations/provider_announces 等只增；resolves 只随 resolve_service 增长。

## 5 探针断言注意
- `resolve_service` 是纯单边：不改目录/视图/统计 refreshes；返回的 resolution_id=0、edge_id=0、round=0、binding_gen=0；不报告 CYCLE。
- 探针记录仅以公共 API 观察；不读内部表。

## MPS 映射

- MPS-03（域隔离/无裸名/状态区分）、MPS-37（提供者发布变化与解析）；本探针不含视图/刷新（见 O2：MPS-10、MPS-36、MPS-37）。

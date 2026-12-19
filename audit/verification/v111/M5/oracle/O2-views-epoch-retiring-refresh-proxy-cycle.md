# O2 视图/epoch/committed 冻结/retiring/刷新/代理/环（M5-P02）

依据：`kernel/views.h` L14–119/L226–395，`kernel/deps.h` L92–151/L308–323/L378–499/L563–617；架构 §9.1–9.3；T5 MPS-03/10/36/37。

## 1 每 Cell 视图与 epoch
- `get_view` 无视图 Cell：epoch=0、desired_round=0、committed_round=0、无 declared 边时 status=EMPTY/desired_status=EMPTY；有 declared 边但未 refresh：status 按 committed 为空 → UNSATISFIED；desired_status=UNSATISFIED 且 desired_round=0、desired_count=0、declared_edges>0。
- 声明 + refresh：仅 desired 更新（desired_count/round/status），committed 仍旧（epoch 不变、committed_count 不变、status 仍旧）。
- publish_view(expected_epoch=0, expected_round=0)：成功 published=1、old_epoch=0、new_epoch=1、round=desired_round；committed_count=desired_count；status=desired_status；旧 committed 保持到切换（探针在 publish 前读取 observed 旧值）。
- 二次 publish 无新 desired（desired_round==committed_round）→ LV_OK published=0、epoch 不变。
- 活跃操作只读 committed：publish 后再次 refresh 改 desired（新 provider/边）在再次 publish 前 get_view 的 status/committed_count/committed 条目（resolution_id/provider/provider_gen）必须保持上一 epoch 的值；list_view_entries(COMMITTED) 不变，DESIRED 显示新值。
- 子 Cell 独立视图：父 Cell 的 refresh/publish 不改子 Cell 的 epoch/committed；子 Cell 自己的 refresh/publish 独立推进。
- 发布 UNSATISFIED/CONFLICT 等被允许，但 status 如实为 UNSATISFIED/CONFLICT，不伪装 SATISFIED。

## 2 CAS/混轮/错误
- publish expected_epoch != 当前 epoch → E_CONSTRAINT_CHANGED/BINDING_STALE/`deps.epoch`；零变化（epoch/committed/统计 published_epochs 等不变，publishes 不增或按头只计成功调用；探针只断言 epoch/committed 不变）。
- expected_round 非零且 != desired_round → E_CONSTRAINT_CHANGED/BINDING_STALE/`deps.round`；零变化。
- 混轮判定由实现/内部状态触发；公共 API 不能直接写入混轮 desired，探针以头文字 P02 无法黑盒构造（登记为未覆盖/由实现测试承担）。

## 3 committed 冻结与 retiring
- 旧 epoch 中 committed 条目 ri；改变发布（新 provider_gen 或撤回后 refresh）+ publish（新 epoch）：新的 (edge 对应的旧 resolution_id) 不在新 committed 中：旧条目进入 RETIRING，保留旧 provider/provider_gen/旧 resolution_id/binding_gen；`retired_added` 计数增加；get_view.retiring_count 增；list_view_entries(RETIRING) 显示 state=RETIRING、view_epoch=旧 epoch。
- 无 provider 引用的旧 committed 条目（例如旧 UNSATISFIED 等待项 provider=0）被 publish 丢弃，`retired_dropped` 增；不进入 retiring。
- 旧 retiring 条目在新 publish 中不被隐式丢弃。
- `actual_refs`: provider=0 或 provider_gen=0 → 拒绝（E_INTERNAL/INTERNAL/`deps.args`）；对旧 provider/gen 查询必须同时返回 committed（新消费者仍绑定旧代时）与 retiring 引用；placement 字段区分 COMMITTED/RETIRING；不返回绑定其他 provider/gen 的引用。
- `release_retiring`：无 CLEANUP_VERIFIED → E_OUT_OF_SCOPE/OUT_OF_SCOPE/`deps.cleanup_unverified` 且条目保留；expected_binding_gen 不符 → E_STALE_HANDLE/HANDLE_STALE/`deps.resolution_unknown`（或头表对应 token；须非 OK 且条目保留）；成功需同时 CLEANUP_VERIFIED 与匹配 binding_gen，成功后 retiring_count 减、再次释放 → E_STALE_HANDLE/HANDLE_STALE/`deps.resolution_unknown`。

## 4 变化键与增量刷新
- 变化键 dedup：同一 PROVIDER 变化键重复两次（received=2）→ unique=1、collapsed=1。不同 kind/字段不合并。
- PROVIDER 变化键影响该 (realm,key) 所有活跃边（含等待者）及绑定到该 provider/gen 的 committed+retiring 实际引用：refresh affected 包含这些 Cell；无关 Cell 的 desired_round/desired_count/resolution_id 保持不变。
- 等待者也被更新：realm/key 中原本 UNSATISFIED 的消费者在提供者出现后 refresh 变 SATISFIED；未受影响的其他 realm 同 key 消费者不变。
- 实际引用（committed+retiring）使用旧 provider/gen 的消费者在旧 provider 的 PROVIDER 变化键 refresh 中被包含（即使其候选边已指向新代或边已撤回—退出中引用）；证明未漏退出中消费者。
- 传播：刷新闭包沿 provider→consumer 传播——至少两跳（A 为 B 的提供者，B 为 C 的提供者；影响 A 的键/刷新 A → affected 含 B 与 C，或按头：A 作为 provider 的发布拉入其 key 的边/引用；探针构造 A/B/C 视图已绑定后，以 TASK_PLAN 针对 A 刷新并观察闭包与 desired 变化；oracle 按头文字可接受 affected 含 A/B/C 或仅由 provider 关系可达的子集，但必须含当前绑定的消费者与声明边消费者）。若实现行为与头文字有差，登记并交 lead 裁定。
- 未受影响 Cell 的 desired_round 不被全局递增；无变化/无匹配的 refresh round=0、不递增全局轮。
- refresh 更新 desired 不改变 committed（在 publish 前）。

## 5 绑定代、稳定代理、身份敏感、提供者代
先建立 broker 发布（provider=BR、provider_gen=1、backend=B1、backend_gen=1、backend_visible=1）与消费者边；refresh+publish 后记录 resolution_id/binding_gen。
- 稳定代理（非身份敏感、非 PIN_BACKEND）：broker 同 provider/gen 切换 backend B1→B2（backend_gen=2，BACKEND_REVALIDATED+evidence，协议/能力仍满足）→ refresh：同 resolution_id/binding_gen 保留（provider_gen 不变），backend 字段可见时更新为 B2/gen2；committed 仍旧直到 publish。
- 身份敏感边：backend 切换 → refresh 产生新 resolution_id 且 binding_gen 严格递增、provider_gen 不变但 binding 变化可见；新 desired 的 backend 为新值。
- PIN_BACKEND 边同身份敏感（backend 变化 → binding_gen 推进）。
- 身份敏感边 + broker backend_visible=0 → resolve/refresh UNRESOLVABLE/`deps.identity_hidden`，backend 字段不暴露。
- 提供者换代（provider_gen 1→2 同 provider，同协议/能力）→ refresh 产生新 resolution_id、binding_gen 递增；provider_gen=2。
- 同一 provider/gen 同后端，协议/能力不变重复 refresh → resolution_id/binding_gen 保持不变。

## 6 等待环
- 构造 Cell U、V 互相必需依赖对方提供的服务，双方都未满足（provider_not_ready 等待）；refresh 后二者相关边 state=CYCLE、detail=`deps.cycle`，get_view 返回 status/desired_status=CYCLE、cycle_len>0、cycle_cells[i] 经 cycle_edge_ids[i] 指向 cycle_cells[(i+1)%len]，链上 Cell 覆盖 U/V。
- 环上边不再处于 UNSATISFIED；无无限重试（一次 refresh 后状态稳定 CYCLE）。
- 解除：给其中一个提供独立就绪提供者/就绪视图（例如将某 Cell 的必需边改为 optional 或提供新就绪提供者并 publish），再 refresh，环解除且相关 Cell 可 SATISFIED。若构造困难，至少验证 provider_not_ready 等待与 provider 出现后解除。

## 7 与撤销的接口面
- deps 只接受显式 refresh/发布；不提供业务逐调用扫描入口；SATISFIED 不代表授权（探针不把 refresh 当权限，见头 L42–45）。

## MPS 映射

- MPS-03（域隔离视图/解析）、MPS-10（旧代 retiring/可追溯退出）、MPS-36（每 Cell 视图/epoch/committed 冻结）、MPS-37（两索引/增量刷新/身份敏感/稳定代理/环）。

## 验证后澄清（V-M5-04，见 report）

- `lv_dep_change` PROVIDER 变化键需要非零 `realm`（deps.h L384–392 “realm + ...”）；不带 service_key 时 seed 取自实际引用索引/发布关系。P02 retiring 种子用例使用 realm B + provider PAA/gen1，验证 retiring 引用被纳入且无该引用的 Cell 不被刷新。
- 混轮拒绝无法由公共 API 黑盒构造，P02 未直接构造（登记未覆盖）；P02 验证了 CAS/轮次/所有权/冻结/退役与重放。

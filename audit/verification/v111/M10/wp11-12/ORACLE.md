# M10 WP-11/12 独立 oracle（MPS-28 / MPS-22）

本文件只陈述**从 D13/T5/公开头推导**的预期结果与判定条件，独立于实现预期表。探针中的每个 case 名与 `PLAN.md` 矩阵/`result.json` 对应。

## A. MPS-28 统一执行域与角色可组合（D13 §3.2、§4.4、§5.1.5、§9、§17.1、§17.4；T5 §3.4）

### A1 pos_roles_same_cell

- **oracle**：
  - 执行域身份为 `(realm, instance, generation)`；同一实现可以在不同 Cell 承担 business、task、protocol-instance、meta-protocol 等角色（D13 §17.1/§17.4）。roles 是可叠加的不透明观察位，不互斥（protocol.h 角色枚举注释；cell.h 头注释）。
  - 同一 `plugin_id`/version 的实现声明可在多个 Cell 各自登记（实现声明是 per-Cell 的 claim），不改变各自角色；带 `PROTOCOL_INSTANCE` 位的 Cell 可为该定义创建并发布协议实例；缺少该位的 Cell 创建实例必须被拒且具名 `protocol.scope`（结构前提，不是业务授权）。
  - 由 `lifecycle.create_task` 创建的任务是本 Cell 的子 Cell，`lv_task_info.parent`/CellCore parent 必须指回父 Cell；任务获得授权并满足类型/协议契约时**可以承担协议实例角色**（D13 §17.1：“任务在获得授权并满足类型/协议契约时，也可以承担协议实例或子系统职责”；T5：同一实现承担业务实例、任务、协议实例、元协议角色，角色可叠加/嵌套）。
- **判定**：
  - `distinct_identity_additive_roles`：biz/shared/ctrl 身份两两不同；各自 roles 位与创建请求完全一致（含叠加位与 state=RUNNING）。
  - `same_impl_declared_for_business_and_composite_cell`：在 biz 与 shared 两 Cell 用同一 plugin_id 登记同一 P1 声明均 `LV_OK`。
  - `protocol_instance_role_on_composite_cell`：在 shared 创建并发布实例 `LV_OK`，记录 state=PUBLISHED 且 cell==shared。
  - `missing_instance_role_rejected`：biz（只有 BUSINESS 位）创建实例 → `LV_E_OUT_OF_SCOPE`，detail=`protocol.scope`。
  - `task_created_as_child_cell`：零请求（`lv_task_spec.roles=0`，当前 `sizeof(lv_task_spec)`）创建任务 `LV_OK`、`ti.parent==parent`、task≠parent，`ti.roles == LVMPS_ROLE_TASK (0x2)`（G-28-1 契约：默认/自动含 TASK；旧 `roles==0` 断言已废弃）。
  - `default_task_lacks_protocol_role`：默认（仅 TASK）任务 Cell create_instance → `LV_E_OUT_OF_SCOPE`/`protocol.scope`。
  - `task_takes_protocol_instance_role`：`spec.roles=LVMPS_ROLE_PROTOCOL_INSTANCE(0x4)` → 任务 roles=`TASK|PROTOCOL_INSTANCE(0x6)`（不能去 TASK）；activate 后 create_instance 成功并 publish 为 PUBLISHED、cell=task。
  - `legacy_task_spec_defaults_to_task_only`：`struct_size=LVMPS_TASK_SPEC_V1_SIZE(248)` 的旧调用者不读 roles 字段，创建成功且 roles=TASK；对默认 TASK 任务 create_instance 仍被 `protocol.scope` 拒。
  - `child_task_does_not_inherit_parent_roles`：多角色父（含 PROTOCOL_INSTANCE/META 等位）下默认任务 roles 仅 TASK；父 roles 不变。
  - `invalid_task_roles_and_size_rejected_no_side_effect`：`roles=LVMPS_ROLE_MASK|0x80000000` → `LV_E_INTERNAL`、reason=`LV_REASON_INTERNAL`、detail=`lifecycle.args`，不产生 Cell（out 保持无效）；错误 `struct_size=123` → 同样 `E_INTERNAL/lifecycle.args`；父 children 数前后不变。

### A2 pos_task_inline_boundaries

- **oracle**（D13 §4.4、§9.5、§17.1；T5 MPS-28）：
  - 任务有独立身份/代际/配额/视图；父级委托授权与任务授权分开，任务不继承父 binding；任务绑定自己的 allow view 后可按自己的约束获得准入（对照：父 view 允许 10 单位、任务 view 允许 100 单位时，任务 50 单位可执行而父 50 被拒——独立授权边界）。
  - 任务有独立 effect 域（`lv_effect_domain` 的 owner/task/parent_owner/parent_domain_id 关联父子）：子域内注册的贡献只计入子域；父域贡献计数不变；子域有未结贡献时关闭被拒（`effect.domain_state`）；清洁子域关闭后父域仍 OPEN。
  - 停任务：`request_stop(task)` 后仅任务 `DRAINING`、`admission_closed=1`；父/兄弟仍 RUNNING 且父绑定调用仍成功；任务新准入 `LV_E_DRAINING` 且目标回调 0 次；`drain(task)`→DRAINED、`destroy(task)`→DESTROYED，父仍 RUNNING。
- **判定**：见上，逐项所有条件同时成立才 pass；拒绝必须 `called==0` 且 finish_report.outcome=NOT_PERFORMED。

### A3 ctrl_role_change

- **oracle**：
  - 角色位在 Cell 生命周期迁移中不变（CellCore 记录只读观察）；获得不同角色集需要不同 Cell 身份，仍使用同一 CellCore 状态机（不允许同一对象第二套状态机）。
  - 角色位不参与 gate 授权判定：role 全集的 Cell 无 auth binding → gate 拒绝且 0 回调；role=0 的 Cell 具备 allow view+binding+version tuple → gate 允许且回调 1 次。
- **判定**：`role_bits_stable_across_transition` 要求迁移前后 roles 相等且状态按 DRAINING；`new_identity_not_mutated_role` 要求新 Cell 不同身份、RUNNING；`zero_role_bits_with_auth_allowed` 要求 err=OK、called=1、outcome=PERFORMED。
- 说明：当前公开 ABI 无 in-place 角色修改操作。如果 T5 “ctrl_role_change” 被解释为必须支持显式授权的 in-place 角色变更，则当前无承载（G-28-2）；本切片把可观察契约定为“角色集随 Cell 身份固定 + roles 不授权威”。

### A4 neg_protocol_as_cell

- **oracle**（D13 §3.2/§5.1.5/§17.1）：协议定义是不可变、版本化、内容寻址声明，不是执行域；注册定义不创建 Cell；定义身份（content_hash 等）不能被当作 Cell 查询或实例宿主；构造协议实例必须绑定真实 Cell。
- **判定**：
  - `definition_creates_no_cell`：注册前后 `lvmps_cell_core_children(roots)` 总数不变（err=OK）。
  - `definition_identity_is_not_a_cell`：以 `{realm, content_hash, 1}` 作为 Cell 查询 → `LV_E_STALE_HANDLE`。
  - `instance_with_definition_cell_rejected`：以该伪 Cell 构造实例 → `LV_E_STALE_HANDLE`，detail=`protocol.candidate`。
  - `missing_instance_role_rejected`：无实例角色位的真实 Cell → `LV_E_OUT_OF_SCOPE`/`protocol.scope`。

### A5 neg_role_grants

- **oracle**（D13 §17.1/§17.4、§19；protocol.h 注释）：roles 为不透明观察位、不授予权限；元协议角色不自动带来业务权限，也不越过 gate/控制代。`lv_protocol_governance.actor` 仅是治理证据字段（“evidence of an already-admitted operation; these ops do not grant authority themselves”），不替代 gate 授权；控制代 `(controller, control_gen)` 过期必须拒绝且无部分写入。
- **判定**：
  - `all_roles_without_auth_denied`：含所有角色位（BUSINESS…BROKER）的 Cell 未绑定时 gate 拒绝（`err!=LV_OK`）、`called==0`、`outcome==NOT_PERFORMED`。
  - `meta_role_holder_gate_denied`：META_PROTOCOL 角色 Cell 未授权调用 gate → 拒绝且 0 回调。
  - `governance_actor_field_grants_no_authority`：非 controller 的 META Cell 仅填写 governance.actor 时，提供治理记录可被接受（记录证据），但该 Cell 仍无 gate 权限（上一条）。该 case 验证“actor 字段不是授权”，不宣称该治理调用已过授权。
  - `task_all_roles_without_auth_denied`：以 `roles=LVMPS_ROLE_MASK` 创建的任务，roles 观测为全位（含 TASK）但无自身 auth binding → gate 拒绝、0 回调；`ctrl_role_change.task_all_roles_with_auth_behaves_as_ordinary_cell`：同一任务装普通 allow view+binding 后 gate 允许（roles 既不授权也不阻断，与普通 Cell 相同）。
  - `stale_control_gen_rejected`：以旧 control_gen 注册定义 → `LV_E_OUT_OF_SCOPE`，detail=`protocol.control_stale`。
  - `stale_control_left_no_definition`：同一批旧控制代的新 protocol_id 定义不存在（登记被拒）。

### A6 fault_task_stop

- **oracle**：
  - 在途票据：`lvmps_gate_admit` 成功时 `lv_cell_info.in_flight==1`；`request_stop`（CANCEL）后任务 DRAINING、admission_closed=1；新 invoke `LV_E_DRAINING` 且目标 0 次；`lvmps_gate_finish(ticket, PERFORMED)` 成功且 in_flight 归零；`drain`→DRAINED。
  - 子 Cell 失败：`lifecycle.fail(child)` 后子状态 FAILED、子 gate 拒绝；父仍 RUNNING 且其已授权调用成功（失败不自动波及独立父/兄弟，D13 §9.3）。
  - 祖先停止：父 `request_stop`（无 PROPAGATE_CHILDREN）后父 DRAINING；后代任务新 invoke 被祖先状态拒绝（`LV_E_DRAINING`）；父 CellCore 不自动迁移子状态。
  - 传播：父 `request_stop(PROPAGATE_CHILDREN)` 后 `children_stopping>=1`，子任务进入 DRAINING。
  - 其他根 Cell 仍 RUNNING。
  - 交接：`lifecycle.transfer`（双方 confirm op/evidence 齐备，无未结义务）成功，`lv_owner_record.cell` 保持同一任务身份、`lifecycle_owner` 变为新 owner（D13 §9.5 保持身份/代际的移交）。

## B. MPS-22 模块组不持有成员生命周期（D13 §3.2.3、§5.1.3、§5.1.5；T5 §3.3）

### B1 pos_two_groups_shared_instance

- **oracle**：
  - 模块组是成员谓词/候选索引，不是所有权；同一实现 X 可同时满足 G1（要求 P1）与 G2（要求 P2）：evaluate_member 均 MEMBER，classify 均含 X 且恰一次；X 的声明含两协议。
  - 两个已发布协议实例可绑定同一 X Cell；两个 deps 消费者（C1 需 svc.g1/P1，C2 需 svc.g2/P2）经 provider 公告与 refresh 后 resolve 为 SATISFIED，provider=X。
  - 仅退出 G1（remove_group G1，有 published 关系时带合法 attestation）：G1 不再存在（get/classify/evaluate = protocol.unknown），G2 定义仍在（content_hash 不变）、X 仍 MEMBER；实例仍 PUBLISHED；X Cell 仍 RUNNING；C2 仍 resolve SATISFIED→X；C1 绑定不被 G1 退出破坏。
  - 重新注册 G1 定义：X 重新成为 G1 成员且分类中只出现一次；G2 不变。

### B2 ctrl_last_user_exit

- **oracle**：
  - 最后使用者退出：撤回 C2 的依赖边与 svc.g2 provider 后，C2 resolve 状态 ≠ SATISFIED。
  - 实例退出：`withdraw_instance(I2)` 需 `att`（NO_USERS|NO_BINDINGS）→ state WITHDRAWN；`retire_instance(I2)` 需 att → state RETIRED。
  - 无 published 实例匹配 G2 协议后，`remove_group(G2, att=NULL)` 允许（不再有 relation）；G1（仍有 I1 published）`remove_group` 带 att 允许。
  - 组退出后 I1 仍 PUBLISHED、X 仍 RUNNING；随后显式 `withdraw/retire I1` 仅改实例记录状态，不销毁 Cell（X 仍 RUNNING）；最后显式 CellCore `DRAINING→DRAINED→DESTROYED` 成功。

### B3 neg_group_kills_other

- **oracle**：有 published 实例的协议关系仍在时，`remove_group(G2, att=NULL)` 必须拒绝：`LV_E_NOT_READY`、detail=`protocol.relation`，且 G2 仍存在、I2 仍 PUBLISHED；该失败不得影响成员/实例/Cell。G1 退出后 G2 服务/实例/分类仍存活（B1）。
- **边界（G-22-3）**：协议系统不能检查 slot/deps 实际绑定；attestation 标志由调用者声明，缺失时失败关闭，但不能独立证明“无活跃绑定”。本 oracle 的“活跃绑定拒绝”条件采用“存在 published 关系且未给 attestation”；deps 消费者存在但调用者给 att 时 remove_group 成功（预检已观察），须由 lead 明确验收口径或另做集成。

### B4 neg_stale_index

- **oracle**：`revoke_implementation(X)` 后 X 不再是 G1/G2 候选（classify 结果不含 X 的 MEMBER 行），但 X Cell 仍 RUNNING、既有实例仍 PUBLISHED（实现声明≠实例生命周期）；重新登记相同声明恢复成员，且每组恰一次。`remove_group(G1)` 后 classify/evaluate/get 对 G1 返回 `LV_E_OUT_OF_SCOPE`（detail=`protocol.unknown`），不得列出缓存旧行；`stats.groups` 递减为 1。

### B5 fault_concurrent_group_exit

- **oracle**：8 线程（2×remove_group G1 带 att、2×classify G2、2×resolve_service(svc.g2)、2×evaluate_member(G2)）同时执行：8 线程全部正常结束；remove_group 恰 1 个成功（另一个 protocol.unknown），其余 6 个观察操作全部成功且 G2 对 X 仍 MEMBER；并发后 X Cell RUNNING、G2 定义仍可 evaluate。
- **crash/restart**：T5 要求考虑组退出时崩溃/重启后实例账与索引一致。当前公开 ABI 的 protocol_system/deps 无持久化/重启恢复面，本切片**未执行**该子项，显式记录 `blocked`（expected=1, checked=0，detail 注明归 WP-17/M6b 与 U3 边界），**不计为通过**。

## C. 判定与计数

- 每个 case `expected=1`；pass/fail 时 `checked=1`，blocked 时 `checked=0`。
- 探针 summary `expected=total_cases`，`checked=passes+failures`，`blocked=total_cases-checked`。runner 校验该公式，否则判 `failed_formula`。
- 探针退出码：0=无 fail/blocked；1=存在 fail；2=无 fail 但有 blocked。runner 不把 timeout/start_error/compile failure/缺少 summary 当作任何形式的拒绝或通过。
- 预检只用于暴露缺口/校准探针；正式 signoff 不得沿用预检结果。
## D. lead 裁定后注记（2026-12-20；不修改上述 oracle 判定）

- **G-28-1**：lead 裁定为必修并派 `m10-task-roles`；oracle 不变——任务 Cell 应可请求并承载 `PROTOCOL_INSTANCE` 角色（`lv_task_spec` 追加 `roles`，默认/自动含 `LVMPS_ROLE_TASK`；roles 仅结构前提，不授权）。修复落盘后，探针将新增/更新“显式请求 PROTOCOL_INSTANCE 的任务 Cell 可 create_instance+publish”的正例，并保留角色不授权负例；目前预检 fail 仍记 fail。
- **G-28-2/3**：记录为契约澄清；当前不要求 in-place 角色变更/显式角色授予 API，oracle A3 维持“角色集随 Cell 身份固定 + roles 不授权威”。
- **G-22-1**：blocked 归 WP-17（不计通过）。**G-22-2/3**：记录 partial；组退出当前口径=`remove_group`；真实 slot/deps 绑定集成归 WP-16；oracle B3 的边界说明保留。
- 当前汇总：**MPS-28 partial（fail G-28-1）**；**MPS-22 partial（blocked）**；正式 signoff 等修复+冻结树。
## E. G-28-1 修复后的任务角色契约（lead 冻结口径；2026-12-20）

- `lv_task_spec` 末尾追加 `uint32_t roles`；`LVMPS_TASK_SPEC_V1_SIZE = offsetof(lv_task_spec, roles) = 248`，当前 `sizeof(lv_task_spec)=256`。
- 新调用者（struct_size=256）：合法位为 `LVMPS_ROLE_MASK` 子集；结果 Cell roles = `requested | LVMPS_ROLE_TASK`（不能去掉 TASK）；`roles=0` 默认 TASK；未知位 `E_INTERNAL / LV_REASON_INTERNAL / lifecycle.args` 且发生在加锁/建 Cell/占槽之前（零副作用）。
- 旧调用者（struct_size=248）：实现不读取 roles 字段（按 0），任务 roles=TASK；其他 struct_size → `E_INTERNAL/lifecycle.args`。
- 任务角色固定于创建（无 in-place 变更 API）；子任务不继承父 roles；roles 不参与 gate/授权/配额/模式/父关系/独立 stop/effect 边界判定。
- 预检历史：修复前 `preflight-05-snapshot` 中 `task_takes_protocol_instance_role` fail；修复后 `postfix-02-ownbuild` 53/53 pass。正式 signoff 仍待冻结树。
## F. final6 正式 signoff 记录（2026-12-20）

- 主证据 `20261220-wp1112-signoff-final6-02/`：MPS-28 53/53 pass；MPS-22 26 pass + 1 blocked（G-22-1）；freeze 清单 25/25 在冻结文件与独立全新 BUILD 上逐字节匹配；`signoff_valid=true`、`overall=blocked` 仅因 blocked 项。
- 本 oracle 判定未因结果修改；`preflight-05-snapshot`（修复前 fail）与 `postfix-02-ownbuild`（修复后 pass）作为历史保留；正式结果见 `SIGNOFF-REPORT.md`。

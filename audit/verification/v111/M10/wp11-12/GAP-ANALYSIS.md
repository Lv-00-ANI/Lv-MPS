# M10 WP-11/12 缺口与最小实现建议（预检发现；未改实现）

本文件依据 2026-12-20 预检探针（run-id `20261220-wp1112-preflight-02`；探针快照见 `tests/v111/independent/m10/wp11-12/`）与公开头/实现只读检查。**本代理未修改 `src/`、公共头、Makefile、scripts、旧树、external、D13；以下为实现建议，是否采纳由 lead/所有者裁定。**

## 0 lead 裁定结果（2026-12-20，task-77 记录）

- **G-28-1：必修，已派 `m10-task-roles` 实现；修复已落盘（task-86）并经独立探针复核通过（2026-12-20）**——`lv_task_spec` 末尾追加 `roles`（默认/自动含 TASK）；`create_task` 传递角色；任务可承担协议实例角色；roles 仅结构前提而非权限。实现详情见下节“G-28-1 修复复核”。
- **G-28-2/3：契约澄清（不要求 in-place 角色变更 API）**——若未来需要另行提案；当前 oracle 维持“角色集随 Cell 身份固定 + roles 不授权威”。
- **G-22-1：blocked，归 WP-17**——本切片不关闭，不计通过。
- **G-22-2/3：partial**——组退出以 `remove_group` 为当前口径；真实 slot/deps 绑定集成归 WP-16。
- **当前状态（修复后）**：**MPS-28 partial**（G-28-1 已修复并独立预检通过，53/53；尚待 lead 新冻结树正式 signoff）；**MPS-22 partial**（blocked G-22-1）；task-77 in_progress 等冻结树后 `--mode signoff` 正式重跑。
- **实现方全套测试口径（task-86 报告）**：`make v111-test` 399 项中 396 passed / 3 failed；3 个失败在 `m10_a1_real_test`、`m10_a1_unknown_test`、`m10_assembly_stage8_test`（其他 lane 的未提交 unit 测试），不在本任务写区；**不得记为全绿**，请对应 owner/lead 复核。

- **2026-12-20 正式 signoff（final6）结果**：MPS-28 独立探针 53/53 pass（主证据 `20261220-wp1112-signoff-final6-02/`；25/25 freeze SHA 匹配；`signoff_valid=true`）；MPS-22 26 pass / 0 fail / 1 blocked（G-22-1 归 WP-17），整项仍 partial；G-28-1 关闭。task-77 完成；后续归口仅 WP-17（G-22-1）与 WP-16（G-22-2/3 真实绑定集成）。

## 1 MPS-28 缺口

### G-28-1（已修复，待冻结 signoff）任务不能承担协议实例角色；任务角色的公开承载不完整

- **修复复核（2026-12-20，独立探针）**：m10-task-roles（task-86）已改 `include/lvmps/kernel/lifecycle.h`（`lv_task_spec` 末尾 `uint32_t roles`；`LVMPS_TASK_SPEC_V1_SIZE=248`；当前 sizeof=256）与 `src/v111/kernel/lifecycle/lifecycle_task.c`（接受 248 或 256；248 不读 roles；新调用校验 `~LVMPS_ROLE_MASK`；`cspec.roles=requested|TASK`）。独立探针按新契约更新（默认任务 roles=TASK；请求 PROTOCOL_INSTANCE → TASK|PROTOCOL_INSTANCE 且 create_instance+publish 成功；旧 248 默认 TASK；子任务不继承父 roles；非法 roles/错误 struct_size → E_INTERNAL/lifecycle.args 零副作用；全角色任务无 auth 仍拒、有正常 binding 允许）。
- **独立预检证据**：`20261220-wp1112-postfix-02-ownbuild/`（独立全新 BUILD，build_rc=0，lib sha `f4d83e6e…c077`，dirty=True）**MPS-28 53/53 pass、0 fail/0 blocked**；`postfix-01-foreignbuild/` 用 m10-task-roles 构建库得到相同结论。**这只是预检，不是正式 signoff**。
- **原预检失败（历史，保留）**：pre-fix `20261220-wp1112-preflight-05-snapshot` 的 `pos_roles_same_cell.task_takes_protocol_instance_role` 失败见 `PREFLIGHT-REPORT.md` §3。

- **现象（预检 case `pos_roles_same_cell.task_takes_protocol_instance_role` = fail）**：`lifecycle.create_task` 创建的任务 Cell 上，`protocol_system.create_instance` 返回 `LV_E_OUT_OF_SCOPE`，detail=`protocol.scope`；`lv_task_info.roles` 观测为 `0x0`（`LVMPS_ROLE_TASK` 也未置位）。B/C 同一实现可承担多角色，但 **task 角色与 protocol-instance/meta 角色不能叠加**。
- **设计依据**：D13 §17.1“任务在获得授权并满足类型/协议契约时，也可以承担协议实例或子系统职责”“角色是可叠加、可嵌套的关系”；§17.4 任务运行形态为父执行域的受限子执行域；T5 §3.4 MPS-28：“同一实现承担业务实例、任务、协议实例、元协议角色（各自授权）”“角色可叠加/嵌套”。
- **根因（只读定位）**：
  - `src/v111/kernel/lifecycle/lifecycle_task.c:242` 在 `create_task` 中硬编码 `cspec.roles = 0u;`，且 `lv_task_spec`（`include/lvmps/kernel/lifecycle.h:267`）没有 roles 字段；
  - `include/lvmps/kernel/cell.h` 只暴露 create/add/transition/get/children，**没有授予或修改 roles 的公开操作**；
  - `src/v111/kernel/protocol/protocol_system.c:1203` 对实例宿主强制检查 `info->roles & LVMPS_ROLE_PROTOCOL_INSTANCE`。
- **最小实现建议（按优先序）**：
  1. **（最小、与公开语义最一致）** 在 `lv_task_spec` 追加 `uint32_t roles`（仅允许 `LVMPS_ROLE_MASK` 位，默认含 `LVMPS_ROLE_TASK`；旧调用者置 0 时实现层可自动补 `TASK`），`lifecycle_task.c` 将其传入 `cspec.roles`。roles 仍是观察位、不授权；任务仍受 `LV_MODE_RESTRICTED`、父配额与门约束。需 lead 走公共头/ABI 追加评审（结构体末尾追加 + 版本/struct_size 规则）。
  2. 或增加受治理的 Cell 角色变更/追加操作（例如 `lvmps_cell_core_set_roles(core,id,roles,op,actor,evidence)`），记录操作与证据、不改变状态机；此方案面更大，但可同时支撑 G-28-2。
  3. 不推荐：删除 `protocol_system` 的角色位检查来迁就——会让 roles 语义在两处不一致，且没有其他公开方式表达“任务可承担协议实例角色”。
- **对 oracle 的处理**：oracle 依 D13/T5 保持“任务可承担协议实例角色”；实现修复后同一 case 通过。修复前历史 fail 保留在 `preflight-05-snapshot`，不删除、不改写；正式 signoff 仍须在冻结树复跑。

### G-28-2（观察面/契约）无 in-place 角色变更或显式角色授予 API

- T5 `ctrl_role_change` 要求“角色转换时操作”“角色变化不产生新状态机/权限类别”。当前公开 ABI 的角色集只能在 `lvmps_cell_core_add` 创建 Cell 时给定，之后不可变；`create_task` 更固定为 0。
- 预检把可验证部分拆为：roles 随状态迁移不变、新角色集需新 Cell 身份且沿用同一状态机、roles 不参与 gate 判定（均通过）。如果验收要求“对既有对象显式授权地追加角色”，则当前无公共承载。
- **建议**：lead 在任务/验收口径中明确 `ctrl_role_change` 的承载：要么接受“角色变更=新 Cell 代（旧代不可改）”为 oracle；要么采 G-28-1 选项 2 的受治理角色追加接口并补类型/授权证据。

### G-28-3（设计一致性）`protocol_system` 把 roles 位当结构前提，与“roles 仅观察位、无权限语义”的解读需对齐

- `cell.h` / `protocol.h` 注释称 roles 为“opaque observational bits; no permission”。`protocol_system.c:1203` 却以 `PROTOCOL_INSTANCE` 位决定能否创建实例。该位不是业务权限（仍需 governance + gate），但属于结构前提。
- 这不是已证实的越权；预检确认带位无 auth 仍被 gate 拒绝。风险在于与 G-28-1 叠加造成任务无法承担协议实例角色。
- **建议**：在公共头明确“roles 仅作为类型/结构前提与观察位，不构成授权”；或在 G-28-1 选项 2 后由协议系统通过显式角色关系/授权记录判断，而不是仅凭创建时固定位。

### G-28-4（已随 G-28-1 修复解决）任务 Cell 的 `LVMPS_ROLE_TASK` 观察位未置位

- **修复后**：`lifecycle_task.c` 强制 `task_roles |= LVMPS_ROLE_TASK`，`lv_cell_info`/`lv_task_info.roles` 可观察 TASK 位（预检 `task_created_as_child_cell` 观测 roles=TASK；请求 PROTOCOL_INSTANCE 观测 roles=TASK|PROTOCOL_INSTANCE）。
- **原观察（历史）**：

- 预检 `ti.roles == 0x0`。任务角色只能从 `lifecycle.get_task`/parent 关系推断；`lv_cell_info.roles` 对任务不可观察为 TASK。若 T5 的“角色可观察”依赖 role bits，则观察面不足。
- **建议**：随 G-28-1 方案 1 在 `create_task` 置 `LVMPS_ROLE_TASK`（可叠加其他请求位）。

## 2 MPS-22 缺口/边界

### G-22-1（blocked，不计通过）组退出时崩溃/重启持久化不在本切片

- T5 §3.3 MPS-22 故障注入含“组退出时崩溃/重启；候选装载/卸载；重新加入；核对实例账与索引无重复/丢失”。当前 `protocol_system`/`deps` 是内存服务：无持久化/重启恢复面；预检对 `fault_concurrent_group_exit.crash_restart_persistence` 显式记 `blocked`（expected=1, checked=0），**不是 pass**。
- **建议**：由 lead 把该子项归入 WP-17（崩溃切面与重启恢复，M6b 存储/恢复）的集成验证；MPS-22 整项在 WP-17/WP-19 之前不得标 pass。若确认不需要在本 WP 覆盖，须在门报告/验收矩阵中显式登记为未覆盖/外部，不得暗示已通过。

### G-22-2（承载/口径）没有“仅退出 G1 的成员关系”API；group exit 语义=删除组定义或撤销声明

- 公开 API 的模块组是**声明谓词**：`evaluate_member`/`classify` 实时从声明计算候选，不存在可写候选名单；`remove_group` 删除组定义（`kernel/protocol.h:588`），`revoke_implementation` 撤销某 Cell 的全部协议声明（影响所有组）。没有“从 G1 移除 X 但保留 G1 定义”的操作。
- 预检按如下模型建立 oracle：`exit G1` = `remove_group(G1, attestation)`；`rejoin G1` = 重新 `register_group`；撤销/重登记实现声明用于验证候选索引。T5 “候选索引只更新 G1”在现有实现中体现为：G1 消失后对 G1 的 classify 返回 protocol.unknown，G2 分类不变（无持久候选表可残留）。
- **建议**：lead 明确 MPS-22 的“组退出/成员退出”口径；如要求“保留 G1 定义但移除单个成员”，需新增成员谓词例外/撤回记录（超出当前 ABI，不建议为本项临时扩面）。

### G-22-3（边界，需裁定）`remove_group` 的“有活跃绑定”只靠调用者 attestation，协议系统看不到 slot/deps 真实绑定

- `remove_group` 只在存在 `PUBLISHED` 实例且其 content_hash 命中组协议时要求非空 `att`（`protocol_system.c:2843-2861`），且只校验 `att->flags` 非零/合法，**不验证** slot lease、deps 实际引用或 handover 是否真的已撤离。
- 预检事实：(a) 有 published 关系且 `att=NULL` → `LV_E_NOT_READY`/`protocol.relation`，G2/I2 未变（通过）；(b) 调用者传 `NO_BINDINGS` attestation 时，即使 deps 消费者 C1→provider X 仍为 SATISFIED（实际解引用存在），`remove_group(G1)` 仍成功；此后 G2 与 C2 的绑定仍正常（这正是 MPS-22 所需），但说明“有活跃绑定仍删组拒绝”若指 slot/deps 绑定，当前协议系统无法独立强制。
- **建议**：T5 的“有活跃绑定仍删组拒绝”在本切片按“published 实例关系 + 缺 attestation 被拒”判定并注明边界；若要求真实绑定感知，应由 WP-16 集成验证在 slots/handover/调用方执行 attestation 真实性（错误 attestation 属边界违规故障事实），或 lead 决定追加只读绑定查询作为 fail-closed 依据。

## 3 非缺口（已由预检确认符合 oracle；供 lead 快速定位）

- MPS-28：角色位无授权（全角色未绑定 gate 拒绝、0 回调；role=0 有正确 binding/version 时允许）；协议定义不创建/不是 Cell；控制代过期拒绝；子失败隔离、父停止阻断后代、传播停止、在途票据停止/结算、显式双方确认交接保持身份；任务不继承父授权且独立 view 可超父；任务 effect 域独立、未结贡献阻止关域、清洁子域关闭不影响父域。
- MPS-22：同一实现同属两组；同 Cell 两实例发布；两个 deps 消费者共享 provider；撤销/重登记实现声明不销毁实例/Cell；G1 移除后 G2 分类/实例/Cell/消费者仍有效；G1 可重新加入且无重复候选；并发 8 线程单胜者且 G2 观察全成功；最后使用者撤回→实例 withdraw/retire→无关系后可 remove_group；组退出后 Cell 仍可显式销毁。

## 4 需 lead 处置清单

1. 裁定 G-28-1（修实现或修订验收口径，涉及公共头 `lv_task_spec`/CellCore 角色操作与 ABI 评审）。
2. 裁定 G-28-2 / G-28-3 的 roles 语义与 `ctrl_role_change` oracle。
3. 将 G-22-1（崩溃/重启）归口 WP-17 或显式记为未覆盖；确认 MPS-22 不据此标 pass。
4. 确认 G-22-2 / G-22-3 的验收口径（group exit=remove_group、活跃绑定靠 attestation 的边界）。
5. 冻结树确定后通知本代理以 `--mode signoff` 新 run-id 重跑；预检结果不作为 signoff。
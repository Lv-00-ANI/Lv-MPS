# lv-MPS M3.1 契约与公共头报告（协议/装配/槽位/交接/生命周期/退休引用保护）

| 项 | 内容 |
|---|---|
| 任务 | task-32：M3.1 M3 契约与公共头（协议/元协议/装配/槽位/交接/生命周期）；task-36：M3.2 MPS-21 契约补丁（单元/原子/根编排/引用层号，见 §12） |
| 执行者 | m3-contract（L0 委托） |
| 日期 | 2026-12-18（WSL 自测 2026-12-18/19） |
| 状态 | **待 lead 审核冻结**；公共头/契约未由本代理冻结；未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11（§5.1–5.4、§5.6、§6.1–6.7、§8.2、§9、§10、§12.5、§15、§17.4、§18.2、附录 A/B/C）；P-013（D1/D3/D6/D8/D9）；架构报告 §3.4/§5.4/§6/§9/§15/§18/§20；T5 MPS-01/04/10/11/21/22/25/26/27/30/45/47；M1/M2 冻结头与出口评审 |
| 写区 | `include/lvmps/protocol.h`、`include/lvmps/kernel/{protocol,assembly,slots,handover,lifecycle,retire}.h`、`include/lvmps/plugin/{protocol,meta}.h`、本报告；task-36 追加 `include/lvmps/kernel/unit.h`、`audit/implementation/v111-m3-unit-report.md` 及 `kernel/retire.h` 的 D-4 注释与 `resolve_symbol` 追加 |
| 未改动 | 既有 26 个 M1/M2 公共头（含 `kernel/type.h`、`kernel/auth.h`、`plugin/auth.h`、`kernel/meta.h`）；`include/lvmps/README.md`；`tests/v111/harness/**`；`Makefile`；`scripts/**`；旧 `src/`/`tests/`/`examples/`；`external/`；D13 正文/提案；`src/v111/**` 实现；未执行 git commit/push/reset/checkout |
| 实现边界 | 本任务只定稿 M3 公共 ABI 与契约，**不写实现/桩**；M3 服务由后续实现 lane 落地、独立验证 lane 验证；旧 309 项与 M1/M2 证据不计入 M3 |

## 0 结论摘要

1. **交付 10 个新公共头**（M3.1 9 个 + M3.2 `kernel/unit.h`）：`protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h`、`plugin/{protocol,meta}.h`；M3 公共头合计 36 个（既有 26 + 新增 10）。**未新增/修改任何既有 M1/M2 头**，M1/M2 字段、枚举值、操作签名与语义保持不变；M3.2 对 `kernel/retire.h` 仅追加注释（D-4）与可选 `resolve_symbol`，其余 9 头未改。
2. **协议**：`protocol.h` 定义协议定义/方法/能力/七项语义/模块组/元协议共享记录与规范哈希口径（`interface_hash`、`content_hash`、`group content_hash`），给出可独立复算的 worked example（`interface_hash=0xf8981fd328e72666`、`content_hash=0xcb94d434eaa05c25`）。`kernel/protocol.h` 的 `kplug.protocol_system` 覆盖定义/实例/协议系统、实现声明、模块组分类、元协议治理（controller/control_gen）、域表与七块 A–G 映射；协议实例四态 CONSTRUCTED→PUBLISHED→WITHDRAWN→RETIRED。
3. **装配**：`kernel/assembly.h` 定义九阶段（读取配置→路由骨架→加载模块组协议→加载插件声明→登记协议实现→激活组件→装入组配置→安装准入规则→启用服务入口）、四段配置（ENTRY→MODULE_GROUP→RUN_GROUP→PLUGIN）与逐键来源、阶段记录、失败逆序撤回与残留责任（ABORTED/ISOLATED）、旧版本服务关系保留；输入数组按集合规范化，保证合法输入排列不变；定义只增不删。
4. **槽位/代理/绑定代**：`kernel/slots.h` 定义槽位身份（realm, service_key）、五态（EMPTY/BOUND/DRAINING/DRAINED/UNBOUND）、`slot_epoch` 复用、单调 `binding_gen`、`acquire/release` 服务级 lease（非 gate 票据/非权限）、原子 bind/unbind、稳定代理后端注册/切换与独立 `backend_gen`、身份敏感 acquire。**M3 钉住：经槽位操作时 gate `service_gen` = 槽位 `binding_gen`**，任务授权 `binding_gen` 独立；旧 binding_gen 不重试。
5. **交接**：`kernel/handover.h` 定义六相 INIT→DRAINING→DRAINED→FENCED→COMMITTED→RETIRED + ABORTED/ISOLATED；prepare 关闭旧准入，drain 以 old in-flight/pending_writes/background 全零为唯一 DRAINED 依据并冻结基线，fence 是唯一原子发布点（binding_gen+1，TRIAL_ONLY），commit 后允许外部效果，abort 仅提交前且旧者以新 binding_gen 恢复、失败则 ISOLATED，retire 在旧引用归零后清理。兼容性区分普通交接与受控更新：普通交接要求 type pin/auth/constraint/disposal/mode/协议 content_hash/interface_hash 一致；**必需接口变化任何交接都拒绝，须重新分类/新装配**；`revalidate` 钩子在 prepare/fence/commit（及 abort）重验当前授权/类型/检查器/配额绑定，非 LEGAL/非 OK 一律失败关闭。
6. **生命周期**：`kernel/lifecycle.h` 定义任务子 Cell/TaskPlan（独立身份/授权上限/额度来源/效果域/停止/退役）、计划版本与增量修订、`activate`、四独立停止事实、`drain` 三类责任与权威计数、`destroy`、`fail`、同代生命周期所有权移交（双方确认；pending/children/effects/END 显式移交）、两阶段 END（声明/冻结→终态证据→TERMINAL；REFUSED/RESIDUAL/PENDING 保留责任；END≠内存释放）、事件观察回调（供 M4/M6b/独立观察）。状态守卫仍在 MK CellCore，自身不造第二状态机。
7. **retire/引用保护（MPS-45）**：`kernel/retire.h` 独立成头：`lv_retire_guard_ops`（live 引用 hold/release/query，kplug.lifecycle 导出）、`lv_type_retire_ops`（可选符号 `lvmps_type_system_retire_ops_v1`，kplug.type_system 导出；type/checker tombstone；引用中拒绝、current 须先 supersede、base/内核材料不可用户 retire、多版本并存、不可复活）、`lv_meta_loader_ext_ops`（`lvmps_meta_loader_ext_ops_v1`：`get_hook_ops` 供 M4/M6a 取 auth/disposal/checker ops；`unload_checked` 对受引用插件拒绝卸载 `E_DRAINING/retire.refs`）。冻结的 M2 `kernel/type.h` 未改。
8. **复用/对接**：直接复用 `lv_type_pin`/`lv_checker_ref`/`lv_allow_view_spec`/`lv_hook_decision`/`lv_cell_id`/`lv_op_id`/`lv_mono_time`/`lv_evidence`/`lv_diag` 与 CellCore/gate/fault/type/meta loader 既有接口；错误码闭集与 `lv_reason` 集合不扩，新操作以 `status + reason + diag.detail`（`protocol.*`/`assembly.*`/`slot.*`/`handover.*`/`lifecycle.*`/`retire.*`）表达；全部新 ops `api_version=1`、`struct_size` 校验、reserved=0。
9. **自测（WSL Ubuntu，GCC 11.4.0）**：10 个 M3 头逐一 `cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only` 全部通过；ASCII_OK；ad hoc 聚合自测 `/var/tmp/m3_selftest.c` **13 checks PASS**、`/var/tmp/m3_unit_selftest.c` **13 checks PASS**（MPS-21 层号/原子推演，见 §12）；`make check-ascii` RC=0（99 files）；`check-headers.sh` **PASS 41 public headers**（含 M3 10 头 + M4/M6b 在途 5 头；脚本 required 集合仍为旧 26 头、user-surface 清单未含新 M3 用户面头，待 lead 集成）。未跑 `v111-check`/`v111-test`/`v111-harness`/独立验证。
10. **待 lead 裁定**：见 §6（含“9 头 vs 11 头”计数确认、哈希口径、tombstone 与 M6b 快照对接、trial-only 强制点、MPS-21 引用深度归属、回调/可选扩展接线等）。**不宣称任何 MPS/G 门通过或 M3 完成。**

## 1 交付物与头清单

| 文件 | 行数 | 层/成熟度 | 内容 |
|---|---:|---|---|
| `include/lvmps/protocol.h` | 471 | 共享/用户；M3 新 | 协议定义（method/capability/semantics）、`lv_protocol_record`、`lv_protocol_ref`、`lv_protocol_impl_ref`、兼容性三态与 kind、哈希规范与测试向量、模块组定义/记录/成员评估、角色位、handover class、元协议 op/target/七块枚举；**不 include kernel/** |
| `include/lvmps/kernel/protocol.h` | 616 | 内核；kplug.protocol_system | 定义注册/查询/比较；实例构造/发布/撤回/退休/查询/列举（组成成员、发布关系）；实现声明/撤销/查询；模块组注册/评估/分类/移除；域注册/查询；`install_meta` + 审计记录；selfcheck/stats；错误映射 |
| `include/lvmps/kernel/assembly.h` | 495 | 内核；装配/元协议加载 | 九阶段枚举、四段配置与来源、阶段/装配信息、请求（定义/组/实现/组件/组绑定/准入规则/服务入口）、`begin/advance/abort/get/get_stage/merge_config/stats`、失败逆序撤回与残留责任 |
| `include/lvmps/kernel/slots.h` | 443 | 内核；kplug.slots_handover（槽位） | 槽位五态、身份与代际、bind/acquire/release/unbind/resolve/get、lease 与 TRIAL_ONLY 标记、稳定代理后端注册/移除/选择/当前、统计 |
| `include/lvmps/kernel/handover.h` | 482 | 内核；kplug.slots_handover（交接） | 六相+ABORTED/ISOLATED、兼容性记录与受控更新、控制证据、基线声明、prepare/drain/fence/commit/abort/retire/get/export_baseline/stats、重验/探测/状态导出恢复回调配置 |
| `include/lvmps/kernel/lifecycle.h` | 756 | 内核；kplug.lifecycle | 事件与观察、任务计划/创建/修订/激活、停止/排空/销毁/失败、同代移交与所有权、两阶段 END（声明/结果/状态）、生命周期信息与统计 |
| `include/lvmps/kernel/retire.h` | 346 | 内核；MPS-45 | live 引用 guard（hold/release/query/stats）、type/checker retire 扩展（tombstone、报告/状态/统计）、meta loader 扩展（`get_hook_ops`、`unload_checked`） |
| `include/lvmps/plugin/protocol.h` | 124 | 用户插件 ABI | `lvmps_protocol_v1` 导出、implements 声明、handover class、`export_state`/`restore_state` 状态钩子与 call 描述；方法调用仍走既有 `desc.call` |
| `include/lvmps/plugin/meta.h` | 123 | 用户插件 ABI | `lvmps_meta_protocol_v1` 导出、治理操作族位、治理协议范围、control state 导出/恢复钩子；无第二 call 入口、无固定 payload 编解码 |

**合计**：M3 共新增 10 头（M3.1 9 + M3.2 `kernel/unit.h`），M3 公共头共 36（26+10）；当前工作树另有 m4-`kernel/{binding,modes}.h`、m6b-`kernel/{store,recovery,artifact}.h` 共 5 个在途头（非本任务），故 `find include/lvmps -name '*.h'` 最终为 41。**记号**：lead 消息称“按 11 头落盘”，但其列出的清单为 1+6+2=9；本报告按 lead 列出的 9 个文件落盘，未擅自增删。若另需 2 个头，请 lead 指明（见 §6-1）。

**符号与版本**：

| 常量/符号 | 值 |
|---|---|
| `LVMPS_PROTOCOL_SYSTEM_API_VERSION` / `LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL` | 1 / `lvmps_protocol_system_ops_v1` |
| `LVMPS_ASSEMBLY_API_VERSION` / `LVMPS_ASSEMBLY_OPS_SYMBOL` | 1 / `lvmps_assembly_ops_v1` |
| `LVMPS_SLOTS_API_VERSION` / `LVMPS_SLOTS_OPS_SYMBOL` | 1 / `lvmps_slots_ops_v1` |
| `LVMPS_HANDOVER_API_VERSION` / `LVMPS_HANDOVER_OPS_SYMBOL` | 1 / `lvmps_handover_ops_v1` |
| `LVMPS_LIFECYCLE_API_VERSION` / `LVMPS_LIFECYCLE_OPS_SYMBOL` | 1 / `lvmps_lifecycle_ops_v1` |
| `LVMPS_RETIRE_API_VERSION` / `LVMPS_RETIRE_GUARD_OPS_SYMBOL` | 1 / `lvmps_retire_guard_ops_v1` |
| `LVMPS_TYPE_SYSTEM_RETIRE_OPS_SYMBOL`（可选扩展） | `lvmps_type_system_retire_ops_v1` |
| `LVMPS_META_LOADER_EXT_OPS_SYMBOL`（可选扩展） | `lvmps_meta_loader_ext_ops_v1` |
| `LVMPS_PROTOCOL_PLUGIN_API_VERSION` / `LVMPS_PROTOCOL_PLUGIN_SYMBOL` | 1 / `lvmps_protocol_v1` |
| `LVMPS_META_PROTOCOL_PLUGIN_API_VERSION` / `LVMPS_META_PROTOCOL_PLUGIN_SYMBOL` | 1 / `lvmps_meta_protocol_v1` |

## 2 关键契约决策

### 2.1 协议定义、内容身份与兼容性（`protocol.h` + `kernel/protocol.h`）

- **身份**：`(protocol_id, protocol_version)` 为键，`content_hash`/ `interface_hash` 为内容身份；`major/minor` 仅人读，不决定兼容。定义不可变；同键同规范内容幂等；同键异内容 `E_TYPE_MISMATCH/VERSION_MISMATCH (protocol.duplicate)`，必须新 `protocol_version`；旧定义保留。
- **必填语义**：`lv_protocol_semantics` 七项（applicable_scope/io/pre_post/timing/effects/ownership/observation）全部非空且有界，直接对应 D13 §5.1.2 表格；文本是声明数据，不执行。
- **哈希口径（钉住）**：`interface_hash = FNV1a64(按 signature 字节升序、name 次序 tie，逐项 [u32 len || signature] 串接)`；`content_hash = FNV1a64(canonical_definition)`，canonical 字段顺序与长度前缀见头注释，末尾含 `interface_hash`。两项均可用公共 `lvmps_fnv1a64` 独立复算；测试向量：`notify=0xa8c0303dbbba6c3c`、`interface_hash=0xf8981fd328e72666`、`content_hash=0xcb94d434eaa05c25`。记录哈希与重算不一致即拒绝，不修复。
- **兼容性**（`compare_definitions`，返回 `LV_OK` + `verdict` 三态，仅参数/未知哈希报错）：
  - 消费方必需接口的每个方法必须在提供方同名同签名出现；缺/改 → PROBLEM/`INCOMPATIBLE_SURFACE`；提供方多出必需方法：对 REQUIREMENT 为 LEGAL 但 `reclassify_required=1`（`PROVIDER_SUPERSET`），对 HANDOVER 为 PROBLEM（须重新分类/新装配）。
  - 能力：提供方必须覆盖消费方全部能力；缺 → PROBLEM/`INCOMPATIBLE_CAPABILITY`；多出为合法（纯可选能力增加，`CAPABILITY_ADDED`）。
  - 语义：七项文本任一不同 → UNDECIDABLE/`SEMANTICS_CHANGED`（不虚构等价）；内容相同 → SAME/LEGAL。
  - handover class：UNKNOWN 任一 → UNDECIDABLE；SERIALIZABLE 被降为 REINIT_ONLY → PROBLEM/`INCOMPATIBLE_HANDOVER`；REINIT_ONLY 需显式状态损失确认；STATELESS/SERIALIZABLE 可接受。
  - 版本号大小、名称相同、自报兼容均不填充证据。
- **模块组**（`protocol.h` + `kernel/protocol.h`）：`lv_module_group` 含 ALL/ANY 匹配、每条协议要求的精确 `content_hash`（+ 可选 `protocol_version`，0=任意）、必需能力名单、`required_types[]`（精确 `lv_type_pin`）、`conflict_protocol_ids[]`（出现即非成员）；`group content_hash` 规范编码见头注释。成员评估状态：MEMBER/NOT_MEMBER/UNDECIDABLE/CONFLICT；确定违反优先于未知；材料不足记 UNDECIDABLE、不列为已证候选。**成员关系不是所有权**：模块组不持有成员生命周期；`remove_group` 只移除分类/候选，不销毁实例（MPS-22）。
- **实现声明**：`lv_protocol_impl_decl`（cell/load_id/plugin 身份 + implements 列表 + type pins + 声明证据）；每个 `content_hash` 必须先注册（协议先于实现）；声明不创建定义、不校验定义、不选择提供者、不授予权限；同 cell/protocol 同声明幂等、异声明冲突；`revoke_implementation` 仅移除候选索引，删除/卸载由 lifecycle/slots 负责。

### 2.2 协议实例、协议系统与元协议治理（`kernel/protocol.h`）

- **协议系统**多域：定义/组/实现声明为内容寻址全局注册表；实例、域、控制代按 realm 隔离。跨域不可见协议不能被使用；`get_domain(realm)` 只按 realm 身份查询，**不提供裸名称解析**（block G）。
- **实例**：`create_instance` 绑定已有 Cell（role PROTOCOL_INSTANCE）/realm/定义，状态 CONSTRUCTED（不可解析、无服务权）；`publish_instance` → PUBLISHED（本域可解析）；`withdraw_instance` → WITHDRAWN（停止新解析，要求 `lv_protocol_attestation` 证明用户已排空/移交/无用户）；`retire_instance` → RETIRED（终态，历史保留）。组成（`lv_protocol_member_ref` + exposed methods + remaining requirements）在构造时核验：成员同域、定义存在、同名方法异签名冲突拒绝、不按加载顺序覆盖。`lv_protocol_attestation` 是显式证明；缺失即失败关闭 `E_NOT_READY/protocol.relation`，协议系统不假设零用户。
- **治理**：每个变更操作携带 `lv_protocol_governance`（realm、op、actor、control_gen、controller、auth_version、mode、evidence）；control_gen/controller 不匹配 → `E_OUT_OF_SCOPE/protocol.control_stale`。操作本身是已过门操作的证据，不自行授权。
- **元协议**：`install_meta` 区分 INITIAL_ROOT（域尚无控制器；可信初始根）与 REPLACE：要求 `old_control_gen == 当前`、`rules_control_gen == 当前`、`gov.actor != candidate_cell`（候选不得自证/自批）、`checks_failed==0`；`checks_passed` 记录旧/当前规则与旧/当前内核授权给出的 A0–A3 位（**M6c 负责实际运行 A0–A3；M3 只记录并不宣称完整**）；提交时 `control_gen` 单调递增、controller 切换、旧控制器命令随后被拒；保留 `lv_meta_install_record` 审计（旧/新控制代、规则控制代、kernel_auth_ref、checks、op/actor/evidence）。
- **七块映射**（A–G）：A configure/selfcheck/初始域；B 模块组注册/评估/分类；C 实现声明（meta_loader 验证 ABI 后）；D 撤销实现/移除组/撤回实例；E 构造/发布；F `install_meta`；G 域表。`selfcheck` 检查治理/定义/实例/组/实现/域一致性，只读。

### 2.3 装配九阶段与四段配置（`kernel/assembly.h`）

- **九阶段**严格按 D13 §5.2 表；`advance` 顺序推进，阶段前条件不满足或后阶段越级 → `E_NOT_READY/assembly.phase`。每阶段记录输入版本、expected/executed/failed/undone、residual、cleanup_ref、op、error/reason/diag/evidence、时间。
- **请求输入**：realm、RUNNING parent、四段 config、`definitions[]`、`groups[]`、`implementations[]`、`components[]`、`group_bindings[]`、`admissions[]`、`entries[]`。数组按稳定身份（定义 id+version；组 id+version；实现 cell/plugin；组件 cell；绑定组；准入 cell；入口 content_hash+slot）规范化为集合，重复拒绝；同段配置按 key 排序；故同一合法输入任意到达顺序结果一致（MPS-04 排列不变），字段变化则结果可观察不同。
- **阶段职责要点**：stage 3 注册定义/组、为每个定义构造本域协议实例（父 Cell 下子 Cell）、检测依赖环与阻塞链；stage 5 向协议系统登记实现声明（无法创建定义/类型）；stage 6 只激活带 `INTERNAL_ONLY` 的受限内部装配组件（不授予非受限业务访问）；stage 8 编译/安装允许视图、核验 type pin、写 gate 版本元组（缺 auth/类型/检查/授权/处置/模式绑定即失败关闭）；stage 9 对每个入口先验证 provider RUNNING、已在 stage 8 安装准入规则、实现声明覆盖定义，再发布协议实例并在 `slot_id != 0` 时绑定槽位；**任一入口不完整则整阶段失败，不部分可见**。
- **四段配置**：ENTRY→MODULE_GROUP→RUN_GROUP→PLUGIN 固定顺序；同段重复 key 拒绝；后段整格覆盖前段；缺段视为空；自报 scope 与所在段冲突拒绝；来源记录 winning_segment/carrier/key_location/version/scope；`merge_config` 只读导出合并结果。配置来源不替代 Cp/Ct 授权包含检查。
- **失败/回滚**：`advance` 任阶段失败自动逆序撤回本 attempt 已完成阶段并返回该错误；残留外部收尾记 `residual_items/cleanup_ref`，状态 ABORTED（无残留）或 ISOLATED（有残留），不谎报撤回。`abort` 对未完成 attempt 相同路径；COMPLETED 后 `abort` 返回 `E_NOT_READY`。回滚不删除已注册定义；仅撤回新发布实例/新入口绑定、解除新准入、清理新组件；旧版本服务关系保留。失败/完成后的 attempt 不可续跑。

### 2.4 槽位、稳定代理与绑定代（`kernel/slots.h`）

- **身份**：`(realm, service_key)` 唯一；`protocol_id` 稳定；`slot_id` 服务分配；`slot_epoch` 在终态 unbind 后重用槽位时递增（清空交接对象）；`binding_gen` 单调，首次发布为 1，每次新发布（重绑/fence/abort 恢复）递增；`bind` 只允许 EMPTY/UNBOUND，单次原子发布；BOUND/DRAINING/DRAINED 时 bind 拒绝 `E_DRAINING/slot.state`（必须走 handover）。
- **lease**：`acquire` 在同一同步边界完成“选择当前绑定→确认仍可接收→取存活引用→登记在途”，返回 `lv_slot_lease`（slot/binding_gen/epoch/provider/backend/backend_gen/binding_flags/协议身份）。`lease` **不是 gate 票据、不是权限**，只作服务级 in-flight 计数与上下文 pin；受治理效果仍需 gate 准入。`release` 一次性；旧 binding_gen 的 lease 归原代，不被新代复用。`unbind` 要求无 live lease，否则 `E_DRAINING`。
- **gate 对接（钉住）**：经槽位操作时，`lv_gate_versions.service_gen` 取槽位 `binding_gen`；任务授权 `binding_gen` 保持独立字段（M1 语义）；`binding_gen` 变化后旧 `service_gen` 必须被 gate 版本复核/槽位 acquire 拒绝，不重试。TRIAL_ONLY（fence 后、commit 前）由 slot 在 `binding_flags` 暴露，caller/effects 层必须遵守；gate 不解析 slot flags（M6a 集成点，见 §6）。
- **稳定代理**：slot 可绑定 broker Cell；broker 注册/移除/选择后端，任何后端变化推进 `backend_gen` 而**不改变** `binding_gen`，普通消费者不强制重装；identity-sensitive 消费者以 `LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE` 获取 `backend/backend_gen` 并固定到该后端，代理不得隐藏后端变化。移除仍被 lease 固定的后端 → `E_DRAINING`；代理不替后端授予权限，后端访问仍过类型/授权/约束/门。`resolve(realm, service_key)` 不表达跨域解析。

### 2.5 交接（`kernel/handover.h`）

- **状态机**：`prepare` 返回 DRAINING（旧准入关闭；旧绑定仍记录）；`drain` 轮询：未清返回 `LV_OK` + DRAINING + 计数（调用方重试）；old in_flight/pending_writes/background 全零（engine 用 max(probe, slot leases) 计 in_flight）后冻结基线并转 DRAINED；`fence`（需重验 LEGAL、候选状态/权利接管证据）执行候选状态恢复（SERIALIZABLE）并**原子发布**候选为唯一 TRIAL_ONLY 服务者，`binding_gen=g+1`，转 FENCED；`commit`（需重验 LEGAL、可核查 decision_op/evidence，未知决议先查证）清 TRIAL_ONLY、允许外部效果、转 COMMITTED；`retire` 要求旧 binding_gen 无 lease 且 old pending/background 为零，清理后 RETIRED；清理失败保持 COMMITTED + `retire_pending=1` + residual，不重开旧代；`abort` 仅 INIT..FENCED：FENCED 时要求候选已停止/排空，恢复基线到旧者并以**新 binding_gen** 重新发布（未切换时同样推进；旧票/旧绑定代不复活），转 ABORTED；恢复/重验/清理任一失败 → ISOLATED，槽位不再接新，残留入账。
- **兼容性**（`lv_handover_compat`）：普通交接要求 old/new `lv_type_pin` 完全相等、auth/constraint/disposal 版本相等、mode 相等、协议 content_hash 相等、interface_hash 相等、handover class 规则满足。普通交接不得静默跨类型/检查/授权/必需接口。`CONTROLLED_UPDATE` 携带受治理绑定更新 op 与证据，允许类型/授权版本等变化：旧实例保持旧 pin、新实例用新 pin，fence/commit 重验当前绑定；**interface_hash 变化任何交接都拒绝**（先重新分类并新建装配计划）。`DEFINITION_ADDITIVE` 仅用于同接口/同语义的能力增加并须附协议兼容证据。`STATE_LOSS_ACK` 用于 REINIT_ONLY（含 SERIALIZABLE→REINIT_ONLY）；SERIALIZABLE 需要 `state_export`/`state_restore`。
- **重验/探测/基线回调**：`revalidate`（必填）在 prepare/fence/commit/abort 调用，返回 gate 形 `lv_hook_decision`；非 LEGAL/非 OK 失败关闭且不切换（记录 last_revalidate/证据）；`probe`（必填）报 old/new 两侧 pending_writes/background（in_flight 由 engine 与 lease 计数取 max）；`state_export`/`state_restore`（SERIALIZABLE 必填）采用 `lv_bytes_out` 两段式；基线冻结后摘要/格式/算法/覆盖与排除项写入记录，`export_baseline` 可取字节。
- **边界**：handover 只转移槽位服务权；不改变生命周期所有权、控制权、类型/检查器定义或授权记录。`lv_handover_control` 仅记录已过门操作（op/actor/auth_version/control_gen/evidence），不改变 control_gen。元协议控制权切换由 protocol system `install_meta` 完成，不复用 handover 的控制器语义。

### 2.6 生命周期、任务子 Cell、停止/排空/移交/END（`kernel/lifecycle.h`）

- **任务**：`create_task` 在 parent（READY/RUNNING）下建子 Cell（继承映像、受限模式不升级、独立 quota_source 与额度、独立效果域/授权上限、独立停止/退役），经 CREATED→LOADING→READY；`activate` 在首项工作进入时 READY→RUNNING（gate 要求 RUNNING）。`lv_task_spec` 覆盖 plan_version、task_set_id（不继承父授权）、compiled view 引用、quota/limits、allowed effects、required/optional services、disposal descriptors、deadline/response_deadline/on_expiry、output/goal/completion criteria/evidence、动态展开标志。`revise_plan` 只允许新 plan_version 更大且纯增量（服务/效果位/额度/子项），不能删除安全字段或降低限制；修订记录为受治理操作；`get_task` 返回当前计划与修订计数。
- **停止**：`request_stop` 关闭新准入（READY/RUNNING→DRAINING）、可请求取消、可撤回完成发布权、可向子域传播；返回 `admission_closed/cancel_requested/completion_withdrawn`，**`work_stopped` 恒为 0**（排空才报告）。四个事实独立。
- **排空**：`drain` 仅 DRAINING→DRAINED；要求 probe 可用；in_flight=max(CellCore, probe)、pending_writes、background 三者全零；否则 `LV_OK` + DRAINING + reasons + counts。另报 active_children/pending_end_items/refs。**超时、静默期、调用方取消均不构成排空**。probe 缺失 fail closed（`lifecycle.probe`）。
- **销毁/失败**：`destroy` 仅 DRAINED（或 FAILED 且有已结清/接管证据）→DESTROYED；要求 CellCore 许可（零 in-flight、无未终止子 Cell）且 probe 报 pending_writes/background/pending_end_items/refs 为零；DESTROYED 吸收态、不复活。`fail` 将未终止 Cell 置 FAILED（冻结普通入口、保留未结责任）；FAILED→DESTROYED 需 destroy 证据。
- **同代移交**：`lv_transfer_request` 要求 from_owner 为当前所有者、to_owner 为不同存活 Cell、双方 confirm op/evidence；若存在 pending/children/END/effects，须对应 `LV_TRANSFER_*` 标志与证据，否则拒绝（不丢责任）；保持身份/代际/映像，同一维度不得双主；独立授权按原签发者继续（M4 校验），父级委托不延续；服务权不随之转移。**新代/新映像不走同代移交**：由新 Cell/任务表达（新授权须签发者重签，M4）。
- **END 两阶段**：`end_begin` 校验每项唯一动作（RELEASE/TRANSFER/POOL）、唯一 item_id/op；TRANSFER 需存活 receiver + confirm op/evidence；POOL 需 pool_key/pool_gen；冲突在产生效果前拒绝；关闭新准入并冻结清单，写 END 意图（DECLARED），不执行资源动作、不宣称结束。`end_finish` 要求 Cell DRAINED；逐项接收终态证据并核对 action/op；全部终态 → TERMINAL 并发 END_TERMINAL；REFUSED/RESIDUAL/PENDING 保留责任（FAILED 或 FINALIZING），不得宣称 TERMINAL；重复同结果幂等、异 op/结果冲突；池同号资源按 pool_key/pool_gen 与旧资源区分；END TERMINAL ≠ 内存释放，之后仍需 `destroy`；有未终态 END 项时 destroy 拒绝。
- **事件**：`lv_lifecycle_event` 覆盖 TASK_CREATED/PLAN_REVISED/STOP_REQUESTED/ADMISSION_CLOSED/DRAINED/OWNER_TRANSFER_PENDING/OWNER_TRANSFERRED/REAUTH_REQUIRED/END_ISSUED/END_TERMINAL/FAILED/DESTROYED/ACTIVATED；flags 含 SAME_GENERATION/NEW_GENERATION/NEW_IMAGE/PARENT_STOP/CHILD/TERMINAL；observe 回调在锁外、不改变判定/状态。父停止时 CellCore 祖先检查拒绝后代新准入（M0 既有）；`PROPAGATE_CHILDREN` 可对子域发 STOP_REQUESTED/ADMISSION_CLOSED。

### 2.7 checker/type unregister/retire 与引用保护（`kernel/retire.h`，MPS-45）

- **为什么独立头**：M1/M2 冻结头不可改；M2 明确不提供 checker/type unregister/retire。M3 以**可选扩展符号 + 新头**加入，不改 `kernel/type.h` 布局/操作。
- **live 引用 guard**（`lv_retire_guard_ops`）：`hold` 登记 holder Cell→target（TYPE/CHECKER/AUTH_PROVIDER/DISPOSAL_PROVIDER/PROTOCOL_IMPL/PLUGIN）的引用计数；`release` 一次性；`query` 返回 live_holds/live_refs/holders 及按 kind 汇总。holder 销毁前必须 release；残留 hold 使 retire/unload 失败关闭（不会被静默清除）。
- **type/checker retire**（`lv_type_retire_ops`）：
  - `retire_type`：target 必须存在；current（REGISTERED）→ `E_NOT_READY/retire.current`（先 supersede）；live refs（经 guard，request 必带非 NULL guard，否则 `E_NOT_READY/retire.guard`）→ `E_DRAINING/retire.refs`；否则 tombstone。已 tombstone 再 retire 幂等 `LV_OK/ALREADY_RETIRED`。
  - `retire_checker`：base/kernel material → `E_OUT_OF_SCOPE/retire.kernel_material`；live refs → `E_DRAINING/retire.refs`；仍被任何未退休 type 注册绑定 → `E_DRAINING/retire.type_binding`；否则 tombstone。只按精确 `(checker_id, checker_version)`，其他版本/类型/旧 pin/旧视图不受影响（多版本并存）。
  - **tombstone 语义**：retired `(id, version)` 不得重新注册、不得新 pin/编译检查视图、不得由快照导入复活；历史记录保留可审计；M2 未退休对象的既有语义不变。`get_retire_state` 暴露 retired/registered/current/live_refs。
  - **base/内核材料**：基础类型、基础检查插件、内核默认授权等不可由用户 retire；更新只走内核更新/自举（M6c）。
- **user plugin 卸载/取 ops**（`lv_meta_loader_ext_ops`）：`get_hook_ops(load_id, hook_kind)` 返回已加载 ACTIVE 插件的 `lv_auth_ops*`/`lv_disposal_ops*`/`lv_checker_ops*`（供 M4/M6a；M1 冻结 `lv_meta_loader_ops` 不变）；`unload_checked(load_id, guard)` 查询 guard 的 PLUGIN target（load_id/cell），有 live hold → `E_DRAINING/retire.refs` 且保持 ACTIVE；否则走正常 unload，fini 失败仍可重试、不报已卸载。checker 插件须先 `retire_checker` 成功；auth/disposal provider 由绑定方持 hold、解绑/排空后 release（M4/M6a 对接）。
- **M4 联动**（已答复 m4-contract）：AUTH/DISPOSAL provider 绑定用 `LV_RETIRE_TARGET_AUTH_PROVIDER/DISPOSAL_PROVIDER`（携带 provider id/hash/version + load_id/cell）hold；缺失/损坏绑定仍在各域失败关闭；卸载被引用 provider → `E_DRAINING`。

### 2.8 错误映射与 ABI 约定（各头注释为权威，摘录）

- **闭集不变**：不新增 `lv_err` 值，不新增 `lv_reason` 值；新操作以 `status + reason + diag.detail` 三元组表达；detail token 前缀按头（`protocol.*`、`assembly.*`、`slot.*`、`handover.*`、`lifecycle.*`、`retire.*`）。
- **参数/结构**：`struct_size` 必须等于当前结构大小；`api_version` 不符 → `E_TYPE_MISMATCH/ABI_INCOMPATIBLE`（或头注释特定映射）；reserved 非零/空必填指针/零必填 ID → `E_INTERNAL`（`*.args`）；未知对象 → `E_OUT_OF_SCOPE/MISSING_COVERAGE` 或 `E_STALE_HANDLE`（按头表）；容量不足 → `E_POOL_FULL/CAPACITY`（`*.capacity`）。
- **版本/代际变化**：gate 相关用 `E_CONSTRAINT_CHANGED`；槽位/租约旧代 `E_STALE_HANDLE/BINDING_STALE`；类型/检查/授权变化交接 `E_TYPE_MISMATCH`/`E_CONSTRAINT_CHANGED`/`E_OUT_OF_SCOPE`。
- **失败关闭**：缺探测/缺重验/缺 guard/缺声明/缺 attestation/未知 handover class/未绑定绑定一律拒绝，不回退放行、不静默降级；`E_DRAINING` 表示尚有在途/引用/绑定，调用方须先排空/释放；可重试的 `drain` 未完成返回 `LV_OK` + 阶段/计数，不算错误也不宣称 DRAINED。
- **列表约定**：`*_list/classify/merge_config` 采用 CellCore 风格：`*out_count` 给总数；cap 不足填 cap 项并返回 `E_ARENA_FULL`；`out` 可 NULL 当 cap=0（按各头说明）。
- **回调不在锁内**：handover revalidate/probe/state、lifecycle probe/observe 均为外部回调；不得在实现内持锁调用；不得重入同一 handover/事件死锁。
- **同域布局**：结构体布局仅同 ABI 主版本同域；跨进程/跨版本用版本化 codec（M8）；本任务不新增 wire codec。

## 3 状态机 / ABI 版本汇总

| 对象 | 状态/阶段 | ABI/版本 | 关键不变量/失败 |
|---|---|---|---|
| 协议定义 | 不可变；同键同内容幂等 / 异内容冲突 | `LVMPS_PROTOCOL_CONTRACT_VERSION=1`、`DEF_FORMAT_V1=1`、`ENCODING_V1=1` | 不可变、旧定义保留、哈希可独立复算；不一致拒绝 |
| 协议实例 | CONSTRUCTED→PUBLISHED→WITHDRAWN→RETIRED | protocol system API=1 | 未发布不可解析；PUBLISHED→WITHDRAWN 需 attestation；RETIRED 吸收；无半可见 |
| 协议系统/治理 | realm 的 controller/control_gen 单调 | API=1 | 旧 control_gen 命令被拒；候选不自证；无裸名称跨域 |
| 装配 | READY→RUNNING(阶段1..9)→COMPLETED；失败/abort→ABORTED；残留→ISOLATED | assembly API=1 | 顺序执行；失败逆序撤回；旧服务关系保留；不半发布；不可续跑 |
| 槽位 | EMPTY→BOUND→DRAINING→DRAINED→BOUND(新代)/UNBOUND；重用前进 epoch | slots API=1 | 单活跃绑定；旧 binding_gen/lease 不复用；lease 非权限；TRIAL_ONLY 可观察 |
| 交接 | INIT→DRAINING→DRAINED→FENCED→COMMITTED→RETIRED；INIT..FENCED→ABORTED；abort 失败→ISOLATED | handover API=1 | fence 唯一发布点；commit 前可 abort、commit 后不可；旧代 fence 后零新准入；排空三类责任；失败不明回滚 |
| 生命周期 | CellCore 八态（CREATED/LOADING/READY/RUNNING/DRAINING/DRAINED/DESTROYED/FAILED） | lifecycle API=1 | 状态守卫在 MK；DRAINING→DRAINED 需三类零；DESTROYED 吸收；同代移交单主 |
| END | DECLARED→FINALIZING→TERMINAL / FAILED | lifecycle API=1 | 每持有关系三选一；未终态不 TERMINAL；END≠内存释放；destroy 需 END 清 |
| 元协议控制 | control_gen 递增，controller 原子切换 | protocol system API=1 | 旧控制命令拒绝；rules_control_gen=当前；candidate≠validator |
| 退休 | active→retired(tombstone) | retire API=1；可选扩展符号 | 引用/类型绑定/current/base 拒绝；多版本并存；不可复活 |
| 用户协议插件 | 由 base 插件生命周期 + protocol impl 声明/handover hooks | plugin API=1 | 声明是主张；不创建定义；不授予权限 |
| 用户元协议插件 | base 插件生命周期 + meta 声明/控制状态钩子 | plugin API=1 | 无隐式元权限；控制切换经 install_meta |

## 4 与 M1/M2 既有接口的对接

- `common.h`/`abi.h`：`lv_err`、`lv_reason`、`lv_tri`、`lv_mode`、`lv_cell_id`、`lv_op_id`、`lv_evidence`、`lv_diag`、`lv_mono_time`、`lv_bytes_in/out`、`lv_fnv1a64`、`lv_handle`；未改。
- `type.h`/`kernel/type.h`：复用 `lv_type_pin`（交接/类型退休/组要求）、`lv_checker_ref`/`lv_checker_binding`、`lv_effect_kind` 语义；`lv_type_system_retire_ops` 为可选扩展，不改变 M2 9+9 操作；retired 不得复活/重 pin/重编译；M2 未退休路径语义不变。
- `kernel/cell.h`：`lv_cell_id`、`lv_cell_core`、`lv_cell_info`、`lvmps_cell_core_add/get/children/transition`；生命周期编排只用合法边；任务即子 Cell；父停止由 CellCore 祖先检查强制；roles 仅观察位。
- `kernel/gate.h`：`lv_gate`、`lv_gate_versions`（`service_gen` 钉住为槽位 `binding_gen`；`view_epoch`/`constraint_version` 等仍按 M1/M2 设置）、`lv_hook_decision`（handover 重验复用其形状）。未改 gate 头，fence/commit 的版本复核由 handover revalidate 钩子 + gate 既有提交点协同。
- `kernel/constraint.h`：装配 stage 8 使用 `lv_allow_view_spec`；允许视图/版本语义不变；`install` 输出 `view_epoch/constraint_version` 写入 gate 版本。
- `kernel/auth.h`：M3 不定义授权结构；handover compat 的 auth_version 字段与 revalidate 钩子/guard 对接 M1/M4；M4 追加 `kernel/auth.h` 时本任务未依赖其新类型。
- `kernel/meta.h`/`kernel/plugin.h`/`kernel/initial.h`：M1 初材 7 项与启动顺序不变；M3 新增的 `lv_meta_loader_ext_ops` 为可选扩展，不改变 `lv_meta_loader_ops`/`lvmps_boot_load_initial_group`；M3 服务（protocol_system/slots_handover/lifecycle）为“其余内核插件”，由 host/initial 之后的装配装载，不进入 M1 必需初材组。
- `kernel/fault.h`：M3 各服务可选持有 `lv_fault_log` 用于故障事实；未新增 phase/disposition 值；故障事实不可删语义沿用。
- `kernel/image.h`：meta install 的 `checks_passed/checks_failed` 使用 `LV_BOOT_CHECK_*`；A0–A3 实际运行归 M6c。
- `plugin/plugin.h`/`plugin/checker.h`/`plugin/auth.h`/`plugin/disposal.h`：协议/元协议插件沿用 `lvmps_user_plugin_v1` + `desc.call` + hook 族；新增导出 `lvmps_protocol_v1`/`lvmps_meta_protocol_v1` 仅声明/状态钩子，不新增第二 call 入口；`get_hook_ops` 返回这些既有 hook ops 类型。
- 未 include M4/`kernel/binding.h`、`kernel/modes.h`、M6b/`store.h`/`recovery.h`/`artifact.h` 或改写的 `git.h`/`image.h`；交互通过 Cell ID、既有 ops、`lv_evidence`/opaque 引用、事件/回调与可选扩展符号。已与 m4-contract、m6b-contract 对齐写区（无文件重叠）。

## 5 T5 MPS 覆盖（仅契约面；不关闭整项或 G 门）

| 要求 | M3 契约落点 | 边界/未覆盖 |
|---|---|---|
| MPS-01 任务与固化插件共享契约 | 任务子 Cell/TaskPlan 字段（独立授权上限/额度来源/效果域/服务/处置/期限/完成证据）、`LV_TASK_FLAG_SOLIDIFIED_TEMPLATE`、`revise_plan` 增量版本、`activate`、停止/END | 固化模板注册/实例化、旧授权/额度不继承的执行与证据属 M1/M4/M5；本任务只提供计划/任务契约字段，不实现模板库 |
| MPS-04 协议先于实现、配置可追溯 | 九阶段顺序与阶段记录；定义/组/实现注册前置；四段配置与逐键来源；输入集合规范化保证排列不变；内容变化可观察；失败逆序撤回/旧服务保留；无半发布 | 具体装配动作、候选装载/激活、存储写失败/崩溃切面（M6b/实现）；四段来源完整落盘格式由实现/M6b |
| MPS-10 依赖视图退出期间可追溯 | slot 旧 binding_gen/lease 归原代；handover abort 新代恢复、旧引用清理；协议实例 WITHDRAWN 需用户 attestation；生命周期排空/END 旧代引用/子域终态不复活；retire 持有引用保护 | D/R/V desired/committed/retiring/epoch、增量刷新、服务解析属 M5；M3 只提供槽位/交接/生命周期侧的原代引用与旧代不复活边界 |
| MPS-11 交接只有一个有效准入代 | 槽位单活跃绑定、`binding_gen` 单调、`acquire` 原子选代 + 在途、DRAINING 关闭旧准入、FENCED 唯一发布点、`binding_gen+1`、旧 service_gen/lease 失效、abort 提交前且新代恢复、commit 后拒绝 abort、retire 旧代清理、重复请求/op 幂等由各 op 约定 | 并发线性化/竞争交错/崩溃切面证据由 M3 实现与独立验证；trial-only 的实际效果边界依赖 M6a/调用方 |
| MPS-21 原子性与引用深度分别计算 | 协议定义/实例/实现/模块组四种关系分离；模块组只分类不拥有生命周期；装配/槽位发布原子性 | **未覆盖**：原子单元/根编排/公开面孔引用/层号与引用深度计算不在本 9 头内；M3 未新增层号字段。若 lead 认为 MPS-21 需 M3 契约字段，请指示（§6-9）；否则该要求按 T5 归 M1/M2 结构/验证或另立模块/单元契约 |
| MPS-22 模块组不持有成员生命周期 | 模块组成员谓词/候选索引；`remove_group` 只移除分类（需 attestation 无绑定），不销毁实例；组定义退出不影响其他组实例 | 同实例多组/并发退出/重启后索引一致性证据由实现+验证；模块组注册/退出并发语义需实现遵守 |
| MPS-25 协议实例可独立组合和替换 | 定义内容寻址不可变；实例 realm 绑定；甲/乙域各自实例互不影响；replace 经 handover/发布/撤回；组成成员/暴露方法/剩余依赖；稳定代理 `backend_gen` 与 `binding_gen` 分离；abort 保留旧者；定义必需面变化须重新分类 | 跨域依赖/服务解析 (M5)；真实状态迁移与并发由实现/验证；代理后端选择策略由 broker 插件（M3 仅注册/选择/当前/固定） |
| MPS-26 协议系统与模块组职责分离 | protocol system 管理定义/实例/发布/治理；module group 仅成员/分类；三条件（定义/实例/提供者）与运行授权分离；`create/publish` 前置；无定义不得实现/实例；未发布不可解析；无服务权不广告；`get_domain` 仅 realm | 授权缺失（M4）与门执行（M1）分别在各自层；独立验证需覆盖三条件缺失零调用与半可见 |
| MPS-27 元协议作用于协议本身 | `install_meta`：control_gen/controller 校验、rules_control_gen=当前、candidate≠validator、旧控制命令 stale 拒绝、control_gen 递增、install 审计、元操作只作用协议对象、元声明无隐式权限、旧/新控制器兼容 | 候选 A0–A3 的实际运行/取证与内核更新路径属 M6c；元协议死亡/交接中断/回滚恢复由 M3 实现+M6b/M6c；M3 仅记录 checks 位，不宣称 A0–A3 完成 |
| MPS-30 除固定点外内核由 C 插件组成 | M3 新增服务均为内核插件 ops（protocol_system/slots_handover/lifecycle）+ 可选扩展；不新增固定点；复用的 Cell/gate/fault/loader 为 MK；M3 不修改机制表/不暴露用户 ABI；kernel 头不进入 user 头 | 实现是否以 C 插件 .so 装载、固定点未硬链、清单=实际装载、内核替换路径由 M3/M6c 实现与 MPS-30 独立验证；本任务仅契约 |
| MPS-45 统一生命周期与内核/半内核角色 | 所有角色共用 CellCore 八态；retire guard 引用保护；checker/type tombstone；被类型/引用链绑定时拒绝卸载；base/kernel material 不可用户 retire；多版本并存；未引用插件可卸载；可选 `lvmps_type_system_retire_ops_v1` 不改 M2 头 | 完整验收（插桩、内核更新崩溃/回滚、跨进程、快照 tombstone 持久化）属 M3 实现 + M6b/M6c + 独立验证；本任务只定契约 |
| MPS-47 交接中的类型/检查/授权兼容 | 普通交接 pin/auth/constraint/disposal/mode/协议 content_hash/interface_hash 一致；受控更新经 op+证据+重验；必需接口变化拒绝；fence/commit 两处重验；dual-admit 由单 slot binding_gen/lease 防止；服务权≠生命周期；abort 恢复旧者/新代重验；旧实例保持旧 pin | 重验钩子具体查询 type_system/checker/CIC/auth 的实现与接线由 M3/M4 实现+验证；检查器不可用/授权撤销的注入证据由独立验证；完整 G6 不由本契约关闭 |

## 6 待 lead 审核/裁定事项

1. **头数量确认**：M3.1 按 lead 列出的 9 个文件落盘（1+6+2）；M3.2（task-36）按任务描述新增 `kernel/unit.h` 为第 10 头，M3 合计 36 头（当前树 41 = 26 旧 + 10 M3 + 5 M4/M6b 在途）。lead 早前消息写“11 头”；若另有 1 个头期望，请指明；否则按 10 头冻结。
2. **哈希口径**：`interface_hash` 以完整方法签名（含方法名）为元素、按签名字节排序并加 `u32 len` 前缀串接；`content_hash` 字段顺序与测试向量见 `protocol.h`。请确认可作为独立复算的 M3 契约。
3. **“纯说明变化”**：本契约不设非规范 description 字段；语义七项文本变化 → 新 content_hash 且兼容性 UNDECIDABLE（需新版本/重新分类）；可选能力增加且接口/语义相同 → `CAPABILITY_ADDED` 可 LEGAL。请确认此口径。
4. **`install_meta` 的 A0–A3 时机**：M3 只记录 `checks_passed/checks_failed`，不运行 A0–A3；REPLACE 强制 `rules_control_gen=当前`、`candidate≠validator`、`checks_failed=0`；完整 A0–A3 证据由 M6c 的 boot_update 提供。是否接受“M3 记录、M6c 执行”，或 M3 也要求 `checks_passed` 覆盖 A0–A3？
5. **attestation 模型**：协议系统无法直接查询 slots/handover 用户数，`withdraw_instance/retire_instance/remove_group` 要求调用方传 `lv_protocol_attestation`（NO_USERS/DRAINED/TRANSFERRED/NO_BINDINGS + 可选 evidence），缺失即 `E_NOT_READY`。是否接受由调用方（meta/handover/assembly/lifecycle）举证？或需 M3 实现中让协议系统直接查询 slots/retire guard 做交叉校验？
6. **MPS-45 tombstone 与 M6b 快照（已由 lead D-4 裁定，2026-12-19）**：M2 快照格式不变、不承载 tombstone；M6b 以**结构层版本化 retirement record** 持久化并在快照/恢复导入后应用；M3 只定义内存 tombstone/不可复活语义，无需在快照中承载 tombstone。已写入 `kernel/retire.h` 注释、`v111-m3-unit-report.md` §5；m6b 报告 §5 D-4 一致。
7. **回调接线**：handover 的 `revalidate/probe/state_export/state_restore`、lifecycle 的 `probe/observe` 为配置回调（缺失 fail closed）；assembly 的阶段动作由实现内部编排。请确认由 M3 实现 lane 提供真实回调、测试/验证通过真实服务或受控 probe 注入（不写桩）。
8. **TRIAL_ONLY 强制点**：slot lease 暴露 `LV_SLOT_BINDING_FLAG_TRIAL_ONLY`；M3 冻结的 gate 不解析 slot flags。请裁定由 M6a effects/disposal 层或调用方/代理强制执行“fence 后、commit 前仅试运行、外部效果须 commit 后”，并在 M3/M6a 实现中登记；如需 MK 级强制则需另行契约变更（本任务不改 gate）。
9. **MPS-21**：已由 task-36 补丁处理：新增 `kernel/unit.h`，定义单元/原子/根编排/入口绑定/直接引用边/公开面孔/层号深度/环/可达集；详见 `audit/implementation/v111-m3-unit-report.md` 与本文 §12。请审核该模型（ROOT/ATOMIC/AUX、ORCHESTRATES/REFERENCES、rule_id、reachable_hash、层号上限 64）与 kplug.meta_loader 可选导出归属。
10. **M4/M6b 对接**：M4 通过 `lv_meta_loader_ext_ops.get_hook_ops` 取 auth/disposal/checker ops，用 `lv_retire_guard_ops` 的 AUTH/DISPOSAL/PLUGIN target hold 并在解绑/排空后 release；M4 可选 `lvmps_auth_m4_v1` 经新增的 `lv_meta_loader_ext_ops.resolve_symbol` 解析（缺失则 provider_caps=0/失败关闭）；M6b 读 `lv_handover_info.cleanup_ref/residual_items/retire_pending` 与 `lv_lifecycle_event` 对接恢复/待定，并按 D-4 以结构层 retirement record 处理 tombstone；不 include 彼此新头。请确认。
11. **可选扩展符号由谁实现/导出**：`lvmps_type_system_retire_ops_v1`（kplug.type_system）、`lvmps_meta_loader_ext_ops_v1`（kplug.meta_loader，含 `resolve_symbol`）、`lvmps_retire_guard_ops_v1`（kplug.lifecycle）、`lvmps_protocol_system_ops_v1`、`lvmps_slots_ops_v1`/`lvmps_handover_ops_v1`（同一 kplug.slots_handover 实例）、`lvmps_lifecycle_ops_v1`、`lvmps_assembly_ops_v1`、`lvmps_unit_ops_v1`（M3.2，建议 kplug.meta_loader）；请在 M3 实现任务中明确写区/lane。
12. **README/harness/contract_check 集成**（lead 负责，本任务未改）：① `include/lvmps/README.md` 更新为 36 头并登记 M3 新头/契约/L0 变更（建议 L0-08 起）；② `tests/v111/harness/check-headers.sh` 必需头集合加 10 个头（含 `kernel/unit.h`），user-facing 隔离检查加入 `protocol.h`、`plugin/protocol.h`、`plugin/meta.h`；③ `contract_check.c` 增 M3 静态断言（API/阶段/枚举/协议/单元测试向量等）；④ 当前 m4/m6b 在途头完成后复跑全量。
13. **结构体上限/常量**：headers 中 `*_MAX`（如定义/实例/组/持有/lease/END 项）为契约下界/默认建议；实现可按内存预算调整但不得低于契约最小语义；请确认或给定值。

## 7 未完成 / 未覆盖与风险（显式保留）

1. **无实现/无测试/无验证**：本任务不写实现、不写桩、不运行 M3 探针；`protocol_system/assembly/slots_handover/lifecycle/retire_guard/type retire/meta loader ext` 的服务符号尚未实现；M3 任何 MPS/G 门未通过；旧 309 与 M1/M2 证据不计入 M3。
2. **未跑集成构建**：未跑 `v111-check`/`v111-test`/`v111-harness`/`v111-plugins`/`lock-test`；`check-headers.sh` PASS 41 头（含 `kernel/unit.h`），`check-doc` RC=0，但 required/user-surface 集合尚未纳入 M3 新头，且 `contract_check` 未增 M3 断言（均由 lead 集成）。本报告与 `v111-m3-unit-report.md` 只证明新头自包含/ASCII/编译期与测试向量自测。
3. **契约—实现风险**：
   - 装配九阶段的动作、失败原子性/逆序撤回、跨服务残留责任依赖实现；若某阶段内部部分提交未清理，ISOLATED 只能记录不能自动修复。
   - 协议系统不校验 type pin 的真实类型注册/检查器可用性（声明/谓词层），完整校验由 type_system/gate/handover revalidate 完成；成员评估的 UNDECIDABLE/CONFLICT 判定细节需实现与独立验证对齐。
   - handover 的语义等价/协议兼容由协议系统比较与 revalidate 钩子提供；文本语义差异一律 UNDECIDABLE；钩子若被实现为恒 LEGAL 则是假通过风险，需独立验证注入不可用/撤销/版本变化。
   - retire tombstone 的持久化由 M6b 结构层 retirement record 承担（D-4）；M2 快照不改、M3 头只定义内存语义；M6b/恢复实现须在快照导入后应用 tombstone 并阻止复活；M2 未退休语义不得被实现意外改变。
   - `TRIAL_ONLY` 当前仅为可观察标志，未在 MK gate 强制；需 M6a/调用方落实，否则 fence 后 commit 前的外部效果边界仅靠约定。
   - meta 的 A0–A3、旧代保留/回滚与内核更新路径属 M6c；M3 `install_meta` 不能替代 M6c 证据。
   - 同代生命周期移交与新代/新映像重签的边界依赖 M4 授权；M3 不定义授权结构，transfer 仅同代。
   - 跨进程/跨语言：所有结构同域布局，无 wire codec；基线/状态字节的格式/摘要由实现/协议声明，M6b/M8 需版本化。
   - MPS-21 已由 M3.2 补丁覆盖契约面（§12 / 单元报告）；仍无实现/独立验证；行为层（根不内联领域规则、面孔不复制选择、层号不作优先级）需独立验证；内部递归终止另验。
4. **风险**：M3 头较多且跨服务（协议/装配/槽位/交接/生命周期/退休），实现 lane 需严格按 ops/错误表对齐；若实现发现字段不足/需简化，须走 L0 契约变更并通知 lead/独立验证，不得静默偏离。本代理不冻结头；冻结后变更须显式 L0 登记并通知各 lane。

## 8 自测命令与结果（WSL Ubuntu，GCC 11.4.0，2026-12-18/19）

环境：`wsl.exe -d Ubuntu`；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；WSL 本机 NAT 提示写入 stderr，不影响命令退出码/结果；自测产物写 `/var/tmp`，不改仓库构建产物。

| # | 命令 | 结果 |
|---:|---|---|
| 1 | 逐头编译：`printf '#include <lvmps/%s>\n' "$rel" | cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only -x c -`（10 个 M3 头） | **10/10 OK**（含 `kernel/unit.h`；M3.2 复跑见单元报告 §6） |
| 2 | M3 头 ASCII 检查（逐字节 `>127` 扫描） | **ASCII_OK**（10 个文件；M3.2 另核 unit.h/retire.h） |
| 3 | 聚合自测：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude /var/tmp/m3_selftest.c -o /var/tmp/m3_selftest && /var/tmp/m3_selftest`（M3.1：9 头+协议向量 13 checks）；`/var/tmp/m3_unit_selftest.c`（M3.2：10 头+层号/原子推演 13 checks） | **`M3_SELFTEST PASS: 13 checks`**；**`M3_UNIT_SELFTEST PASS: 13 checks`**，RC=0 |
| 4 | `make check-ascii` | **RC=0**：`OK ascii: 99 files`（含 M3 新头；不含外部/临时文件） |
| 5 | `bash tests/v111/harness/check-headers.sh` | **RC=0：`[headers] PASS: 41 public headers compile standalone (C17, -Werror); required set present; user/kernel surface separated`**（含 M3 10 头与 M4/M6b 5 个在途头）。脚本 required 集合仍为旧 26 头、user-surface 清单未含 `protocol.h`/`plugin/{protocol,meta}.h`，待 lead 集成更新 |
| 6 | 用户面隔离扫描（新用户面 `protocol.h`/`plugin/{protocol,meta}.h`） | **OK**：无 `<lvmps/kernel/` 引用、无 `lv_mechanism_table`/`lv_kernel_plugin_env`/`src/v111`/`internal/` 泄漏；全部公共头无引号 include |
| 7 | `make check-doc`（本报告落盘后） | **RC=0**：`OK docs: current v1.11 layout consistent` |
| 8 | 未执行（显式） | `v111-check`/`v111-test`/`v111-harness`/`v111-plugins`/`lock-test`；M3 实现/独立验证；不把未执行计为通过 |

**注**：`check-headers.sh` 自动编译全部公共头（现 41 个，含 10 个 M3 头）；需 lead 在集成时把 10 个新头加入 required/user-surface 检查并复跑。本任务未修改该脚本。

## 9 协调记录

- **lead**：确认 9 文件方案（protocol.h + kernel 6 + plugin 2），条件为：`protocol.h` user-facing 自包含；retire 独立含 guard/tombstone/可选 `lvmps_type_system_retire_ops_v1`；不 include M4/M6b 新头；明确状态机/错误映射/ABI/struct_size/reserved/三态/哈希口径；ASCII；不改既有头/README/harness/Makefile/scripts；完成后自测、写报告、通知并 claim/complete task-32。本报告已据此。
- **m4-contract**：写区不冲突（其追加 `kernel/auth.h`/`plugin/auth.h`、新增 `kernel/modes.h`/`kernel/binding.h`；本任务只读不 include 其新头）。已答复：`get_hook_ops` 位于 `kernel/retire.h` 的 `lv_meta_loader_ext_ops`（`lvmps_meta_loader_ext_ops_v1`）；auth/disposal provider 用 retire guard AUTH/DISPOSAL/PLUGIN target hold，`unload_checked` 对受引用 provider 返回 `E_DRAINING/retire.refs`；生命周期事件与同代移交/新代重签对接见 `lv_lifecycle_event`/`lv_transfer_request`。**task-36 追加**：应其请求在 `lv_meta_loader_ext_ops` 增加 `resolve_symbol`，供其解析可选 `lvmps_auth_m4_v1`（不定义 M4 类型）。
- **m6b-contract**：写区不冲突（其新增 `kernel/{store,recovery,artifact}.h`、追加 `git.h/image.h`）。已答复：handover/lifecycle 不 include recovery.h；通过 `cleanup_ref/residual_items/retire_pending`、`lv_lifecycle_event`、`export_baseline` 与 opaque 引用对接；tombstone 持久化按 lead D-4 由 M6b 结构层版本化 retirement record 在快照导入后应用（M2 快照不变）；M3 头声明内存语义。
- **未越权**：未改 README/harness/Makefile/scripts/M1-M2 头；未写实现；未提交；未改旧树/external/D13。

## 10 交付清单

- 新公共头 10 个：`include/lvmps/protocol.h`；`include/lvmps/kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h`；`include/lvmps/plugin/{protocol,meta}.h`。
- 报告：`audit/implementation/v111-m3-contract-report.md`（本文件）；`audit/implementation/v111-m3-unit-report.md`（M3.2 MPS-21 补丁）。
- 临时自测：`/var/tmp/m3_selftest.c`、`/var/tmp/m3_selftest`、`/var/tmp/m3_unit_selftest.c`、`/var/tmp/m3_unit_selftest`（仓库外；不在交付树）。
- 未改动：既有 26 头、README、harness、Makefile、scripts、旧树、external、D13、提案；未提交/推送。

## 11 待 lead 冻结后（建议）

1. Lead 审核本报告与 10 头（含 M3.2 `kernel/unit.h`、`kernel/retire.h` 追加），裁定 §6/§12 各项；冻结后登记 L0 契约变更（建议 L0-08：M3.1 新增 9 头与符号/ABI=1；L0-09：可选扩展符号 `lvmps_type_system_retire_ops_v1`/`lvmps_meta_loader_ext_ops_v1`/`lvmps_retire_guard_ops_v1` 及 `resolve_symbol`；L0-10：README/harness/contract_check 36 头与静态断言；L0-11：M3.2 新增 `kernel/unit.h`/`lvmps_unit_ops_v1`/D-4 注释）。
2. 通知实现 lane：M3 协议/装配、槽位/交接、生命周期、退休/引用保护、构建/插件包装（kplug.protocol_system、kplug.slots_handover、kplug.lifecycle、kplug.meta_loader 扩展、kplug.type_system 扩展）；写区互斥并明确可选扩展符号导出归属。
3. 通知独立验证 lane：以 T5 MPS-01/04/10/11/21/22/25/26/27/30/45/47 与 `audit/verification/v111/M3/` 对齐；重点反例：缺协议/作用域冲突/失败半发布、双准入/旧代新票/排空未清、跨版本静默交接、模块组销毁他组实例、旧管理器命令仍有效/自证自批、引用中 checker 卸载、base 替换、END 未终态宣称、旧快照复活 retired 等。
4. 冻结后任何字段/错误/语义改动走显式 L0 变更并通知各 lane。

## 12 M3.2 补丁（task-36：MPS-21 单元/原子/根编排/引用层号）与 D-4/M4 更新

> 本节为 task-36 落盘后的补记；详细说明、错误映射与 T5 MPS-21 对照见 [v111-m3-unit-report.md](v111-m3-unit-report.md)。本报告 §0-§11 保留 M3.1 冻结前记录，头数/自测/待裁定以本节为准。

### 12.1 新增与变更

- **新增** include/lvmps/kernel/unit.h（533 行）：MPS-21 契约；可选扩展符号 lvmps_unit_ops_v1（建议 kplug.meta_loader 导出；不新增固定点/kplug）；API 版本 1、struct_size 校验、reserved=0。
- **追加** include/lvmps/kernel/retire.h（364 行）：① D-4 注释（M2 快照不变；M6b 结构层版本化 retirement record 在快照/恢复导入后应用；M3 只定义内存 tombstone/不可复活语义）；② lv_meta_loader_ext_ops 末尾追加 resolve_symbol(ctx, load_id, symbol, out, diag)，供 M4 解析可选 lvmps_auth_m4_v1 / M6a 可选处置扩展；不定义 M4 类型、不 include M4 头；既有字段/顺序/语义不变。
- **未改**：protocol.h、kernel/{protocol,assembly,slots,handover,lifecycle}.h、plugin/{protocol,meta}.h；全部 M1/M2 头；README/harness/Makefile/scripts/旧树/external/D13；未提交。
- **头数**：M3 公共头 36（26 旧 + 10 新）；当前工作树 41（含 m4/m6b 在途 5 头）。

### 12.2 MPS-21 模型要点

- 单元：(unit_id, unit_version) 不可变、内容寻址；面孔（face）含 visibility PUBLIC/PRIVATE、kind DOMAIN/ORCHESTRATION/CONTROL、rule_id、name/signature；face_id/name/rule_id 单元内唯一；FACE 记录无分支/候选/选择表。
- 入口绑定：ATOMIC（原子唯一可调用入口，PUBLIC DOMAIN 面孔）/ ROOT（流程唯一根编排入口，PUBLIC ORCHESTRATION 面孔，rule_id=0）/ AUX（CONTROL 面孔的查询/取消入口，不决定生命周期）。
- 原子：无 ROOT 且无 ORCHESTRATES 边，恰一个 ATOMIC 入口；可含只读 REFERENCES 边与多个公开面孔。流程：恰一个 ROOT 且 ORCHESTRATES 边 >= 1；无 ATOMIC 入口。
- 直接引用边：ORCHESTRATES（直接编排步骤；order 非零唯一，工作序）与 REFERENCES（只读公开面孔依赖；order=0）；两类边均计入层号与可达集。目标必须已注册、同 realm、PUBLIC 且非 CONTROL；目标 content_hash 可选 pin。
- 环/层号：跨单元图先查环（含自引用）→ unit.cycle；leaf layer=0；layer(u)=1+max(layer(target))；layer>64 → E_DEPTH_EXCEEDED/unit.depth。环与深度先于层号判定。
- 可达集：ORCHESTRATES+REFERENCES 传递闭包（不含自身）；reachable_hash=FNV1a64(按 unit_id/version 排序的 str(id)||u64(version)||u64(content_hash))；空集 0xcbf29ce484222325；expected_reachable_hash 非零且不等 → unit.reachable。
- 根唯一/叶无根：有步无根 → unit.root_missing；多 ROOT → unit.root_duplicate；有 ROOT 无步 → unit.root_empty；ROOT 绑 DOMAIN → unit.root_domain；AUX 非 CONTROL/ROOT 绑 CONTROL/私有入口 → unit.entry；原子缺/多 ATOMIC 或非 DOMAIN → unit.atomic_entry。
- 层号不兼作优先级/版本/域号：无 API 消费 layer 做调度/选择/版本/域/授权；realm/unit_version 独立；分析报告固定置 LAYER_STRUCTURAL_ONLY；步骤工作序用 order，不用 layer。
- 内部递归另验：自引用/跨单元环拒绝；面实现内部递归必须由类型/检查器预算、测量递归界或证明另证；报告固定置 INTERNAL_RECURSION_UNCHECKED；INTERNAL_RECURSION 标志仅信息性。
- 行为边界：结构层提供 PRIVATE/CONTROL 引用拒绝、DOMAIN 作 ROOT 拒绝、root rule_id=0、重复 rule 检查等机械代理；根不内联领域规则、面孔不复制业务选择、层号变化不改行为/优先级需独立验证行为探针（报告置 FACE_BEHAVIOR_NOT_PROVEN）。
- A.4 示例（自测向量）：H/Check/W/L/P layer 0 atomic；F（ROOT 编排 H,Check,W + REFERENCES L）layer 1 non-atomic；加 H REFERENCES P（新版本）后 H layer 1 仍 atomic、F layer 2 仍 non-atomic；移除后恢复 H=0、F=1。详见单元报告 §2.5。

### 12.3 T5 MPS-21 契约面覆盖（不关闭 G1）

| T5 要素 | 契约落点 | 边界 |
|---|---|---|
| 正例：原子+只读参数依赖层号变原子不变；完整装配可枚举、多面孔 | 原子/流程规则、REFERENCES/ORCHESTRATES、get_unit/analyze_units/list_units、faces/AUX | 行为层与优先级不变需独立验证 |
| 负例：加依赖变原子、层号当优先级、私面引用、根执行领域计算、规则多点定义、引用环、可达集不符 | unit.atomic_entry/root_domain/private_face/face_kind/rule/cycle/reachable 等 | 跨单元重复 rule、根内联领域规则需行为/审查 |
| 故障注入：深层引用、多面孔、私面变异、移除根、引用变化重算 | MAX_LAYER=64 与 unit.depth；不可变新版本重算；旧版本保留；list/analyze 枚举 | 实现/独立验证 |
| 判定条件 | 结构分析与测试向量；expected_reachable_hash；限制 flags | 需实现 + 独立验证（T5 MPS-21 全部证据） |

### 12.4 D-4 与 M4 resolve_symbol

- **D-4（lead 2026-12-19）**：已落实到 kernel/retire.h 注释、单元报告 §5 与本报告 §6-6/§7；与 m6b 报告 §5 D-4 一致。M3 不要求在 M2 快照中承载 tombstone；不能复活由 M6b retirement record 在导入后应用保证。
- **resolve_symbol**：kernel/retire.h 追加（仅 ACTIVE 用户插件；未知 load id E_STALE_HANDLE；非 ACTIVE E_NOT_READY；缺符号 E_OUT_OF_SCOPE/MISSING_COVERAGE；空参 E_INTERNAL；不解释符号；loaded 期间有效）。m4-contract 已收到回信/将登记：M4 经此解析 lvmps_auth_m4_v1，缺失则 provider_caps=0 且 M4-special 查询失败关闭。

### 12.5 M3.2 自测（WSL Ubuntu，GCC 11.4.0）

| # | 命令 | 结果 |
|---:|---|---|
| 1 | kernel/unit.h 独立严格编译（c17 -Wall -Wextra -Werror -Wswitch-enum -Iinclude） | OK（补 kernel/fault.h 后） |
| 2 | 10 个 M3 头逐一同上编译 | 10/10 OK |
| 3 | unit.h/retire.h ASCII 逐字节扫描 | ASCII_OK |
| 4 | ad hoc 自测 /var/tmp/m3_unit_selftest.c（10 头+M1/M2 核心头；常量/枚举/ABI/结构 + A.4 层号/原子推演 13 checks） | M3_UNIT_SELFTEST PASS: 13 checks（RC=0） |
| 5 | bash tests/v111/harness/check-headers.sh | RC=0：PASS 41 public headers |
| 6 | make check-ascii | RC=0：OK ascii: 99 files |
| 7 | 未执行 | v111-check/v111-test/v111-harness/v111-plugins/check-doc/lock-test；MPS-21 实现/独立验证；不计通过 |

### 12.6 待 lead 审核（M3.2 新增）

1. kernel/unit.h 与 lvmps_unit_ops_v1 归属（建议 kplug.meta_loader 可选扩展；不新增 kplug）。
2. 入口角色模型（ROOT/ATOMIC/AUX）与根/原子/叶规则；ORCHESTRATION 面孔必须且只能绑 ROOT；AUX 仅 CONTROL。
3. rule_id 语义（单元内唯一 + 根直接步骤重复拒绝；跨单元重复由验证清单审查/是否需全可达集唯一）。
4. reachable_hash 口径与 expected_reachable_hash 可选；层号上限 64、E_DEPTH_EXCEEDED（50）由本接口声明使用。
5. 行为层验证口径（根不执行领域计算、面孔不复制业务选择、层号不作优先级）；内部递归另验不要求 unit.h 承载证明。
6. lv_assembly_request 未加 units；如需装配阶段消费 unit 声明请裁定 L0 变更。
7. lv_meta_loader_ext_ops.resolve_symbol 是否保留（M4 请求；不影响既有 get_hook_ops/unload_checked）。
8. README/harness/contract_check 更新为 36 M3 头（当前树 41），required 加 unit.h，contract_check 增 M3.2 断言（lead 负责）。

## 13 冻结确认（lead 评审，2026-12-19）

- 评审文件：[v111-m3-contract-review.md](v111-m3-contract-review.md)；结论：**M3 公共头与契约冻结（10 头：M3.1 9 头 + `kernel/unit.h`）**，后续实现按评审裁定；本文件与全部 M3 证据未提交。
- 裁定落地对照：① `unit.h`/`lvmps_unit_ops_v1` 归 `kplug.meta_loader` 可选扩展（不新增 kplug/固定点）；② ROOT/ATOMIC/AUX 与根/原子/叶规则确认；③ `rule_id` 单元内唯一 + 根直接步骤重复拒绝，不要求跨单元全可达集唯一；④ 层号/可达集/环/64/50/`E_DEPTH_EXCEEDED`/`reachable_hash` 口径确认；⑤ 原子性与引用深度分别计算、层号不兼优先级、内部递归另验、A.4 向量，行为层另验证，报告限制 flags 接受；⑥ `lv_assembly_request` 本次不加 units；⑦ `resolve_symbol` 保留；⑧ D-4 按结构层 retirement record/M6b 持久化/M2 快照不变；⑨ M3.1 哈希/向量、install_meta（M3 记录/M6c 执行）、caller attestation、回调 fail closed、TRIAL_ONLY（M3 仅暴露）、M4/M6b 不跨 include、可选扩展归属均接受。
- 后续：README/harness/required/user-surface/`contract_check` 由 lead 在 M4/M6b 头与 M7 构建稳定后统一整合；冻结后字段/语义变更走显式 L0 并通知 m3 实现/验证 lane；本代理按指示**保持停写**（仅本报告文档补记）；未提交。


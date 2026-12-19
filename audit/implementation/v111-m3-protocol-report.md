# lv-MPS M3.A 协议系统 / 元协议 / 装配 / 单元-MPS-21 实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-38：M3.A 协议系统/元协议/装配/单元-MPS-21 实现（含子任务 task-46 单元服务、task-47 meta_loader 扩展 ops） |
| 执行者 | m3-protocol（主实现）；m3-protocol/m3-unit-impl（单元服务）；m3-protocol/m3-ext-impl（meta_loader 扩展） |
| 日期 | 2026-12-19 |
| 状态 | 实现、单元/负例/对抗测试落盘；**未提交、未推送**；独立验证由 m3-verifier 另行完成与判定 |
| 依据 | AGENTS.md；D13 v1.11 §3.2/§5.1–5.4/§5.6/§6.1–6.2/§9/§15/§18；P-013（D1/D8/D9）；`audit/implementation/v111-m3-contract-review.md`（M3 契约冻结 + lead 接线裁定）；`audit/implementation/v111-m3-contract-report.md`；`v111-m3-unit-report.md`；T5 MPS-01/04/10/11/21/25/26/27/30/45/47；lead 2026-12-19 接线裁定（导出归属/装配绑定/constraint getter） |
| 写区 | `src/v111/kernel/{protocol,assembly,unit}/**`、`src/v111/internal/{protocol,assembly,unit}/**`、`src/v111/plugins/initial/{kplug_protocol_system.c,kplug_meta_loader.c}`、`tests/v111/{unit,negative,adversarial}/*m3_protocol*`、`*m3_assembly*`、`*m3_unit*`、`audit/implementation/v111-m3-protocol-report.md`；经 lead 单独批准：`src/v111/kernel/constraint/constraint_service.c`、`src/v111/internal/constraint/constraint_internal.h` 的按实例键控 getter（追加式）；`src/v111/kernel/protocol/meta_loader.{c,h}`（ext ops） |
| 未改动 | 公共头 `include/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、旧 `src/tests/examples`、`external/`、D13/提案、其他 lane 文件（slots/handover/lifecycle/type retire/retire guard 由 m3-slots/m3-lifecycle 实现）；未提交/推送/reset/checkout |
| 证据边界 | 本报告只给实现方证据；ad hoc 编译/运行与（如取得构建锁后的）官方 `v111-build`/`v111-test` 结果均如实列出；**不宣称 M3 完成、不宣称任何 MPS 整项通过或 G 门关闭**；旧 309 项与 M1/M2 证据不计入 M3 |

## 0 结论摘要

1. **协议系统**（`src/v111/kernel/protocol/protocol_system.c`，3827 行）：完整实现 `kernel/protocol.h` 的 `lv_protocol_system_ops` —— 不可变内容寻址定义（规范哈希与头中 worked example 逐字节一致：`interface_hash=0xf8981fd328e72666`、`content_hash=0xcb94d434eaa05c25`）、兼容性矩阵（SAME/CAPABILITY_ADDED/PROVIDER_SUPERSET/INCOMPATIBLE_SURFACE/INCOMPATIBLE_CAPABILITY/INCOMPATIBLE_HANDOVER/SEMANTICS_CHANGED/UNDECIDABLE + `reclassify_required`）、实例四态与组成校验、实现声明/撤销、模块组（ALL/ANY；MEMBER/NOT_MEMBER/UNDECIDABLE/CONFLICT；候选分类；移除不销毁实例）、域表（按 realm 身份；无裸名解析）、治理（control_gen/controller 校验；旧控制器命令拒绝；候选自批/自发布拒绝；rules_control_gen 必须为当前代；A0–A3 位记录）、selfcheck/stats。
2. **装配服务**（`src/v111/kernel/assembly/assembly_service.c`，3172 行）：完整实现 `kernel/assembly.h` 九阶段、四段配置（ENTRY→MODULE_GROUP→RUN_GROUP→PLUGIN，后段整格覆盖、逐键来源、重复键/scope 冲突拒绝）、输入集合规范化（合法输入排列不变；重复身份拒绝）、阶段记录、失败逆序撤回、旧服务关系保留、residual→ISOLATED/cleanup_ref、显式 abort、COMPLETED/失败终态不可续跑、`merge_config`、stats。stage 3/5 真实写入同一协议系统注册表；stage 6 仅激活 `INTERNAL_ONLY` 受限组件；stage 8 真实编译/安装 allow view 并写 gate 版本元组；stage 9 先整阶段预检再发布实例/绑定槽位，失败时无半发布。
3. **单元结构分析服务**（MPS-21，`src/v111/kernel/unit/unit_service.c`，2007 行；task-46）：完整实现 `kernel/unit.h` 的 `lv_unit_ops`；详见 `audit/implementation/v111-m3-protocol-unit-subreport.md`（本报告 §2.4/§4 摘要）。
4. **meta_loader 扩展 ops**（`retire.h`，task-47）：`lvmps_meta_loader_ext_ops_v1` 的 `get_hook_ops`/`unload_checked`/`resolve_symbol`，含 pin 防并发 unload 与真实 `kplug.lifecycle` guard 集成；详见 `audit/implementation/v111-m3-protocol-ext-subreport.md`。
5. **导出接线**（按 lead 2026-12-19 裁定）：`kplug.protocol_system.so` 仅导出 `lvmps_protocol_system_ops_v1`；`kplug.meta_loader.so` 导出既有 `lvmps_meta_loader_ops_v1` + `lvmps_meta_loader_ext_ops_v1` + `lvmps_unit_ops_v1` + `lvmps_assembly_ops_v1`（每包装映射各一实例；保留 M1 单包装多状态约束）。`lvmps_*_ops_v1` 是**零参函数**（返回 ops 指针），不是数据符号。
6. **跨服务绑定**（按 lead 裁定，不使用单一可变全局默认）：`src/v111/internal/protocol/service_registry.{h,c}` 提供按 `(boot_generation, cells, gate)`（+ arena 消歧）键控的宿主实例表；协议系统 configure 注册、destroy 注销；装配按相同键查唯一匹配，0 或多于 1 匹配一律失败关闭（`E_NOT_READY/assembly.binding`）。constraint 增加按实例键控的 `lvmps_constraint_ops_for()`；slots 使用 m3-slots 提供的 `lvmps_slots_ops_for()`（弱符号，缺失即失败关闭）。多实例/多 fixture 隔离由不同 cells/gate 指针自然成立。
7. **实现方测试**（WSL Ubuntu GCC 11.4.0，严格 flags 与 Makefile 一致）：
   - `m3_protocol_system_test`：**76 checks / 0 failed**；`m3_assembly_test`：**64 checks / 0 failed**；`adv_m3_protocol_registry_race`、`adv_m3_assembly_concurrent_begin`：PASS；
   - 协议负例 4 个（duplicate/self_publish/control_stale/relation_attest）与装配负例 3 个（bad_config/missing_admission/conflict_definition）全部按首行指令精确退出并打印 `LVMPS-NEG-RESULT`、side_effect=0；
   - 子任务：unit 服务 327 checks + 22 负例（ad hoc；父代理复跑 service=200/analysis=83/adv=17+27 与 4 个负例）；meta ext 267+27 checks + 7 负例；详见两份子报告。
   - 官方 `make BUILD=... v111-test` 结果见 §6（受其他 lane 长时持锁影响时如实记录）。
8. **未宣称/未覆盖**：不宣称类型注册真实核验、A0–A3 完整运行、TRIAL_ONLY 强制、独立验证通过；装配的 auth/disposal/type-pin 深层核验受冻结 ABI（无绑定查询面）与 M4/M2 接线限制，见 §7；config 校验发生在 `begin` 而非 stage 1（见 §7 裁定项 1）。

## 1 交付物

| 文件 | 行数 | 说明 |
|---|---:|---|
| `src/v111/kernel/protocol/protocol_system.c` | 3827 | 协议系统服务实现（定义/比较/实例/实现/组/域/元治理/selfcheck/stats） |
| `src/v111/internal/protocol/protocol_internal.h` | 44 | host 入口：create/destroy/ops_for |
| `src/v111/kernel/protocol/service_registry.c` + `src/v111/internal/protocol/service_registry.h` | 154 / 62 | 宿主实例键控绑定表（boot_generation/cells/gate + arena 消歧；唯一匹配） |
| `src/v111/kernel/assembly/assembly_service.c` | 3172 | 装配九阶段/四段配置/规范化/逆序撤回/abort/merge_config/stats |
| `src/v111/internal/assembly/assembly_internal.h` | 32 | host 入口：create/destroy |
| `src/v111/plugins/initial/kplug_protocol_system.c` | 96 | `kplug.protocol_system` 包装（id hash `0xc60155dc4e9300dc`，导出 `lvmps_protocol_system_ops_v1`） |
| `src/v111/plugins/initial/kplug_meta_loader.c` | 162 | 追加 `lvmps_meta_loader_ext_ops_v1`（m3-ext-impl）、`lvmps_unit_ops_v1`、`lvmps_assembly_ops_v1`（m3-protocol）；保留 `lvmps_meta_loader_ops_v1` 与 M1 约束 |
| `src/v111/kernel/protocol/meta_loader.c` / `.h` | 2150 / — | ext ops（get_hook_ops/unload_checked/resolve_symbol）与 pin 并发保护（m3-ext-impl） |
| `src/v111/kernel/unit/unit_service.c` + `src/v111/internal/unit/unit_internal.h` | 2007 / 56 | MPS-21 单元结构分析（m3-unit-impl） |
| `src/v111/kernel/constraint/constraint_service.c`（追加） | — | 按实例键控的 `lvmps_constraint_ops_for()` 与 create/destroy 注册/注销（lead 批准；m4-modes 已在其上追加 M4 unrestricted 豁免） |
| `src/v111/internal/constraint/constraint_internal.h`（追加） | — | `lvmps_constraint_ops_for` 声明 |
| `tests/v111/unit/m3_protocol_system_test.c` | 1422 | 协议系统实现测试（76 checks） |
| `tests/v111/unit/m3_assembly_test.c` | 1660 | 装配实现测试（64 checks） |
| `tests/v111/unit/m3_protocol_test_util.h`、`m3_assembly_test_util.h` | 206 / 468 | 负例/对抗测试共用 fixture（仅测试用） |
| `tests/v111/negative/neg_m3_protocol_*.c` | 4 文件 | duplicate_definition/self_publish/control_stale/relation_attest |
| `tests/v111/negative/neg_m3_assembly_*.c` | 3 文件 | bad_config/missing_admission/conflict_definition |
| `tests/v111/adversarial/adv_m3_protocol_registry_race.c`、`adv_m3_assembly_concurrent_begin.c` | 202 / 136 | 定义拷贝/并发竞争、并发九阶段装配 |
| 子任务文件 | — | unit 服务测试/负例/对抗（`m3_unit_*`）与 ext 测试/负例（`m3_protocol_ext_*`）、两份子报告 |
| `audit/implementation/v111-m3-protocol-report.md` | 本文件 | 总报告 |

未改公共头、Makefile、scripts、harness、旧树、`external/`、D13；未提交、未推送。

## 2 实现结构

### 2.1 协议系统（按七块 A–G）

- **A 入口/自检**：`configure`（一次；分配有界表；加入宿主实例表）→ `register_domain(INITIAL_ROOT)` → `selfcheck`（GOVERNANCE/DEFINITIONS/INSTANCES/GROUPS/IMPLS/DOMAINS 位；全过返回 `LV_OK` 且 `failed==0`；任一失败返回 `E_INTERNAL` 并填 `failed` 与 detail，只读）。
- **B 模块组**：`register_group/get_group/evaluate_member/classify/remove_group`；组内容寻址（规范编码见头）；成员判定：候选声明缺失→NOT_MEMBER；声明了组禁止协议→CONFLICT；声明 capability 而定义未定义→CONFLICT；定义材料缺失→UNDECIDABLE；ALL 下确定违反优先于未知；ANY 下任一满足即 MEMBER；`classify` 列出 realm 内全部实现声明（按注册序），容量约定同列表。`remove_group` 仅在存在匹配的 PUBLISHED 实例时强制 attestation；始终不销毁实例。
- **C 实现声明**：`register_implementation` 要求定义已注册（protocol-before-implementation，否则 `E_NOT_READY/protocol.phase`）；校验 plugin id/hash/版本、handover class 与定义一致、capability 必须是定义声明过的、interface_hash 0 或匹配、type pins 结构合法；同 cell 同声明幂等、异声明 `E_TYPE_MISMATCH/protocol.conflict`；`revoke_implementation` 仅移除候选索引（不触碰插件/实例生命周期）。
- **D 卸载**：`revoke_implementation/remove_group/withdraw_instance`；withdraw/retire 需要 `lv_protocol_attestation`（flags 非零、op 有效；缺失 `E_NOT_READY/protocol.relation`）。
- **E 激活**：`create_instance`（Cell 必须同 realm、存活、带 `LVMPS_ROLE_PROTOCOL_INSTANCE`；定义已注册且 handover class 匹配；组成成员同 realm/已存在/非 RETIRED/内容匹配、跨成员同名异签名冲突拒绝、exposed 必须由成员提供、remaining 唯一；状态 CONSTRUCTED 不可解析）→ `publish_instance`（CONSTRUCTED→PUBLISHED；校验 Cell/定义/域仍有效）→ `withdraw_instance`（需 attestation）→ `retire_instance`（仅 WITHDRAWN；终态）。
- **F 自举/元治理**：`install_meta`：INITIAL_ROOT 仅当域尚无控制器（`old/rules=0`、`gov.control_gen/controller=0`；新代=1）；REPLACE 要求当前控制器、`gov.control_gen/controller` 匹配、`old_control_gen==current`、`rules_control_gen==current`、`gov.actor != candidate_cell`、`checks_failed==0`、`checks_passed` 无未知位（A0–A3 位记录，不宣称完整性）；`checks_failed!=0`/未知位/rules 不符→`E_OUT_OF_SCOPE/protocol.validate`；actor==candidate→`protocol.self_publish` 并计数；旧代命令→`protocol.control_stale` 并计数；提交后 `control_gen+1`、controller 切换、写审计记录。`get_meta_install` 可取。
- **G 域表**：`register_domain/get_domain` 按 realm 身份；首次必须带 INITIAL_ROOT；允许把控制器留待 `install_meta INITIAL_ROOT`（controller/control_gen 同时为 0）；重复注册拒绝；无裸名解析。
- **观察**：`get_system_info`（realm 级控制代/控制器/系统 Cell；definitions/groups 全局、instances/impls/meta_installs 按 realm）、`stats`、`list_instances`（realm 0 = 全部；short buffer→`E_ARENA_FULL` 且 `*out_count` 为总数）。
- **并发/内存**：全部 ops 在实例互斥锁内；状态/表用 heap calloc（有界，按配置上限截断到公共上限）；字符串复制入槽；输出记录指针指向槽存储（服务生命周期内有效）；失败不改状态（除计数）；配置重复失败关闭。

### 2.2 装配服务（九阶段）

| 阶段 | 实际动作 | 输入/输出可观察 |
|---|---|---|
| 1 READ_CONFIG | `begin` 时完成校验+合并（四段顺序、段内重复键、scope/length/carrier、后段整格覆盖、按 key 排序）；stage 1 记录 `input_version=config_version`、`items_expected=raw`、`items_executed=merged` | `merge_config` 可观察逐键 winning_segment/carrier/key_location/version；坏配置在 `begin` 返回 `E_OUT_OF_SCOPE/assembly.config` |
| 2 ROUTE_SKELETON | 确认/建立域：域不存在则 `register_domain INITIAL_ROOT`（system_cell/controller=parent，gen=1）；域存在但控制器缺失则 `install_meta INITIAL_ROOT` | 域表可查；未绑定协议系统→`E_NOT_READY/assembly.binding` |
| 3 LOAD_GROUP_PROTOCOLS | 按 (id,version) 注册定义（幂等/冲突）；检查组引用定义存在（缺失→`assembly.relation`）；注册组（幂等；记录本 attempt 新建组）；为每个定义在 parent 下建 RESTRICTED 的 `PROTOCOL_INSTANCE` 子 Cell 并 `create_instance`（CONSTRUCTED） | 协议系统 `get_definition/get_group/get_instance` 可见；定义只增不删 |
| 4 LOAD_PLUGIN_DECLS | 校验实现 cell 存活/同 realm/roles 包含；type pin 结构；impl ref 的定义存在、id/version 匹配、capability 定义已声明 | 不写外部状态；失败→`assembly.scope/request/relation` |
| 5 REGISTER_IMPLS | 对每个实现构造治理记录并 `register_implementation`；记录本 attempt 新建声明（幂等已有不计） | `get_implementation` 可见；回滚撤销本 attempt 新建声明 |
| 6 ACTIVATE_COMPONENTS | 仅允许 `INTERNAL_ONLY` 且无保留位；cell 存活同 realm、RESTRICTED；READY→RUNNING（记录本 attempt 激活）；RUNNING 接受；其他状态→`assembly.relation` | prov cell 进入 RUNNING；回滚 RUNNING→DRAINING→DRAINED（失败 residual） |
| 7 LOAD_GROUP_CONFIG | 校验每个 group_binding 的组存在（缺失→relation）；按 `group.<id>.`/`run_group.<id>.` 前缀解析合并配置（空组按 item 计数显式记录） | 阶段记录 `input_version=config_version`、计数 |
| 8 INSTALL_ADMISSION | 对每个 admission：cell 存活同 realm、RESTRICTED、mode=RESTRICTED；type_pin 结构（非零时）；service_gen/binding_gen/task_gen 非零；保存旧 gate 版本与旧 allow 绑定（若存在）；`constraint.compile+install`；写 gate 版本元组（view_epoch/constraint_version 取自 binding；service/binding/task 取自 admission；type_version 取 pin；auth/disposal 取 admission）；任何失败→回滚已装项并失败关闭 | `constraint.get_binding(cell)` 与 `gate_get_versions(cell)` 一致；旧绑定保存用于回滚恢复 |
| 9 ENABLE_ENTRIES | **先整阶段预检**：重复 content_hash 拒绝；provider 存活且 RUNNING、同 realm；provider 在 stage 8 有已装 admission；定义存在且版本一致；本 attempt 对应实例存在且 CONSTRUCTED；实现声明覆盖该 content_hash/版本；slot_id!=0 时要求 slots 实例（同键查询）且槽位存在、同 realm、EMPTY/UNBOUND、protocol_id 匹配。预检全过后逐项 `publish_instance`（+ `slots.bind`）；任一步失败：撤销已发布实例/已绑定槽位，整阶段失败 | 成功后 `get_instance=PUBLISHED`；slot `get_binding=BOUND`（provider/binding_gen/协议身份来自定义）；失败无新 PUBLISHED/无新绑定 |

- **回滚/残留**：失败或显式 `abort` 按 9→1 逆序：unbind 新槽位→withdraw 新发布实例→uninstall 新 allow 视图并**重新安装旧视图 + 恢复旧 gate 元组**（新 view_epoch，保持旧 constraint_version）→drain 新激活组件→撤销新实现声明→移除本 attempt 新建组；定义**永不删除**；CONSTRUCTED 实例保持惰性（不可解析）。任一撤销失败计入 residual（`ISOLATED`，`cleanup_ref=assembly_id`）；无 residual 为 `ABORTED`。COMPLETED/ABORTED/ISOLATED 不可续跑；COMPLETED 后 `abort`/`advance`→`E_NOT_READY/assembly.phase`；失败后 `abort`→`E_NOT_READY`。
- **规范化**：`begin` 按稳定身份排序（定义 id+version；组 id+version；实现/组件/准入按 cell；组绑定 id+version；入口 content_hash+slot）并拒绝重复；合法输入的到达顺序不影响候选集、阶段计数、内容地址、发布/绑定结果（`m3_assembly_test` 变体 0/1 对照）。
- **治理合成**：`lv_assembly_request` 冻结字段不含治理记录；装配以父 Cell 为 actor、从域表取当前 controller/control_gen、用 gate 分配 op（每次变更 fresh op）、`auth_version=1`、RESTRICTED 合成 `lv_protocol_governance`，作为元/装载内核材料的已过门操作证据（见 §7 缺口 2）。无 gate/无绑定即失败关闭。

### 2.3 宿主实例绑定（lead 裁定落地）

- `lvmps_host_service_register/unregister/lookup`：条目键 `(kind, boot_generation, cells, gate, arena)`；lookup 先按 `(boot_generation,cells,gate)` 收集匹配，恰 1 个即返回；多于 1 个时要求 arena 精确消歧且恰 1 个，否则 NULL（歧义失败关闭）；无单值默认。
- 协议系统 `configure` 成功后登记（kind=PROTOCOL_SYSTEM），`destroy` 注销；`lvmps_protocol_system_ops_for(arena,cells,gate)` 供装配/测试使用。
- constraint 在 `lvmps_constraint_service_create` 成功时登记（kind=CONSTRAINT，键取 env->arena/cells/gate），`destroy` 注销；`lvmps_constraint_ops_for()` 返回唯一匹配。**不改变** M1 创建/销毁/钩子行为；m4-modes 已在其上追加 unrestricted 豁免（未覆盖本 getter）。
- slots：装配弱引用 `lvmps_slots_ops_for(arena,cells,gate)`（m3-slots 提供，按 configure 时的 arena/cells/gate 精确匹配）；符号缺失或 0/多匹配→stage 9 失败关闭。
- 多 fixture 隔离：不同 CellCore/gate 指针 → 不同键；同一 cells/gate 上多个协议系统时可用 arena 消歧，否则失败关闭。

### 2.4 单元服务与 meta_loader 扩展（摘要）

- **单元服务**：见 `v111-m3-protocol-unit-subreport.md`。要点：heap 状态 + 每实例锁；规范哈希（`LVMPS-UN` 编码）、不可变键、ROOT/ATOMIC/AUX 与面规则、两类直接边、层号 `1+max(target)`（上限 64，>64 `E_DEPTH_EXCEEDED/unit.depth`）、环先于层号（`unit.cycle`）、可达集散列与 `expected_reachable_hash`、分析报告恒置三个 limitation flags；A.4 例（H 加 REFERENCES→P：H 层 1 仍 atomic、F 层 2；移除后恢复）已实测。26 个测试可执行文件：327 checks + 22 负例 + 2 对抗。
- **meta_loader 扩展**：见 `v111-m3-protocol-ext-subreport.md`。`get_hook_ops`（AUTH/DISPOSAL/CHECKER，检索时重校验，pin 保护）、`unload_checked`（guard PLUGIN hold → `E_DRAINING/retire.refs` 且保持 ACTIVE；否则走 M1 卸载与重试语义）、`resolve_symbol`（仅 ACTIVE，`dlsym` 锁外 + pin，缺符号 `E_OUT_OF_SCOPE/MISSING_COVERAGE`）；`state==NULL` 时非 NULL fail-closed 表。真实 `kplug.lifecycle.so` guard 集成通过（27 checks）；未改 M1 `load_user/get_target/get_checker_ops` 语义；ASan 与 M1 回归由子代理记录在子报告。

## 3 关键实现裁定（冻结头未明示处）

| # | 事项 | 本实现裁定 | 备注 |
|---:|---|---|---|
| 1 | 配置错误时机 | `begin` 校验并合并配置（含段内重复键/scope 冲突/长度/段顺序），坏配置在 `begin` 返回 `E_OUT_OF_SCOPE/assembly.config`；stage 1 只记录冻结版本与计数 | 头注释把“读取配置冻结版本/合并”列在 stage 1；冻结请求的校验放在 `begin` 更早失败关闭，attempt 不创建。若独立验证要求 `begin` 成功、stage 1 失败，见 §7 待裁定 1 |
| 2 | 治理记录 | 装配合成 gov（actor=parent，op=gate fresh，auth_version=1，mode=RESTRICTED）；每次实际变更取 fresh op | 冻结请求无治理字段；见 §7 缺口 2 |
| 3 | 协议系统无定义时的错误 | 注册实现/创建实例引用未注册定义→`E_NOT_READY/protocol.phase`；查询未知定义/实例→`E_OUT_OF_SCOPE/protocol.unknown` | 与头错误映射一致 |
| 4 | 重复域注册 | 同 realm 二次 `register_domain`→`E_TYPE_MISMATCH/protocol.duplicate` | 域不可重复；后续控制器变更走 `install_meta` |
| 5 | 延迟初始化域 | `register_domain` 允许 controller/control_gen 同时为 0（留待 `install_meta INITIAL_ROOT`）；仅其一为 0→`E_INTERNAL/protocol.args` | 让 INITIAL_ROOT 路径可达；正常路径仍可直接设初始控制器 |
| 6 | INITIAL_ROOT 的 gov | 域无控制器时允许 `gov.control_gen=0` 且 controller 为零；actor 仍须有效、op/auth_version/mode 有效 | 与 REPLACE 的旧代校验区分 |
| 7 | `install_meta` A0–A3 | 只拒绝未知位与 `checks_failed!=0`；不要求 REPLACE 的 `checks_passed` 覆盖全部 A0–A3（M3 记录，M6c 执行/证据） | 与契约裁定 9 一致 |
| 8 | `remove_group` attestation | 仅当存在 PUBLISHED 实例匹配该组任一协议要求时强制；否则 att 可空（若传入则校验） | “when relations may exist”；移除从不销毁实例 |
| 9 | 实例 `handover_class=UNKNOWN` | 允许注册（用于 compare 的 UNDECIDABLE）；实例/实现声明须等于定义类 | 兼容“UNKNOWN 任一→UNDECIDABLE” |
| 10 | 协议实例 Cell 角色/模式 | 必须同 realm、存活、`ROLE_PROTOCOL_INSTANCE`、RESTRICTED；无角色→`protocol.scope`；未知/死亡→`protocol.candidate` | 角色仅为观察位，不授予权限；unrestricted 需 M4 显式授予，M3 拒绝 |
| 11 | 协议系统多 realm | 域表可存多 realm；但 CellCore 以单一 realm 配置，实例/实现/候选只能落在配置的 cells 所属 realm | 测试用单 realm + 第二 CellCore 验证延迟域；多 realm 共享一个协议系统不是本实现承诺 |
| 12 | 装配 stage 5 幂等 | 已有同声明实现不撤销（不算本 attempt 新建）；异声明冲突失败；回滚仅撤销本 attempt 新建 | 保留旧服务关系 |
| 13 | stage 9 同 content_hash 多入口 | 拒绝（`E_TYPE_MISMATCH/assembly.request`）：每定义恰一个 stage-3 实例，避免重复发布/半可见 | 若需一实例多槽位，另立契约 |
| 14 | 旧 allow 视图恢复 | 回滚 stage 8 时若已有旧绑定：uninstall 后按旧 `view_id/view_version` 重新 install（获得新 view_epoch），并把旧 gate 元组的 view_epoch/constraint_version 更新为新绑定的值，其余旧字段保留 | 单靠 uninstall 会丢失旧服务关系；见 `m3_assembly_test` “rollback restores prior allow-view binding” |
| 15 | 残留判定 | 仅“撤销动作本身失败”计 residual；CONSTRUCTED 惰性实例、已注册定义不算残留；旧绑定恢复失败计 residual | 失败 attempt 无新 PUBLISHED/新绑定，旧服务保留 |
| 16 | stage 8 预处理/顺序 | 按 cell 升序处理准入；任一失败回滚本阶段已装项并失败关闭；`service/binding/task_gen` 为 0 视为参数错误 | gate 要求四代非零 |
| 17 | 装配 `get_stage` | 未到达阶段返回 `E_NOT_READY/assembly.phase` 且填 PENDING 记录；失败阶段亦记录 FAILED | 观察用 |
| 18 | 空 body 请求 | 七类请求数组计数全为 0 → `begin` 返回 `E_TYPE_MISMATCH / TYPE_MISMATCH / assembly.request`（不创建 attempt） | 依 assembly.h 错误表“empty body”；verifier P03 发现原实现接受空 body，已修并加测试 |

## 4 MPS 覆盖（实现方视角；非独立验证结论）

| MPS | 本实现覆盖 | 未覆盖/边界（不宣称通过） |
|---|---|---|
| MPS-01 | 非本 lane 主责；协议/装配提供类型化声明与实例、四段配置来源 | 动态 vs 固化模板运行对照属 M5/M6c/独立验证 |
| MPS-04 | 九阶段顺序；stage 3 定义/组/实例先于 stage 4/5 实现；缺定义→`relation`；四段配置逐键来源；输入排列不变；重复/冲突拒绝；失败逆序撤回；旧实例/槽位/allow 绑定保留；定义只增；无半发布；`m3_assembly_test` 正/负/对照 | 崩溃切面/持久残留/存储写失败属 M6b；四段来源落盘格式未定；`begin` 校验 config 的口径见 §7 |
| MPS-10 | 非本 lane 主责；协议实例 WITHDRAWN/RETIRED、组移除不销毁实例、旧绑定保留 | 依赖视图/epoch 属 M5；旧代清理属 M3.B/M5 |
| MPS-11 | 非本 lane 主责；协议实例发布/撤回、槽位绑定由 M3.B/M6a 提供 | 交接/lease/TRIAL_ONLY 强制不在本实现；仅 stage 9 调 `slots.bind` |
| MPS-21 | 单元服务完整契约（task-46）：原子/流程/根/面/边/层号/环/可达集/深度上限/旧版本；A.4 例、负例、对抗（并发/变异保留） | 结构层不证明行为（根不内联领域、面孔不复制选择、层号不作优先级）；内部递归不检查；行为探针由独立验证/对抗承担 |
| MPS-25 | 定义不可变内容寻址；实例按 realm 隔离；成员同域/冲突校验；同一定义可多域实例化（不同 CellCore）；替换走新实例/撤回/退休；旧实例/定义保留 | 跨域实例/槽位替换的端到端（含稳定代理）依赖 M3.B/M5；定义原地修改被拒 |
| MPS-26 | 三条件分离：定义注册、实例发布、提供者声明/分类、运行授权由 gate 另行判定；模块组只评估/分类，不持有/销毁实例；组退出不销毁实例；跨域不可见协议不参与本域实例 | 真实 gate 调用三缺口对照（def-no-instance/instance-no-provider/provider-no-auth）由独立验证组合 gate+auth 验证；协议系统不授予权限 |
| MPS-27 | 治理控制代/控制器；旧控制器命令拒绝；候选不得 actor==candidate 自批/自发布；`rules_control_gen` 必须为当前代；A0–A3 位记录；审计记录；替换后旧代命令拒绝、新代有效；组/实例/定义操作均需治理 | A0–A3 真实运行与旧规则/旧内核授权验证属 M6c；真实元协议插件（`lvmps_meta_protocol_v1` 装载/治理调用）端到端由 M3/M6c/M4 集成；本实现提供治理边界而非插件执行器 |
| MPS-30 | `kplug.protocol_system`/`kplug.meta_loader`（含 unit/assembly/ext 扩展）为 C 插件；不新增固定点；ops 经插件/加载器解析；新增服务由 host 库实现、包装导出 | 清单=实际装载、内核更新替换路径属 M6c/独立验证；本 lane 未改初始材料 7 项清单 |
| MPS-45 | meta ext 的 `get_hook_ops/unload_checked/resolve_symbol`；unload_checked 拒受引用插件；真实 guard 集成；meta_loader 不改 M1 生命周期 | type/checker tombstone、retire guard、type retire 属 m3-lifecycle；卸载与 type 绑定关系见 ext 子报告“待裁定 1”；跨插件引用完整闭环由 M4/M6a 持 hold 落实 |
| MPS-47 | 协议 `compare_definitions`（手写兼容矩阵：接口/能力/语义/交接类/UNKNOWN/reclassify）可供交接使用；协议实例身份/内容版本 pin | 交接引擎的 revalidate/类型/授权/配额兼容属 M3.B/M4/M6a；本 lane 未实现 handover；不宣称 MPS-47 通过 |

## 5 测试与证据

### 5.1 实现方测试（ad hoc 编译，WSL Ubuntu GCC 11.4.0，与 Makefile 相同严格 flags）

| 测试 | 命令要点（均 `-Iinclude -Isrc/v111 -Itests/v111 -pthread`） | 结果 |
|---|---|---|
| `m3_protocol_system_test` | 链接 `abi/contract.c fp/{arena,clock,handle}.c kernel/cell/{cell_core,fault_log}.c kernel/protocol/{protocol_system,service_registry}.c` | **checks=76 failed=0**（exit 0） |
| `m3_assembly_test`（含 empty-body 检查） | 另加 `kernel/cell/gate.c kernel/constraint/constraint_service.c kernel/slots/slots_service.c kernel/assembly/assembly_service.c` | **checks=63 failed=0**（exit 0） |
| 协议负例 4 个 | `neg_m3_protocol_{duplicate_definition,self_publish,control_stale,relation_attest}` | 4/4：exit 11/12/13/14，reason=E_TYPE_MISMATCH/E_OUT_OF_SCOPE/E_OUT_OF_SCOPE/E_NOT_READY，side_effect=0 |
| 装配负例 3 个 | `neg_m3_assembly_{bad_config,missing_admission,conflict_definition}` | 3/3：exit 31/32/33，reason=E_OUT_OF_SCOPE/E_NOT_READY/E_TYPE_MISMATCH，side_effect=0 |
| 协议对抗 | `adv_m3_protocol_registry_race`（调用方缓冲变异后登记内容不变；6 线程抢注同键恰 1 胜者、无撕裂记录） | PASS |
| 装配对抗 | `adv_m3_assembly_concurrent_begin`（2 线程完整九阶段；均 COMPLETED；各发布 1 实例=2；定义/组/实现幂等=1；最终绑定与 gate 元组一致） | PASS |
| 单元服务（task-46） | 26 个可执行文件（`m3_unit_service_test` 200 checks、`m3_unit_analysis_test` 83、`adv_m3_unit_concurrent` 17、`adv_m3_unit_mutation_retention` 27、22 负例） | 全部通过（详见 unit 子报告） |
| meta ext（task-47） | `m3_protocol_ext_test` 267 checks、`m3_protocol_ext_real_guard_test` 27 checks、7 负例；ASan 267 checks；M1 回归 `m1_loop_meta_loader_test` 141 checks、`neg_m1_loop_unload_inflight` | 通过（详见 ext 子报告；官方入口因锁争用未跑由父代理补跑） |

### 5.2 官方构建/测试入口

待 `make BUILD=<dir> v111-build` 与 `make BUILD=<dir> v111-test` 取得构建锁后运行，结果补记于 §6（本报告写就时构建锁被其他 lane 的 `_v111_test` 长时间持有，见 §6）。

### 5.3 关键断言（节选）

- 规范哈希：`echo` worked example → `interface_hash=0xf8981fd328e72666`、`content_hash=0xcb94d434eaa05c25`；同键异内容→`E_TYPE_MISMATCH/VERSION_MISMATCH/protocol.duplicate`，旧记录字节不变。
- 兼容矩阵：相同→SAME/LEGAL；仅加可选能力→CAPABILITY_ADDED/LEGAL；提供方多必需方法→REQUIREMENT LEGAL+PROVIDER_SUPERSET+reclassify=1，HANDOVER PROBLEM/SURFACE；语义文本改变→UNDECIDABLE/SEMANTICS_CHANGED；SERIALIZABLE→REINIT_ONLY/STATELESS→PROBLEM/HANDOVER；UNKNOWN→UNDECIDABLE。
- 实例：非 PROTOCOL_INSTANCE Cell 拒绝；CONSTRUCTED→PUBLISHED→WITHDRAWN→RETIRED；无 attestation 的 withdraw/retire 拒绝且状态不变；retire 前须 withdraw；终态不可再退休；旧控制代发布拒绝（`protocol.control_stale`）。
- 组：capability 缺失→NOT_MEMBER；无声明→NOT_MEMBER；未知定义材料→UNDECIDABLE；冲突声明→CONFLICT；`classify` 截断返回 `E_ARENA_FULL` 且 total 正确；移除组在发布关系下需 attestation，且实例保持 PUBLISHED。
- 元治理：REPLACE 成功后新代=2、旧控制器命令被拒、新控制器命令有效；自批→`protocol.self_publish`；rules 不符/failed checks→`protocol.validate`；INITIAL_ROOT 仅无控制器域可装。
- 装配：九阶段均 EXECUTED；stage 2 建立域 gen=1；stage 3 定义/组/实例 CONSTRUCTED 可见且实例 Cell 带 PROTOCOL_INSTANCE；stage 5 实现声明可读；stage 6 组件 RUNNING；stage 8 视图绑定与 gate 元组一致；stage 9 两实例 PUBLISHED、槽位 BOUND（provider/binding_gen=1/内容哈希/版本匹配）；失败事件无新 PUBLISHED、旧绑定保留、admission 回滚后旧视图仍有效；缺协议系统绑定→`assembly.binding`；配置重复/scope 冲突→`assembly.config`；定义冲突→`E_TYPE_MISMATCH/protocol.duplicate`；COMPLETED 后 advance/abort 拒绝。

## 6 官方入口结果与构建锁

- 环境：WSL Ubuntu（`Linux ... 6.18.33.2-microsoft-standard-WSL2`），GCC 11.4.0，Python 3.10（`python3-config` 可用）。
- **官方入口占位**：本 lane 于 02:12–02:28 多次尝试 `make BUILD=/var/tmp/lv-mps-m3p v111-build`（含后台作业等待 180s 锁超时两次），构建锁持续被其他 lane 的 `make ... _v111_test` 占用且每轮持锁约 3–4 分钟以上（观察到的 pid：20318、29039、30618；锁记录见 `scripts/build-lock.sh status`），故**官方 v111-build/v111-test 未完成**；已于 02:28 再次提交后台作业（build 后 test），最终结果由 lead/构建 owner 复跑或本报告收口后的回信补记。未使用任何绕过锁的内部目标。
- **首轮官方全量结果（02:35–02:43，02:35 的 lib 含 merge 修复、不含 02:45 的 empty-body 修复）**：`make BUILD=/var/tmp/lv-mps-m3p v111-build` **RC=0**（liblvmps_v111.a 7.87MB，assembly_service.o 02:35）；`make BUILD=/var/tmp/lv-mps-m3p v111-test`：**unit 73/73 PASS、negative 153/153 PASS、adversarial 43/47**（269 passed / 4 failed）；4 个失败全部是 `adv_m4_auth_{concurrent_revoke,forged_versions,provider_failclosed,binding_tamper}` **binary missing**（m4-auth 测试文件在 make 求值 wildcard 之后才落盘，非测试失败；重跑 make 即可编出），**本 lane 所有 protocol/assembly/unit/ext/slots/lifecycle/handover 测试均 PASS，无 M3 失败**。M3 相关通过行：`m3_protocol_system_test`、`m3_assembly_test`（首轮 63 checks 版；修复后 ad hoc 64/0）、`m3_protocol_ext_test`、`m3_protocol_ext_real_guard_test`、`m3_unit_*`、`adv_m3_protocol_registry_race`、`adv_m3_assembly_concurrent_begin`、`adv_m3_unit_*`、`neg_m3_protocol_*`（含新增 4 个）、`neg_m3_assembly_*`、`neg_m3_protocol_ext_*`、`neg_m3_unit_*`。
- **修复后复跑状态**：empty-body 修复（02:45）后再次启动 `v111-build` + `v111-test` 全量重跑，但构建锁持续被其他 lane 的 `_legacy_test`/`_v111_lib`/`_v111_test` 反复占用，后台作业等待/被 Hangup，未取得修复后的完整官方全量结果（日志 `/var/tmp/m3p/v111-build.log`、`/var/tmp/m3p/v111-test.log` 仅显示锁等待）。修复后已做 ad hoc 验证：`m3_assembly_test` 64/0（含 empty-body）、ASan 63/0（merge_buf，empty-body 前）、3 装配负例 + 对抗 PASS。**最终官方全量由 lead/构建 owner 复跑为准**。
- 已做：本 lane 全部源（protocol_system/service_registry/assembly/unit/meta_loader/两包装/constraint）以 Makefile 同等严格 flags 单独编译通过；`kplug_meta_loader.c`（162 行，含 unit/assembly/ext 导出）与 `kplug_protocol_system.c` 编译通过；`make check-ascii` RC=0（123 files）。
- 旁证（m3-slots 02:0x 全量 run，快照略早于本 lane 最后落盘）：`m3_protocol_system_test` 76/0、`m3_assembly_test` 64/0、`m3_protocol_ext_test` 267/0、`m3_protocol_ext_real_guard_test` 27/0、`m3_unit_analysis_test` 83、`m3_unit_service_test` rc=0；`neg_m3_protocol_ext_*` 与全部 `neg_m3_unit_*` 精确拒绝 PASS。该快照中 4 个 `neg_m3_protocol_*` 因 make 启动时 wildcard 已求值而报 binary missing（源文件在构建开始后落盘），非测试失败；本 lane 已单独编译运行 4 个负例均通过（exit 11/12/13/14）。
- 跨 lane 依赖已由各子任务实测：ext 的 `m3_protocol_ext_real_guard_test` 真实加载 `kplug_lifecycle.so`；unit 的 4 个测试与 4 个负例由父代理在本机 ad hoc 复跑通过（service=200、analysis=83、adv=17+27；root_missing/cycle/depth/private_face_ref 均精确拒绝）——因 m3-unit-impl 已不可继续，task-46 由 lead 收口（其子报告与测试均已落盘且父代理复核）。

## 6.1 独立验证发现的缺陷与修复（m3-verifier P03）

- **缺陷**：`merge_config` 返回的 `lv_config_provenance` 字符串指针原先指向本函数内 `calloc` 的临时合并数组，返回前已 `free` → 调用方读取即 use-after-free（verifier P03 读取 `prov[i].key` 时 SIGSEGV）。
- **修复**（2026-12-19，02:3x）：`asm_state` 新增服务自有 `merge_buf`；`merge_config` 成功后把合并结果持久化到 `merge_buf`（释放上一次结果），provenance 指针指向该持久存储，直到下一次 `merge_config` 或 `destroy`；`destroy` 释放。其他返回路径（`begin/get/get_stage` 的 info/stage 记录）无服务外指针（diag detail 为静态 token；协议/装配输出记录指针指向各自服务自有存储），已核对。
- **验证**：修复后 `m3_assembly_test` 以 `-fsanitize=address` 编译运行 **checks=63 failed=0**（empty-body 检查加入前）（无 UAF）；常规编译重跑 63/0 + 3 负例 + 对抗仍通过。以 verifier P03 复测为准。
- **P03 另一项（空 body）**：`begin` 原接受全空请求；按 `assembly.h` 错误表改为拒绝：七类计数全 0 → `E_TYPE_MISMATCH / TYPE_MISMATCH / assembly.request`，不创建 attempt；`m3_assembly_test` 增 `begin rejects empty body` 检查（64 checks/0）。
- 同时转达 verifier：其 `m3_p08_unit.c` 的 `m3v.bad.auxdom` 构造把 AUX 绑到 face 2（CONTROL，合法）且同时有 ORCHESTRATES 边、无 ROOT/ATOMIC，按 `unit.h` 首违规应为 `unit.root_missing` 而非 `unit.entry`（m3-unit-impl 已把 AUX 的 CONTROL/PUBLIC 校验提前；改用 face 1 DOMAIN 可触发 `unit.entry`）。

## 7 契约缺口、风险与待裁定

1. **配置错误在 `begin` 还是 stage 1**：本实现在 `begin` 校验+合并配置（坏配置→`E_OUT_OF_SCOPE/assembly.config`，不创建 attempt）。若独立验证期望 `begin` 成功、advance stage 1 失败，需要 L0 明确；可改为 begin 仅冻结原始配置、stage 1 校验合并（需增加原始段存储）。
2. **装配治理合成**：`lv_assembly_request` 无 gov/actor/auth_version；本实现以 parent 为 actor、域当前 controller/control_gen、gate op、`auth_version=1` 合成。这使协议系统治理检查可运行，但 `auth_version=1` 并非真实授权令牌；若 M4 要求装配携真实授权版本/证据，需 L0 追加请求字段或 host 注入接口（不改公共头不得解）。
3. **类型/授权/处置深层核验**：stage 8 可真实 compile/install allow view 并写 gate 元组；但冻结 ABI 无 type_system/auth/disposal 绑定查询入口，故：type_pin 仅做结构/字段校验并写入 tuple，不宣称“已核验类型注册”；auth_version!=0 仅写入 tuple，实际缺失由 gate 运行期拒绝；disposal_version 同理；未查 gate 是否已有 disposal hook/类型检查视图。独立验证若需“真实核验”，需 M2/M4 提供同键查询或装配配置注入接口（L0）。
4. **TRIAL_ONLY**：slot binding flags 仅暴露（m3-slots）；M3 不强制“fence 后 commit 前仅试运行”，由 M6a/调用方按契约裁定落实。
5. **协议系统多 realm**：单 CellCore 单 realm；跨 realm 域/实例需各自 CellCore/协议系统实例（测试验证了第二 CellCore 的延迟域 INITIAL_ROOT）。如期望一个协议系统跨多个 CellCore，需契约补充。
6. **A0–A3**：`install_meta` 仅记录 `checks_passed` 并拒绝未知位/`checks_failed!=0`/rules 非当前代/自批；不运行也不证明 A0–A3（M6c）。
7. **单元服务裁定**：见 unit 子报告 §3（键全局唯一、realm 0=全部、环/深度/计数口径、`faults` 不发事实等 17 项）；若独立验证口径不同需 L0 澄清。本报告不重复。
8. **meta ext**：checker 仍绑定 type 时 `unload_checked` 不直接返 `retire.type_binding`（由 `retire_checker` 负责；ext 无 type 入口）；unload_checked 为 query→unload check-then-act，编排方须在解绑/排空后不再发新引用（ext 子报告 §4）。`tests/v111/independent/m3/probes/m3_services.c` 的 `resolve_sym` 需调用零参 ops 函数（已转告 m3-verifier）。
9. **`kplug.meta_loader` 扩展兼容**：新增 unit/assembly/ext 三个可选导出不改变 M1 `lvmps_meta_loader_ops_v1` 语义；fini 顺序为 meta 先 fini、成功后才销毁装配/单元（meta fini 因用户插件 busy 失败时三者均保留，可重试）。M1 多状态直接调用 host `lvmps_meta_loader_service_init` 不经包装，不受影响。
10. **构建/官方入口**：见 §6；冻结前需由 lead/构建 owner 复跑 `v111-build/v111-test/v111-harness` 并把本 lane 测试纳入正式结果。
11. **未实现（显式）**：真实元协议/协议实现用户插件的装载与治理调用执行器（本 lane 提供协议系统/装配/元治理边界与 `plugin/protocol.h`/`plugin/meta.h` ABI；M3 的插件 ABI 执行/交接状态钩子接线属 M3.B/M6c 集成）；协议实例与槽位/交接的端到端（M3.B 已提供 slots）；MPS-04 崩溃/持久切面（M6b）；行为层 MPS-21 探针（独立验证）。

## 8 协调记录

- **lead**：2026-12-19 裁定：导出归属（kplug.meta_loader 导出 ext+unit+assembly；kplug.protocol_system 仅 protocol_system ops；slots/handover、lifecycle/retire、type retire 归各自 lane）；装配不得用单一可变全局默认（采用按 boot_generation/arena/cells/gate 键控宿主表；缺绑定 fail closed）；批准 constraint per-instance getter 追加（约 15 行）并协调 m4-modes 顺序。本实现按裁定落地。
- **m3-slots**：提供 `lvmps_slots_ops_for(arena,cells,gate)`（按 configure 时 arena/cells/gate 精确匹配，0/多匹配返回 NULL）与 `kplug.slots_handover`（id hash `0xabb7924f91a856bd`）；assembly 弱引用该函数，缺符号/缺匹配→stage 9 `E_NOT_READY/assembly.binding`。
- **m3-lifecycle**：确认不改本 lane 文件；ext ops 由本 lane 实现；type retire 与 retire guard 由其实现；`kplug_meta_loader.c` 仅本 lane 编辑（ext 合并后 162 行）。
- **m3-ext-impl**：完成 ext ops 与测试；已合并 `kplug_meta_loader.c`（保留 unit/assembly 导出）；子报告 `v111-m3-protocol-ext-subreport.md`。
- **m3-unit-impl**：完成单元服务与测试；子报告 `v111-m3-protocol-unit-subreport.md`；共享任务 task-46。
- **m4-modes**：在 `constraint_service.c` 追加 CHECK hook unrestricted actor 豁免（保留本 lane getter/注册逻辑）；已确认后续不再改。
- **m0-contract**：构建锁/入口；已告知本 lane WIP 时间点与最终可编译状态（见 §6）。
- **m3-verifier**：已对齐导出/绑定/阶段口径、错误 detail 与 ops 符号为函数；本报告 §3/§7 的裁定项供其黑盒探针对照。

## 9 未完成/未覆盖与风险（显式）

1. 官方 `v111-test` 全量结果未在本报告写就时取得（锁争用）；独立验证未由本 lane 执行，任何 MPS/G 门未宣称通过。
2. 装配 stage 8 的 type/auth/disposal 真实绑定核验缺失（ABI/接线缺口，见 §7-3）；stage 9 的 slots 绑定依赖 m3-slots 已落盘实现与同键 configure；若 verifier 未 configure 同一 slots 实例，slot 入口将失败关闭。
3. 装配 `auth_version=1` 为合成值；真实 M4 授权接入后需重新对齐（可能需 L0 请求字段）。
4. 回滚 stage 8 的旧视图恢复会推进 view_epoch（不是原值）；若外部以旧 view_epoch 观察原绑定，会看到 epoch 变化（gate 元组同步更新，constraint_version 不变）。这是 constraint install 语义（每次 install 新 epoch）所致；旧服务关系功能保留但 epoch 前进。
5. 失败 attempt 的 CONSTRUCTED 实例/已注册定义保留（惰性/只增），多次失败/重试会累积惰性实例/定义，直至容量上限；未提供清理/GC（契约未定义删除；M6b 恢复/维护可处理）。
6. 协议系统比较对“仅元数据（major/minor/version 文本）不同而接口/语义/能力/交接类相同”返回 LEGAL/SAME（内容哈希仍不同）；若独立验证要求此类必须 UNDECIDABLE/PROBLEM，需 L0 明确。
7. 单元服务的未决口径见 unit 子报告；其测试为 ad hoc 运行，官方入口待复跑。
8. meta ext 的 check-then-act 与 O7 checker/type_binding 归口见 §7-8；TSan 未跑；M1 `get_checker_ops` 未加 pin（保留 M1 行为）。
9. 并发：协议/装配/单元均为实例锁串行化；未做锁粒度/热路径性能评估；装配持锁调用兄弟服务（无回调回装配，未见死锁路径），但长阶段会阻塞同实例其他装配调用。
10. 非受限模式：协议系统创建实例/实现接受 RESTRICTED Cell；unrestricted 实例被拒绝（M3 无 M4 模式授予）；m4-modes 的 constraint 豁免不影响本 lane 准入校验。
11. 未修改 `src/v111/kernel/protocol/README.md` 等占位 README（写区允许但非必需；最终由 lead 统一整理）。
12. 报告与代码均未提交；由 lead 复核/独立验证后统一提交。

## 10 复跑命令（ad hoc，当前已通过）

```sh
# WSL Ubuntu，仓库 /mnt/c/Users/xingg/Desktop/lv-MPS；GCC 11.4
FLAGS="-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -Isrc/v111 -Itests/v111"
PS_SRC="src/v111/abi/contract.c src/v111/fp/arena.c src/v111/fp/clock.c src/v111/fp/handle.c src/v111/kernel/cell/cell_core.c src/v111/kernel/cell/fault_log.c src/v111/kernel/protocol/protocol_system.c src/v111/kernel/protocol/service_registry.c"
ASM_SRC="$PS_SRC src/v111/kernel/cell/gate.c src/v111/kernel/constraint/constraint_service.c src/v111/kernel/slots/slots_service.c src/v111/kernel/assembly/assembly_service.c"
cc $FLAGS tests/v111/unit/m3_protocol_system_test.c $PS_SRC -o /var/tmp/m3p/ps_test && /var/tmp/m3p/ps_test
cc $FLAGS tests/v111/unit/m3_assembly_test.c $ASM_SRC -o /var/tmp/m3p/asm_test && /var/tmp/m3p/asm_test
for t in neg_m3_protocol_duplicate_definition neg_m3_protocol_self_publish neg_m3_protocol_control_stale neg_m3_protocol_relation_attest; do cc $FLAGS tests/v111/negative/$t.c $PS_SRC -o /var/tmp/m3p/$t && /var/tmp/m3p/$t; done
for t in neg_m3_assembly_bad_config neg_m3_assembly_missing_admission neg_m3_assembly_conflict_definition; do cc $FLAGS tests/v111/negative/$t.c $ASM_SRC -o /var/tmp/m3p/$t && /var/tmp/m3p/$t; done
cc $FLAGS tests/v111/adversarial/adv_m3_protocol_registry_race.c $PS_SRC -o /var/tmp/m3p/advp && /var/tmp/m3p/advp
cc $FLAGS tests/v111/adversarial/adv_m3_assembly_concurrent_begin.c $ASM_SRC -o /var/tmp/m3p/adva && /var/tmp/m3p/adva
```

官方入口（待锁空闲后执行并补记）：
```sh
make BUILD=/var/tmp/lv-mps-m3p v111-build
make BUILD=/var/tmp/lv-mps-m3p v111-test
```

## 11 附录：测试断言数汇总

- 协议系统：76 checks（规范哈希/定义不可变/幂等/冲突、兼容矩阵 9 例、实例全生命周期 + attestation + 列表、实现声明/幂等/冲突/撤销、模块组 ALL/ANY/UNDECIDABLE/CONFLICT/classify/remove_group、域/元治理（REPLACE/INITIAL_ROOT/旧代/自批/rules/checks）、selfcheck/stats/info）。
- 装配：64 checks（merge_config 5 键/覆盖/截断/重复/scope、begin 拒绝（bad config、重复身份）、九阶段全流程（domain/defs/groups/instances/impls/components/admission/entry/slot）、失败 stage 9（缺槽位）与 stage 3（定义冲突）、abort 中途、缺绑定（gate=NULL）、排列不变（2 独立 env 对照）、终态拒绝、旧绑定/视图恢复、final stats）。
- 协议负例：4 文件共约 20 断言；装配负例：3 文件共约 20 断言；协议对抗 6 线程；装配对抗 2 线程 ×9 阶段。
- 子任务：unit 327 checks + 22 负例；ext 294 checks + 7 负例（详见子报告）。
# M5 契约与公共头报告（依赖视图/服务解析/选择性撤销，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 任务 | task-53（M5.1 契约与公共头）；负责人 m5-contract |
| 日期 | 2026-12-19 |
| 状态 | **待 lead 审核冻结**（公共头未冻结；仅契约/公共头，不含实现、测试桩或验收证据） |
| 设计权威 | D13 v1.11 §4.5–4.6/§5.5/§8.4–8.6/§9.1–9.2/§10.3/§13/§20/附录 C；P-013；T5 v111-verification-plan.md MPS-03/09/10/36/37/38；T3 架构 §3.4/§9/§15/§18 |
| 关联边界 | **lead 终裁（2026-12-19，方案 B）**：M6a 的 kernel/effect.h 为效果数据唯一权威（lv_effect_domain/lv_contribution_record/lv_independence_evidence/lv_disposal_template/lv_disposal_record/影子/逆补偿/outbox/fault/disposal）；M5 不重定义这些类型，M5 拥有依赖边/解析绑定/视图/索引/刷新/服务解析/稳定代理/提供者代/身份敏感/撤销编排/撤销单位/四栏报告/独立性判定策略/共享写拒绝或隔离/跨域补偿/撤销结果与恢复；DAG 为 M5→M6a（revocation.h include effect.h；M6a 不 include M5）。 |
| 写区 | 仅 include/lvmps/kernel/{views,deps,revocation}.h、include/lvmps/plugin/dependencies.h 与本报告；未改 README/harness/Makefile/scripts/旧树/external/D13；未提交。 |
| 证据边界 | 本任务只做公共头与 ad hoc 头自测（WSL GCC 11.4，C17 自包含/组合编译、ASCII、结构体布局探针、user 面隔离）。**未实现任何服务、未写桩、未跑 v111 测试/独立验证，不关闭任何 MPS 或 G 门。** |

## 1. 交付物

| 文件 | 行数 | 作用 | 状态 |
|---|---|---|---|
| include/lvmps/kernel/views.h | 401 | 解析绑定 R、视图 V（desired/committed/retiring、epoch、状态、循环链）、发布/释放请求与结果、身份敏感/稳定代理/提供者代语义 | M5 新头，待冻结 |
| include/lvmps/kernel/deps.h | 624 | 依赖边 D、提供者发布、候选/实际引用索引、变化键与增量刷新、服务解析、视图/发布/释放/查询操作 lvmps_deps_ops_v1（kplug.deps） | M5 新头，待冻结 |
| include/lvmps/plugin/dependencies.h | 356 | 用户插件扩展 lvmps_dependencies_v1：依赖声明、服务暴露、跨域/界外补偿适配 ABI（lv_compensation_*） | M5 新头，待冻结 |
| include/lvmps/kernel/revocation.h | 834 | 撤销编排/撤销单位/策略（独立性、共享写、跨域仅补偿）/依赖排序与暂停/四栏报告/撤销恢复 lvmps_revocation_ops_v1（kplug.effects 可选扩展） | M5 新头，待冻结；include kernel/effect.h |

合计 4 个新公共头（41→45；具体登记由 lead/m0-contract 在 README、harness、contract_check 完成，本任务按约束未改那些文件）。未修改任何已冻结头；kernel/effect.h、fault.h 的所有权/内容属 M6a，M5 只包含/引用。

## 2. 设计依据与边界裁定

- **D13 §20/§9.1–9.2/§8.4–8.6/§5.5/§10.3**：R/V 记录、Cell 自有视图与 epoch、committed 冻结、retiring 只作清理引用、状态五类、稳定代理与身份敏感、两索引增量刷新、贡献与选择性撤销、四栏报告与未知不报完成。
- **P-013 D8/D9**：选择性撤销在独立性无法证明时默认拒绝或隔离/按序重建（不猜测独立）；共享写须隔离/重建/显式拒绝；跨域只补偿协调；撤销单位是完整责任范围；未知外发待定。
- **架构 §3.4**：kplug.deps、kplug.effects 为内核插件，不新增 kplug/固定点；撤销编排由 M5 契约承载（作为 kplug.effects 可选扩展符号导出，或由配置了 effect 服务的宿主组件导出，不新增插件类别）。
- **lead 终裁（方案 B）与 m6a-contract 协调记录**：原 task-53 描述中“贡献记录/效果域/处置模板/逆/补偿/独立性”归 M6a 的 kernel/effect.h；M5 revocation.h 直接 include effect.h，使用 lv_contribution_record/lv_effect_domain/lv_independence_evidence/lv_disposal_template/lv_disposal_record/lv_effect_ops 等，不重定义。M5 的 plugin/dependencies.h 仅定义用户面依赖声明/服务暴露/补偿适配（lv_dependency_*/lv_compensation_*），不 include kernel 头，不定义 lv_outbox_*（M6a 的 outbox 适配 ABI 在 plugin/disposal.h）。
- **职责切分原则**：依赖可用 ≠ 有权使用；deps 视图与 refresh 不替代授权/约束/类型/所有权检查；撤销的授权由配置的 authorize 钩子委托当前生效授权插件判定（非 M5 自判），M5 记录 auth_version/证据；处置模板/影子/逆执行/独立性证据存储与门/故障事实由 M6a/M0/M4 既有机制负责。

## 3. kernel/views.h 契约

### 3.1 记录与枚举

- lv_dep_provider_kind：NONE/DIRECT/BROKER（1/2 与 lv_provider_kind 同值；本地定义避免 views/deps 依赖 M3 slots 头）。
- lv_resolution_source：DIRECT/BROKER。
- lv_dep_state：UNSATISFIED、SATISFIED、OPTIONAL_ABSENT、CONFLICT、UNRESOLVABLE、CYCLE、RETIRING；lv_view_status：EMPTY/SATISFIED/UNSATISFIED/CONFLICT/UNRESOLVABLE/CYCLE。
- lv_resolution_binding（R）：resolution_id、edge_id、edge_gen、binding_gen、round、consumer、role、realm、service_key、protocol（lv_protocol_ref：id/version/content_hash/interface_hash）、必需/可选能力名、constraint_ref、source、provider_kind、provider/provider_gen、slot_id/slot_epoch、backend/backend_gen/backend_visible、state、last_error/last_reason、state_detail、evidence、resolved_at。
- lv_view_entry：kind（DESIRED/COMMITTED/RETIRING）、state、view_epoch + 内嵌 R。lv_view_info：cell、epoch、desired_round、committed_round、status、desired_status、declared_edges、committed/desired/retiring 计数、cycle_len/cycle_source、cycle_cells/cycle_edge_ids、published_at/desired_at。
- lv_view_publish_request/result、lv_deps_release_retiring（LV_DEPS_RELEASE_CLEANUP_VERIFIED）。

### 3.2 不变量

1. **Cell 自有**：每 Cell 独立视图/epoch/状态集合；任何操作不得写他 Cell 视图；父 committed 变化不静默替换子 committed；子按自己的准入点切换或退出。
2. **committed 冻结与混轮禁止**：活跃操作只读 committed；refresh 只写 desired；publish 是唯一原子切换（新 epoch），旧 committed 保持到切换完成；两次解析不混合（每条 R 带 round，publish 校验同一 round）。
3. **retiring 只作清理**：旧 committed 项在新 epoch 被替换时，有 provider 引用（provider/provider_gen 非零）者进入 retiring 并保留旧代；无引用的未解析项丢弃；retiring 不自动清理，release_retiring 必须 CLEANUP_VERIFIED 且匹配 binding_gen，重复释放 E_STALE_HANDLE；旧代引用存活至清理。
4. **状态区分**：空集不表示失败：EMPTY 仅当零声明边；有声明边但未 refresh 时 desired UNSATISFIED 且 desired_round=0/desired_count=0；未 publish 时 committed epoch=0 且无声明边为 EMPTY、有声明边为 UNSATISFIED。聚合优先级：CYCLE > CONFLICT > UNRESOLVABLE > UNSATISFIED > SATISFIED。
5. **身份敏感/代理**：DIRECT 的 provider 为直接提供者 Cell，provider_gen 为其代；BROKER 的 provider 为代理 Cell、provider_gen 为代理绑定代（代理内部换后端不改 provider_gen）。backend/backend_gen 仅代理暴露（backend_visible=1）时可见；身份敏感边必须 backend_visible=1 且每次后端更换产生新 resolution/binding_gen；非身份敏感边在协议/能力仍满足时保持同一 resolution_id/binding_gen（稳定代理隐藏后端），不强制消费者重装。
6. **迟到/旧代不可覆盖**：binding_gen 每边单调、provider_gen 每键替换单调、publish 为 epoch/round CAS；旧轮/旧代被拒绝而非覆盖。
7. **循环链**：cycle_len（1..16），cycle_cells[i] 经 cycle_edge_ids[i] 指向 cycle_cells[(i+1)%len]；超过上界时仍置 CYCLE、chain 截断。
8. **持久/恢复边界**：视图/声明/committed epoch 的持久恢复属 M6b 集成；deps 为内存权威；publish 在崩溃前保持旧 committed、崩溃后为旧或新整体，绝不混合（实现须保证；独立验证在 M5.V）。

## 4. kernel/deps.h 契约（kplug.deps）

### 4.1 记录与操作

- lv_dep_edge（D）：edge_id/edge_gen、flags（REQUIRED/IDENTITY_SENSITIVE/PIN_PROVIDER/PIN_BACKEND）、consumer、role、realm、service_key、protocol、required/optional capabilities、constraint_ref、required_provider/gen、required_backend/gen、active/withdrawn_*、op、evidence、时间。
- lv_dep_provider_publication：(realm, service_key) 当前逻辑绑定的发布：publication_id、protocol、provider_kind、provider/provider_gen、slot_id/slot_epoch、backend/backend_gen/backend_visible、capabilities、op/actor/evidence；lv_dep_provider_withdraw。
- lv_dep_change（PROTOCOL_DEFINITION/PROTOCOL_INSTANCE/PROVIDER/REALM_MAPPING/TASK_PLAN）、lv_dep_refresh_request/result、lv_dep_actual_ref/lv_dep_ref_query、lv_deps_config/stats。
- **操作（lv_deps_ops，lvmps_deps_ops_v1）**：configure、declare_edge、withdraw_edge、get_edge、list_edges、announce_provider、withdraw_provider、get_provider、resolve_service、refresh、get_view、list_view_entries、publish_view、release_retiring、candidate_index、actual_refs、stats。

### 4.2 解析规则与错误映射

- **域隔离（MPS-03）**：所有边/发布/解析/刷新变化/索引查询/视图均带必填非零 realm；**不存在裸名解析操作**。realm B 中缺提供者 → UNSATISFIED/deps.provider_absent，绝不命中 realm A；同名异 protocol content_hash → CONFLICT/deps.protocol_conflict，不合并；接口哈希不符/能力缺失/协议缺失/身份隐藏 → UNRESOLVABLE 对应 token。
- **确定性判定顺序**（首失败决定 state/detail）：提供者缺失（必需 UNSATISFIED / 可选 OPTIONAL_ABSENT）→ 提供者未就绪 → 协议 content_hash/interface_hash → 必需能力 → 提供者 pin → 后端缺失/pin → 身份敏感隐藏。
- **提供者就绪与循环**：提供者 Cell 存活（配置 cells 时）且其 committed 视图无未满足必需边（EMPTY/SATISFIED；epoch 0 且有声明必需边视为未就绪）；等待图的必需边若成环 → 环上边 CYCLE 并给出链；独立就绪提供者打破循环；不无限重试。
- **提供者发布与代际**：替换当前发布须 provider_gen 严格递增（或旧代 0）；同 (provider,provider_gen) 改协议/能力且非后端切换 → CONFLICT/E_TYPE_MISMATCH；broker 后端切换保持 provider/provider_gen，backend 可为 0、非零新后端须 backend_gen 递增且置 BACKEND_REVALIDATED + 证据，否则 E_NOT_READY/deps.revalidation_missing 且旧发布保持；迟到的旧 provider_gen 拒绝。
- **refresh（MPS-37）**：变化键去重（changes_unique/changes_collapsed）；受影响闭包 = 候选依赖索引（该 (realm,key)/协议/consumer 的全部活跃边，含等待者）∪ 实际引用索引（committed+retiring 中绑定旧 provider/gen 的引用）∪ 沿“提供者—消费者”关系传播，迭代至不动点并去重；未受影响 Cell 的 desired_round/条目不变。refresh 只更新 desired；committed 仅 publish 改变；业务调用不调用 deps、不扫图。提供者消失/出现/后端兼容切换/不支持后端/周期在 refresh 结果中计数并可经视图查询。resolve_service(edge) 为纯单边解析（不改状态；不报告 CYCLE）。
- **实际引用索引**：actual_refs 必须带非零 provider_gen，始终同时返回 committed 与 retiring 引用（不可只查仍能接单者），可选 backend/backend_gen 过滤。
- **失败原子性**：announce/withdraw/declare/withdraw 仅改目录；refresh 全部成功或保持原 desired（实现须保证；测试由 M5 实现/验证覆盖）；publish CAS 失败零变化。
- **错误映射**：见头注释完整表（args/config/protocol_required/cell_unknown/edge_duplicate/edge_unknown/edge_withdrawn/edge_gen/provider_absent/publication_conflict/provider_gen/revalidation_missing/epoch/round/mixed_round/cleanup_unverified/resolution_unknown/capacity/list）。list_* 短缓冲填 cap 并返回 E_ARENA_FULL/CAPACITY、总计数仍报告；refresh 的 affected[] 短缓冲不报错（更新已全量执行，返回总数）。

## 5. plugin/dependencies.h 用户插件 ABI

- **扩展符号** lvmps_dependencies_v1（const lv_dependencies_desc *(*)(void)），非新 hook 位；不改冻结 plugin/plugin.h；仅对 ACTIVE 已装载用户插件解析；缺失=无声明/无暴露/无补偿（失败关闭，不默认放行）。
- **依赖声明** lv_dep_plugin_decl：role、realm、service_key、protocol、必需/可选能力、required_provider/gen、required_backend/gen、constraint_ref；flags 数值与 LV_DEP_EDGE_FLAG_* 一致（1:1 映射）；声明是不可信声明，非权限；宿主映射为插件 Cell 的 deps 边；必需缺失使视图 UNSATISFIED（不激活），可选缺失按声明，不静默放宽。
- **服务暴露** lv_service_exposure：realm、service_key、protocol、DIRECT/BROKER、能力；只是供宿主/slots 发布的声明，非槽位绑定/非提供者代/非授权；实际发布经 slots/handover 桥接为 announce_provider。
- **补偿适配** lv_compensation_ops（query 必填、compensate 必填、verify 可选；caps/max_retries 与回调一致性）：用于 M5 跨域/界外协调，不是界内逆（界内逆/处置记录归 M6a）。lv_compensation_request 使用不透明 contribution_ref/effect_domain_ref、owner/actor/op/auth_version/domain_owner、版本化 target/external_ref/idempotency_key、expected_version、evidence、budget、now；不暴露内核指针。lv_compensation_state（UNKNOWN/NOT_APPLIED/APPLIED/COMPENSATED/PARTIAL/PENDING）、lv_compensation_outcome（COMPENSATED/ALREADY_COMPENSATED 仅在有证据时；PENDING/UNKNOWN 保留责任；REFUSED/FAILED 留残余/拒绝）。规则：仅声明目标域；客观评估；不放大权限、不绕过门；未知先查询；仅幂等或有查询证据才重试且有界；不递归/不删故障事实；失败/超时/不可用→待定；non-OK status 绝不解释为已补偿或未施加；queryable 与 idempotent 能力位决定重试策略；verify 仅在 CAP_VERIFY 下有效。宿主需校验 plugin_id/hash/version/struct_size/边界；补偿适配插件须在 base desc 声明 LV_PLUGIN_HOOK_OUTBOUND。

## 6. kernel/revocation.h 契约

### 6.1 撤销单位与策略

- **范围** lv_revocation_scope_kind：TASK/SUBDOMAIN/INSTANCE（责任范围，必须 collect 完整集合，含仍负责的子域）、INIT_CANCEL（被取消初始化执行代，含未发布 REGISTERED 贡献）、CONTRIBUTIONS（显式选择性集合，唯一使用独立撤销优化的范围）。subject 在非 CONTRIBUTIONS 中必填；collect 报告不完整/超容量 → REFUSED、scope_incomplete=1、不执行任何逆。
- **策略** lv_revocation_policy：independence_mode 默认 DENY（不证明独立则拒绝选择性撤销；替代 ISOLATE 隔离受影响组合）；shared_write_mode 默认 REFUSE（共享写/别名无排他恢复权则拒绝该项逆；ISOLATE/SEQUENTIAL_REBUILD 改隔离/按序重建）；retry_limit 受配置 max_retries 约束；**不存在跨域界内逆选项、不存在无证据跳过选项**。策略取自请求覆盖或配置默认（struct_size==0 用内建默认）。
- **唯一执行权**：begin 以受治理 op 为请求身份；相同 op 同内容重复 begin 幂等返回既有记录（后到者只等待/读取），异内容冲突 E_TYPE_MISMATCH/revocation.duplicate。同一贡献并发撤销由 M6a effect dispose 的记录状态（DISPOSING/ALREADY_DONE/REFUSED）串行化；后到者不得重复执行。授权由 REQUIRED authorize 钩子委托当前生效授权插件；非 LEGAL 失败关闭、不创建记录。
- **阶段与屏障**：REQUESTED → FREEZING → FROZEN → DISPOSING → COMPLETED|PENDING|FAILED；前置拒绝 REFUSED、隔离 ISOLATED。freeze 关闭新准入；probe 报告 in-flight/delayed/background，**全零**才冻结（时间/“一段时间没写”不是证据）；非零返回 LV_OK + FREEZING + report.drain_counts。冻结时 collect 得完整集合，计算 frozen_digest（FNV-1a64）。冻结前不执行任何逆/补偿。
- **版本/来源**：collect/collect_independence/freeze/probe/isolate/compensate/query_compensation 均为 REQUIRED 或可选配置回调，配置时缺必需项或 effect 服务 → E_NOT_READY/revocation.config；回调在锁外、不重入。hook 失败传播或 E_NOT_READY 对应 detail。

### 6.2 独立性与共享写判定

- **独立性（仅 CONTRIBUTIONS）**：collect_independence 为每个（选中 A, 未选中未结清 B）对提供 lv_independence_evidence，并报告 remaining/required_pairs/covered_pairs。M5 要求 covered == required、总数不超 max_independence_pairs、每条证据：
  - status == LV_INDEPENDENCE_PROVEN、scale 合法、evidence.evidence 非空、observer 非空；
  - flags 含 FORWARD_COMMUTATIVE | INVERSE_A_VALID_AFTER_B | INVERSE_B_VALID_AFTER_A | UNDO_A_AFTER_B_EQUALS_B | UNDO_B_AFTER_A_EQUALS_A | LOCAL_RESULTS_UNCHANGED，不得含 ALIAS；若含 SHARED_WRITE 必须含 EXCLUSIVE_RECOVERY；
  - 显式字段 shared_write/exclusive_recovery_right/alias_detected/forward_commutative/inverse_a_valid_after_b/inverse_b_valid_after_a/undo_a_after_b_equals_b/undo_b_after_a_equals_a/local_results_unchanged 与上述一致（1/0 正确）；alias_detected==0；tests_run 覆盖 LV_INDEPENDENCE_TEST_REQUIRED | OBSERVABLE_EQUIV | LOCAL_RESULTS。
  任一不满足、缺失、未覆盖、NOT_PROVEN/CONFLICT、超容量均视为**未证明**。未证明 → DENY：整请求 REFUSED（各项 REFUSED、basis independence_unproven/conflict，无任何 UNDONE，complete=0；不做“部分已证子集”优化）；ISOLATE：调用 isolate(COMBINATION)，成功 ISOLATED、失败 FAILED（basis isolate_unavailable）。责任范围不做两两独立性要求。
- **共享写/别名**：in-bound 项带 SHARED_WRITE 或 ALIASED 且无 EXCLUSIVE_RECOVERY_RIGHT 时不得由前像恢复。REFUSE：不调用 dispose，项 REFUSED(basis shared_write) 零执行；独立项可继续；整体 FAILED（拒绝必需责任），绝不为 COMPLETE。ISOLATE/SEQUENTIAL_REBUILD：不执行单独逆，调用 isolate(mode)（入参为该共享写项/受影响集合），成功 ISOLATED、失败 FAILED。有排他恢复权的共享写可交 M6a dispose 判定（effect 仍可 REFUSED，按失败报告）。
- **跨域/界外**：判定跨域 = resource_owner 为另一 Cell（非 domain/task/instance）或模板 target_domain 有效且非 domain/task/instance；boundary==OUT_OF_BOUND/EXTERNAL 或 EXTERNAL_EFFECT 亦走补偿路线。**跨域/外部绝不调用界内 dispose 逆**，即便记录声明为逆；仅经 compensate/query_compensation 钩子（plugin/dependencies.h 适配器，由宿主路由）。lv_compensation_request 由记录字段构造（contribution_ref=contribution_id、effect_domain_ref=effect_domain_id、owner/op/actor/auth_version/domain_owner=resource_owner、target=target_ref 字节、codec=1、idempotency_key=dedup_key、expected_version、evidence、now、deadline）。结果映射：COMPENSATED/ALREADY_COMPENSATED+证据 → COMPENSATED（独立栏，不计 undone）；PENDING/UNKNOWN/非 OK → PENDING；REFUSED → REFUSED；FAILED/残余 → RESIDUAL。同域 OUT_OF_BOUND 经 effects->dispose 前向补偿；EXTERNAL_FORWARD/入口不可用时若有补偿适配器则走补偿钩子，否则 PENDING/REFUSED。未配置补偿钩子且存在跨域项 → REFUSED(basis compensation_unavailable) → FAILED。未知外发保持待定，不报完成。
- **排序与依赖暂停**：record.deps 中 PREDECESSOR/DEPENDS_ON 表示“本项须先于其所依赖项撤销”；M5 按逆依赖拓扑序处理（依赖者先）。依赖环不可安全排序：按 independence_mode 处理（DENY→REFUSED + cycle_ids 具体链；ISOLATE→ISOLATED），不无限重试。处理 Y 前检查所有依赖 Y 的选中项 X：X 为 UNDONE/SKIPPED(有据)/COMPENSATED → 可继续；X 为 PENDING/unknown → Y 置 PENDING(dependency_pending)；X 为 RESIDUAL/REFUSED → Y 置 REFUSED(dependency_not_restored)（必需责任失败）。独立项继续清理。
- **结果映射**：见头注释完整表。关键：UNDONE 需结果 VERIFIED/证据且记录状态为 UNDONE，否则按未验证处理（不得报 undone）；ALREADY_DONE→SKIPPED(already_done) 需证据；SKIPPED 无证据或无有效依据→REFUSED(skip_unverified)；PARTIAL→RESIDUAL；FAILED 有 RESIDUAL→RESIDUAL，已知无变化失败→REFUSED(refused_effect)，否则 PENDING；UNKNOWN/DEFERRED/PENDING_RETAINED→PENDING；EXTERNAL_FORWARD→PENDING/补偿路线。处理前：已 UNDONE/COMPENSATED/CANCELLED→SKIPPED(already_settled)（有 handover_ref 用 takeover 依据，不重复撤销；已移交贡献保留接管证据）；REGISTERED（未施加）→ SKIPPED(unpublished)（记录状态即证据）；in-bound UNKNOWN/PENDING 不调用 dispose、不重放，仅随 effect 证据（resolve/回填）变化在后续 run 重新读取；M5 仅可在外部查询给出非空来源/证据时调用 effects->resolve（COMMITTED→可处置；ROLLED_BACK→按已发生且已补偿报告，绝不记 CANCELLED/undone）。重试受有效上限约束，达上限仍未知保持 PENDING（非 residual、非 complete）。

### 6.3 报告、判定与恢复

- lv_revocation_report：phase/verdict/complete/scope/subject/actor/op、计数 items_total、undone、skipped、refused、residual（**四栏**）、compensated、pending（另记，不计入 undone）、unverified_skipped、scope_complete、scope_incomplete、independence_status、isolation_mode、retry_attempts、cycle_len/cycle_ids、frozen_digest、drain_counts、时间、evidence、diag。lv_revocation_item：贡献标识/域/执行代/操作/所有者/代际/修订、类别、状态、证据、basis 静态 token、尝试次数。lv_revocation_comp_item：out-of-bound/跨域补偿进度（state/outcome/证据/尝试），由 list_compensations 另列。
- **判定**：COMPLETE：范围完整、所有项 UNDONE/SKIPPED(有效依据+证据)/COMPENSATED(已验证)，无 residual/refused/pending/unverified；complete=1 仅此时。FAILED：已知残余、执行开始后的任何 refused（共享写拒绝、依赖未恢复、effect 拒绝、隔离/补偿失败/不可用）、未验证跳过；REFUSED：执行前整请求拒绝（独立性未证明且 DENY、依赖环且 DENY、范围不完整/不匹配/收集失败）；ISOLATED：已执行隔离（独立性 ISOLATE、共享写 ISOLATE/SEQUENTIAL_REBUILD），不声称单独逆；PENDING：仅 pending/unknown/external 而无已知失败，complete=0、责任保留。**不以四栏相加表示成功；未知不完成；无证据跳过按 refused。**
- **恢复**：export_state（任意阶段，规范、版本化、LVMPS-RV magic、format/codec=1、FNV-1a64 校验、无指针；布局由 M5 实现写入其报告）→ 宿主/M6b 持久化；resume(state) 校验格式/哈希/身份/冻结集/进度，损坏或不一致 → E_NOT_READY/revocation.recovery_missing 且零变化；活跃同 id 冲突 → revocation.recovery_conflict。恢复不重执行已 UNDONE/COMPENSATED/SKIPPED/REFUSED/RESIDUAL；PENDING/UNKNOWN/DEFERRED 先经 effect 服务/补偿查询再决定是否在有效重试上限内重试；曾 UNDO 却重现 APPLIED → 冲突（residual/FAILED，绝不静默重做）；恢复保持唯一执行权与冻结；resume 本身不执行，随后 run 推进。
- **错误映射**：见头注释（args/config/unauthorized/authorize_unavailable/duplicate/unknown/各 hook 失败/capacity/list/export 短缓冲/recovery）；run 到达定义阶段（含 FREEZING/PENDING/REFUSED/FAILED/ISOLATED/COMPLETED）返回 LV_OK 并填 report；仅参数/配置/钩子/IO 类失败返回非 OK。

## 7. MPS 覆盖映射（仅契约面；未实现/未验证）

| MPS | 契约承接 |
|---|---|
| MPS-03 服务解析保持域隔离 | deps 全 API 强制 realm（无裸名）；realm B 缺提供者 UNSATISFIED/不可解析、绝不回退 A；同名异协议 content_hash 为 CONFLICT；provider_gen 变化为绑定变化；status 枚举区分；视图/发布按 Cell。独立验证/实现待 M5.V/M5 实现。 |
| MPS-09 只撤销指定贡献 | revocation CONTRIBUTIONS 范围 + 两两独立性证据强制校验 + 默认 DENY/可选 ISOLATE；共享写默认 REFUSE/可选隔离或按序重建；依赖逆序；四栏报告与证据；不按值/别名推断独立；跨域仅补偿。 |
| MPS-10 依赖视图退出期可追溯 | retiring 保留旧 provider/gen 与旧引用；actual_refs 含 retiring；release 需 CLEANUP_VERIFIED+旧 binding_gen；迟到/旧代不得覆盖（provider_gen/binding_gen 单调、publish CAS）；旧代清理用 retiring 解析而非新提供者；不复活终态由 lifecycle 负责（deps 不提供复活路径）。 |
| MPS-36 执行域视图/epoch 与子域隔离 | Cell 自有视图/epoch；committed 冻结；desired 仅 refresh 变；publish 同轮原子新 epoch；混轮/旧 epoch 拒绝；父不写子视图；子域自有 epoch；状态区分；retiring；空集非失败。 |
| MPS-37 增量依赖刷新与身份敏感 | 候选/实际引用两索引；变化键去重；受影响闭包含等待者/退出中引用并沿提供者—消费者传播去重；无关域不变；业务路径不调用 deps；身份敏感代理不得隐藏后端；稳定代理非敏感后端切换保持同绑定；循环给出链；协议换版/提供者换代按变化键处理。 |
| MPS-38 贡献记录与选择性撤销 | 贡献记录/效果域/处置模板/记录/独立性证据由 M6a effect.h 权威（M5 引用不重定义）；M5 使用稳定 contribution_id/effect_domain_id、deps 排序、移交/接管证据跳过不重放、共享写拒绝/隔离、未知外发 pending、四栏报告与证据、完整责任范围（collect complete）与 INIT_CANCEL 未发布贡献。 |

**边界声明**：本报告不声称任何 MPS 通过或 G 门关闭；实现由 M5 实现 lane 按本契约落盘后，独立验证（M5.V）须新建黑盒探针/正负例/故障注入（视图冻结、混轮、子域隔离、跨域、共享写、独立性未证明、迟到初始化、旧代清理、未知外部、恢复等）。旧 309 项不计入。

## 8. 集成与交接待办

1. **lead 冻结**：审核 4 头并冻结；将 45 头同步到 include/lvmps/README.md、tests/v111/harness/{check-headers.sh,contract_check.c,README.md}、tests/v111/README.md、scripts/check-doc.sh、入口矩阵。建议登记契约变更 **L0-M5-01**（M5 新增 4 头 + 2 个可选服务符号 + lv_deps_ops 17 操作 / lv_revocation_ops 9 操作；不修改任何冻结头）。
2. **user-surface 登记**：plugin/dependencies.h 纳入 user-surface（仅 include common/abi/plugin/plugin.h/protocol.h；已实测无 kernel 头）；kernel/{views,deps,revocation}.h 归 kernel 面，不进 user-surface。
3. **M5 实现 lane**：实现 kplug.deps（lvmps_deps_ops_v1，可独立测试；slots/handover 通过 provider 发布桥接）；实现撤销编排（lvmps_revocation_ops_v1 作为 kplug.effects 可选扩展，config 注入 effect 服务与 lifecycle 冻结/探测/收集、授权、隔离、补偿回调）；revocation.h 的 include <lvmps/kernel/effect.h> 依赖 M6a effect.h 冻结状态。本报告自测时 effect.h sha256 为 ed6bfd99...(1517 行)（M6a 在途，字段可能向后兼容追加；M6a 冻结后应重跑自测）。
4. **M6b 集成**：export_state 字节由宿主经 store/日志持久化；resume 在恢复流程中重开；frozen_digest/状态哈希纳入证据；不把未持久状态当完成。
5. **M5.V 独立验证**：按 §7 每项设计正例/负例/对抗/故障；不复用实现预期表；重点覆盖本契约第 3–6 节所有“必须拒绝/必须不完成”的条目与错误 detail token。
6. **非本任务范围**：README/harness/contract_check/Makefile/scripts/旧树/external/D13 未改；未提交。实现、测试、独立验证与 MPS 证据由后续 lane 承接。

## 9. Ad hoc 头自测证据

环境：WSL Ubuntu，gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0，-std=c17 -Wall -Wextra -Werror -Iinclude（仅在 /var/tmp/m5hdr 放临时测试源；未写入工作区临时文件）。

自测快照（sha256，2026-12-19 05:55 左右；若后续编辑/冻结变更须复测）：

| 文件 | 行数 | sha256 |
|---|---|---|
| include/lvmps/kernel/views.h | 401 | 4fa39a07a8946149c778cb147d9cac6394dcbec4ec43c8e3ea4a64c1076a61bc |
| include/lvmps/kernel/deps.h | 624 | fcaad6ee7271a9b8a2ca77d9fdb6269a31bcd45b9789969c43ddff3f340546a1 |
| include/lvmps/plugin/dependencies.h | 356 | dd54bc6adbef44ada5ac440aad8d1d379ebc76ed86efbb66617ea39cae1482bf |
| include/lvmps/kernel/revocation.h | 834 | 81b6d54fd8189508de99322daf4c286f5a19f1b2b5eece255c3daeb079d68b08 |
| include/lvmps/kernel/effect.h（M6a，引用） | 1517 | ed6bfd99907bdf06d4501ee4d0e9d1920210fa45d05598d02d6f381e918f7ed8 |

命令与结果：

1. **逐头自包含编译**（views.h、deps.h、plugin/dependencies.h、revocation.h 各单独 include + 空 main）：4/4 SELF OK，RC=0。
2. **组合编译 + 结构体/字段布局探针**（同时 include 4 头与 effect.h，实例化 lv_view_info/lv_resolution_binding/lv_dep_edge/lv_dep_provider_publication/lv_deps_config/lv_deps_ops/lv_revocation_config/request/report/item/comp_item/ops/policy/lv_compensation_request/result/lv_dependencies_desc，引用函数指针成员）：编译通过，探针运行 PROBE2 OK rc=0。
3. **ASCII-only**：4 头逐行检查非 ASCII：ASCII OK 4/4（首轮 revocation.h 中文注释已改英文后复检通过）。
4. **user-surface 隔离**：gcc -M 展开 plugin/dependencies.h 依赖列表，不含 kernel/、revocation.h、deps.h、views.h：USER SURFACE OK (no kernel includes)。
5. **M6a 头可编译性**：effect.h、kernel/disposal.h、plugin/disposal.h 单独 include -fsyntax-only 均通过（确认 revocation.h 的 include 链可用）。
6. **未执行项**：未跑 make v111-check/v111-test/harness（需 m0-contract 登记新头后才覆盖；且未改这些文件）；未实现/未测试运行时语义。所有语义性“必须拒绝/必须不完成”仅为契约文本，待实现与独立验证证实。

## 10. 残余风险与待决

| 项 | 说明 | 处置 |
|---|---|---|
| effect.h 在途 | 自测依据 2026-12-19 约 05:52 的 effect.h（1517 行）；M6a 可能向后兼容追加 | M6a 冻结后重跑 4 头自包含/组合编译；如字段/枚举变更影响 revocation 注释或引用，做最小更新并通知 lead |
| 隔离/按序重建语义 | isolate 钩子如何确定“受影响组合”（共享写关联/别名）依赖 effect 关系与实现 | 契约只规定入参与成功证据；M5 实现/验证须覆盖共享写+关联贡献隔离 |
| 撤销状态快照布局 | export_state/resume 的规范字节布局留给 M5 实现报告；本头仅钉住 magic/format/codec/哈希/无指针/恢复语义 | M5 实现报告记录布局与测试向量；独立验证做损坏/冲突/恢复探针 |
| collect 完整性 | 责任范围完整性由 collect 钩子声明 complete=1；M5 无法独立枚举子域 | 钩子必须由 lifecycle+effects 集成实现并留证据；负例测“collect 不完整→REFUSED 零执行” |
| 流程性 | 冻结/探测/授权/补偿回调由宿主/各 lane 接线；契约要求锁外、失败关闭 | 实现与 M5.V 验证钩子缺失/失败/未冻结/未排空路径 |
| MPS 关闭 | 无实现、无独立验证、无 M9 全量 | 不关闭任何 MPS/G 门；不宣称生产可用 |

## 11. 自检（对照任务约束）

- 只写允许的 4 个新头 + 本报告；未编辑 README/harness/Makefile/scripts/旧树/external/D13；未提交；无实现/桩；未改已冻结头。
- 不重定义 M6a effect/contribution/effect_domain/independence/disposal 类型（revocation.h include effect.h）；M5 仅定义依赖/视图/撤销编排/报告/恢复与用户依赖/补偿 ABI。
- 头文件 ASCII-only、C17、自包含、无内核内部指针/函数指针泄露到用户面（plugin/dependencies.h 无 kernel include，仅不透明引用与版本化字节）。
- 错误/状态/原因只使用既有闭集 lv_err/lv_reason/lv_tri/lv_evidence；新增语义用稳定 detail/basis token；未扩错误码。
- 待 lead 审核与冻结；完成后通知 lead 并由 lead 复跑/复核。

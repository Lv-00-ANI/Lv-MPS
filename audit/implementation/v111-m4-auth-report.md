# lv-MPS M4.A 完整内核授权、绑定 helper 与 auth+mode ops 集成报告

| 项 | 内容 |
|---|---|
| 任务 | task-43：M4.A 完整内核授权/多来源/绑定 helper/auth+mode ops 包装 |
| 执行者 | m4-auth（子代理） |
| 日期 | 2026-12-19 |
| 状态 | 实现与实现侧测试完成；L0-M4-09 已实现并经 m4-verifier 复验（P08 E2 77/77）；已停写；未提交、未推送；待 lead 冻结/用户批准 |
| 依据 | AGENTS.md；P-013；冻结 M4 五头（kernel/{auth,binding,modes}.h、plugin/auth.h）；audit/implementation/v111-m4-contract-review.md（L0-M4-01..07 裁定）；M4 契约报告；M1/M3 冻结契约；T5 MPS-33/34/39/40/46/51/54 |
| 写区 | src/v111/kernel/auth/**、src/v111/kernel/binding/**、src/v111/internal/{auth,binding}/**、src/v111/plugins/initial/kplug_kernel_auth.c、src/v111/internal/cell/gate_internal.h（lead 批准的 gate 内部只读访问器）、src/v111/kernel/cell/gate.c 最小增量（flags 只读访问器）、tests/v111/{unit,negative,adversarial}/*m4_auth*、*m4_binding*、本报告 |
| 未改动 | 公共头（include/**）、Makefile、scripts、harness、旧树、external/、D13/提案正文；未执行 git commit/push/reset/checkout；未改 m4-modes 写区（kernel/modes/**、internal/modes/**）；未改 constraint_service.c |

## 0 结论摘要

1. **交付**：
   - kernel/binding：binding_codec.c（lvmps_binding_content_hash/encode/decode/validate，四类记录规范字节 + 自包含字段/权威/状态校验）、binding_store.c（认证宿主内存只增记录表：代际单调、同内容幂等、历史保留、CAS 撤销）。
   - kernel/auth：auth_facts.c（OP_V1 / MODE_GRANT_V1 facts 编解码）、auth_model.c（P/T、委托/独立签发、撤销/到期、统计）、auth_model_bind.c（B/L、策略/计划、提供者绑定宿主、生命周期、mode-grant 宿主回调）、auth_model_decide.c（多来源 decide/explain、跨对象 OP facts、AUTH hook 路由与提供者故障失败关闭）、auth_service.c（M1 v1 ops 保留 + M4 模型 + 统一 fast AUTH hook + mode 宿主回调）。
   - kplug_kernel_auth.c：同一内核插件实例初始化 M1+M4 授权服务与模式服务，导出 lvmps_kernel_auth_ops_v1（M1，不变）、lvmps_kernel_auth_model_ops_v1（M4 完整模型）、lvmps_mode_ops_v1（m4-modes 实现，由本包装统一导出）；fini 先销毁模式服务再销毁授权服务。
2. **与 m4-modes 的集成**：接口按双方消息锁定为 host 回调形式（resolve_auth_binding / authorize_mode_grant / subject_relation，声明于 internal/auth/auth_internal.h）。模式服务自持 ModeGrant 表；DOMAIN_AUTH_PLUGIN 授权经 resolve_auth_binding 取 DOMAIN AuthBinding，再经 authorize_mode_grant 调绑定用户提供者的 decide_m4（query: flags=MODE_GRANT、codec=MODE_GRANT_V1、binding_gen=record_generation、policy_version=facts.policy_version；仅 LEGAL+OK+policy_version 匹配才放行）。MODE_GRANT 的绑定校验由 modes 调 lvmps_binding_validate/hash 完成。
3. **L0-M4-09（lead 裁定，已实现）**：AuthBinding 移除/替换/损坏/过期/provider 生命周期失效时，DOMAIN_AUTH_PLUGIN 签发的 ModeGrant 不得继续有效。实现：auth host 在 bind_provider（新代/替换）、unbind_provider、provider 不可用、以及 AUTH hook 观察到绑定缺失/过期/撤销时调用绑定生命周期回调（key、旧/新 generation 与 content_hash、cause=REPLACED/REVOKED/UNAVAILABLE，锁外调用）；wrapper 注册回调并调用 m4-modes 的 lvmps_mode_service_revalidate_bindings(mode_state) 使旧授予被追加 REVOKED 代；另提供 host 符号 lvmps_auth_service_provider_unavailable(provider_id_hash, provider_version) 供 M3/宿主在 provider 卸载/失效时吊销匹配绑定。m4-modes 侧在 grant_issue 把 DOMAIN_AUTH_PLUGIN 授予到期收敛到 binding 到期（fast hook 到期自然失败关闭），并在 grant_get/grant_check/cell_mode/notify_lifecycle 重验。重授须用新 binding hash 重新 grant_issue，旧代不复活。m4-verifier P08 E2 77/77 复验通过；本 lane 新增 m4_auth_l0_m4_09_test（22 断言）。
4. **L0-M4-08（新增，lead 批准）**：DOMAIN{0} 仅允许 kernel-material 记录（flags 含 LV_BINDING_FLAG_KERNEL_MATERIAL；AUTH/DISPOSAL/MODE 载荷校验强制 KERNEL_PATH；TYPE 无 authority 字段）；非 material 的 DOMAIN{0} → E_TYPE_MISMATCH/binding.key。受限 root 的 domain 约定为 root.instance，子 Cell 继承根 domain；非零域绑定正常。
5. **缺陷修复记录**：
   - RESERVED_MASK 误用（m4-modes/lead 报告）：(x & ~RESERVED_MASK) 写反，已全部改为 (x & RESERVED_MASK) != 0；覆盖 binding codec 的 record flags/provider caps/scope flags/subject relation、auth facts 的 OP flags/scope/subject relation、auth model 的 provider m4 caps/绑定请求 flags/lifecycle flags、decide facts flags。补测：合法 REVOKED/KERNEL_MATERIAL/scope 位被接受，保留位被拒绝。
   - TYPE_BINDING 解码（m4-verifier 报告）：checker_id 借用输入（规范字节不含 NUL），decode/validate 使用 strlen/strcmp 失败。改为按已记录 checker_id_hash 反推 id 长度（decode 先按已知长度校验 id hash；encode 字节不变，与独立 oracle 289B 一致）。
   - grant_get latest 回归（m4-verifier 报告）：编辑事故导致 latest 未赋值、有效 grant 被误报 stale；已修复并清理临时调试输出。
   - gate flags 内部访问器（lead 批准）：src/v111/internal/cell/gate_internal.h + gate.c 末尾只读 lvmps_gate_internal_flags()（不改公共头/门语义）；auth 模型据此在 strict-hot 下拒绝 SLOW 提供者绑定。
6. **冻结全量复跑的单测 flake 修复（06:4x）**：lead 冻结全量（BUILD=/var/tmp/lv-mps-lead-m6b-final）唯一失败为 adversarial/adv_m4_auth_concurrent_revoke 的 phase_c（legal=0 nonlegal=799 errors=0）。定位为**测试自身数据竞争，非授权模型竞态**：4 个 worker 共享同一 worker_arg 的 int 计数器并做非原子 ++，丢失 1 次更新（799+0+0=799≠800）；授权模型在撤销后从未返回 LEGAL（legal=0）。确定性修复：改为每线程独立 worker_arg 计数、join 后求和；断言不弱化（phase A legal=600/nonlegal=0/errors=0；phase C legal=0/nonlegal=800/errors=0；phase B 4 路撤销全 LV_OK 且 grants_revoked=1；gate/ledger 断言不变）。用冻结库重编该测试连跑 30 次 30/30 通过。**A/B 对照（同一冻结库 /var/tmp/lv-mps-lead-m6b-final）**：旧式共享计数源码多核 20 次 18 过 2 败（均 legal=0 nonlegal=799 errors=0，与 lead/m0 复现签名一致）、taskset -c 0 单核 15/15；修复后每线程计数多核 40/40、单核 15/15。**实现侧未改**（03:12 后 auth 源码零改动；仅测试 06:38 修复）。当前树全量复跑 307/307 通过（见 §6）。
7. **验证（实现侧）**：本 lane 测试 15 项全部通过（WSL Ubuntu / GCC 11.4）：unit 5 项（codec 30、model 55、provider 27、lifecycle 24、L0-M4-09 22 断言）、negative 6 项（均精确退出码 1 + 声明原因 + 零副作用 + 结果行）、adversarial 4 项（binding 逐字节 tamper、提供者失败关闭、伪造版本元组、并发撤销）；M1 回归 m1_auth_service_test 32/32 通过。全量 v111-test：277/277 通过（m4-verifier P08 E2 77/77、m4-modes 集成测试 19/19 与 15/15 亦通过）。见 §6。
8. **不宣称**：不关闭任何 MPS/G 门；M4 独立验证由 m4-verifier 进行；MPS-33/34/39/40/46/51/54 整项仍需独立证据与跨 lane 集成（见 §7 残余）。

## 1 交付文件

| 文件 | 说明 |
|---|---|
| src/v111/internal/binding/binding_internal.h | 内部：key 比较/校验、FNV 字符串、内存记录表 API、诊断 helper |
| src/v111/kernel/binding/binding_codec.c | 规范编码/解码/哈希/校验（四类记录；小端无填充；尾随 FNV-1a 64；指针借用；状态 REVOKED/EXPIRED/ACTIVE；不查询外部权威） |
| src/v111/kernel/binding/binding_store.c | 认证宿主的只增记录表（同内容幂等；内容变化/撤销后新代；CAS；list 当前代；容量满 E_ARENA_FULL/binding.capacity） |
| src/v111/internal/auth/auth_model_internal.h | 模型状态（P/T/B/L/策略/计划/提供者 side table/生命周期标记/统计）与内部原型 |
| src/v111/kernel/auth/auth_facts.c | OP_V1（120B）/MODE_GRANT_V1（136B）facts 编解码；struct_size/flags/reserved/长度校验；短缓冲语义 |
| src/v111/kernel/auth/auth_model.c | 模型创建/销毁、P install/get、T issue/get/list/revoke（独立 + 父委托；Ct⊆Cp/父 Ct；额度/到期/委托链；supersede 与收敛账）、stats、生命周期标记 helper |
| src/v111/kernel/auth/auth_model_bind.c | B task_bind/unbind/get、ledger、policy_install、plan_compile/get、bind/get/unbind/list_provider_bindings、notify_lifecycle、resolve_provider/actor、authorize_mode_grant、subject_relation |
| src/v111/kernel/auth/auth_model_decide.c | 多来源 decide/explain、跨对象 OP facts 规则、证据摘要、AUTH hook 路由（内核默认模型 / 用户提供者 v1）、提供者故障失败关闭与故障事实 |
| src/v111/kernel/auth/auth_service.c | M1 v1 ops（语义/错误映射/统计不变）+ M4 模型 + 统一 fast AUTH hook + host 回调；每实例隔离 |
| src/v111/internal/auth/auth_internal.h | 内部：service 创建/销毁、get_model_ops、mode 宿主回调、resolve_provider、notify_lifecycle、绑定生命周期 notifier 与 provider_unavailable（L0-M4-09） |
| src/v111/plugins/initial/kplug_kernel_auth.c | 包装：初始化 auth + modes，导出 v1/model/mode ops；注册 auth→mode 绑定变更 notifier（回调 lvmps_mode_service_revalidate_bindings）；fini 先清 notifier 再逆序销毁；初始化失败清理 |
| src/v111/internal/cell/gate_internal.h、src/v111/kernel/cell/gate.c（追加函数） | gate flags 只读访问器（lead 批准的最小增量） |
| tests/v111/unit/m4_auth_test_util.h | 真实宿主 + kplug 加载 + 三 ops 解析 + 构造 helper（公共 ABI） |
| tests/v111/unit/m4_binding_codec_test.c | 30 断言 |
| tests/v111/unit/m4_auth_model_test.c | 55 断言 |
| tests/v111/unit/m4_auth_provider_test.c | 27 断言 |
| tests/v111/unit/m4_auth_lifecycle_test.c | 24 断言 |
| tests/v111/unit/m4_auth_l0_m4_09_test.c | 22 断言（L0-M4-09：替换/解绑/到期后旧 DOMAIN_AUTH_PLUGIN 授予与旧 Cell 模式失败关闭；新 binding hash 重授后恢复；无绑定重授被拒） |
| tests/v111/negative/neg_m4_* | 6 负例（缺失绑定、委托越界、被撤销 T、用户冒充内核、绑定损坏、绑定缺失） |
| tests/v111/adversarial/adv_m4_* | 4 对抗（逐字节 tamper、提供者失败关闭、伪造版本、并发撤销） |

## 2 实现要点（对照冻结契约）

### 2.1 P/T/B/L 与多来源

- **P**：capability_install 校验 cp 条目（保留位/effect 范围/格式/计数），分配单调 snapshot_version，content_hash 覆盖 P 全部规范字段；空 Cp 为显式空能力范围（拒绝所有 T ALLOW，不是无限）；capability_get 精确版本，未知 E_OUT_OF_SCOPE/MISSING_COVERAGE auth.cp_unknown。
- **T 签发**：PARENT_DELEGATE 必须钉住精确父 (grant_id, auth_version)：父缺失 auth.parent_grant_missing；父非当前/已撤销/过期/非 DELEGABLE auth.parent_not_delegable；issuer_cell 必须是 subject 的严格祖先且等于父 subject（否则 auth.not_parent）；target/p_ref/resource_owner 与父一致；子 Ct⊆父 Ct（含 ANY/通配/额度/父 DENY 冲突）；子有效额度上界 ≤ 父；子到期不得晚于父到期；否则 auth.delegation_exceeds。RESOURCE_OWNER 要求 issuer_cell == 有效 resource_owner 且同 realm/存活；DOMAIN_OWNER 要求同 realm 根 Cell 且存活；KERNEL 为内核路径；OTHER_AUTHORITY 无宿主权威登记表 → 失败关闭 auth.issuer_unauthorized。独立签发 Ct⊆P.Cp 且额度不超上界。supersede 保持 grant_id、版本 +1，旧版 SUPERSEDED，校验身份同源与父/权威重验，并把收敛需求记入 L。
- **多来源 decide**：来源 = 该 subject 的当前 ACTIVE grants（target_instance == B.instance）+ B 钉住的 grant。逐项：被钉住 grant 的 superseded/revoked/expired → 显式拒绝；失效/被父撤销的委托来源只使其自身无效（不误伤独立来源）；显式 DENY / 空 Ct / 超额 / P DENY 为显式拒绝；匹配 ALLOW 且 units ≤ 条目上限与有效上界（min 非零 P.param_limit 与 T.resource_limit）才允许；缺键为未判定；无 B / 无来源 / 全未判定 → UNDECIDABLE/AUTH_MISSING。聚合：显式拒绝优先；任一 ALLOW 则 LEGAL（flags 含 DELEGATED/INDEPENDENT 来源）；否则 stale(E_CONSTRAINT_CHANGED) > unavailable(AUTH_UNAVAILABLE) > AUTH_MISSING。父/兄弟 grant 永不进入来源（构造上不可借用）。
- **到期/时间**：到期边界 now >= expires_at；boot generation 不同即失效；decide 优先使用 query.now 作为时间证据（零则用服务时钟）；grant_get 用服务时钟并在到期/撤销时返回 E_LEASE_EXPIRED/auth.grant_expired、E_OUT_OF_SCOPE/auth.grant_revoked（out 仍填状态 flags）；过期计数一次。
- **策略/计划**：policy_version 初始 0（隐式空策略）；policy_install 同版本同哈希幂等、同版本异哈希 auth.policy_conflict、降版 auth.version_changed；新版本 policy_generation 单调 +1 并使旧计划 stale。plan_compile 在当前策略下重判当前 B（kernel：重验 T/P/父链；user：重验绑定/版本）并单调递增 plan_version；plan_get 缺失 auth.plan_missing，stale E_CONSTRAINT_CHANGED/auth.plan_stale。decide 对 B.policy_version/plan/policy_generation 任一不 current 返回 out.status=E_CONSTRAINT_CHANGED。
- **B/L**：task_bind 解析 subject 的 AuthBinding（CELL 优先，其次 DOMAIN，DOMAIN 取 subject 根祖先 Cell 的 instance）；kernel 分支校验 grant 当前/有效、subject 属 grant 范围（含 task-set 后代）、target/p_ref 一致，编译计划；user 分支要求 grant_id=p_ref=0、auth_version 非零（provider 版本）、policy_version=auth_version、basis USER_PROVIDER。重绑/替换提升 effective_generation，旧 B 失效；旧在途收敛记入 L（pending_convergence_ops/response_deadline）；ledger_get 镜像 CellCore in_flight/reserved。
- **跨对象 OP facts**：decide 要求 OP_V1；未知 flags/codec/effect/target_type 或与 query 不一致 → UNDECIDABLE/MISSING_COVERAGE auth.facts；CROSS_OBJECT 标志须 query/OP 一致；REQUIRE_PROCESS 且 required_process==0 → PROBLEM/AUTH_DENIED auth.process_required；REVISION_BOUND 且 revision=0 → 失败关闭；不设“仅所有者可改”规则，owner/object/revision/authority_ref 作为事实透传；元/内核/名称/来源身份不带来隐式权限。
- **证据**：decisions 携带 LV_EVIDENCE_POLICY v1 + FNV-1a 64 摘要（覆盖 policy/generation/B/query/facts/逐来源 grant 与 verdict），仅为可追溯性，不替代 gate 提交点版本复核。

### 2.2 AuthBinding 提供者宿主与 AUTH hook

- **绑定**：bind_provider 校验请求形态（record_generation/content_hash/issued_at_ns=0、flags 合法）、提供者 ops 与记录一致（api/struct_size/provider_id+FNV/version/path_class/flags/caps/decide）、KERNEL_COMPONENT 仅内核默认+KERNEL_PATH、用户提供者不得冒用内核 id、DOMAIN_AUTH_PLUGIN 禁自绑/须 proof、KERNEL_PATH 仅 material、strict-hot 拒 SLOW。内核默认 = provider_ops/m4_ops NULL 且记录为 KERNEL_DEFAULT_EXPLICIT。
- **代际**：同内容幂等返回同 generation/content_hash；内容或 provider_version 变化 → generation+1；旧代保留不可回退；unbind_provider 追加 REVOKED 代（CAS；内核组件绑定仅内核路径/issuer 可解绑），用户解绑内核组件 → binding.user_manages_kernel。
- **AUTH hook（统一 fast hook kplug.kernel_auth.auth）**：subject 有完整 B 时 B 权威（M4 路径）；否则走 M1 v1 显式绑定路径（保持 M1 语义/统计）。M4 路径校验 request.versions.auth_version == B.auth_version、binding_gen/task_gen、AuthBinding 当前代内容哈希、提供者可用；user 提供者普通查询调其 v1 decide，非 OK/非法 verdict/错误 policy_version → 失败关闭（不回落内核默认），并追加故障事实（provider failure）；kernel 默认交模型 decide。PROBLEM→E_OUT_OF_SCOPE、UNDECIDABLE→E_UNJUDGED、out.status≠OK（如 E_CONSTRAINT_CHANGED）→传播，与 gate 映射一致。
- **解析顺序**：CELL scope（key.cell==actor）→ DOMAIN scope（realm、domain=actor 根祖先 instance）；COMPONENT scope 需 component 身份而 Cell 无该字段，AUTH hook 不解析；KERNEL_COMPONENT 由绑定宿主显式处理。缺失/损坏/过期/撤销一律失败关闭，不回退。
- **mode-grant 宿主回调**：resolve_auth_binding 精确解析 DOMAIN ACTIVE 绑定（缺失 binding.absent、损坏 binding.corrupt、过期/撤销失败关闭）；authorize_mode_grant 仅 USER_PLUGIN 且 m4 caps 含 MODE_GRANT 的提供者可被询问，kernel default/缺 cap → E_OUT_OF_SCOPE/mode.plugin_unsupported；仅 verdict==LEGAL && status==OK && policy_version==query.policy_version 视为允许，其余由 mode 服务按拒绝/失败关闭处理；subject_relation 仅返回可证明的 SELF/BOUND_BY_GRANTOR（由 Cell 身份/当前 CELL AuthBinding issuer 推导），未证明位省略。

### 2.3 生命周期

- STOP/ADMISSION_CLOSED/END_TERMINAL：标记 cell BLOCKED + 使其为 subject/target/issuer 的 grants 失效；祖先链上的 BLOCKED 标记同时阻断后代 decide（父停止子域失败关闭）；B 保留但不可用。
- FAILED：标记 BLOCKED（新工作失败关闭），保留 B/L/账。
- DESTROYED：标记 BLOCKED、丢弃 subject/instance 为该 cell 的 B/L；不抹除 grant 记录（独立账保留，grant_get 仍返回），但 decide 因 cell/祖先链失败关闭而不可用。
- REAUTH_REQUIRED / NEW_GENERATION / NEW_IMAGE / 非 SAME_GENERATION 移交：使相关 T 失效、丢弃 B/L；旧 T 的 grant_get/decide/task_bind 失败关闭；签发者重签新 T 并重绑后可 ALLOW。
- OWNER_TRANSFERRED + SAME_GENERATION：保留 B；仅使 parent-delegated grants（subject/target 为该 cell）失效；独立 T 仍 ALLOW（同一 B 即可）；不把授权随移交转移。
- 事件幂等；未知 cell → E_STALE_HANDLE/HANDLE_STALE；非法参数 → E_INTERNAL。

### 2.4 错误/原因/detail 映射

按冻结契约表实现；新增内部 detail（不扩公共闭集）：auth.denied、auth.no_coverage、auth.cell_stopped、auth.clock、auth.cell_unknown。公共 detail token 全部沿用（auth.*/binding.*/mode.*）。decide 以 LV_OK 返回决策（LEGAL/PROBLEM/UNDECIDABLE 或 out.status），仅参数错误返回 LV_E_INTERNAL；explain 容量不足返回 LV_E_ARENA_FULL 且 out_count=总数、out_result 已填。

### 2.5 L0-M4-09：AuthBinding 生命周期与 DOMAIN_AUTH_PLUGIN ModeGrant 失效

- **事件模型（auth 侧）**：内部回调 lv_auth_binding_notify_fn(ctx, key, old_generation, old_content_hash, new_generation, new_content_hash, cause)，cause ∈ {REPLACED=1, REVOKED=2, UNAVAILABLE=3}；总是在释放 auth 模型锁之后调用（避免与 mode 服务重验时回调 resolve_auth_binding 形成锁序问题）。事件携带受影响 binding 的 key（scope/realm/domain/cell/...）、旧/新 binding 代际与 content_hash（供日志/扩展；m4-modes revalidate 以当前绑定状态为准，无需更细参数）。
- **触发点**：
  1. bind_provider 成功且产生新代/新内容 → REPLACED（含首次绑定；同内容幂等不触发）；
  2. unbind_provider 成功 → REVOKED；
  3. AUTH hook 发现 user binding 无注册 provider ops（provider 缺失/不可用）→ 吊销该 provider 身份的全部当前绑定并通知（UNAVAILABLE）；
  4. AUTH hook 发现绑定缺失/过期/撤销/损坏（B 存在时）→ 以合成零事件触发 UNAVAILABLE 通知，让 mode 侧重验并失效旧授予；
  5. host/M3 调用 lvmps_auth_service_provider_unavailable(provider_id_hash, provider_version(0=任意)) → 吊销匹配的当前 user AuthBinding（追加 REVOKED 代、保留历史、统计更新）并逐个通知（UNAVAILABLE）。
- **wrapper 接线**：kplug_kernel_auth.c 在 mode 服务创建后注册 notifier（ctx=mode_state）；回调忽略事件细节，直接调用 lvmps_mode_service_revalidate_bindings(mode_state, NULL) —— 由 modes 扫描所有当前 DOMAIN_AUTH_PLUGIN 授予，对 binding 缺失/损坏/过期/撤销/内容哈希或 provider 身份不再匹配的授予追加 REVOKED 代；fini 先清 notifier 再销毁 mode。
- **mode 侧配合（m4-modes 实现，本 lane 不改其写区）**：grant_get/grant_check/cell_mode/notify_lifecycle 惰性重验；grant_issue 将 DOMAIN_AUTH_PLUGIN 授予的有效到期收敛为 min(授予到期, binding 到期)（binding 有期限时），使 fast mode hook 在 binding 到期点自然失败关闭；旧代保留、恢复不复活，必须用新 binding hash 重新 grant_issue，旧 Cell 的 cell_mode 亦在重授前失败关闭、重授后按新授予恢复 ACTIVE。
- **本 lane 测试**：tests/v111/unit/m4_auth_l0_m4_09_test.c（22 断言，公共 ABI + 真实 wrapper/mode 服务）：替换绑定后旧授予“立即”被吊销（无需先调用任何 mode 控制路径；grant_get=REVOKED、grant_check/cell_mode 失败、旧授予不能 cell_add 新 Cell）；新哈希重授 → 新 generation ACTIVE，旧 Cell 模式在新授予下 ACTIVE；unbind → 旧授予/旧 Cell 失败关闭，无绑定重授被拒；time-bound binding 到期 → grant_check/cell_mode 失败关闭（E_LEASE_EXPIRED/EXPIRED）。

## 3 与 M3/M6b 的对接状态

- **binding helpers**：lvmps_binding_content_hash/encode/decode/validate 与 lvmps_auth_*_facts_encode/decode 定义在 liblvmps_v111.a；M6b 直接调用，不重复实现。记录层为只增代际、显式默认 vs 缺失、损坏哈希拒绝、恢复同绑定不自动升级（持久化/恢复编排属 M6b）。
- **提供者获取**：bind_provider 接收调用方（装配/宿主）已解析的 v1/m4 ops 指针并保存于 side table；AUTH hook/decide 使用该指针。M3 用户插件加载（get_hook_ops/resolve_symbol）与 retire guard hold/release 未在 kplug 包装内自动完成（kplug env 不含 meta_loader/guard 句柄；公共 bind_provider 无 load_id 参数）；side table 预留 load_id/hold_id 字段，宿主可用 lvmps_auth_service_resolve_provider 查询绑定与 ops。此项列为残余（§7），不宣称 MPS-39/MPS-45 整项通过。
- **生命周期事件**：模型与模式服务均提供 notify_lifecycle；M3 lv_lifecycle_event → lv_binding_lifecycle_event 的映射由 M3/M4 宿主适配器（装配/控制面）转发；本实现提供 lvmps_auth_service_notify_lifecycle 与 lvmps_mode_service_notify_lifecycle 供适配器调用。未修改 M3 写区。

## 4 实现侧验证证据（WSL Ubuntu / GCC 11.4.0）

环境：WSL Ubuntu 22.04，/mnt/c/Users/xingg/Desktop/lv-MPS，工作树未提交。本 lane 测试用严格编译口径（-std=c17 -O0 -Wall -Wextra -Werror -Wswitch-enum -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread）编译，链接真实宿主对象（fp/cell/gate/fault/plugin_loader/auth/binding/modes）并加载真实 kplug_kernel_auth.so。

| 项 | 结果 |
|---|---|
| 单文件严格语法/编译（auth/binding 8 源文件 + wrapper） | PASS（cc -c -Werror） |
| m4_binding_codec_test | 30/30 PASS |
| m4_auth_model_test | 55/55 PASS |
| m4_auth_provider_test | 27/27 PASS |
| m4_auth_lifecycle_test | 24/24 PASS |
| m4_auth_l0_m4_09_test（L0-M4-09） | 22/22 PASS（替换/解绑/到期 → 旧 DOMAIN_AUTH_PLUGIN 授予与旧 Cell 模式失败关闭；新 binding hash 重授恢复；无绑定重授被拒） |
| 负例 6 项 | 6/6 PASS：缺绑定 E_UNJUDGED/AUTH_MISSING、委托越界 E_OUT_OF_SCOPE、被撤销 T gate E_OUT_OF_SCOPE/AUTH_DENIED、用户冒充内核 E_OUT_OF_SCOPE、绑定字节损坏 E_TYPE_MISMATCH、绑定缺失 E_NOT_READY；均精确退出码 1、声明原因、side_effect=0、结果行 |
| 对抗 4 项 | 4/4 PASS：四类记录逐字节篡改全部拒绝、提供者 5 类失败均不 allow 且记故障事实、伪造版本元组/跨任务借用不 allow、并发决定/并发撤销（600 次允许→4 路撤销→800 次零允许；pending_convergence≥1） |
| M1 回归 m1_auth_service_test | 32/32 PASS（v1 ops/hook/统计/重绑/卸载失败关闭不变） |
| 全量 v111-test（独立 BUILD，最终 307 项） | 307/307 PASS（unit 84/84、negative 173/173、adversarial 50/50）；此前 277/277，见 §6 |

**已知实现侧限制/未覆盖**：独立提供者加载/卸载与 retire guard 流程、M6b 持久化恢复、M3 事件适配器端到端、非受限约束允许视图豁免（constraint_service.c 非本写区）、M8 进程隔离/真实资源入口、auth 模型的 OTHER_AUTHORITY 登记表；均见 §7。

## 5 与契约/裁定的偏差与假设（显式）

1. **AuthBinding 解析域**：DOMAIN scope 的 domain 取 root 祖先 Cell 的 instance（与 m4-modes 对 domain 0 的约定一致）；DOMAIN{0} 仅 kernel-material。COMPONENT scope 不在 AUTH hook 解析（Cell 无 component 身份）；需要逐 Cell 绑定时使用 CELL scope。
2. **OWNER_TRANSFERRED + SAME_GENERATION**：保留 B（使独立 T 无需重绑即可继续 ALLOW），仅使 delegated T 失效；若移交同时携带 NEW_GENERATION/NEW_IMAGE 标志则按重签处理（使全部相关 T 失效并丢 B）。
3. **DESTROYED**：独立 grant 记录保留且 grant_get 返回 LV_OK（可审计），但 cell 标记与 CellCore 状态使 decision 失败关闭；不销毁独立账。
4. **FAILED**：仅阻断新工作，不主动失效 grants/B/L，保留收尾责任。
5. **父链失效的来源处理**：被父撤销/过期/不可委托的委托来源视为“该来源无效”（非主体显式拒绝），不误伤同主体独立来源；无其它来源时聚合为 UNDECIDABLE/AUTH_MISSING（或 stale 时 E_CONSTRAINT_CHANGED），不产生 allow。
6. **时间证据**：decide 使用非零 query.now（gate/宿主时间证据）；grant_get/task_bind/plan_*/notify_lifecycle 使用服务时钟。
7. **OTHER_AUTHORITY**：当前无宿主权威登记接口，一律 fail closed；DOMAIN_OWNER 以“同 realm 根 Cell + 存活”验证。
8. **SELF/INSTALLED/BOUND 关系**：subject_relation 仅能证明 SELF（Cell/组件身份相等）与 BOUND_BY_GRANTOR（当前 CELL AuthBinding issuer 匹配）；INSTALLED_BY_GRANTOR 无安装记录来源，未证明即不置位（由合法权威的其它结构规则与 proof 约束）。
9. **strict-hot 计数**：AUTH/mode hook 注册为 FAST；慢提供者决策由 AUTH hook 在 gate 锁外调用（hooks 均在锁外执行），但不会增加 gate 的 slow_hook_calls（该计数仅按已注册 hook 的 path_class）。strict-hot 下慢绑定在 bind_provider 即被拒绝。
10. **L0-M4-09 的 provider 生命周期失效**：provider 卸载/停止/不可用的权威触发由宿主/M3 调用 lvmps_auth_service_provider_unavailable(provider_id_hash, provider_version)（或直接 unbind_provider / bind_provider 换代）；auth 侧不会凭 decide 单次失败自动永久吊销绑定（瞬态失败只在本次 admission 失败关闭并记故障事实，符合 P07 恢复语义）。time-bound binding 到期由 modes 的到期收敛 + 惰性/通知重验覆盖；若 AUTH hook 先观察到绑定过期/撤销，也会触发重验通知。

## 6 全量构建/测试结果

命令：因公共构建锁被并行 lane 的 _v111_test 长时间占用，使用独立 BUILD 与等价内部入口（不改 Makefile/lock/脚本）：

    make --no-print-directory LV_MPS_INTERNAL=1 BUILD=/var/tmp/lv-mps-m4auth2 _v111_test
    # 最终日志（含 L0-M4-09 后复跑）：/var/tmp/lv-mps-m4auth-full2.log（WSL）；
    # 含 v111-build、v111-plugins、contract_check、全部测试编译与运行

结果（2026-12-19，WSL Ubuntu / GCC 11.4.0）：

- **构建/插件/契约检查**：全部通过；库与 kplug 均以 -Werror 严格口径编译；本 lane 的 auth/binding 源文件与 kplug_kernel_auth.c 在 v111-build/v111-plugins 中零告警通过。
- **单元套件**：76/76 通过。
- **本 lane 15 项全部通过**：
  - unit/m4_binding_codec_test、unit/m4_auth_model_test、unit/m4_auth_provider_test、unit/m4_auth_lifecycle_test、unit/m4_auth_l0_m4_09_test：PASS（exit 0）；
  - negative 6 项（neg_m4_auth_missing_binding → AUTH_MISSING、neg_m4_auth_delegation_exceeds → E_OUT_OF_SCOPE、neg_m4_auth_revoked_grant → E_OUT_OF_SCOPE、neg_m4_auth_user_replaces_kernel → E_OUT_OF_SCOPE、neg_m4_binding_corrupt → E_TYPE_MISMATCH、neg_m4_binding_missing → E_NOT_READY）：均 PASS，exit=1、声明原因匹配、side_effect=0；
  - adversarial 4 项（adv_m4_auth_concurrent_revoke、adv_m4_auth_forged_versions、adv_m4_auth_provider_failclosed、adv_m4_binding_tamper）：PASS（exit 0）。
  - 同批运行中 m4-modes 的负例/对抗（neg_m4_modes_*、adv_m4_modes_*）亦全部 PASS，验证 auth+mode 集成包装可用。
- **负例套件**：154/154 通过；**对抗套件**：47/47 通过；**总计 277 项全部通过（277/277，0 失败）**。
- **M1 回归**：M1 auth 单测/负例/对抗（m1_auth_service_test、neg_m1_auth_*、adv_m1_auth_*）均在全量套件中通过（unit/m1_auth_service_test PASS；negative/adv 中 m1_auth 项 PASS）。
- **m4-modes 集成**：同批运行中 m4-modes 的负例/对抗（neg_m4_modes_*、adv_m4_modes_*）与单元/边界测试均通过；m4-modes 侧报告：真实 wrapper 集成 19/19、15/15 通过。
- **产物 SHA-256（独立 BUILD /var/tmp/lv-mps-m4auth2）**：
  - liblvmps_v111.a = 973bc31004ac0201b2794102c1f46d4edd3bd8ece0dce23d6c543a3a5ad8dc50
  - kplug/kplug_kernel_auth.so = 0e16bd9967f845c06eb7cbf7fa052cd34911657fd5ef143c86d4f5ce831b6a05
- **独立验证**：m4-verifier 的 M4 探针独立于本 lane；其早期反馈已用于修复（TYPE_BINDING decode、grant_get latest、query.now、RESERVED_MASK、DOMAIN{0}、L0-M4-09）；L0-M4-09 经 lead 转述的 m4-verifier P08 E2 复验 **77/77 通过**（unbind→grant_revoked/binding.generation；rebind 不复活；重授 ACTIVE）。最终 M4 独立验收结论以 m4-verifier/lead 为准。

## 7 残余与后续

1. **retire guard 引用保护**：绑定用户提供者后应 lv_retire_guard_ops.hold(LV_RETIRE_TARGET_AUTH_PROVIDER) 并在 unbind/排空后 release；当前由装配/M3 宿主在调用 bind_provider 期间持有该引用，或待 M3 提供 load_id/guard 绑定接口后接入（public bind_provider 无 load_id；side table 已预留 load_id/hold_id 字段）。L0-M4-09 的 provider 生命周期失效可由宿主/M3 调用 lvmps_auth_service_provider_unavailable 触发（或 unbind/换代）；M3 unload 路径的自动接线仍待集成。
2. **用户插件加载接线**：get_hook_ops(LV_PLUGIN_HOOK_AUTH) + resolve_symbol(LVMPS_AUTH_M4_SYMBOL) 的调用属宿主/装配；本实现接收解析后的 ops 指针。M4-verifier P06/P07 可按此构造；若需 kplug 自动从 loader 解析，需 M3 暴露环境/全局登记，属跨 lane 变更。
3. **生命周期事件适配器**：M3 lv_lifecycle_event→lv_binding_lifecycle_event 的宿主适配器未在本 lane 落地（非写区）；模型/mode 回调已就绪。
4. **约束允许视图对非受限 actor 的豁免**（P10）：属 constraint_service.c（非本写区；m4-modes/lead 协调）。
5. **持久化/恢复**：内存记录表仅进程内；M6b 以 binding helpers 持久化；恢复“同绑定/不升级”由 M6b 编排并复用 lvmps_binding_validate。
6. **MPS 关闭**：本报告不关闭任何 MPS/G 门；M4 独立验证（m4-verifier）与 M9 证据另行裁定。

## 8 复跑命令（供 lead/m0-contract）

    make BUILD=/var/tmp/lv-mps-m4auth v111-build v111-plugins v111-test

本 lane 测试文件（15 项）：unit/m4_binding_codec_test.c、unit/m4_auth_{model,provider,lifecycle,l0_m4_09}_test.c、negative/neg_m4_{auth_missing_binding,auth_delegation_exceeds,auth_revoked_grant,auth_user_replaces_kernel,binding_corrupt,binding_missing}.c、adversarial/adv_m4_{binding_tamper,auth_provider_failclosed,auth_forged_versions,auth_concurrent_revoke}.c。
最终全量结果（含 06:4x 并发测试竞态修复后）：**307/307 PASS**（独立 BUILD /var/tmp/lv-mps-m4auth2，日志 /var/tmp/lv-mps-m4auth-full3.log；unit 84/84、negative 173/173、adversarial 50/50）。此前 277/277 日志 /var/tmp/lv-mps-m4auth-full2.log。

# lv-MPS M6a.1 契约与公共头报告（效果/处置模板/记录/outbox/完整故障/响应期限）

| 项 | 内容 |
|---|---|
| 任务 | task-54：M6a.1 契约与公共头（效果/处置模板/记录/outbox/完整故障/响应期限） |
| 执行者 | m6a-contract（L0 委托） |
| 日期 | 2026-12-19 |
| 状态 | **待 lead 审核/冻结**；公共头已落盘并通过头自测；本代理未冻结、未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11（§8.3–8.6、§9.5、§10.1–10.6、§12.1–12.5、§20.4–20.5、附录 C）；P-013（D3/D6/D7/D8）；架构报告 §10/§12/§15/§18、§3.4、§8.5；T5 MPS-07/08/15/38/52/53/54；M3/M4 出口评审；冻结头 include/lvmps/**（binding/modes/auth/disposal/fault/type）；M6b 落盘头（store/recovery/artifact） |
| 写区 | include/lvmps/kernel/{effect,outbox,disposal}.h（新增）、include/lvmps/kernel/fault.h（追加）、include/lvmps/plugin/disposal.h（追加）、本报告 |
| 未改动 | 其他既有头（含 common.h/abi.h/type.h/binding.h/modes.h/auth.h/gate.h/recovery.h/store.h 等）；旧 src/、tests/、examples/；external/；D13/提案正文；Makefile/scripts/**；README*（含 include/lvmps/README.md）；tests/v111/harness/**；未执行 commit/push/reset/checkout |
| 实现边界 | 本任务**只定稿 M6a 公共 ABI 与契约**，不写实现/桩；效果/outbox/故障/处置宿主实现由后续 M6a lane 落地，独立验证由 verifier 落地；旧 309 项与 M0–M6b 证据不计入 M6a |

## 0 结论摘要

1. **5 个 M6a 公共头交付**：新增 kernel/effect.h（1517 行）、kernel/outbox.h（936 行）、kernel/disposal.h（345 行）；追加 kernel/fault.h（123→679 行）、plugin/disposal.h（96→525 行）。M0 的 lv_fault_record/五个函数/枚举值、M1 的 lv_disposal_ops/lv_disposal_request/lv_disposal_result 与既有宏**布局/语义不变**；新增内容全部为追加式。
2. **效果数据模型唯一权威（lead 裁定，M5→M6a）**：kernel/effect.h 定义 lv_effect_domain、lv_contribution_record、lv_independence_evidence、lv_disposal_template、lv_disposal_record、lv_disposal_ref、共享写/排他恢复权/别名标志、逆/补偿调用与影子校验类型、效果服务 ops lvmps_effect_ops_v1。M5 kernel/revocation.h 已 include 该头并编译通过；M5 不重定义这些类型；本头不 include 任何 M5 头。
3. **处置模板/逐操作记录/逆与补偿/影子校验**：界内效果要求规范前像 + INVERSE + VERIFIED_INVERSE + 强制影子校验（九步位图；真实写入必须为 0）；界外效果要求 COMPENSATION + FORWARD_COMPENSATION（无 undo；反向提交不是逆）；模板不可变、稳定 (template_id, template_version)、独立可调用的 entry 身份；操作前登记（持久化先于生效）；DISPOSING 先持久再调用，未知/部分/失败保留记录与待定责任、不盲重试；共享写/别名无排他恢复权时 dispose 拒绝（零执行）；已移交贡献仅新责任人可处置；外部证据回填 COMMITTED/ROLLED_BACK（ROLLED_BACK 表示已发生且已补偿，绝不等于“未发生”）。
4. **outbox 完整状态机**：内核 C 插件（不增固定点、用户不可直接替换）；INTENT→ARMED→SENT→{CONFIRMED,UNKNOWN,PENDING,RESOLVED} + NOT_SENT/WITHDRAWN 分支；at-least-once、不承诺 exactly-once；未知不报完成；不盲重试（按 2x2 查询/幂等表；blind_retry_disallowed）；持久意图先于武装/发送、SENT 先持久再调用适配器；单发送权 claim；同号同内容幂等、同号异内容拒绝；被阻断尝试/未授权效果不得入 outbox；域死亡/交接责任转入待定并留 handover_ref；适配/存储/查询不可用→PENDING/UNKNOWN 并记故障事实；export_pending 产出 lv_pending_item 与 M6b 恢复/待定账统一；外发/查询/补偿适配 ABI lvmps_outbox_adapter_v1 位于 plugin/disposal.h（纯用户面）。
5. **完整故障事实/默认处置/报告/审计/响应期限**：fault.h 追加 v2 全字段 lv_fault_fact（D13 §12.5 全部字段 + 响应/报告期限 + 组件/绑定解析线索）、内核默认动作表 lv_fault_action（无 allow/exempt/delete）、LV_FAULT_CAT_* 分类位、append-only lv_fault_audit_record、lv_faults_ops（emit/get/count/list_audit/default_action/report_status/flush_reports/ingest_minimal/stats）；无删除/清空/抑制/覆盖操作；本地报告持久化失败显式 UNRECORDED/FAILED 且不谎报；外部上报经 outbox+授权；M0 最小日志通过 ingest_minimal 做**有损投影**（带 MINIMAL_PROJECTION 标志，不冒充全字段）。
6. **处置插件宿主**：kernel/disposal.h 固定调用顺序：先有阻断/containment 与已记录事实 → 按 CELL>COMPONENT>DOMAIN（或 KERNEL_COMPONENT）解析 DisposalBinding（store.get_binding + 当前时钟）→ 显式默认/缺失/损坏/过期/撤销分别记录并走默认 → 插件路径解析 provider、校验身份、持有 retire guard DISPOSAL_PROVIDER → 锁外调用（优先扩展 hook，否则 v1）→ 有界重试 + 响应期限 → 失效/超时/不可用退回默认并追加 DISPOSAL_PLUGIN_FAILED 关联事实 + 审计；结果恒报 original_blocked=1，无放行/豁免/改判/删事实入口。
7. **响应期限**：效果 response_deadline、故障 response_deadline/report_deadline/报告策略 deadline、处置请求 deadline、outbox deadline/response_deadline/next_retry_at 全部采用同一单调时钟规则（同 boot generation；到期边界 now >= deadline；boot generation 不同即失效/失败关闭；零表示无）；过期不解析/不完成、不延长新准入。
8. **错误码/原因闭集不扩**：全部新操作沿用 M0/M1/M2 闭集，以 (status, reason, diag.detail) 三元组区分；新增 fault.*/effect.*/disposal.*/outbox.* token 宏；复用 LV_E_CONSTRAINT_CHANGED（effect.shadow_stale/effect.handover_control 等声明处）、LV_E_LEASE_EXPIRED（期限/时钟基准）、LV_E_OWNER_MISMATCH（发送权/责任方）。未新增错误码或 lv_reason。
9. **自测与证据（WSL Ubuntu + native cc）**：WSL GCC 11.4.0 下 5 头独立编译 RC=0；ad hoc 头自测 M6A CONTRACT SELFTEST: PASS（静态断言 + token 字符串 + 宏一致 + 结构尺寸；**不执行任何机制**）；check-headers.sh **48 个公共头**全部 PASS（必需集合 41 仍通过；user/kernel 面隔离通过）；check-ascii.sh 146 files OK；M5 kernel/revocation.h 已 include effect.h 并在 WSL 下单独编译 RC=0；M5 自测 4 头组合编译通过（其来函）。
10. **不宣称**：不写实现/未运行 M6a 机制/未做崩溃切面/故障注入/outbox 外部发送/影子零写入实测；不关闭任何 MPS 整项或 G 门；未更新 README/harness/Makefile/contract_check；未冻结/未提交。
11. **需 lead 裁定**：M0 最小日志→完整故障事实的接线方式（D-3）；fault.h 包含 store.h/plugin/disposal.h 的分层可接受性（D-4）；plugin/disposal.h 承载外发适配 ABI 的位置（D-5）；lvmps_fault_action_from_disposition 辅助函数去留（D-7）等，见 §4。

## 1 交付物与头清单

| 文件 | 变更 | 行数 | 符号/版本 | 关键内容 |
|---|---|---:|---|---|
| include/lvmps/kernel/effect.h | **新增** | 1517 | LVMPS_EFFECT_API_VERSION=1；LVMPS_EFFECT_OPS_SYMBOL="lvmps_effect_ops_v1"；LVMPS_EFFECT_TEMPLATE_CODEC_V1=1、LVMPS_EFFECT_RECORD_CODEC_V1=1、LVMPS_EFFECT_DOMAIN_CODEC_V1=1、LVMPS_EFFECT_EVIDENCE_CODEC_V1=1 | 效果域/贡献记录/独立性证据/处置模板与逐操作记录/逆补偿调用/影子校验；lv_effect_ops 含 register_template/get_template/list_templates、create_domain/get_domain/close_domain/transfer_responsibility、begin_operation、shadow_validate、apply_effect、dispose、resolve、get/list contributions/records、put/get/list_independence_evidence、export_pending、stats |
| include/lvmps/kernel/outbox.h | **新增** | 936 | LVMPS_OUTBOX_API_VERSION=1；LVMPS_OUTBOX_OPS_SYMBOL="lvmps_outbox_ops_v1"；LVMPS_OUTBOX_RECORD_CODEC_V1=1 | 状态机 9 态 + 9 类 pending reason；记录全字段；submit/persist/arm/send/query/retry/compensate/withdraw/backfill/handover/export_pending/get/list/register_adapter/list_adapters/stats；适配器宿主、单发送权、持久意图/SENT 先行、2x2 重试策略、责任移交 |
| include/lvmps/kernel/disposal.h | **新增** | 345 | LVMPS_DISPOSAL_HOST_API_VERSION=1；LVMPS_DISPOSAL_HOST_OPS_SYMBOL="lvmps_disposal_host_ops_v1" | 处置插件宿主：绑定解析顺序/状态、默认处置、provider 解析与身份校验、retire guard、锁外调用、有界重试、响应期限、fallback + 关联事实 + 审计；handle/get_binding/stats |
| include/lvmps/kernel/fault.h | **追加**（M0 最小记录/五函数/枚举值不变） | 123→679 | LVMPS_FAULTS_API_VERSION=1；LVMPS_FAULTS_OPS_SYMBOL="lvmps_faults_ops_v1"；LVMPS_FAULT_RECORD_VERSION_M6A=2 | v2 全字段 lv_fault_fact、lv_fault_action（默认动作）、LV_FAULT_CAT_*、lv_fault_audit_record、报告策略/状态/结果、lv_faults_ops（无删除/清空/抑制）、lvmps_fault_action_from_disposition 声明 |
| include/lvmps/plugin/disposal.h | **追加**（v1 hook 布局/符号不变，纯用户面） | 96→525 | LVMPS_DISPOSAL_EXT_API_VERSION=1/LVMPS_DISPOSAL_EXT_SYMBOL="lvmps_disposal_ext_v1"；LVMPS_OUTBOX_ADAPTER_API_VERSION=1/LVMPS_OUTBOX_ADAPTER_SYMBOL="lvmps_outbox_adapter_v1" | 扩展处置 hook（全故障上下文/期限/允许动作掩码/无放行）；外发/查询/补偿适配器 lv_outbox_adapter_ops 及请求/结果、能力位、发送/查询/补偿 outcome；kernel-free 数值镜像 |

**兼容性核对**：
- fault.h：M0 的 lv_fault_phase、lv_fault_disposition、LV_FAULT_FLAG_*（低位 0–2）、lv_fault_record、lv_fault_log 与 lvmps_fault_* 五函数逐字保留；M6a 只在尾部追加。lv_fault_fact 的 flags 低 3 位与 M0 标志同值，新增位 3–8。
- plugin/disposal.h：v1 lv_disposal_path_class、lv_disposal_outcome（1–3）、lv_disposal_request、lv_disposal_result、lv_disposal_ops、lvmps_disposal_v1、LVMPS_DISPOSAL_API_VERSION=1 不变；只追加宏/新类型；新结果 flags 不复用 v1 保留位语义冲突。
- 未改动 common.h（错误码/原因/三态/ABI 1.0 不变）、abi.h、type.h、kernel/binding.h、kernel/modes.h、kernel/auth.h、kernel/gate.h、kernel/store.h、kernel/recovery.h 等。
- 自测静态断言复核：ABI 1.0、LV_E_CONSTRAINT_CHANGED=22、LV_E_DEPTH_EXCEEDED=50、LV_E_ARENA_FULL=51、M0 phase/disposition/flags、LV_RETIRE_TARGET_DISPOSAL_PROVIDER=4、LV_FINISH_*、LV_EFFECT_STATE/EXTERNAL 均不变。

## 2 契约设计要点

### 2.1 效果域、贡献记录、共享写与独立性（effect.h）

- **效果域** lv_effect_domain：domain_id、owner（实例/任务/可独立终止子任务逻辑域）、parent_owner/parent_domain_id、instance、task、execution_generation、responsible、handover_ref、state（OPEN/CLOSING/CLOSED/ISOLATED）、计数（总/未结/待定）、response_deadline、evidence。create_domain 要求 owner/instance 有效、execution_generation 非零、responsible 非空、required durability 合法（AT0 仅 CONTEXT_LOCAL）；close_domain 拒绝仍有 REGISTERED 意图的域（需先 apply/cancel），允许 APPLIED/UNKNOWN/PENDING 随域关闭保留并计数（不删除、不解析），CLOSED 不可重开；ISOLATED 禁止自动处置。transfer_responsibility 要求确认接受证据（acceptance_ref 或 takeover_evidence.len>0）与 new_control_generation > old；只移交待定/效果责任与 handover_ref，不移交授权/资源所有权/内核绑定；旧责任方失去被移交项写权。
- **贡献记录** lv_contribution_record：contribution_id（稳定、服务分配）、effect_domain_id、domain/task/instance/resource_owner、execution_generation、op、commit_ref、target_ref/target_ref_hash/target_generation/expected_version、read_set/write_set（lv_effect_blob）、version、deps[]（lv_contribution_dep: PREDECESSOR/DEPENDS_ON/SHARED_WRITE/ALIAS）、disposal_kind、boundary、effect_kind、disposal（lv_disposal_ref）、observable、responsible/handover_ref、shadow_ref、幂等 scope/dedup key、resolution/resolution_source/resolution_evidence、state、flags、record_generation（状态变更追加）、content_hash、created_at/updated_at/response_deadline。状态：REGISTERED/APPLIED/UNKNOWN/PENDING/UNDONE/COMPENSATED/CANCELLED/ISOLATED；ID 跨重试/恢复/交接稳定。
- **共享写/排他恢复权**：LV_CONTRIBUTION_FLAG_SHARED_WRITE、EXCLUSIVE_RECOVERY_RIGHT、ALIASED、TRANSFERRED、PENDING_RESPONSIBILITY、RESIDUAL、ISOLATED、QUERYABLE、IDEMPOTENT、SHADOW_REQUIRED/PASSED、EXTERNAL_EFFECT、CONTEXT_LOCAL、RESOLVED_COMMITTED/ROLLED_BACK。冻结于 begin；dispose 对 SHARED_WRITE||ALIASED 且无 EXCLUSIVE_RECOVERY_RIGHT 的界内逆返回 REFUSED、零执行、effect.shared_write_no_exclusive（M5 负责隔离/重建/拒绝）。deps 显式表达前序、依赖、共享写、别名；不按名字推断独立。
- **独立性证据** lv_independence_evidence：a/b（lv_contribution_ref）、scale（CANONICAL_BYTES/NORMALIZED_STATE/DECLARED_SET/OBSERVABLE）、status（UNKNOWN/PROVEN/NOT_PROVEN/CONFLICT）、flags（ALIAS/SHARED_WRITE/EXCLUSIVE_RECOVERY/FORWARD_COMMUTATIVE/INVERSE_A_VALID_AFTER_B/INVERSE_B_VALID_AFTER_A/UNDO_A_AFTER_B_EQUALS_B/UNDO_B_AFTER_A_EQUALS_A/LOCAL_RESULTS_UNCHANGED）、独立可读字段 shared_write/exclusive_recovery_right/alias_detected/forward_commutative/inverse_a_valid_after_b/inverse_b_valid_after_a/undo_a_after_b_equals_b/undo_b_after_a_equals_a/local_results_unchanged、tests_run（LV_INDEPENDENCE_TEST_*，含 REQUIRED 集合）、first_diff_a/b、observer、basis_ref、evidence。M5 可经 put/get/list_independence_evidence 存取或自行保存；M5 负责策略（默认拒绝/隔离）与四栏报告；证据不是授权。
- **效果服务 ops**：lvmps_effect_ops_v1 提供注册/域/begin/shadow/apply/dispose/resolve/查询/独立性证据/export_pending/stats；export_pending 产出 lv_pending_item（recovery.h），action=0、pending/skipped 不视为完成。

### 2.2 处置模板、逐操作记录、逆/补偿与影子校验（effect.h）

- **模板** lv_disposal_template：调用方分配稳定 template_id/template_version、服务计算 content_hash；disposal_kind、boundary、reversibility、effect_kind（STATE/EXTERNAL；NONE 拒绝）、target_type、target_domain、queryable、idempotent、idempotency_scope、shadow_required、impact、responsible、entry（kind/path_class/api_version/entry_ref/entry_ref_hash/provider_id_hash/provider_version）。一致性规则：IN_BOUND ⇔ INVERSE + VERIFIED_INVERSE + shadow_required=1；OUT_OF_BOUND ⇔ COMPENSATION + FORWARD_COMPENSATION；EXTERNAL 必须 OUT_OF_BOUND；同 (id,version) 同内容幂等、异内容 template_conflict，不可覆盖；变更须新版本。EXTERNAL_FORWARD 标志要求界外补偿经受治理 outbox/授权路径。
- **逐操作记录** lv_disposal_record：record_id/record_generation/contribution_id、op、template_*、entry（持久化独立入口身份，不存函数指针）、目标/版本、baseline（界内规范前像）、compensation（界外补偿参数）、canonical_input、recovery_version、responsible、幂等 scope/dedup、shadow_ref/evidence、handover_ref、disposal_evidence、状态 REGISTERED/SHADOW_VALIDATED/APPLIED/DISPOSING/DISPOSED/PENDING/CANCELLED/ISOLATED、content_hash。begin_operation 同时分配贡献与记录 id，先持久化（AT0 仅显式 CONTEXT_LOCAL；EXTERNAL/OUT_OF_BOUND 要求 AT2+）；持久失败不发放可用 id、不得 apply；模板/记录/贡献在进程重启后由同 (id,version) 再注册恢复可用入口；入口不可解析时 dispose 失败关闭并保持待定，不声称逆已执行。
- **apply**：apply_effect 记录 gate 真实 outcome + postcondition（NOT_CHECKED/VERIFIED/FAILED）+ residual；界内必须提供与贡献/目标/版本绑定的通过影子 shadow_ref；NOT_PERFORMED+已知无效果→CANCELLED；PERFORMED→APPLIED（后置失败/部分仍 APPLIED + residual/pending，记录不丢）；UNKNOWN→UNKNOWN；重复同结果幂等、异结果冲突；结果持久化失败不报 APPLIED（调用方按 UNKNOWN 保留责任）。
- **影子校验**：lv_shadow_probe（isolate/apply_forward/snapshot/compare/fingerprint_unbound/release）+ lv_shadow_request/result；steps_done 九步位图（LV_SHADOW_STEP_*，REQUIRED_SHADOW=0x7F、REQUIRED_ALL=0x1FF）；passed=1 仅当 1–7 步完成、real_writes==0、逆可调用、基线匹配、未声明区指纹不变；真实写入非零直接失败（REAL_WRITES_NONZERO）；目标/版本/记录在试跑后变化→STALE；影子失败零真实写入、不得 apply。
- **dispose**：仅 APPLIED 或 resolve(COMMITTED) 可处置；要求 requester_id_hash 非零、非 ISOLATED、非 SHARED_WRITE/ALIASED 无排他恢复权、未过期、责任匹配（已移交需新责任人）；先持久 DISPOSING 再锁外调用入口；UNDONE/COMPENSATED 需 postcondition/规范字节验证；REFUSED/SKIPPED 零执行；PARTIAL/UNKNOWN/DEFERRED/FAILED 保留 pending/residual；DISPOSING/PENDING 再次 dispose 拒绝（无盲重试），仅 resolve 外部证据可解锁；成功逆不重复（ALREADY_DONE）。结果含 flags 便于 M5 映射四栏：VERIFIED/RESIDUAL/REFUSED/SKIPPED/ALREADY_DONE/SHARED_WRITE_BLOCKED/NOT_RESPONSIBLE/ISOLATED_DOMAIN/DEADLINE_EXPIRED/ENTRY_UNAVAILABLE/NOT_PERSISTED/EXTERNAL_FORWARD。
- **resolve**：批量回填，整批先校验（未知贡献/op/执行代/目标/期望版本不匹配→整批零变更）；COMMITTED 使 UNKNOWN/PENDING 成为 APPLIED（可继续处置）；ROLLED_BACK 使贡献成为 UNDONE/COMPENSATED 并保留“已发生且已补偿”语义，绝不设 CANCELLED；一致重复幂等；冲突隔离并保留先前 resolution/evidence，整体返回 LV_E_TYPE_MISMATCH/VERSION_MISMATCH（effect.resolve_conflict）；UNKNOWN 回填拒绝。

### 2.3 outbox 状态机与外部适配（outbox.h + plugin/disposal.h）

- **状态机**：INTENT(1)/ARMED(2)/SENT(3)/CONFIRMED(4)/UNKNOWN(5)/PENDING(6)/RESOLVED(7)/NOT_SENT(8)/WITHDRAWN(9)；9 类 lv_outbox_pending_reason（NONE/QUERY_UNRESOLVED/NON_IDEMPOTENT/CONFLICT/ADAPTER_UNAVAILABLE/STORAGE_DEGRADED/RESPONSIBILITY/EXTERNAL_UNKNOWN/DEADLINE_EXCEEDED/OTHER）。转移规则见头注释：无持久意图不得 SENT；无回执/查询证据不得 CONFIRMED；未知/查询不可达/非幂等不可查/冲突→UNKNOWN/PENDING；NOT_SENT 仅在有证据表明无外部效果时使用；CONFIRMED/RESOLVED/WITHDRAWN 终态；重试终态幂等不发送。
- **记录** lv_outbox_record：record_id/generation、op、contribution_id、fault_id（仅外报）、域/task/instance/执行代、目标/期望版本、payload（≤1 MiB，digest/len/codec）、输入版本、幂等 scope/dedup、idempotent/queryable、处置/补偿引用、auth_ref、responsible/handover_ref、适配器 id/hash/version/caps、resolution、attempts/max_attempts、冲突隔离、send_claim_owner/id、external_ref、receipt/evidence、last_status/last_reason、next_retry_at/deadline/response_deadline、created_at/updated_at、耐久/persisted、record_digest。
- **submit**：ALLOWED_EFFECT（或 FAULT_REPORT）+ auth_ref 非零 + contribution_id/fault_id 一致；BLOCKED_ATTEMPT 或缺少允许/授权引用直接拒绝（outbox.blocked_not_allowed/not_allowed/not_authorized）且**零记录、零外部效果**；同 op 同内容幂等、异内容 op_conflict；required durability 仅 AT1/AT2；持久失败 → 记录保留 INTENT + NOT_PERSISTED/persisted=0 + 错误，不发送，需 persist 成功。
- **arm/send**：arm 要求持久意图、INTENT 或 NOT_SENT、execution_generation 非零；持有 claim 后另一代不可 arm/send（send_claimed）；send 要求 ARMED + 匹配 claim；先持久 SENT 再调用适配器；适配器不可用→PENDING(ADAPTER_UNAVAILABLE)/NOT_SENT + 故障事实，不发送；结果映射：NOT_CONNECTED/NOT_SENT 或 FAILED+NO_EFFECT_GUARANTEED→NOT_SENT；ACCEPTED→SENT（EXTERNAL_ACCEPTED）；EXECUTED+RECEIPT_VERIFIED→CONFIRMED；EXECUTED 无回执→SENT；UNKNOWN/FAILED 无保证/超时→UNKNOWN；结果持久化失败→UNKNOWN/persisted=0，不报完成。
- **query**：只读；COMPLETED+evidence→CONFIRMED；NOT_HAPPENED+evidence→NOT_SENT（QUERY_PROVEN_NOT_HAPPENED）；PARTIAL/INDETERMINATE/EVIDENCE_UNAVAILABLE→PENDING（不解析、不重发）；查询适配器缺失/失败→query_unavailable，证据缺失不等于“未发生”。
- **retry**：终态幂等不发送；NOT_SENT 或 PENDING(ADAPTER_UNAVAILABLE, send_attempted=0) 可在 auth_ref 非零、次数未耗尽、未过 deadline 时重放；SENT/UNKNOWN/PENDING：可查则先查（查询不可用→保持 pending、不重放；COMPLETED→CONFIRMED 不重放；NOT_HAPPENED+证据→NOT_SENT 后可重放；PARTIAL/INDETERMINATE→pending、不重放）；不可查：仅 idempotent + 非空 scope + 非空 dedup key + 新 auth_ref 允许幂等范围重放，否则 blind_retry_disallowed；新 op id 不继承旧幂等范围；超过 deadline→deadline_expired；次数耗尽→retry_exhausted。
- **compensate**：仅 CONFIRMED 或 RESOLVED(COMMITTED)（已确认发生）且 auth_ref 非零、责任方匹配；调用适配器补偿；COMPENSATED+VERIFIED→RESOLVED(ROLLED_BACK) + RESOLVED_BY_COMPENSATION（“已发生且已补偿”，非“未发生”）；未知/失败→pending/保留；未确认发生→compensate_not_applied。
- **backfill**：批量；整批先校验（未知 op/目标/版本/记录、记录已终态冲突等）；COMMITTED 从 SENT/UNKNOWN/PENDING→RESOLVED(COMMITTED)；ROLLED_BACK→RESOLVED(ROLLED_BACK)；CONFIRMED+COMMITTED 幂等；CONFIRMED+ROLLED_BACK/NOT_SENT/WITHDRAWN+任何回填 冲突隔离；一致重复幂等；冲突保留先前状态/resolution 并报 backfill_conflict；UNKNOWN 拒绝。
- **withdraw**：仅 INTENT/ARMED/NOT_SENT→WITHDRAWN（释放 claim）；SENT+ 拒绝 withdraw_after_send（已交付消息不可撤回，只能查询/补偿）；重复 withdrawal 幂等。
- **handover**：old_responsible 匹配、确认接受证据、new_control_generation > old；选择显式 ops 或 scope 内待定/未知记录；未知 op 整批拒绝；向选中记录写 responsible/handover_ref/RESPONSIBILITY_TRANSFERRED，状态不变；旧方失去 arm/send/retry/compensate/backfill/withdraw 权（not_responsible）；持久化失败保持旧责任；不移交授权/资源/内核绑定。
- **export_pending**：默认输出 SENT/UNKNOWN/PENDING（可选含 INTENT/ARMED）；映射 lv_pending_item（op/task/exec gen/block reason/resolution/target/expected/disposition ref/responsible/evidence/handover_ref/deadline 文本；action=0、next_responsible=NULL 由恢复填）；不把跳过/待定当完成。M6b 恢复可按 op id 合并；一致重复幂等、冲突隔离。
- **适配器 ABI**（plugin/disposal.h）：lv_outbox_adapter_ops（api_version/struct_size/flags/path_class/version/caps/id/id_hash/ctx/send/query/compensate）；lv_outbox_adapter_send_request/result、query_request/result、compensate_request/result；lv_outbox_send_outcome（NOT_CONNECTED/NOT_SENT/ACCEPTED/EXECUTED/UNKNOWN/FAILED）、lv_outbox_query_outcome（与 lv_probe_outcome 数值一致）、lv_outbox_compensate_outcome；结果 flags（NO_EFFECT_GUARANTEED/RECEIPT_VERIFIED/RETRYABLE/PARTIAL/RESIDUAL/EXTERNAL_REF/VERIFIED/NO_CHANGE 等）。适配器不授权、不宣称 exactly-once、不持 outbox 锁、必须在 deadline/budget 内；失败/未知由 host 映射为 pending/unknown，不丢记录。
- **适配器注册**：register_adapter 校验 API/id/hash/version/caps/path_class/callbacks；用户适配器需 load_id/cell + retire guard（LV_RETIRE_TARGET_PLUGIN），builtin 可 BUILTIN 标志；重复 (id_hash,version) 拒绝；unregister 释放 hold；缺失/卸载→adapter_unavailable→pending/unknown。

### 2.4 完整故障事实、默认处置、报告/审计与响应期限（fault.h）

- **v2 事实** lv_fault_fact：fault_id（服务分配、单调不复用）、related_fault_id、boot_generation、subject/domain/task/execution_generation、op/commit_ref、mode/phase/reason/category/effect_state、default_action/actual_action/fallback_used、boundary_ref/rule_ref/type_id/type_version/type_content_hash/checker_id_hash/checker_version/checker_flags/constraint_view_id/constraint_version/auth_ref/effect_ref/disposal_ref/outbox_ref/pending_ref、affected_inflight/outbox/pending、disposition_plugin_id_hash/version/path/api、report_state/durability/required/op、occurred_at/wall、response_deadline/report_deadline、component_id_hash/version、evidence（复制）、detail（复制、有界）、detail_hash。fault_id/boot_generation/时间由服务赋值；事实不可变。
- **阶段/生效一致性**：BLOCKED→NO、EFFECTIVE/BYPASS→OCCURRED、UNKNOWN→UNKNOWN；EFFECTIVE/BYPASS 绝不可记为普通阻断；BLOCKED 不可记已生效。
- **默认动作** lv_fault_action（NONE/BLOCK/TERMINATE/ISOLATE/REPORT/RECOVER/REBUILD/PENDING/HANDOVER/FAIL_CLOSED；无 allow/exempt）：按 category + mode + phase 从内核默认表选择；default_action 非 NONE 且与阶段相容；actual_action 为 NONE（待处置）或有效动作；fallback_used=1 时 actual_action==default_action 且 flags 置位；default_action 对 EFFECTIVE/BYPASS 不得仅为 BLOCK；用户类别/未知类别一律 fail-closed（BLOCK/ISOLATE/PENDING）。lvmps_faults_default_action 纯查询。
- **默认动作表摘要**（完整见头注释）：BLOCKED：CHECK_REJECT/AUTH_DENY/CONSTRAINT/MODE_VIOLATION→BLOCK；AUTH_UNAVAILABLE/CHECKER_UNAVAILABLE/STORAGE_DEGRADED→FAIL_CLOSED；DISPOSAL_PLUGIN_FAILED→BLOCK；KERNEL_COMPONENT/METAPROCESS→RECOVER/REBUILD；LIFECYCLE/HANDOVER→TERMINATE/PENDING；未知/用户→BLOCK。EFFECTIVE/BYPASS：ISOLATE（必配报告/待定）；KERNEL_COMPONENT→RECOVER/REBUILD；未知/用户→ISOLATE。UNKNOWN：PENDING；KERNEL_COMPONENT→RECOVER/REBUILD；STORAGE_DEGRADED/OUTBOX_UNAVAILABLE→PENDING。
- **分类位** LV_FAULT_CAT_*：bits 0–15 内核（CHECK_REJECT/AUTH_DENY/AUTH_UNAVAILABLE/CHECKER_UNAVAILABLE/CONSTRAINT/MODE_VIOLATION/BYPASS/EFFECT_UNKNOWN/DISPOSAL_PLUGIN_FAILED/OUTBOX_UNAVAILABLE/STORAGE_DEGRADED/LIFECYCLE/HANDOVER/KERNEL_COMPONENT/METAPROCESS/EXTERNAL_PENDING）；bits 16–31 用户；非零、仅已定义位。
- **audit** lv_fault_audit_record：audit_id/fault_id/sequence/kind（DETECTED/DEFAULT_DISPOSITION/PLUGIN_ATTEMPT/PLUGIN_RESULT/PLUGIN_FAILED/FALLBACK_DEFAULT/REPORT_QUEUED/PERSISTED/UNRECORDED/FAILED/EXTERNAL_QUEUED/EXTERNAL_RESULT/EVIDENCE_ADDED/RESOLVED）、action/outcome/plugin/attempts/fallback/report state+durability/persisted/outbox/report op、op/subject/time/evidence/source/detail/diag；只追加，不改事实。
- **报告策略/状态**：lv_fault_report_policy（required_durability、batch_limit、max_pending、max_retries、reserved_slots、deadline、flags）；lv_fault_report_state（QUEUED/PERSISTED/UNRECORDED/FAILED/EXTERNAL_*）；emit 先追加内存事实/审计，再尽力本地持久化至 journal LV_LOG_KIND_FAULT；存储缺失/不可用/耐久不足/写失败→UNRECORDED/FAILED + REPORT_UNRECORDED 标志/审计，**不声称已报告**；flush_reports 仅把 COMPLETED 且达到等级的计入 persisted，否则返回 LV_E_NOT_READY/fault.report_unrecorded 且 persisted=0；事实表满→LV_E_ARENA_FULL 且不记录（调用方视为未记录、失败关闭）；审计表预留槽位（配置 max_audits）以保证 fallback 事实/审计仍可落盘。
- **外部上报**：仅经 outbox+授权（outbox LV_OUTBOX_SUBMIT_FLAG_FAULT_REPORT + fault_id + auth_ref）；LV_FAULT_FACT_FLAG_EXTERNAL_REPORT_QUEUED/审计/状态记录外部交接；外部结果（未知/确认）由 outbox 回写审计，不改事实、不把未知当已报告。
- **M0 ingest_minimal**：按 fault_id 幂等导入未见的 M0 最小记录为 MINIMAL_PROJECTION 事实（由 phase/reason 推导类别/动作/effect_state；M0 缺失的 ref/边界/组件字段为 0；detail 标注投影）；绝不覆盖/删除既有事实，不冒充全字段。
- **响应期限**：response_deadline/report_deadline/policy deadline；同 boot generation、now >= deadline；boot generation 不同→失效（禁止新插件工作、默认+审计，事实保留）；期限不解析/不完成；过期报告标记 FAILED/UNRECORDED，不声称完成。
- **lvmps_fault_action_from_disposition**：M0 lv_fault_disposition→lv_fault_action 纯映射辅助（声明）；实现由 M6a lane 落地；若 lead 不希望新增函数可在冻结前移除（D-7）。

### 2.5 处置插件宿主（disposal.h + plugin/disposal.h）

- **解析**：fault_id 必须存在（否则 fault_unknown，零插件调用）；binding_key.scope != 0 用显式键，否则 KERNEL_COMPONENT 事实仅查 KERNEL_COMPONENT，其他按 CELL→COMPONENT（component_id_hash != 0）→DOMAIN（root domain instance）；首个存在记录停止；store.get_binding(DISPOSAL_BINDING, key, NULL, now, ...) + lv_binding_validate。
- **状态处理**：ACTIVE+KERNEL_DEFAULT→默认+EXPLICIT_DEFAULT；ACTIVE+PLUGIN→插件路径；ABSENT→默认+BINDING_ABSENT（无 follow-up 事实，因为无绑定插件）；CORRUPT/EXPIRED/REVOKED→默认+对应标志；存储不可用→默认+BINDING_UNAVAILABLE；以上默认处置均记审计（DEFAULT_DISPOSITION/FALLBACK_DEFAULT），不把默认当“无故障/完成”。
- **插件路径**：resolve_provider(binding) 返回 v1/ext ops + load_id/cell；校验 plugin_id_hash/version/api_version/path_class/categories 与绑定一致；用 ops->plugin_id 构造 retire guard 目标（DISPOSAL_PROVIDER + provider_id/hash/version + load_id + cell），holder=fault.subject；config.retire==NULL 或 guard 失败→GUARD_UNAVAILABLE fallback + 关联事实；provider 缺失/不匹配→PROVIDER_UNAVAILABLE/MISMATCH fallback + 关联事实。
- **期限**：有效 deadline = request.deadline → fact.response_deadline → now+config.default_timeout_ns；全零→deadline_missing（参数错误）；启动前 now>=deadline 或 boot generation 不一致→不调插件，默认+TIMEOUT+关联事实；返回后检查时钟，超过 deadline 视为超时（默认 fallback + 关联事实）；不抢占阻塞中的进程内回调（插件须自限；外部/慢插件属慢路径，M8 可隔离）。
- **调用**：锁外，优先 ext hook 否则 v1；ext 请求含完整事实上下文字段、default_containment_applied=1、deadline/now、budget、evidence；v1 请求用原字段（op/subject/mode/phase/reason/categories/fault_ref/commit_ref/evidence/detail/budget_steps），fault_ref=fault_id；无递归（重入→reentrant 拒绝/失败）；允许结果：HANDLED（可带 LVMPS_DISPOSAL_ACTION_* 允许动作：REPORT/ISOLATE/TERMINATE/PENDING/HANDOVER；默认 containment 仍在；非法/allow-like 动作→失败）、DEFERRED（未完成、责任保留、不递归重试）、FAILED（fallback+关联事实）。v1 无 action 字段时 actual_action=default_action + 插件身份/结果审计。
- **重试**：仅 FAILED + RESULT_FLAG_RETRYABLE 且 attempt 未达 min(request.max_attempts 或 provider.max_retries+1, config.max_attempts_cap)；每次 attempt 前检查 deadline；不重试 HANDLED/DEFERRED；无递归/无无限重试；耗尽→RETRY_EXHAUSTED + fallback。
- **关联事实**：发 DISPOSAL_PLUGIN_FAILED 事实（related_fault_id=原事实、fallback_used=1、actual_action=default_action、插件 id/version、phase/effect_state 与原事实一致、default_action 按类别/阶段、evidence）；记录成功 FOLLOWUP_RECORDED + id；失败→FOLLOWUP_UNRECORDED + LV_E_ARENA_FULL/FAULT_LOG_FULL 或 LV_E_NOT_READY，不谎报已记录。
- **结果**：binding_state/kind、default_action/actual_action、outcome、fallback_used/timed_out/attempts/default_applied/original_blocked=1、fault_id/followup_fault_id、binding_hash/generation、provider_*、deadline/now/elapsed、evidence/diag、flags；无“允许/解除阻断”结果。get_binding 只读观测；stats 计数。
- **plugin/disposal.h 扩展**：lv_disposal_ext_ops（lvmps_disposal_ext_v1；dispose_ext；plugin_id/id_hash/version/path_class/categories/max_retries；struct_size）；lv_disposal_ext_request/result；LVMPS_DISPOSAL_ACTION_*（数值镜像 lv_fault_action；PLUGIN_ALLOWED_MASK=REPORT|ISOLATE|TERMINATE|PENDING|HANDOVER）；LVMPS_DISPOSAL_CATEGORY_*/phase/effect 数值镜像（kernel-free，自测静态断言校验一致）；v1 结果 flags RETRYABLE/RESIDUAL/ACTION_APPLIED。

### 2.6 与 M5/M6b/M4/M3/M7 边界

| 对接方 | 接口 | 约定 | 状态 |
|---|---|---|---|
| M5 撤销/独立性 | kernel/revocation.h；effect.h | lead 终裁：M6a 唯一权威定义 effect 数据模型；M5 include effect.h，不重定义；M5 负责依赖/视图/撤销单位/策略/四栏报告/共享写隔离重建/跨域补偿协调；M5 可调用 effect 查询与 dispose/resolve、put/get/list_independence_evidence、export_pending；M6a 不 include M5 头 | **已落盘对齐**：M5 revocation.h（834 行）已 include effect.h；WSL 下单独编译 RC=0；M5 来函确认 4 头组合编译通过、映射与校验策略；M5 的补偿 ABI 用 lv_compensation_*/lv_dependency_*，与 lv_outbox_adapter_* 不重名、不互 include |
| M6b 存储/恢复 | store.h、recovery.h | outbox/effect/fault 通过 lv_store_ops（journal/object）持久化，记录 required/achieved durability，非持久不冒充完成；export_pending 产出 lv_pending_item；binding 用 store.get_binding(DISPOSAL_BINDING)（恢复按锚点）；ingest_minimal 消费 M0 log；恢复/待定账合并按 op id；恢复不发送/不执行逆补偿 | 头已对齐（include 无环）；未联调/未实现 |
| M4 授权/模式/绑定 | binding.h、retire.h、auth.h | 复用 lv_binding_record/lv_binding_state/lv_binding_validate/lv_binding_key、LV_RETIRE_TARGET_DISPOSAL_PROVIDER、LV_RETIRE_TARGET_PLUGIN；处置插件 provider 绑定/身份校验/失败关闭；auth.h 的 response_deadline 语义与 M6a 期限一致（同 boot generation、now>=deadline、不延长新准入） | 头已对齐；未联调 |
| M3 交接/生命周期/retire | retire.h、lifecycle/handover | 只使用 retire guard hold/release；域死亡/退役/交接时由调用方/恢复把待定转 lv_pending_item；transfer_responsibility/handover 仅移交责任与接管证据，不驱动 M3 状态机、不移交授权/资源 | 头已对齐；M3 残留→pending 映射由调用方/实现接线 |
| M7 Python 桥 | plugin/disposal.h | v1 disposal hook 布局不变，Python 现有 v1 处置插件可被宿主调用；扩展 hook 与 outbox adapter 为可选导出符号（可在 M7/M6a 实现期接入）；语言/角色不豁免约束/授权/失败关闭 | v1 兼容；ext/adapter 接入未实现 |
| M0/M1 固定点/门/最小故障 | gate.h、fault.h、cell.h | M0 最小故障日志与五函数不变；M6a 全字段事实/报告/审计/默认动作/宿主在 kplug.faults；gate 仍写 M0 log；ingest_minimal 提供有损桥接（D-3） | 头已对齐；全字段接线待 D-3 |
| M9 验证 | T5 MPS-07/08/15/38/52/53/54 | 可观察面：贡献全字段/ID 稳定/独立性证据/dispose 拒绝与结果；影子实写=0/失败零写；outbox 状态/回执/待定/重试策略/被阻断不入/责任移交；故障全字段/审计/不可删/默认回退/期限；处置绑定状态/默认与缺失区分；非持久不完成 | 待 verifier 探针落地；本任务不宣称通过 |

## 3 错误映射摘要

完整表见各头注释与 LVMPS_*_DETAIL_* token 宏。要点：
- **fault.h**：fault.args（E_INTERNAL）、fault.capacity（E_ARENA_FULL）、fault.unknown（E_STALE_HANDLE）、fault.report_unrecorded（E_NOT_READY，事实仍记录但报告未达耐久）、fault.not_ready；emit 事实表满返回 E_ARENA_FULL 且不记录；报告失败绝不 LV_OK 且 persisted=0。
- **effect.h**：effect.args/capacity；template_missing（E_OUT_OF_SCOPE/MISSING_COVERAGE）、template_conflict（E_TYPE_MISMATCH/VERSION_MISMATCH）；boundary_mismatch/entry_unavailable/baseline_missing/compensation_missing（E_OUT_OF_SCOPE/OUT_OF_SCOPE）；domain_missing（E_STALE_HANDLE）、domain_closed（E_DRAINING）、domain_state（E_DESTROYED）；record_missing（E_STALE_HANDLE）、record_exists（E_NOT_READY/幂等）、record_conflict（E_TYPE_MISMATCH）；shadow_required/missing（E_NOT_READY）、shadow_stale（E_CONSTRAINT_CHANGED）、shadow_failed/writes/inverse/baseline/unbound（E_OUT_OF_SCOPE/E_UNJUDGED）；state/pending_no_retry（E_NOT_READY）、shared_write_no_exclusive（E_OUT_OF_SCOPE）、not_responsible（E_OWNER_MISMATCH）、isolated（E_OUT_OF_SCOPE）、deadline_expired（E_LEASE_EXPIRED）、not_persisted/durability_insufficient（E_NOT_READY/UNKNOWN_OUTCOME）、resolve_unknown（E_OUT_OF_SCOPE/E_STALE_HANDLE）、resolve_conflict（E_TYPE_MISMATCH/VERSION_MISMATCH）、handover_*（E_NOT_READY/E_OUT_OF_SCOPE/E_CONSTRAINT_CHANGED）、evidence_missing/conflict。
- **outbox.h**：outbox.args/capacity/durability_insufficient/not_persisted/storage；blocked_not_allowed/not_allowed/not_authorized（E_OUT_OF_SCOPE）；op_conflict（E_TYPE_MISMATCH）；unknown（E_STALE_HANDLE）；state/withdraw_after_send/compensate_not_applied/retry_exhausted（E_NOT_READY）；send_claimed/not_responsible/responsibility（E_OWNER_MISMATCH）；adapter_unavailable/mismatch/failed/timeout（E_NOT_READY/UNKNOWN_OUTCOME）；query_unavailable/query_unresolved（E_NOT_READY/UNKNOWN_OUTCOME）；blind_retry_disallowed（E_OUT_OF_SCOPE）；deadline_expired（E_LEASE_EXPIRED）；backfill_unknown（E_OUT_OF_SCOPE/E_STALE_HANDLE）、backfill_conflict/conflict（E_TYPE_MISMATCH/VERSION_MISMATCH）；handover_unconfirmed（E_NOT_READY）、handover_control（E_CONSTRAINT_CHANGED）、handover_unknown_op（E_OUT_OF_SCOPE）、handover_state（E_NOT_READY）；fault_unknown（E_STALE_HANDLE）、fault_unrecorded（E_ARENA_FULL）。
- **disposal.h**：disposal.args、fault_unknown（E_STALE_HANDLE）、deadline_missing、provider_unavailable（E_NOT_READY，fallback）、provider_mismatch（E_OUT_OF_SCOPE，fallback）、guard_unavailable、plugin_failed/plugin_timeout（E_NOT_READY，fallback）、followup_unrecorded（E_ARENA_FULL/FAULT_LOG_FULL）、capacity、reentrant（E_NOT_READY）；缺失/损坏/过期/撤销绑定与显式默认→默认路径通常 LV_OK + default_applied=1 + 状态标志（非插件失败），具体见头注释。

## 4 待 lead 审核/裁定事项（建议默认）

| 编号 | 事项 | 当前契约/建议 | 影响 |
|---|---|---|---|
| D-1 | M5/M6a 效果数据模型归属 | lead 2026-12-19 终裁：M6a kernel/effect.h 唯一权威；M5 include effect.h、不重定义；M6a 不 include M5 头 | 已按裁定落盘；M5 revocation.h 编译通过 |
| D-2 | kplug 归属与符号 | lvmps_effect_ops_v1→kplug.effects；lvmps_outbox_ops_v1→kplug.outbox；lvmps_faults_ops_v1 与 lvmps_disposal_host_ops_v1 均由 kplug.faults 导出；lvmps_disposal_ext_v1 为用户处置插件可选导出；lvmps_outbox_adapter_v1 为用户适配器导出 | M1 初材 7 项不含 M6a；装载/装配由 M3/M6c/后续实现接线 |
| D-3 | **M0 最小故障日志→M6a 全字段事实的接线** | M0 gate 仍写 lv_fault_log；M6a 全字段事实由 effect/outbox/处置宿主等 M6a 路径直接 emit；ingest_minimal 只做带 MINIMAL_PROJECTION 的有损投影（ref 等为 0，不冒充全字段）。建议：要么 M6a 实现期给 M0 fault_log 增加可选 observer（需要动 M0 实现，超出本头写区），要么部署让调用方对 gate 拒绝补发全字段事实；请在 M6a 实现前裁定，确保 MPS-52 “全字段”证据完整 | MPS-52 阻塞项；当前头不声称 gate 路径全字段 |
| D-4 | fault.h include store.h 与 plugin/disposal.h | 复用 lv_at_level/lv_store_outcome/lv_store_ops 与 lv_disposal_outcome，避免重复枚举；代价是 gate.h（include fault.h）传递包含 M6b/M4 头。check-headers 已通过 | 若 lead 要求 M0 头保持极简，可在冻结前改为前向声明+自持耐久常量（不推荐重复枚举） |
| D-5 | outbox 外发适配 ABI 放在 plugin/disposal.h | 任务写区仅允许追加 plugin/disposal.h；外发/查询/补偿适配属用户面，与处置 hook 同文件但分区清晰；M5 的跨域补偿 ABI 在其 plugin/dependencies.h，用 lv_compensation_*，不重名、不互相 include | 若要求独立 plugin/outbox.h，需扩大写区并另立契约变更 |
| D-6 | 处置插件对 EFFECTIVE/BYPASS/UNKNOWN 的调用 | 仅在该事实已记录且内核默认 containment 已施加后调用；插件可在允许动作内追加/替换 post-block 行为，但不得把旁路/已生效改记为正常阻断、不得声称无效果或继续操作；默认动作表对 bypass/unknown 仍为 ISOLATE/PENDING + 报告 | 对齐 D13 “只在阻断后/旁路按严重事件”的边界；请确认“默认 containment 先于插件”表述 |
| D-7 | lvmps_fault_action_from_disposition 辅助函数 | 纯映射，便于 M0 最小 disposition 迁移/投影；需实现；如 lead 不想扩函数面，冻结前删除声明 | 小；不影响其他类型 |
| D-8 | 处置模板 id/版本与效果记录 id 分配 | 模板 (template_id,template_version) 由调用方分配、稳定、不可变（幂等/冲突）；效果 domain_id/contribution_id/disposal_record_id/evidence_id 由服务分配；AT0 仅 CONTEXT_LOCAL；EXTERNAL/OUT_OF_BOUND 要求 AT2+ | 影响崩溃后模板再解析与 MPS-08 载体保证；请确认 |
| D-9 | outbox 耐久等级与 persist | outbox 仅接受 AT1/AT2（拒绝 AT0）；submit 持久化失败保留 INTENT+NOT_PERSISTED+persisted=0 并返回错误，不发送；persist 可重试持久化；发送前持久 SENT；结果持久失败退回 UNKNOWN/不报完成 | 对齐 D13 “持久意图与发送分离/不一致不冒充完成” |
| D-10 | 逆/补偿与待定的无盲重试 | dispose 对 PENDING/DISPOSING 拒绝再次执行，仅 resolve 外部证据可解锁；SHARED_WRITE||ALIASED 无排他恢复权拒绝；ROLLED_BACK 表示已发生且已补偿，绝不设 CANCELLED；CANCELLED 仅已知无效果（NOT_PERFORMED/显式取消） | MPS-08/38/15 负例基础；请确认 |
| D-11 | 响应期限语义 | 同 boot generation；now >= deadline 到期；boot generation 不同即基准失效（不调插件/不新重试/不完成）；零=无；期限不解析/不完成/不延长新准入；报告/处置/outbox 统一 | 与 auth.h response_deadline 对齐；跨进程时钟由 M8/控制面保证 |
| D-12 | README/harness/检查面更新 | 本任务未改 README/harness/Makefile/contract_check；当前公共头 48 个（既有 41 + M5 4 + M6a 3，另含 M5 头共 48；含 M6a 新增 3）；必需集合仍为 41；check-headers/check-ascii 已覆盖新头。需 lead 指派更新 include/lvmps/README.md（头数/摘要/变更登记 L0-13+）、tests/v111/harness/{check-headers.sh,contract_check.c,README.md} 与测试入口 | 文档/检查一致性；不阻塞头冻结 |
| D-13 | 规范编码（codec）归属 | effect 模板/记录/贡献/证据、outbox 记录/待定 payload 的规范字节由 M6a 实现固定并文档化，版本常量已给（*_CODEC_V1）；本头只定义字段/哈希/不变量与错误映射；verifier 可经公开字段/ops 独立观察与复算 FNV 摘要 | 若要求公开规范字节布局，需在头中补布局（工作量较大）；建议按 M6b D-3 先例由实现版本化并登记 |

## 5 自测与证据（WSL Ubuntu + native cc，2026-12-19）

环境：WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2），GCC 11.4.0；仓库 /mnt/c/Users/xingg/Desktop/lv-MPS；Windows 侧 cc 同步自测。临时自测源码 C:/Users/xingg/AppData/Local/Temp/m6a-selftest.c（**未入库**，按任务“头自测 ad hoc cc”）。

| # | 命令 | 结果 |
|---:|---|---|
| 1 | 5 头逐个独立编译：cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only -x c include/lvmps/kernel/<h>（fault/effect/disposal/outbox + plugin/disposal） | 全部 RC=0，无警告（WSL 与 native 均通过） |
| 2 | cc ... -Iinclude m6a-selftest.c -o ... && run（WSL GCC 11.4.0） | M6A CONTRACT SELFTEST: PASS，RC=0 |
| 3 | bash tests/v111/harness/check-headers.sh（WSL） | [headers] PASS: 48 public headers compile standalone (C17, -Werror); required set (41) present; user/kernel surface separated，RC=0 |
| 4 | bash scripts/check-ascii.sh（WSL） | OK ascii: 146 files，RC=0 |
| 5 | gcc ... -fsyntax-only -x c include/lvmps/kernel/revocation.h（M5 头；include effect.h） | RC=0（M5/M6a 接口联编通过） |
| 6 | 原生 cc 自测 | M6A CONTRACT SELFTEST: PASS，RC=0（仅头/宏/布局；不作 Linux 验收） |

**自测内容**（不执行任何机制，不链接实现）：包含五个头；编译期断言 ABI 1.0/错误码 22/50/51/M0 phase/disposition/flags/M0 证据上界；M6a 动作/分类/effect_state/report/audit 值；plugin/disposal.h 的 kernel-free 相位/类别/动作/effect 数值镜像与 LV_FAULT_* 一致；LV_DISPOSAL_ACTION_PLUGIN_ALLOWED_MASK 不含 allow/block/fail_closed/recover/rebuild；effect 边界/处置类型/状态/影子九步/独立性/域/标志；outbox 9 态/9 类 pending reason/query outcome 与 LV_PROBE_* 数值一致/send/compensate 枚举/过滤/retire 目标不变；disposal host 标志；token 字符串（fault/effect/disposal/outbox 共 50+ 项）与头文件一致；掩码不重叠；结构尺寸打印：fault_fact=512、audit=296、effect_domain=280、template=240、contribution=608、disposal_record=584、independence=272；outbox_record=608、outbox_submit=368、outbox_send_result=720、effect_ops=200、outbox_ops=168、disposal_host_ops=56、disposal_ext_ops=64、outbox_adapter_ops=80（同 GCC/架构下稳定；跨编译器不作线格式）。

**未改动核对**：仅写上述 5 头 + 本报告；未编辑 README、harness、Makefile、scripts、其他头、旧树、external/、D13/提案；未 commit/push/reset/checkout。git status 显示 include/ 整体未跟踪（新树），不据此判断他人改动。

## 6 未覆盖/未完成（显式保留）

1. **无实现/桩**：lvmps_effect_*、lvmps_outbox_*、lvmps_faults_*、lvmps_disposal_host_*、lvmps_fault_action_from_disposition、lvmps_disposal_ext_v1、lvmps_outbox_adapter_v1 均未实现；本任务不宣称 M6a 通过。
2. **未执行真实机制**：未验证模板注册/冲突、begin 任意持久等级失败、apply/影子九步零真实写入、dispose 拒绝/未知/部分/迁移、resolve 冲突、outbox 发送/重试/查询/补偿/回填/交接/撤回、崩溃切面、故障事实不可删/报告持久化失败、默认动作表、处置绑定缺失/损坏/过期/撤销/插件超时/重试/toctou、外部适配器失败、MPS-52/53 故障/断电切面；WSL 断电仍属外部证据 U3。
3. **M0 最小故障→全字段**：见 D-3；ingest_minimal 是有损投影；gate 阻断事实的 type/checker/constraint/boundary 等字段无法从 M0 最小记录恢复；全字段证据需 M6a 路径 emit 或新增 M0 hook/补发机制。
4. **规范编码未在头中给出**：effect/outbox 记录/待定/证据的 canonical 字节布局由 M6a 实现版本化并文档化（D-13）；本头仅给字段/摘要/不变量；若验证需要逐字节复算，需实现报告补充布局或后续契约变更。
5. **进程内处置插件超时不能抢占**：宿主在调用前/后用时钟检查期限，进程内阻塞插件只能在返回后判超时并 fallback；真正的强制超时/隔离依赖慢路径/外部进程（M8）与插件自限；本契约要求有界，不宣称硬实时抢占。
6. **跨服务接线未联调**：M6b recovery 的待定账/回填与 outbox/effect pending 的合并（按 op id、一致幂等、冲突隔离）、M3 lifecycle/handover 残留→pending 映射、M4 绑定持久化存储（store.get_binding/恢复同绑定）、M7 Python v1 处置插件被宿主调用、ext/adapter 符号解析与卸载保护均未实现/未联调。
7. **边缘项**：outbox 适配器与 effect 入口的 provider 符号解析/装载/卸载保护由实现/M3/M6c 集成；fault 外部上报经 outbox 的审计回写与结果映射未实现；LV_OUTBOX_PENDING_FILTER_FLAG_INCLUDE_UNSENT 的 pending 语义（未发送责任）需恢复/实现确认；M5 四栏报告对 SKIPPED/ALREADY_DONE/PARTIAL/UNKNOWN 的映射由 M5 实现落地（本头只给结果集与建议映射）。
8. **未运行**：make v111-check/v111-test/v111-harness/v111-plugins/lock-test（本任务只做头/契约；其他 lane 在途，且无 M6a 实现）；M0–M6b 实现测试未复跑；旧 309 项不计。
9. **文档/检查未更新**：README（含 include/lvmps/README.md 头数/摘要/变更登记）、harness 必需头/contract_check、T5 探针/证据计划、tests/v111/README.md 等未由本任务落盘（D-12）。
10. **不关闭 MPS 整项/G 门**：MPS-07/08/15/38/52/53/54 仅经契约覆盖；不宣称任何一项通过、不宣称生产可用。

## 7 协调记录

- **lead**：task-54 已 claim；读 AGENTS/P-013/架构 §10/§12/§15/§18/T5/M3-M4 出口评审/M6b 契约报告/冻结头。就 M5 与我方 prompt 在 effect 数据模型上的重叠请求裁定；lead 终裁 M6a 为唯一权威（M5→M6a，M6a 不 include M5 头）；据此落盘。本报告落盘后通知 lead 并请求审核/冻结；未提交。
- **m5-contract（task-53）**：往返对齐边界与命名。M5 写 kernel/{deps,views,revocation}.h + plugin/dependencies.h；M5 不重定义 effect 类型、revocation.h include effect.h；M5 的跨域/补偿 ABI 用 lv_compensation_*/lv_dependency_*，与 lv_outbox_adapter_* 不重名；effect.h 落盘后已通知并给出字段/ops 清单；M5 来函确认 4 头（deps/views/revocation/plugin dependencies）自包含/组合编译通过（WSL GCC 11.4 -Werror），revocation.h 使用 effect.h 的 ops/lv_contribution_record/lv_independence_evidence/dispose/resolve；M5 报告 §10 已登记 effect.h 在途风险；本头未再做字段/枚举级变更（仅此前落盘 + fault token 增补，effect.h 快照与 M5 所见一致）。
- **m6b-contract（task-34）**：复用其 kernel/{store,recovery}.h：lv_at_level/lv_store_ops/lv_store_outcome/lv_pending_item/lv_resolution/lv_recovery_action；不修改其头；M6a 的 outbox/effect 待定向 lv_pending_item 导出；ingest_minimal 消费 M0 log；M6b 报告 §4 预留的 M6a 接口面已落盘。
- **M4/M3**：复用 kernel/binding.h（DisposalBinding/状态/校验/键）、kernel/retire.h（hold/release/DISPOSAL_PROVIDER/PLUGIN）、kernel/auth.h 的期限语义；未改其头；未联调。
- **M7**：v1 disposal hook 保持可在宿主调用；ext/adapter 为可选导出；Python 桥现有 v1 角色实现不受本次追加影响（追加只增类型/宏）。
- **M0/M1 实现语义**：未改 lv_fault_record/lv_fault_log/gate；M6a 全字段/宿主/报告为独立服务；ingest_minimal 只读 M0 log。

## 8 后续步骤（建议）

1. lead 审核本报告与 5 头，裁定 D-3/D-4/D-5/D-6/D-7（其余建议默认）；冻结后公共头停写，变更走显式契约变更并通知 M5/M6b/M7/verifier。
2. M6a 实现 lane：按头实现 kplug.faults（完整事实/默认动作/审计/报告/期限 + 处置宿主）、kplug.effects（模板/域/记录/影子/逆补偿/独立性/待定导出）、kplug.outbox（状态机/适配器/查询/重试/补偿/回填/交接）；先落 effect 记录/模板/影子，再 outbox/故障/宿主；固定并文档化各 *_CODEC_V1 布局；实现 lvmps_fault_action_from_disposition；按 D-3 完成 M0 全字段接线。
3. 独立 verifier：按 T5 MPS-07/08/15/38/52/53/54 设计黑盒/故障注入探针：模板缺失/冲突、界内逆/界外补偿、影子零实写/失败零写、SHARED_WRITE 无排他拒绝、ID 稳定/交接不重复、UNKNOWN 待定不盲重、outbox 五故障切面/被阻断不入/查询超时/冲突回填/责任移交、故障事实不可删/插件失效回默认/报告不谎报/期限、处置绑定显式默认 vs 缺失、存储不足拒绝；断电列 U3。
4. M5/M6b/M6c 联调：M5 四栏报告映射 effect 结果；M6b 恢复合并 outbox/effect pending 与回填；M6c 控制代/交接/元进程重建触发责任移交；M7 v1/ext 处置插件与 outbox adapter 装载/卸载保护。
5. 文档/检查：lead 统一更新 include/lvmps/README.md（48 头、M5/M6a 摘要、契约变更登记 L0-13+）、check-headers.sh 必需头与 user-surface、contract_check.c 断言、测试入口与 T5 证据矩阵。
6. 全量 MPS 证据与最终审核后由 lead 决定提交；本代理不提交。

---

**待 lead 审核**：本报告与 5 个公共头提交审核/冻结；D-1 已按 lead 裁定执行，D-2–D-13 待确认或裁定。未获冻结前公共头不视为最终冻结；未获用户批准不提交。

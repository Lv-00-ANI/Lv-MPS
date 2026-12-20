# M6a.A 效果 / 处置宿主 / 完整故障实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-56（M6a.A：效果域/贡献记录/共享写与排他恢复权/独立性证据/处置模板/逐操作记录/影子九步/逆与补偿/resolve/export_pending；处置宿主；完整故障事实/默认动作表/审计/报告/flush/ingest_minimal） |
| 执行者 | m6a-effects（L0 委托） |
| 日期 | 2026-12-19 |
| 状态 | 实现落地，构建与定向测试通过；未冻结、未提交、未宣称 MPS 整项通过；独立验收由 verifier 执行 |
| 写区 | src/v111/kernel/{effect,disposal,fault}/**、src/v111/internal/effect/**、tests *m6a_effect*/m6a_disposal*/m6a_fault*、本报告 |
| 未改动 | 公共头 include/lvmps/**；Makefile/scripts/harness；旧树 src/ 其余、tests/ 其余、external/、D13/提案；未执行 commit/push/reset/checkout |

## 0 结论摘要

1. **效果服务** lvmps_effect_ops_v1 已实现（effect_service.c + effect_codec.c）：注册不可变处置模板（同 (id,version) 同内容幂等、异内容冲突、版本变更须新版本）；效果域（OPEN/CLOSED/ISOLATED、父子、计数、关闭保留待定、责任移交）；begin 先持久化后发放稳定 contribution/disposal id；影子校验九步（回调在锁外；真实写入必须为 0；基线/逆可调用/副本逆恢复/未声明区指纹/recheck 全部校验，任一失败零接受且不写真实目标）；apply 记录真实结果与 residual；dispose 仅对 APPLIED/COMMITTED 生效，先持久 DISPOSING 再锁外调用，界内逆/界外补偿不混，共享写/别名无排他恢复权拒绝，UNKNOWN/PARTIAL/DEFERRED/FAILED 保留 PENDING 且无盲重试，重复成功逆返回 ALREADY_DONE；resolve 整批先校验、一致重复幂等、冲突隔离保留先前 resolution/evidence、UNKNOWN 拒绝、ROLLED_BACK 表示已发生且已补偿（绝不 CANCELLED）；独立性证据规范化校验/存证；export_pending 输出 lv_pending_item（action=0、next_responsible=NULL，不报完成）。
2. **处置宿主** lvmps_disposal_host_ops_v1 已实现（disposal_host.c）：先有事实与默认 containment，再按显式键或 CELL→COMPONENT→DOMAIN（KERNEL_COMPONENT 仅内核作用域）解析 DisposalBinding；ACTIVE+KERNEL_DEFAULT/ABSENT/CORRUPT/EXPIRED/REVOKED/存储不可用分别记录并走默认；PLUGIN 路径解析 provider 并校验 plugin id/hash/version/api/path/categories，取 retire guard DISPOSAL_PROVIDER hold，锁外优先扩展 hook 否则 v1，有界重试（min(request.max_attempts 或 provider.max_retries+1, config.max_attempts_cap)），响应期限（同 boot generation、now>=deadline，调用前后检查）；失效/超时/不可用/非法/越权动作回退默认并追加 DISPOSAL_PLUGIN_FAILED 关联事实（phase/effect_state 与原事实一致；默认动作取该 followup 类别/相位的内核表）与审计；重入 handle 拒绝；结果恒 original_blocked=1、STILL_BLOCKED，无 allow/delete 入口。
3. **完整故障服务** lvmps_faults_ops_v1 与 lvmps_fault_action_from_disposition 已实现（fault_service.c）：v2 全字段事实（服务赋值 fault_id/boot_generation/时间/报告状态并复制 evidence/detail）；默认动作表纯查询（mode 不放宽表）；append-only 事实与审计（无删除/清空/抑制/改写接口）；报告策略、审计事件、report_status、flush_reports（有界批量、max_retries、持久失败显式 UNRECORDED/FAILED 且 flush 返回 E_NOT_READY/persisted=0）；ingest_minimal 按 fault_id 幂等导入 M0 最小日志，标 MINIMAL_PROJECTION 且缺失字段为 0。
4. **D-3 落实**：M0 gate 与 lv_fault_log/lvmps_fault_* 未改；M6a 的 effect/dispose 失败路径直接以全字段 emit 记录；M0 最小记录仅经 ingest_minimal 做有损投影并标 MINIMAL_PROJECTION。未添加 M0 fault_log 可选 observer（非必需，未改 M0；若后续需要 gate-origin 全字段证据，须经 lead 批准另行接线）。
5. **规范编码**：定义并实现 LVMPS_EFFECT_*_CODEC_V1 的规范字节（§4）及 EXF1 容器 / LFF1 故障报告载荷；content_hash 均为 FNV-1a 64（完整性/追溯，不是安全原语）。
6. **验证**：WSL Ubuntu（GCC 11.4）独立 BUILD /var/tmp/lv-mps-m6a-effects 构建通过；新增 7 个测试（unit 3、negative 2、adversarial 2）共 224 条断言通过；check-ascii 通过。全量 v111-test 结果见 §6。
7. **不宣称**：不关闭 MPS-07/08/15/38/52/53/54 或任何 G 门；未做断电/真实进程崩溃切面、未做真实用户 .so/retire guard 集成、未做 M5 四栏报告联调、未做 outbox 联调（由 M6a.B/verifier 覆盖）；独立验收见 verifier 报告。

## 1 交付文件

| 文件 | 内容 |
|---|---|
| src/v111/kernel/effect/effect_service.c | lvmps_effect_ops_v1 全部 23 个 ops + 内部持久化/故障记录 |
| src/v111/kernel/effect/effect_codec.c | 模板/贡献/处置记录/域/独立性证据规范字节与 FNV 内容哈希 |
| src/v111/internal/effect/effect_internal.h | 内部编码器/哈希声明（测试可复算 content_hash） |
| src/v111/kernel/effect/README.md | 模块状态/边界/证据索引（更新） |
| src/v111/kernel/fault/fault_service.c | lvmps_faults_ops_v1、lvmps_fault_action_from_disposition |
| src/v111/kernel/fault/README.md | 模块状态/边界/证据索引（更新） |
| src/v111/kernel/disposal/disposal_host.c | lvmps_disposal_host_ops_v1（open/close/handle/get_binding/stats） |
| src/v111/kernel/disposal/README.md | 模块状态/顺序/证据索引（新增） |
| tests/v111/unit/m6a_fault_service_test.c | 故障服务正/负/报告/容量/最小投影（43 checks） |
| tests/v111/unit/m6a_effect_flow_test.c | 效果端到端流（76 checks） |
| tests/v111/unit/m6a_disposal_host_test.c | 处置宿主绑定/提供者/守卫/重试/期限/回退/重入（30 checks） |
| tests/v111/negative/neg_m6a_effect_refusal_test.c | 模板/边界/影子/处置/移交/resolve 精确拒绝（23 checks；含 begin 同 op 异内容 reason 回归） |
| tests/v111/negative/neg_m6a_fault_emit_test.c | 事实/审计/默认动作参数与容量精确拒绝（32 checks） |
| tests/v111/adversarial/adv_m6a_effect_concurrency_test.c | 并发 dispose 仅执行一次；并发 apply 仅一个非幂等（3 checks） |
| tests/v111/adversarial/adv_m6a_fault_capacity_test.c | 并发 emit 唯一 id/审计序列、审计满失败关闭、max_retries=0 不重试（17 checks） |
| audit/implementation/v111-m6a-effect-report.md | 本报告 |

## 2 效果服务实现要点

- **模板**（register_template）：校验 effect_kind∈{STATE,EXTERNAL}、boundary∈{IN_BOUND,OUT_OF_BOUND}、disposal_kind/reversibility/shadow_required 一致；IN_BOUND ⇔ INVERSE+VERIFIED_INVERSE+shadow_required=1（规范化 SHADOW_REQUIRED flag）；OUT_OF_BOUND ⇔ COMPENSATION+FORWARD_COMPENSATION+shadow_required=0；EXTERNAL 仅 OUT_OF_BOUND；ENTRY_EXTERNAL_ADAPTER 仅 OUT_OF_BOUND；entry_ref 非空≤128、provider_id_hash/provider_version 非零；impact 非空 blob；idempotent ⇔ 非空 scope；responsible 非空≤128。content_hash 为规范模板字节 FNV。
- **域**（create/get/close_domain）：owner/instance 有效、execution_generation 非零、responsible 非空；parent 一致；close 拒绝 REGISTERED 意图（domain_state），CLOSED 不可重开（domain_closed），ISOLATED 不自动处置；关闭时按计数置 PENDING_EXTERNAL，贡献/待定不删除；带 required_durability 的域快照经 journal 持久化（失败回滚）。
- **begin_operation**：校验域 OPEN、owner/task/instance/exec gen 匹配、模板存在、baseline/compensation 与边界一致、canonical_input（IN_BOUND 非空）、deps、responsible、idempotency scope（模板 scope 的等值或 "/"、":"、"." 下辖）与 dedup；AT0 须请求 CONTEXT_LOCAL 且模板 CONTEXT_LOCAL；OUT_OF_BOUND/EXTERNAL 须 AT2+；AT1+ 无 store/耐久不足失败关闭；同 op 同内容幂等返回原 id，同 op 异内容 record_conflict（失败结果零 id，不发放可用 id）；成功后一次 journal INTENT 载荷同时包含贡献与处置记录（EXF1），记录 required/achieved 耐久。
- **影子校验（shadow_validate）**：九步位图；要求 expected_record_generation 非零且匹配；步骤：①上下文/入口/域/调用约定 ②读写集匹配 ③fingerprint_unbound（若提供预指纹须相等）+ isolate + snapshot 与基线 canonical 比较 ④isolate 上 apply_forward 且 real_writes==0 ⑤ trial inverse 回调可调用 ⑥ SHADOW 逆回调 + snapshot 恢复 canonical 比较 + fingerprint_unbound 未声明区比较 ⑦ 重查记录代/状态/域/期限并持久化 SHADOW_VALIDATED；回调全部锁外调用；失败结果 passed=0、shadow_ref=0、不影响记录；成功新增 shadow_ref（非零）并令贡献与记录的 record_generation+1，绑定 target_generation/expected_version/record_generation。
- **apply_effect**：outcome=NOT_PERFORMED+NO_EFFECT_KNOWN→CANCELLED；PERFORMED/PARTIAL→APPLIED（PARTIAL 或 postcondition FAILED 或请求 RESIDUAL 置 RESIDUAL+PENDING_RESPONSIBILITY）；其余 NOT_PERFORMED/UNKNOWN→UNKNOWN/PENDING。IN_BOUND 非 CANCELLED 必须匹配已持久 shadow（shadow_required/shadow_stale）。重复同 outcome+postcondition+residual 幂等；异结果 state_conflict。结果持久化失败时：CANCELLED 回滚为 REGISTERED；APPLIED/UNKNOWN 以 UNKNOWN/PENDING 保留责任、flags UNKNOWN|UNPERSISTED、persisted=0，并允许同 outcome 重试提升（apply_pending_persist）；绝不报 APPLIED。UNKNOWN/残差经 kplug.faults emit 完整事实。
- **dispose**：先查 ISOLATED→ALREADY_DONE→PENDING/DISPOSING/busy（零状态变更拒绝，无盲重试）→非 APPLIED 状态→SHARED_WRITE||ALIASED 无 EXCLUSIVE_RECOVERY_RIGHT→责任人（requester_id_hash==responsible_hash）→deadline（同 boot、now>=deadline 到期）→模板/入口一致。先持久 DISPOSING（记录代+1），锁外调用入口（flags: FORWARD_COMPENSATION / DEADLINE）；调用结果校验（结构/状态/outcome/action；UNDONE/COMPENSATED 须 postcondition VERIFIED 或 VERIFIED flag 或界内 observed==baseline；RESIDUAL 降为 PARTIAL/PENDING）。回调 REFUSED/SKIPPED/ALREADY_DONE 或 FAILED+NO_CHANGE 不改效果状态（APPLIED）；其他 PENDING/UNKNOWN/PARTIAL/DEFERRED/FAILED 进 PENDING 保留责任；成功逆→UNDONE/COMPENSATED + 记录 DISPOSED；最终持久失败时真实成功的逆也降为 PENDING（UNKNOWN|RESIDUAL|PENDING_RETAINED|NOT_PERSISTED），不报 durable DISPOSED。回调期间其他并发 dispose 看到 busy/DISPOSING 时零状态变更拒绝，保证只执行一次。
- **resolve**：全部记录先做结构/贡献存在/op/exec gen/target/expected_version/记录号校验，任何不合整批拒绝零变更；COMMITTED 将 REGISTERED/UNKNOWN/PENDING/APPLIED→APPLIED 并清 PENDING_RESPONSIBILITY；ROLLED_BACK 将其→UNDONE(界内)/COMPENSATED(界外) + 记录 DISPOSED + 清 pending/residual（不设 CANCELLED）；既有 resolution 相同且 source/evidence 相同→idempotent；冲突→保留先前 resolution/evidence，贡献/记录 ISOLATED + pending 责任，conflicted++/CONFLICT_ISOLATED，整体 LV_E_TYPE_MISMATCH/VERSION_MISMATCH（detail effect.resolve_conflict），同批一致项仍生效；UNKNOWN 值 E_INTERNAL/args。
- **transfer_responsibility**：要求 acceptance_ref 非空或 takeover_evidence 非空、new_control_generation>old、scope/exec gen 匹配；显式 ids 须属于所选域且当前 responsible 匹配，否则 not_responsible；自动选择所选域内 UNKNOWN/PENDING/ISOLATED 或 PENDING_RESPONSIBILITY 且 responsible 匹配的贡献；无符合项 handover_state。成功后贡献/记录/域 responsible 换新、flags TRANSFERRED、handover_ref 非零，记录代+1，持久化失败整体回滚；旧责任人以其 requester_id_hash 调用 dispose 得到 not_responsible；id 不变。
- **独立性证据**：要求 a/b 存在且域/代匹配（0 则补全）；布尔与镜像 flags 合并规范化；status=PROVEN 要求 tests_run 含 REQUIRED 且 forward_commutative/inverse_a_valid_after_b/inverse_b_valid_after_a/undo_a_after_b_equals_b/undo_b_after_a_equals_a 全为 1，且 shared_write/alias 时须 exclusive_recovery_right=1，否则 evidence_conflict；语义哈希（不含 observed 时间/id）用于幂等；同 (a,b,scale,tests_run) 不同内容→evidence_conflict；observed_at/boot/id 由服务赋值。
- **export_pending**：filter.states 非零时按 (1u << contribution_state) 取位（state 1..8）；为 0 时默认集合 = UNKNOWN/PENDING/ISOLATED 或 PENDING_RESPONSIBILITY 或 APPLIED+RESIDUAL；输出 lv_pending_item（op、task、exec gen、block_reason、resolution、action=0、scope/resources/target_ref/expected_version/disposition_ref/responsible/next_responsible=NULL/deadline 文本/evidence/handover_ref）；字符串由服务 scratch 持有到下次调用/close；cap 不足时仍填 cap 项、*out_count=total、返回 E_ARENA_FULL（cap=0 亦返回 total+E_ARENA_FULL，不报完成）。
- **错误映射**：按 effect.h 的稳定 token 返回（args/capacity/template_missing/template_conflict/boundary_mismatch/entry_unavailable/baseline_missing/compensation_missing/domain_*/record_*/shadow_*/state/state_conflict/pending_no_retry/shared_write_no_exclusive/not_responsible/isolated/deadline_expired/not_persisted/durability_insufficient/resolve_*/handover_*/evidence_*）；失败时结果结构清零（out 仅 struct_size），失败 begin 不发放可用 id。

## 3 故障服务实现要点

- **emit 校验**：struct_size/record_version/reserved/flags 已知位；mode；phase∈1..4；reason 在闭集；category 非零（bits 16..31 用户可定义）；effect_state 与 phase 强制一致（BLOCKED→NO、EFFECTIVE/BYPASS→OCCURRED、UNKNOWN→UNKNOWN）；BYPASS flag 对 EFFECTIVE/BYPASS 自动置位、其他 phase 若带则拒绝；default_action 必须等于表(category,mode,phase)；actual_action NONE 或 1..9；fallback_used=1 时 actual==default 且 FALLBACK_USED flag 置位；subject/domain 有效 cell、task 零或有效、op 零或有效；related_fault_id 须为 0 或已存在 id；evidence≤256、detail≤256；plugin id_hash=0 时 version/path/api 必须 0；plugin path≤SLOW。
- **默认动作表**：KERNEL_COMPONENT→RECOVER、METAPROCESS→REBUILD（所有 phase 优先）；BLOCKED：AUTH_UNAVAILABLE/CHECKER_UNAVAILABLE/STORAGE_DEGRADED→FAIL_CLOSED，LIFECYCLE→TERMINATE，HANDOVER→PENDING，其余（含 CHECK_REJECT/AUTH_DENY/CONSTRAINT/MODE_VIOLATION/DISPOSAL_PLUGIN_FAILED/OUTBOX_UNAVAILABLE/BYPASS/EFFECT_UNKNOWN/EXTERNAL_PENDING/用户/未知）→BLOCK；EFFECTIVE/BYPASS：其余→ISOLATE；UNKNOWN：其余→PENDING。mode 不改变表（非受限不豁免）。
- **emit 行为**：先校验容量（事实表满→E_ARENA_FULL/FAULT_LOG_FULL，不记录；审计满→E_ARENA_FULL/CAPACITY，不记录事实），分配递增唯一 fault_id、boot（来自 clock.boot_generation，非零）、occurred_at/wall，追加 DETECTED 审计（sequence 按 fact 从 1 递增），再按 report_policy 尝试本地报告：store 缺失/耐久不足/AT0→UNRECORDED；写入失败/NOT_PUBLISHED→FAILED；UNKNOWN/未达耐久→UNRECORDED；仅 COMPLETED+persisted+achieved≥required 且≥AT1→PERSISTED 并记录 report_op（journal sequence）。非持久时事实 flags 置 REPORT_UNRECORDED，emit 仍 LV_OK（事实已在内存），不谎称已报告。审计满导致报告结果审计写不下时不影响事实记录与 report_state（内部状态仍准确）。
- **append_audit**：校验 kind/action/outcome/fallback/persisted/report_state/path；未知 fault→E_STALE_HANDLE/HANDLE_STALE fault.unknown；满→E_ARENA_FULL/CAPACITY fault.capacity；服务赋 audit_id/sequence/boot/时间；复制 evidence/source/detail/diag 字符串；并按 kind 更新内部报告/外部状态（REPORT_*/EXTERNAL_*/plugin 计数）；无修改事实内容的路径。
- **report_status**：从内部状态与审计轨迹派生 state/required/achieved/persisted/external_queued/external_confirmed/attempts/fault_id/outbox_ref/report_op/evidence；未知 fault→E_STALE_HANDLE。
- **flush_reports**：候选=非 PERSISTED 且重试次数未超过 policy.max_retries 的事实（emit 的首次尝试不计重试；max_retries=0 不重试）；每次最多 min(batch_limit,max_pending_reports) 条；成功记 PERSISTED，失败分别记 UNRECORDED/FAILED 审计与计数；只要有非 PERSISTED 事实即 pending>0 并返回 LV_E_NOT_READY/NOT_READY/fault.report_unrecorded（persisted 字段为本调用实际持久成功数，全失败时为 0）；全部持久返回 LV_OK。
- **ingest_minimal**：遍历 M0 log，按 fault_id 幂等（已存在任何同 id 事实则跳过）；投影 category 由 phase/reason 推导（EFFECTIVE/BYPASS→BYPASS、UNKNOWN→EFFECT_UNKNOWN；AUTH_*→AUTH_*/AUTH_DENY、CHECKER_*→CHECKER_UNAVAILABLE、MODE_VIOLATION、DISPOSAL_*→DISPOSAL_PLUGIN_FAILED、FAULT_LOG_FULL→STORAGE_DEGRADED、UNKNOWN_OUTCOME→EFFECT_UNKNOWN、其他→CONSTRAINT）；default_action 由表计算，actual 由 disposition 映射，缺失为 default；flags 拷贝 CRITICAL/DISPOSITION_FAILED/FALLBACK_USED/BYPASS 并置 MINIMAL_PROJECTION；type/checker/constraint/auth/boundary/rule 等 M0 无法提供的字段保持 0；domain=subject、task 0、detail="minimal_projection"；保留 M0 fault_id/boot/occurred_at/evidence；通过 DETECTED 审计 + 本地报告尝试记录。
- **审计预留**：未设隐藏预留份额；调用方按 max_audits 配置为 DETECTED+报告结果+faults 预留足够槽位。事实表/审计表满均失败关闭，不覆盖已有记录。

## 4 规范编码（D-13）

所有多字节整数字段为 little-endian，无 padding、无指针；字符串为 u32 长度 + 字节（不含 NUL）；cell = 3*u64（realm,instance,generation）；op = 3*u64（issuance_domain,boot_generation,sequence）；blob = u32 codec,u32 len,u64 digest,bytes；evidence = u32 kind,u32 version,u32 flags,u32 len,u64 digest,bytes；mono time = u64 ns,u64 boot_generation。

1. **模板**（LVMPS_EFFECT_TEMPLATE_CODEC_V1=1）：u32 codec；u32 flags,disposal_kind,boundary,reversibility,effect_kind,target_type,queryable,idempotent,shadow_required,0；u64 template_id,template_version；cell target_domain；str idempotency_scope；u64 scope_hash；str responsible；u64 responsible_hash；blob impact；entry = u32 kind,path_class,api_version,flags；str entry_ref；u64 entry_ref_hash,provider_id_hash；u32 provider_version,0。不含 content_hash/issued_at/boot。
2. **贡献**（LVMPS_EFFECT_RECORD_CODEC_V1=1）：u32 codec；u32 flags,state,disposal_kind,boundary,effect_kind,resolution,0；u64 contribution_id,effect_domain_id；cell domain,task,instance,resource_owner；u64 execution_generation；op；u64 commit_ref；str target_ref；u64 target_ref_hash,target_generation,expected_version；blob read_set,write_set；u64 version；u32 dep_count + 每 dep(u64 id,u32 kind,u32 flags)；disposal ref(5*u64: template_id,template_version,template_hash,record_id,record_generation)；blob observable；str responsible；u64 responsible_hash,handover_ref,shadow_ref；str idempotency_scope；u64 scope_hash；str dedup_key；u64 dedup_hash；str resolution_source；u64 resolution_source_hash；evidence evidence；evidence resolution_evidence；mono created_at,updated_at,response_deadline；u64 record_generation。
3. **处置记录**：u32 codec；u32 flags,state,disposal_kind,boundary,effect_kind,queryable,idempotent；u64 record_id,record_generation,contribution_id,effect_domain_id；op；cell domain,task,instance；u64 execution_generation,template_id,template_version,template_hash；entry（同模板）；str target_ref；u64 target_ref_hash,target_generation,expected_version；blob baseline,compensation,canonical_input；u64 recovery_version；str responsible；u64 responsible_hash；str idempotency_scope；u64 scope_hash；str dedup_key；u64 dedup_hash；u64 shadow_ref；evidence shadow_evidence；u64 handover_ref；evidence disposal_evidence；mono created_at,updated_at,response_deadline。
4. **域**（LVMPS_EFFECT_DOMAIN_CODEC_V1=1）：u32 codec；u32 state,flags,0；u64 domain_id；cell owner,parent_owner,instance,task；u64 parent_domain_id,execution_generation；str responsible；u64 responsible_hash,handover_ref,contribution_count,open_contributions,pending_contributions；mono created_at,closed_at,response_deadline；evidence。
5. **独立性证据**（LVMPS_EFFECT_EVIDENCE_CODEC_V1=1）：u32 codec；u32 flags,scale,status；ref a,b（各 3*u64 id,domain,exec gen）；u64 shared_write,exclusive_recovery_right,alias_detected,forward_commutative,inverse_a_valid_after_b,inverse_b_valid_after_a,undo_a_after_b_equals_b,undo_b_after_a_equals_a,local_results_unchanged；u32 tests_run,0；u64 first_diff_a,first_diff_b；mono observed_at；u64 observed_boot_generation；str observer；u64 observer_hash；str basis_ref；evidence。不含 evidence_id/content_hash。
6. **journal 容器 EXF1**：u32 magic 0x31465845 ("EXF1")；u32 format=1；u32 kind（1 begin,2 shadow,3 apply,4 dispose,5 resolve,6 transfer,7 domain,8 evidence）；u32 part_count；随后每 part：u32 len + 规范字节。begin/apply/dispose/resolve 为 (贡献,记录) 两 part；transfer 为每个选中贡献 (贡献,记录) 两 part；域/证据为单 part。journal kind：begin/域创建 INTENT；shadow/apply/dispose/transfer/域移交 OBSERVATION；resolve RECONCILE；域关闭 CLOSEOUT。
7. **故障报告载荷 LFF1**：u32 magic 0x3146464c、u32 format=2、u32 record_version、u32 flags/mode/phase/reason/category/effect_state/default_action/actual_action/fallback_used/reserved_effect；u64 fault_id,related_fault_id,boot_generation；cell subject,domain,task；u64 execution_generation；op；u64 commit_ref,boundary_ref,rule_ref,type_id,type_version,type_content_hash,checker_id_hash；u32 checker_version,checker_flags；u64 constraint_view_id,constraint_version,auth_ref,effect_ref,disposal_ref,outbox_ref,pending_ref,affected_inflight,affected_outbox,affected_pending；u64 disposition_plugin_id_hash；u32 disposition_plugin_version/path/api,report_state,report_durability,report_required,reserved；u64 report_op；mono occurred_at；i64 wall.seconds+u32 wall.nanos+u32 0；mono response_deadline,report_deadline；u64 component_id_hash；u32 component_version,0；u32 evidence kind/version/flags；u32 evidence len+bytes；u32 detail len+bytes。

## 5 关键实现裁定/假设（供 lead 审核）

- **followup 事实的 default_action**：处置失败关联事实 category=DISPOSAL_PLUGIN_FAILED，其 default_action/actual_action 取该 category+mode+phase 的内核表值（BLOCKED→BLOCK、EFFECTIVE/BYPASS→ISOLATE、UNKNOWN→PENDING），fallback_used=1；原事实的有效默认动作仍记录在结果 default_action/actual_action 中。理由：fault.h 规定“default_action 由 category+mode+phase 从内核表选择”，且表注明 DISPOSAL_PLUGIN_FAILED→BLOCK。若 lead 裁定应照抄原事实默认动作，须同步放宽 emit 的表一致性校验。
- **provider categories 校验**：要求 provider 的 categories 与事实 category 至少有一个公共位（handles 至少一个相关类别）；不要求覆盖全部位。categories=0 → mismatch。
- **插件动作位掩码**：result.action 为动作数值（1..9）；允许集合按动作值检查 {2,3,4,7,8}（即 PLUGIN_ALLOWED_MASK 的 1u<<action 语义），BLOCK/FAIL_CLOSED/RECOVER/REBUILD 与未知值 → 失败回退。
- **shadow 失败 detail**：real_writes→effect.shadow_writes；trial inverse 不可调用→effect.shadow_inverse；副本恢复/基线不等→effect.shadow_baseline；未声明指纹变→effect.shadow_unbound；probe 自身错→effect.shadow_failed；记录代/目标/版本变化→effect.shadow_stale；门槛（apply/未 shadow）→effect.shadow_required；截止期→effect.deadline_expired。
- **dispose 回调返回非 OK/非法结果**：按 FAILED/PENDING 处理（不报成功）；REFUSED/SKIPPED/ALREADY_DONE/FAILED+NO_CHANGE 为零状态变更，真实调用失败但可能已变→PENDING；回调返回成功但超过 deadline→PENDING/UNKNOWN 并报 deadline_expired。deadline 在调用前已过→零调用 REFUSED。
- **apply 后置失败/残差**：记录 APPLIED 且 RESIDUAL/PENDING_RESPONSIBILITY，并 emit EFFECTIVE+EFFECT_UNKNOWN 事实（默认 ISOLATE）；UNKNOWN 结果 emit UNKNOWN+EFFECT_UNKNOWN（默认 PENDING）；持久失败 emit UNKNOWN+STORAGE_DEGRADED。effect 服务只在失败/事件路径 emit 故障事实，成功路径不 emit。
- **export_pending.states**：按 '1u << state'（state 为 LV_CONTRIBUTION_* 枚举值 1..8）解释；0 为默认未结集合。默认集合含 UNKNOWN/PENDING/ISOLATED、PENDING_RESPONSIBILITY 或 APPLIED+RESIDUAL。
- **ingest_minimal 的报告**：导入的投影事实也尝试本地报告（与 emit 一致），失败时按 UNRECORDED/FAILED 标记；不因 M0 已有记录而假定已入 journal。
- **evidence 字节上界**：effect/disposal 证据沿用 LVMPS_FAULT_EVIDENCE_MAX=256；effect 记录/模板 blob 上界 LVMPS_EFFECT_BLOB_MAX=1MiB。

## 6 验证与证据（WSL Ubuntu，GCC 11.4.0，2026-12-19）

环境：WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2），GCC 11.4；独立 BUILD=/var/tmp/lv-mps-m6a-effects；未提交、未改他人文件。

| # | 命令 | 结果 |
|---:|---|---|
| 1 | make BUILD=/var/tmp/lv-mps-m6a-effects v111-build | 通过，liblvmps_v111.a 含 effect_codec/effect_service/fault_service/disposal_host 对象 |
| 2 | 直接编译运行 tests/v111/unit/m6a_fault_service_test.c | 43 passed / 0 failed（ASan 版修正 LFF1 载荷长度后 0 error；含 V-M6a-01 report_status unknown fault 回归） |
| 3 | tests/v111/unit/m6a_effect_flow_test.c | 76 passed / 0 failed |
| 4 | tests/v111/unit/m6a_disposal_host_test.c | 30 passed / 0 failed |
| 5 | tests/v111/negative/neg_m6a_effect_refusal_test.c | 23 passed / 0 failed |
| 6 | tests/v111/negative/neg_m6a_fault_emit_test.c | 32 passed / 0 failed（含 report_status unknown fault 回归） |
| 7 | tests/v111/adversarial/adv_m6a_effect_concurrency_test.c | 3 passed / 0 failed（4 线程并发 dispose：逆调用 1 次；4 线程并发 apply：1 个非幂等） |
| 8 | tests/v111/adversarial/adv_m6a_fault_capacity_test.c | 17 passed / 0 failed（8 线程×8 emit 唯一 id/审计序列；审计满/事实满失败关闭；max_retries=0 不重试） |
| 9 | bash scripts/check-ascii.sh | OK ascii: 164 files（当次） |
| 10 | make BUILD=/var/tmp/lv-mps-m6a-effects <7 个 M6a 测试目标> 并逐个运行 | MAKE_RC=0；7/7 二进制 exit=0：43+76+30+23+32+3+17=224 checks 全通过（V-M6a-01 修复后复跑；F1 后 effect 三测试 76/23/3 复跑） |
| 11 | make BUILD=/var/tmp/lv-mps-m6a-effects v111-test | 未完成：在 outbox lane 的 adv_m6a_outbox_corrupt_journal.c 编译处失败（见 §6.1），非本 lane；本 lane 7 测试已由 #10 与官方 BUILD 二进制验证 |

### 6.1 全量 v111-test 结果

- 执行 `make BUILD=/var/tmp/lv-mps-m6a-effects v111-test`（日志 /var/tmp/m6a-v111-test.log）。构建到 tests/v111/adversarial/adv_m6a_outbox_corrupt_journal.c 时因另一 lane（m6a-outbox）测试源告警失败：
  `tests/v111/adversarial/adv_m6a_outbox_corrupt_journal.c:35: error: '%s' directive output may be truncated ... [-Werror=format-truncation=]`（在 m6a_outbox_test_util.h 的 find_outbox_journal 中 snprintf 目标 1024、可能写 1280）。**全量 v111-test 未完成，不计为通过**；已通知 lead 与 m6a-outbox。
- 该次构建中本 lane 7 个测试均成功编译；逐个运行官方 BUILD 二进制 exit=0（43/76/30/23/32/3/17，224 checks，0 failed）。
- **F1 契约不一致修复（task-85，lead/m10-wp05-verifier 预检，2026-12-20）**：effect.begin_operation 对同 op 异内容的 `diag.reason` 由 LV_REASON_VERSION_MISMATCH 修正为 LV_REASON_TYPE_MISMATCH，与冻结 effect.h:274 的 `E_TYPE_MISMATCH / TYPE_MISMATCH (effect.record_conflict)` 一致（返回码 E_TYPE_MISMATCH、detail effect.record_conflict 不变）。回归：unit m6a_effect_flow_test 增补 reason==LV_REASON_TYPE_MISMATCH 断言（76/0）；negative neg_m6a_effect_refusal_test 新增同 op 异内容精确断言（E_TYPE_MISMATCH/TYPE_MISMATCH/record_conflict、零 id；23/0）；adv concurrency 3/0。仅改 src/v111/kernel/effect/effect_service.c + tests + 本报告；未改公共头/旧树/D13；未提交。
- **V-M6a-02 负例协议修正（lead/官方 runner 复跑，2026-12-19）**：
  - neg_m6a_effect_refusal_test.c 首行改为 `/* LVMPS-NEG: reason=OUT_OF_SCOPE exit=1 side_effect=0 */`；主拒绝语义=界内无 shadow 的边界/模板拒绝（实际 diag.reason=LV_REASON_OUT_OF_SCOPE，lv_reason_name=OUT_OF_SCOPE）；全部断言通过后输出唯一一行 `LVMPS-NEG-RESULT exit=1 reason=OUT_OF_SCOPE side_effect=0` 并 return 1；任一断言失败 return 2 且不输出结果行。
  - neg_m6a_fault_emit_test.c 首行改为 `/* LVMPS-NEG: reason=INTERNAL exit=1 side_effect=0 */`；主拒绝语义=畸形事实参数（实际 diag.reason=LV_REASON_INTERNAL，lv_reason_name=INTERNAL）；通过后输出唯一一行 `LVMPS-NEG-RESULT exit=1 reason=INTERNAL side_effect=0` 并 return 1。
  - 断言全部保留未弱化；仅改 tests + 本报告。官方 runner 过滤复跑（python3 scripts/run-v111-tests.py --suite negative --build /var/tmp/lv-mps-m6a-effects/v111 --root /var/tmp/lv-mps-m6a-negonly，root 内仅链接这两项源）：`PASS negative/neg_m6a_effect_refusal_test exit=1 reason=OUT_OF_SCOPE side_effect=0`、`PASS negative/neg_m6a_fault_emit_test exit=1 reason=INTERNAL side_effect=0`、summary 2/2 passed。
- **V-M6a-01 修复（lead 裁定，2026-12-19）**：op_report_status 未知 fault 由 E_INTERNAL/fault.args 修正为 E_STALE_HANDLE/HANDLE_STALE/fault.unknown（并清零输出）；fault 单测/负例新增回归（43/32 checks），其余 5 测试复跑仍全绿；已通知 m6a-verifier 重跑 P05。容量 reason 按 lead/L0 裁定核对：事实满 E_ARENA_FULL/FAULT_LOG_FULL、审计满 E_ARENA_FULL/CAPACITY，实现一致。
- 本次 v111-test 期间未改公共头/Makefile/scripts/旧树/external/D13；未 commit/push。

### 6.2 复跑命令（示例）

~~~sh
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make BUILD=/var/tmp/lv-mps-m6a-effects v111-build v111-cic'
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make BUILD=/var/tmp/lv-mps-m6a-effects v111-test'
~~~

## 7 未覆盖/风险/待办

1. 未执行真实进程崩溃/断电切面（MPS-08/15/53/54 的 user-evidence U3 部分）；未用独立进程验证 journal 中 EXF1/LFF1 的重放与定位（本实现未提供 effect 记录 reload/import op，重启后的 effect 服务状态由调用方重新 begin/register，持久化轨迹供外部审计/恢复读取；M6b recovery 待定账与 effect export_pending 的合并未联调）。
2. 未与真实用户 .so 处置插件、M3 元数据解析的 provider 解析、真实 retire guard 服务联调（单测使用注入的 provider/retire/store 测试替身；M6a.B/M9 需真实 ABI 探针）。
3. 未与 M5 四栏报告、outbox（M6a.B）联调；outbox 使用本 faults 服务时按 §0/§3 的 emit 校验配置。
4. 未测并发 shadow+apply 交错、并发 resolve+dispose 的所有线性化组合（已测并发 dispose/apply、并发 emit）；未做 TSan。
5. 未改 M0 fault_log 以增加可选 observer（D-3）；gate-origin 事实目前只能以 MINIMAL_PROJECTION 投影，若 MPS-52 需要 gate 路径全字段证据须由 lead 裁定补发/observer 路径。
6. 未更新公共头/README（根 include README）/harness/Makefile/scripts/入口矩阵；模块内 README 已更新。文档总索引与报告清单由 lead/文档 lane 处理。
7. 未宣称任何 MPS 整项或 G 门通过；独立验收见 verifier 报告。

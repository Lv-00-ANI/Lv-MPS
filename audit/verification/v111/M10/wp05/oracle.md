# MPS-16 独立 Oracle（诊断不得掩盖证据缺失）

只取自 D13 v1.11 §13（L1186–L1197、L1801）、T5 MPS-16（L388–L395）、P-013 D3/D7、公共头 `common.h`/`judge.h`/`fault.h`/`effect.h`；不读实现预期表。每条给出判据、反例与验证位置。

## O1 零判据/空循环不得通过
- 判据：无判据、预期基数缺失且未检查 → 无法判定/失败；空循环不得当通过。
- 拒绝：`expected==0` 且无独立空集证据；`expected>0` 且 `checked==0`；case 声明 `status=pass` 而 `checked==0`。
- 探针：`neg_empty_pass`、`ctrl_expected_positive_checked_zero`、runner `evaluate_cases`。

## O2 合法空集须有独立证据
- 判据：仅当独立来源证明期望集合确实为空（枚举为空、来源可追溯、observed_count==0），且 checked=0，才可 pass；不等于原则已有判据或插件已装载。
- 探针：`pos_legal_empty`（空 manifest 文件 + sha256 + 枚举方法）。无独立证据的 expected==0 仍失败。

## O3 计数公式与计数信封
- 判据：正常计数 `checked == passes + failures + unknowns`；`expected == checked + blocked/unchecked`；警告不改变投影。
- 结果记录至少含：对象与版本、检查域、expected 及独立来源、checked、通过/失败/未知数、警告、具名原因、目标位置、处置动作、操作标识。
- 探针：`pos_count_formula`、`pos_warnings_unchanged`、`pos_unknowns_counted_blocked`、公共 ABI case 字段（`runner` schema 校验）。

## O4 未知数独立计数，不折叠为普通失败/拒绝
- 判据：`unknown` 计入 unknowns，保留 reason；无 failures 时 verdict=blocked（exit 2），不得 pass；不得无原因折叠。
- 探针：`pos_unknowns_counted_blocked`；缺失检查器 case（`fault_checker_missing`）reason=`checker_unavailable`。

## O5 溢出可见、饱和不得用于证明覆盖完整
- 判据：计数溢出时置可见标志与字段，饱和计数；不得以饱和后的相等判覆盖完整。
- 判据：任何计数溢出 → `overflow=true`、`overflow_fields` 非空、`count_formula_ok=false`、verdict=fail、reason 含 `count_saturated`。
- 探针：`neg_overflow`（case 聚合 UINT64_MAX+1 溢出；summary 超过 UINT64_MAX）。

## O6 证据完整性/不可伪造、不可丢失
- 判据（`common.h`）：`lv_evidence.digest` 为证据字节 FNV-1a 64（痕迹/完整性，非安全原语）；证据按值拷贝，调用方后续改写不得改变已记录证据。
- 判据（`fault.h`）：evidence 拷贝入服务存储（≤256B）；摘要/`detail_hash` 服务端计算；M6a 事实一旦发出不可变，审计只能追加。
- 判据（`effect.h`）：`lv_effect_blob.digest` 可 0（服务计算）或必须等于 FNV-1a 64；不一致属非法参数 → `LV_E_INTERNAL`/`INTERNAL`（`effect.args`），零副作用。
- 探针：`fault.evidence_service_digest`、`fault.evidence_copy_not_alias`、`fault.duplicate_evidence_not_lost`、`fault.audit_append_only_*`、`effect.begin_evidence_copied`、`effect.tamper_digest_rejected_zero_state`、`effect.conflict_not_overwrite`、`effect.caller_buffer_mutation_*`。

## O7 重复不丢失、幂等不重复
- 判据：相同证据再次 emit 故障事实得到新 fault_id 且两条都保留（日志不按证据去重）；重复审计追加得到新的 audit_id/递增 sequence。
- 判据（`fault.h`）：`ingest_minimal` 按 fault_id 幂等，第二次 ingested=0、事实总数不增。
- 判据（`effect.h`）：同 op 同内容重复 begin → 幂等（同 ids、IDEMPOTENT 标志、贡献数不增）。
- 探针：`fault.duplicate_evidence_not_lost`、`fault.audit_duplicate_distinct_ids`、`fault.minimal_ingest_idempotent`、`effect.duplicate_begin_idempotent_same_ids`。

## O8 缺失/未知 id 具名拒绝，零副作用
- 判据：`find_fact` 未知 id → `LV_E_STALE_HANDLE` + reason `HANDLE_STALE` + detail `fault.unknown`；`append_audit`/`report_status` 未知 id 同；`get_fact` 越界 → `LV_E_OUT_OF_SCOPE`。
- 判据（`effect.h`）：缺失贡献 → `LV_E_STALE_HANDLE`/`HANDLE_STALE`（`effect.unknown`）；缺失模板 → `LV_E_OUT_OF_SCOPE`/`MISSING_COVERAGE`（`effect.template_missing`）。
- 判据（`judge.h`）：缺失 decider → `LV_E_UNJUDGED`、verdict UNDECIDABLE、reason `CHECKER_UNAVAILABLE`，不调用回调。
- 探针：`fault.missing_*`、`effect.missing_*`、`diag.missing_checker`、`fault_checker_missing`。

## O9 报告投影诚实：失败/缺失不得伪装成完成
- 判据（`fault.h`）：无 store 时 emit 仍记录内存事实但 `report_state=UNRECORDED`、`REPORT_UNRECORDED` 标志；`report_status.persisted==0`；`flush_reports` 返回 `LV_E_NOT_READY`/`NOT_READY`/detail `fault.report_unrecorded` 且 `persisted==0`，不得谎报持久化。
- 判据：存储满/非法输入 fail closed（`LV_E_ARENA_FULL` 或 `LV_E_INTERNAL`），不得部分追加/覆盖已有事实。
- 探针：`fault.no_store_report_projection_honest`、`fault.flush_not_ready_no_lie`、`fault.invalid_input_zero_append`。

## O10 最小投影显式标记、不得冒充全字段
- 判据（`fault.h`）：`ingest_minimal` 导入的事实带 `LV_FAULT_FACT_FLAG_MINIMAL_PROJECTION`；M0 最小记录无法提供的字段为零（不为伪造的全字段）；不覆盖既有事实；不声称全字段完整性。
- 探针：`fault.minimal_projection_flagged_lossy`；D-3 全字段 observer 属 WP-06，不在本 oracle 内。

## O11 观测不改变判决/状态（只读审计）
- 判据：`get_fact`/`find_fact`/`count_facts`/`list_audit`/`report_status`/`stats`/`default_action` 是只读；重复读取后事实内容、计数、审计条数、报告状态、统计不变。
- 判据（`fault.h`）：`default_action` 是纯查询且永不返回 allow/exempt；`actual_action` 在待处置时为 NONE。
- 探针：`fault.observation_invariant`、`fault.default_action_never_allow`、`effect.observation_invariant`。

## O12 退出码语义严格与进程分类分离
- 判据：对外命令仅用 0/1/2 + 详细信封；0=pass、1=fail/断言失败、2=blocked/unknown；pass 不得非零退出、fail 不得 0。
- 判据：崩溃信号、超时、无法启动、环境错误、信封畸形、summary 伪造/不匹配均不得计为业务拒绝通过；正常业务拒绝（`kind=business_reject`、rc=1、具名 reason、zero_side_effect=true）才是可接受的负例通过。
- 探针：`neg_crash_as_reject`、`neg_timeout_as_reject`、`neg_cannot_start_as_reject`、`neg_assert_fail_distinct`、`pos_business_reject_classified`、`neg_forged_summary`、`neg_malformed_envelope`、`pos_exit_code_semantics`。

## O13 runner 自身不得静默跳过预期检查
- 判据：预期清单中注册/执行缺失的检查器 → 该预期项记为 unknown、reason `checker_unavailable`；不得静默省略或计 pass；summary 必须与 runner 从 case 重算的计数一致。
- 探针：`fault_checker_missing`、`neg_case_missing_not_skipped`、`neg_forged_summary`。

## 证据名 → 位置对照（T5 MPS-16）

| T5 证据名 | 落点（selftest case 同名） |
|---|---|
| pos_legal_empty | `runner/wp05_selftest.py` → `pos_legal_empty` |
| pos_count_formula | `pos_count_formula` |
| ctrl_expected_positive_checked_zero | `ctrl_expected_positive_checked_zero` |
| neg_empty_pass | `neg_empty_pass` |
| neg_overflow | `neg_overflow` |
| neg_crash_as_reject | `neg_crash_as_reject` |
| fault_checker_missing | `fault_checker_missing` |

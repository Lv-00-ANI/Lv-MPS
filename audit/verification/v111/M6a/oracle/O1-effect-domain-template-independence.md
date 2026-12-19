# Oracle O1 — 效果域、处置模板、逐操作记录、稳定 ID、共享写与独立性证据

关联：MPS-07 / MPS-08 / MPS-15 / MPS-38 / MPS-52 / MPS-53 / MPS-54 的 M6a 切片。
依据：D13 §8.3–8.6、§20.4–20.5；T5 MPS-38/54；冻结 `kernel/effect.h`（规则文字、结构字段、错误 token 宏）、`kernel/binding.h`、`plugin/disposal.h`。探针：M6a-P01（模板/域/begin/共享写/独立性）、M6a-P02（生命周期）。

## 规则（oracle）

1. **模板不可变**：`register_template` 要求 id/version 非零；同 (id,version) 且规范内容相同 → `LV_OK` 且 `content_hash` 相同；同 (id,version) 不同内容 → `LV_E_TYPE_MISMATCH / LV_REASON_VERSION_MISMATCH / effect.template_conflict`，不覆盖。IN_BOUND 必须 INVERSE+VERIFIED_INVERSE+shadow_required=1（模板 flags 带 SHADOW_REQUIRED）；OUT_OF_BOUND 必须 COMPENSATION+FORWARD_COMPENSATION（shadow 不要求）。缺失模板 → `LV_E_OUT_OF_SCOPE / LV_REASON_MISSING_COVERAGE / effect.template_missing`。
2. **域**：`create_domain` 得 OPEN、domain_id≠0、计数 0、responsible_hash=FNV(responsible)。`close_domain` 在存在 REGISTERED 贡献时拒绝且状态保持 OPEN；只剩 APPLIED/UNKNOWN/PENDING 时可关闭 → state=CLOSED、flags PENDING_EXTERNAL、closed_at≠0、pending_contributions≥1，记录/贡献/待定不删除；关闭后不可 reopen、不可 begin、不可再次 close；`get_domain` 仍可读。
3. **begin 先持久后发 id**：成功 → state/record_state=REGISTERED、`persisted=1`、`achieved_durability>=required`、contribution_id/disposal_record_id 非零且等于 `disposal.record_id`、record_generation=1。贡献记录字段完整：domain/task/instance/resource_owner/exec_gen/op/commit_ref/target_ref(≠NULL)/target_generation/expected_version/version/deps/read_set/write_set/observable/responsible/responsible_hash/idempotency_scope/dedup_key/shadow_required/idempotent 标志；`content_hash≠0`。逐操作记录字段完整：contribution_id/record_generation=1/template_id+version+hash/entry 身份持久化（kind/path_class/api_version/entry_ref+hash/provider_id_hash/provider_version）/baseline 字节逐字节=输入/compensation/canonical_input/target_ref/responsible/response_deadline/content_hash≠0。readonly/未登记 op 不可 apply（无可用 id）。
4. **同 op 幂等/冲突**：同 op 同规范内容重复 begin → `LV_OK`、同 contribution_id/disposal_record_id，带 `BEGIN_RESULT_FLAG_IDEMPOTENT`；同 op 异内容 → `LV_E_TYPE_MISMATCH / LV_REASON_VERSION_MISMATCH / effect.record_conflict` 且 out 零 id。idempotency scope 超出模板范围 → 非 OK 零 id；IN_BOUND 缺 baseline → 非 OK 零 id。
5. **共享写/别名**：begin flags SHARED_WRITE 或 ALIASED 冻结进贡献/记录；后续 dispose 对该贡献在无 EXCLUSIVE_RECOVERY_RIGHT 时 → `LV_E_OUT_OF_SCOPE / LV_REASON_OUT_OF_SCOPE / effect.shared_write_no_exclusive`，零入口调用、状态仍 APPLIED。EXCLUSIVE_RECOVERY_RIGHT 可被记录（正例由其它流程覆盖）。
6. **独立性证据**：`put_independence_evidence` 要求 a/b 为存在贡献（域/执行代匹配）；status=PROVEN 时 tests_run 必须包含 `LV_INDEPENDENCE_TEST_REQUIRED` 全部位且 forward_commutative/inverse_a_valid_after_b/inverse_b_valid_after_a/undo_a_after_b_equals_b/undo_b_after_a_equals_a 全为 1；shared_write 或 alias 为 1 时 exclusive_recovery_right 必须为 1，否则拒绝或结果 status=CONFLICT；成功返回 evidence_id≠0、content_hash≠0，observer 原样保留、observed_at 由服务赋值；`get_independence_evidence` 取回同 id/hash/scale/tests；未知 id → `LV_E_STALE_HANDLE / LV_REASON_HANDLE_STALE / effect.evidence_missing`。证据不是授权（不改变 M5 判定）。
7. **M6a-P02 补充**：UNKNOWN apply → contribution UNKNOWN + PENDING_RESPONSIBILITY、≠APPLIED；dispose UNKNOWN → `LV_E_NOT_READY/NOT_READY/effect.pending_no_retry`、attempts=0、零入口调用；export_pending 项 action=0、next_responsible=NULL、resolution=UNKNOWN、responsible 为当前责任人、block_reason≠0；cap=0 → `LV_E_ARENA_FULL` 且 `out_count=total`（不得报成功）。

## 负例与反例（必须出现）

- 同版本改内容被覆盖/静默成功；边界与可逆性矛盾被放行；缺模板/缺 baseline 仍发起 apply；重复同 op 异内容得到新 id；共享写无排他权仍执行逆（抹去他人合法写）；独立性 PROVEN 缺必需 tests 或 shared_write 无排他却被接受；未知 evidence id 返回成功。
- 影子未通过就 apply 且真实目标改变；apply 前无登记记录；begin 失败仍发 id。

## 歧义/裁定

- `begin` 重复同内容：头错误映射有 record_exists/NOT_READY 字样，但实现/报告/语义为幂等成功返回既有 ids；按 `LV_OK + IDEMPOTENT` 断言（本 oracle 采用），并在 report 记录此口径。
- `lv_effect_ops` 入口符号在头内未声明原型；探针 extern 声明 `const lv_effect_ops *lvmps_effect_ops_v1(void)`（冻结符号名）并登记依赖。

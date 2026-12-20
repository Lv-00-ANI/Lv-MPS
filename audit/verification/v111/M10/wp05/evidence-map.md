# WP-05 证据名 → case 对照

| 证据名/主题 | probe | case 名 | 来源 |
|---|---|---|---|
| T5 pos_legal_empty | wp05-runner-selftest | `pos_legal_empty` | T5:MPS-16 |
| T5 pos_count_formula | wp05-runner-selftest | `pos_count_formula` | T5:MPS-16 |
| T5 ctrl_expected_positive_checked_zero | wp05-runner-selftest | `ctrl_expected_positive_checked_zero` | T5:MPS-16 |
| T5 neg_empty_pass | wp05-runner-selftest | `neg_empty_pass` | T5:MPS-16 |
| T5 neg_overflow | wp05-runner-selftest | `neg_overflow` | T5:MPS-16 |
| T5 neg_crash_as_reject | wp05-runner-selftest | `neg_crash_as_reject` | T5:MPS-16 |
| T5 fault_checker_missing | wp05-runner-selftest | `fault_checker_missing` | T5:MPS-16 |
| 补充：未知数、原因可见 | wp05-runner-selftest | `pos_unknowns_counted_blocked`, `pos_unknowns_reason_visible` | T5:MPS-16 |
| 补充：警告不改投影 | wp05-runner-selftest | `pos_count_formula`（warn 对照） | D13 §13 |
| 补充：超时/无法启动/断言失败/畸形信封/业务拒绝 | wp05-runner-selftest | `neg_timeout_as_reject`, `neg_cannot_start_as_reject`, `neg_assert_fail_distinct`, `neg_malformed_envelope`, `pos_business_reject_classified` | T5 §1.4 |
| 补充：伪造/缺失 summary 检测 | wp05-runner-selftest | `neg_forged_summary` | D13 §13 |
| 缺失检查器/decider/错误/非法判决/预算/证据信封 | wp05-diag | `diag.*`（10 cases） | D13 §13 / judge.h |
| 故障事实、证据拷贝/摘要、重复、审计、缺失、非法、报告、最小投影、观测不变 | wp05-fault | `fault.*`（17 cases） | D13 §13 / fault.h |
| 效果贡献证据、blob 篡改拒绝、幂等/冲突、缺失、观测不变、effect→fault | wp05-effect | `effect.*`（12 cases） | D13 §13 / effect.h |

权威列表见每次 run 的 `result.json.probes[*].cases` 与 `evidence_map`。

# WP-05 共享 runner 与既有 suite 统一接入说明（供 WP-19）

本任务只新增 `tests/v111/independent/m10/wp05/runner/wp05_runner.py`，**未改** M0–M9 既有 runner 与旧证据。

## 1 现状缺口（M9 REV1.0 之后仍在的共享工具缺口）

| 既有库（示例） | 现状 | 与 D13 §13/T5 MPS-16 的差距 |
|---|---|---|
| `m0v_common.py`（m1v…m6b/m7v 同型） | `finish()`：`formula_ok=(checked==passes+failures) and (expected==checked+blocked)`；`expected==0 → fail`；`checked==0 → fail` | 无 unknowns；无 overflow 标志/字段；无合法空集独立证据通道；无 `count_formula`/`expected_source` 等字段；summary 不能被 runner 重算校验 |
| `m6av_common.py` | 同上（`failures` 合并 fail/error；无 unknowns/overflow） | 同上 |
| `m6cv_common.py` | summary 有 `count_formula_ok`，无 unknowns/overflow | 同上；`expected==0` 仍 fail |
| 既有 `result.json` | 各 suite 自写 probes/exit_criteria | 多数无顶层 `suite` 信封，无 `unknowns/overflow/overflow_fields`，无公式/退出码自校验 |

## 2 新共享库接口（`wp05_runner.py`）

- case 记录（D13 §13 最小字段）：`probe, case, status, object, version, domain, expected, expected_source, checked, warnings, reason, disposition, op, target, detail`。`status ∈ {pass, fail, unknown, blocked}`。
- `evaluate_cases(probe_id, cases, legal_empty_evidence=None, reported_summary=None)`：从 case 重算 expected/checked/passes/failures/unknowns/blocked/warnings；校验 `checked == passes + failures + unknowns`、`expected == checked + blocked`；溢出饱和并置 `overflow/overflow_fields/count_saturated`；`expected==0` 仅在有独立空集证据时 pass；`expected>0 & checked==0` 失败；unknown → blocked（退出码 2）；warnings 不改变投影；若传 `reported_summary` 则逐字段比对（防伪造/不一致 summary）。
- `legal_empty_evidence(source, method, expected_set_size=0, observed_count=0, independent=True, digest=None)`：合法空集的独立证据对象。
- `classify_child(result)`：子进程分类 `pass / business_reject / assertion_failure / unknown_outcome / crash_signal / timeout / cannot_start / malformed_envelope / environment_error`；summary 不可信，必须由 case 重算；rc 与信封不一致 → `malformed_envelope`。
- `negative_acceptance(classification)`：只有 `business_reject`（rc=1 + 具名 reason + zero_side_effect=true）才是可接受的负例通过。
- `CheckRegistry.register/execute(expected_items)`：预期清单驱动；缺失/报错检查器 → case `unknown` + reason `checker_unavailable`/`checker_error`，绝不静默跳过。
- `validate_result_document(doc)`：对落盘 `result.json` 的 `suite` 复核公式/溢出/退出码/未知数等。
- `exit_code_for(verdict)`：0/1/2。

## 3 迁移步骤（WP-19 单写者执行）

1. 在共享位置（由 lead/WP-19 指定，如 `tests/v111/independent/runner/`）复制或导入 `wp05_runner.py`；不要回改旧 run。
2. 各 suite 的 `finish()/probe_entry()` 用 `evaluate_cases()` 替换手写计数；旧 case 增补 `expected_source/reason/disposition/op/object/version/domain/target/warnings`（可在 `finish` 时给缺省值，但不得为空字符串）。
3. 旧 `summary` 的 `blocked` 语义保持不变（未执行）；`unknown` 为新增状态。原先 `expected==0 → fail` 的 suite 若确有合法空集，必须提供 `legal_empty_evidence`（独立清单/枚举/摘要）；否则继续 fail。
4. 子进程探针改用 `run_process()+classify_child()`；负例只接受 `negative_acceptance()==accepted`。
5. 每个 suite 的 `result.json` 顶层增加 `suite`（`evaluate_cases` 返回的完整信封）或由 `validate_result_document` 校验的等价结构，并在写后回读校验。
6. WP-19 门报告/矩阵引用新 run 的 `result.json.suite`，并在每个相关 suite 中检查 `unknowns/overflow/overflow_fields/count_formula_ok/verdict/exit_code/reasons` 存在；旧 run 的缺失不作为新证据。

## 4 本 WP-05 run 的 `result.json` 字段（可直接作样例）

`suite.{expected,checked,passes,failures,unknowns,blocked,warnings,count_formula_ok,count_formula,overflow,overflow_fields,summary_mismatch,reasons,verdict,exit_code}`；`probes[*].{classification,cases,envelope,reported_summary,reasons}`；`evidence_map`；`controls`；`gaps`。

注意：本库的 `legal_empty` 证据要求 `expected_set_size==0 && observed_count==0 && independent==True` 且 source/method 非空；旧 suite 不能仅把 `expected=0` 当空集通过。

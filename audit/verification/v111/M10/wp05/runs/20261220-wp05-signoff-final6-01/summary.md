# WP-05 MPS-16 run 20261220-wp05-signoff-final6-01

- backend: 'real-abi'; build_ok=True compile_ok=True mode=fresh-in-private-build
- target: commit '4963737ba9fff1c252fcb73857815bbb903683f6' dirty=True tree_hash='9f4a6ea065556fd8' lib_sha256='85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3'
- suite verdict: **pass** (exit_code=0)
- counts: expected=55 checked=55 passes=55 failures=0 unknowns=0 blocked=0
- count_formula_ok=True overflow=False overflow_fields=[]
- warnings=0; reasons=[]
- freeze: checked=25 expected=25 all_match=True lead_all_match=True manifest_sha256=35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e

## Probes

| probe | kind | classification | envelope verdict | expected/checked/p/f/u/b |
|---|---|---|---|---|
| wp05-diag | probe | pass | pass | 10/10/10/0/0/0 |
| wp05-fault | probe | pass | pass | 17/17/17/0/0/0 |
| wp05-effect | probe | pass | pass | 12/12/12/0/0/0 |
| wp05-runner-selftest | runner-selftest | pass | pass | 16/16/16/0/0/0 |

## T5 evidence map

- 'pos_legal_empty': wp05-runner-selftest=pass
- 'pos_count_formula': wp05-runner-selftest=pass
- 'ctrl_expected_positive_checked_zero': wp05-runner-selftest=pass
- 'neg_empty_pass': wp05-runner-selftest=pass
- 'neg_overflow': wp05-runner-selftest=pass
- 'neg_crash_as_reject': wp05-runner-selftest=pass
- 'fault_checker_missing': wp05-runner-selftest=pass

## Gaps

- MPS-16 主门验证侧探针仅在本 WP-05 run 内成立；不关闭 G5，不关闭其他 MPS。
- 既有 M0-M9 suite runner（m0v_common.py 等）把 expected==0 一律判 fail，且无 unknowns/overflow 字段；本任务不改旧 runner/旧证据，统一迁移见 runner-integration.md（WP-19 集成）。
- D-3 gate-origin 全字段故障 observer 尚未落地（WP-06/C1）；本 WP 只验证 M0 minimal -> M6a MINIMAL_PROJECTION 有损投影被显式标记。
- 断电/介质耐久 U3、真实外部服务 U8 不在本 WP 范围；整项签收受 U1/U10 约束。
- 预检 run 仅代表当时工作树；正式 signoff 仅在 result.json.freeze 存在且 25 项清单 all_match=true 时成立。

# WP-05 MPS-16 run 20261220-4963737ba9ff-real-abi-prebuilt-snapshot-01

- backend: 'real-abi'; build_ok=True compile_ok=True mode=prebuilt-snapshot
- target: commit '4963737ba9fff1c252fcb73857815bbb903683f6' dirty=False tree_hash='e3b0c44298fc1c14' lib_sha256='99ea756338c0c93f628f7f098fdf9bc91c6d9ecef4d33cfeb270b93c11f661da'
- suite verdict: **fail** (exit_code=1)
- counts: expected=55 checked=55 passes=54 failures=1 unknowns=0 blocked=0
- count_formula_ok=True overflow=False overflow_fields=[]
- warnings=0; reasons=['failures_present']

## Probes

| probe | kind | classification | envelope verdict | expected/checked/p/f/u/b |
|---|---|---|---|---|
| wp05-diag | probe | pass | pass | 10/10/10/0/0/0 |
| wp05-fault | probe | pass | pass | 17/17/17/0/0/0 |
| wp05-effect | probe | assertion_failure | fail | 12/12/11/1/0/0 |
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
- 本 run 为当前工作树预检（树含其他 lane 未提交改动）；正式 signoff 须等 lead 冻结通知后在新 run-id 重跑。

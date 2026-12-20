# WP-05 MPS-16 run 20261220-4963737ba9ff-real-abi-01

- backend: 'real-abi'; build_ok=False compile_ok=False
- target: commit '4963737ba9fff1c252fcb73857815bbb903683f6' dirty=False tree_hash='e3b0c44298fc1c14' lib_sha256='None'
- suite verdict: **fail** (exit_code=1)
- counts: expected=4 checked=4 passes=0 failures=4 unknowns=0 blocked=0
- count_formula_ok=True overflow=False overflow_fields=[]
- warnings=0; reasons=['failures_present']

## Probes

| probe | kind | classification | envelope verdict | expected/checked/p/f/u/b |
|---|---|---|---|---|
| wp05-diag | probe | cannot_start | None | None/None/None/None/None/None |
| wp05-fault | probe | cannot_start | None | None/None/None/None/None/None |
| wp05-effect | probe | cannot_start | None | None/None/None/None/None/None |
| wp05-runner-selftest | runner-selftest | cannot_start | None | None/None/None/None/None/None |

## T5 evidence map

- 'pos_legal_empty': MISSING
- 'pos_count_formula': MISSING
- 'ctrl_expected_positive_checked_zero': MISSING
- 'neg_empty_pass': MISSING
- 'neg_overflow': MISSING
- 'neg_crash_as_reject': MISSING
- 'fault_checker_missing': MISSING

## Gaps

- MPS-16 主门验证侧探针仅在本 WP-05 run 内成立；不关闭 G5，不关闭其他 MPS。
- 既有 M0-M9 suite runner（m0v_common.py 等）把 expected==0 一律判 fail，且无 unknowns/overflow 字段；本任务不改旧 runner/旧证据，统一迁移见 runner-integration.md（WP-19 集成）。
- D-3 gate-origin 全字段故障 observer 尚未落地（WP-06/C1）；本 WP 只验证 M0 minimal -> M6a MINIMAL_PROJECTION 有损投影被显式标记。
- 断电/介质耐久 U3、真实外部服务 U8 不在本 WP 范围；整项签收受 U1/U10 约束。
- 本 run 为当前工作树预检（树含其他 lane 未提交改动）；正式 signoff 须等 lead 冻结通知后在新 run-id 重跑。

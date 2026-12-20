# M10 WP13-14 independent run 20261220-precheck-real-abi-05

- 状态: **fail**（precheck/pre-freeze；非正式 signoff）
- 时间: 2026-12-20T08:07:36.416594
- git HEAD: 4963737ba9fff1c252fcb73857815bbb903683f6 (dirty=False)
- lib sha256: a8d142ef6fac2da019a5ddd2d973375bca5b51a8fdd1ae9e402b653c1e9ee203

| 探针 | 状态 | 用例 | 通过 | 失败 | 阻塞 | 失败用例 |
|---|---|---:|---:|---:|---:|---|
| M10-WP13-AUTH | fail | 46 | 43 | 3 | 0 | parent_change_supersede_mid_chain_grant_to_v2, parent_change_old_pinned_descendant_fails_closed, parent_change_reissued_descendant_grant_issued |
| M10-WP13-UNIT | pass | 34 | 34 | 0 | 0 |  |
| M10-WP14-BEHAVIOR | blocked | 36 | 35 | 0 | 1 | fault_crash_after_success_before_publish |

未覆盖/限制:
- MPS-20/21/24 formal signoff waits for the lead freeze; precheck runs are not signoff.
- MPS-20: reference cycle at authorization layer is structurally impossible via the issued-grant API; the probe asserts a descendant-parent supersede cycle attempt is rejected; structural cycle chain is covered by WP13-UNIT.
- MPS-20 parent-change/expiry fault injection beyond mid-chain revoke is not executed here (WP-17 lifespan/recovery scope).
- MPS-21 internal recursion termination is explicitly unchecked by the public analyzer (LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED); only bounded cross-unit depth 64/65 is evidenced; no proof of internal recursion termination is claimed.
- MPS-24 crash-after-success-before-publish is blocked: requires durable store/crash-restart integration (M6b/WP-17); cancel race is a bounded probe-level model only, not a kernel guarantee.
- MPS-24 oracle verdicts are probe-oracle judgments over a fixed common observation basis; they are not a public compatibility API or a proof of behavioural equivalence.

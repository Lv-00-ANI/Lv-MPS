# M10 WP13-14 independent run 20261220-precheck-real-abi-01

- 状态: **blocked**（precheck/pre-freeze；非正式 signoff）
- 时间: 2026-12-20T07:58:03.331008
- git HEAD: 4963737ba9fff1c252fcb73857815bbb903683f6 (dirty=False)
- lib sha256: 99ea756338c0c93f628f7f098fdf9bc91c6d9ecef4d33cfeb270b93c11f661da

| 探针 | 状态 | 用例 | 通过 | 失败 | 阻塞 | 失败用例 |
|---|---|---:|---:|---:|---:|---|
| M10-WP13-AUTH | blocked | 0 | 0 | 0 | 0 |  |
| M10-WP13-UNIT | blocked | 0 | 0 | 0 | 0 |  |
| M10-WP14-BEHAVIOR | blocked | 0 | 0 | 0 | 0 |  |

未覆盖/限制:
- MPS-20/21/24 formal signoff waits for the lead freeze; precheck runs are not signoff.
- MPS-20: reference cycle at authorization layer is structurally impossible via the issued-grant API; the probe asserts a descendant-parent supersede cycle attempt is rejected; structural cycle chain is covered by WP13-UNIT.
- MPS-20 parent-change/expiry fault injection beyond mid-chain revoke is not executed here (WP-17 lifespan/recovery scope).
- MPS-21 internal recursion termination is explicitly unchecked by the public analyzer (LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED); only bounded cross-unit depth 64/65 is evidenced; no proof of internal recursion termination is claimed.
- MPS-24 crash-after-success-before-publish is blocked: requires durable store/crash-restart integration (M6b/WP-17); cancel race is a bounded probe-level model only, not a kernel guarantee.
- MPS-24 oracle verdicts are probe-oracle judgments over a fixed common observation basis; they are not a public compatibility API or a proof of behavioural equivalence.

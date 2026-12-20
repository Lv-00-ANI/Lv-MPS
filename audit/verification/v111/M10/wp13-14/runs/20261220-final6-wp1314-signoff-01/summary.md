# M10 WP13-14 independent run 20261220-final6-wp1314-signoff-01

- 状态: **blocked**（formal signoff；冻结构建）
- 时间: 2026-12-20T09:53:32.210117
- git HEAD: 4963737ba9fff1c252fcb73857815bbb903683f6 (dirty=False)
- lib sha256: 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3
- frozen_build: /var/tmp/lv-mps-lead-final6/v111

| 探针 | 状态 | 用例 | 通过 | 失败 | 阻塞 | 失败用例 |
|---|---|---:|---:|---:|---:|---|
| M10-WP13-AUTH | pass | 47 | 47 | 0 | 0 |  |
| M10-WP13-UNIT | pass | 34 | 34 | 0 | 0 |  |
| M10-WP13-CYCLECHAIN | pass | 6 | 6 | 0 | 0 |  |
| M10-WP14-BEHAVIOR | blocked | 36 | 35 | 0 | 1 | fault_crash_after_success_before_publish |

未覆盖/限制:
- Formal signoff run over the frozen build and freeze SHA manifest; crash case remains blocked (WP-17).
- MPS-20: reference cycle at authorization layer is structurally impossible via the issued-grant API; the probe asserts a descendant-parent supersede cycle attempt is rejected; structural cycle chain is covered by WP13-UNIT.
- MPS-20 expiry/response-deadline fault injection is not executed here (WP-17 lifespan/recovery scope); mid-chain revoke and parent supersede are covered.
- MPS-21 internal recursion termination is explicitly unchecked by the public analyzer (LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED); only bounded cross-unit depth 64/65 is evidenced; no proof of internal recursion termination is claimed.
- MPS-24 crash-after-success-before-publish is blocked: requires durable store/crash-restart integration (M6b/WP-17); cancel race is a bounded probe-level model only, not a kernel guarantee.
- MPS-24 oracle verdicts are probe-oracle judgments over a fixed common observation basis; they are not a public compatibility API or a proof of behavioural equivalence.

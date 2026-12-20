# M10 WP-09 independent run 20261220-precheck-real-abi-07

- mode: **precheck**; evidence: precheck/pre-freeze (not signoff)
- verdict: **blocked**
- started: 2026-12-20T09:13:17.176640; finished: None
- git HEAD: 4963737ba9fff1c252fcb73857815bbb903683f6 (dirty=True)
- lib sha256: None
- freeze: null

| probe | status | cases | pass | fail | blocked | failed cases |
|---|---|---:|---:|---:|---:|---|
| M10-WP09-STATIC | pass | 6 | 6 | 0 | 0 |  |

## not covered / limits

- Precheck evidence only until the lead publishes the new frozen 15-item SHA manifest and a signoff run is executed against it.
- MPS-14/42 whole items are not closed by this slice; U3 power-loss/durability is external and not executed.
- CIC approved external version U5 is not established here; the boot-installed current CIC decider is used and independently queried.
- lookup ambiguity (>1 active instance for the exact same (cells,gate) key) is not constructible via public boot; no-match/mismatch/before-instance/post-fini/surviving-peer are covered. M10-WP09-LOOKUP is an internal-seam probe, not public ABI.
- compare_snapshot validates the LVMPS-TS container header/hashes only (not payload semantics); crafted anchors are header-valid, and legal second-state evidence comes from real derived registries + import replay.
- Durable git snapshot repository/segments/anchors and full crash-recovery orchestration are M6b scope; only compare_snapshot <-> real recovery first-diff offset alignment on one anchor/current pair (plus equal control) is evidenced here.

Raw compile/run logs and binary SHA-256 are under probes/ and result.json; this run directory is append-only.

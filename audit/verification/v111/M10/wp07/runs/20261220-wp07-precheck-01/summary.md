# M10 WP-07 independent run 20261220-wp07-precheck-01

- mode: **precheck**; evidence: precheck (not signoff)
- overall: **pass**
- started: 2026-12-20T09:40:21.247697; finished: 2026-12-20T09:40:53.609083
- git HEAD: 4963737ba9fff1c252fcb73857815bbb903683f6 (dirty=True)
- build: {"rc": 0, "timed_out": false, "elapsed": 19.438291, "probes_rc": 0}
- freeze: none (precheck)
- totals: {"cases": 321, "passes": 321, "failures": 0, "blocked": 0}
- notes: precheck mode: working tree may be dirty; NOT a signoff

| entry | status | cases | pass | fail | blocked | failed cases |
|---|---|---:|---:|---:|---:|---|
| M10-WP07-STATIC | pass | 26 | 26 | 0 | 0 |  |
| M10-WP07-P01 | pass | 114 | 114 | 0 | 0 |  |
| M10-WP07-P02 | pass | 89 | 89 | 0 | 0 |  |
| M10-WP07-P03 | pass | 61 | 61 | 0 | 0 |  |
| M10-WP07-P04 | pass | 31 | 31 | 0 | 0 |  |

## not covered / limits

- Precheck evidence only until the lead publishes the new frozen 15-item SHA manifest and a signoff run is executed against it.
- MPS-30/53 whole items are not closed by this WP-07 slice; residual MPS-30 fixed-point/implicit-privilege/replacement and MPS-53 outbox items require the lead's T5 matrix and other WPs.
- resource is AVAILABLE-only and scheduler/verify_hooks are declaration-only: their artifacts are absent by contract; verify_hooks was exercised only through an independent hostile/optional fixture, not a product artifact.
- Same wrapper .so supports one active loaded instance per process mapping (duplicate direct init returns NOT_READY); simultaneous loading of the same wrapper into two independent loader instances is not covered as a supported deployment.
- The M1 seven-material boot group seal/commit was not re-run here; this WP checks the unchanged M1 catalogue and real-loader loading of the old wrappers. M1 group evidence is maintained by WP-03/M1.
- bridge/bridge_python share LVMPS_BRIDGE_SYMBOL; per-handle RTLD_LOCAL resolution and both host-owned table pointers are verified. Other language bridges, interpreter lifecycle and cross-process bridge paths are out of WP-07 scope.
- U3 power-loss durability, real multi-process/kernel isolation (U6), GPU/Lean (U7) and external evidence are out of scope for this slice.
- No implementation tests, implementation expected tables or internal headers were used by the independent probes; the probes use public ABI only.

Raw build/compile/run logs: `raw/`. Observed artifact SHA-256: `observed-artifacts-sha256.txt` (not a lead freeze manifest).

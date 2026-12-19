# M4 evidence template (run-level)

Every M4 acceptance/signoff run writes an append-only directory
`audit/verification/v111/M4/runs/<run-id>/` containing:

| File | Content |
|---|---|
| `env.md` | run-id, backend, commit/tree_hash/dirty, lib SHA-256, kplug dir, BUILD, toolchain, oracle/independence statement, command, evidence policy |
| `result.json` | target, environment, `probes[]` (verdict, expected/checked/passes/failures/blocked, binary/script SHA-256, cases), `exit_criteria` EU1-EU9, `mps_slice`, `legacy_309_counted=false`, uncovered, timestamps |
| `summary.md` | human-readable summary tables and verdict |
| `raw/<id>.log` | full stdout/stderr of each probe; build/compile logs |

Rules:
- Append-only: never overwrite an existing run-id; use a new run-id for each retry/signoff.
- A run is **real-abi** only if it built the real library/plugins from the frozen tree and ran real probes; `planning` runs are self-checks and are never acceptance evidence.
- Probe pass requires expected>0, checked>0, count formula `checked=passes+failures`, `expected=checked+blocked`, failures=0, blocked=0, no timeout/signal/start_error.
- Negative cases require the named reason/detail AND verified zero side effect; timeout/signal/start/compile failure is not a successful rejection.
- Signoff requires M4 implementation lanes to stop writing and the lead to freeze the snapshot (tree/lib/kplug SHA); record those SHAs in `env.md`/`report.md`.
- The report must list: evidence runs, source freeze identity (tree/lib SHA), EU/MPS slice status, uncovered items, contract gaps/defects found, residual risks.

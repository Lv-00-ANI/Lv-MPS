# M3 evidence template

Each acceptance run writes one append-only directory:

    audit/verification/v111/M3/runs/<YYYYMMDD>-<commit12>[-dirty-<tree8>]-<backend>-NN/

Files:

| File | Content |
|---|---|
| env.md | run_id, backend, git commit/dirty/tree_hash, v111 lib SHA-256, kplug SHA-256, WSL/GCC/make/git, exact command, oracle/independence statement, evidence policy |
| result.json | authoritative judgement: target hashes, probes[] (verdict, expected/checked/passes/failures/blocked, cases[], exit/signal/timeout, binary_sha256, raw log), exit_criteria (EU1-EU9), mps_slice, uncovered, legacy_309_counted=false |
| summary.md | human-readable probe table, EU/MPS-slice table, verdict, uncovered |
| raw/build-v111.log | real build output (v111-build/v111-cic/v111-plugins) |
| raw/build-user-fixtures.log | fixture build |
| raw/M3-Pxx.log | probe stdout (JSON lines) + stderr + exit/signal/timeout |
| raw/M3-Pxx.compile.log | only when a probe fails to compile (that probe is recorded blocked) |

Rules:

- Run directory is created exclusively; an existing run-id is never overwritten (runner exits 3).
- Planning runs never count as acceptance; only real-abi runs after lane freeze + lead snapshot notice.
- A probe summary that claims pass is post-checked by the runner: expected>0, checked>0,
  checked==passes+failures, expected==checked+blocked, no failures/blocked, no timeout/signal/start error,
  exit code 0; otherwise forced to fail.
- Record the signoff run-id, tree_hash, lib SHA-256 and kplug SHA-256 in README/report and compare with
  the lead's frozen snapshot.
- Uncovered items and remaining risks are listed in result.json.uncovered and the final report; a run
  never closes an MPS item or a G gate.

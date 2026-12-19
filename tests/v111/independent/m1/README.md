# M1 independent verification probes (V lane, task-19)

Independent real-public-ABI probes for the M1 slice (initial materials + minimal
governed closure). Separate from the M0 probes in
`tests/v111/independent/probes/` and from all implementation tests.

## Rules

- Probe sources include only `include/lvmps/**` public headers and probe-local
  headers; never `src/v111/internal/**`, implementation tests, or old
  `src/runtime/` headers (`scripts/static_surface_probe.py` S3 checks this).
- Oracle comes from D13 v1.11 / P-013 / T5 and
  `audit/verification/v111/M1/oracle/O1-O8`; no implementation expected table and
  no old `tests/negative/expected.json` is read or counted (S4).
- Evidence is written append-only under
  `audit/verification/v111/M1/runs/<run-id>/`; runs are never overwritten.
- Real acceptance runs build `liblvmps_v111.a` + the seven initial-material
  `kplug_*.so` in a private `BUILD` and load them from
  `$(BUILD)/v111/kplug` (env `LVMPS_V111_KPLUG_DIR`). Compile failure, timeout,
  signal or start failure is never a successful rejection.

## Layout

| Path | Purpose |
|---|---|
| `config/probes.conf` | probe registry (id, kind, name, source, timeout) |
| `probes/m1_p01_initial.c` | EU1 initial materials: catalogue/plan/order/load/failure cleanup |
| `probes/m1_p02_roots.c` | EU2 base roots, chain closure, cycle/self-certification rejection |
| `probes/m1_p03_cic.c` | EU3 CIC model binding: tri-state/budget/malformed/missing decider |
| `probes/m1_p04_constraint.c` | EU3 base catalogue + compiled allow view semantics/versioning |
| `probes/m1_p05_auth.c` | EU4 kernel default auth minimal, explicit vs missing, fail-closed |
| `probes/m1_p06_commit.c` | EU5 check+reserve commit, race, hook version change, zero callback |
| `probes/m1_p07_cplugin.c` | EU6 C direct user plugin: governed call, checker hook, lifecycle |
| `probes/m1_p08_task.c` | EU7 restricted task admit/reject/settle, quota, stop/parent stop |
| `probes/m1_p09_fault.c` | EU8 fault facts, append-only/capacity, UNKNOWN, phases, default disposition |
| `probes/m1_fixture.[ch]` | real host objects + initial-material plan/image; kplug dir resolution |
| `probes/m1_helpers.[ch]` | USER checker/type registration, task binding, target callback helpers |
| `probes/m1_model.[ch]` | independent lvcic-model v1 canonical encoder (matches published sample bytes) |
| `fixtures/m1_user_*.c` | probe-built real C user plugins (business/checker/nocall/badabi/privclaim) |
| `scripts/run_all.py` | runner + append-only evidence writer (`real-abi` / `planning`) |
| `scripts/static_surface_probe.py` | M1-P10 static surface/scope/independence checks (S1-S9) |
| `scripts/runner_selftest.py` | M1-P11 runner/diagnostic honesty self-test (R1-R7) |
| `scripts/build_fixtures.sh` | builds user-plugin fixture .so files |
| `scripts/syntax_check.sh` | C17 -Werror syntax check of probes/fixtures against public headers |
| `Makefile` | manual probe build (runner is the primary path) |

## Run

```sh
# full real-ABI run in WSL (needs M1 implementation and v111-plugins target):
python3 tests/v111/independent/m1/scripts/run_all.py \
  --backend real-abi --build-root /var/tmp/lv-mps-m1v
# harness/static self-check only (NOT acceptance):
python3 tests/v111/independent/m1/scripts/run_all.py \
  --backend planning --build-root /var/tmp/lv-mps-m1v-plan
# fast syntax check:
bash tests/v111/independent/m1/scripts/syntax_check.sh
```

Runner exit codes: 0 all pass, 1 fail/error, 2 blocked, 3 run-id already exists.
`result.json` `exit_criteria` is the authority per run; `planning` runs never
count as M1 acceptance evidence.

## Status

Probes, fixtures, runner and self-checks are on disk and pass syntax + planning
self-checks. The real-ABI run is **pending M1 implementation / initial-material
plug-in build target**; see `audit/verification/v111/M1/README.md`.

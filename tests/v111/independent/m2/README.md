# M2 independent verification probes (V lane, task-30)

Independent real-public-ABI probes for the M2 slice: complete type registration /
checker chains / compiled check views / type snapshots and recovery; CIC
IND/CONSTRUCT/CASE/FIX, decider pool/cache/invalidation; ownership description
and base type catalogue; MPS-41/42/43/45/47 M2-slice evidence only.

This directory is derived from the V lane's M1 verification infrastructure
(`tests/v111/independent/m1/**` — same independent verifier lane), with M2
oracles, probe registry, runner criteria and probes. No implementation test,
implementation expected table, old `tests/negative/expected.json` or old 309
result is read or counted.

## Rules

- Probe sources include only `include/lvmps/**` public headers and probe-local
  headers; never `src/v111/internal/**`, implementation tests, or old
  `src/runtime/` headers (`scripts/static_surface_probe.py` S3/S4).
- Oracles `audit/verification/v111/M2/oracle/O1-O10` are derived from D13
  v1.11, T5, P-013, the architecture report §7/§11 and the frozen M2 public
  headers; not from implementation expected tables.
- Evidence is append-only under `audit/verification/v111/M2/runs/<run-id>/`.
- Real acceptance runs build `liblvmps_v111.a` + `libcic.a` and the seven
  initial-material `kplug_*.so` in a private BUILD and link them
  whole-archive + `-rdynamic`; user fixtures are probe-built real C `.so`.
- Compile failure, timeout, signal or start failure is never a successful
  rejection. A skeleton probe that reports BLOCKED is never a pass.

## Layout

| Path | Purpose |
|---|---|
| `config/probes.conf` | probe registry (id, kind, name, source, timeout) |
| `probes/m2_p01_roots.c` | EU1 type/checker chain roots, acyclic, version, composition, self-cert |
| `probes/m2_p02_ownership_version.c` | EU2/EU3 ownership, base catalogue, versioning/supersede |
| `probes/m2_p03_checker.c` | EU4 checker budget/deps/fast-slow/STRICT_HOT/fail-closed |
| `probes/m2_p04_snapshot.c` | EU5 snapshot export/import/restore, no forgery/no resurrection |
| `probes/m2_p05_view_epoch.c` | EU6 compiled view/revalidation/cache invalidation/gate version |
| `probes/m2_p06_cic_frontend.c` | EU7 CIC IND/CONSTRUCT/CASE/FIX tri-state/budget |
| `probes/m2_p07_cic_pool_cache.c` | EU7 CIC pool/cache/concurrency/invalidation/drift |
| `probes/m2_p08_lifecycle.c` | EU8 checker reference protection/base non-replace/lifecycle |
| `probes/m2_p09_fault_atomicity.c` | EU5/EU6 fault injection/atomicity/fault facts |
| `probes/m2_fixture.[ch]` | real host objects, ProgramImage, initial-material plan, kplug dir |
| `probes/m2_helpers.[ch]` | user checker/type registration, task binding, target/fault helpers |
| `probes/m2_model.[ch]` | independent lvcic-model encoder (M1 v1 + M2 extensions) |
| `fixtures/m2_user_*.c` | probe-built real C user plugins |
| `scripts/run_all.py` | runner + append-only evidence writer (real-abi / planning) |
| `scripts/static_surface_probe.py` | M2-P10 static surface / scope / independence (S1-S10) |
| `scripts/runner_selftest.py` | M2-P11 runner/diagnostic honesty self-test (R1-R7) |
| `scripts/build_fixtures.sh`, `syntax_check.sh`, `compile_check.sh` | fixture build / syntax / compile checks |

## Run

```sh
# real-ABI acceptance/signoff in WSL (only after M2 contract freeze + implementation freeze):
make -j8 BUILD=/var/tmp/lv-mps-m2v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m2/scripts/run_all.py \
  --backend real-abi --build-root /var/tmp/lv-mps-m2v
# planning/static self-check only (NOT acceptance):
python3 tests/v111/independent/m2/scripts/run_all.py \
  --backend planning --build-root /var/tmp/lv-mps-m2v-plan
# fast syntax / compile checks:
bash tests/v111/independent/m2/scripts/syntax_check.sh
bash tests/v111/independent/m2/scripts/compile_check.sh
```

Runner exit codes: 0 all pass, 1 fail/error, 2 blocked, 3 run-id already
exists. `result.json.exit_criteria` is the authority per run; `planning` runs
never count as acceptance evidence.

## Status

**M2.V independent verification passed in declared scope (M2 slice only) via
formal real-ABI signoff run
`audit/verification/v111/M2/runs/20261218-e1f1a39dc7b5-dirty-a24f7af6-real-abi-02/`:
11 probes pass, 287/287 cases, EU1–EU8 pass, zero fail/error/blocked/timeout/
signal, `legacy_309_counted=false`; tree_hash `a24f7af6d50eb26e`, lib SHA-256
`3dbe5aeb…b5e3` (matches lead's frozen snapshot). No MPS item or G2/G3/G4/G6
gate is closed; M2 evidence covers only the MPS-41/42/43/45/47 M2 slice.
`…-real-abi-01` (same tree/lib, all pass) is retained as history because its
env.md oracle boilerplate was inherited from M1; run-02 is the final signoff.**

Signoff: P01 28, P02 30, P03 23, P04 54, P05 25, P06 31, P07 26, P08 26,
P09 26, P10 11, P11 7 = 287/287; EU1–EU8 pass. Findings closed: L0-M2-01
(decider descriptor version vs evidence version) and I-1 (snapshot import
dangling element pointers in m2-types). P04 fresh fixtures use copied kplug
dirs under /var/tmp (single decider instance per .so mapping; see
`audit/verification/v111/M2/report.md` §3/§6 for equivalence limits; not a
claim of product cross-process recovery).

| probe | source | oracle | signoff |
|---|---|---|---|
| M2-P01 | `probes/m2_p01_roots.c` | O1 | 28/28 pass |
| M2-P02 | `probes/m2_p02_ownership_version.c` | O2/O3 | 30/30 pass |
| M2-P03 | `probes/m2_p03_checker.c` | O4 | 23/23 pass |
| M2-P04 | `probes/m2_p04_snapshot.c` | O5 | 54/54 pass |
| M2-P05 | `probes/m2_p05_view_epoch.c` | O6 | 25/25 pass |
| M2-P06 | `probes/m2_p06_cic_frontend.c` | O7 | 31/31 pass |
| M2-P07 | `probes/m2_p07_cic_pool_cache.c` | O8 | 26/26 pass |
| M2-P08 | `probes/m2_p08_lifecycle.c` | O9 | 26/26 pass |
| M2-P09 | `probes/m2_p09_fault_atomicity.c` | O4/O6/O8 | 26/26 pass |
| M2-P10 | `scripts/static_surface_probe.py` | O10 | 11/11 pass (S1–S11) |
| M2-P11 | `scripts/runner_selftest.py` | O10 | 7/7 pass (R1–R7) |

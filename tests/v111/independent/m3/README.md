# M3 independent verification probes (V lane, task-41)

Independent real-public-ABI probes for the M3 slice: protocol definitions /
instances / system / module groups / domain table / meta governance; nine-stage
assembly with four-segment provenance and reverse withdrawal; slots five
states / leases / stable broker / identity-sensitive pinning; handover
prepare/drain/fence/commit/abort/retire with revalidation and ordinary vs
controlled compatibility; lifecycle stop/drain/END/two-phase/transfer; retire
guard/tombstones/reference protection/unload; MPS-21 units (atomicity vs
reference depth, root orchestration, public faces, direct edges, layers,
reachable set, cycles, layer-not-priority).

Derived from the same verifier lane's M1/M2 infrastructure
(tests/v111/independent/m1|m2): fixture boot, user fixture plugins and
probe-common are the same pattern; M3 adds the independent protocol/unit hash
models, the kplug service bundle and the M3 probes. No implementation test,
implementation expected table, old tests/negative/expected.json or old 309
result is read or counted.

## Rules

- Probe sources include only include/lvmps/** public headers and probe-local
  headers; never src/v111/internal/**, implementation tests or old
  src/runtime headers (static probe S3/S4/S12).
- Oracles audit/verification/v111/M3/oracle/O1-O9 derive from D13 v1.11, T5,
  P-013, the frozen M3 contract/review and public headers; canonical protocol
  /group/unit hashes, layers and reachable hashes are recomputed by probe-local
  models (m3_proto_model.c, m3_unit_model.c), never by implementation helpers.
- Evidence is append-only under audit/verification/v111/M3/runs/<run-id>/.
- Real acceptance runs build liblvmps_v111.a + libcic.a + the kplug_*.so in a
  private BUILD and link whole-archive + -rdynamic; M3 services are loaded as
  kernel C plugins through the public plugin loader and public ops entry
  functions; user fixtures are probe-built real C .so.
- Compile failure, timeout, signal or start failure is never a successful
  rejection. A skeleton probe that reports BLOCKED is never a pass.
- kplug ops symbols are zero-argument entry functions returning the ops
  pointer (M1 convention); the probe service bundle resolves the symbol then
  calls it.

## Layout

| Path | Purpose |
|---|---|
| config/probes.conf | probe registry (id, kind, name, source, timeout) |
| probes/m3_p01_protocol.c | hash vectors/compat truth table/impl claims/module-group predicates |
| probes/m3_p02_governance.c | instances/attestation/cross-realm/domains/meta install/audit |
| probes/m3_p03_assembly.c | nine stages/four-segment provenance/permutation/rollback/old retention |
| probes/m3_p04_slots.c | five states/leases/epochs/broker backend_gen/identity-sensitive |
| probes/m3_p05_handover.c | handover phases/revalidation/compat/state hooks/residual/isolated |
| probes/m3_p06_lifecycle.c | task plans/stop/drain/END/transfer/observer |
| probes/m3_p07_retire.c | guard/tombstones/no resurrection/base non-retirable/unload_checked |
| probes/m3_p08_unit.c | MPS-21 A.4 vector/layers/cycles/depth/reachable/layer-not-priority |
| probes/m3_fixture.[ch] | real host objects, ProgramImage, initial-material plan, kplug dir |
| probes/m3_services.[ch] | load kplug_*.so via public loader; resolve zero-arg ops entry functions; configure |
| probes/m3_build.[ch] | protocol/unit/slot/handover record builders + evidence |
| probes/m3_proto_model.[ch] | independent protocol/group canonical hash model |
| probes/m3_unit_model.[ch] | independent unit content/reachable hash model |
| probes/m3_helpers.[ch], m3_model.[ch] | user type/checker registration helpers (MPS-45 retire evidence) |
| fixtures/m3_user_*.c | probe-built real C user plugins (business/checker/nocall/badabi) |
| scripts/run_all.py | runner + append-only evidence writer (real-abi / planning) |
| scripts/static_surface_probe.py | M3-P09 static surface / scope / independence (S1-S12) |
| scripts/runner_selftest.py | M3-P10 runner/diagnostic honesty self-test (R1-R8) |
| scripts/build_fixtures.sh, syntax_check.sh, compile_check.sh | fixture build / syntax / compile checks |

## Run

```sh
# real-ABI acceptance/signoff in WSL (only after M3 implementation freeze + lead snapshot):
make -j8 BUILD=/var/tmp/lv-mps-m3v/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m3/scripts/run_all.py \
  --backend real-abi --build-root /var/tmp/lv-mps-m3v
# planning/static self-check only (NOT acceptance):
python3 tests/v111/independent/m3/scripts/run_all.py \
  --backend planning --build-root /var/tmp/lv-mps-m3v-plan
# fast syntax / compile checks:
bash tests/v111/independent/m3/scripts/syntax_check.sh
bash tests/v111/independent/m3/scripts/compile_check.sh
```

Runner exit codes: 0 all pass, 1 fail/error, 2 blocked, 3 run-id already
exists. result.json.exit_criteria is the authority per run; planning runs
never count as acceptance evidence.

## Status

See audit/verification/v111/M3/README.md and report.md for the current run
table and signoff status. This directory contains probes and runner only; no
MPS item or G gate is closed by M3 evidence.

# tests/v111/perf/ -- M8.B performance / hot-path measurement harness

Run inside WSL Ubuntu (Linux acceptance only):

```sh
# build/update the v1.11 library + kplug in an independent BUILD dir
make -j8 BUILD=/var/tmp/lv-mps-m8b v111-plugins v111
# build the two harness binaries (latency: no interposition; obs: --wrap observer)
bash tests/v111/perf/build_perf.sh /var/tmp/lv-mps-m8b
# full measurement run (latency, N/10N observation, strace, static reachability)
python3 tests/v111/perf/run_perf.py --build /var/tmp/lv-mps-m8b --run-id <id>
```

Artifacts are written to `tests/v111/perf/results/<id>/`: `summary.json`, `raw.jsonl`, `commands.json`, `static-reach.json`, strace text files.

## Binaries

- `m8_perf_bench_lat` (`m8_perf_bench.c`, no interposition): per-op wall latency via clock_gettime(CLOCK_MONOTONIC) around the real public API call.
- `m8_perf_bench_obs` (same source + `m8_perf_obs.c`, `-DM8_OBSERVER`, `-Wl,--wrap=malloc/calloc/realloc/free/aligned_alloc/posix_memalign/strdup/strndup/clock_gettime/pthread_mutex_lock/pthread_mutex_unlock`): feeds `lvmps_perf_note_*` only while the harness arms the observation window. Its wall times are not used as latency evidence.

## Scenarios

`gate_only`, `gate_type` (real CIC/type service + user fast checker), `gate_auth` (explicit kernel_default binding M1 fast hook), `gate_type_auth`, `auth_missing` (reject), `slow` (registered LV_HOOK_PATH_SLOW hook: malloc 64B + nanosleep 100us, calls lvmps_perf_note_slow), `strict_hot_slow` (STRICT_HOT rejects before any hook call), `change_rebind` (real auth bind + gate_set_versions), `timer_overhead`.

## Frozen gate finding and batch model

`lvmps_gate_finish` turns a ticket slot into a persistent tombstone and `lvmps_gate_admit` never reuses tombstones; `max_tickets` bounds TOTAL admissions per gate instance and the ticket scan is linear in used slots. The main measurement therefore uses bounded steady-state batches: a fresh real instance per 64 admissions (`max_tickets=64`, batch setup/teardown outside the measured window and observer counters). `--batch-ops B` overrides the batch size for mini host scenarios (`gate_only`, `gate_auth`, ...); `--batch-ops 20000` with iters 1024/10240 is used for single-instance N/10N syscall evidence. Type scenarios are limited to `--batch-ops <= 64` because their existing test host fixes `max_tickets=64`. Init/rebuild/teardown cost is NOT part of the latency numbers; the batch model is declared, not hidden.

## Notes

- Latency samples include two clock_gettime calls for timing; `timer_overhead` measures that floor (p50 16 ns in the 2026-12-19 WSL run).
- N = 1024 ops, 10N = 10240 ops in observation runs (single-batch N/10N: `--batch-ops 20000`).
- `m8_static_reach.py` builds a direct-call graph from `lvmps_gate_invoke`, `lvmps_gate_admit`, `lvmps_gate_finish`, `ts_type_check_evaluate`, `auth_hook_evaluate`, `lvmps_auth_model_hook_eval_locked` and reports banned symbols and unresolved indirect call sites.
- `m8_perf_obs` feeds `lvmps_perf_note_admit` only for admitted operations and `note_reject` for rejected ones; change_rebind is not counted as an admission.

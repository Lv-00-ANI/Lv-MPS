# src/v111/kernel/diag/ -- optional hot-path/perf observation facility

- Status: implemented M8.B (task-68). Internal-only observation surface; no `include/lvmps/` header was added or changed.
- Files: `perf_diag.c` (implementation), `../internal/diag/perf_internal.h` (internal API).
- Default: disabled (`lvmps_perf_flags() == 0`). With the facility disabled, every note call is one relaxed atomic flag load and returns; no allocation, no lock, no syscall, no queue.
- Counters (lock-free atomics over fixed storage): admits, rejects, fast_hooks, slow_calls/slow_ns/slow_max_ns, meta_events, task_records, alloc_calls/alloc_bytes, syscalls, lock_calls, clock_calls.
- Optional bounded trace ring (64 slots, per-slot sequence, newest events retained); trace is separately switched and reports trace_events / trace_dropped / trace_count.
- Budgets: `lvmps_perf_budget` with per-dimension limits (UINT64_MAX = unbounded); `lvmps_perf_budget_check()` returns a violation bitmask against a snapshot. It never changes a verdict, ticket, authorization or type decision.
- Wiring: the facility records only. Frozen hot-path files (gate/type/auth) were not edited in M8.B; the perf harness feeds notes from its observer window and from a real user fast checker. Hot-path owners may add note calls later without changing verdicts.
- Evidence: `tests/v111/perf/` harness and `audit/implementation/v111-m8-perf-report.md`.

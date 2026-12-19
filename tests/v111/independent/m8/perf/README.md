# tests/v111/independent/m8/perf/ -- independent arithmetic check for M8.B results

`m8_perf_invariant_check.py <result-dir>` consumes the raw JSONL + summary of a
perf run and independently recomputes: ops arithmetic, budget violation bits,
trace-ring bounds, N vs 10N 10x scaling of protocol counters, zero meta/task
record increments, strace total equality (zero syscall slope), control meta
and trace counts, and static-reachability facts. It does not use the
implementation's expected-value table and is not a substitute for m8-verifier's
own black-box probes (which use separate LD_PRELOAD/--wrap oracles).

Run inside WSL: `python3 tests/v111/independent/m8/perf/m8_perf_invariant_check.py
tests/v111/perf/results/<run-id>`.

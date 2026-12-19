#!/usr/bin/env python3
"""Independent arithmetic checker for an M8.B perf result directory.

Consumes only raw.jsonl + summary.json produced by the harness run and
recomputes invariants (no implementation expected-value table). It is an
additional consistency check, not a substitute for the independent verifier's
own black-box probes.
"""
import argparse
import json
import os
import sys

VIOL_ALLOC_CALLS = 1 << 0
VIOL_ALLOC_BYTES = 1 << 1
VIOL_SYSCALLS = 1 << 2
VIOL_LOCKS = 1 << 3
VIOL_CLOCKS = 1 << 4
VIOL_META = 1 << 5
VIOL_TASK_RECORDS = 1 << 6
VIOL_SLOW = 1 << 7


def recompute_zero_violations(o):
    v = 0
    if o.get("alloc_calls", 0) > 0:
        v |= VIOL_ALLOC_CALLS
    if o.get("alloc_bytes", 0) > 0:
        v |= VIOL_ALLOC_BYTES
    if o.get("syscalls", 0) > 0:
        v |= VIOL_SYSCALLS
    if o.get("lock_calls", 0) > 0:
        v |= VIOL_LOCKS
    if o.get("clock_calls", 0) > 0:
        v |= VIOL_CLOCKS
    if o.get("meta_events", 0) > 0:
        v |= VIOL_META
    if o.get("task_records", 0) > 0:
        v |= VIOL_TASK_RECORDS
    if o.get("slow_calls", 0) > 0:
        v |= VIOL_SLOW
    return v


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("result_dir")
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    raw_path = os.path.join(args.result_dir, "raw.jsonl")
    summary_path = os.path.join(args.result_dir, "summary.json")
    with open(raw_path) as fh:
        rows = [json.loads(line) for line in fh if line.strip()]
    with open(summary_path) as fh:
        summary = json.load(fh)
    checks = []
    failures = []

    def check(name, ok, detail=""):
        checks.append({"check": name, "ok": bool(ok), "detail": detail})
        if not ok:
            failures.append(name + (": " + detail if detail else ""))

    # 1. raw row arithmetic and observer/control arithmetic
    for i, row in enumerate(rows):
        tag = "%s#%d/%s" % (row.get("scenario"), i, row.get("observer"))
        ops = row.get("ops", -1)
        ok_ops = row.get("ok_ops", -1)
        failed = row.get("failed_ops", -1)
        check(tag + " ops=ok+failed", ops == ok_ops + failed and failed == 0,
              "ops=%s ok=%s failed=%s" % (ops, ok_ops, failed))
        if row.get("observer"):
            o = row.get("obs", {})
            recomputed = recompute_zero_violations(o)
            check(tag + " zero_budget_violations recomputed",
                  recomputed == o.get("zero_budget_violations", -1),
                  "reported=%s recomputed=%s" % (o.get("zero_budget_violations"), recomputed))
            check(tag + " match_budget_violations=0",
                  o.get("match_budget_violations") == 0,
                  str(o.get("match_budget_violations")))
            # meta/task-record increments zero in every measured hot window
            # (only explicit control-meta runs may show meta_events)
            if row.get("control_meta", 0) == 0:
                check(tag + " meta_events=0", o.get("meta_events") == 0,
                      str(o.get("meta_events")))
            check(tag + " task_records=0", o.get("task_records") == 0,
                  str(o.get("task_records")))
            # admission/rejection accounting matches gate_stats when present
            gs = row.get("gate_stats")
            if gs:
                check(tag + " admits/rejects match gate_stats",
                      o.get("admits") == gs.get("admitted") and
                      o.get("rejects") == gs.get("rejected"),
                      "obs=(%s,%s) gate=(%s,%s)" % (
                          o.get("admits"), o.get("rejects"),
                          gs.get("admitted"), gs.get("rejected")))
            # trace ring invariant
            te = o.get("trace_events", 0)
            tc = o.get("trace_count", 0)
            td = o.get("trace_dropped", 0)
            if te > 64:
                check(tag + " trace ring bounded", tc == 64 and td == te - 64,
                      "events=%s count=%s dropped=%s" % (te, tc, td))
            elif te >= 0:
                check(tag + " trace ring count", tc <= 64 and td == 0,
                      "events=%s count=%s dropped=%s" % (te, tc, td))
        ls = row.get("latency_ns")
        if ls:
            check(tag + " sample count", ls.get("samples") == ops,
                  "samples=%s ops=%s" % (ls.get("samples"), ops))
            order = [ls.get("min"), ls.get("p50"), ls.get("p90"), ls.get("p95"),
                     ls.get("p99"), ls.get("p999"), ls.get("max")]
            check(tag + " quantile monotonic",
                  all(order[j] <= order[j + 1] for j in range(len(order) - 1)),
                  str(order))

    # 2. N vs 10N per-op invariance for every observed scenario pair
    for name, pair in summary.get("results", {}).get("observe", {}).items():
        if "N" not in pair or "10N" not in pair:
            continue
        a, b = pair["N"], pair["10N"]
        oa, ob = a["obs"], b["obs"]
        na, nb = a["ops"], b["ops"]
        check(name + " N/10N ops", na == 1024 and nb == 10240,
              "%s/%s" % (na, nb))
        for field in ("alloc_calls", "alloc_bytes", "meta_events",
                      "task_records", "slow_calls", "fast_hooks",
                      "admits", "rejects", "lock_calls", "clock_calls"):
            va, vb = oa.get(field, 0), ob.get(field, 0)
            # protocol counters scale exactly with the 10x ops in these runs
            check("%s %s scales 10x" % (name, field), va * 10 == vb,
                  "N=%s 10N=%s" % (va, vb))
        check(name + " meta/op == 0", ob.get("meta_events", 0) == 0,
              str(ob.get("meta_events")))

    # 3. syscall totals equal between N and 10N single-instance runs
    for name, pair in summary.get("results", {}).get("syscalls", {}).items():
        if "N" in pair and "10N" in pair:
            a, b = pair["N"], pair["10N"]
            check(name + " strace totals N==10N",
                  a["total_calls"] == b["total_calls"],
                  "%s vs %s" % (a["total_calls"], b["total_calls"]))
            check(name + " syscall slope == 0",
                  (b["total_calls"] - a["total_calls"]) == 0,
                  "delta=%d" % (b["total_calls"] - a["total_calls"]))

    # 4. controls
    ctrl = summary.get("results", {}).get("control", {})
    if "meta_only" in ctrl:
        o = ctrl["meta_only"]["obs"]
        check("control meta_only meta_events==7", o.get("meta_events") == 7,
              str(o.get("meta_events")))
        check("control meta_only violation bit META set",
              (o.get("zero_budget_violations", 0) & VIOL_META) != 0,
              str(o.get("zero_budget_violations")))
    if "trace_and_meta" in ctrl:
        d = ctrl["trace_and_meta"]
        o = d["obs"]
        check("control trace events==100", o.get("trace_events") == 100,
              str(o.get("trace_events")))
        check("control trace_count==64", o.get("trace_count") == 64,
              str(o.get("trace_count")))
        check("control trace_dropped==36", o.get("trace_dropped") == 36,
              str(o.get("trace_dropped")))
        check("control meta events==3", o.get("meta_events") == 3,
              str(o.get("meta_events")))
        check("control alloc_calls==0", o.get("alloc_calls") == 0,
              str(o.get("alloc_calls")))

    # 5. static reachability independent facts
    st = summary.get("results", {}).get("static")
    if st:
        banned = st.get("aggregate", {}).get("banned", {})
        check("static lock symbols reachable",
              "pthread_mutex_lock" in banned.get("lock", []),
              str(banned.get("lock")))
        check("static clock_gettime reachable",
              "clock_gettime" in banned.get("clock", []),
              str(banned.get("clock")))
        check("static indirect call sites present",
              st.get("aggregate", {}).get("indirect_call_sites", 0) > 0,
              str(st.get("aggregate", {}).get("indirect_call_sites")))
        roots = {r["root"]: r for r in st.get("roots", [])}
        for root in ("lvmps_gate_invoke", "lvmps_gate_admit",
                     "lvmps_gate_finish", "ts_type_check_evaluate",
                     "auth_hook_evaluate"):
            check("static root present " + root,
                  roots.get(root, {}).get("present") is True,
                  str(roots.get(root, {}).get("present")))
        t = roots.get("ts_type_check_evaluate", {})
        check("static type hook has no banned direct symbol (other than indirect checker call)",
              not t.get("banned"), str(t.get("banned")))
        check("static verdict not strict-hot",
              "NOT strict-hot" in st.get("aggregate", {}).get("verdict", ""),
              st.get("aggregate", {}).get("verdict", ""))

    result = {"result_dir": args.result_dir, "checks": len(checks),
              "failures": failures, "ok": not failures,
              "details": checks}
    text = json.dumps(result, indent=2, sort_keys=True) + "\n"
    if args.json:
        with open(args.json, "w") as fh:
            fh.write(text)
    print("checks=%d failures=%d ok=%s" % (len(checks), len(failures), not failures))
    for f in failures:
        print("FAIL: " + f)
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())

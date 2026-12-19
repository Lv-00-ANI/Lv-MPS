#!/usr/bin/env python3
"""M0-P09 runner/diagnostic honesty self-test.

Tests the verification harness itself with synthetic children and inputs:
  R1 zero criteria / expected>0 checked=0 must fail;
  R2 timeout, signal and exec failure are classified separately and never count
     as a successful rejection;
  R3 negative-pass requires normal start + expected rc + named reason + zero
     side effect;
  R4 count formula (checked=passes+failures, expected=checked+blocked);
  R5 evidence run directories are append-only (new run-id never overwrites).
"""
import argparse
import os
import sys
import tempfile
from contextlib import redirect_stdout
from io import StringIO

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m0v_common as C  # noqa: E402

PROBE = "M0-P09"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="external-process")
    args = ap.parse_args()
    cases = []

    def case(name, ok, detail):
        st = "pass" if ok else "fail"
        cases.append({"case": name, "status": st, "expected": 1, "checked": 1})
        C.emit_case(PROBE, name, st, 1, 1, detail)

    def finish_probe(probe, backend, cs):
        buf = StringIO()
        with redirect_stdout(buf):
            rc = C.finish(probe, backend, cs)
        lines = [l for l in buf.getvalue().splitlines() if l.strip()]
        import json
        summ = json.loads(lines[-1])
        return rc, summ

    # R1: zero criteria / no checks -> fail; legal pass -> pass
    rc0, s0 = finish_probe("T", "self", [])
    rc1, s1 = finish_probe("T", "self", [{"case": "x", "status": "pass", "expected": 1, "checked": 0}])
    rc2, s2 = finish_probe("T", "self", [{"case": "x", "status": "pass", "expected": 1, "checked": 1}])
    case("R1_zero_criteria_fails", rc0 == 1 and s0["verdict"] == "fail" and rc1 == 1 and s1["verdict"] == "fail" and rc2 == 0 and s2["verdict"] == "pass",
         f"empty: rc={rc0} verdict={s0['verdict']}; expected>0 checked=0: rc={rc1} verdict={s1['verdict']}; normal: rc={rc2} verdict={s2['verdict']}")

    # R2: timeout / signal / exec failure classification
    t = C.run(["sleep", "5"], timeout=0.2)
    k = C.run(["bash", "-c", "kill -9 $$"], timeout=5)
    m = C.run(["/nonexistent/m0v-binary-xyz"], timeout=5)
    r2 = t["timed_out"] and t["rc"] is None and k["signal"] == 9 and m.get("start_error") is True and m["rc"] is None
    case("R2_timeout_signal_exec_classified", r2,
         f"timeout: timed_out={t['timed_out']} rc={t['rc']}; signal: signal={k['signal']}; exec: start_error={m.get('start_error')} rc={m['rc']}")

    # R3: negative-pass conditions
    good = C.classify_negative(rc=1, expected_rc=1, named_reason=True, zero_side_effect=True)
    bads = {
        "timeout": C.classify_negative(rc=None, timed_out=True, expected_rc=1, named_reason=True, zero_side_effect=True),
        "signal": C.classify_negative(rc=-9, signal=9, expected_rc=1, named_reason=True, zero_side_effect=True),
        "exec": C.classify_negative(rc=None, start_error=True, expected_rc=1, named_reason=True, zero_side_effect=True),
        "wrong_rc": C.classify_negative(rc=2, expected_rc=1, named_reason=True, zero_side_effect=True),
        "no_reason": C.classify_negative(rc=1, expected_rc=1, named_reason=False, zero_side_effect=True),
        "side_effect": C.classify_negative(rc=1, expected_rc=1, named_reason=True, zero_side_effect=False),
    }
    bad_ok = all(v == "fail" for v in bads.values())
    case("R3_negative_pass_conditions", good == "pass" and bad_ok, f"good={good} bad={bads}")

    # R4: count formula / coverage
    cs = [
        {"case": "p1", "status": "pass", "expected": 1, "checked": 1},
        {"case": "p2", "status": "pass", "expected": 1, "checked": 1},
        {"case": "f1", "status": "fail", "expected": 1, "checked": 1},
        {"case": "b1", "status": "blocked", "expected": 1, "checked": 0},
    ]
    rc4, s4 = finish_probe("T", "self", cs)
    cs_bad = [{"case": "p1", "status": "pass", "expected": 2, "checked": 1}]
    rc4b, s4b = finish_probe("T", "self", cs_bad)
    ok4 = (rc4 == 1 and s4["expected"] == 4 and s4["checked"] == 3 and s4["passes"] == 2 and
           s4["failures"] == 1 and s4["blocked"] == 1 and s4["count_formula_ok"] is True and
           rc4b == 1 and s4b["count_formula_ok"] is False)
    case("R4_count_formula_and_coverage", ok4,
         f"mixed: rc={rc4} counts={s4['passes']}/{s4['failures']}/{s4['blocked']} formula={s4['count_formula_ok']}; coverage-mismatch: rc={rc4b} formula={s4b['count_formula_ok']}")

    # R5: run dir is append-only
    tmp = tempfile.mkdtemp(prefix="m0v-runs-", dir="/var/tmp")
    p1 = C.ensure_new_run_dir(tmp, "run-a")
    marker = os.path.join(p1, "keep.txt")
    open(marker, "w").write("orig")
    refused = False
    try:
        C.ensure_new_run_dir(tmp, "run-a")
    except FileExistsError:
        refused = True
    intact = open(marker).read() == "orig"
    p2 = C.ensure_new_run_dir(tmp, "run-b")
    ok5 = refused and intact and os.path.isdir(p2) and os.path.exists(marker)
    case("R5_run_dir_append_only", ok5, f"recreate_refused={refused} old_intact={intact} new_dir_ok={os.path.isdir(p2)}")

    return C.finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

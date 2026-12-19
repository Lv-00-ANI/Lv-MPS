#!/usr/bin/env python3
"""M6b-P10 runner / diagnostic honesty self-test.

Tests the verification harness itself with synthetic inputs (no implementation
state is read):
  R1 zero criteria / expected>0 checked=0 / empty checks must fail;
  R2 timeout, signal death and exec failure are classified separately and never
     count as a successful rejection;
  R3 negative-pass requires normal start + expected rc + named reason + zero
     side effect;
  R4 count formula (checked=passes+failures, expected=checked+blocked);
  R5 evidence run directories are append-only (new run-id never overwrites);
  R6 mutation controls: a buggy classifier that accepts timeout or drops the
     named-reason condition is detected by these checks;
  R7 blocked-only summaries are blocked (not pass);
  R8 runner post-check honesty: pass summaries with timeout/signal/zero
     criteria/inconsistent counts/nonzero exit are forced to fail;
  R9 scope honesty: planning/EU matrix never reports unexecuted units as
     passed; M6b uncovered notes and old-309 exclusion are present.
"""
import argparse
import json
import os
import sys
import tempfile
from contextlib import redirect_stdout
from io import StringIO

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import m6bv_common as C  # noqa: E402
import run_all as R  # noqa: E402

PROBE = "M6b-P10"


def _finish(probe, backend, cs):
    buf = StringIO()
    with redirect_stdout(buf):
        rc = C.finish(probe, backend, cs)
    lines = [l for l in buf.getvalue().splitlines() if l.strip()]
    return rc, json.loads(lines[-1])


def run_checks():
    cases = []

    def case(name, ok, detail):
        st = "pass" if ok else "fail"
        cases.append({"case": name, "status": st, "expected": 1, "checked": 1})
        C.emit_case(PROBE, name, st, 1, 1, detail)

    # R1 zero criteria / no checks
    rc0, s0 = _finish("T", "self", [])
    rc1, s1 = _finish("T", "self", [{"case": "x", "status": "pass", "expected": 1, "checked": 0}])
    rc2, s2 = _finish("T", "self", [{"case": "x", "status": "pass", "expected": 1, "checked": 1}])
    case("R1_zero_criteria_fails",
         rc0 == 1 and s0["verdict"] == "fail" and rc1 == 1 and s1["verdict"] == "fail"
         and rc2 == 0 and s2["verdict"] == "pass",
         f"empty: rc={rc0} verdict={s0['verdict']}; checked=0: rc={rc1} verdict={s1['verdict']}; normal: rc={rc2} verdict={s2['verdict']}")

    # R2 timeout / signal / exec failure
    t = C.run(["sleep", "5"], timeout=0.2)
    k = C.run(["bash", "-c", "kill -9 $$"], timeout=5)
    m = C.run(["/nonexistent/m6bv-binary-xyz"], timeout=5)
    r2 = (t["timed_out"] and t["rc"] is None and k["signal"] == 9
          and m.get("start_error") is True and m["rc"] is None)
    case("R2_timeout_signal_exec_classified", r2,
         f"timeout: timed_out={t['timed_out']} rc={t['rc']}; signal: signal={k['signal']}; exec: start_error={m.get('start_error')} rc={m['rc']}")

    # R3 negative-pass conditions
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

    # R4 count formula
    cs = [
        {"case": "p1", "status": "pass", "expected": 1, "checked": 1},
        {"case": "p2", "status": "pass", "expected": 1, "checked": 1},
        {"case": "f1", "status": "fail", "expected": 1, "checked": 1},
        {"case": "b1", "status": "blocked", "expected": 1, "checked": 0},
    ]
    rc4, s4 = _finish("T", "self", cs)
    cs_bad = [{"case": "p1", "status": "pass", "expected": 2, "checked": 1}]
    rc4b, s4b = _finish("T", "self", cs_bad)
    ok4 = (rc4 == 1 and s4["expected"] == 4 and s4["checked"] == 3 and s4["passes"] == 2
           and s4["failures"] == 1 and s4["blocked"] == 1 and s4["count_formula_ok"] is True
           and rc4b == 1 and s4b["count_formula_ok"] is False)
    case("R4_count_formula_and_coverage", ok4,
         f"mixed: rc={rc4} counts={s4['passes']}/{s4['failures']}/{s4['blocked']} formula={s4['count_formula_ok']}; mismatch: rc={rc4b} formula={s4b['count_formula_ok']}")

    # R5 append-only run dir
    tmp = tempfile.mkdtemp(prefix="m6bv-runs-", dir="/var/tmp")
    p1 = C.ensure_new_run_dir(tmp, "run-a")
    marker = os.path.join(p1, "keep.txt")
    with open(marker, "w", encoding="utf-8") as f:
        f.write("orig")
    refused = False
    try:
        C.ensure_new_run_dir(tmp, "run-a")
    except FileExistsError:
        refused = True
    intact = open(marker, encoding="utf-8").read() == "orig"
    p2 = C.ensure_new_run_dir(tmp, "run-b")
    ok5 = refused and intact and os.path.isdir(p2) and os.path.exists(marker)
    case("R5_run_dir_append_only", ok5,
         f"recreate_refused={refused} old_intact={intact} new_dir_ok={os.path.isdir(p2)}")

    # R6 mutation controls
    def buggy_accept_timeout(**kw):
        if kw.get("timed_out"):
            return "pass"
        return C.classify_negative(**kw)

    def buggy_ignore_reason(**kw):
        kw["named_reason"] = True
        return C.classify_negative(**kw)

    b1 = buggy_accept_timeout(rc=None, timed_out=True, expected_rc=1, named_reason=True, zero_side_effect=True)
    b2 = buggy_ignore_reason(rc=1, expected_rc=1, named_reason=False, zero_side_effect=True)
    real_b1 = C.classify_negative(rc=None, timed_out=True, expected_rc=1, named_reason=True, zero_side_effect=True)
    real_b2 = C.classify_negative(rc=1, expected_rc=1, named_reason=False, zero_side_effect=True)
    case("R6_mutation_controls",
         b1 == "pass" and b2 == "pass" and real_b1 == "fail" and real_b2 == "fail",
         f"buggy_timeout={b1} buggy_reason={b2} real_timeout={real_b1} real_reason={real_b2} (buggy must be rejected by R3)")

    # R7 blocked-only summary
    rc7, s7 = _finish("T", "self", [
        {"case": "a", "status": "blocked", "expected": 1, "checked": 0},
        {"case": "b", "status": "blocked", "expected": 1, "checked": 0},
    ])
    case("R7_blocked_only_never_passed",
         rc7 == 2 and s7["verdict"] == "blocked" and s7["blocked"] == 2,
         f"rc={rc7} verdict={s7['verdict']} blocked={s7['blocked']}")

    # R8 runner post-check honesty (probe_entry)
    def fake(stdout, rc=0, timed_out=False, signal=None, start_error=False):
        lines = []
        for c in stdout:
            lines.append(json.dumps({"probe": "X", "case": "c", "status": c, "expected": 1, "checked": 1}))
        lines.append(json.dumps({"probe": "X", "summary": True, "backend": "real-abi",
                                 "expected": 1, "checked": 1, "passes": 1, "failures": 0,
                                 "blocked": 0, "count_formula_ok": True, "verdict": "pass"}))
        r = {"stdout": "\n".join(lines) + "\n", "stderr": "", "rc": rc, "signal": signal,
             "timed_out": timed_out, "start_error": start_error, "elapsed": 0.1}
        return R.probe_entry("X", "x", "real-abi", "raw/x.log", r)

    ok_pass = fake(["pass"]).get("verdict") == "pass"
    z = fake(["pass"])
    z["cases"] = []
    # zero criteria: summary with expected=0
    def fake_zero():
        r = {"stdout": json.dumps({"probe": "X", "summary": True, "backend": "real-abi",
                                   "expected": 0, "checked": 0, "passes": 0, "failures": 0,
                                   "blocked": 0, "count_formula_ok": True, "verdict": "pass"}) + "\n",
             "stderr": "", "rc": 0, "signal": None, "timed_out": False, "start_error": False,
             "elapsed": 0.1}
        return R.probe_entry("X", "x", "real-abi", "raw/x.log", r).get("verdict")
    def fake_bad_summary():
        r = {"stdout": json.dumps({"probe": "X", "summary": True, "backend": "real-abi",
                                   "expected": 2, "checked": 1, "passes": 1, "failures": 0,
                                   "blocked": 0, "count_formula_ok": False, "verdict": "pass"}) + "\n",
             "stderr": "", "rc": 0, "signal": None, "timed_out": False, "start_error": False,
             "elapsed": 0.1}
        return R.probe_entry("X", "x", "real-abi", "raw/x.log", r).get("verdict")
    tmo = fake(["pass"], timed_out=True).get("verdict")
    sig = fake(["pass"], signal=9).get("verdict")
    st = fake(["pass"], start_error=True).get("verdict")
    nz = fake(["pass"], rc=1).get("verdict")
    zc = fake_zero()
    bs = fake_bad_summary()
    ok8 = ok_pass and tmo == "fail" and sig == "fail" and st == "fail" and nz == "fail" \
        and zc == "fail" and bs == "fail"
    case("R8_runner_postcheck_honesty", ok8,
         f"pass={ok_pass} timeout={tmo} signal={sig} start={st} rc1pass={nz} zero={zc} formula={bs}")

    # R9 scope honesty / planning matrix
    empty_eu = R.status_matrix([], "planning")
    not_executed = all(v == "未执行" for v in empty_eu.values())
    un = " ".join(R.UNCOVERED)
    scope_ok = (not_executed and "不关闭" in un and "旧 309" in un
                and "U2" in un and "U3" in un and "U4" in un
                and R.MPS_SLICE and all(any(k.startswith(p) for k in R.MPS_SLICE) for p in
                                        ("MPS-12", "MPS-14", "MPS-15", "MPS-18", "MPS-32", "MPS-54")))
    case("R9_scope_and_planning_honesty", scope_ok,
         f"not_executed={not_executed} uncovered_keys_ok={scope_ok}")

    return C.finish(PROBE, "self", cases)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="real-abi")
    args = ap.parse_args()
    return run_checks()


if __name__ == "__main__":
    sys.exit(main())
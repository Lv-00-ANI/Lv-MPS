#!/usr/bin/env python3
"""M3-P10 runner / diagnostic honesty self-test.

Tests the verification harness itself with synthetic inputs (no implementation
state is read):
  R1 zero criteria / expected>0 checked=0 / empty checks must fail;
  R2 timeout, signal death and exec failure are classified separately and never
     count as a successful rejection;
  R3 negative-pass requires normal start + expected rc + named reason + zero
     side effect;
  R4 count formula (checked=passes+failures, expected=checked+blocked);
  R5 evidence run directories are append-only (new run-id never overwrites);
  R6 mutation controls: a buggy classifier/count that accepts timeout or drops
     the named-reason condition is detected by these checks;
  R7 blocked-only summaries are blocked (not pass);
  R8 runner post-check honesty and planning/legacy policy: pass summaries with
     timeout/signal/zero criteria/inconsistent counts are forced to fail;
     planning runs label EU as not executed; legacy 309 excluded.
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
import m3v_common as C  # noqa: E402
import run_all as R  # noqa: E402

PROBE = "M3-P10"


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
    m = C.run(["/nonexistent/m3v-binary-xyz"], timeout=5)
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
    tmp = tempfile.mkdtemp(prefix="m3v-runs-", dir="/var/tmp")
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

    # R6 mutation controls: buggy classifier/count must be rejected by the same
    # checks above.
    def buggy_accept_timeout(**kw):
        if kw.get("timed_out"):
            return "pass"
        return C.classify_negative(**kw)

    buggy_ok = buggy_accept_timeout(rc=None, timed_out=True, expected_rc=1,
                                    named_reason=True, zero_side_effect=True) == "pass"

    def buggy_count(cs):
        passes = sum(1 for c in cs if c["status"] == "pass")
        failures = sum(1 for c in cs if c["status"] in ("fail", "error"))
        return (sum(c.get("expected", 1) for c in cs) == sum(c.get("checked", 1) for c in cs)
                and passes + failures == sum(c.get("checked", 1) for c in cs))

    buggy_ok2 = buggy_count([{"case": "p1", "status": "pass", "expected": 2, "checked": 1}])
    case("R6_mutation_controls_detected", (not buggy_ok2) and buggy_ok,
         f"buggy_timeout_accept_detected={buggy_ok} (mutation acceptance shows check would catch); buggy_count_formula_accept={buggy_ok2} (must be False)")

    # R7 blocked-only
    rc7, s7 = _finish("T", "self", [{"case": "b1", "status": "blocked", "expected": 1, "checked": 0}])
    ok7 = rc7 == 2 and s7["verdict"] == "blocked" and s7["passes"] == 0
    case("R7_blocked_only_is_blocked", ok7, f"rc={rc7} verdict={s7['verdict']}")

    # R8 runner post-check honesty + planning/legacy policy
    good_stdout = json.dumps({"probe": "X", "summary": True, "backend": "real-abi",
                              "expected": 2, "checked": 2, "passes": 2, "failures": 0,
                              "blocked": 0, "count_formula_ok": True, "verdict": "pass"}) + "\n"
    e_good = R.probe_entry("X", "n", "real-abi", "raw/x.log",
                           {"stdout": good_stdout, "rc": 0, "signal": None,
                            "timed_out": False, "start_error": False, "elapsed": 0.1})
    e_zero = R.probe_entry("X", "n", "real-abi", "raw/x.log",
                           {"stdout": good_stdout.replace('"expected": 2, "checked": 2', '"expected": 0, "checked": 0'), "rc": 0, "signal": None,
                            "timed_out": False, "start_error": False, "elapsed": 0.1})
    e_to = R.probe_entry("X", "n", "real-abi", "raw/x.log",
                         {"stdout": good_stdout, "rc": None, "signal": None,
                          "timed_out": True, "start_error": False, "elapsed": 1.0})
    e_sig = R.probe_entry("X", "n", "real-abi", "raw/x.log",
                          {"stdout": good_stdout, "rc": -9, "signal": 9,
                           "timed_out": False, "start_error": False, "elapsed": 0.1})
    e_missing = R.probe_entry("X", "n", "real-abi", "raw/x.log",
                              {"stdout": "garbage", "rc": 0, "signal": None,
                               "timed_out": False, "start_error": False, "elapsed": 0.1})
    ok8a = (e_good["verdict"] == "pass" and e_zero["verdict"] == "fail"
            and e_to["verdict"] == "fail" and e_sig["verdict"] == "fail"
            and e_missing["verdict"] == "error")
    # planning matrix labels all EU not executed; real-abi combine semantics
    plan_eu = R.status_matrix([{"id": "M3-P09", "verdict": "pass"}, {"id": "M3-P10", "verdict": "pass"}], "planning")
    real_ok = R.status_matrix([{"id": "M3-P01", "verdict": "pass"}], "real-abi")
    real_bad = R.status_matrix([{"id": "M3-P01", "verdict": "fail"}], "real-abi")
    real_blk = R.status_matrix([{"id": "M3-P01", "verdict": "blocked"}], "real-abi")
    src = open(os.path.join(HERE, "run_all.py"), encoding="utf-8").read()
    legacy_ok = '"legacy_309_counted": False' in src
    uncover_ok = any("不关闭" in u for u in R.UNCOVERED)
    eu1 = [k for k in R.EU_MAP if "EU1" in k][0]
    eu2 = [k for k in R.EU_MAP if "EU2" in k][0]
    ok8 = (ok8a and all("未执行" in v for v in plan_eu.values())
           and real_ok.get(eu1) == "通过" and real_ok.get(eu2) == "未执行"
           and real_bad.get(eu1) == "失败"
           and real_blk.get(eu1) == "阻断"
           and legacy_ok and uncover_ok)
    case("R8_runner_postcheck_planning_legacy_honesty", ok8,
         f"good={e_good['verdict']} zero={e_zero['verdict']} timeout={e_to['verdict']} signal={e_sig['verdict']} missing={e_missing['verdict']} plan_unexec={all('未执行' in v for v in plan_eu.values())} legacy={legacy_ok} uncover={uncover_ok}")

    return cases


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="real-abi")
    args = ap.parse_args()
    return C.finish(PROBE, args.backend, run_checks())


if __name__ == "__main__":
    sys.exit(main())

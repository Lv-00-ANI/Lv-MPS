#!/usr/bin/env python3
"""M6a-P07 runner / diagnostic honesty self-test (independent)."""
import argparse
import json
import os
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SCRIPT_DIR)
import m6av_common as C  # noqa: E402
import run_all as R  # noqa: E402


def mk(passes, failures, blocked, expected, checked, rc=0, timed_out=False, signal=None):
    stdout = (json.dumps({"probe": "X", "case": "c", "status": "pass" if passes else "fail",
                          "expected": 1, "checked": 1, "detail": ""}) +
              "\n" + json.dumps({"probe": "X", "summary": True, "backend": "planning",
                                  "expected": expected, "checked": checked, "passes": passes,
                                  "failures": failures, "blocked": blocked,
                                  "count_formula_ok": True,
                                  "verdict": "pass" if (passes and not failures and not blocked) else "fail"}) + "\n")
    return {"stdout": stdout, "stderr": "", "rc": rc, "timed_out": timed_out,
            "signal": signal, "start_error": False, "elapsed": 0.01}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="planning")
    args = ap.parse_args()
    probe = "M6a-P07"
    cases = []

    def chk(name, ok, detail=""):
        cases.append({"probe": probe, "case": name, "status": "pass" if ok else "fail",
                      "expected": 1, "checked": 1, "detail": detail})
        C.emit(probe, name, ok, detail)

    cases_json, summary = R.parse_jsonl(mk(1, 0, 0, 1, 1)["stdout"] + "junk line\n{not json}\n")
    chk("selftest.jsonl_parser_counts", len(cases_json) == 1 and summary is not None and
        summary["passes"] == 1, f"cases={len(cases_json)}")

    e = R.probe_entry("X", "n", "planning", "raw", mk(1, 0, 0, 1, 1), None)
    chk("selftest.pass_entry_is_pass", e["verdict"] == "pass" and e["count_formula_ok"], e["verdict"])

    e = R.probe_entry("X", "n", "planning", "raw", mk(0, 0, 0, 0, 0), None)
    chk("selftest.zero_criteria_is_fail", e["verdict"] == "fail", e["verdict"])

    e = R.probe_entry("X", "n", "planning", "raw", mk(1, 0, 0, 1, 1, timed_out=True), None)
    chk("selftest.timeout_never_pass", e["verdict"] == "fail", e["verdict"])

    e = R.probe_entry("X", "n", "planning", "raw", mk(1, 0, 0, 1, 1, signal=11), None)
    chk("selftest.signal_never_pass", e["verdict"] == "fail", e["verdict"])

    stdout = (json.dumps({"probe": "X", "case": "a", "status": "blocked", "expected": 1, "checked": 0, "detail": ""}) +
              "\n" + json.dumps({"probe": "X", "summary": True, "backend": "planning", "expected": 1,
                                  "checked": 0, "passes": 0, "failures": 0, "blocked": 1,
                                  "count_formula_ok": True, "verdict": "blocked"}) + "\n")
    e = R.probe_entry("X", "n", "planning", "raw", {"stdout": stdout, "rc": 2, "timed_out": False,
                                                     "signal": None, "start_error": False, "elapsed": 0.01}, None)
    chk("selftest.blocked_is_not_pass", e["verdict"] == "blocked", e["verdict"])

    e = R.probe_entry("X", "n", "planning", "raw", mk(1, 1, 0, 2, 2, rc=1), None)
    chk("selftest.failure_count_forces_fail", e["verdict"] == "fail", e["verdict"])

    e = R.probe_entry("X", "n", "planning", "raw", mk(1, 0, 0, 1, 1, rc=7), None)
    chk("selftest.nonzero_rc_on_pass_is_fail", e["verdict"] == "fail", e["verdict"])

    stdout = (json.dumps({"probe": "X", "case": "a", "status": "pass", "expected": 1, "checked": 1, "detail": ""}) +
              "\n" + json.dumps({"probe": "X", "summary": True, "expected": 3, "checked": 1,
                                  "passes": 1, "failures": 0, "blocked": 0, "verdict": "pass"}) + "\n")
    e = R.probe_entry("X", "n", "planning", "raw", {"stdout": stdout, "rc": 0, "timed_out": False,
                                                     "signal": None, "start_error": False, "elapsed": 0.01}, None)
    chk("selftest.count_formula_mismatch_fail", e["verdict"] == "fail" and not e["count_formula_ok"], e["verdict"])

    sb = R.synthetic_blocked("P", "n", "probe", "missing", "planning")
    chk("selftest.synthetic_blocked_never_pass", sb["verdict"] == "blocked" and sb["checked"] == 0, sb["verdict"])

    tmp = tempfile.mkdtemp(prefix="lv-mps-m6av-selftest-", dir="/var/tmp")
    try:
        d1 = C.ensure_new_run_dir(tmp, "run-01")
        dup = False
        try:
            C.ensure_new_run_dir(tmp, "run-01")
        except FileExistsError:
            dup = True
        chk("selftest.run_dir_exclusive_no_overwrite", os.path.isdir(d1) and dup, f"dup={dup}")
        old_runs = R.RUNS_DIR
        R.RUNS_DIR = tmp
        tree = {"commit": "0123456789abcdef0123456789abcdef01234567", "dirty": True, "tree_hash": "01234567"}
        rid1 = R.next_run_id("planning", tree)
        C.ensure_new_run_dir(tmp, rid1)
        rid2 = R.next_run_id("planning", tree)
        R.RUNS_DIR = old_runs
        chk("selftest.run_ids_unique_append_only", rid1 != rid2 and rid2.endswith("-02"), f"{rid1} vs {rid2}")
    finally:
        import shutil
        shutil.rmtree(tmp, ignore_errors=True)

    rows = R.load_registry()
    chk("selftest.registry_has_seven_probes", len(rows) == 7 and rows[0]["id"] == "M6a-P01", f"{len(rows)} rows")

    return C.finish(probe, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

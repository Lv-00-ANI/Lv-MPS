#!/usr/bin/env python3
"""M7V P11: runner/diagnostic honesty self-test (oracle O10; not acceptance).

Verifies zero-criteria failure, count formula, negative four-condition rule,
timeout/signal/start-error classification, post-verification of fake pass
summaries, append-only run directories and blocked-only handling.
"""
import argparse
import json
import os
import shutil
import sys
import tempfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, SCRIPT_DIR)
import m7v_common as C  # noqa: E402


def jsonl(cases, summary):
    lines = [json.dumps(c, ensure_ascii=False) for c in cases]
    lines.append(json.dumps(summary, ensure_ascii=False))
    return "\n".join(lines) + "\n"


def fake_summary(**kw):
    d = {"probe": "M7-PXX", "summary": True, "backend": "real-abi",
         "expected": 2, "checked": 2, "passes": 2, "failures": 0, "blocked": 0,
         "count_formula_ok": True, "verdict": "pass"}
    d.update(kw)
    return d


def good_cases():
    return [
        {"probe": "M7-PXX", "case": "a", "status": "pass", "expected": 1,
         "checked": 1, "detail": ""},
        {"probe": "M7-PXX", "case": "b", "status": "pass", "expected": 1,
         "checked": 1, "detail": ""},
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="real-abi")
    args = ap.parse_args()
    cases = []

    def check(name, ok, detail):
        cases.append({"case": name, "status": "pass" if ok else "fail",
                      "expected": 1, "checked": 1, "detail": detail})
        C.emit_case("M7-P11", name, "pass" if ok else "fail", 1, 1, detail)

    # 1-4 aggregate
    a0 = C.aggregate_cases([])
    check("zero criteria fails", a0["verdict"] == "fail", str(a0))
    a1 = C.aggregate_cases(good_cases())
    check("two consistent passes -> pass", a1["verdict"] == "pass" and a1["count_formula_ok"],
          str(a1))
    a2 = C.aggregate_cases([
        {"status": "pass", "expected": 2, "checked": 2},
        {"status": "fail", "expected": 1, "checked": 1},
    ])
    check("imbalanced count formula -> fail", a2["verdict"] == "fail" and not a2["count_formula_ok"],
          str(a2))
    a3 = C.aggregate_cases([
        {"status": "blocked", "expected": 1, "checked": 0},
    ])
    check("blocked-only -> blocked", a3["verdict"] == "blocked", str(a3))

    # 5-11 negative classification
    base = dict(rc=1, signal=None, timed_out=False, start_error=False,
                expected_rc=1, named_reason=True, zero_side_effect=True)
    check("negative: all four conditions -> pass",
          C.classify_negative(**base) == "pass", "rc=1 reason=1 zero_effect=1")
    check("negative: missing named reason -> fail",
          C.classify_negative(**dict(base, named_reason=False)) == "fail", "reason=0")
    check("negative: missing zero-side-effect proof -> fail",
          C.classify_negative(**dict(base, zero_side_effect=False)) == "fail", "effect=0")
    check("negative: timeout is not a rejection -> fail",
          C.classify_negative(**dict(base, timed_out=True)) == "fail", "timed_out")
    check("negative: signal death is not a rejection -> fail",
          C.classify_negative(**dict(base, signal=11)) == "fail", "signal=11")
    check("negative: start error is not a rejection -> fail",
          C.classify_negative(**dict(base, start_error=True)) == "fail", "start_error")
    check("negative: wrong exit code -> fail",
          C.classify_negative(**dict(base, rc=2)) == "fail", "rc=2")

    # 12-20 post-verification of fake pass summaries
    def pe(text, rc=0, **kw):
        res = {"rc": rc, "signal": None, "timed_out": False, "start_error": False,
               "elapsed": 0.01, "stdout": text, "stderr": ""}
        res.update(kw)
        return C.probe_entry("M7-PXX", "fake", "real-abi", "raw/x.log", res)

    e = pe(jsonl(good_cases(), fake_summary()))
    check("valid consistent pass summary accepted", e["verdict"] == "pass", str(e["verdict"]))

    e = pe(jsonl(good_cases(), fake_summary()), rc=1)
    check("fake pass with non-zero exit code downgraded", e["verdict"] == "fail" and
          "exit_code" in e.get("post_check", ""), e.get("post_check", ""))

    bad_cases = good_cases()
    bad_cases[1]["status"] = "fail"
    e = pe(jsonl(bad_cases, fake_summary()))
    check("fake pass hiding a fail case downgraded (mutation control)",
          e["verdict"] == "fail" and "cases verdict" in e.get("post_check", ""),
          e.get("post_check", ""))

    e = pe(jsonl(good_cases(), fake_summary()), timed_out=True)
    check("pass summary with timeout downgraded", e["verdict"] == "fail", e.get("post_check", ""))
    e = pe(jsonl(good_cases(), fake_summary()), signal=11)
    check("pass summary with signal downgraded", e["verdict"] == "fail", e.get("post_check", ""))
    e = pe(jsonl(good_cases(), fake_summary()), start_error=True)
    check("pass summary with start_error downgraded", e["verdict"] == "fail", e.get("post_check", ""))
    e = pe("not json at all\n")
    check("missing summary -> error, never pass", e["verdict"] == "error", str(e["verdict"]))
    e = pe(jsonl([], fake_summary(expected=0, checked=0, passes=0)))
    check("zero expected/checked -> fail", e["verdict"] == "fail", e.get("post_check", ""))
    e = pe(jsonl([{"status": "pass", "expected": 0, "checked": 0}],
                 fake_summary(expected=0, checked=0, passes=1)))
    check("zero-criteria case cannot pass", e["verdict"] == "fail", e.get("post_check", ""))

    # 21 run directory append-only
    tmp = tempfile.mkdtemp(prefix="m7v-p11-")
    try:
        r1 = C.ensure_new_run_dir(tmp, "run-a")
        with open(os.path.join(r1, "keep.txt"), "w", encoding="utf-8") as f:
            f.write("original")
        second_failed = False
        try:
            C.ensure_new_run_dir(tmp, "run-a")
        except FileExistsError:
            second_failed = True
        kept = open(os.path.join(r1, "keep.txt"), encoding="utf-8").read() == "original"
        check("run directory created exclusively; existing run never overwritten",
              second_failed and kept, f"second_failed={second_failed} kept={kept}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    # 22-24 combine / synthetic blocked / noisy JSONL
    probes = [{"id": "M7-P01", "verdict": "pass"},
              {"id": "M7-P02", "verdict": "fail"},
              {"id": "M7-P03", "verdict": "blocked"}]
    check("combine: fail dominates, blocked reported, missing = not executed",
          C.combine(probes, ["M7-P01"]) == "通过" and
          C.combine(probes, ["M7-P01", "M7-P02"]) == "失败" and
          C.combine(probes, ["M7-P01", "M7-P03"]) == "阻断" and
          C.combine(probes, ["M7-P99"]) == "未执行",
          "pass/fail/blocked/unexecuted")
    sb = C.synthetic_blocked("M7-P09", "x", "source missing", "real-abi")
    check("missing/unknown probe source recorded blocked, not passed",
          sb["verdict"] == "blocked" and sb["blocked"] == 1 and sb["cases"][0]["status"] == "blocked",
          str(sb["verdict"]))
    noisy = "warning line\n" + jsonl(good_cases(), fake_summary()) + "trailer\n"
    cc, ss = C.parse_jsonl(noisy)
    check("JSONL parser ignores non-JSON noise and keeps cases/summary",
          len(cc) == 2 and ss is not None and ss.get("verdict") == "pass",
          f"cases={len(cc)} summary={ss is not None}")

    return C.finish("M7-P11", args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

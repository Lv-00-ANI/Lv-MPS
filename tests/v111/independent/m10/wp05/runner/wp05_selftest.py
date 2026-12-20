#!/usr/bin/env python3
"""WP-05 runner self-tests: the MPS-16 main-gate evidence names.

Each returned case uses a T5 MPS-16 evidence name (or a supplementary control
name). The suite runner evaluates these through the same shared envelope.
"""
from __future__ import annotations

import hashlib
import os
from typing import Any, Dict, List

import wp05_runner as R

PROBE = "wp05-runner-selftest"


def _case(cases: List[Dict[str, Any]], name: str, ok: bool, detail: str,
          src: str = None) -> None:
    cases.append(R.make_case(
        name, "pass" if ok else "fail",
        reason="ok" if ok else "selftest_failed",
        expected_source=src or ("T5:MPS-16:" + name),
        domain="runner", object="wp05.runner", version="wp05.v1",
        target="local:runner-selftest", detail=detail, probe=PROBE,
    ))


def _child(child_bin: str, mode: str, timeout: float = 5.0) -> Dict[str, Any]:
    return R.run_process([child_bin, mode], timeout=timeout)


def run_selftests(child_bin: str, tmp_dir: str) -> List[Dict[str, Any]]:
    cases: List[Dict[str, Any]] = []
    os.makedirs(tmp_dir, exist_ok=True)

    # ---- pos_legal_empty: expected == 0 passes only with independent evidence ----
    empty_manifest = os.path.join(tmp_dir, "empty-set.manifest")
    with open(empty_manifest, "w", encoding="utf-8") as f:
        f.write("")
    with open(empty_manifest, "rb") as f:
        manifest_sha = hashlib.sha256(f.read()).hexdigest()
    ev = R.legal_empty_evidence(
        source="empty-set.manifest sha256=" + manifest_sha,
        method="independent line enumeration of the manifest file; 0 entries",
        expected_set_size=0, observed_count=0, independent=True,
        digest=manifest_sha,
    )
    env = R.evaluate_cases("legal-empty", [], legal_empty_evidence=ev)
    reg = R.CheckRegistry()
    reg_env = reg.execute([], probe_id="legal-empty-registry",
                          legal_empty_evidence=ev)
    ok = (env["verdict"] == "pass" and env["exit_code"] == 0 and env["checked"] == 0
          and env["expected"] == 0 and env["legal_empty"] is True
          and env["count_formula_ok"] is True and reg_env["verdict"] == "pass"
          and reg_env["legal_empty"] is True)
    _case(cases, "pos_legal_empty", ok,
          "empty_manifest_sha=%s verdict=%s checked=%d legal_empty=%s" % (
              manifest_sha[:16], env["verdict"], env["checked"], env["legal_empty"]))

    # ---- pos_count_formula: formula, warnings, unknowns are separate ----
    mixed = [R.make_case("a"), R.make_case("b"),
             R.make_case("c", "fail", reason="check_failed")]
    e_mixed = R.evaluate_cases("mixed", mixed)
    warn_case = R.make_case("w", "pass", warnings=["advisory.warning.1", "advisory.warning.2"])
    e_warn = R.evaluate_cases("warn", [warn_case])
    e_plain = R.evaluate_cases("plain", [R.make_case("w")])
    ok = (e_mixed["expected"] == 3 and e_mixed["checked"] == 3
          and e_mixed["passes"] == 2 and e_mixed["failures"] == 1
          and e_mixed["unknowns"] == 0 and e_mixed["count_formula_ok"] is True
          and e_mixed["verdict"] == "fail" and e_mixed["exit_code"] == 1
          and e_warn["verdict"] == "pass" and e_warn["checked"] == 1
          and e_warn["passes"] == 1 and e_warn["failures"] == 0
          and e_warn["unknowns"] == 0 and e_warn["warnings"] == [
              "advisory.warning.1", "advisory.warning.2"]
          and (e_warn["passes"], e_warn["failures"], e_warn["verdict"]) ==
              (e_plain["passes"], e_plain["failures"], e_plain["verdict"]))
    _case(cases, "pos_count_formula", ok,
          "mixed=%d/%d/%d/%d formula=%s warn_verdict=%s" % (
              e_mixed["expected"], e_mixed["checked"], e_mixed["passes"],
              e_mixed["failures"], e_mixed["count_formula_ok"], e_warn["verdict"]))

    # ---- ctrl_expected_positive_checked_zero: expected>0, checked=0 fails ----
    e_zero = R.evaluate_cases("zero-checked", [
        R.make_case("expected-five", "blocked", expected=5, checked=0,
                    reason="not_executed")])
    e_claim = R.evaluate_cases("claimed-five", [], reported_summary={
        "expected": 5, "checked": 0, "passes": 0, "failures": 0,
        "unknowns": 0, "blocked": 5, "warnings": [], "verdict": "pass"})
    ok = (e_zero["expected"] == 5 and e_zero["checked"] == 0
          and e_zero["verdict"] == "fail" and e_zero["exit_code"] == 1
          and "zero_checked" in e_zero["reasons"]
          and e_claim["verdict"] in ("fail", "blocked")
          and e_claim["verdict"] != "pass")
    _case(cases, "ctrl_expected_positive_checked_zero", ok,
          "zero=%s reasons=%s claim=%s" % (e_zero["verdict"], e_zero["reasons"],
                                            e_claim["verdict"]))

    # ---- neg_empty_pass: no criteria / empty loop / forged empty pass fail ----
    e_nocrit = R.evaluate_cases("no-criteria", [], legal_empty_evidence=None)
    e_loop = R.evaluate_cases("empty-loop", [
        R.make_case("loop", "pass", expected=0, checked=0)])
    e_emptyloop_pos = R.evaluate_cases("empty-loop-pos", [
        R.make_case("loop3", "pass", expected=3, checked=0)])
    child_empty = R.classify_child(_child(child_bin, "empty_pass"))
    ok = (e_nocrit["verdict"] == "fail" and "no_criteria" in e_nocrit["reasons"]
          and e_loop["verdict"] == "fail" and "empty_loop_pass" in e_loop["reasons"]
          and e_emptyloop_pos["verdict"] == "fail"
          and "empty_loop_pass" in e_emptyloop_pos["reasons"]
          and child_empty["classification"] != "pass")
    _case(cases, "neg_empty_pass", ok,
          "nocrit=%s/%s loop=%s child_empty=%s" % (
              e_nocrit["verdict"], e_nocrit["reasons"], e_loop["verdict"],
              child_empty["classification"]))

    # ---- neg_overflow: visible flag, saturation refuses completeness ----
    big = [R.make_case("a", "pass", expected=R.UINT64_MAX, checked=R.UINT64_MAX),
           R.make_case("b", "pass", expected=1, checked=1)]
    e_ov = R.evaluate_cases("overflow", big)
    e_ov2 = R.evaluate_cases("summary-overflow", [R.make_case("one")],
                             reported_summary={
                                 "expected": (1 << 64), "checked": 1, "passes": 1,
                                 "failures": 0, "unknowns": 0, "blocked": 0,
                                 "warnings": [], "verdict": "pass"})
    ok = (e_ov["overflow"] is True and e_ov["verdict"] == "fail"
          and e_ov["count_formula_ok"] is False
          and "count_saturated" in e_ov["reasons"]
          and set(e_ov["overflow_fields"]) >= {"expected", "checked", "passes"}
          and e_ov["passes"] == R.UINT64_MAX and e_ov["checked"] == R.UINT64_MAX
          and e_ov2["overflow"] is True and e_ov2["verdict"] == "fail"
          and "summary.expected" in e_ov2["overflow_fields"])
    _case(cases, "neg_overflow", ok,
          "overflow=%s fields=%s formula=%s verdict=%s" % (
              e_ov["overflow"], e_ov["overflow_fields"], e_ov["count_formula_ok"],
              e_ov["verdict"]))

    # ---- process classification: crash/timeout/cannot_start are not rejections ----
    crash = R.classify_child(_child(child_bin, "crash"))
    crash_neg = R.negative_acceptance(crash["classification"])
    ok = (crash["classification"] == "crash_signal" and crash["signal"] is not None
          and crash_neg["accepted"] is False)
    _case(cases, "neg_crash_as_reject", ok,
          "classification=%s signal=%s negative_accepted=%s" % (
              crash["classification"], crash["signal"], crash_neg["accepted"]))

    timeout = R.classify_child(_child(child_bin, "timeout", timeout=0.7))
    tneg = R.negative_acceptance(timeout["classification"])
    ok = (timeout["classification"] == "timeout" and timeout["timed_out"] is True
          and tneg["accepted"] is False)
    _case(cases, "neg_timeout_as_reject", ok,
          "classification=%s accepted=%s" % (timeout["classification"], tneg["accepted"]))

    nostart = R.classify_child(R.run_process(
        [os.path.join(tmp_dir, "definitely-no-such-wp05-child-binary")], timeout=3.0))
    nneg = R.negative_acceptance(nostart["classification"])
    ok = nostart["classification"] == "cannot_start" and nneg["accepted"] is False
    _case(cases, "neg_cannot_start_as_reject", ok,
          "classification=%s accepted=%s" % (nostart["classification"], nneg["accepted"]))

    reject = R.classify_child(_child(child_bin, "reject"))
    rneg = R.negative_acceptance(reject["classification"])
    ok = (reject["classification"] == "business_reject" and rneg["accepted"] is True)
    _case(cases, "pos_business_reject_classified", ok,
          "classification=%s accepted=%s" % (reject["classification"], rneg["accepted"]))

    af = R.classify_child(_child(child_bin, "assert_fail"))
    ok = af["classification"] == "assertion_failure"
    _case(cases, "neg_assert_fail_distinct", ok,
          "classification=%s" % af["classification"])

    mal = R.classify_child(_child(child_bin, "malformed"))
    env_err = R.classify_child(_child(child_bin, "env_error"))
    ok = (mal["classification"] == "malformed_envelope"
          and env_err["classification"] == "environment_error"
          and mal["classification"] not in ("pass", "business_reject")
          and env_err["classification"] not in ("pass", "business_reject"))
    _case(cases, "neg_malformed_envelope", ok,
          "malformed=%s env_error=%s" % (mal["classification"], env_err["classification"]))

    unk = R.classify_child(_child(child_bin, "unknown"))
    ok = unk["classification"] == "unknown_outcome" and unk["envelope"] is not None \
        and unk["envelope"]["unknowns"] == 1 and unk["envelope"]["exit_code"] == 2
    _case(cases, "pos_unknowns_counted_blocked", ok,
          "classification=%s unknowns=%s exit=%s" % (
              unk["classification"],
              unk["envelope"]["unknowns"] if unk["envelope"] else None,
              unk["envelope"]["exit_code"] if unk["envelope"] else None))

    # ---- fault_checker_missing: missing registered checker is never skipped ----
    reg = R.CheckRegistry()
    reg.register("diagnostics.present", lambda: True)
    items = [
        {"id": "diagnostics.present", "expected_source": "T5:MPS-16:fault_checker_missing"},
        {"id": "diagnostics.missing.checker",
         "expected_source": "T5:MPS-16:fault_checker_missing"},
    ]
    renv = reg.execute(items, probe_id="missing-checker")
    missing_case = [c for c in renv["cases"] if c["case"] == "diagnostics.missing.checker"]
    ok = (renv["verdict"] == "blocked" and renv["exit_code"] == 2
          and renv["unknowns"] == 1 and renv["passes"] == 1 and renv["failures"] == 0
          and renv["count_formula_ok"] is True and len(missing_case) == 1
          and missing_case[0]["status"] == "unknown"
          and missing_case[0]["reason"] == "checker_unavailable")
    _case(cases, "fault_checker_missing", ok,
          "verdict=%s unknowns=%d reason=%s" % (
              renv["verdict"], renv["unknowns"],
              missing_case[0]["reason"] if missing_case else "case_missing"))

    # ---- supplementary controls ----
    forged = R.evaluate_cases("forged", [R.make_case("one")], reported_summary={
        "expected": 5, "checked": 5, "passes": 5, "failures": 0,
        "unknowns": 0, "blocked": 0, "warnings": [], "verdict": "pass"})
    forged_child = R.classify_child(_child(child_bin, "forged"))
    missing_case_child = R.classify_child(_child(child_bin, "missing_case"))
    ok = (forged["verdict"] == "fail" and "summary_mismatch" in forged["reasons"]
          and forged_child["classification"] != "pass"
          and forged_child["classification"] not in ("pass", "business_reject")
          and missing_case_child["classification"] not in ("pass", "business_reject"))
    _case(cases, "neg_forged_summary", ok,
          "forged=%s/%s child_forged=%s child_missing_case=%s" % (
              forged["verdict"], forged["reasons"], forged_child["classification"],
              missing_case_child["classification"]))

    unk_env = R.evaluate_cases("unknowns", [
        R.make_case("p"), R.make_case("u", "unknown", reason="budget_exhausted")])
    ok = (unk_env["passes"] == 1 and unk_env["failures"] == 0
          and unk_env["unknowns"] == 1 and unk_env["checked"] == 2
          and unk_env["unknowns"] == unk_env["unknowns"]
          and unk_env["count_formula_ok"] is True and unk_env["verdict"] == "blocked"
          and unk_env["exit_code"] == 2
          and any("budget_exhausted" in r for r in unk_env["reasons"]))
    _case(cases, "pos_unknowns_reason_visible", ok,
          "verdict=%s unknowns=%d reasons=%s" % (
              unk_env["verdict"], unk_env["unknowns"], unk_env["reasons"]))

    ok = (R.exit_code_for("pass") == 0 and R.exit_code_for("fail") == 1
          and R.exit_code_for("blocked") == 2
          and e_mixed["exit_code"] == 1 and e_warn["exit_code"] == 0
          and unk_env["exit_code"] == 2)
    _case(cases, "pos_exit_code_semantics", ok, "pass=0 fail=1 blocked=2")

    return cases

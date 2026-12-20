#!/usr/bin/env python3
"""WP-05 shared runner library for MPS-16 (diagnostics must not mask missing evidence).

Independent verification-side library. Oracle: D13 v1.11 section 13 / appendix C
MPS-16, T5 MPS-16, and the frozen public headers. It never reads an implementation
expectation table and never imports implementation tests.

Envelope rules (D13 section 13):
  * expected / checked / passes / failures / unknowns / warnings / reasons /
    disposition / op id / object+version / domain / expected source / target.
  * normal counts satisfy checked == passes + failures + unknowns and
    expected == checked + blocked (not executed).
  * overflow is visible (overflow flag + fields), saturates at UINT64_MAX and
    never proves completeness (count_formula_ok is false, verdict fail).
  * expected == 0 is a pass ONLY with independent evidence that the expected set
    is truly empty; otherwise it fails with no_criteria.
  * expected > 0 and checked == 0 fails (zero checked criteria).
  * unknowns are counted separately from failures and give verdict blocked.
  * warnings never change the projection.
  * exit code is 0 pass / 1 fail / 2 blocked, always with the structured envelope.
  * a child process summary is never trusted: counts are recomputed from case
    records and compared with the reported summary.
"""
from __future__ import annotations

import json
import os
import signal
import subprocess
import time
from typing import Any, Callable, Dict, Iterable, List, Optional, Sequence, Tuple

UINT64_MAX = (1 << 64) - 1
EXIT_PASS = 0
EXIT_FAIL = 1
EXIT_BLOCKED = 2

CASE_STATUSES = ("pass", "fail", "unknown", "blocked")
COUNT_KEYS = ("expected", "checked", "passes", "failures", "unknowns", "blocked")
COUNT_FORMULA = "checked == passes + failures + unknowns; expected == checked + blocked"

CLASSIFICATIONS = (
    "pass",
    "business_reject",
    "assertion_failure",
    "unknown_outcome",
    "crash_signal",
    "timeout",
    "cannot_start",
    "malformed_envelope",
    "environment_error",
)

REQUIRED_CASE_FIELDS = (
    "probe", "case", "status", "object", "version", "domain", "expected",
    "expected_source", "checked", "warnings", "reason", "disposition", "op",
    "target",
)


class EnvelopeError(ValueError):
    pass


def exit_code_for(verdict: str) -> int:
    if verdict == "pass":
        return EXIT_PASS
    if verdict == "blocked":
        return EXIT_BLOCKED
    return EXIT_FAIL


def _as_count(value: Any, where: str) -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise EnvelopeError(f"{where}: count must be an integer, got {type(value).__name__}")
    if value < 0:
        raise EnvelopeError(f"{where}: negative count {value}")
    return value


def make_case(
    name: str,
    status: str = "pass",
    expected: int = 1,
    checked: Optional[int] = None,
    warnings: Sequence[str] = (),
    reason: Optional[str] = None,
    disposition: Optional[str] = None,
    op: Optional[str] = None,
    object: str = "wp05.runner",
    version: str = "wp05.v1",
    domain: str = "diagnostics",
    expected_source: str = "T5:MPS-16",
    target: str = "local:wp05",
    detail: str = "",
    probe: str = "wp05-runner",
    **extra: Any,
) -> Dict[str, Any]:
    """Build a complete D13 section 13 result case record."""
    if status not in CASE_STATUSES:
        raise EnvelopeError(f"bad status {status!r}")
    if checked is None:
        checked = 0 if status == "blocked" else expected
    if reason is None:
        reason = {"pass": "ok", "fail": "check_failed", "unknown": "unknown",
                  "blocked": "not_executed"}[status]
    if disposition is None:
        disposition = {"pass": "record", "fail": "fail", "unknown": "block",
                       "blocked": "none"}[status]
    if op is None:
        op = "op:" + name
    rec: Dict[str, Any] = {
        "probe": probe, "case": name, "status": status, "object": object,
        "version": version, "domain": domain, "expected": expected,
        "expected_source": expected_source, "checked": checked,
        "warnings": list(warnings), "reason": reason, "disposition": disposition,
        "op": op, "target": target, "detail": detail,
    }
    rec.update(extra)
    return rec


def legal_empty_evidence(source: str, method: str, expected_set_size: int = 0,
                         observed_count: int = 0, independent: bool = True,
                         digest: Optional[str] = None) -> Dict[str, Any]:
    """Independent evidence that the expected set is truly empty (D13 row 3)."""
    ev = {
        "source": source, "method": method,
        "expected_set_size": expected_set_size, "observed_count": observed_count,
        "independent": independent,
    }
    if digest is not None:
        ev["digest"] = digest
    return ev


def legal_empty_evidence_valid(ev: Any) -> bool:
    if not isinstance(ev, dict):
        return False
    if not isinstance(ev.get("source"), str) or not ev["source"].strip():
        return False
    if not isinstance(ev.get("method"), str) or not ev["method"].strip():
        return False
    if ev.get("expected_set_size") != 0 or ev.get("observed_count") != 0:
        return False
    if ev.get("independent") is not True:
        return False
    return True


def evaluate_cases(
    probe_id: str,
    cases: Sequence[Dict[str, Any]],
    legal_empty_evidence: Optional[Dict[str, Any]] = None,
    reported_summary: Optional[Dict[str, Any]] = None,
    strict: bool = True,
) -> Dict[str, Any]:
    """Recompute counts from case records, validate envelope rules and return verdict.

    Never raises for bad counts; records schema/formula problems and fails closed.
    """
    problems: List[str] = []
    reasons: List[str] = []
    overflow_fields: List[str] = []
    zero_checked_pass_cases: List[str] = []
    warnings: List[str] = []
    overflow = False

    sums = {k: 0 for k in COUNT_KEYS}

    def add_count(key: str, amount: int) -> None:
        nonlocal overflow
        cur = sums[key]
        total = cur + amount
        if total > UINT64_MAX:
            overflow = True
            if key not in overflow_fields:
                overflow_fields.append(key)
            sums[key] = UINT64_MAX
        else:
            sums[key] = total

    for i, c in enumerate(cases):
        if not isinstance(c, dict):
            problems.append(f"case{i}:not_a_dict")
            continue
        name = str(c.get("case", f"case{i}"))
        if strict:
            for key in REQUIRED_CASE_FIELDS:
                if key not in c:
                    problems.append(f"schema_missing:{name}.{key}")
        status = c.get("status")
        if status not in CASE_STATUSES:
            problems.append(f"schema_bad_status:{name}:{status}")
            status = "unknown"
        try:
            e = _as_count(c.get("expected", 1), f"{name}.expected")
            chk = _as_count(c.get("checked", 0 if status == "blocked" else 1), f"{name}.checked")
        except EnvelopeError as ex:
            problems.append("bad_count:" + str(ex))
            continue
        if strict:
            es = c.get("expected_source")
            if not isinstance(es, str) or not es.strip():
                problems.append(f"schema_expected_source_missing:{name}")
            rs = c.get("reason")
            if not isinstance(rs, str) or not rs.strip():
                problems.append(f"schema_reason_missing:{name}")
            for key in ("disposition", "op", "object", "version", "domain", "target"):
                v = c.get(key)
                if not isinstance(v, str) or not v.strip():
                    problems.append(f"schema_missing_value:{name}.{key}")
        w = c.get("warnings", [])
        if not isinstance(w, list):
            problems.append(f"schema_warnings_not_list:{name}")
            w = []
        for item in w:
            warnings.append(str(item))
        add_count("expected", e)
        add_count("checked", chk)
        if status == "pass":
            if chk == 0:
                zero_checked_pass_cases.append(name)
            add_count("passes", chk)
        elif status == "fail":
            if chk == 0:
                problems.append(f"fail_case_zero_checked:{name}")
            add_count("failures", chk)
        elif status == "unknown":
            if chk == 0:
                problems.append(f"unknown_case_zero_checked:{name}")
            add_count("unknowns", chk)
            reasons.append("unknown:" + name + ":" + str(c.get("reason", "unknown")))
        elif status == "blocked":
            if chk != 0:
                problems.append(f"blocked_case_checked_nonzero:{name}")
        if status != "blocked" and chk > e:
            problems.append(f"checked_exceeds_expected:{name}")

    if sums["expected"] >= sums["checked"]:
        sums["blocked"] = sums["expected"] - sums["checked"]
    else:
        sums["blocked"] = 0
        problems.append("checked_exceeds_expected_total")

    formula_ok = (
        not overflow
        and not problems
        and sums["checked"] == sums["passes"] + sums["failures"] + sums["unknowns"]
        and sums["expected"] == sums["checked"] + sums["blocked"]
    )

    summary_mismatch: List[str] = []
    reported_verdict = None
    if reported_summary is not None:
        if not isinstance(reported_summary, dict):
            summary_mismatch.append("summary_not_object")
        else:
            reported_verdict = reported_summary.get("verdict")
            for key in COUNT_KEYS:
                if key not in reported_summary:
                    summary_mismatch.append("missing:" + key)
                    continue
                rv = _as_count(reported_summary.get(key), "summary." + key)
                if rv > UINT64_MAX:
                    overflow = True
                    if "summary." + key not in overflow_fields:
                        overflow_fields.append("summary." + key)
                    rv = UINT64_MAX
                if rv != sums[key]:
                    summary_mismatch.append(key)
            if "warnings" in reported_summary:
                rw = reported_summary.get("warnings")
                if not isinstance(rw, list):
                    summary_mismatch.append("warnings_type")
                elif [str(x) for x in rw] != warnings:
                    summary_mismatch.append("warnings")
            if reported_summary.get("overflow") is True and not overflow:
                overflow = True
                overflow_fields.append("summary.overflow_claim")
            if reported_summary.get("count_formula_ok") is False:
                formula_ok = False
                problems.append("summary_reported_formula_false")

    if overflow:
        reasons.append("count_saturated")
    if zero_checked_pass_cases:
        reasons.append("empty_loop_pass")
    for n in zero_checked_pass_cases:
        reasons.append("empty_loop_case:" + n)
    if summary_mismatch:
        reasons.append("summary_mismatch")
        reasons.extend("summary_mismatch:" + m for m in summary_mismatch)
    if problems:
        reasons.extend("schema:" + p for p in problems)
    if not formula_ok and not overflow:
        reasons.append("count_formula_mismatch")

    legal_empty = False
    verdict = "fail"
    if overflow or problems or summary_mismatch or zero_checked_pass_cases:
        verdict = "fail"
    elif sums["expected"] == 0:
        if legal_empty_evidence_valid(legal_empty_evidence) and sums["checked"] == 0 \
                and sums["passes"] == 0 and sums["failures"] == 0 and sums["unknowns"] == 0:
            legal_empty = True
            verdict = "pass"
        else:
            verdict = "fail"
            reasons.append("no_criteria")
    elif sums["checked"] == 0:
        verdict = "fail"
        reasons.append("zero_checked")
    elif sums["failures"] > 0:
        verdict = "fail"
        reasons.append("failures_present")
    elif sums["unknowns"] > 0:
        verdict = "blocked"
        reasons.append("unknowns_present")
    elif sums["blocked"] > 0:
        verdict = "blocked"
        reasons.append("not_executed_present")
    elif not formula_ok:
        verdict = "fail"
        reasons.append("count_formula_mismatch")
    elif sums["passes"] > 0:
        verdict = "pass"
    else:
        verdict = "fail"
        reasons.append("no_checks")

    return {
        "probe": probe_id,
        "expected": sums["expected"],
        "checked": sums["checked"],
        "passes": sums["passes"],
        "failures": sums["failures"],
        "unknowns": sums["unknowns"],
        "blocked": sums["blocked"],
        "warnings": warnings,
        "count_formula_ok": formula_ok,
        "count_formula": COUNT_FORMULA,
        "overflow": overflow,
        "overflow_fields": sorted(set(overflow_fields)),
        "summary_mismatch": summary_mismatch,
        "schema_problems": problems,
        "zero_checked_pass_cases": zero_checked_pass_cases,
        "legal_empty": legal_empty,
        "legal_empty_evidence": legal_empty_evidence if legal_empty else None,
        "reasons": reasons,
        "reported_verdict": reported_verdict,
        "verdict": verdict,
        "exit_code": exit_code_for(verdict),
    }


def parse_json_lines(text: str) -> Tuple[List[Dict[str, Any]], Optional[Dict[str, Any]], List[str]]:
    """Parse stdout JSON lines into (cases, summary, malformed_lines)."""
    cases: List[Dict[str, Any]] = []
    summary: Optional[Dict[str, Any]] = None
    malformed: List[str] = []
    for line in (text or "").splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            obj = json.loads(line)
        except Exception:
            malformed.append(line[:160])
            continue
        if not isinstance(obj, dict):
            malformed.append(line[:160])
            continue
        if obj.get("summary") is True:
            if summary is not None:
                malformed.append("duplicate_summary")
            summary = obj
        elif obj.get("kind") == "business_reject":
            if summary is not None:
                malformed.append("duplicate_summary")
            summary = obj
        elif "case" in obj:
            cases.append(obj)
    return cases, summary, malformed


def run_process(cmd: Sequence[str], timeout: float = 60.0, cwd: Optional[str] = None,
                env: Optional[Dict[str, str]] = None) -> Dict[str, Any]:
    """Run a child in its own process group; report rc/signal/timeout/start_error."""
    e = os.environ.copy()
    if env:
        e.update(env)
    t0 = time.monotonic()
    try:
        p = subprocess.Popen(list(cmd), cwd=cwd, env=e, stdout=subprocess.PIPE,
                             stderr=subprocess.PIPE, text=True, start_new_session=True)
    except OSError as ex:
        return {"rc": None, "signal": None, "timed_out": False, "start_error": True,
                "start_error_text": str(ex), "elapsed": time.monotonic() - t0,
                "stdout": "", "stderr": ""}
    try:
        out, err = p.communicate(timeout=timeout)
        return {"rc": p.returncode,
                "signal": -p.returncode if p.returncode is not None and p.returncode < 0 else None,
                "timed_out": False, "start_error": False,
                "elapsed": time.monotonic() - t0, "stdout": out, "stderr": err}
    except subprocess.TimeoutExpired:
        try:
            os.killpg(os.getpgid(p.pid), signal.SIGKILL)
        except (ProcessLookupError, PermissionError, OSError):
            try:
                p.kill()
            except OSError:
                pass
        try:
            out, err = p.communicate(timeout=5)
        except Exception:
            out, err = "", ""
        return {"rc": None, "signal": None, "timed_out": True, "start_error": False,
                "elapsed": time.monotonic() - t0, "stdout": out or "", "stderr": err or ""}


def classify_child(result: Dict[str, Any]) -> Dict[str, Any]:
    """Classify a child process result into strictly separated categories.

    crash_signal / timeout / cannot_start / environment_error / malformed_envelope
    are never a business rejection; a summary is recomputed from case records.
    """
    out: Dict[str, Any] = {
        "classification": "environment_error",
        "rc": result.get("rc"),
        "signal": result.get("signal"),
        "timed_out": bool(result.get("timed_out", False)),
        "start_error": bool(result.get("start_error", False)),
        "elapsed": round(float(result.get("elapsed", 0.0)), 4),
        "reasons": [],
        "cases": [],
        "reported_summary": None,
        "envelope": None,
        "malformed_lines": [],
    }
    if out["start_error"]:
        out["classification"] = "cannot_start"
        out["reasons"].append("start_error:" + str(result.get("start_error_text", ""))[:200])
        return out
    if out["timed_out"]:
        out["classification"] = "timeout"
        out["reasons"].append("child_timed_out")
        return out
    rc = out["rc"]
    if out["signal"] is not None or (isinstance(rc, int) and rc < 0):
        out["classification"] = "crash_signal"
        out["reasons"].append("child_died_by_signal:" + str(out["signal"]))
        return out
    cases, summary, malformed = parse_json_lines(result.get("stdout", ""))
    out["cases"] = cases
    out["reported_summary"] = summary
    out["malformed_lines"] = malformed
    if summary is None:
        if isinstance(rc, int) and rc in (0, 1, 2):
            out["classification"] = "malformed_envelope"
            out["reasons"].append("missing_summary_envelope")
        else:
            out["classification"] = "environment_error"
            out["reasons"].append("nonzero_or_abnormal_exit_without_envelope:" + str(rc))
        return out
    if summary.get("kind") == "business_reject":
        if rc == 1 and isinstance(summary.get("reason"), str) and summary["reason"].strip() \
                and summary.get("zero_side_effect") is True:
            out["classification"] = "business_reject"
            out["reasons"].append("business_reject_named:" + summary["reason"])
        else:
            out["classification"] = "malformed_envelope"
            out["reasons"].append("business_reject_missing_rc_reason_or_zero_side_effect")
        return out
    env = evaluate_cases(str(summary.get("probe") or "child"), cases,
                         reported_summary=summary)
    out["envelope"] = env
    if rc not in (0, 1, 2):
        out["classification"] = "environment_error"
        out["reasons"].append("exit_code_outside_0_1_2:" + str(rc))
        return out
    if malformed:
        out["reasons"].append("malformed_json_lines:" + str(len(malformed)))
    verdict = env["verdict"]
    if verdict == "pass":
        if rc == 0 and not malformed:
            out["classification"] = "pass"
        else:
            out["classification"] = "malformed_envelope"
            out["reasons"].append("pass_envelope_but_rc_or_stream_inconsistent")
    elif verdict == "blocked":
        if rc == 2:
            out["classification"] = "unknown_outcome"
            out["reasons"].extend(env["reasons"])
        else:
            out["classification"] = "malformed_envelope"
            out["reasons"].append("blocked_envelope_but_rc_" + str(rc))
    else:
        if rc == 1 and not env["summary_mismatch"] and not env["overflow"] and not malformed:
            out["classification"] = "assertion_failure"
            out["reasons"].extend(env["reasons"])
        else:
            out["classification"] = "malformed_envelope"
            out["reasons"].append("fail_envelope_but_rc_or_summary_inconsistent")
            out["reasons"].extend(env["reasons"])
    return out


def negative_acceptance(
    classification: str, expected_classification: str = "business_reject"
) -> Dict[str, Any]:
    """Only a verified normal business rejection is a passing negative control."""
    if classification == "business_reject" and expected_classification == "business_reject":
        return {"accepted": True, "reason": "business_reject_verified"}
    return {"accepted": False, "reason": classification + "_is_not_business_reject"}


class CheckRegistry:
    """Manifest-driven checks: a missing checker is never silently skipped."""

    def __init__(self) -> None:
        self._checkers: Dict[str, Callable[[], bool]] = {}

    def register(self, item_id: str, fn: Callable[[], bool]) -> None:
        self._checkers[item_id] = fn

    def execute(
        self,
        expected_items: Sequence[Dict[str, Any]],
        probe_id: str = "wp05-registry",
        legal_empty_evidence: Optional[Dict[str, Any]] = None,
    ) -> Dict[str, Any]:
        cases: List[Dict[str, Any]] = []
        for it in expected_items:
            iid = str(it["id"])
            src = str(it.get("expected_source", "manifest"))
            obj = str(it.get("object", "wp05.registry"))
            dom = str(it.get("domain", "diagnostics"))
            fn = self._checkers.get(iid)
            if fn is None:
                cases.append(make_case(
                    iid, "unknown", expected=1, checked=1,
                    reason="checker_unavailable", disposition="block",
                    object=obj, domain=dom, expected_source=src,
                    detail="no checker registered for expected item " + iid,
                    probe=probe_id,
                ))
                continue
            try:
                ok = bool(fn())
                reason = "ok" if ok else "check_failed"
                detail = "" if ok else "checker returned false"
                status = "pass" if ok else "fail"
            except Exception as ex:  # checker error is unknown, never pass
                ok = False
                status = "unknown"
                reason = "checker_error"
                detail = type(ex).__name__ + ": " + str(ex)[:160]
            cases.append(make_case(
                iid, status, expected=1, checked=1, reason=reason,
                object=obj, domain=dom, expected_source=src, detail=detail,
                probe=probe_id,
            ))
        env = evaluate_cases(probe_id, cases, legal_empty_evidence=legal_empty_evidence)
        env["cases"] = cases
        return env


def validate_result_document(doc: Dict[str, Any]) -> List[str]:
    """Validate the suite envelope persisted in result.json (MPS-16 fields)."""
    errs: List[str] = []
    if not isinstance(doc, dict):
        return ["document_not_object"]
    s = doc.get("suite")
    if not isinstance(s, dict):
        return ["missing_suite"]
    need = ("expected", "checked", "passes", "failures", "unknowns", "blocked",
            "warnings", "count_formula_ok", "overflow", "overflow_fields",
            "verdict", "exit_code", "reasons", "count_formula")
    for k in need:
        if k not in s:
            errs.append("suite_missing:" + k)
    if errs:
        return errs
    if s["exit_code"] != exit_code_for(s["verdict"]):
        errs.append("exit_code_semantics")
    if s["overflow"] and s["verdict"] != "fail":
        errs.append("overflow_not_fail")
    if s["overflow"] and not s["overflow_fields"]:
        errs.append("overflow_without_fields")
    if s["overflow"] and s["count_formula_ok"]:
        errs.append("overflow_claims_formula_ok")
    if not s["overflow"] and s["checked"] != s["passes"] + s["failures"] + s["unknowns"]:
        errs.append("count_formula_checked")
    if not s["overflow"] and s["expected"] != s["checked"] + s["blocked"]:
        errs.append("count_formula_expected")
    if s["verdict"] == "pass" and s["checked"] == 0 and not s.get("legal_empty"):
        errs.append("empty_pass_without_legal_empty")
    if s["verdict"] == "pass" and (s["failures"] or s["unknowns"]):
        errs.append("pass_with_failures_or_unknowns")
    for key in ("unknowns", "overflow", "overflow_fields", "count_formula_ok"):
        if key not in s:
            errs.append("suite_missing:" + key)
    return errs


def write_json(path: str, obj: Any) -> None:
    with open(path, "w", encoding="utf-8") as f:
        json.dump(obj, f, ensure_ascii=False, indent=2)
        f.write("\n")

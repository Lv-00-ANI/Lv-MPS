#!/usr/bin/env python3
"""M8-P07 runner self-test: verdict/count-formula/false-pass checks for the M8
 * JSONL probe protocol (uses the real m8v_common.probe_from_summary)."""
import json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import m8v_common as C

PROBE = "M8-P07"; EXP=[0]; CHK=[0]; PAS=[0]; FAI=[0]
def emit(cid, desc, ok, actual):
    EXP[0]+=1; CHK[0]+=1
    if ok: PAS[0]+=1
    else: FAI[0]+=1
    print(json.dumps({"case": cid, "probe": PROBE, "ok": bool(ok), "expected": "verdict as specified", "actual": actual, "desc": desc})); sys.stdout.flush()
def mk(verdict, exp, chk, pas, fail, blk, rc=0, timed=False, sig=None, start=False, summary=True):
    s = {"summary": True, "probe": "X", "verdict": verdict, "expected": exp, "checked": chk, "passes": pas, "failures": fail, "blocked": blk}
    txt = (json.dumps(s) + "\n") if summary else ""
    return {"stdout": txt, "rc": rc, "signal": sig, "timed_out": timed, "start_error": start, "elapsed": 0.01, "stderr": ""}
def verdict_of(**kw):
    return C.probe_from_summary("X", "x", "selftest", None, mk(**kw))["verdict"]

emit("P07.T01", "passing probe (expected=5 checked=5 passes=5 failures=0 blocked=0, rc=0) -> pass",
     verdict_of(verdict="pass", exp=5, chk=5, pas=5, fail=0, blk=0) == "pass", "pass")
emit("P07.T02", "timed out probe -> fail (timeouts are never successful rejection or pass)",
     verdict_of(verdict="pass", exp=5, chk=5, pas=5, fail=0, blk=0, timed=True) == "fail", "fail")
emit("P07.T03", "signal-killed probe -> fail",
     verdict_of(verdict="pass", exp=5, chk=5, pas=5, fail=0, blk=0, sig=9) == "fail", "fail")
emit("P07.T04", "start error -> fail",
     verdict_of(verdict="pass", exp=5, chk=5, pas=5, fail=0, blk=0, start=True) == "fail", "fail")
emit("P07.T05", "zero criteria (expected=0 checked=0) -> fail, not vacuous pass",
     verdict_of(verdict="pass", exp=0, chk=0, pas=0, fail=0, blk=0) == "fail", "fail")
emit("P07.T06", "expected>0 but checked=0 -> fail",
     verdict_of(verdict="pass", exp=5, chk=0, pas=0, fail=0, blk=0) == "fail", "fail")
emit("P07.T07", "count formula broken (checked != passes+failures) -> fail",
     verdict_of(verdict="pass", exp=5, chk=5, pas=4, fail=0, blk=0) == "fail", "fail")
emit("P07.T08", "expected != checked+blocked -> fail",
     verdict_of(verdict="pass", exp=6, chk=5, pas=5, fail=0, blk=0) == "fail", "fail")
emit("P07.T09", "any failure -> fail even if probe summary claimed pass",
     verdict_of(verdict="pass", exp=5, chk=5, pas=4, fail=1, blk=0) == "fail", "fail")
emit("P07.T10", "blocked>0 with claimed pass -> blocked (never pass)",
     verdict_of(verdict="pass", exp=5, chk=4, pas=4, fail=0, blk=1) == "blocked", "blocked")
emit("P07.T11", "pass verdict with nonzero rc -> fail",
     verdict_of(verdict="pass", exp=5, chk=5, pas=5, fail=0, blk=0, rc=1) == "fail", "fail")
emit("P07.T12", "missing summary JSONL -> error -> fail (no implicit pass)",
     verdict_of(verdict="pass", exp=5, chk=5, pas=5, fail=0, blk=0, summary=False) == "fail", "fail/error")
emit("P07.T13", "blocked probe (blocked=2 checked=3 expected=5 failures=0, rc=1) stays blocked, never pass",
     verdict_of(verdict="blocked", exp=5, chk=3, pas=3, fail=0, blk=2, rc=1) == "blocked", "blocked")
emit("P07.T14", "blocked probe with claimed pass verdict and rc=0 still blocked",
     verdict_of(verdict="pass", exp=5, chk=3, pas=3, fail=0, blk=2, rc=0) == "blocked", "blocked")
verdict = "pass" if FAI[0] == 0 and CHK[0] > 0 else "fail"
print(json.dumps({"summary": True, "probe": PROBE, "verdict": verdict, "expected": EXP[0], "checked": CHK[0], "passes": PAS[0], "failures": FAI[0], "blocked": 0}))
sys.exit(0 if verdict == "pass" else 1)

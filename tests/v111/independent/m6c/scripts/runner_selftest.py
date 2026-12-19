#!/usr/bin/env python3
"""M6c-P08 runner verdict / count-formula / false-pass self-test (O7)."""
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import m6cv_common as C

exp = 0; chk = 0; ps = 0; fl = 0

def case(cid, desc, ok, expected, actual):
    global exp, chk, ps, fl
    exp += 1; chk += 1
    if ok: ps += 1
    else: fl += 1
    print(json.dumps({"case": cid, "probe": "M6c-P08", "ok": bool(ok),
                      "expected": expected, "actual": actual, "desc": desc}, ensure_ascii=False))

def mk(text, rc=0, **kw):
    res = {"stdout": text, "rc": rc, "signal": None, "timed_out": False,
           "start_error": False, "elapsed": 0.1}
    res.update(kw)
    return C.probe_from_summary("M6c-PX", "synthetic", "test", None, res)

def line(**obj):
    return json.dumps(obj) + "\n"

pass_text = line(case="C1", ok=True) + line(summary=True, probe="M6c-PX", verdict="pass", expected=2, checked=2, passes=2, failures=0, blocked=0)
p = mk(pass_text)
case("P08.R01", "pass: rc 0, formula balanced, no failures/blockers -> pass",
     p["verdict"] == "pass" and p["count_formula_ok"], "verdict=pass",
     "verdict=%s reasons=%s" % (p["verdict"], p["reasons"]))

fail_text = line(case="C1", ok=False) + line(summary=True, probe="M6c-PX", verdict="pass", expected=1, checked=1, passes=0, failures=1, blocked=0)
p = mk(fail_text)
case("P08.R02", "any failed criterion forces fail even if the probe claims pass", p["verdict"] == "fail",
     "verdict=fail", "verdict=%s" % p["verdict"])

blocked_text = line(summary=True, probe="M6c-PX", verdict="pass", expected=3, checked=2, passes=2, failures=0, blocked=1)
p = mk(blocked_text, rc=0)
case("P08.R03", "blocked criterion is never counted as pass (verdict becomes blocked)", p["verdict"] == "blocked",
     "verdict=blocked", "verdict=%s" % p["verdict"])

badf = line(summary=True, probe="M6c-PX", verdict="pass", expected=2, checked=2, passes=1, failures=0, blocked=0)
p = mk(badf)
case("P08.R04", "count formula mismatch (checked != passes + failures) forces fail", p["verdict"] == "fail" and not p["count_formula_ok"],
     "verdict=fail", "verdict=%s formula=%s" % (p["verdict"], p["count_formula_ok"]))

zero = line(summary=True, probe="M6c-PX", verdict="pass", expected=0, checked=0, passes=0, failures=0, blocked=0)
p = mk(zero)
case("P08.R05", "zero criteria is never a pass", p["verdict"] == "fail", "verdict=fail", "verdict=%s" % p["verdict"])

p = mk(pass_text, timed_out=True)
case("P08.R06", "timeout is never a successful pass/rejection", p["verdict"] == "fail", "verdict=fail", "verdict=%s" % p["verdict"])

p = mk(pass_text, rc=2)
case("P08.R07", "nonzero exit with a pass summary forces fail", p["verdict"] == "fail", "verdict=fail", "verdict=%s" % p["verdict"])

p = mk(pass_text, signal=11)
case("P08.R08", "death by signal forces fail", p["verdict"] == "fail", "verdict=fail", "verdict=%s" % p["verdict"])

p = mk("", rc=0)
case("P08.R09", "empty output (no summary) is an error, not pass", p["verdict"] == "fail", "verdict=fail", "verdict=%s" % p["verdict"])

badb = line(summary=True, probe="M6c-PX", verdict="pass", expected=3, checked=2, passes=2, failures=0, blocked=0)
p = mk(badb)
case("P08.R10", "blocked count breaking expected == checked + blocked forces fail", p["verdict"] == "fail", "verdict=fail", "verdict=%s" % p["verdict"])

summary = {"summary": True, "probe": "M6c-P08", "verdict": "pass" if fl == 0 else "fail",
           "expected": exp, "checked": chk, "passes": ps, "failures": fl, "blocked": 0}
print(json.dumps(summary))
sys.exit(0 if fl == 0 else 1)

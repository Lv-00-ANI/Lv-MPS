#!/usr/bin/env python3
"""Shared helpers for the M6c independent verification runner."""
import hashlib
import os
import subprocess
import time
from datetime import datetime, timezone


def now_utc():
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def run(cmd, cwd=None, env=None, timeout=120):
    t0 = time.time()
    r = {"cmd": cmd if isinstance(cmd, str) else " ".join(cmd), "rc": None, "signal": None,
         "timed_out": False, "start_error": False, "elapsed": 0.0, "stdout": "", "stderr": ""}
    try:
        p = subprocess.run(cmd, cwd=cwd, env=env, shell=isinstance(cmd, str),
                           capture_output=True, timeout=timeout)
        r["rc"] = p.returncode
        if p.returncode is not None and p.returncode < 0:
            r["signal"] = -p.returncode
        r["stdout"] = p.stdout.decode("utf-8", "replace")
        r["stderr"] = p.stderr.decode("utf-8", "replace")
    except subprocess.TimeoutExpired as e:
        r["timed_out"] = True
        r["stdout"] = (e.stdout or b"").decode("utf-8", "replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        r["stderr"] = (e.stderr or b"").decode("utf-8", "replace") if isinstance(e.stderr, bytes) else (e.stderr or "")
    except Exception as e:  # start failure is never a successful rejection
        r["start_error"] = True
        r["stderr"] = str(e)
    r["elapsed"] = time.time() - t0
    return r


def sha256_file(path):
    try:
        h = hashlib.sha256()
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        return h.hexdigest()
    except OSError:
        return None


def parse_jsonl(text):
    """Parse probe JSONL: returns (cases, summary). summary has 'summary': true."""
    cases, summary = [], None
    for line in (text or "").splitlines():
        line = line.strip()
        if not line.startswith("{"):
            continue
        try:
            import json
            obj = json.loads(line)
        except Exception:
            continue
        if obj.get("summary") is True:
            summary = obj
        elif "case" in obj:
            cases.append(obj)
    return cases, summary


def probe_from_summary(pid, name, backend, raw, res, binary_sha=None):
    """Turn a probe process result into a verdict using the post-checks."""
    cases, summary = parse_jsonl(res.get("stdout", ""))
    if summary is None:
        summary = {"probe": pid, "verdict": "error", "expected": 0, "checked": 0,
                   "passes": 0, "failures": 0, "blocked": 0}
    expected = int(summary.get("expected", 0) or 0)
    checked = int(summary.get("checked", 0) or 0)
    passes = int(summary.get("passes", 0) or 0)
    failures = int(summary.get("failures", 0) or 0)
    blocked = int(summary.get("blocked", 0) or 0)
    verdict = summary.get("verdict", "error")
    reasons = []
    if res.get("timed_out"):
        verdict = "fail"; reasons.append("probe timed out")
    if res.get("signal") is not None:
        verdict = "fail"; reasons.append("probe died by signal %s" % res.get("signal"))
    if res.get("start_error"):
        verdict = "fail"; reasons.append("probe start error")
    formula_ok = (checked == passes + failures) and (expected == checked + blocked)
    if expected <= 0 or checked <= 0 or not formula_ok:
        verdict = "fail"; reasons.append("count formula / zero criteria")
    if failures > 0:
        verdict = "fail"
    if blocked > 0 and verdict == "pass":
        verdict = "blocked"; reasons.append("some criteria blocked")
    if verdict == "pass" and res.get("rc") != 0:
        verdict = "fail"; reasons.append("nonzero exit on pass")
    if verdict == "blocked" and res.get("rc") == 0 and failures > 0:
        verdict = "fail"
    return {"id": pid, "name": name, "kind": "probe", "backend": backend, "raw": raw,
            "rc": res.get("rc"), "signal": res.get("signal"),
            "timed_out": bool(res.get("timed_out")),
            "start_error": bool(res.get("start_error", False)),
            "elapsed": round(res.get("elapsed", 0.0), 3),
            "expected": expected, "checked": checked, "passes": passes,
            "failures": failures, "blocked": blocked,
            "count_formula_ok": formula_ok, "verdict": verdict,
            "reasons": reasons, "binary_sha256": binary_sha, "cases": cases}


def write_log(run_dir, name, res, cmd_str=None):
    p = os.path.join(run_dir, "raw", name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "w", encoding="utf-8") as f:
        f.write("# command: %s\n" % (cmd_str or res.get("cmd", "")))
        f.write("# rc=%s signal=%s timed_out=%s start_error=%s elapsed=%.2fs\n" % (
            res.get("rc"), res.get("signal"), res.get("timed_out"),
            res.get("start_error", False), res.get("elapsed", 0.0)))
        f.write("--- stdout ---\n")
        f.write(res.get("stdout", "") or "")
        f.write("\n--- stderr ---\n")
        f.write(res.get("stderr", "") or "")
        f.write("\n")
    return p

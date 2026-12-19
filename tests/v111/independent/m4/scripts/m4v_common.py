"""Shared helpers for M4 independent verification (task-45, m4-verifier).

Observation is limited to public headers, public library entry points, process
facts, exit codes and externally visible side effects. No implementation
internal state table, implementation test assertion or old expected.json is
read as an oracle.
"""
import hashlib
import json
import os
import re
import signal
import subprocess
import sys
import time
from datetime import datetime, timezone


def emit_case(probe, case, status, expected=1, checked=1, detail="", **extra):
    rec = {
        "probe": probe,
        "case": case,
        "status": status,
        "expected": expected,
        "checked": checked,
        "detail": detail,
    }
    rec.update(extra)
    print(json.dumps(rec, ensure_ascii=False), flush=True)


def finish(probe, backend, cases, extra=None):
    """Compute M4 summary; a zero-criteria or inconsistent count is a failure."""
    expected = sum(c.get("expected", 1) for c in cases)
    checked = sum(c.get("checked", 1) for c in cases)
    passes = sum(1 for c in cases if c["status"] == "pass")
    failures = sum(1 for c in cases if c["status"] in ("fail", "error"))
    blocked = sum(1 for c in cases if c["status"] == "blocked")
    formula_ok = (checked == passes + failures) and (expected == checked + blocked)
    if expected == 0:
        verdict = "fail"
    elif failures > 0 or not formula_ok:
        verdict = "fail"
    elif blocked > 0:
        verdict = "blocked"
    elif checked == 0:
        verdict = "fail"
    else:
        verdict = "pass"
    summ = {
        "probe": probe,
        "summary": True,
        "backend": backend,
        "expected": expected,
        "checked": checked,
        "passes": passes,
        "failures": failures,
        "blocked": blocked,
        "count_formula_ok": formula_ok,
        "verdict": verdict,
    }
    if extra:
        summ.update(extra)
    print(json.dumps(summ, ensure_ascii=False), flush=True)
    return 0 if verdict == "pass" else (2 if verdict == "blocked" else 1)


def run(cmd, cwd=None, env=None, timeout=30, input_text=None, start_new_session=True):
    """Run a command; returns dict(rc, signal, timed_out, elapsed, stdout, stderr)."""
    e = os.environ.copy()
    if env:
        e.update(env)
    t0 = time.monotonic()
    try:
        p = subprocess.run(
            cmd,
            cwd=cwd,
            env=e,
            input=input_text,
            capture_output=True,
            text=True,
            timeout=timeout,
            start_new_session=start_new_session,
        )
        return {
            "rc": p.returncode,
            "signal": -p.returncode if p.returncode is not None and p.returncode < 0 else None,
            "timed_out": False,
            "elapsed": time.monotonic() - t0,
            "stdout": p.stdout,
            "stderr": p.stderr,
        }
    except subprocess.TimeoutExpired as ex:
        out = ex.stdout.decode(errors="replace") if isinstance(ex.stdout, bytes) else (ex.stdout or "")
        err = ex.stderr.decode(errors="replace") if isinstance(ex.stderr, bytes) else (ex.stderr or "")
        return {
            "rc": None,
            "signal": None,
            "timed_out": True,
            "elapsed": time.monotonic() - t0,
            "stdout": out,
            "stderr": err,
        }
    except OSError as ex:
        return {
            "rc": None,
            "signal": None,
            "timed_out": False,
            "elapsed": time.monotonic() - t0,
            "stdout": "",
            "stderr": str(ex),
            "start_error": True,
        }


def classify_negative(*, rc, signal=None, timed_out=False, start_error=False,
                     expected_rc=1, named_reason=False, zero_side_effect=False):
    """A negative case passes only if every T5 1.4 condition holds.

    Timeout, signal death and exec failure are never a successful rejection;
    non-zero exit alone is insufficient without a named reason and verified
    zero side effect.
    """
    if timed_out or start_error or signal is not None:
        return "fail"
    if rc != expected_rc:
        return "fail"
    if not named_reason or not zero_side_effect:
        return "fail"
    return "pass"


def ensure_new_run_dir(runs_root, run_id):
    """Create runs/<run-id> exclusively; never overwrite an existing run."""
    path = os.path.join(runs_root, run_id)
    os.makedirs(runs_root, exist_ok=True)
    os.mkdir(path)  # raises FileExistsError if the evidence run already exists
    return path


def git_info(root):
    def g(*args):
        r = run(["git", "-C", root] + list(args), timeout=180)
        if r["timed_out"] or r["rc"] != 0:
            raise RuntimeError(f"git {' '.join(args)} failed: rc={r['rc']} timed_out={r['timed_out']} stderr={r['stderr'][:200]}")
        return (r["stdout"] or "").strip()
    commit = g("rev-parse", "HEAD")
    status = g("status", "--porcelain")
    diff = g("diff", "--binary")
    h = hashlib.sha256()
    h.update(status.encode())
    h.update(diff.encode())
    return {
        "commit": commit,
        "dirty": bool(status),
        "status_lines": status.splitlines(),
        "tree_hash": h.hexdigest()[:16],
    }


def utc_now():
    return datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def sha256_file(path):
    h = hashlib.sha256()
    try:
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 20), b""):
                h.update(chunk)
        return h.hexdigest()
    except OSError:
        return None


def kill_group(proc):
    try:
        os.killpg(os.getpgid(proc.pid), signal.SIGKILL)
    except (ProcessLookupError, PermissionError, OSError):
        try:
            proc.kill()
        except OSError:
            pass
    try:
        proc.wait(timeout=5)
    except Exception:
        pass

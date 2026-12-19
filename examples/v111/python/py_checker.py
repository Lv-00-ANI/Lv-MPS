"""lv-MPS v1.11 M7 example: slow-path Python checker plugin.

A Python checker is interpreter-backed and therefore slow-path only. The
adapter reports path_class=SLOW; a strict-hot gate rejects it before Python
runs. check(query) returns a tri-state verdict dict; exceptions, budget
overruns and malformed results fail closed (UNDECIDABLE, never LEGAL).

Environment knobs (test/demo only):
  LVMPS_M7_PY_CHECK_MODE  legal (default) | problem | undecidable | raise |
                          invalid | budget_steps | budget_depth | slow |
                          malformed | bad_verdict | status_undecidable
  LVMPS_M7_PY_CHECK_SLEEP seconds to sleep in check
  LVMPS_M7_TRACE_FILE     append trace lines
"""
import os
import time

PLUGIN_ID = "example.py.checker"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "checker"

CHECKER = {
    "checker_id": "example.py.checker",
    "version": 1,
    "type_id": 0x3001,
    "type_version": 1,
    "content_hash": 0x51A7E5C0DE123401,
    "budget": {"steps": 300, "bytes": 1024, "depth": 8},
    "dependencies": [],
    "path_class": "slow",
}

def _knob(name, default=None):
    """Read a demo/test knob from the C-synced knob file (or os.environ).

    Tests set LVMPS_M7_KNOB_FILE before CPython starts, then rewrite the file
    between calls; os.environ is a startup snapshot and does not observe later
    C setenv() changes, so file-based knobs keep runtime injection honest.
    """
    path = os.environ.get("LVMPS_M7_KNOB_FILE")
    if path:
        try:
            with open(path, "r", encoding="ascii") as fh:
                prefix = name + "="
                for line in fh:
                    line = line.strip()
                    if line.startswith(prefix):
                        return line[len(prefix):]
        except OSError:
            pass
    return os.environ.get(name, default)


def _trace(name):
    path = os.environ.get("LVMPS_M7_TRACE_FILE")
    if path:
        with open(path, "a", encoding="ascii") as fh:
            fh.write(name + "\n")


class Plugin:
    def init(self, env):
        _trace("checker.init")

    def fini(self):
        _trace("checker.fini")

    def check(self, query):
        _trace("check")
        sleep_s = _knob("LVMPS_M7_PY_CHECK_SLEEP")
        if sleep_s:
            time.sleep(float(sleep_s))
        mode = _knob("LVMPS_M7_PY_CHECK_MODE", "legal")
        if mode == "legal":
            return {"verdict": "legal", "status": 0, "reason": 0,
                    "evidence": b"checker-ok"}
        if mode == "problem":
            return {"verdict": "problem", "status": 0, "reason": 1,
                    "evidence": b"checker-problem"}
        if mode == "undecidable":
            return {"verdict": "undecidable", "status": 0, "reason": 3}
        if mode == "raise":
            raise RuntimeError("checker failure injected")
        if mode == "slow":
            time.sleep(5.0)
            return {"verdict": "legal", "status": 0, "reason": 0}
        if mode == "malformed":
            return 42
        if mode == "bad_verdict":
            return {"verdict": "maybe", "status": 0, "reason": 0}
        if mode == "status_undecidable":
            return {"verdict": "legal", "status": 21, "reason": 3}
        if mode == "budget_steps":
            n = 0
            while True:
                n += 1
            return n
        if mode == "budget_depth":
            def rec(n):
                return rec(n + 1)
            return rec(0)
        return {"verdict": "legal", "status": 0, "reason": 0}

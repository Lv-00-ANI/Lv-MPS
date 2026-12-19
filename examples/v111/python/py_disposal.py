"""lv-MPS v1.11 M7 example: slow-path Python disposition (disposal) plugin.

Disposal plugins run only after a blocked operation. dispose(request) returns
an outcome (handled/deferred/failed); there is no allow/exempt/delete outcome,
and failures map to FAILED so the caller falls back to the kernel default.

Environment knobs (test/demo only):
  LVMPS_M7_PY_DISP_MODE  handled (default) | deferred | failed | raise |
                         invalid | nonok | legal
  LVMPS_M7_PY_DISP_SLEEP seconds to sleep in dispose
  LVMPS_M7_TRACE_FILE    append trace lines
"""
import os
import time

PLUGIN_ID = "example.py.disposal"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "disposal"

DISPOSAL = {"categories": 3, "max_retries": 2, "version": 1,
            "path_class": "slow"}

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
        _trace("disposal.init")

    def fini(self):
        _trace("disposal.fini")

    def dispose(self, request):
        _trace("dispose")
        sleep_s = _knob("LVMPS_M7_PY_DISP_SLEEP")
        if sleep_s:
            time.sleep(float(sleep_s))
        mode = _knob("LVMPS_M7_PY_DISP_MODE", "handled")
        if mode == "handled":
            return {"outcome": "handled", "status": 0, "verdict": 2,
                    "evidence": b"disposal-handled"}
        if mode == "deferred":
            return {"outcome": "deferred", "status": 0, "verdict": 2}
        if mode == "failed":
            return {"outcome": "failed", "status": 0}
        if mode == "raise":
            raise RuntimeError("disposal failure injected")
        if mode == "invalid":
            return 42
        if mode == "nonok":
            return {"outcome": "handled", "status": 21, "reason": 3}
        if mode == "legal":
            return {"outcome": "handled", "status": 0, "verdict": 0,
                    "evidence": b"informational-only"}
        return {"outcome": "failed", "status": 255, "reason": 24}

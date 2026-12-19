"""lv-MPS v1.11 M7 example: slow-path Python authorization plugin.

decide(query) returns an explicit verdict/action pair. Only OK + LEGAL + ALLOW
allows; failures never carry ALLOW. Optional observe(event) is exercised too.

Environment knobs (test/demo only):
  LVMPS_M7_PY_AUTH_MODE  allow (default) | deny | undecided | raise | invalid |
                         allow_nonok | problem_allow | legal_deny | wait |
                         rebind | policy
  LVMPS_M7_PY_AUTH_SLEEP seconds to sleep in decide
  LVMPS_M7_TRACE_FILE    append trace lines
"""
import os
import time

PLUGIN_ID = "example.py.auth"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "auth"

AUTH = {"provider_id": "example.py.auth", "version": 1, "path_class": "slow"}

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
        _trace("auth.init")

    def fini(self):
        _trace("auth.fini")

    def decide(self, query):
        _trace("decide")
        sleep_s = _knob("LVMPS_M7_PY_AUTH_SLEEP")
        if sleep_s:
            time.sleep(float(sleep_s))
        mode = _knob("LVMPS_M7_PY_AUTH_MODE", "allow")
        pv = query["policy_version"]
        if mode == "allow":
            return {"verdict": "legal", "action": "allow", "status": 0,
                    "policy_version": pv, "evidence": b"auth-allow"}
        if mode == "deny":
            return {"verdict": "problem", "action": "deny", "status": 0,
                    "reason": 10, "policy_version": pv}
        if mode == "undecided":
            return {"verdict": "undecidable", "action": "undecided",
                    "status": 0, "reason": 3, "policy_version": pv}
        if mode == "raise":
            raise RuntimeError("auth failure injected")
        if mode == "invalid":
            return "not-a-dict"
        if mode == "allow_nonok":
            return {"verdict": "legal", "action": "allow", "status": 11,
                    "reason": 26, "policy_version": pv}
        if mode == "problem_allow":
            return {"verdict": "problem", "action": "allow", "status": 0,
                    "policy_version": pv}
        if mode == "legal_deny":
            return {"verdict": "legal", "action": "deny", "status": 0,
                    "policy_version": pv}
        if mode == "wait":
            return {"verdict": "undecidable", "action": "wait", "status": 0,
                    "reason": 23, "policy_version": pv}
        if mode == "rebind":
            return {"verdict": "undecidable", "action": "rebind", "status": 0,
                    "reason": 18, "policy_version": pv}
        if mode == "policy":
            return {"verdict": "legal", "action": "allow", "status": 0,
                    "policy_version": pv + 1}
        return {"verdict": "undecidable", "action": "undecided", "status": 0,
                "reason": 3, "policy_version": pv}

    def observe(self, event):
        _trace("observe")
        return None

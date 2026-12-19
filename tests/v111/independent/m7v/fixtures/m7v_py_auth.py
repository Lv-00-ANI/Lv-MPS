# M7V independent verification slow auth plugin fixture.
# Only OK + LEGAL + ALLOW may allow; tests feed contradictory combinations.
import os
import sys
import time

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
import m7v_py_common as C

PLUGIN_ID = "m7v.py.auth"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "auth"
AUTH = {
    "provider_id": "m7v.py.auth.v1",
    "version": 1,
    "path_class": "slow",
}


class Plugin:
    def init(self, env):
        C.trace("auth_init")
        if not isinstance(env, dict) or env.get("role") != "auth":
            raise RuntimeError("m7v-bad-env")

    def fini(self):
        C.trace("auth_fini")

    def observe(self, event):
        C.trace("auth_observe")
        return None

    def decide(self, query):
        k = C.knobs()
        C.trace("auth_decide")
        if not isinstance(query, dict) or "subject" not in query or "budget" not in query:
            raise RuntimeError("m7v-bad-query")
        pv = query.get("policy_version", 0)
        mode = k.get("auth_mode", "allow")
        base = {"status": 0, "reason": 0, "policy_version": pv}
        if mode == "allow":
            return dict(base, verdict="legal", action="allow", evidence=b"m7v-allow")
        if mode == "deny":
            return dict(base, verdict="problem", action="deny", reason=10)
        if mode == "undecided":
            return dict(base, verdict="undecidable", action="undecided", reason=3)
        if mode == "wait":
            return dict(base, verdict="undecidable", action="wait", reason=3)
        if mode == "rebind":
            return dict(base, verdict="legal", action="rebind", reason=0)
        if mode == "raise":
            C.trace("auth_raise")
            raise RuntimeError("m7v-auth-boom")
        if mode == "nonok_allow":
            return {"verdict": "legal", "action": "allow", "status": 21,
                    "reason": 0, "policy_version": pv}
        if mode == "problem_allow":
            return dict(base, verdict="problem", action="allow", reason=10)
        if mode == "legal_deny":
            return dict(base, verdict="legal", action="deny", reason=10)
        if mode == "undecided_allow":
            return dict(base, verdict="undecidable", action="allow", reason=3)
        if mode == "bad_verdict":
            return dict(base, verdict="trust-me", action="allow")
        if mode == "bad_action":
            return dict(base, verdict="legal", action="always")
        if mode == "sleep":
            time.sleep(float(k.get("auth_sleep_ms", "300")) / 1000.0)
            return dict(base, verdict="legal", action="allow")
        raise RuntimeError("m7v-unknown-auth-mode")

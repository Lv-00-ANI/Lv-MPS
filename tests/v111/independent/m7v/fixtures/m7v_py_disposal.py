# M7V independent verification slow disposal plugin fixture.
# Post-block only: no allow/exempt/delete outcome exists; failures map FAILED.
import os
import sys
import time

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
import m7v_py_common as C

PLUGIN_ID = "m7v.py.disposal"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "disposal"
DISPOSAL = {
    "categories": 7,
    "max_retries": 4,
    "version": 1,
    "path_class": "slow",
}


class Plugin:
    def init(self, env):
        C.trace("disp_init")
        if not isinstance(env, dict) or env.get("role") != "disposal":
            raise RuntimeError("m7v-bad-env")

    def fini(self):
        C.trace("disp_fini")

    def dispose(self, request):
        k = C.knobs()
        C.trace("disp_dispose")
        if not isinstance(request, dict) or "fault_ref" not in request:
            raise RuntimeError("m7v-bad-request")
        mode = k.get("disp_mode", "handled")
        if mode == "handled":
            return {"outcome": "handled", "verdict": 2, "status": 0, "reason": 0,
                    "evidence": b"m7v-handled"}
        if mode == "deferred":
            return {"outcome": "deferred", "verdict": 2, "status": 0, "reason": 0}
        if mode == "failed":
            return {"outcome": "failed", "verdict": 2, "status": 0, "reason": 0}
        if mode == "raise":
            C.trace("disp_raise")
            raise RuntimeError("m7v-disp-boom")
        if mode == "nonok":
            return {"outcome": "handled", "status": 21, "reason": 0}
        if mode == "allow":
            return {"outcome": "allow", "status": 0, "reason": 0}
        if mode == "exempt":
            return {"outcome": "exempt", "status": 0, "reason": 0}
        if mode == "delete":
            return {"outcome": "delete", "status": 0, "reason": 0}
        if mode == "numeric4":
            return {"outcome": 4, "status": 0, "reason": 0}
        if mode == "legal_handled":
            return {"outcome": "handled", "verdict": "legal", "status": 0,
                    "reason": 0}
        if mode == "sleep":
            time.sleep(float(k.get("disp_sleep_ms", "300")) / 1000.0)
            return {"outcome": "handled", "status": 0, "reason": 0}
        raise RuntimeError("m7v-unknown-disp-mode")

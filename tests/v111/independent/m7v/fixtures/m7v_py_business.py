# M7V independent verification business plugin fixture (8-byte LE state).
# Test-only knobs drive init/fini/call/handover failures; no authority here.
import os
import sys
import time

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
import m7v_py_common as C

PLUGIN_ID = "m7v.py.business"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "business"

_LAST_HANDLE = [None]


def _u64(v):
    return int(v) & 0xFFFFFFFFFFFFFFFF


class Plugin:
    def __init__(self):
        self.counter = 0
        self.inited = False

    def init(self, env):
        C.trace("biz_init")
        k = C.knobs()
        if (not isinstance(env, dict)
                or env.get("api_version") != 1
                or env.get("plugin_id") != PLUGIN_ID
                or env.get("plugin_version") != PLUGIN_VERSION
                or env.get("role") != "business"):
            raise RuntimeError("m7v-bad-env")
        cell = env.get("cell") or {}
        if not cell.get("realm") or not cell.get("instance") or not cell.get("generation"):
            raise RuntimeError("m7v-bad-cell")
        if k.get("biz_init_fail") == "raise":
            C.trace("biz_init_raise")
            raise RuntimeError("m7v-init-fail")
        self.inited = True

    def fini(self):
        C.trace("biz_fini")
        if C.knob("biz_fini_fail") == "raise":
            C.trace("biz_fini_raise")
            raise RuntimeError("m7v-fini-fail")

    def call(self, request):
        k = C.knobs()
        C.trace("biz_call")
        C.trace("biz_call_start")
        mode = k.get("biz_call_mode", "ok")
        delay = k.get("biz_call_sleep_ms")
        if delay:
            time.sleep(float(delay) / 1000.0)
            C.trace("biz_call_slept")
        if mode == "crash":
            C.trace("biz_call_crash")
            os._exit(int(k.get("biz_call_exit", "9")))
        if mode == "raise":
            C.trace("biz_call_raise")
            raise RuntimeError("m7v-business-boom")
        if mode == "sleep":
            return {"outcome": "performed", "status": 0, "reason": 0,
                    "output": self.counter}
        if mode == "no_dict":
            return [1, 2, 3]
        if mode == "no_outcome":
            return {"status": 0, "reason": 0}
        if mode == "bad_outcome":
            return {"outcome": "weird", "status": 0}
        if mode == "bad_status":
            return {"outcome": "performed", "status": 999}
        if mode == "nonok":
            return {"outcome": "performed", "status": 21, "reason": 3,
                    "output": self.counter}
        if mode == "numeric":
            return {"outcome": 2, "status": 0, "reason": 0,
                    "output": self.counter}
        if mode == "bad_output":
            return {"outcome": "performed", "status": 0, "output": object()}
        arg = request.get("args") if isinstance(request, dict) else None
        if isinstance(arg, (int,)) and not isinstance(arg, bool):
            self.counter = _u64(self.counter + arg)
        if mode == "echo_handle":
            h = request.get("args")
            _LAST_HANDLE[0] = h
            return {"outcome": "performed", "status": 0, "reason": 0,
                    "output": h}
        if mode == "return_stashed":
            return {"outcome": "performed", "status": 0, "reason": 0,
                    "output": _LAST_HANDLE[0]}
        if mode == "no_output":
            return {"outcome": "performed", "status": 0, "reason": 0}
        return {"outcome": "performed", "status": 0, "reason": 0,
                "output": self.counter, "evidence": b"m7v-evidence"}

    def export_state(self):
        C.trace("biz_export")
        mode = C.knob("biz_export_mode", "ok")
        if mode == "raise":
            raise RuntimeError("m7v-export-fail")
        if mode == "handle":
            return _LAST_HANDLE[0]
        return _u64(self.counter).to_bytes(8, "little")

    def import_state(self, value):
        C.trace("biz_import")
        mode = C.knob("biz_import_mode", "ok")
        if mode == "raise":
            raise RuntimeError("m7v-import-fail")
        if mode == "false":
            return False
        if not isinstance(value, (bytes, bytearray)) or len(value) != 8:
            return False
        self.counter = int.from_bytes(bytes(value), "little")
        return True

    def prepare(self):
        C.trace("biz_prepare")
        if C.knob("biz_prepare_fail") == "raise":
            raise RuntimeError("m7v-prepare-fail")

    def drain(self):
        C.trace("biz_drain")
        if C.knob("biz_drain_fail") == "raise":
            raise RuntimeError("m7v-drain-fail")

    def commit(self):
        C.trace("biz_commit")
        if C.knob("biz_commit_fail") == "raise":
            raise RuntimeError("m7v-commit-fail")

    def abort(self):
        C.trace("biz_abort")
        if C.knob("biz_abort_fail") == "raise":
            raise RuntimeError("m7v-abort-fail")

    def retire(self):
        C.trace("biz_retire")
        if C.knob("biz_retire_fail") == "raise":
            raise RuntimeError("m7v-retire-fail")

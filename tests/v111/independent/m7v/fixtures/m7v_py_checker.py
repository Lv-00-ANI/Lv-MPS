# M7V independent verification slow checker plugin fixture.
# Type-layer tri-state only; failures must never become LEGAL.
import os
import sys
import time

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
import m7v_py_common as C

PLUGIN_ID = "m7v.py.checker"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "checker"
CHECKER = {
    "checker_id": "m7v.py.checker.v1",
    "version": 1,
    "type_id": 0x7101,
    "type_version": 1,
    "content_hash": 0x1234567890ABCDEF,
    "budget": {"steps": 20000, "bytes": 1024, "depth": 16},
    "dependencies": [{"checker_id": "kplug.base_checkers", "min_version": 1}],
    "path_class": "slow",
}


class Plugin:
    def init(self, env):
        C.trace("chk_init")
        if not isinstance(env, dict) or env.get("role") != "checker":
            raise RuntimeError("m7v-bad-env")

    def fini(self):
        C.trace("chk_fini")

    def check(self, query):
        k = C.knobs()
        C.trace("chk_check")
        if not isinstance(query, dict):
            raise RuntimeError("m7v-bad-query")
        if query.get("type_id") != 0x7101 or query.get("type_version") != 1:
            raise RuntimeError("m7v-query-type-mismatch")
        if query.get("content_hash") != 0x1234567890ABCDEF:
            raise RuntimeError("m7v-query-hash-mismatch")
        budget = query.get("budget")
        if not isinstance(budget, dict) or "steps" not in budget or "depth" not in budget:
            raise RuntimeError("m7v-query-budget-missing")
        mode = k.get("chk_mode", "legal")
        if mode == "legal":
            return {"verdict": "legal", "status": 0, "reason": 0,
                    "evidence": b"m7v-legal"}
        if mode == "problem":
            return {"verdict": "problem", "status": 0, "reason": 1,
                    "evidence": b"m7v-problem"}
        if mode == "undecidable":
            return {"verdict": "undecidable", "status": 0, "reason": 3}
        if mode == "raise":
            C.trace("chk_raise")
            raise RuntimeError("m7v-check-boom")
        if mode == "status_nonok":
            return {"verdict": "legal", "status": 21, "reason": 0}
        if mode == "bad_verdict":
            return {"verdict": "allow", "status": 0, "reason": 0}
        if mode == "budget_steps":
            # Swallow the injected BudgetExceeded; the bridge must still fail.
            try:
                acc = 0
                for i in range(100000):
                    acc += i
            except BaseException:
                C.trace("chk_swallowed")
            return {"verdict": "legal", "status": 0, "reason": 0}
        if mode == "budget_depth":
            def rec(n):
                if n <= 0:
                    return 0
                return 1 + rec(n - 1)
            try:
                rec(500)
            except BaseException:
                C.trace("chk_swallowed")
            return {"verdict": "legal", "status": 0, "reason": 0}
        if mode == "sleep":
            time.sleep(float(k.get("chk_sleep_ms", "300")) / 1000.0)
            return {"verdict": "legal", "status": 0, "reason": 0}
        raise RuntimeError("m7v-unknown-check-mode")

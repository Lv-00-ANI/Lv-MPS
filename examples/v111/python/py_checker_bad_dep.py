"""lv-MPS v1.11 M7 example: malformed checker dependency (must be rejected).

CHECKER.dependencies[0].min_version is 0; the bridge validates dependency
metadata before instantiating/initializing the plugin and rejects the load with
E_TYPE_MISMATCH / TYPE_MISMATCH, leaving no active plugin or side effect.
"""
PLUGIN_ID = "example.py.checker.baddep"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "checker"

CHECKER = {
    "checker_id": "example.py.checker.baddep",
    "version": 1,
    "type_id": 0x3001,
    "type_version": 1,
    "content_hash": 0x51A7E5C0DE123404,
    "budget": {"steps": 300, "bytes": 1024, "depth": 8},
    "dependencies": [{"checker_id": "kplug.base_checkers", "min_version": 0}],
    "path_class": "slow",
}


class Plugin:
    def init(self, env):
        raise RuntimeError("must never run")

    def fini(self):
        raise RuntimeError("must never run")

    def check(self, query):
        return {"verdict": "legal", "status": 0, "reason": 0}

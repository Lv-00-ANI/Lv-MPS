# Negative fixture: a Python checker claiming path_class="fast" must be
# rejected at load (interpreter-backed hooks are always slow path).
PLUGIN_ID = "m7v.py.checker.fast"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "checker"
CHECKER = {
    "checker_id": "m7v.py.checker.fast.v1",
    "version": 1,
    "type_id": 0x7101,
    "type_version": 1,
    "content_hash": 0x1234567890ABCDE0,
    "budget": {"steps": 64, "bytes": 256, "depth": 4},
    "path_class": "fast",
}


class Plugin:
    def init(self, env):
        return None

    def fini(self):
        return None

    def check(self, query):
        return {"verdict": "legal", "status": 0}

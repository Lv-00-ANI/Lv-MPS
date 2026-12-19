"""lv-MPS v1.11 M7 negative example: a Python checker claiming fast path.

The bridge rejects it at load time: Python is interpreter-backed and always
slow-path; path_class="fast" in CHECKER metadata is not accepted.
"""
PLUGIN_ID = "example.py.checker.fast"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "checker"

CHECKER = {
    "checker_id": "example.py.checker.fast",
    "version": 1,
    "type_id": 0x3001,
    "type_version": 1,
    "content_hash": 0x51A7E5C0DE123402,
    "budget": {"steps": 300, "bytes": 1024, "depth": 8},
    "path_class": "fast",
}


class Plugin:
    def init(self, env):
        pass

    def fini(self):
        pass

    def check(self, query):
        return {"verdict": "legal", "status": 0, "reason": 0}

"""lv-MPS v1.11 M7 example: slow-path Python checker declaring dependencies.

The bridge must preserve declared checker dependencies in lv_checker_ops
(dependency_count/dependencies) so the type system can perform dependency
closure/root checks; D-M7-02 regression fixture.
"""
import os

PLUGIN_ID = "example.py.checker.deps"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "checker"

CHECKER = {
    "checker_id": "example.py.checker.deps",
    "version": 1,
    "type_id": 0x3001,
    "type_version": 1,
    "content_hash": 0x51A7E5C0DE123403,
    "budget": {"steps": 300, "bytes": 1024, "depth": 8},
    "dependencies": [
        {"checker_id": "kplug.base_checkers", "min_version": 1},
        {"checker_id": "example.user.checker.extra", "min_version": 2},
    ],
    "path_class": "slow",
}


class Plugin:
    def init(self, env):
        pass

    def fini(self):
        pass

    def check(self, query):
        return {"verdict": "legal", "status": 0, "reason": 0}

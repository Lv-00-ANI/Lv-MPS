# Negative fixture: auth claiming path_class="fast" (must be rejected).
PLUGIN_ID = "m7v.py.auth.fast"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "auth"
AUTH = {"provider_id": "m7v.py.auth.fast.v1", "version": 1, "path_class": "fast"}


class Plugin:
    def init(self, env):
        return None

    def fini(self):
        return None

    def decide(self, query):
        return {"verdict": "legal", "action": "allow", "status": 0}

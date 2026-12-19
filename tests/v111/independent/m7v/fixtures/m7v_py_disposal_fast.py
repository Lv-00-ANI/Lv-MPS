# Negative fixture: disposal claiming path_class="fast" (must be rejected).
PLUGIN_ID = "m7v.py.disposal.fast"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "disposal"
DISPOSAL = {"categories": 7, "max_retries": 4, "version": 1, "path_class": "fast"}


class Plugin:
    def init(self, env):
        return None

    def fini(self):
        return None

    def dispose(self, request):
        return {"outcome": "handled", "status": 0, "reason": 0}

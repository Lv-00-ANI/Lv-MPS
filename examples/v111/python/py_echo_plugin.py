"""lv-MPS v1.11 M7 example: echo business plugin (value/handle round-trip).

Returns request["args"] as the output value with outcome "performed". Used to
verify handle identity/accounting through the user plugin call adapter.
"""
PLUGIN_ID = "example.py.echo"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "business"


class Plugin:
    def init(self, env):
        self.env = dict(env)

    def fini(self):
        pass

    def call(self, request):
        return {
            "outcome": "performed",
            "status": 0,
            "reason": 0,
            "output": request.get("args"),
        }

"""lv-MPS v1.11 M7 example: Python business plugin with handover state.

Protocol (see bridge_service.h): PLUGIN_ID/PLUGIN_VERSION/PLUGIN_ROLE and a
Plugin class with init(env)/fini(). The governed call receives a request dict
and returns an explicit outcome dict. The business payload is a signed 64-bit
counter delta in request["args"]; the output is the new counter (encoded INT).

State is serialized as 8 little-endian bytes (a versioned representation, not
a Python object address). Optional prepare/drain/commit/abort/retire methods
are used by the bridge-level handover helper.

Environment knobs are demonstration/test hooks only (never authority):
  LVMPS_M7_TRACE_FILE        append lifecycle/call trace lines
  LVMPS_M7_PY_INIT_FAIL      init raises
  LVMPS_M7_PY_FINI_FAIL      fini raises
  LVMPS_M7_PY_CALL_RAISE     call raises ValueError
  LVMPS_M7_PY_CALL_SLEEP     seconds to sleep inside call
  LVMPS_M7_PY_CALL_OUTCOME   override outcome string
  LVMPS_M7_PY_CALL_STATUS    override integer status
  LVMPS_M7_PY_CALL_NO_DICT   return a non-dict result (invalid)
  LVMPS_M7_PY_CALL_NO_OUTCOME return a dict without outcome (invalid)
  LVMPS_M7_PY_CALL_BAD_OUTCOME return an unknown outcome string
  LVMPS_M7_PY_IMPORT_FAIL    import_state raises
  LVMPS_M7_PY_COMMIT_FAIL    commit raises
  LVMPS_M7_PY_ABORT_FAIL     abort raises
  LVMPS_M7_PY_RETIRE_FAIL    retire raises
"""
import os
import struct
import time

PLUGIN_ID = "example.py.business"
PLUGIN_VERSION = 1
PLUGIN_ROLE = "business"

def _knob(name, default=None):
    """Read a demo/test knob from the C-synced knob file (or os.environ).

    Tests set LVMPS_M7_KNOB_FILE before CPython starts, then rewrite the file
    between calls; os.environ is a startup snapshot and does not observe later
    C setenv() changes, so file-based knobs keep runtime injection honest.
    """
    path = os.environ.get("LVMPS_M7_KNOB_FILE")
    if path:
        try:
            with open(path, "r", encoding="ascii") as fh:
                prefix = name + "="
                for line in fh:
                    line = line.strip()
                    if line.startswith(prefix):
                        return line[len(prefix):]
        except OSError:
            pass
    return os.environ.get(name, default)


def _trace(name):
    path = os.environ.get("LVMPS_M7_TRACE_FILE")
    if path:
        with open(path, "a", encoding="ascii") as fh:
            fh.write(name + "\n")


class Plugin:
    def __init__(self):
        self.env = None
        self.counter = 0
        self.raw = None
        self.committed = False

    def init(self, env):
        _trace("init")
        self.env = dict(env)
        if _knob("LVMPS_M7_PY_INIT_FAIL"):
            raise RuntimeError("init failure injected")
        self.counter = 0

    def fini(self):
        _trace("fini")
        if _knob("LVMPS_M7_PY_FINI_FAIL"):
            raise RuntimeError("fini failure injected")

    def call(self, request):
        _trace("call")
        sleep_s = _knob("LVMPS_M7_PY_CALL_SLEEP")
        if sleep_s:
            time.sleep(float(sleep_s))
        if _knob("LVMPS_M7_PY_CALL_RAISE"):
            raise ValueError("call failure injected")
        if _knob("LVMPS_M7_PY_CALL_NO_DICT"):
            return 42
        if _knob("LVMPS_M7_PY_CALL_NO_OUTCOME"):
            return {"status": 0}
        if _knob("LVMPS_M7_PY_CALL_BAD_OUTCOME"):
            return {"outcome": "bogus", "status": 0}
        args = request.get("args")
        if not isinstance(args, int) or isinstance(args, bool):
            return {
                "outcome": "not_performed",
                "status": 255,
                "reason": 24,
            }
        self.counter = (self.counter + args) & 0xFFFFFFFFFFFFFFFF
        outcome = _knob("LVMPS_M7_PY_CALL_OUTCOME", "performed")
        status = int(_knob("LVMPS_M7_PY_CALL_STATUS", "0"))
        return {
            "outcome": outcome,
            "status": status,
            "reason": 0,
            "output": self.counter,
            "evidence": b"py-business:" + str(self.counter).encode("ascii"),
        }

    def export_state(self):
        _trace("export_state")
        return struct.pack("<Q", self.counter)

    def import_state(self, state):
        _trace("import_state")
        if _knob("LVMPS_M7_PY_IMPORT_FAIL"):
            raise RuntimeError("import_state failure injected")
        if not isinstance(state, bytes) or len(state) != 8:
            return False
        self.raw = state
        self.counter = struct.unpack("<Q", state)[0]
        return True

    def prepare(self):
        _trace("prepare")

    def drain(self):
        _trace("drain")

    def commit(self):
        _trace("commit")
        if _knob("LVMPS_M7_PY_COMMIT_FAIL"):
            raise RuntimeError("commit failure injected")
        self.committed = True

    def abort(self):
        _trace("abort")
        if _knob("LVMPS_M7_PY_ABORT_FAIL"):
            raise RuntimeError("abort failure injected")

    def retire(self):
        _trace("retire")
        if _knob("LVMPS_M7_PY_RETIRE_FAIL"):
            raise RuntimeError("retire failure injected")

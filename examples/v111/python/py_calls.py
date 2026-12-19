"""lv-MPS v1.11 M7 example: raw bridge entry call functions.

Loaded by the Python bridge through the "call:<module-or-file>:<dotted>"
entry convention. Functions take zero or one argument (the decoded bridge
value) and return one bridge value. They are used by M7 tests and examples to
exercise value/string/bytes/container/handle conversion, GIL observation,
exceptions, trace budgets and reference counting. No kernel pointer is ever
visible here: handles are value-only lv_mps.Handle objects.
"""
import gc
import os
import sys
import time

SENTINEL = object()
_STASH = []


def echo(value):
    return value


def zero_args():
    return None


def types(value):
    return {
        "type": type(value).__name__,
        "value": value,
        "is_none": value is None,
        "is_bool": isinstance(value, bool),
        "is_handle": type(value).__name__ == "Handle",
    }


def make_containers():
    return {
        "list": [1, True, None, "text", b"bytes", -7],
        "nested": {"a": {"b": [1, 2, 3]}, "z": "last"},
        "unicode": "h\u00e9llo \u4e16\u754c",
        "empty": [],
    }


def handle_fields(handle):
    # 64-bit identity fields are returned as hex strings: the bridge INT kind
    # is signed 64-bit, while handle identity fields are unsigned 64-bit and
    # are carried in full in the HANDLE wire form. Returning hex avoids any
    # signed/unsigned truncation and is easy to verify from C.
    return {
        "type": type(handle).__name__,
        "issuance_domain": "0x%x" % handle.issuance_domain,
        "boot_generation": "0x%x" % handle.boot_generation,
        "pool_epoch": "0x%x" % handle.pool_epoch,
        "resource_id": "0x%x" % handle.resource_id,
        "generation": "0x%x" % handle.generation,
        "type_tag": "0x%x" % handle.type,
        "mode": "0x%x" % handle.mode,
        "flags": "0x%x" % handle.flags,
    }


def handle_try_mutate(handle):
    """Handles are read-only value objects; mutation must raise AttributeError."""
    try:
        handle.resource_id = 1
    except AttributeError as exc:
        return "readonly:" + type(exc).__name__
    return "mutated"


def handle_list(handles):
    return handles


def handle_identity(handle):
    return handle


def handle_dup(handle):
    return [handle, handle]


def raise_value_error(value=None):
    raise ValueError("boom: %r" % (value,))


def raise_keyboard_interrupt(value=None):
    raise KeyboardInterrupt("interrupt")


def raise_system_exit(value=None):
    raise SystemExit(3)


def unsupported_object(value=None):
    return object()


def huge_int(value=None):
    return 2 ** 80


def bad_map_key(value=None):
    return {1: "x"}


def swallow_budget(seconds):
    """Attempt to swallow the trace budget exception and still return."""
    start = time.monotonic()
    n = 0
    try:
        while time.monotonic() - start < float(seconds):
            n += 1
    except BaseException:
        pass
    return n


def hold_handle(handle):
    """Hold a borrowed handle across a short sleep (detach/account probes)."""
    time.sleep(float(os.environ.get("LVMPS_M7_HOLD_SECONDS", "0.3")))
    return handle


def stash_handle(handle):
    _STASH.append(handle)
    return handle


def return_stashed(value=None):
    return _STASH[0]


def fabricate_like(value=None):
    """Try to construct a Handle from Python (must fail with TypeError)."""
    import lv_mps
    return lv_mps.Handle()


def busy_loop(value=None):
    while True:
        pass


def sleep_seconds(seconds):
    time.sleep(float(seconds))
    return "slept"


def gil_report(value=None):
    import lv_mps

    return {
        "gil_held": lv_mps.gil_held(),
        "owned": lv_mps.interpreter_owned(),
        "sessions": lv_mps.sessions(),
        "python": sys.version.split()[0],
    }


def sleep_then_gil(seconds):
    import lv_mps

    time.sleep(float(seconds))
    return lv_mps.gil_held()


def refcount_probe(value=None):
    return sys.getrefcount(SENTINEL)


def collect_gc(value=None):
    return gc.collect()


def handle_ctor_args(value=None):
    """Try to construct a Handle with arguments (must also fail)."""
    import lv_mps
    return lv_mps.Handle(1, 2, 3)


def exit_process(value=None):
    os._exit(7)

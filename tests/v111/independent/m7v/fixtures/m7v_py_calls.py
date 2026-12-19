# M7V independent verification raw-invoke fixture (call:<file>:<fn>).
# Exercises bridge values, GIL, exceptions, refcounts, handle stashing and
# crash isolation. Test-only; no authority is derived from this module.
import gc
import os
import sys
import time

_HERE = os.path.dirname(os.path.abspath(__file__))
if _HERE not in sys.path:
    sys.path.insert(0, _HERE)
import m7v_py_common as C

_SENTINEL = object()
_STASH = [None]


def echo(v):
    C.trace("py_call")
    return v


def echo_int(x):
    C.trace("py_call")
    return x


def echo_gil(x):
    import lv_mps

    C.trace("py_call")
    if not lv_mps.gil_held():
        raise RuntimeError("m7v-gil-not-held")
    return x


def sleep_echo(ms):
    C.trace("sleep_enter")
    time.sleep(float(ms) / 1000.0)
    C.trace("sleep_exit")
    return 1


def raise_value():
    C.trace("py_call")
    raise ValueError("m7v-boom")


def raise_keyboard():
    C.trace("py_call")
    raise KeyboardInterrupt("m7v-kb")


def raise_system():
    C.trace("py_call")
    raise SystemExit(3)


def bool_echo(b):
    C.trace("py_call")
    return b


def ref_sentinel():
    C.trace("py_call")
    return sys.getrefcount(_SENTINEL)


def gc_objects():
    gc.collect()
    return len(gc.get_objects())


def leak_noise(n):
    # Create and drop containers/strings; result is a plain int.
    C.trace("py_call")
    acc = 0
    for i in range(int(n)):
        lst = [i, str(i), {"k": i}, (i, i + 1)]
        acc += len(lst)
    return acc


def malformed_result():
    C.trace("py_call")
    return object()


def stash_handle(h):
    C.trace("py_call")
    _STASH[0] = h
    return h


def stash_return(v):
    C.trace("py_call")
    return _STASH[0]


def duplicate_handle(h):
    C.trace("py_call")
    return [h, h]


def duplicate_handles(pair):
    C.trace("py_call")
    return [pair[0], pair[0]]


def swap_handles(pair):
    C.trace("py_call")
    return [pair[1], pair[0]]


def alias_handles(pair):
    C.trace("py_call")
    return pair[0]


def handle_probe(h):
    C.trace("py_call")
    import lv_mps

    bits = 0
    try:
        _x = lv_mps.Handle()
        bits |= 128  # constructed from Python: must not happen
    except TypeError:
        bits |= 1
    except Exception:
        bits |= 256
    if type(h).__name__ == "Handle":
        bits |= 2
    try:
        h.issuance_domain = 1
    except (AttributeError, TypeError):
        bits |= 4
    except Exception:
        pass
    if h == h:
        bits |= 8
    if _STASH[0] is not None:
        if _STASH[0] != h:
            bits |= 16
        try:
            if hash(h) != hash(_STASH[0]):
                bits |= 32
        except TypeError:
            pass
    if not hasattr(h, "__dict__"):
        bits |= 64
    _STASH[0] = h
    return bits


def crash_exit(code):
    C.trace("py_crash")
    os._exit(int(code))

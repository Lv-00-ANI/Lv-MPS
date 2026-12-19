# M7V independent verification fixture helper: trace/knob IO.
# Knobs and traces are test injection only; they are not authority or trust.
import os


def trace(tag):
    p = os.environ.get("M7V_TRACE_FILE")
    if not p:
        return
    try:
        with open(p, "a", encoding="utf-8") as f:
            f.write(str(tag) + "\n")
    except OSError:
        pass


def knobs():
    p = os.environ.get("M7V_KNOB_FILE")
    d = {}
    if not p:
        return d
    try:
        with open(p, "r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if "=" in line:
                    k, v = line.split("=", 1)
                    d[k.strip()] = v.strip()
    except OSError:
        pass
    return d


def knob(key, default=None):
    return knobs().get(key, default)

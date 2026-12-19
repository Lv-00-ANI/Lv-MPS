#!/usr/bin/env python3
"""Independent M7 probe runner + source-level invariants.

Builds nothing (build_standalone.sh compiles tests/v111/independent/m7/probes/
m7v_*.c into BUILD/v111/independent). Runs every probe from the repository root
and writes BUILD/independent/result.json. Source checks are independent of the
implementation tests: they verify the single-interpreter and fast-path claims
directly from the source text.
"""
from __future__ import annotations
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[5]
BUILD = Path(sys.argv[1] if len(sys.argv) > 1 else "/var/tmp/lv-mps-m7").resolve()
V = BUILD / "v111"
PROBE_DIR = V / "independent"
OUT_DIR = V / "independent"
RESULT = OUT_DIR / "result.json"


def source_checks() -> list[dict]:
    checks = []
    bridge = ROOT / "src" / "v111" / "kernel" / "bridge"
    src = {p.name: p.read_text(encoding="utf-8") for p in sorted(bridge.glob("*.c"))}
    # strip C comments so documentation mentions do not count as calls
    stripped = {k: re.sub(r"/\*.*?\*/", "", v, flags=re.S) for k, v in src.items()}
    stripped = {k: re.sub(r"//[^\n]*", "", v) for k, v in stripped.items()}
    alltext = "\n".join(stripped.values())
    init_count = len(re.findall(r"Py_Initialize(?:Ex)?\s*\(", alltext))
    fini_count = len(re.findall(r"Py_FinalizeEx\s*\(", alltext))
    checks.append({
        "name": "single_interpreter_init",
        "ok": init_count == 1 and fini_count == 1,
        "detail": f"Py_Initialize* calls={init_count}, Py_FinalizeEx calls={fini_count}",
    })
    api_holders = sorted(n for n, t in stripped.items() if re.search(r"Py_Initialize(?:Ex)?\s*\(", t))
    checks.append({
        "name": "only_bridge_python_initializes",
        "ok": api_holders == ["bridge_python.c"],
        "detail": f"initializer files={api_holders}",
    })
    checks.append({
        "name": "c_core_has_no_cpython",
        "ok": "Python.h" not in stripped.get("bridge_core.c", "Python.h")
        and "Py_" not in stripped.get("bridge_core.c", "Py_"),
        "detail": "bridge_core.c (C identity fast path) contains no CPython API",
    })
    # identify the fast-path function body and check no allocator / CPython use
    core = stripped.get("bridge_core.c", "")
    m = re.search(r"lv_err bridge_c_session_invoke\(.*?\n\}\n", core, re.S)
    body = m.group(0) if m else ""
    forbidden = [w for w in ("malloc(", "calloc(", "realloc(", "free(", "Py_") if w in body]
    checks.append({
        "name": "c_identity_hot_path_allocation_free",
        "ok": bool(body) and not forbidden,
        "detail": f"forbidden tokens in bridge_c_session_invoke: {forbidden}",
    })
    # public headers must remain free of CPython/kernel-pointer exposure
    inc = "\n".join(p.read_text(encoding="utf-8") for p in (ROOT / "include" / "lvmps").rglob("*.h"))
    checks.append({
        "name": "public_headers_no_cpython",
        "ok": "Python.h" not in inc and "PyObject" not in inc,
        "detail": "include/lvmps/** contains no Python.h/PyObject",
    })
    roles = src.get("bridge_python_roles.c", "")
    checks.append({
        "name": "python_roles_force_slow",
        "ok": all(x in roles for x in ("LV_CHECKER_SLOW", "LV_AUTH_SLOW", "LV_DISPOSAL_SLOW")),
        "detail": "checker/auth/disposal adapters force slow path class",
    })
    checks.append({
        "name": "handle_ctor_rejected_statically",
        "ok": "Py_tp_new" in src.get("bridge_python.c", "")
        and "bridge_py_handle_new" in src.get("bridge_python.c", "")
        and "cannot create" in src.get("bridge_python.c", ""),
        "detail": "Handle type has an explicit rejecting tp_new; internal PyObject_New path remains",
    })
    checks.append({
        "name": "checker_dependencies_field_wired",
        "ok": "checker_dep_count" in src.get("bridge_python_plugin.c", "")
        and "p->checker_dep_count" in roles
        and "p->checker_ops.dependency_count = p->checker_dep_count" in roles,
        "detail": "parsed checker dependency count stored separately and written into lv_checker_ops",
    })
    svc = (ROOT / "src" / "v111" / "internal" / "bridge" / "bridge_service.h").read_text(encoding="utf-8")
    checks.append({
        "name": "c_identity_entry_documented",
        "ok": "identity" in svc and '"c"' in svc and "C identity bridge entry" in svc,
        "detail": "bridge_service.h documents the C identity bridge entry names",
    })
    return checks


def main() -> int:
    env = os.environ.copy()
    env["LVMPS_M7_EXAMPLE_DIR"] = str(ROOT / "examples" / "v111" / "python")
    env["LVMPS_V111_BUILD_DIR"] = str(V)
    env["LVMPS_V111_KPLUG_DIR"] = str(V / "kplug")
    env["LVMPS_V111_ROOT"] = str(ROOT)
    probes = sorted(PROBE_DIR.glob("m7v_*"))
    probes = [p for p in probes if p.is_file() and os.access(p, os.X_OK)]
    results = []
    failures = 0
    for probe in probes:
        t0 = time.monotonic()
        try:
            proc = subprocess.run([str(probe)], cwd=str(ROOT), env=env,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=90)
            rc = proc.returncode
            out = proc.stdout.decode("utf-8", "replace")
        except subprocess.TimeoutExpired:
            rc = -999
            out = "TIMEOUT"
        elapsed = int((time.monotonic() - t0) * 1000)
        ok = rc == 0
        if not ok:
            failures += 1
        results.append({"probe": probe.name, "ok": ok, "exit": rc,
                        "elapsed_ms": elapsed, "output": out.strip()[-2000:]})
        print(f"{'PASS' if ok else 'FAIL'} independent/{probe.name} exit={rc} ({elapsed}ms)")
        if not ok:
            print(out.strip()[-2000:])
    src_checks = source_checks()
    for c in src_checks:
        print(f"{'PASS' if c['ok'] else 'FAIL'} static/{c['name']}: {c['detail']}")
        if not c["ok"]:
            failures += 1
    payload = {
        "probe": "M7 independent bridge probes",
        "build": str(BUILD),
        "tree_root": str(ROOT),
        "interpreter": f"CPython {sys.version.split()[0]}",
        "probes": results,
        "source_checks": src_checks,
        "failures": failures,
        "legacy_309_counted": False,
    }
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    RESULT.write_text(json.dumps(payload, indent=2), encoding="utf-8")
    print(f"summary probes={len(results)} static={len(src_checks)} failures={failures}")
    print(f"result: {RESULT}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())

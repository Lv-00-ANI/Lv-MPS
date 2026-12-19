#!/usr/bin/env python3
"""M7V P10: static surface, independence, single-interpreter call sites and
scope honesty (oracle O9; non-behavioural, complements real-ABI probes).

Never reads implementation test expectations, old expected.json, the old 309
suite or m7-bridge self-built independent probes as oracle.
"""
import argparse
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
INDEP = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(INDEP, "..", "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m7v_common as C  # noqa: E402

M7_AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M7")
BRIDGE = os.path.join(ROOT, "src", "v111", "kernel", "bridge")
INTERNAL_BRIDGE = os.path.join(ROOT, "src", "v111", "internal", "bridge")

PROBES = ["M7-P%02d" % i for i in range(1, 12)]
C_PROBES = ["m7v_p01_lifecycle.c", "m7v_p02_borrowed.c", "m7v_p03_gil_refs.c",
            "m7v_p04_value_handle.c", "m7v_p05_writeback_mode.c",
            "m7v_p06_crosslang.c", "m7v_p07_roles.c",
            "m7v_p08_detach_unload.c", "m7v_p09_strict_hot_fork.c"]


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def strip_c_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def extract_function_body(text, signature_regex):
    m = re.search(signature_regex, text)
    if not m:
        return ""
    i = text.find("{", m.end() - 1)
    if i < 0:
        return ""
    depth = 0
    for j in range(i, len(text)):
        if text[j] == "{":
            depth += 1
        elif text[j] == "}":
            depth -= 1
            if depth == 0:
                return text[i:j + 1]
    return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="real-abi")
    args = ap.parse_args()
    cases = []

    def check(name, ok, detail):
        cases.append({"case": name, "status": "pass" if ok else "fail",
                      "expected": 1, "checked": 1, "detail": detail})
        C.emit_case("M7-P10", name, "pass" if ok else "fail", 1, 1, detail)

    # ---- 1. plan / oracle / template / registry presence + provenance ----
    plan_p = os.path.join(M7_AUDIT, "acceptance-plan.md")
    oracle_dir = os.path.join(M7_AUDIT, "oracle")
    tmpl_p = os.path.join(M7_AUDIT, "evidence-template.md")
    oracles = sorted(f for f in os.listdir(oracle_dir)
                     if f.endswith(".md")) if os.path.isdir(oracle_dir) else []
    check("plan+oracles+template present (10 oracles)",
          os.path.isfile(plan_p) and os.path.isfile(tmpl_p) and len(oracles) == 10,
          f"plan={os.path.isfile(plan_p)} template={os.path.isfile(tmpl_p)} oracles={len(oracles)}")
    plan = read(plan_p) if os.path.isfile(plan_p) else ""
    missing_src = []
    for f in oracles:
        t = read(os.path.join(oracle_dir, f))
        if not (("D13" in t) or ("P-013" in t) or ("AGENTS" in t)):
            missing_src.append(f + ":source")
        if not (("T5" in t) or ("AGENTS" in t)):
            missing_src.append(f + ":T5")
    check("oracles cite D13/P-013/T5 or AGENTS (provenance, not implementation expected tables)",
          not missing_src, f"oracles={len(oracles)} missing={missing_src}")

    # ---- 2. scope honesty tokens in plan + evidence template ----
    need = ["M7 切片", "不关闭", "MPS-13", "MPS-17", "MPS-29", "旧 309", "legacy_309_counted"]
    missing = [t for t in need if t not in plan]
    check("plan states M7 slice / no MPS closure / old 309 excluded",
          not missing, f"missing={missing}")

    # ---- 3. registry / files ----
    reg_path = os.path.join(INDEP, "config", "probes.conf")
    rows = []
    if os.path.isfile(reg_path):
        for line in read(reg_path).splitlines():
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            parts = [p.strip() for p in line.split("|")]
            if len(parts) >= 5:
                rows.append(parts)
    ids = [r[0] for r in rows]
    src_ok = all(os.path.isfile(os.path.join(INDEP, r[3])) for r in rows)
    check("probe registry lists M7-P01..P11 and all sources exist",
          ids == PROBES and src_ok, f"ids={ids} sources_ok={src_ok}")

    # ---- 4. probe include surface ----
    probe_dir = os.path.join(INDEP, "probes")
    allowed_prefixes = (
        "lvmps/", "internal/bridge/bridge_service.h", "m7v_", "Python.h",
        "stdio.h", "stdlib.h", "string.h", "stdint.h", "stdbool.h", "stddef.h",
        "unistd.h", "time.h", "pthread.h", "dlfcn.h", "sys/wait.h", "ctype.h",
        "errno.h", "limits.h", "stdarg.h",
    )
    bad_inc = []
    c_files = sorted(f for f in os.listdir(probe_dir) if f.endswith(".c"))
    for f in c_files:
        t = read(os.path.join(probe_dir, f))
        for m in re.finditer(r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', t, re.M):
            inc = m.group(1)
            if not any(inc == p or inc.startswith(p) for p in allowed_prefixes):
                bad_inc.append(f + ":" + inc)
            if inc.startswith("internal/") and inc != "internal/bridge/bridge_service.h":
                bad_inc.append(f + ":" + inc)
            if inc.startswith("src/") or inc.endswith(".c"):
                bad_inc.append(f + ":" + inc)
    check("probe sources include only public headers, bridge_service.h, local headers, standard/CPython headers",
          not bad_inc and len(c_files) == len(C_PROBES) + 2,
          f"c_files={len(c_files)} bad={bad_inc}")

    # ---- 5. no forbidden oracle sources read ----
    forbidden = [
        "tests/v111/" + "unit", "tests/v111/" + "negative",
        "tests/v111/" + "adversarial", "tests/v111/independent/" + "m7/",
        "expected." + "json", "src/v111/internal/" + "bridge_internal",
        "src/v111/internal/" + "bridge_python", "src/v111/internal/" + "bridge_plugin",
    ]
    scan = []
    probe_like = []
    for sub in ("probes", "fixtures"):
        d = os.path.join(INDEP, sub)
        for f in sorted(os.listdir(d)):
            if f.endswith((".c", ".py", ".h")):
                scan.append(os.path.join(d, f))
                probe_like.append(os.path.join(d, f))
    for f in ("run_all.py", "m7v_common.py", "compile_check.sh"):
        p = os.path.join(SCRIPT_DIR, f)
        if os.path.isfile(p):
            scan.append(p)
    hits = []
    readish = ("open(", "read(", "listdir", "glob", "isfile", "walk", "Path(", "load(")
    for p in scan:
        t = read(p)
        is_probe = p in probe_like
        for i, line in enumerate(t.splitlines(), 1):
            for tok in forbidden:
                if tok not in line:
                    continue
                # Runner/documentation may name excluded evidence in prose; only
                # flag it when the same line actually reads/opens such a path.
                if not is_probe and not any(r in line for r in readish):
                    continue
                if is_probe or any(r in line for r in readish):
                    hits.append(os.path.basename(p) + ":" + str(i) + ":" + tok)
    check("probes/fixtures/runner do not read implementation tests, old expected or m7-bridge independent probes",
          not hits, f"scanned={len(scan)} hits={hits}")

    # ---- 6. single interpreter call sites across src/v111 ----
    calls = []
    fini_sites = []
    holders = {}
    src_v111 = os.path.join(ROOT, "src", "v111")
    for base, _dirs, files in os.walk(src_v111):
        for f in files:
            if not f.endswith(".c"):
                continue
            p = os.path.join(base, f)
            t = strip_c_comments(read(p))
            n = len(re.findall(r"\bPy_Initialize(?:Ex)?\s*\(", t))
            m = len(re.findall(r"\bPy_FinalizeEx\s*\(", t))
            if n:
                calls.append((f, n))
            if m:
                fini_sites.append((f, m))
            if n or m:
                holders[f] = n + m
    other_init = [f for f, _ in calls if f != "bridge_python.c"]
    check("single interpreter: Py_Initialize*=1 and Py_FinalizeEx=1, only bridge_python.c",
          calls == [("bridge_python.c", 1)] and fini_sites == [("bridge_python.c", 1)]
          and not other_init,
          f"init={calls} fini={fini_sites} other={other_init}")
    # balance check: no plain Py_Finalize( or Py_InitializeEx duplicates hidden
    all_bridge = "\n".join(strip_c_comments(read(os.path.join(BRIDGE, f)))
                            for f in os.listdir(BRIDGE) if f.endswith(".c"))
    check("no secondary/duplicate CPython lifecycle calls in bridge sources",
          len(re.findall(r"\bPy_Initialize(?:Ex)?\s*\(", all_bridge)) == 1
          and len(re.findall(r"\bPy_Finalize(?:Ex)?\s*\(", all_bridge)) == 1,
          "bridge sources init/finalize counts")

    # ---- 7. C identity fast path: no CPython / allocator / syscall ----
    core = strip_c_comments(read(os.path.join(BRIDGE, "bridge_core.c")))
    value = strip_c_comments(read(os.path.join(BRIDGE, "bridge_value.c")))
    ho = strip_c_comments(read(os.path.join(BRIDGE, "bridge_handover.c")))
    cpython_outside = []
    for name, t in (("bridge_core.c", core), ("bridge_value.c", value),
                    ("bridge_handover.c", ho)):
        if "Python.h" in t or re.search(r"\bPy_[A-Za-z]", t):
            cpython_outside.append(name)
    check("C identity/value/handover sources contain no CPython API",
          not cpython_outside, f"offenders={cpython_outside}")
    body = extract_function_body(core, r"lv_err\s+bridge_c_session_invoke\s*\(")
    tokens = ["malloc(", "calloc(", "realloc(", "free(", "Py_", "fopen(",
              "socket(", "clock_gettime(", "syscall("]
    found = [t for t in tokens if t in body]
    check("C identity invoke body: no allocator/CPython/file/syscall tokens",
          bool(body) and not found and "bridge_held_" in body,
          f"body_len={len(body)} forbidden={found}")

    # ---- 8. public headers Python-free, service header not public ----
    pub_hits = []
    inc_dir = os.path.join(ROOT, "include", "lvmps")
    for base, _d, files in os.walk(inc_dir):
        for f in files:
            if not f.endswith(".h"):
                continue
            t = read(os.path.join(base, f))
            for tok in ("Python.h", "PyObject", "Py_", "bridge_service.h"):
                if tok in t:
                    pub_hits.append(f + ":" + tok)
    bridge_h = read(os.path.join(inc_dir, "bridge.h"))
    h_tokens = ["LVMPS_BRIDGE_API_VERSION", "LV_BRIDGE_LANGUAGE_PYTHON",
                "LV_BRIDGE_SLOW", "LV_BRIDGE_FAST", "single CPython interpreter",
                "out.len = required"]
    h_missing = [t for t in h_tokens if t not in bridge_h]
    common_h = read(os.path.join(inc_dir, "common.h"))
    h_missing += [t for t in ("LV_DIAG_FLAG_EFFECT_UNKNOWN", "LV_REASON_MODE_VIOLATION")
                  if t not in common_h]
    check("public headers Python-free; bridge.h/common.h carry frozen bridge contract tokens",
          not pub_hits and not h_missing, f"pub_hits={pub_hits} missing={h_missing}")

    # ---- 9. role slow-path forced + fast claim rejected ----
    roles = strip_c_comments(read(os.path.join(BRIDGE, "bridge_python_roles.c")))
    plugin_src = strip_c_comments(read(os.path.join(BRIDGE, "bridge_python_plugin.c")))
    force_tokens = ["p->checker_ops.path_class = (uint32_t)LV_CHECKER_SLOW;",
                    "p->auth_ops.path_class = (uint32_t)LV_AUTH_SLOW;",
                    "p->disposal_ops.path_class = (uint32_t)LV_DISPOSAL_SLOW;"]
    fast_guard = 'strcmp(pc, "slow") != 0' in plugin_src and "path_class" in plugin_src
    check("Python checker/auth/disposal ops forced SLOW; metadata non-'slow' rejected",
          all(t in roles for t in force_tokens) and fast_guard,
          f"force_ok={[t in roles for t in force_tokens]} fast_guard={fast_guard}")

    # ---- 10. disposal interface has no allow/exempt/delete semantics ----
    disp = strip_c_comments(read(os.path.join(inc_dir, "plugin", "disposal.h")))
    disp_bad = [t for t in ("LV_DISPOSAL_ALLOW", "LV_DISPOSAL_EXEMPT",
                            "LV_DISPOSAL_DELETE", "LV_DISPOSAL_CLEAR")
                if t in disp]
    check("disposal ABI exposes only HANDLED/DEFERRED/FAILED outcomes (no allow/exempt/delete)",
          not disp_bad and "LV_DISPOSAL_HANDLED" in disp and
          "LV_DISPOSAL_DEFERRED" in disp and "LV_DISPOSAL_FAILED" in disp,
          f"offenders={disp_bad}")

    # ---- 11. MPS-17 static slice: Python path is explicitly slow ----
    fill = extract_function_body(core, r"static\s+void\s+bridge_fill_ops\s*\(")
    slow_ok = ("LV_BRIDGE_SLOW" in fill and "LV_BRIDGE_FAST" in fill
               and "LV_BRIDGE_LANGUAGE_PYTHON" in fill)
    check("MPS-17 static slice: Python bridge path_class=SLOW, C identity=FAST, no fast Python hook",
          slow_ok and not any(t in body for t in ("malloc(", "Py_")),
          f"bridge_fill_ops slow/seq={slow_ok}")

    # ---- 12. no writes outside allowed areas from probes/runner ----
    run_py = read(os.path.join(SCRIPT_DIR, "run_all.py"))
    bad_write = []
    for tok in ("open(os.path.join(ROOT", "shutil.rmtree", "os.remove(os.path.join(ROOT"):
        if tok in run_py:
            bad_write.append(tok)
    check("runner writes only run directory / build root / /var/tmp (no repo implementation writes)",
          not bad_write and "RUNS_DIR" in run_py and "build_root" in run_py,
          f"bad={bad_write}")

    return C.finish("M7-P10", args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

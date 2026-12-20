#!/usr/bin/env python3
"""WP-06 independent static surface probe (M10-WP06-P04).

Checks the frozen public surface text for the C1 additions and verifies that
no observer setter/remover/suppressor or fault delete/clear op is exposed in
public headers or exported by the built archive. Emits the same JSONL schema
as the compiled probes. Read-only; no implementation paths are read except
the built archive symbol table passed by the runner.
"""
import argparse, json, os, pathlib, re, subprocess, sys

PROBE = "M10-WP06-P04"
CASES = []

def check(name, ok, detail):
    CASES.append((name, bool(ok), detail))

def read(p):
    return pathlib.Path(p).read_text(encoding="utf-8", errors="replace")

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo-root", required=True)
    ap.add_argument("--lib", required=True)
    ap.add_argument("--backend", default="real-abi")
    args = ap.parse_args()
    root = pathlib.Path(args.repo_root)
    hdr = root / "include/lvmps/kernel"
    fault_h = read(hdr / "fault.h")
    gate_h = read(hdr / "gate.h")
    all_headers = []
    for p in sorted((root / "include/lvmps").rglob("*.h")):
        all_headers.append((p, read(p)))

    # 1. Frozen C1 constants and declarations.
    check("S.observer.api_version",
          re.search(r"#define\s+LVMPS_FAULT_OBSERVER_API_VERSION\s+1u\b", fault_h) is not None,
          "LVMPS_FAULT_OBSERVER_API_VERSION == 1u")
    check("S.flag.minimal_projection_bit3",
          re.search(r"LV_FAULT_FLAG_MINIMAL_PROJECTION\s*=\s*1u\s*<<\s*3\b", fault_h) is not None,
          "LV_FAULT_FLAG_MINIMAL_PROJECTION == 1<<3")
    check("S.flag.fallback_used_bit2",
          re.search(r"LV_FAULT_FLAG_FALLBACK_USED\s*=\s*1u\s*<<\s*2\b", fault_h) is not None,
          "LV_FAULT_FLAG_FALLBACK_USED == 1<<2")
    check("S.flag.reserved_mask",
          re.search(r"LV_FAULT_FLAG_RESERVED_MASK\s*=\s*~15u\b", fault_h) is not None,
          "M0 flags reserved mask covers bits 0..3")
    obs = re.search(r"typedef struct lv_fault_observer\s*\{(.*?)\}\s*lv_fault_observer;", fault_h, re.S)
    obs_body = obs.group(1) if obs else ""
    check("S.observer.struct",
          obs is not None and all(tok in obs_body for tok in
              ["api_version", "struct_size", "ctx", "observe", "const lv_fault_fact *fact", "lv_diag *out_diag"]),
          "lv_fault_observer has api_version/struct_size/ctx/observe(ctx,const lv_fault_fact*,lv_diag*)")
    gcfg = re.search(r"typedef struct lv_gate_config\s*\{(.*?)\}\s*lv_gate_config;", gate_h, re.S)
    gcfg_body = gcfg.group(1) if gcfg else ""
    check("S.gate_config.fault_observer_tail",
          gcfg is not None and re.search(r"const\s+lv_fault_observer\s*\*\s*fault_observer\s*;", gcfg_body) is not None
          and gcfg_body.rfind("fault_observer") > gcfg_body.find("flags"),
          "lv_gate_config carries const lv_fault_observer *fault_observer appended after flags")
    gst = re.search(r"typedef struct lv_gate_stats\s*\{(.*?)\}\s*lv_gate_stats;", gate_h, re.S)
    gst_body = gst.group(1) if gst else ""
    stats_fields = ["fault_full_emits", "fault_minimal_fallbacks", "fault_observer_failures",
                    "fault_minimal_emit_failures"]
    check("S.gate_stats.four_fields",
          gst is not None and all(re.search(r"uint64_t\s+" + f + r"\s*;", gst_body) for f in stats_fields),
          "lv_gate_stats has all 4 appended C1 counters")

    # 2. No observer setter/remover/suppressor; no fault delete/clear/suppress
    #    or allow/exempt operation exposed anywhere in public headers.
    bad_observer = re.compile(
        r"\blvmps_[a-z0-9_]*(?:observer|fault)[a-z0-9_]*"
        r"(?:delete|remove|suppress|clear|disable|truncate|overwrite|reset|set|replace|allow|exempt)"
        r"[a-z0-9_]*\s*\(", re.I)
    bad_observer2 = re.compile(
        r"\blvmps_[a-z0-9_]*(?:delete|remove|suppress|clear|disable|truncate|overwrite|reset|set|replace|allow|exempt)"
        r"[a-z0-9_]*(?:observer|fault)[a-z0-9_]*\s*\(", re.I)
    bad_faultop = re.compile(
        r"\blvmps_faults?_(?:delete|remove|clear|suppress|truncate|overwrite|erase|allow|exempt)\s*\(", re.I)
    hits = []
    for p, text in all_headers:
        for lineno, line in enumerate(text.splitlines(), 1):
            code = line.split("/*", 1)[0]
            if bad_observer.search(code) or bad_observer2.search(code) or bad_faultop.search(code):
                hits.append(f"{p.relative_to(root)}:{lineno}:{line.strip()}")
    check("S.public.no_observer_or_fault_mutation_api", not hits,
          "no set/remove/delete/clear/suppress/allow fault/observer API in public headers" +
          ("" if not hits else " hits=" + "; ".join(hits[:4])))
    check("S.public.no_set_fault_observer_symbol",
          re.search(r"\blvmps_[a-z0-9_]*set[a-z0-9_]*observer[a-z0-9_]*\s*\(", "\n".join(t for _, t in all_headers), re.I) is None,
          "no lvmps_*set*observer* function declaration in public headers")

    # 3. Observer is not a gate hook kind.
    hk = re.search(r"typedef enum lv_gate_hook_kind\s*\{(.*?)\}\s*lv_gate_hook_kind;", gate_h, re.S)
    hk_body = hk.group(1) if hk else ""
    check("S.hook.kinds_unchanged_no_observer",
          hk is not None and "OBSERVER" not in hk_body and "FAULT" not in hk_body and
          all(t in hk_body for t in ["LV_GATE_HOOK_CHECK", "LV_GATE_HOOK_AUTH", "LV_GATE_HOOK_DISPOSAL"]),
          "lv_gate_hook_kind has only CHECK/AUTH/DISPOSAL; observer is not a user hook kind")

    # 4. Internal bridge is not public ABI.
    bridge_public = [str(p.relative_to(root)) for p, t in all_headers if "gate_fault_bridge" in t]
    check("S.public.bridge_not_in_public_headers", not bridge_public,
          "gate_fault_bridge is internal, not in include/lvmps")

    # 5. Exported symbols of the built archive expose no forbidden mutation op.
    nm = subprocess.run(["nm", "-g", "--defined-only", args.lib],
                        capture_output=True, text=True, timeout=120)
    if nm.returncode != 0:
        check("S.lib.nm", False, "nm failed rc=%d" % nm.returncode)
    else:
        syms = [ln.split()[-1] for ln in nm.stdout.splitlines() if ln.strip()]
        bad_sym = [s for s in syms if re.search(
            r"(observer.*(set|remove|delete|clear|suppress|disable)|fault.*(delete|remove|clear|suppress|truncate|overwrite)|faults?_(allow|exempt))",
            s, re.I)]
        check("S.lib.no_forbidden_symbols", not bad_sym,
              "no exported forbidden observer/fault mutation symbols" + ("" if not bad_sym else " hits=" + ",".join(bad_sym[:8])))
        check("S.lib.obs_symbols_present",
              any("fault_observer" in s for s in syms) or any("gate_fault_bridge" in s for s in syms),
              "bridge/observer symbols are compiled into the archive")

    # 6. Probe sources/scripts are ASCII.
    non_ascii = []
    wp = root / "tests/v111/independent/m10/wp06"
    for p in sorted(wp.rglob("*")):
        if p.is_file() and p.suffix in (".c", ".h", ".py", ".sh", ".conf"):
            data = p.read_bytes()
            if any(b >= 128 for b in data):
                non_ascii.append(str(p.relative_to(root)))
    check("S.probes.ascii", not non_ascii, "probe sources/scripts ASCII" + ("" if not non_ascii else " hits=" + ",".join(non_ascii)))

    # 7. Header frozen loop does not mention an allow/clear outcome for disposal.
    check("S.fault.no_allow_outcome_op",
          re.search(r"\blvmps_faults?_allow\s*\(", fault_h) is None and
          re.search(r"typedef enum lv_fault_action\s*\{[^}]*ALLOW", fault_h, re.S) is None,
          "no fault allow action/op in frozen fault.h")

    exp = len(CASES)
    passed = sum(1 for _, ok, _ in CASES if ok)
    failed = exp - passed
    for name, ok, detail in CASES:
        print(json.dumps({"probe": PROBE, "case": name, "status": "pass" if ok else "fail",
                          "expected": 1, "checked": 1, "detail": detail}, ensure_ascii=True))
    verdict = "pass" if (exp > 0 and failed == 0) else "fail"
    print(json.dumps({"probe": PROBE, "summary": True, "backend": args.backend,
                      "expected": exp, "checked": exp, "passes": passed, "failures": failed,
                      "blocked": 0, "count_formula_ok": True, "verdict": verdict}, ensure_ascii=True))
    return 0 if verdict == "pass" else 1

if __name__ == "__main__":
    sys.exit(main())

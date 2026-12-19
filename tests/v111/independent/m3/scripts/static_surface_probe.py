#!/usr/bin/env python3
"""M3-P09 static surface, scope honesty and independence probe.

External checks only (files, compiler, config):
  S1 M3 acceptance plan + oracle O1-O9 + README/evidence template exist and
     cover the M3 verification focus (protocol/assembly/slots/handover/
     lifecycle/retire/MPS-21);
  S2 every public header under include/lvmps is self-contained (C17 -Werror);
  S3 probe sources only include public headers, probe-local headers and
     standard C/POSIX headers; no implementation-private or old-tree include;
  S4 probe/runner code never reads old expected.json / old test results;
  S5 M3 scope honesty: M3 slice only; no claim that M3 closes MPS items/gates;
  S6 probes listed in config exist;
  S7 M3 contract on disk: 10 M3 public headers + contract report/review;
  S8 fault facts have no delete/clear/suppress API in public headers;
  S9 user-facing ABI isolation (plugin/* does not expose kernel mechanisms);
  S10 oracle files cite D13/T5/P-013 and not implementation expected tables;
  S11 M3 scope shape: retire surface is the optional kernel/retire.h extension
      (frozen M2 kernel/type.h unchanged / no unregister), unit.h pins layer
      limitation flags and MAX_LAYER, protocol.h pins canonical magic;
  S12 M3 services are loaded as C kernel plugins through the public loader and
      public ops symbol macros only; probes never dlsym non-public symbols or
      include implementation internals.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
M3_DIR = os.path.dirname(HERE)
INDEP_DIR = os.path.dirname(M3_DIR)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, HERE)
import m3v_common as C  # noqa: E402

PROBE = "M3-P09"
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M3")

ALLOWED_SYS = {
    "stdio.h", "stdlib.h", "string.h", "stdint.h", "stdbool.h", "stddef.h",
    "inttypes.h", "unistd.h", "pthread.h", "dlfcn.h", "time.h", "errno.h",
    "signal.h", "limits.h", "assert.h", "stdarg.h", "fcntl.h", "sys/types.h",
    "sys/stat.h", "sys/wait.h", "sys/time.h", "sched.h", "dirent.h",
}
LOCAL_HEADER_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)


def list_public_headers():
    out = []
    base = os.path.join(ROOT, "include", "lvmps")
    for dp, _, fns in os.walk(base):
        for fn in sorted(fns):
            if fn.endswith(".h"):
                out.append(os.path.join(dp, fn))
    return sorted(out)


def read_text(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def parse_config():
    cfg = os.path.join(M3_DIR, "config", "probes.conf")
    rows = []
    for line in read_text(cfg).splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        parts = [p.strip() for p in line.split("|")]
        if len(parts) >= 5:
            rows.append({"id": parts[0], "kind": parts[1], "name": parts[2],
                         "source": parts[3], "timeout": int(parts[4])})
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="real-abi")
    args = ap.parse_args()
    cases = []

    def case(name, status, expected=1, checked=1, detail=""):
        cases.append({"case": name, "status": status, "expected": expected,
                      "checked": checked, "detail": detail})
        C.emit_case(PROBE, name, status, expected, checked, detail)

    # S1 plan / oracle coverage
    oracles = [
        "O1-protocol.md", "O2-instances-governance.md", "O3-assembly.md",
        "O4-slots.md", "O5-handover.md", "O6-lifecycle.md", "O7-retire.md",
        "O8-unit.md", "O9-independence.md"]
    need = ["acceptance-plan.md", "README.md", "evidence-template.md"] + [
        os.path.join("oracle", f) for f in oracles]
    missing = [f for f in need if not os.path.isfile(os.path.join(AUDIT, f))]
    plan = read_text(os.path.join(AUDIT, "acceptance-plan.md"))
    focus = ["协议", "九阶段", "槽位", "交接", "END", "retire", "MPS-21",
             "层号", "可达集", "fence", "revalidate", "TRIAL_ONLY"]
    missing_focus = [m for m in focus if m not in plan]
    case("S1_plan_oracle_and_focus",
         "pass" if not missing and not missing_focus else "fail",
         detail=f"missing={missing} missing_focus={missing_focus}")

    # S2 public headers self-contained
    hdrs = list_public_headers()
    bad_hdr = []
    inc = "-I" + os.path.join(ROOT, "include")
    for h in hdrs:
        r = C.run(["cc", "-std=c17", "-fsyntax-only", "-Wall", "-Wextra", "-Werror",
                   "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L", inc, h],
                  cwd=ROOT, timeout=30)
        if r["rc"] != 0:
            bad_hdr.append(os.path.relpath(h, ROOT))
    case("S2_public_headers_self_contained",
         "pass" if hdrs and not bad_hdr else "fail",
         detail=f"headers={len(hdrs)} bad={bad_hdr[:8]}")

    # S3 probe includes are public/local/standard only
    probe_dir = os.path.join(M3_DIR, "probes")
    probe_files = []
    if os.path.isdir(probe_dir):
        for fn in sorted(os.listdir(probe_dir)):
            if fn.endswith((".c", ".h")):
                probe_files.append(os.path.join(probe_dir, fn))
    bad_inc = []
    for pf in probe_files:
        txt = read_text(pf)
        for m in LOCAL_HEADER_RE.finditer(txt):
            name = m.group(1)
            if not os.path.isfile(os.path.join(probe_dir, name)):
                bad_inc.append((os.path.basename(pf), name))
        for line in txt.splitlines():
            mm = re.match(r'^\s*#\s*include\s*<([^>]+)>', line)
            if mm:
                inc_name = mm.group(1)
                if inc_name.startswith("lvmps/"):
                    continue
                if inc_name not in ALLOWED_SYS:
                    bad_inc.append((os.path.basename(pf), inc_name))
    case("S3_probe_public_includes_only",
         "pass" if probe_files and not bad_inc else ("blocked" if not probe_files else "fail"),
         expected=1, checked=1 if probe_files else 0,
         detail=f"probe_sources={len(probe_files)} bad_includes={bad_inc[:8]}")

    # S4 no old expected/old test tree reads in probe/runner code
    code_files = []
    for sub in ("probes", "scripts", "config", "fixtures"):
        d = os.path.join(M3_DIR, sub)
        if os.path.isdir(d):
            for dp, _, fns in os.walk(d):
                for fn in fns:
                    if fn.endswith((".c", ".h", ".py", ".sh", ".conf")):
                        code_files.append(os.path.join(dp, fn))
    old_refs = []
    pat = re.compile(r'expected\.json|tests/(negative|unit|adversarial)|src/runtime|src/v111/internal')
    read_pat = re.compile(r'\b(open|read|load|read_text|Path|glob|cat|grep|subprocess|run)\b')
    self_path = os.path.abspath(__file__)
    for cf in code_files:
        if os.path.abspath(cf) == self_path:
            continue
        txt = read_text(cf)
        if cf.endswith((".c", ".h", ".conf", ".sh")):
            for line in txt.splitlines():
                s = line.strip()
                if s.startswith(("#", "//", "*", "/*")):
                    continue
                if pat.search(s):
                    old_refs.append(os.path.relpath(cf, ROOT) + ":" + s[:80])
                    break
        else:
            for line in txt.splitlines():
                s = line.strip()
                if s.startswith(("#", "//", "*", '"""', "'''")):
                    continue
                if pat.search(s) and read_pat.search(s):
                    old_refs.append(os.path.relpath(cf, ROOT) + ":" + s[:80])
                    break
    case("S4_no_old_expected_or_old_tests",
         "pass" if code_files and not old_refs else ("blocked" if not code_files else "fail"),
         expected=1, checked=1 if code_files else 0,
         detail=f"code_files={len(code_files)} old_refs={old_refs[:8]}")

    # S5 scope honesty in plan/README
    honesty = True
    why = []
    for fn in ("acceptance-plan.md", "README.md"):
        t = read_text(os.path.join(AUDIT, fn))
        if not t:
            honesty = False
            why.append(f"{fn}:missing")
            continue
        if not ("未覆盖" in t or "uncovered" in t.lower()):
            honesty = False
            why.append(f"{fn}:no_uncovered")
        if "不关闭" not in t:
            honesty = False
            why.append(f"{fn}:no_no_close_statement")
        if "M3 切片" not in t and "M3 slice" not in t:
            honesty = False
            why.append(f"{fn}:no_m3_slice_statement")
    case("S5_scope_honesty_statements",
         "pass" if honesty else "fail", detail=f"problems={why}")

    # S6 configured probes exist
    rows = parse_config()
    missing_probes = [r["id"] for r in rows if not os.path.isfile(os.path.join(M3_DIR, r["source"]))]
    case("S6_configured_probes_present",
         "pass" if rows and not missing_probes else ("blocked" if missing_probes else "fail"),
         expected=1, checked=1 if rows and not missing_probes else 0,
         detail=f"configured={len(rows)} missing={missing_probes}")

    # S7 M3 contract on disk
    m3_headers = [
        "include/lvmps/protocol.h", "include/lvmps/kernel/protocol.h",
        "include/lvmps/kernel/assembly.h", "include/lvmps/kernel/slots.h",
        "include/lvmps/kernel/handover.h", "include/lvmps/kernel/lifecycle.h",
        "include/lvmps/kernel/retire.h", "include/lvmps/kernel/unit.h",
        "include/lvmps/plugin/protocol.h", "include/lvmps/plugin/meta.h"]
    miss_h = [h for h in m3_headers if not os.path.isfile(os.path.join(ROOT, h))]
    contract = os.path.join(ROOT, "audit", "implementation", "v111-m3-contract-report.md")
    review = os.path.join(ROOT, "audit", "implementation", "v111-m3-contract-review.md")
    case("S7_m3_contract_headers_and_freeze_docs",
         "pass" if not miss_h and os.path.isfile(contract) and os.path.isfile(review) else "fail",
         detail=f"missing_headers={miss_h} contract={os.path.isfile(contract)} review={os.path.isfile(review)}")

    # S8 fault facts no delete API
    pat2 = re.compile(r'fault_(delete|clear|remove|suppress|truncate|erase|reset|purge)|delete_fault|clear_fault|suppress_fault', re.I)
    bad_fault = []
    for h in hdrs:
        t = read_text(h)
        if pat2.search(t):
            bad_fault.append(os.path.relpath(h, ROOT))
    case("S8_fault_facts_no_delete_api",
         "pass" if hdrs and not bad_fault else "fail",
         detail=f"headers={len(hdrs)} delete_api_hits={bad_fault[:6]}")

    # S9 user-facing ABI isolation
    user_headers = [h for h in hdrs if "/plugin/" in h.replace("\\", "/")]
    bad_iso = []
    ban = re.compile(r'lv_mechanism_table|lv_gate\b|lv_fault_log|lv_cell_core|lv_plugin_loader|lv_judge\b|lv_kernel_plugin|lv_handover_ops|lv_lifecycle_ops|lv_protocol_system_ops')
    for h in user_headers:
        t = read_text(h)
        for mm in ban.finditer(t):
            line_start = t.rfind("\n", 0, mm.start()) + 1
            end = t.find("\n", mm.start())
            line = t[line_start:end if end >= 0 else len(t)]
            if line.lstrip().startswith(("*", "//", "/*")):
                continue
            bad_iso.append((os.path.basename(h), mm.group(0)))
    case("S9_user_abi_no_kernel_surface",
         "pass" if user_headers and not bad_iso else "fail",
         detail=f"user_headers={len(user_headers)} violations={bad_iso[:6]}")

    # S10 oracle provenance
    bad_oracle = []
    for f in oracles:
        t = read_text(os.path.join(AUDIT, "oracle", f))
        if not t:
            bad_oracle.append(f + ":missing")
            continue
        if "D13" not in t or ("T5" not in t and "MPS" not in t):
            bad_oracle.append(f + ":no_primary_source")
        for bad in ("expected.json", "m3-protocol-report", "m3-slots-report", "实现预期表"):
            for line in t.splitlines():
                if bad in line and ("不" not in line and "未" not in line and "非" not in line):
                    bad_oracle.append(f + ":" + bad)
                    break
    case("S10_oracle_provenance", "pass" if not bad_oracle else "fail",
         detail=f"oracles={len(oracles)} problems={bad_oracle[:8]}")

    # S11 M3 scope shape
    type_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "type.h"))
    base_h = read_text(os.path.join(ROOT, "include", "lvmps", "type.h"))
    retire_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "retire.h"))
    unit_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "unit.h"))
    proto_h = read_text(os.path.join(ROOT, "include", "lvmps", "protocol.h"))
    frozen_hits = [b for b in ("retire_checker", "retire_type", "unregister_checker", "unregister_type")
                   if b in type_h or b in base_h]
    uface = unit_h[unit_h.find("typedef struct lv_unit_face"):unit_h.find("} lv_unit_face;") + 1] if "typedef struct lv_unit_face" in unit_h else ""
    urow = unit_h[unit_h.find("typedef struct lv_unit_analysis_row"):unit_h.find("} lv_unit_analysis_row;") + 1] if "typedef struct lv_unit_analysis_row" in unit_h else ""
    no_selector = uface != "" and "selector" not in uface.lower() and "branch" not in uface.lower() and "candidate" not in uface.lower()
    no_priority = urow != "" and "priority" not in urow.lower()
    shape_ok = (
        not frozen_hits
        and no_selector
        and no_priority
        and "lvmps_type_system_retire_ops_v1" in retire_h
        and "LV_RETIRE_TARGET_TYPE" in retire_h
        and "LV_RETIRE_OUTCOME_ALREADY_RETIRED" in retire_h
        and "LVMPS_UNIT_MAX_LAYER" in unit_h
        and "LV_UNIT_ANALYSIS_FLAG_LAYER_STRUCTURAL_ONLY" in unit_h
        and "LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED" in unit_h
        and "LV_UNIT_ANALYSIS_FLAG_FACE_BEHAVIOR_NOT_PROVEN" in unit_h
        and "LVMPS-PD" in proto_h and "LVMPS-MG" in proto_h
    )
    case("S11_m3_scope_shape_retire_extension_unit_limits_protocol_magic",
         "pass" if shape_ok else "fail",
         detail=f"frozen_type_hits={frozen_hits} no_selector={no_selector} no_priority={no_priority} shape_ok={shape_ok}")

    # S12 C-plugin loading through public loader/resolve and public ops symbols
    svc = read_text(os.path.join(probe_dir, "m3_services.c"))
    probes_all = "\n".join(read_text(pf) for pf in probe_files)
    load_ok = ("lvmps_plugin_loader_load" in svc and "lvmps_plugin_loader_resolve" in svc
               and "LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL" in svc
               and "LVMPS_ASSEMBLY_OPS_SYMBOL" in svc
               and "LVMPS_SLOTS_OPS_SYMBOL" in svc
               and "LVMPS_HANDOVER_OPS_SYMBOL" in svc
               and "LVMPS_LIFECYCLE_OPS_SYMBOL" in svc
               and "LVMPS_RETIRE_GUARD_OPS_SYMBOL" in svc
               and "LVMPS_UNIT_OPS_SYMBOL" in svc
               and "LVMPS_META_LOADER_EXT_OPS_SYMBOL" in svc
               and "LVMPS_TYPE_SYSTEM_RETIRE_OPS_SYMBOL" in svc)
    bad_sym = []
    for bad in ("dlsym(", "RTLD_DEFAULT", "src/v111/internal",
                "lvmps_protocol_system_create", "lvmps_handover_service_init"):
        if bad in probes_all:
            bad_sym.append(bad)
    case("S12_m3_services_loaded_via_public_plugin_loader_and_ops_symbols",
         "pass" if load_ok and not bad_sym else "fail",
         detail=f"load_ok={load_ok} bad_symbols={bad_sym}")

    return C.finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

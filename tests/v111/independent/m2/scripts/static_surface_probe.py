#!/usr/bin/env python3
"""M2-P10 static surface, scope honesty and independence probe.

External checks only (files, compiler, config):
  S1 M2 acceptance plan + oracle O1-O10 + README/evidence template exist and
     cover the M2 verification focus (type chain/roots, snapshots, compiled
     views/revalidation, CIC IND/CONSTRUCT/CASE/FIX/pool/cache, ownership,
     lifecycle roles);
  S2 every public header under include/lvmps is self-contained (C17 -Werror);
  S3 probe sources only include public headers, probe-local headers and
     standard C/POSIX headers; no implementation-private or old-tree include;
  S4 probe/runner code never reads old expected.json / old test results;
  S5 M2 scope honesty: no claim that M2 closes MPS items/gates or that M3-M8
     are done; M2 slice and uncovered items are stated;
  S6 probes listed in config exist; missing C probes pending the frozen M2
     contract are reported BLOCKED (never pass);
  S7 M2 contract is on disk (M2 contract report + M2 markers/headers); while
     the M2 contract is not frozen this is reported BLOCKED (a planning-only
     state is not acceptance);
  S8 fault facts have no delete/clear/suppress API in public headers;
  S9 user-facing ABI isolation (plugin/* must not expose kernel mechanism
     table/gate/fault/cell/loader/judge/internal pointers);
  S10 oracle files cite D13/T5/P-013/architecture sources and do not cite
     implementation expected tables as oracle.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
M2_DIR = os.path.dirname(HERE)
INDEP_DIR = os.path.dirname(M2_DIR)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, HERE)
import m2v_common as C  # noqa: E402

PROBE = "M2-P10"
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M2")

ALLOWED_SYS = {
    "stdio.h", "stdlib.h", "string.h", "stdint.h", "stdbool.h", "stddef.h",
    "inttypes.h", "unistd.h", "pthread.h", "dlfcn.h", "time.h", "errno.h",
    "signal.h", "limits.h", "assert.h", "stdarg.h", "fcntl.h", "sys/types.h",
    "sys/stat.h", "sys/wait.h", "sys/time.h", "sched.h", "dirent.h",
}
LOCAL_HEADER_RE = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)
PUBLIC_HEADER_RE = re.compile(r'^\s*#\s*include\s*<lvmps/([^>]+)>', re.M)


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
    cfg = os.path.join(M2_DIR, "config", "probes.conf")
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
    ap.add_argument("--lib", default="")
    args = ap.parse_args()
    cases = []

    def case(name, status, expected=1, checked=1, detail=""):
        cases.append({"case": name, "status": status, "expected": expected,
                      "checked": checked})
        C.emit_case(PROBE, name, status, expected, checked, detail)

    # S1 plan / oracle coverage
    oracles = [
        "O1-type-chain-roots.md", "O2-ownership-base-catalog.md",
        "O3-versioning-supersede.md", "O4-checker-budget-deps-failclosed.md",
        "O5-type-snapshot-recovery.md", "O6-compiled-view-revalidation-gate.md",
        "O7-cic-frontend-tristate.md", "O8-cic-pool-cache.md",
        "O9-lifecycle-roles.md", "O10-independence-honesty.md"]
    need = ["acceptance-plan.md", "README.md", "evidence-template.md"] + [
        os.path.join("oracle", f) for f in oracles]
    missing = [f for f in need if not os.path.isfile(os.path.join(AUDIT, f))]
    plan = read_text(os.path.join(AUDIT, "acceptance-plan.md"))
    focus = ["快照", "view_epoch", "IND", "CONSTRUCT", "CASE", "FIX",
             "ownership", "检查链", "自证", "E_CONSTRAINT_CHANGED"]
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
    probe_dir = os.path.join(M2_DIR, "probes")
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
            if not (os.path.isfile(os.path.join(probe_dir, name))
                    or os.path.isfile(os.path.join(M2_DIR, "port", name))):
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
    for sub in ("probes", "scripts", "config", "port", "fixtures"):
        d = os.path.join(M2_DIR, sub)
        if os.path.isdir(d):
            for dp, _, fns in os.walk(d):
                for fn in fns:
                    if fn.endswith((".c", ".h", ".py", ".sh", ".conf")):
                        code_files.append(os.path.join(dp, fn))
    old_refs = []
    pat = re.compile(r'expected\.json|tests/(negative|unit|adversarial)')
    read_pat = re.compile(r'\b(open|read|load|read_text|Path|glob|cat|grep|subprocess|run)\b')
    self_path = os.path.abspath(__file__)
    for cf in code_files:
        if os.path.abspath(cf) == self_path:
            continue
        txt = read_text(cf)
        if cf.endswith((".c", ".h", ".conf")):
            if pat.search(txt):
                old_refs.append(os.path.relpath(cf, ROOT))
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
        if not ("未覆盖" in t or "不外推" in t or "uncovered" in t.lower()):
            honesty = False
            why.append(f"{fn}:no_uncovered")
        if "不关闭" not in t:
            honesty = False
            why.append(f"{fn}:no_no_close_statement")
        if "M2 切片" not in t and "M2 slice" not in t:
            honesty = False
            why.append(f"{fn}:no_m2_slice_statement")
    case("S5_scope_honesty_statements",
         "pass" if honesty else "fail", detail=f"problems={why}")

    # S6 configured probes exist; missing ones block (pending contract)
    rows = parse_config()
    missing_probes = []
    for row in rows:
        src = os.path.join(M2_DIR, row["source"])
        if not os.path.isfile(src):
            missing_probes.append(row["id"])
    case("S6_configured_probes_present",
         "pass" if rows and not missing_probes else ("blocked" if missing_probes else "fail"),
         expected=1, checked=1 if rows and not missing_probes else 0,
         detail=f"configured={len(rows)} missing={missing_probes}")

    # S7 M2 contract on disk (report + M2 markers/headers)
    report = os.path.join(ROOT, "audit", "implementation", "v111-m2-contract-report.md")
    report_ok = os.path.isfile(report)
    m2_markers = []
    for h in hdrs:
        t = read_text(h)
        if "M2" in t and ("snapshot" in t.lower() or "check view" in t.lower() or "cic" in h.lower()):
            m2_markers.append(os.path.relpath(h, ROOT))
    m2_ops = 0
    for h in hdrs:
        t = read_text(h)
        # M2 contract must add public snapshot/view/pool surface beyond M1.
        for kw in ("export_snapshot", "import_snapshot", "snapshot_export", "compile_view",
                   "revalidate", "cic_pool", "lvmps_cic_", "type_snapshot", "restore_snapshot"):
            if kw in t:
                m2_ops += 1
    if report_ok and m2_ops > 0:
        case("S7_m2_contract_on_disk", "pass",
             detail=f"contract_report={os.path.relpath(report, ROOT)} m2_ops_markers={m2_ops}")
    else:
        case("S7_m2_contract_on_disk", "blocked", expected=1, checked=0,
             detail=f"contract_report={report_ok} m2_ops_markers={m2_ops} (planning-only state is not acceptance)")

    # S8 fault facts have no delete/clear/suppress API in public headers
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
    ban = re.compile(r'lv_mechanism_table|lv_gate\b|lv_fault_log|lv_cell_core|lv_plugin_loader|lv_judge\b|lv_kernel_plugin|src/v111/internal')
    for h in user_headers:
        t = read_text(h)
        for mm in ban.finditer(t):
            line_start = t.rfind("\n", 0, mm.start()) + 1
            line = t[line_start:t.find("\n", mm.start()) if t.find("\n", mm.start()) >= 0 else len(t)]
            if line.lstrip().startswith(("*", "//", "/*")):
                continue
            bad_iso.append((os.path.basename(h), mm.group(0)))
    case("S9_user_abi_no_kernel_surface",
         "pass" if user_headers and not bad_iso else "fail",
         detail=f"user_headers={len(user_headers)} violations={bad_iso[:6]}")

    # S10 oracle provenance: cite D13/T5/P-013 and not implementation expected tables
    bad_oracle = []
    for f in oracles:
        t = read_text(os.path.join(AUDIT, "oracle", f))
        if not t:
            bad_oracle.append(f + ":missing")
            continue
        if "D13" not in t or ("T5" not in t and "MPS" not in t):
            bad_oracle.append(f + ":no_primary_source")
        for bad in ("expected.json", "m2-types-report", "m2-cic-report", "实现预期表"):
            for line in t.splitlines():
                if bad in line and ("不" not in line and "未" not in line and "非" not in line):
                    bad_oracle.append(f + ":" + bad)
                    break
    case("S10_oracle_provenance", "pass" if not bad_oracle else "fail",
         detail=f"oracles={len(oracles)} problems={bad_oracle[:8]}")

    # S11 M2 scope boundary: no checker/type unregister/retire/delete public API
    # (frozen M2 contract; M3 owns referenced-checker unload protection) and no
    # persistent cache/storage claims in the CIC M2 ops.
    type_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "type.h"))
    base_h = read_text(os.path.join(ROOT, "include", "lvmps", "type.h"))
    cic_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "cic.h"))
    banned = ["unregister_checker", "retire_checker", "delete_checker",
              "unregister_type", "retire_type", "delete_type"]
    hits = [b for b in banned if b in type_h or b in base_h]
    cic_banned = ["persist_cache", "cache_open", "cache_load", "cache_save",
                  "outbox", "snapshot"]
    cic_hits = [b for b in cic_banned if b in cic_h]
    case("S11_m2_scope_no_unregister_and_memory_cache_only",
         "pass" if not hits and not cic_hits else "fail",
         detail=f"unregister_hits={hits} cic_persistent_hits={cic_hits}")

    return C.finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

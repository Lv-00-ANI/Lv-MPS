#!/usr/bin/env python3
"""M1-P10 static surface, scope honesty and independence probe.

External checks only (files, compiler, config):
  S1 acceptance plan + oracle files exist and cover the M1 initial-material
     dependency list / restricted-only scope;
  S2 every public header under include/lvmps is self-contained (C17 -Werror);
  S3 probe sources only include public headers, probe-local headers and
     standard C/POSIX headers; no implementation-private or old-tree include;
  S4 probe/runner code never reads old expected.json / old test results;
  S5 M1 scope honesty: no claim that M2-M8 or full MPS items are closed;
  S6 probes listed in config exist; missing C probes pending the frozen M1
     contract are reported BLOCKED (never pass);
  S7 M1 contract headers/markers are present; while the M1 contract is not on
     disk this is reported BLOCKED (a planning-only state is not acceptance).
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
M1_DIR = os.path.dirname(HERE)
INDEP_DIR = os.path.dirname(M1_DIR)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, HERE)
import m1v_common as C  # noqa: E402

PROBE = "M1-P10"
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M1")

# Includes allowed in probe sources: public lvmps headers, probe-local quoted
# headers, and standard C/POSIX headers only.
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
    cfg = os.path.join(M1_DIR, "config", "probes.conf")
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
    need = ["acceptance-plan.md", "README.md", "evidence-template.md"] + [
        os.path.join("oracle", f) for f in [
            "O1-initial-material.md", "O2-type-roots-cic.md",
            "O3-kernel-auth-default-deny.md", "O4-check-reserve-commit.md",
            "O5-c-direct-plugin.md", "O6-restricted-task.md",
            "O7-fault-disposition.md", "O8-independence-honesty.md"]]
    missing = [f for f in need if not os.path.isfile(os.path.join(AUDIT, f))]
    plan = read_text(os.path.join(AUDIT, "acceptance-plan.md"))
    mats = ["meta_loader", "kernel_auth", "type_system", "decider_cic",
            "base_types", "base_checkers", "constraint", "boot_update"]
    missing_mats = [m for m in mats if m not in plan]
    scope_ok = "仅受限" in plan or "受限模式" in plan
    case("S1_plan_oracle_and_scope",
         "pass" if not missing and not missing_mats and scope_ok else "fail",
         detail=f"missing={missing} missing_materials={missing_mats} restricted_scope_stated={scope_ok}")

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
    probe_dir = os.path.join(M1_DIR, "probes")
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
            # local headers must exist in probes/ or port/ under m1
            if not (os.path.isfile(os.path.join(probe_dir, name))
                    or os.path.isfile(os.path.join(M1_DIR, "port", name))):
                bad_inc.append((os.path.basename(pf), name))
        for m in PUBLIC_HEADER_RE.finditer(txt):
            pass  # public headers are allowed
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

    # S4 no old expected/old test tree reads in probe/runner code.
    # C probe/port/fixture sources must not mention old expected/test trees at
    # all; Python/shell helpers are flagged only when a line both mentions the
    # old path and performs a read/load (comments/docstrings are allowed).
    code_files = []
    for sub in ("probes", "scripts", "config", "port", "fixtures"):
        d = os.path.join(M1_DIR, sub)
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

    # S5 scope honesty in plan/README (M1 does not close M2-M8 / full MPS)
    honesty = True
    why = []
    for fn in ("acceptance-plan.md", "README.md"):
        t = read_text(os.path.join(AUDIT, fn))
        if not t:
            honesty = False
            why.append(f"{fn}:missing")
            continue
        if not ("未覆盖" in t or "不外推" in t):
            honesty = False
            why.append(f"{fn}:no_uncovered")
        if "M1 不关闭" not in t and "不关闭任何 MPS" not in t and "不关闭" not in t:
            honesty = False
            why.append(f"{fn}:no_no_close_statement")
    case("S5_scope_honesty_statements",
         "pass" if honesty else "fail", detail=f"problems={why}")

    # S6 configured probes exist; missing ones block (pending contract)
    rows = parse_config()
    missing_probes = []
    for row in rows:
        src = os.path.join(M1_DIR, row["source"])
        if not os.path.isfile(src):
            missing_probes.append(row["id"])
    case("S6_configured_probes_present",
         "pass" if rows and not missing_probes else ("blocked" if missing_probes else "fail"),
         expected=1, checked=1 if rows and not missing_probes else 0,
         detail=f"configured={len(rows)} missing={missing_probes}")

    # S8 fault facts have no delete/clear/suppress API in public headers
    pat = re.compile(r'fault_(delete|clear|remove|suppress|truncate|erase|reset|purge)|delete_fault|clear_fault|suppress_fault', re.I)
    bad_fault = []
    for h in hdrs:
        t = read_text(h)
        if pat.search(t):
            bad_fault.append(os.path.relpath(h, ROOT))
    case("S8_fault_facts_no_delete_api",
         "pass" if hdrs and not bad_fault else "fail",
         detail=f"headers={len(hdrs)} delete_api_hits={bad_fault[:6]}")

    # S9 user-facing ABI isolation: user plugin env/desc/ops must not expose
    # kernel mechanism table, gate, fault log, cell core or internal pointers.
    user_headers = [h for h in hdrs if "/plugin/" in h.replace("\\", "/")]
    bad_iso = []
    ban = re.compile(r'lv_mechanism_table|lv_gate\b|lv_fault_log|lv_cell_core|lv_plugin_loader|lv_judge\b|lv_kernel_plugin|src/v111/internal')
    for h in user_headers:
        t = read_text(h)
        for mm in ban.finditer(t):
            # tolerate comments explaining isolation (lines starting with * or //)
            line_start = t.rfind("\n", 0, mm.start()) + 1
            line = t[line_start:t.find("\n", mm.start()) if t.find("\n", mm.start()) >= 0 else len(t)]
            if line.lstrip().startswith(("*", "//", "/*")):
                continue
            bad_iso.append((os.path.basename(h), mm.group(0)))
    case("S9_user_abi_no_kernel_surface",
         "pass" if user_headers and not bad_iso else "fail",
         detail=f"user_headers={len(user_headers)} violations={bad_iso[:6]}")

    # S7 M1 contract on disk: the M1 contract report exists, plugin/* headers
    # are no longer marked "PROVISIONAL (freeze at M1)", and the README no
    # longer lists plugin/* as provisional for M1. A planning-only tree is
    # reported BLOCKED, never pass.
    readme = read_text(os.path.join(ROOT, "include", "lvmps", "README.md"))
    provisional = []
    for h in hdrs:
        t = read_text(h)
        if "PROVISIONAL (freeze at M1" in t or "freeze at M1" in t and "PROVISIONAL" in t:
            provisional.append(os.path.relpath(h, ROOT))
    report = os.path.join(ROOT, "audit", "implementation", "v111-m1-contract-report.md")
    report_ok = os.path.isfile(report)
    readme_prov = "暂定（M1" in readme or "M1 冻结" not in readme and "M1 freeze" not in readme
    if report_ok and not provisional and not readme_prov:
        case("S7_m1_contract_on_disk", "pass",
             detail=f"contract_report={os.path.relpath(report, ROOT)} provisional_headers=0")
    else:
        case("S7_m1_contract_on_disk", "blocked", expected=1, checked=0,
             detail=f"contract_report={report_ok} provisional_headers={provisional[:6]} readme_still_provisional={readme_prov}")

    return C.finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())
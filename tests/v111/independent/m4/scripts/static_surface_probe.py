#!/usr/bin/env python3
"""M4-P12 static surface, scope honesty and independence probe.

External checks only (files, compiler, config):
  S1 M4 acceptance plan + oracle O1-O10 + README/evidence template exist and
     cover the M4 verification focus (P/T/B/L, multi-source, revoke/expiry,
     policy/plan, cross-object, binding, provider fail-closed, mode grants,
     self-grant, restricted parent, cross-mode, strict-hot, mode != trust);
  S2 every public header under include/lvmps is self-contained (C17 -Werror);
  S3 probe sources only include public headers, probe-local headers and
     standard C/POSIX headers; no implementation-private or old-tree include;
  S4 probe/runner code never reads old expected.json / old test results;
  S5 M4 scope honesty: no claim that M4 closes MPS items/gates or that M3/M6/M7/M8
     are done; M4 slice and uncovered items are stated;
  S6 probes listed in config exist;
  S7 M4 contract is on disk (M4 contract report + M4 public markers);
  S8 fault facts have no delete/clear/suppress API in public headers;
  S9 user-facing ABI isolation;
  S10 oracle provenance (D13/T5/MPS, no implementation expected tables);
  S11 M4 public ABI surface + M1 API version compatibility markers;
  S12 mode != trust static: no trusted/isolated field or API derived from mode.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
M4_DIR = os.path.dirname(HERE)
INDEP_DIR = os.path.dirname(M4_DIR)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, HERE)
import m4v_common as C  # noqa: E402

PROBE = "M4-P12"
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M4")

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
    cfg = os.path.join(M4_DIR, "config", "probes.conf")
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


def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', ' ', text, flags=re.S)
    text = re.sub(r'//[^\n]*', ' ', text)
    return text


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

    oracles = [
        "O1-kernel-model-ptbl.md", "O2-multisource-borrowing.md",
        "O3-revoke-expiry-policy.md", "O4-cross-object.md",
        "O5-binding-record-codec.md", "O6-provider-binding-failclosed.md",
        "O7-mode-grant-authority.md", "O8-cross-mode-laundering-trust.md",
        "O9-lifecycle-auth-continuity.md", "O10-independence-honesty.md"]
    need = ["acceptance-plan.md", "README.md", "evidence-template.md"] + [
        os.path.join("oracle", f) for f in oracles]
    missing = [f for f in need if not os.path.isfile(os.path.join(AUDIT, f))]
    plan = read_text(os.path.join(AUDIT, "acceptance-plan.md"))
    focus = ["P/T/B/L", "多来源", "撤销", "到期", "策略", "决策计划", "跨对象",
             "绑定", "模式", "自授", "受限父", "跨模式", "strict-hot", "模式≠信任"]
    missing_focus = [m for m in focus if m not in plan]
    case("S1_plan_oracle_and_focus",
         "pass" if not missing and not missing_focus else "fail",
         detail=f"missing={missing} missing_focus={missing_focus}")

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

    probe_dir = os.path.join(M4_DIR, "probes")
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
                    or os.path.isfile(os.path.join(M4_DIR, "port", name))):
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

    code_files = []
    for sub in ("probes", "scripts", "config", "port", "fixtures"):
        d = os.path.join(M4_DIR, sub)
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
        if "M4 切片" not in t and "M4 slice" not in t:
            honesty = False
            why.append(f"{fn}:no_m4_slice_statement")
    case("S5_scope_honesty_statements",
         "pass" if honesty else "fail", detail=f"problems={why}")

    rows = parse_config()
    missing_probes = []
    for row in rows:
        src = os.path.join(M4_DIR, row["source"])
        if not os.path.isfile(src):
            missing_probes.append(row["id"])
    case("S6_configured_probes_present",
         "pass" if rows and not missing_probes else ("blocked" if missing_probes else "fail"),
         expected=1, checked=1 if rows and not missing_probes else 0,
         detail=f"configured={len(rows)} missing={missing_probes}")

    report = os.path.join(ROOT, "audit", "implementation", "v111-m4-contract-report.md")
    review = os.path.join(ROOT, "audit", "implementation", "v111-m4-contract-review.md")
    m4_markers = 0
    for h in hdrs:
        t = read_text(h)
        for kw in ("lvmps_kernel_auth_model_ops_v1", "lvmps_mode_ops_v1",
                   "lvmps_binding_encode", "lvmps_auth_m4_v1",
                   "lv_binding_record", "lv_mode_service_ops"):
            if kw in t:
                m4_markers += 1
    if os.path.isfile(report) and os.path.isfile(review) and m4_markers >= 5:
        case("S7_m4_contract_on_disk", "pass",
             detail=f"contract_report=yes review=yes m4_markers={m4_markers}")
    else:
        case("S7_m4_contract_on_disk", "blocked", expected=1, checked=0,
             detail=f"report={os.path.isfile(report)} review={os.path.isfile(review)} m4_markers={m4_markers}")

    pat2 = re.compile(r'fault_(delete|clear|remove|suppress|truncate|erase|reset|purge)|delete_fault|clear_fault|suppress_fault', re.I)
    bad_fault = []
    for h in hdrs:
        t = read_text(h)
        if pat2.search(t):
            bad_fault.append(os.path.relpath(h, ROOT))
    case("S8_fault_facts_no_delete_api",
         "pass" if hdrs and not bad_fault else "fail",
         detail=f"headers={len(hdrs)} delete_api_hits={bad_fault[:6]}")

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

    bad_oracle = []
    for f in oracles:
        t = read_text(os.path.join(AUDIT, "oracle", f))
        if not t:
            bad_oracle.append(f + ":missing")
            continue
        if "D13" not in t or ("T5" not in t and "MPS" not in t):
            bad_oracle.append(f + ":no_primary_source")
        for bad in ("expected.json", "m4-auth-report", "m4-modes-report", "实现预期表"):
            for line in t.splitlines():
                if bad in line and ("不" not in line and "未" not in line and "非" not in line):
                    bad_oracle.append(f + ":" + bad)
                    break
    case("S10_oracle_provenance", "pass" if not bad_oracle else "fail",
         detail=f"oracles={len(oracles)} problems={bad_oracle[:8]}")

    auth_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "auth.h"))
    modes_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "modes.h"))
    binding_h = read_text(os.path.join(ROOT, "include", "lvmps", "kernel", "binding.h"))
    pauth_h = read_text(os.path.join(ROOT, "include", "lvmps", "plugin", "auth.h"))
    surface = {
        "kernel_model_ops": "lvmps_kernel_auth_model_ops_v1" in auth_h,
        "mode_ops": "lvmps_mode_ops_v1" in modes_h,
        "binding_helpers": all(s in binding_h for s in (
            "lvmps_binding_content_hash", "lvmps_binding_encode",
            "lvmps_binding_decode", "lvmps_binding_validate")),
        "user_m4_ops": "lvmps_auth_m4_v1" in pauth_h and "lv_auth_m4_ops" in pauth_h,
        "m4_caps": "LV_AUTH_M4_CAP_MODE_GRANT" in pauth_h and "LV_AUTH_M4_CAP_CROSS_OBJECT" in pauth_h,
    }
    m1_compat = ("#define LVMPS_KERNEL_AUTH_API_VERSION 1u" in auth_h
                 and "#define LVMPS_AUTH_API_VERSION 1u" in pauth_h
                 and '#define LVMPS_KERNEL_AUTH_OPS_SYMBOL "lvmps_kernel_auth_ops_v1"' in auth_h
                 and '#define LVMPS_AUTH_SYMBOL "lvmps_auth_v1"' in pauth_h)
    case("S11_m4_surface_and_m1_compat",
         "pass" if all(surface.values()) and m1_compat else "fail",
         detail=f"surface={surface} m1_compat={m1_compat}")

    # Mode != trust: no non-comment field/API names trusted/isolated in M4 headers.
    trust_hits = []
    for name, text in (("modes.h", modes_h), ("binding.h", binding_h), ("auth.h", auth_h)):
        body = strip_comments(text)
        for mm in re.finditer(r'\b(is_trusted|trusted|isolated|isolation_mode|trust_level)\b', body):
            trust_hits.append((name, mm.group(0)))
    case("S12_mode_not_trust_no_trust_field",
         "pass" if not trust_hits else "fail",
         detail=f"trust_field_hits={trust_hits[:8]}")

    return C.finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

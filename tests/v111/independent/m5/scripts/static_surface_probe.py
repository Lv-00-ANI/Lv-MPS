#!/usr/bin/env python3
"""M5-P06 static surface / independence / scope-honesty probe (independent)."""
import argparse
import glob
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M5_INDEP = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(M5_INDEP, "..", "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m5v_common as C  # noqa: E402

AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M5")
PROBES = os.path.join(M5_INDEP, "probes")

STANDARD_INCLUDES = {
    "stdio.h", "stdlib.h", "string.h", "stdint.h", "stddef.h", "stdbool.h", "stdarg.h",
    "ctype.h", "errno.h", "limits.h", "unistd.h", "fcntl.h", "dirent.h", "signal.h",
    "pthread.h", "sys/stat.h", "sys/types.h", "sys/wait.h", "time.h", "dlfcn.h",
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="planning")
    args = ap.parse_args()
    probe = "M5-P06"
    cases = []

    def chk(name, ok, detail=""):
        cases.append({"probe": probe, "case": name, "status": "pass" if ok else "fail",
                      "expected": 1, "checked": 1, "detail": detail})
        C.emit(probe, name, ok, detail)

    srcs = sorted(glob.glob(os.path.join(PROBES, "*.c")) + glob.glob(os.path.join(PROBES, "*.h")))
    chk("static.probe_sources_present", len(srcs) >= 16, f"{len(srcs)} sources")
    blob = ""
    for p in srcs:
        try:
            with open(p, encoding="utf-8", errors="replace") as f:
                blob += f.read() + "\n"
        except OSError:
            pass
    includes = re.findall(r"^\s*#\s*include\s*([<\"])([^>\"]+)[>\"]", blob, re.M)
    bad_inc = []
    for kind, name in includes:
        if name.startswith("m5_") or name in STANDARD_INCLUDES:
            continue
        if kind == "<" and name.startswith("lvmps/"):
            continue
        bad_inc.append(name)
    chk("static.includes_public_or_local_only", not bad_inc, ",".join(sorted(set(bad_inc))))
    forbidden = ["expected.json", "src/v111", "src/runtime", "tests/v111/unit",
                 "tests/v111/negative", "tests/v111/adversarial", "tests/negative",
                 "tests/unit", "/mnt/c/", "lvmps_internal", "lvmps_deps_service_create"]
    hits = [t for t in forbidden if t in blob]
    chk("static.no_implementation_or_old_evidence_reference", not hits, ",".join(hits))
    chk("static.no_network_or_remote_calls", not any(t in blob for t in (
        "socket(", "connect(", "curl ", "wget ", "http://", "https://")),
        "probe sources do not use network")
    chk("static.no_evidence_write_from_probes",
        ("audit/verification" not in blob) and ("present(" not in blob),
        "probes never write audit evidence directly")

    reg_path = os.path.join(M5_INDEP, "config", "probes.conf")
    rows = []
    with open(reg_path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                rows.append([x.strip() for x in line.split("|")])
    ids = [r[0] for r in rows]
    chk("static.registry_has_all_probes", ids == ["M5-P0%d" % i for i in range(1, 10)],
        ",".join(ids))
    missing_src = [r[3] for r in rows if not os.path.exists(os.path.join(M5_INDEP, r[3]))]
    chk("static.registry_sources_exist", not missing_src, ",".join(missing_src))

    rh = ""
    try:
        with open(os.path.join(ROOT, "include", "lvmps", "kernel", "revocation.h"), encoding="utf-8") as f:
            rh = f.read()
    except OSError:
        pass
    rblock = rh[rh.find("typedef struct lv_revocation_ops"):]
    rops = re.findall(r"\(\*([a-z_0-9]+)\)", rblock)
    bad_rops = [n for n in rops if any(t in n for t in (
        "delete", "clear", "truncate", "suppress", "force", "allow", "bypass"))]
    chk("static.revocation_ops_no_delete_or_allow_surface", not bad_rops, ",".join(bad_rops))
    chk("static.revocation_policy_has_no_unsafe_option",
        "cross-domain in-bound inverse" in rh and "no option to skip without" in rh and
        "This is the ONLY scope that" in rh and "uses the independent-undo optimization" in rh,
        "no cross-domain in-bound inverse / no evidence-free skip option in policy contract")
    chk("static.revocation_unknown_never_completes",
        "Unknown is never completion" in rh and "complete=1 only then" in rh and
        "never re-executes verified" in rh,
        "unknown not completion; complete gate; resume no re-execution")

    ph = ""
    try:
        with open(os.path.join(ROOT, "include", "lvmps", "plugin", "dependencies.h"), encoding="utf-8") as f:
            ph = f.read()
    except OSError:
        pass
    pblock = ph[ph.find("typedef struct lv_compensation_ops"):ph.find("typedef struct lv_dependencies_desc")]
    pops = re.findall(r"\(\*([a-z_0-9]+)\)", pblock)
    bad_pops = [n for n in pops if any(t in n for t in ("delete", "allow", "exempt", "force"))]
    chk("static.compensation_abi_no_allow_or_delete_outcome",
        not bad_pops and "never return an allow/exempt outcome" in ph and
        "LV_COMPENSATION_OUTCOME_REFUSED" in ph,
        ",".join(bad_pops))
    chk("static.dependency_extension_not_privilege",
        "all declarations are untrusted claims, never" in ph and
        "absence means no dependency" in ph,
        "extension declarations are untrusted; absent symbol fails closed")

    dh = ""
    for hf in ("deps.h", "views.h"):
        try:
            with open(os.path.join(ROOT, "include", "lvmps", "kernel", hf), encoding="utf-8") as f:
                dh += f.read()
        except OSError:
            pass
    chk("static.deps_realm_mandatory_no_bare_name",
        "no bare-name" in dh and "never falls back to another realm" in dh,
        "realm mandatory; no bare-name fallback in views.h/deps.h")

    oracle_files = sorted(glob.glob(os.path.join(AUDIT, "oracle", "*.md")))
    chk("static.oracle_documents_present", len(oracle_files) >= 6, f"{len(oracle_files)} oracle docs")
    ob = ""
    for p in oracle_files:
        with open(p, encoding="utf-8", errors="replace") as f:
            ob += f.read() + "\n"
    need_mps = ["MPS-03", "MPS-09", "MPS-10", "MPS-36", "MPS-37", "MPS-38"]
    missing_mps = [m for m in need_mps if m not in ob]
    chk("static.oracle_maps_all_required_mps", not missing_mps, ",".join(missing_mps))
    need_docs = ["README.md", "acceptance-plan.md", "report.md", "dependency-registry.md",
                 "evidence-template.md"]
    missing_docs = [d for d in need_docs if not os.path.exists(os.path.join(AUDIT, d))]
    chk("static.audit_docs_present", not missing_docs, ",".join(missing_docs))
    doc_blob = ""
    for d in need_docs:
        p = os.path.join(AUDIT, d)
        if os.path.exists(p):
            with open(p, encoding="utf-8", errors="replace") as f:
                doc_blob += f.read() + "\n"
    chk("static.scope_honesty_no_full_mps_claim",
        "不关闭任何 MPS 整项" in doc_blob and "不宣称生产可用" in doc_blob,
        "docs state slice-only scope; no whole-MPS/G-gate closure")
    need_terms = ("域隔离", "两索引", "retiring", "独立性", "共享写", "跨域",
                  "四栏", "未知", "resume", "宿主", "稳定代理", "环")
    chk("static.plan_covers_required_surfaces",
        all(t in doc_blob for t in need_terms),
        "plan covers M5 required surfaces")

    runner_src = ""
    try:
        with open(os.path.join(SCRIPT_DIR, "run_all.py"), encoding="utf-8") as f:
            runner_src = f.read()
    except OSError:
        pass
    chk("static.runner_no_destructive_evidence_ops",
        not any(t in runner_src for t in ("rmtree", "os.remove(", "os.unlink(")),
        "runner never deletes evidence")
    chk("static.runner_never_executes_impl_tests",
        "tests/v111/unit" not in runner_src and "tests/negative" not in runner_src and
        "expected.json" not in runner_src,
        "runner only executes M5 probes")
    chk("static.runner_private_build_scratch",
        "/var/tmp/lv-mps-m5v" in runner_src and "v111-build" in runner_src,
        "private BUILD under /var/tmp")
    chk("static.runner_passes_deps_plugin",
        "M5_DEPS_PLUGIN" in runner_src and "kplug_deps.so" in runner_src,
        "deps probes get the private-build kplug_deps.so path")

    return C.finish(probe, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

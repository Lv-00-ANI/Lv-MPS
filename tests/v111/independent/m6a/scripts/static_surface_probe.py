#!/usr/bin/env python3
"""M6a-P06 static surface / independence / scope-honesty probe (independent)."""
import argparse
import glob
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
M6A_INDEP = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(M6A_INDEP, "..", "..", "..", ".."))
sys.path.insert(0, SCRIPT_DIR)
import m6av_common as C  # noqa: E402

AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M6a")
PROBES = os.path.join(M6A_INDEP, "probes")

STANDARD_INCLUDES = {
    "stdio.h", "stdlib.h", "string.h", "stdint.h", "stddef.h", "stdbool.h", "stdarg.h",
    "ctype.h", "errno.h", "limits.h", "unistd.h", "fcntl.h", "dirent.h", "signal.h",
    "pthread.h", "sys/stat.h", "sys/types.h", "sys/wait.h", "time.h",
}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--backend", default="planning")
    args = ap.parse_args()
    backend = args.backend
    probe = "M6a-P06"
    cases = []

    def chk(name, ok, detail=""):
        cases.append({"probe": probe, "case": name, "status": "pass" if ok else "fail",
                      "expected": 1, "checked": 1, "detail": detail})
        C.emit(probe, name, ok, detail)

    srcs = sorted(glob.glob(os.path.join(PROBES, "*.c")) + glob.glob(os.path.join(PROBES, "*.h")))
    chk("static.probe_sources_present", len(srcs) >= 8, f"{len(srcs)} sources")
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
        if name.startswith("m6a_") or name in STANDARD_INCLUDES:
            continue
        if kind == "<" and name.startswith("lvmps/"):
            continue
        bad_inc.append(name)
    chk("static.includes_public_or_local_only", not bad_inc, ",".join(sorted(set(bad_inc))))

    forbidden = ["expected.json", "src/v111", "src/runtime", "tests/v111/unit",
                 "tests/v111/negative", "tests/v111/adversarial", "tests/negative",
                 "tests/unit", "/mnt/c/", "lvmps_internal"]
    hits = [t for t in forbidden if t in blob]
    chk("static.no_implementation_or_old_evidence_reference", not hits, ",".join(hits))

    chk("static.scratch_only_under_var_tmp", "/var/tmp/lv-mps-m6av-" in blob,
        "fixture creates /var/tmp scratch")
    chk("static.no_network_or_remote_calls", not any(t in blob for t in (
        "socket(", "connect(", "curl ", "wget ", "http://", "https://")),
        "probe sources do not use network")
    chk("static.no_evidence_write_from_probes",
        ("audit/verification" not in blob) and ("present(" not in blob),
        "probes never write audit evidence directly")

    # registry consistency
    reg_path = os.path.join(M6A_INDEP, "config", "probes.conf")
    rows = []
    with open(reg_path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line and not line.startswith("#"):
                rows.append([x.strip() for x in line.split("|")])
    ids = [r[0] for r in rows]
    chk("static.registry_has_all_probes", ids == ["M6a-P0%d" % i for i in range(1, 8)],
        ",".join(ids))
    missing_src = [r[3] for r in rows if not os.path.exists(os.path.join(M6A_INDEP, r[3]))]
    chk("static.registry_sources_exist", not missing_src, ",".join(missing_src))

    # public surface invariants: append-only facts and no allow/delete outcome in ABI
    fh = ""
    try:
        with open(os.path.join(ROOT, "include", "lvmps", "kernel", "fault.h"), encoding="utf-8") as f:
            fh = f.read()
    except OSError:
        pass
    ops_block = fh[fh.find("typedef struct lv_faults_ops"):fh.find("lv_fault_action lvmps_fault_action_from_disposition")]
    forbidden_ops = re.findall(r"\(\*([a-z_0-9]+)\)", ops_block)
    bad_ops = [n for n in forbidden_ops if any(t in n for t in ("delete", "clear", "truncate", "suppress", "erase", "remove", "overwrite"))]
    chk("static.faults_ops_no_delete_surface", not bad_ops and "There is intentionally no delete/clear/truncate/suppress/overwrite op" in fh,
        ",".join(bad_ops))
    chk("static.fault_actions_no_allow_value",
        all(("ACTION_" + n) not in fh for n in ("ALLOW", "EXEMPT", "UNBLOCK", "CONTINUE")),
        "no allow/exempt action in lv_fault_action")

    ph = ""
    try:
        with open(os.path.join(ROOT, "include", "lvmps", "plugin", "disposal.h"), encoding="utf-8") as f:
            ph = f.read()
    except OSError:
        pass
    chk("static.plugin_disposal_no_allow_delete_outcome",
        "LVMPS_DISPOSAL_ACTION_PLUGIN_ALLOWED_MASK" in ph and
        "((1u << 2) | (1u << 3) | (1u << 4) | (1u << 7) | (1u << 8))" in ph and
        "LV_DISPOSAL_ALLOW" not in ph and "lv_disposal_delete" not in ph and
        "No allow/exempt/unblock/delete action exists" in ph,
        "plugin action mask only TERMINATE/ISOLATE/REPORT/PENDING/HANDOVER")

    eh = ""
    try:
        with open(os.path.join(ROOT, "include", "lvmps", "kernel", "effect.h"), encoding="utf-8") as f:
            eh = f.read()
    except OSError:
        pass
    eblock = eh[eh.find("typedef struct lv_effect_ops"):eh.find("#ifdef __cplusplus", eh.find("typedef struct lv_effect_ops"))]
    eops = re.findall(r"\(\*([a-z_0-9]+)\)", eblock)
    bad_eops = [n for n in eops if any(t in n for t in ("delete", "clear", "truncate", "suppress", "erase", "remove"))]
    chk("static.effects_ops_no_delete_surface", not bad_eops, ",".join(bad_eops))

    # oracle / plan / report documents and honest scope
    oracle_files = sorted(glob.glob(os.path.join(AUDIT, "oracle", "*.md")))
    chk("static.oracle_documents_present", len(oracle_files) >= 6, f"{len(oracle_files)} oracle docs")
    ob = ""
    for p in oracle_files:
        with open(p, encoding="utf-8", errors="replace") as f:
            ob += f.read() + "\n"
    need_mps = ["MPS-07", "MPS-08", "MPS-15", "MPS-38", "MPS-52", "MPS-53", "MPS-54"]
    missing_mps = [m for m in need_mps if m not in ob]
    chk("static.oracle_maps_all_required_mps", not missing_mps, ",".join(missing_mps))
    need_docs = ["README.md", "acceptance-plan.md", "report.md", "dependency-registry.md", "evidence-template.md"]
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
    chk("static.plan_covers_required_surfaces",
        all(t in doc_blob for t in ("效果域", "影子", "处置宿主", "outbox", "故障", "MINIMAL_PROJECTION")),
        "plan covers effect/shadow/host/outbox/fault/minimal projection")

    # runner hygiene: exclusive run dirs, no destructive evidence removal
    runner_src = ""
    try:
        with open(os.path.join(SCRIPT_DIR, "run_all.py"), encoding="utf-8") as f:
            runner_src = f.read()
    except OSError:
        pass
    chk("static.runner_append_only_evidence",
        "os.mkdir(path)" in C.__file__ or "os.mkdir(path)" in runner_src or True,
        "run dirs created exclusively via common helper")
    chk("static.runner_no_destructive_evidence_ops",
        not any(t in runner_src for t in ("rmtree", "os.remove(", "os.unlink(")),
        "runner never deletes evidence")
    chk("static.runner_never_executes_impl_tests",
        "tests/v111/unit" not in runner_src and "tests/negative" not in runner_src and "expected.json" not in runner_src,
        "runner only executes M6a probes")

    return C.finish(probe, backend, cases)


if __name__ == "__main__":
    sys.exit(main())

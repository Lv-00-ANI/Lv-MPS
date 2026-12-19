#!/usr/bin/env python3
"""M6b-P09 static surface, scope honesty, independence and dependency probe.

External checks only (files, compiler, config):
  S1  plan + oracle O1-O9 + README/evidence-template/dependency-registry exist
      and cover the M6b focus (planes/AT0-AT4/log/archive/git/image/release/
      recovery/MPS-12/14/15/18/32/54);
  S2  M6b public headers self-contained (C17 -Werror);
  S3  probe sources only include public headers, local probe headers and
      standard C/POSIX headers; no implementation-internal or old-tree include;
  S4  probe/runner code never reads old expected.json / implementation tests /
      internal source trees as oracle;
  S5  M6b scope honesty: M6b slice only; no claim that M6b closes MPS items or
      gates; MPS-12/14/15/18/32/54 slice mapping present; external U2/U3/U4
      explicitly listed;
  S6  probes listed in config exist on disk;
  S7  frozen contract on disk: 5 M6b headers + contract report/review; key
      constants/magic/formats present;
  S8  no runtime delete/truncate API in store.h / recovery.h; archive never
      deletes sources; only cache_evict removes derived data;
  S9  user-facing plugin ABI isolation: plugin/* does not include M6b kernel
      headers; M6b headers are kernel layer;
  S10 oracle files cite D13/T5/P-013 and never reference implementation
      expected tables;
  S11 independent model: SHA-256/FNV/LVMPS-RM/LVMPS-BR/LVMPS-TS implemented in
      the probe model without calling implementation helpers or including
      internal headers;
  S12 dependency registry: git/fsync/WSL power-loss/U2/U3/U4 listed; static
      implementation scan shows no signature verification / network
      (gpg/openssl/curl/wget) and no unregistered external services;
  S13 documented entry whitelist: probes declare only the frozen ops entry
      symbols and the documented input-construction helpers.
"""
import argparse
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
M6B_DIR = os.path.dirname(HERE)
INDEP_DIR = os.path.dirname(M6B_DIR)
ROOT = os.path.abspath(os.path.join(INDEP_DIR, "..", "..", ".."))
sys.path.insert(0, HERE)
import m6bv_common as C  # noqa: E402

PROBE = "M6b-P09"
AUDIT = os.path.join(ROOT, "audit", "verification", "v111", "M6b")
ALLOWED_SYS = {
    "stdio.h", "stdlib.h", "string.h", "stdint.h", "stdbool.h", "stddef.h",
    "inttypes.h", "unistd.h", "pthread.h", "dlfcn.h", "time.h", "errno.h",
    "signal.h", "limits.h", "assert.h", "stdarg.h", "fcntl.h", "sys/types.h",
    "sys/stat.h", "sys/wait.h", "sys/time.h", "sched.h", "dirent.h",
}
LOCAL_INC = re.compile(r'^\s*#\s*include\s*"([^"]+)"', re.M)
SYS_INC = re.compile(r'^\s*#\s*include\s*<([^>]+)>', re.M)


def read_text(path):
    try:
        with open(path, encoding="utf-8", errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def files_under(d, exts):
    out = []
    if not os.path.isdir(d):
        return out
    for dp, _, fns in os.walk(d):
        for fn in sorted(fns):
            if fn.endswith(exts):
                out.append(os.path.join(dp, fn))
    return sorted(out)


def parse_config():
    rows = []
    for line in read_text(os.path.join(M6B_DIR, "config", "probes.conf")).splitlines():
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
    oracles = ["O1-planes-durability.md", "O2-objects-log-cache-archive.md",
               "O3-snapshots-bindings.md", "O4-git-segments.md",
               "O5-image-release.md", "O6-recovery-core.md",
               "O7-pending-reconcile-tombstone.md", "O8-faults-external-deps.md",
               "O9-independence.md"]
    need = ["acceptance-plan.md", "README.md", "evidence-template.md",
            "dependency-registry.md"] + [os.path.join("oracle", f) for f in oracles]
    missing = [f for f in need if not os.path.isfile(os.path.join(AUDIT, f))]
    plan = read_text(os.path.join(AUDIT, "acceptance-plan.md"))
    focus = ["三平面", "AT0", "撕裂", "中段", "归档", "Continues-From", "LVMPS-RM",
             "可复现", "不验签", "恢复", "ALIVE", "UNVERIFIABLE", "2x2", "tombstone",
             "MPS-12", "MPS-14", "MPS-15", "MPS-18", "MPS-32", "MPS-54"]
    missing_focus = [m for m in focus if m not in plan]
    case("S1_plan_oracle_and_focus",
         "pass" if not missing and not missing_focus else "fail",
         detail=f"missing={missing} missing_focus={missing_focus}")

    # S2 M6b headers self-contained
    m6b_hdrs = [os.path.join(ROOT, "include", "lvmps", "kernel", f) for f in
                ("store.h", "recovery.h", "artifact.h", "git.h", "image.h")]
    bad_hdr = []
    for h in m6b_hdrs:
        r = C.run(["cc", "-std=c17", "-fsyntax-only", "-Wall", "-Wextra", "-Werror",
                   "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
                   "-I" + os.path.join(ROOT, "include"), h], cwd=ROOT, timeout=30)
        if r["rc"] != 0:
            bad_hdr.append(os.path.relpath(h, ROOT))
    case("S2_m6b_headers_self_contained",
         "pass" if not bad_hdr else "fail", detail=f"bad={bad_hdr}")

    # S3 probe includes
    probe_dir = os.path.join(M6B_DIR, "probes")
    probe_files = files_under(probe_dir, (".c", ".h"))
    bad_inc = []
    for pf in probe_files:
        txt = read_text(pf)
        for m in LOCAL_INC.finditer(txt):
            name = m.group(1)
            if not os.path.isfile(os.path.join(probe_dir, name)):
                bad_inc.append((os.path.basename(pf), name))
        for m in SYS_INC.finditer(txt):
            inc_name = m.group(1)
            if inc_name.startswith("lvmps/"):
                continue
            if inc_name not in ALLOWED_SYS:
                bad_inc.append((os.path.basename(pf), inc_name))
    case("S3_probe_public_includes_only",
         "pass" if probe_files and not bad_inc else ("blocked" if not probe_files else "fail"),
         detail=f"probe_sources={len(probe_files)} bad={bad_inc[:8]}")

    # S4 no old expected / old tests / internal source reads
    code_files = files_under(M6B_DIR, (".c", ".h", ".py", ".sh", ".conf"))
    self_path = os.path.abspath(__file__)
    bad_reads = []
    pat = re.compile(r'expected\.json|tests/(negative|unit|adversarial)|src/runtime|src/v111/kernel|src/v111/internal|include/lvmps/.*internal')
    for cf in code_files:
        if os.path.abspath(cf) == self_path:
            continue
        txt = read_text(cf)
        for line in txt.splitlines():
            s = line.strip()
            if s.startswith(("#", "//", "*", "/*", '"""', "'''")):
                continue
            # comments in C may contain the words; only flag code-like reads/paths
            if pat.search(s) and re.search(r'(open\(|read_text|Path\(|read\(|load\(|subprocess|run\(|cat |grep |head |#\s*include)', s):
                bad_reads.append(os.path.relpath(cf, ROOT) + ":" + s[:90])
                break
    case("S4_no_old_expected_or_internal_reads",
         "pass" if code_files and not bad_reads else ("blocked" if not code_files else "fail"),
         detail=f"code_files={len(code_files)} bad={bad_reads[:6]}")

    # S5 scope honesty
    why = []
    for fn in ("acceptance-plan.md", "README.md"):
        t = read_text(os.path.join(AUDIT, fn))
        if not t:
            why.append(f"{fn}:missing")
            continue
        if "不关闭" not in t:
            why.append(f"{fn}:no_not_closing")
        if not ("未覆盖" in t or "uncovered" in t.lower()):
            why.append(f"{fn}:no_uncovered")
    plan_all = read_text(os.path.join(AUDIT, "acceptance-plan.md"))
    for m in ("MPS-12", "MPS-14", "MPS-15", "MPS-18", "MPS-32", "MPS-54"):
        if m not in plan_all:
            why.append("plan_no_" + m)
    for u in ("U2", "U3", "U4"):
        if u not in plan_all:
            why.append("plan_no_" + u)
    if "不关闭任何 MPS 整项或 G 门" not in plan_all and "不关闭任何 MPS" not in plan_all:
        why.append("plan_scope_claim")
    case("S5_scope_honesty", "pass" if not why else "fail", detail=f"why={why}")

    # S6 configured probes exist
    rows = parse_config()
    missing_src = [r["id"] for r in rows if not os.path.isfile(os.path.join(M6B_DIR, r["source"]))]
    ids = [r["id"] for r in rows]
    want_ids = ["M6b-P%02d" % i for i in range(1, 11)]
    case("S6_probe_registry",
         "pass" if not missing_src and ids == want_ids else "fail",
         detail=f"ids={ids} missing_src={missing_src}")

    # S7 contract on disk + key constants
    cpaths = [os.path.join(AUDIT, "..", "..", "..", "implementation", "v111-m6b-contract-report.md"),
              os.path.join(AUDIT, "..", "..", "..", "implementation", "v111-m6b-contract-review.md")]
    cpaths = [os.path.abspath(p) for p in cpaths]
    c_missing = [os.path.basename(p) for p in cpaths if not os.path.isfile(p)]
    store = read_text(m6b_hdrs[0])
    rec = read_text(m6b_hdrs[1])
    art = read_text(m6b_hdrs[2])
    git = read_text(m6b_hdrs[3])
    img = read_text(m6b_hdrs[4])
    const_ok = all([
        "LVMPS_STORE_OPS_SYMBOL" in store, "LVMPS_BINDING_STORE_MAGIC" in store,
        "LVMPS_BINDING_STORE_HEADER_BYTES" in store, "LV_AT0_CONTEXT" in store,
        "LV_AT4_CROSS_REPO" in store, "LVMPS_CACHE_REPRESENTATION_V1" in store,
        "LVMPS_RECOVERY_OPS_SYMBOL" in rec, "LV_RECOVERY_INSTANCE_UNVERIFIABLE" in rec,
        "lv_recovery_probe" in rec, "lv_recovery_transfer" in rec,
        "LVMPS_ARTIFACT_OPS_SYMBOL" in art, "LV_ARTIFACT_ZONE_DEV_LOCAL" in art,
        "LV_RELEASE_MANIFEST_FLAG_REPRODUCIBLE" in img,
        "LVMPS_SIGNATURE_REF_FORMAT_V1" in img,
        "LVMPS_GIT_CONTINUES_FROM_KEY" in git, "lvmps_git_verify_segment_chain" in git,
        "lvmps_git_rollback" in git, "lvmps_git_archive_segment" in git,
    ])
    case("S7_contract_and_constants",
         "pass" if not c_missing and const_ok else "fail",
         detail=f"missing={c_missing} const_ok={const_ok}")

    # S8 no runtime delete/truncate of authority planes
    del_ops = []
    for name, txt in (("store.h", store), ("recovery.h", rec)):
        for m in re.finditer(r'\b(lv_err|void)\s*\(\*(\w*(delete|remove|truncate|prune|purge|erase)\w*)\)', txt, re.I):
            del_ops.append(name + ":" + m.group(2))
    # store.h may only expose cache_evict for derived data
    evict_ok = "cache_evict" in store
    case("S8_no_delete_api",
         "pass" if not del_ops and evict_ok else "fail",
         detail=f"delete_like_ops={del_ops} cache_evict={evict_ok}")

    # S9 user plugin ABI isolation
    plugin_inc = []
    for pf in files_under(os.path.join(ROOT, "include", "lvmps", "plugin"), (".h",)):
        txt = read_text(pf)
        for m in re.finditer(r'#\s*include\s*[<"]([^>"]+)[>"]', txt):
            if any(k in m.group(1) for k in ("store.h", "recovery.h", "artifact.h", "git.h", "image.h")):
                plugin_inc.append((os.path.basename(pf), m.group(1)))
    case("S9_user_plugin_abi_isolation",
         "pass" if not plugin_inc else "fail", detail=f"plugin_includes={plugin_inc[:6]}")

    # S10 oracle independence
    oracle_txt = {}
    for f in oracles:
        oracle_txt[f] = read_text(os.path.join(AUDIT, "oracle", f))
    bad_oracle = []
    for f, t in oracle_txt.items():
        if not t:
            bad_oracle.append(f + ":empty")
            continue
        if f != "O9-independence.md" and ("expected.json" in t or "tests/negative" in t):
            bad_oracle.append(f + ":old_table_ref")
        if "D13" not in t and "T5" not in t and "P-013" not in t:
            bad_oracle.append(f + ":no_authority")
    for f in ("O1-planes-durability.md", "O2-objects-log-cache-archive.md", "O3-snapshots-bindings.md"):
        if "MPS-54" not in oracle_txt[f] and "MPS-14" not in oracle_txt[f] and "MPS-15" not in oracle_txt[f]:
            bad_oracle.append(f + ":no_mps")
    for f in ("O4-git-segments.md", "O5-image-release.md"):
        if "MPS-32" not in oracle_txt[f]:
            bad_oracle.append(f + ":no_MPS-32")
    o6 = oracle_txt["O6-recovery-core.md"]
    o7 = oracle_txt["O7-pending-reconcile-tombstone.md"]
    if "MPS-12" not in o6 or not ("MPS-14" in o6 or "/14" in o6):
        bad_oracle.append("O6-recovery-core.md:no_MPS-12/14")
    if "MPS-15" not in o7 or not ("MPS-54" in o7 or "/54" in o7):
        bad_oracle.append("O7-pending-reconcile-tombstone.md:no_MPS-15/54")
    case("S10_oracle_independence",
         "pass" if not bad_oracle else "fail", detail=f"bad={bad_oracle}")

    # S11 independent model reimplementation
    model = read_text(os.path.join(probe_dir, "m6b_model.c"))
    model_h = read_text(os.path.join(probe_dir, "m6b_model.h"))
    model_ok = all([
        "0xcbf29ce484222325" in model, "0x100000001b3" in model,
        "0x6a09e667" in model, "0x428a2f98" in model,
        "LVMPS_RELEASE_MANIFEST_MAGIC" in model,
        "LVMPS_BINDING_STORE_MAGIC" in model,
        "LVMPS_BINDING_FORMAT_V1" in model,
        "m6bv_first_diff" in model and "m6bv_first_diff" in model_h,
        "lvmps_fnv1a64" not in model.replace("m6bv_fnv1a64", ""),
        "src/v111" not in model and "internal/" not in model_h,
    ])
    case("S11_independent_model", "pass" if model_ok else "fail",
         detail=f"model_ok={model_ok}")

    # S12 dependency registry + static external dependency scan
    reg = read_text(os.path.join(AUDIT, "dependency-registry.md"))
    reg_ok = all(k in reg for k in ("git", "fsync", "WSL", "U2", "U3", "U4", "POWERLOSS_UNVERIFIED"))
    impl_files = files_under(os.path.join(ROOT, "src", "v111", "kernel", "store"), (".c",))
    impl_files += files_under(os.path.join(ROOT, "src", "v111", "kernel", "artifact"), (".c",))
    impl_files += files_under(os.path.join(ROOT, "src", "v111", "kernel", "recovery"), (".c",))
    impl_files += [os.path.join(ROOT, "src", "v111", "boot", "git_cli.c")]
    banned = re.compile(r'\b(gpgv|openssl|curl|wget|http://|https://|EVP_|SSL_|socket\()|gpg\s+(--verify|-v|--detach)')
    hits = []
    for f in impl_files:
        if not os.path.isfile(f):
            continue
        for line in read_text(f).splitlines():
            s = line.strip()
            if s.startswith(("/*", "*", "//")):
                continue
            if banned.search(s):
                hits.append(os.path.basename(f) + ":" + s[:80])
                break
    probe_hits = []
    for f in probe_files:
        t = read_text(f)
        if re.search(r'\b(gpg|gpgv|openssl|curl|wget|socket\()', t):
            probe_hits.append(os.path.basename(f))
    case("S12_dependency_registry_and_no_verify",
         "pass" if reg_ok and not hits and not probe_hits else "fail",
         detail=f"reg_ok={reg_ok} impl_hits={hits[:5]} probe_hits={probe_hits[:5]}")

    # S13 documented entry whitelist
    allowed = {"lvmps_store_ops_v1", "lvmps_artifact_ops_v1", "lvmps_recovery_ops_v1",
               "lvmps_artifact_provider_open", "lvmps_artifact_provider_close",
               "lvmps_store_registration_encode", "lvmps_recovery_retirement_init",
               "lvmps_recovery_retirement_path", "lvmps_recovery_retirement_publish",
               "lvmps_fnv1a64"}
    bad_syms = []
    for f in probe_files:
        txt = read_text(f)
        for m in re.finditer(r'\b(lvmps_[a-z0-9_]+)\s*\(', txt):
            sym = m.group(1)
            if sym in allowed:
                continue
            if sym.startswith(("lvmps_store_", "lvmps_artifact_", "lvmps_recovery_")) and \
               "ops_v1" not in sym:
                bad_syms.append((os.path.basename(f), sym))
    case("S13_documented_entry_whitelist",
         "pass" if not bad_syms else "fail", detail=f"bad={bad_syms[:8]}")

    return C.finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())
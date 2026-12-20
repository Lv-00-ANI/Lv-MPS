#!/usr/bin/env python3
"""M0-P07 old-tree isolation probe (external observation).

Builds v1.11 in a fresh custom BUILD and verifies:
  - explicit V111_SRC matches src/v111/**/*.c and the built archive;
  - compile commands only touch src/v111 (no legacy sources);
  - no legacy objects or legacy ABI symbols appear in the v111 library;
  - v111 test/check entries do not use the legacy oracle/runner;
  - legacy src/tests/examples stay untouched by v111 builds;
  - public ABI is declared under include/lvmps only.

Independent oracle: oracle/O6-buildlock-tree.md; P-013 D9; M0 exit criteria.
"""
import argparse
import hashlib
import os
import re
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from m0v_common import emit_case, finish, run  # noqa: E402

PROBE = "M0-P07"

LEGACY_SYMBOL_PREFIXES = (
    "lv_cell_", "lv_slots_", "lv_protocols_", "lv_boot_", "lv_handover_",
    "lv_runtime_", "lv_outbox_", "lv_recovery_", "lv_load", "lv_host_",
    "lv_store_", "lv_fs_", "lv_manifest_", "lv_registry_", "lv_pool_",
    "lv_effect_", "lv_journal_", "lv_sync_",
)


def hash_tree(paths, root):
    h = hashlib.sha256()
    for rel in paths:
        base = os.path.join(root, rel)
        if os.path.isfile(base):
            h.update(rel.encode())
            with open(base, "rb") as f:
                h.update(f.read())
        elif os.path.isdir(base):
            for dp, dns, fns in os.walk(base):
                dns.sort()
                for fn in sorted(fns):
                    p = os.path.join(dp, fn)
                    rp = os.path.relpath(p, root)
                    h.update(rp.encode())
                    with open(p, "rb") as f:
                        h.update(f.read())
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo-root", default=os.getcwd())
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m0v")
    ap.add_argument("--backend", default="external-process")
    args = ap.parse_args()
    root = os.path.abspath(args.repo_root)
    os.makedirs(args.build_root, exist_ok=True)
    cases = []
    mf_path = os.path.join(root, "Makefile")
    try:
        mf = open(mf_path, "r", encoding="utf-8", errors="replace").read()
    except OSError as ex:
        emit_case(PROBE, "T0_makefile_present", "blocked", 1, 0, str(ex))
        return finish(PROBE, args.backend, [{"status": "blocked", "expected": 1, "checked": 0}])

    def case(name, ok, detail, blocked=False):
        st = "blocked" if blocked else ("pass" if ok else "fail")
        cases.append({"case": name, "status": st, "expected": 1, "checked": 0 if blocked else 1})
        emit_case(PROBE, name, st, 1, 0 if blocked else 1, detail)

    # T1: v111 targets present; source discovery is restricted to src/v111
    # (task-11: auto-discovery `find src/v111` is allowed; a broad src wildcard
    # or legacy reuse is not).
    has_targets = all(t in mf for t in ("v111-build:", "v111-check:", "v111:", "V111_SRC", "V111_LIB",
                                        "v111-unit:", "v111-negative:", "v111-adversarial:", "v111-test:"))
    v111_src_line = next((l for l in mf.splitlines() if re.match(r"\s*V111_SRC\s*:?=", l)), "")
    discovery_ok = ("find src/v111" in v111_src_line) or ("wildcard src/v111" in v111_src_line)
    # final4: external CIC is compiled from $(CIC_ROOT)/src/*.c; that is not
    # lv-MPS legacy src/ discovery. Only a broad pattern rooted at the repo's
    # own src/ (bare "src/*.c", "find src ", "wildcard src/*") is forbidden.
    root_src_broad = re.compile(
        r"(?:find\s+(?:\./)?src\s|wildcard\s+(?:\./)?src/\*|(?<![A-Za-z0-9_}/])src/\*\.[ch]|(?<![A-Za-z0-9_}/])src/\*/\.\.)")
    broad_discovery = bool(root_src_broad.search(mf))
    legacy_wild = re.search(r"V111_SRC\s*:?=[^\n]*wildcard\s+src/\*", mf) is not None
    # final4: plugin wrapper sources are deliberately excluded from V111_SRC
    # (built as kplug .so by v111-plugins); discovery must stay restricted to
    # src/v111 and must not read the legacy tree.
    excludes_plugin_wrappers = "! -path 'src/v111/plugins/*'" in v111_src_line
    plugins_wild = re.search(r"V111_PLUGIN_SRC\s*:?=[^\n]*wildcard\s+src/v111/plugins/initial/kplug_\*\.c", mf) is not None
    case("T1_v111_targets_discovery", has_targets and discovery_ok and not broad_discovery and not legacy_wild and excludes_plugin_wrappers and plugins_wild,
         f"targets={has_targets} discovery_line={v111_src_line.strip()[:120]!r} discovery_ok={discovery_ok} broad_legacy_src_discovery={broad_discovery} excludes_plugin_wrappers={excludes_plugin_wrappers} plugins_wild={plugins_wild}")

    # T2: explicit V111_SRC == src/v111/**/*.c; no legacy paths; disjoint from LEGACY_SRC
    listed = run(["make", "-s", "--no-print-directory", "LV_MPS_INTERNAL=1", "_print-v111-src"], cwd=root, timeout=30)
    listed_lines = [l.strip() for l in (listed["stdout"] or "").splitlines() if l.strip()]
    disk_all = []
    disk_plugins = []
    for dp, _, fns in os.walk(os.path.join(root, "src", "v111")):
        for fn in fns:
            if fn.endswith(".c"):
                rel = os.path.relpath(os.path.join(dp, fn), root).replace("\\", "/")
                disk_all.append(rel)
                if rel.startswith("src/v111/plugins/initial/kplug_") and rel.endswith(".c"):
                    disk_plugins.append(rel)
    # final4 Makefile: V111_SRC = find src/v111 -name "*.c" ! -path "src/v111/plugins/*";
    # the 13 kplug_*.c wrappers build as standalone .so via V111_PLUGIN_SRC.
    disk = sorted(p for p in disk_all if not p.startswith("src/v111/plugins/"))
    unaccounted = sorted(set(disk_all) - set(listed_lines) - set(disk_plugins))
    plugin_listed_overlap = sorted(set(listed_lines) & set(disk_plugins))
    list_ok = bool(listed_lines) and listed["rc"] == 0
    only_v111 = all(l.startswith("src/v111/") for l in listed_lines)
    matches_disk = sorted(listed_lines) == disk
    plugins_accounted = len(disk_plugins) >= 7 and not unaccounted and not plugin_listed_overlap
    legacy_src_block = re.search(r"LEGACY_SRC\s*:?=(.*?)(?:\n\w|\n#|\n\n)", mf, re.S)
    legacy_list = re.findall(r"src/[A-Za-z0-9_./-]+\.c", legacy_src_block.group(1)) if legacy_src_block else []
    disjoint = not (set(listed_lines) & set(legacy_list))
    case("T2_v111_src_explicit_matches_disk", list_ok and only_v111 and matches_disk and disjoint and plugins_accounted,
         f"listed={len(listed_lines)} disk_all={len(disk_all)} disk_lib_sources={len(disk)} plugin_wrappers={len(disk_plugins)} only_v111={only_v111} matches_lib_sources={matches_disk} unaccounted={unaccounted} plugin_in_lib={plugin_listed_overlap} disjoint_from_legacy={disjoint}")

    # T6 snapshot of legacy trees before build
    legacy_paths = ["src", "tests/unit", "tests/negative", "tests/adversarial", "examples"]
    before = hash_tree(legacy_paths, root)
    git_before = run(["git", "-C", root, "status", "--porcelain", "--", "src", "tests/unit", "tests/negative", "tests/adversarial", "examples"], timeout=20)
    git_before_txt = (git_before["stdout"] or "").strip()

    # T3: fresh build, compile commands and archive objects
    bdir = tempfile.mkdtemp(prefix="m0v-tree-", dir=args.build_root)
    build = run(["make", "-C", root, f"BUILD={bdir}", "v111-build"], cwd=root, env={"LOCK_SECS": "300"}, timeout=300)
    out = (build["stdout"] or "") + (build["stderr"] or "")
    compiled_srcs = re.findall(r"-c\s+(\S+\.c)", out)
    compile_only_v111 = bool(compiled_srcs) and all(s.startswith("src/v111/") for s in compiled_srcs)
    all_compile_v111 = all(s.startswith("src/v111/") for s in compiled_srcs)
    lib = os.path.join(bdir, "v111", "liblvmps_v111.a")
    expected_objs = sorted(os.path.basename(s).replace(".c", ".o") for s in listed_lines)
    actual_objs = []
    if os.path.exists(lib):
        ar = run(["ar", "t", lib], timeout=20)
        actual_objs = sorted(l.strip() for l in (ar["stdout"] or "").splitlines() if l.strip())
    stray_objs = []
    for dp, _, fns in os.walk(bdir):
        for fn in fns:
            if fn.endswith(".o"):
                rel = os.path.relpath(os.path.join(dp, fn), bdir).replace("\\", "/")
                if not rel.startswith("v111/obj/"):
                    stray_objs.append(rel)
    critical_src = ["src/v111/kernel/host/host.c", "src/v111/kernel/diag/perf_diag.c"]
    critical_in_list = all(s in listed_lines for s in critical_src)
    critical_objs = all(os.path.basename(s).replace(".c", ".o") in actual_objs for s in critical_src)
    t3 = build["rc"] == 0 and compile_only_v111 and actual_objs == expected_objs and not stray_objs and critical_in_list and critical_objs
    case("T3_build_objects_isolated", t3,
         f"build_rc={build['rc']} compile_srcs={len(compiled_srcs)} all_v111={all_compile_v111} objs={len(actual_objs)} expected={len(expected_objs)} stray={stray_objs[:5]} host_perf_discovered={critical_in_list} host_perf_compiled={critical_objs}")

    # T4: symbols
    syms = []
    if os.path.exists(lib):
        nm = run(["nm", "-g", "--defined-only", lib], timeout=20)
        for line in (nm["stdout"] or "").splitlines():
            parts = line.split()
            if len(parts) >= 3:
                syms.append(parts[2])
    legacy_syms = sorted(s for s in syms if any(s.startswith(p) for p in LEGACY_SYMBOL_PREFIXES))
    lvmps_syms = [s for s in syms if s.startswith("lvmps_")]
    case("T4_symbols_no_legacy_abi", bool(lvmps_syms) and not legacy_syms,
         f"defined={len(syms)} lvmps_={len(lvmps_syms)} legacy_prefix_hits={legacy_syms[:8]}")

    # T5: v111 entries avoid legacy runner/expected.json and legacy test globs
    v111_section = "\n".join(l for l in mf.splitlines() if ("v111" in l.lower() or "_v111" in l))
    bad_refs = [p for p in ("scripts/run-tests.py", "tests/negative", "tests/unit", "tests/adversarial", "expected.json") if p in v111_section]
    tests_v111_ok = ("_v111_check" in mf and "contract_check" in mf and "check-headers.sh" in mf and
                     "scripts/run-v111-tests.py" in mf and "tests/v111/unit" in mf)
    case("T5_v111_test_entry_not_legacy", not bad_refs and tests_v111_ok,
         f"v111_section_forbidden_refs={bad_refs} v111_runner_chain={tests_v111_ok}")

    # T8: new public test entries (v111-unit/negative/adversarial/test) all take
    # the build lock through scripts/build-lock.sh run.
    lock_ok = True
    lock_detail = []
    for tgt in ("v111-unit", "v111-negative", "v111-adversarial", "v111-test"):
        m = re.search(rf"^{re.escape(tgt)}:\n((?:\t[^\n]*\n)+)", mf, re.M)
        if not m or "$(LOCK_SH) run" not in m.group(1):
            lock_ok = False
            lock_detail.append(tgt)
    case("T8_new_test_entries_locked", lock_ok,
         f"unlocked_or_missing={lock_detail} checked=v111-unit,v111-negative,v111-adversarial,v111-test")

    # T6: legacy tree untouched
    after = hash_tree(legacy_paths, root)
    git_after = run(["git", "-C", root, "status", "--porcelain", "--", "src", "tests/unit", "tests/negative", "tests/adversarial", "examples"], timeout=20)
    git_after_txt = (git_after["stdout"] or "").strip()
    case("T6_legacy_tree_readonly", before == after and git_before_txt == git_after_txt,
         f"content_hash_same={before == after} git_status_same={git_before_txt == git_after_txt}")

    # T7: public ABI declared only under include/lvmps; probes do not include src/
    inc_ok = os.path.isdir(os.path.join(root, "include", "lvmps"))
    quoted = []
    for dp, _, fns in os.walk(os.path.join(root, "include", "lvmps")):
        for fn in fns:
            if fn.endswith(".h"):
                txt = open(os.path.join(dp, fn), encoding="utf-8", errors="replace").read()
                if re.search(r'#include\s+"', txt):
                    quoted.append(os.path.relpath(os.path.join(dp, fn), root))
                if "lv_mps.h" in txt:
                    quoted.append(os.path.relpath(os.path.join(dp, fn), root) + ":legacy-include")
    probe_mk = open(os.path.join(root, "tests", "v111", "independent", "Makefile"), encoding="utf-8", errors="replace").read()
    probes_use_src = "-Isrc" in probe_mk
    sub = run(["bash", os.path.join(root, "tests", "v111", "harness", "check-headers.sh")], cwd=root, timeout=120)
    case("T7_public_abi_only_under_include", inc_ok and not quoted and not probes_use_src and sub["rc"] == 0,
         f"include_lvmps={inc_ok} quoted_or_legacy={quoted[:5]} independent_probes_-Isrc={probes_use_src} header_check_rc={sub['rc']}")

    shutil.rmtree(bdir, ignore_errors=True)
    return finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""M0-P10 public surface / fixed-point / fault-immutability static probe.

Checks the frozen public headers and the built v1.11 library:
  - every public header is self-contained and uses only angle includes;
  - fixed-point/mechanism declarations exist under include/lvmps;
  - no public API replaces/disables fixed points (arena/handles/gate/clock);
  - no fault delete/clear/suppress/overwrite API in headers or exported symbols;
  - public headers keep kernel objects opaque (no internal layouts);
  - loader/Stage-0 loaded-set observation is reported blocked until the
    mechanism loader is implemented (M0.1 currently ships contract helpers only).
"""
import argparse
import os
import re
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from m0v_common import emit_case, finish, run  # noqa: E402

PROBE = "M0-P10"
REQUIRED_DECLS = [
    "lvmps_arena_create", "lvmps_arena_alloc", "lvmps_arena_mark", "lvmps_arena_rewind",
    "lvmps_handle_table_create", "lvmps_handle_issue", "lvmps_handle_derive",
    "lvmps_handle_resolve", "lvmps_handle_require", "lvmps_handle_retire",
    "lvmps_gate_create", "lvmps_gate_add_hook", "lvmps_gate_admit",
    "lvmps_gate_invoke", "lvmps_gate_finish",
    "lvmps_fault_log_create", "lvmps_fault_emit", "lvmps_fault_count",
    "lvmps_fault_get", "lvmps_fault_find",
    "lvmps_plugin_loader_create", "lvmps_plugin_loader_load",
    "lvmps_plugin_loader_unload",
    "lvmps_boot_create", "lvmps_boot_select", "lvmps_boot_verify_image",
    "lvmps_boot_load_initial", "lvmps_boot_commit", "lvmps_boot_abort", "lvmps_boot_status",
    "LVMPS_ABI_MAJOR", "LVMPS_KERNEL_PLUGIN_SYMBOL",
]
FAULT_FORBIDDEN = re.compile(r"lvmps_fault_(delete|remove|clear|purge|suppress|drop|reset|truncate|overwrite)\b")
REPLACE_FORBIDDEN = re.compile(r"lvmps_(set|replace|register|override|install)_(arena|handle_table|handles|gate|fault|fault_log|clock|judge|fixed_point)\b")
# M0 five functions plus M6a additions that are NOT fault-fact mutators.
# lvmps_fault_action_from_disposition (fault.h, M6a) is a pure projection
# lv_fault_disposition -> lv_fault_action; it cannot delete/clear/suppress a
# fault fact. Any other new lvmps_fault_* symbol still fails this allowlist.
ALLOWED_FAULT_SYMS = {"lvmps_fault_log_create", "lvmps_fault_emit", "lvmps_fault_count",
                      "lvmps_fault_get", "lvmps_fault_find",
                      "lvmps_fault_action_from_disposition"}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo-root", default=os.getcwd())
    ap.add_argument("--build-root", default="/var/tmp/lv-mps-m0v")
    ap.add_argument("--backend", default="external-process")
    ap.add_argument("--lib", default=None, help="use an already built liblvmps_v111.a instead of rebuilding")
    args = ap.parse_args()
    root = os.path.abspath(args.repo_root)
    os.makedirs(args.build_root, exist_ok=True)
    inc = os.path.join(root, "include", "lvmps")
    cases = []

    def case(name, ok, detail, blocked=False):
        st = "blocked" if blocked else ("pass" if ok else "fail")
        cases.append({"case": name, "status": st, "expected": 1, "checked": 0 if blocked else 1})
        emit_case(PROBE, name, st, 1, 0 if blocked else 1, detail)

    headers = []
    for dp, _, fns in os.walk(inc):
        for fn in sorted(fns):
            if fn.endswith(".h"):
                headers.append(os.path.join(dp, fn))
    if not headers:
        case("C0_headers_present", False, f"no public headers under {inc}", blocked=True)
        return finish(PROBE, args.backend, cases)

    # C1: each header self-contained, angle includes only, C17 -Werror
    bad = []
    for h in headers:
        txt = open(h, encoding="utf-8", errors="replace").read()
        if re.search(r'#include\s+"', txt):
            bad.append(os.path.relpath(h, root) + ":quoted")
        rel = os.path.relpath(h, inc).replace("\\", "/")
        r = run(["cc", "-std=c17", "-O2", "-g", "-Wall", "-Wextra", "-Werror",
                 "-Wswitch-enum", "-Wno-unused-parameter", "-D_POSIX_C_SOURCE=200809L",
                 "-pthread", "-I" + os.path.join(root, "include"), "-fsyntax-only", "-x", "c", "-"],
                input_text=f"#include <lvmps/{rel}>\n", timeout=30)
        if r["rc"] != 0:
            bad.append(os.path.relpath(h, root) + ":compile")
    case("C1_headers_self_contained", not bad, f"headers={len(headers)} bad={bad[:6]}")

    # C2: required public declarations + ABI version
    alltxt = "\n".join(open(h, encoding="utf-8", errors="replace").read() for h in headers)
    missing = [d for d in REQUIRED_DECLS if d not in alltxt]
    case("C2_required_declarations", not missing, f"missing={missing}")

    # C3: fixed points not replaceable; opaque kernel objects
    repl = REPLACE_FORBIDDEN.findall(alltxt)
    opaque_ok = all(tok not in alltxt for tok in (
        "struct lv_arena {", "struct lv_handle_table {", "struct lv_gate {",
        "struct lv_fault_log {", "struct lv_cell_core {", "struct lv_plugin_loader {"))
    case("C3_fixed_points_not_replaceable_opaque", not repl and opaque_ok,
         f"replace_api_hits={repl[:5]} opaque_ok={opaque_ok}")

    # build library for symbol checks (or reuse the caller's fresh build)
    bdir = None
    if args.lib and os.path.exists(args.lib):
        lib = args.lib
    else:
        bdir = tempfile.mkdtemp(prefix="m0v-static-", dir=args.build_root)
        b = run(["make", "-C", root, f"BUILD={bdir}", "v111-build"], cwd=root, env={"LOCK_SECS": "120"}, timeout=180)
        lib = os.path.join(bdir, "v111", "liblvmps_v111.a")
    syms = []
    if os.path.exists(lib):
        nm = run(["nm", "-g", "--defined-only", lib], timeout=20)
        for line in (nm["stdout"] or "").splitlines():
            parts = line.split()
            if len(parts) >= 3:
                syms.append(parts[2])
    fault_syms = sorted(s for s in syms if s.startswith("lvmps_fault_"))
    fault_forbidden_syms = [s for s in fault_syms if s not in ALLOWED_FAULT_SYMS]
    hdr_forbidden = FAULT_FORBIDDEN.findall(alltxt)
    # The header comment mentions delete/clear words; only declarations matter:
    decl_forbidden = [m.group(0) for m in re.finditer(r"\blvmps_fault_(delete|remove|clear|purge|suppress|drop|reset|truncate|overwrite)\s*\(", alltxt)]
    case("C4_fault_immutable_public_surface", not decl_forbidden and not fault_forbidden_syms,
         f"header_decl_hits={decl_forbidden} lib_fault_syms={fault_syms} forbidden_syms={fault_forbidden_syms}")

    # C5: loader/Stage-0 symbols exist; actual load/failure-cleaned sets are
    # observed externally by M0-P15 (direct public-ABI loader probe) and the
    # loaded-set/kernel-plugin boundary is exercised there.
    want_loader = ("lvmps_plugin_loader_create", "lvmps_plugin_loader_load",
                   "lvmps_plugin_loader_unload", "lvmps_plugin_loader_get",
                   "lvmps_plugin_loader_count", "lvmps_boot_create",
                   "lvmps_boot_select", "lvmps_boot_verify_image",
                   "lvmps_boot_load_initial", "lvmps_boot_commit", "lvmps_boot_abort")
    have_loader = [s for s in want_loader if s in syms]
    missing_loader = [s for s in want_loader if s not in syms]
    case("C5_loader_stage0_loaded_set", not missing_loader,
         f"loader/boot_symbols={len(have_loader)}/{len(want_loader)} missing={missing_loader}; "
         f"actual loaded-set/failure-cleanup observed by M0-P15 direct public-ABI probe and A0 boot by M0-P16")

    # C6: no legacy header usage in public headers
    legacy = [os.path.relpath(h, root) for h in headers if "lv_mps.h" in open(h, encoding="utf-8", errors="replace").read()]
    case("C6_no_legacy_header_in_public_abi", not legacy, f"legacy_refs={legacy}")

    if bdir:
        shutil.rmtree(bdir, ignore_errors=True)
    return finish(PROBE, args.backend, cases)


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Static independence / surface check for the WP-09 independent probes.
"""
import json
import os
import re
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
WP_DIR = os.path.dirname(SCRIPT_DIR)
ROOT = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", "..", "..", "..", ".."))

MAIN_PROBES = ["probes/wp09_derived.c", "probes/wp09_snapshot.c",
               "probes/wp09_compat.c", "probes/wp09_recovery_align.c"]
UTIL = ["probes/wp09_util.h", "probes/wp09_util.c"]
SEAM_PROBES = ["probes/wp09_lookup.c"]


def read(rel):
    with open(os.path.join(WP_DIR, rel), encoding="utf-8") as f:
        return f.read()


def includes(text):
    return re.findall(r'^\s*#\s*include\s*[<\"]([^>\"]+)[>\"]', text, re.M)


def main():
    checks = []
    def add(name, ok, detail):
        checks.append({"case": name, "status": "pass" if ok else "fail",
                       "detail": detail})
    bad_tokens = ["tests/v111/unit", "tests/v111/negative", "tests/v111/adversarial",
                  "expected.json", "v111-m10-type-report", "m10_type_derived_snapshot_test"]
    all_main = "\n".join(read(p) for p in MAIN_PROBES + UTIL)
    banned = [t for t in bad_tokens if t in all_main]
    add("S1_no_implementation_tests_or_expected_tables_in_public_probes",
        not banned, "banned=%s" % banned)
    priv = []
    for rel in MAIN_PROBES + UTIL:
        for inc in includes(read(rel)):
            if "internal/" in inc or inc.startswith("src/") or "type_state" in inc or "type_internal" in inc:
                priv.append(rel + ":" + inc)
    add("S2_public_probes_include_no_implementation_internal_header",
        not priv, "private_includes=%s" % priv)
    seam = []
    for rel in SEAM_PROBES:
        t = read(rel)
        incs = includes(t)
        if "internal/type/type_service_lookup.h" in incs:
            seam.append(rel)
    add("S3_lookup_seam_is_explicit_and_only_place_with_internal_include",
        len(seam) == 1, "seam=%s" % seam)
    sources = MAIN_PROBES + UTIL + SEAM_PROBES
    missing = [s for s in sources if not os.path.isfile(os.path.join(WP_DIR, s))]
    add("S4_all_probe_sources_present", not missing, "missing=%s" % missing)
    runner = read("scripts/run_all.py")
    reads_impl = [t for t in ["tests/v111/unit", "tests/v111/negative", "expected.json"] if t in runner]
    add("S5_runner_does_not_read_implementation_expected_tables",
        not reads_impl, "references=%s" % reads_impl)
    # No probe links or includes any src/v111 implementation .c directly: runner
    # compiles only public lib and independent fixture sources.
    csrc = re.findall(r'"([A-Za-z0-9_]+\.c)"', runner)
    bad_c = [c for c in csrc if "type_system" in c or "type_snapshot" in c or c.startswith("m10_")]
    add("S6_runner_compiles_no_implementation_source", not bad_c,
        "implementation_sources=%s" % bad_c)
    passed = sum(1 for c in checks if c["status"] == "pass")
    out = {"probe": "M10-WP09-STATIC", "summary": True, "backend": "static",
           "expected": len(checks), "checked": len(checks), "passes": passed,
           "failures": len(checks) - passed, "blocked": 0,
           "count_formula_ok": True, "verdict": "pass" if passed == len(checks) else "fail"}
    for c in checks:
        print(json.dumps(c, ensure_ascii=False))
    print(json.dumps(out, ensure_ascii=False))
    return 0 if passed == len(checks) else 1


if __name__ == "__main__":
    sys.exit(main())

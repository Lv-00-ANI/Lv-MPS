#!/usr/bin/env python3
"""M10 WP-07 static surface check: exported symbol sets of the real .so files.
Independent of implementation tests; derives expectations from P-013 D1 /
kernel/initial.h manifest ruling and public ops-symbol macros."""
import json
import os
import subprocess
import sys

PROBE = "M10-WP07-STATIC"

EXPECTED_ARTIFACTS = [
    "kplug_meta_loader.so", "kplug_kernel_auth.so", "kplug_type_system.so",
    "kplug_decider_cic.so", "kplug_base_checkers.so", "kplug_base_types.so",
    "kplug_constraint.so", "kplug_boot_update.so", "kplug_protocol_system.so",
    "kplug_lifecycle.so", "kplug_slots_handover.so", "kplug_deps.so",
    "kplug_control.so", "kplug_effects.so", "kplug_outbox.so",
    "kplug_faults.so", "kplug_store.so", "kplug_recovery.so",
    "kplug_artifact.so", "kplug_diag.so", "kplug_bridge.so",
    "kplug_bridge_python.so", "kplug_resource.so",
]
ENTRY = "lvmps_kernel_plugin_v1"
NEW_EXACT = {
    "kplug_effects.so": {ENTRY, "lvmps_effect_ops_v1", "lvmps_revocation_ops_v1"},
    "kplug_outbox.so": {ENTRY, "lvmps_outbox_ops_v1"},
    "kplug_faults.so": {ENTRY, "lvmps_faults_ops_v1"},
    "kplug_store.so": {ENTRY, "lvmps_store_ops_v1"},
    "kplug_recovery.so": {ENTRY, "lvmps_recovery_ops_v1"},
    "kplug_artifact.so": {ENTRY, "lvmps_artifact_ops_v1"},
    "kplug_diag.so": {ENTRY},
    "kplug_bridge.so": {ENTRY, "lvmps_bridge_v1", "lvmps_bridge_c_identity_v1"},
    "kplug_bridge_python.so": {ENTRY, "lvmps_bridge_v1", "lvmps_bridge_python_service_v1"},
}
OLD_REQUIRED = {
    "kplug_meta_loader.so": {ENTRY, "lvmps_meta_loader_ops_v1"},
    "kplug_kernel_auth.so": {ENTRY, "lvmps_kernel_auth_ops_v1"},
    "kplug_type_system.so": {ENTRY, "lvmps_type_system_ops_v1"},
    "kplug_decider_cic.so": {ENTRY, "lvmps_decider_cic_v1"},
    "kplug_base_checkers.so": {ENTRY, "lvmps_base_checkers_ops_v1"},
    "kplug_base_types.so": {ENTRY, "lvmps_base_types_ops_v1"},
    "kplug_constraint.so": {ENTRY, "lvmps_constraint_ops_v1"},
    "kplug_boot_update.so": {ENTRY, "lvmps_boot_update_ops_v1"},
    "kplug_protocol_system.so": {ENTRY, "lvmps_protocol_system_ops_v1"},
    "kplug_lifecycle.so": {ENTRY, "lvmps_lifecycle_ops_v1"},
    "kplug_slots_handover.so": {ENTRY, "lvmps_slots_ops_v1"},
    "kplug_deps.so": {ENTRY, "lvmps_deps_ops_v1"},
    "kplug_control.so": {ENTRY, "lvmps_control_ops_v1"},
    "kplug_resource.so": {ENTRY, "lvmps_ownership_ops_v1"},
}
EXPECTED_FIXTURES = {
    "kplug_unlisted_probe.so", "kplug_verify_hooks.so", "kplug_effects.so",
    "kplug_decider_cic.so", "kplug_effects_decider.so", "kplug_store.so",
}

cases = []


def emit(case, ok, detail):
    status = "pass" if ok else "fail"
    cases.append({"probe": PROBE, "case": case, "status": status, "detail": detail})
    print(json.dumps(cases[-1], ensure_ascii=False), flush=True)


def defined_lvmps(path):
    p = subprocess.run(["nm", "-D", "--defined-only", path], capture_output=True, text=True)
    if p.returncode != 0:
        return None, "nm failed rc=%d: %s" % (p.returncode, p.stderr.strip()[:200])
    syms = set()
    for line in p.stdout.splitlines():
        parts = line.split()
        if not parts:
            continue
        name = parts[-1].split("@")[0]
        if name.startswith("lvmps_"):
            syms.add(name)
    return syms, ""


def main():
    if len(sys.argv) != 4:
        print("usage: static_surface.py <kplug-dir> <fixture-dir> <repo-root>", file=sys.stderr)
        return 2
    kplug, fixtures, repo = sys.argv[1], sys.argv[2], sys.argv[3]
    actual = set(f for f in os.listdir(kplug) if f.endswith(".so")) if os.path.isdir(kplug) else set()
    expected = set(EXPECTED_ARTIFACTS)
    emit("static.kplug_dir_exactly_23_manifest_artifacts", actual == expected,
         "actual_so=%d missing=%s extra=%s" % (len(actual), sorted(expected - actual), sorted(actual - expected)))
    emit("static.scheduler_verify_hooks_artifacts_absent",
         "kplug_scheduler.so" not in actual and "kplug_verify_hooks.so" not in actual,
         "declaration-only artifacts must not exist in product kplug dir")
    fact = set(f for f in os.listdir(fixtures) if f.endswith(".so")) if os.path.isdir(fixtures) else set()
    emit("static.fixture_dir_exact_six_independent_fixtures", fact == EXPECTED_FIXTURES,
         "actual=%s" % sorted(fact))

    for name in sorted(NEW_EXACT):
        path = os.path.join(kplug, name)
        syms, err = defined_lvmps(path) if os.path.isfile(path) else (None, "missing artifact")
        if syms is None:
            emit("static.%s.exported_lvmps_symbols_exact" % name[:-3], False, err)
            continue
        want = NEW_EXACT[name]
        emit("static.%s.exported_lvmps_symbols_exact" % name[:-3], syms == want,
             "defined=%s missing=%s extra=%s" % (sorted(syms), sorted(want - syms), sorted(syms - want)))
    for name in sorted(OLD_REQUIRED):
        path = os.path.join(kplug, name)
        syms, err = defined_lvmps(path) if os.path.isfile(path) else (None, "missing artifact")
        if syms is None:
            emit("static.%s.old_required_symbols_present" % name[:-3], False, err)
            continue
        want = OLD_REQUIRED[name]
        emit("static.%s.old_required_symbols_present" % name[:-3], want <= syms,
             "missing=%s defined_count=%d" % (sorted(want - syms), len(syms)))

    passes = sum(1 for c in cases if c["status"] == "pass")
    failures = len(cases) - passes
    summary = {"summary": True, "probe": PROBE, "expected": len(cases), "checked": len(cases),
               "passes": passes, "failures": failures, "blocked": 0, "count_formula_ok": True}
    print(json.dumps(summary), flush=True)
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
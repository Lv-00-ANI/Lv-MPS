# M10 WP-07 independent environment

- run_id: 20261220-wp07-signoff-02
- mode: signoff
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- python: 3.10.12
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- build_root: /var/tmp/lv-mps-m10-wp07-final6-02
- libbuild: /var/tmp/lv-mps-m10-wp07-final6-02/lib
- git_head: 4963737ba9fff1c252fcb73857815bbb903683f6
- dirty: True
- cc: ['cc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0']
- freeze: {"file": "audit/verification/v111/M10/freeze-sha-final6.txt", "entries": 25, "matched": 25, "mismatches": []}

## oracle / independence

- Oracle: P-013 D1, frozen include/lvmps/kernel/initial.h (M10 C6 / D-9), public ops headers, plugin.h loader contract.
- Probes use public ABI only; no implementation tests, no implementation expected tables, no internal headers.
- Hostile fixtures under tests/v111/independent/m10/wp07/fixtures are verification-side only.

## commands

```
make -s -j8 BUILD=/var/tmp/lv-mps-m10-wp07-final6-02/lib LV_MPS_INTERNAL=1 _v111_lib _v111_cic _v111_plugins
bash tests/v111/independent/m10/wp07/scripts/build_probes.sh /mnt/c/Users/xingg/Desktop/lv-MPS /var/tmp/lv-mps-m10-wp07-final6-02/lib/v111 /var/tmp/lv-mps-m10-wp07-final6-02/probes /var/tmp/lv-mps-m10-wp07-final6-02/fixtures
python3 tests/v111/independent/m10/wp07/scripts/static_surface.py /var/tmp/lv-mps-m10-wp07-final6-02/lib/v111/kplug /var/tmp/lv-mps-m10-wp07-final6-02/fixtures /mnt/c/Users/xingg/Desktop/lv-MPS
probes/wp07_p01_manifest .. wp07_p04_oldwrappers (env LVMPS_V111_KPLUG_DIR, LVMPS_WP07_FIXTURE_DIR)
```

## input SHA-256 (observed, not a lead freeze manifest)

| path | present | sha256 |
|---|---|---|
| include/lvmps/kernel/initial.h | True | `6159a2e10d0aa126b688fd13a5fb4bf4b2dbfd13233c38e4c26d02755f5b9f11` |
| include/lvmps/kernel/plugin.h | True | `68d02a595eeb2ff500b8ce7f3d2499066aba575b540484f2a198bfe3c2ff5e6c` |
| include/lvmps/bridge.h | True | `a5c28339b94e8fe848dcea65cf410563771b1f62b55fedf8d5af548321eeba3d` |
| include/lvmps/kernel/effect.h | True | `ed6bfd99907bdf06d4501ee4d0e9d1920210fa45d05598d02d6f381e918f7ed8` |
| include/lvmps/kernel/revocation.h | True | `81b6d54fd8189508de99322daf4c286f5a19f1b2b5eece255c3daeb079d68b08` |
| include/lvmps/kernel/outbox.h | True | `660537da9f9121cf5881a3a7d225c726019286f30654582b5c187212091aa964` |
| include/lvmps/kernel/fault.h | True | `ec9f1b62db133286e65b02efd424a7b08ba94724a4e65528895cdaa03ec5f27b` |
| include/lvmps/kernel/store.h | True | `9c94dca094a36718944ced2b74d35144021588cc556bb67d51b12fb2c15848b3` |
| include/lvmps/kernel/recovery.h | True | `6acf1da18a993cc53dea449edadd553491473f1d9a5bb21acaaffa931e071065` |
| include/lvmps/kernel/artifact.h | True | `fbb24f4fa17adfbf98cbb869010dae26a635aa8b826e63f4061199344245c305` |
| include/lvmps/kernel/ownership.h | True | `619d1aa34c27d2a34644896bd78a45c1be1daa7fc53aaef65157d2dca8e81908` |
| src/v111/kernel/initial/kernel_plugin_manifest.c | True | `0896029040edcdaf2c1b156267b9a6b5a7cf203572d31035f5e2c9ca88cdce88` |
| src/v111/kernel/initial/kernel_plugin_snapshot.c | True | `c4ec3f29f51796e9431f1902bc5a8aeb78825ecf9d036d7666424d776565a439` |
| src/v111/kernel/initial/initial_host_ops.c | True | `87b566d348ca830ab5ad7a7344210e114b78f74414a75cb5a34d8cd733dc9e2d` |
| src/v111/internal/initial/initial_host_ops.h | True | `68d1b6340722caba465325e20aab464ca4811dd136a7177ae97875e982cdfde3` |
| src/v111/internal/initial/initial_loader_internal.h | True | `adcc4afdb1a638facd802b9089c5771bec72554f527cc558a342d1304851cbbe` |
| src/v111/internal/initial/initial_manifest_internal.h | True | `711c7b1538546babc246e373defcc8c946b4246162429285a07f16bbf7fe0882` |
| src/v111/boot/plugin_loader.c | True | `cf00ad4129bf83dd2a3bc87bfb4266a07dcb04af8f5c839d9e0e0a25e0178421` |
| src/v111/plugins/initial/kplug_effects.c | True | `c20df1d47bffbe56ad077d48151e90cc09e2c70e5dd25dcce280b74271f9f856` |
| src/v111/plugins/initial/kplug_outbox.c | True | `93026d496d8769f546a58584d273acd3c751fe2ea4258c8b5c80255f2c15f767` |
| src/v111/plugins/initial/kplug_faults.c | True | `b51312d9043b00e9202e077f8f3081f6ca7991383bfd5f4dd483fe2ebebbd2b0` |
| src/v111/plugins/initial/kplug_store.c | True | `39ce0732b961f21677ee02c9dd817f99ef473cc54a5532120fbabd70ab42e83d` |
| src/v111/plugins/initial/kplug_recovery.c | True | `bc5ede7a15e7c0f5454fff2dd142d198176daa72a8babdf0409b772dac30e55c` |
| src/v111/plugins/initial/kplug_artifact.c | True | `dd43b13ef92cf95df11b3897375c7617cd64e24d90ba8d5577dea0ea7e1bf018` |
| src/v111/plugins/initial/kplug_diag.c | True | `aaf9aaf28382f68226408effd04b8a123b0cd248f40e1e826cc6ca4aec06bf3e` |
| src/v111/plugins/initial/kplug_bridge.c | True | `a07371e89698bce5a52a89c88f00849514ddf4cf6e1b14b48a6671f543195a5d` |
| src/v111/plugins/initial/kplug_bridge_python.c | True | `d6cfeedffafee1f58b1405aa49d26af63a8a2745c65402478a2849049527f4d9` |
| src/v111/plugins/initial/kplug_resource.c | True | `07cd8b506e013a21b9e3b5434bd235f84308911288a321b1c3208804bfdd9fcf` |
| src/v111/plugins/initial/kplug_lifecycle.c | True | `26cea4b0ee64014e3fadb33d97b1dda504064ced2e98cf923415d8d322d0a723` |
| src/v111/plugins/initial/kplug_meta_loader.c | True | `0f7080249b6eb8c1fe0cda3d16d007542e48b47c66dec3ed5f7f84d3630e6b40` |
| src/v111/initial/initial_plan.c | True | `4214939973ebc9ff913ca5a41333a0f61c767d1f5c39c9225d92b0c86fa9bf21` |

## git status --porcelain (truncated to 8000 chars)

```
 M audit/implementation/v111-env-baseline-cic-fail.log
 M audit/implementation/v111-m6a-effect-report.md
 M audit/verification/v111/M1/README.md
 M audit/verification/v111/M1/report.md
 M audit/verification/v111/M6c/README.md
 M audit/verification/v111/M6c/acceptance-plan.md
 M audit/verification/v111/M6c/oracle/O2-update.md
 M audit/verification/v111/M6c/report.md
 M audit/verification/v111/M8/README.md
 M audit/verification/v111/M8/acceptance-plan.md
 M audit/verification/v111/M8/oracle/O2-hotpath-measurement.md
 M audit/verification/v111/M8/report.md
 M include/lvmps/README.md
 M include/lvmps/kernel/assembly.h
 M include/lvmps/kernel/auth.h
 M include/lvmps/kernel/fault.h
 M include/lvmps/kernel/gate.h
 M include/lvmps/kernel/initial.h
 M include/lvmps/kernel/lifecycle.h
 M include/lvmps/kernel/type.h
 M include/lvmps/kernel/unit.h
 M include/lvmps/kernel/update.h
 M scripts/README.md
 M scripts/check-doc.sh
 M src/v111/boot/plugin_loader.c
 M src/v111/fp/handle.c
 M src/v111/internal/auth/auth_model_internal.h
 M src/v111/internal/cell/gate_internal.h
 M src/v111/internal/constraint/constraint_internal.h
 M src/v111/internal/protocol/service_registry.h
 M src/v111/internal/type/type_state.h
 M src/v111/kernel/assembly/assembly_service.c
 M src/v111/kernel/auth/auth_model_bind.c
 M src/v111/kernel/auth/auth_model_decide.c
 M src/v111/kernel/auth/auth_service.c
 M src/v111/kernel/cell/cell_core.c
 M src/v111/kernel/cell/fault_log.c
 M src/v111/kernel/cell/gate.c
 M src/v111/kernel/constraint/constraint_service.c
 M src/v111/kernel/disposal/disposal_host.c
 M src/v111/kernel/effect/effect_service.c
 M src/v111/kernel/fault/README.md
 M src/v111/kernel/fault/fault_service.c
 M src/v111/kernel/lifecycle/lifecycle_task.c
 M src/v111/kernel/modes/modes_service.c
 M src/v111/kernel/process/control_steps.c
 M src/v111/kernel/protocol/service_registry.c
 M src/v111/kernel/type/README.md
 M src/v111/kernel/type/type_snapshot.c
 M src/v111/kernel/type/type_system.c
 M src/v111/kernel/unit/unit_service.c
 M src/v111/kernel/update/update_checks.c
 M tests/v111/README.md
 M tests/v111/harness/README.md
 M tests/v111/harness/check-headers.sh
 M tests/v111/harness/contract_check.c
 M tests/v111/independent/config/entrypoints.conf
 M tests/v111/independent/m0/scripts/run_all.py
 M tests/v111/independent/m0/scripts/tree_isolation_probe.py
 M tests/v111/independent/m1/scripts/run_all.py
 M tests/v111/independent/m6c/config/probes.conf
 M tests/v111/independent/m6c/probes/m6cv_fixture.c
 M tests/v111/independent/m6c/probes/m6cv_fixture.h
 M tests/v111/independent/m6c/probes/m6cv_p03_update.c
 M tests/v111/independent/m6c/scripts/build_probe.sh
 M tests/v111/independent/m6c/scripts/compile_check.sh
 M tests/v111/independent/m6c/scripts/run_all.py
 M tests/v111/independent/m6c/scripts/static_surface_probe.py
 M tests/v111/independent/m8/README.md
 M tests/v111/independent/m8/probes/m8v_p03_hotpath.c
 M tests/v111/independent/m8/scripts/static_surface_probe.py
 M tests/v111/negative/neg_m6a_effect_refusal_test.c
 M tests/v111/negative/neg_m6c_update_a1_budget.c
 M tests/v111/negative/neg_m6c_update_a2_contract.c
 M tests/v111/unit/m3_assembly_test.c
 M tests/v111/unit/m3_assembly_test_util.h
 M tests/v111/unit/m6a_effect_flow_test.c
 M tests/v111/unit/m6c_update_test.c
 M tests/v111/unit/m6c_update_test_util.h
?? audit/implementation/v111-m10-a1-report.md
?? audit/implementation/v111-m10-assembly-report.md
?? audit/implementation/v111-m10-auth-unit-gaps-report.md
?? audit/implementation/v111-m10-contract-report.md
?? audit/implementation/v111-m10-contract-review.md
?? audit/implementation/v111-m10-decisions.md
?? audit/implementation/v111-m10-gap-plan.md
?? audit/implementation/v111-m10-hotpath-report.md
?? audit/implementation/v111-m10-integration-report.md
?? audit/implementation/v111-m10-ownership-report.md
?? audit/implementation/v111-m10-p06-report.md
?? audit/implementation/v111-m10-task-roles-report.md
?? audit/implementation/v111-m10-type-report.md
?? audit/implementation/v111-m10-wp06-report.md
?? audit/implementation/v111-m10-wp07-report.md
?? audit/verification/v111/M0/M10.4-drift-and-pre-signoff.md
?? audit/verification/v111/M1/M10.4-drift-and-pre-signoff.md
?? audit/verification/v111/M1/runs/20261220-m10-4-final4-real-abi-01/
?? audit/verification/v111/M1/runs/20261220-m10-4-final6-real-abi-01/
?? audit/verification/v111/M10/
?? audit/verification/v111/M6c/freeze-sha-final6.txt
?? audit/verification/v111/M6c/runs/20261220-m6cv-final6-signoff-01/
?? audit/verification/v111/M6c/runs/20261220-m6cv-m10-dry-01/
?? audit/verification/v111/M6c/runs/20261220-m6cv-p06-dry-01/
?? audit/verification/v111/M6c/runs/20261220-m6cv-p06-dry-02/
?? audit/verification/v111/M6c/runs/20261220-m6cv-p06-dry-03/
?? audit/verification/v111/M8/freeze-sha-final6.txt
?? audit/verification/v111/M8/oracle/O4-m10-hotpath-reverification.md
?? audit/verification/v111/M8/reverify-m10/
?? audit/verification/v111/M8/runs/20261220-m8v-final6-signoff-01/
?? include/lvmps/kernel/ownership.h
?? src/v111/internal/assembly/assembly_lookup.h
?? src/v111/internal/assembly/assembly_verify_internal.h
?? src/v111/internal/fault/
?? src/v111/internal/initial/initial_host_ops.h
?? src/v111/internal/initial/initial_loader_internal.h
?? src/v111/internal/initial/initial_manifest_internal.h
?? src/v111/internal/ownership/
?? src/v111/internal/type/type_service_lookup.h
?? src/v111/internal/update/update_a1_exec.h
?? src/v111/kernel/assembly/assembly_verify.c
?? src/v111/kernel/fault/gate_fault_bridge.c
?? src/v111/kernel/initial/
?? src/v111/kernel/ownership/
?? src/v111/kernel/update/update_a1.c
?? src/v111/kernel/update/update_a1_exec.c
?? src/v111/plugins/initial/kplug_artifact.c
?? src/v111/plugins/initial/kplug_bridge.c
?? src/v111/plugins/initial/kplug_bridge_python.c
?? src/v111/plugins/initial/kplug_diag.c
?? src/v111/plugins/initial/kplug_effects.c
?? src/v111/plugins/initial/kplug_faults.c
?? src/v111/plugins/initial/kplug_outbox.c
?? src/v111/plugins/initial/kplug_recovery.c
?? src/v111/plugins/initial/kplug_resource.c
?? src/v111/plugins/initial/kplug_store.c
?? tests/v111/adversarial/adv_m10_a1_fake_pass.c
?? tests/v111/adversarial/adv_m10_assembly_lying_verifier.c
?? tests/v111/adversarial/adv_m10_assembly_stage9_atomic.c
?? tests/v111/adversarial/adv_m10_gate_fault_concurrency.c
?? tests/v111/adversarial/adv_m10_gate_fault_observer_hostile.c
?? tests/v111/adversarial/adv_m10_manifest_forged_pass.c
?? tests/v111/adversarial/adv_m10_ownership_race.c
?? tests/v111/adversarial/adv_m10_task_roles_no_smuggle.c
?? tests/v111/adversarial/adv_m10_type_snapshot_diff.c
?? tests/v111/fixtures/m10_manifest_fixture_optional.c
?? tests/v111/fixtures/m10_manifest_fixture_unlisted.c
?? tests/v111/fixtures/m10_manifest_fixture_wrong_kind.c
?? tests/v111/fixtures/m10_manifest_fixture_wrong_version.c
?? tests/v111/independent/m10/
?? tests/v111/independent/m6c/probes/m6cv_bind.c
?? tests/v111/independent/m6c/probes/m6cv_bind.h
?? tests/v111/independent/m6c/probes/m6cv_bootfx.c
?? tests/v111/independent/m6c/probes/m6cv_bootfx.h
?? tests/v111/independent/m6c/probes/m6cv_candidate_plugin.c
?? tests/v111/independent/m6c/probes/m6cv_p06_rebuild.c
?? tests/v111/negative/neg_m10_a1_budget.c
?? tests/v111/negative/neg_m10_a1_isolation.c
?? tests/v111/negative/neg_m10_a1_legacy.c
?? tests/v111/negative/neg_m10_assembly_auth_missing.c
?? tests/v111/negative/neg_m10_assembly_auth_version.c
?? tests/v111/negative/neg_m10_assembly_disposal_absent.c
?? tests/v111/negative/neg_m10_assembly_mode_mismatch.c
?? tests/v111/negative/neg_m10_assembly_type_mismatch.c
?? tests/v111/negative/neg_m10_auth_parent_depth.c
?? tests/v111/negative/neg_m10_gate_fault_invalid_observer.c
?? tests/v111/negative/neg_m10_kplug_bad_version.c
?? tests/v111/negative/neg_m10_manifest_duplicate.c
?? tests/v111/negative/neg_m10_manifest_mismatch.c
?? tests/v111/negative/neg_m10_manifest_missing.c
?? tests/v111/negative/neg_m10_manifest_not_active.c
??
```

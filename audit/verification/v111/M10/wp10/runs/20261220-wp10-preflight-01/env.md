# WP-10 run 20261220-wp10-preflight-01 environment

- mode: `preflight` (preflight is not a signoff)
- timestamp_utc: 2026-12-20T00:57:30.411597+00:00
- repo: `/mnt/c/Users/xingg/Desktop/lv-MPS`
- git HEAD: `4963737ba9fff1c252fcb73857815bbb903683f6`
- build root: `/var/tmp/lv-mps-m10-wp10-run1`
- platform: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- kernel: 6.18.33.2-microsoft-standard-WSL2
- compiler: ['cc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0']
- kplug dir: `/var/tmp/lv-mps-m10-wp10-run1/v111/kplug`

## Input SHA-256 (observed, not a lead freeze manifest)

| path | present | sha256 |
|---|---|---|
| include/lvmps/kernel/ownership.h | True | `619d1aa34c27d2a34644896bd78a45c1be1daa7fc53aaef65157d2dca8e81908` |
| include/lvmps/kernel/initial.h | True | `6159a2e10d0aa126b688fd13a5fb4bf4b2dbfd13233c38e4c26d02755f5b9f11` |
| include/lvmps/kernel/store.h | True | `9c94dca094a36718944ced2b74d35144021588cc556bb67d51b12fb2c15848b3` |
| include/lvmps/kernel/type.h | True | `919533f6381d38fd7b76356f8c41c4193667cef182939607f958da03989b78d9` |
| include/lvmps/kernel/plugin.h | True | `68d02a595eeb2ff500b8ce7f3d2499066aba575b540484f2a198bfe3c2ff5e6c` |
| src/v111/internal/ownership/ownership_internal.h | True | `186419615225aaff7ff9dd54830567c9a7cbddaf4d312ccdee810e5d3e3c6c02` |
| src/v111/kernel/ownership/ownership_codec.h | True | `c9f93e45fe7f9e128e445fc1f4016927f18eefab1835281550493c4227a006ba` |
| src/v111/kernel/ownership/ownership_codec.c | True | `a5223f752c826f1dfb694f52ad70e59e790f90c2232d4992b612cdddf3af5fe0` |
| src/v111/kernel/ownership/ownership_service.c | True | `322887e2096846820dfff0eb45e73c0792c081ee0a27e72e985ef7d7621125ac` |
| src/v111/plugins/initial/kplug_resource.c | True | `07cd8b506e013a21b9e3b5434bd235f84308911288a321b1c3208804bfdd9fcf` |
| src/v111/kernel/initial/kernel_plugin_manifest.c | True | `93476fcb56949387b03b5a133265c20d5e676d446d221254cdb7af14ec1e33fa` |
| src/v111/kernel/initial/kernel_plugin_snapshot.c | True | `c4ec3f29f51796e9431f1902bc5a8aeb78825ecf9d036d7666424d776565a439` |
| src/v111/boot/plugin_loader.c | True | `1b9f825412e825a5ef7dab85ea4e3b74ad7b205cf7a7f887caf28b69343dc43f` |
| src/v111/kernel/store/store_log.c | True | `5d28cdbc5b3b6ab5c9caa9846430c17f4c946da8dbabf07fae9aa3d7a7e2535f` |
| src/v111/kernel/type/base_types.c | True | `1a5a9f7e35ed3eeba9f769e322d74724f04476058d6d93c5a3cd79ac1124574d` |

## git status --porcelain (truncated to 8000 chars)

```
 M audit/implementation/v111-env-baseline-cic-fail.log
 M audit/implementation/v111-m6a-effect-report.md
 M audit/verification/v111/M6c/README.md
 M audit/verification/v111/M6c/acceptance-plan.md
 M audit/verification/v111/M6c/oracle/O2-update.md
 M audit/verification/v111/M6c/report.md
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
 M src/v111/internal/protocol/service_registry.h
 M src/v111/internal/type/type_state.h
 M src/v111/kernel/assembly/assembly_service.c
 M src/v111/kernel/auth/auth_model_bind.c
 M src/v111/kernel/auth/auth_model_decide.c
 M src/v111/kernel/auth/auth_service.c
 M src/v111/kernel/cell/cell_core.c
 M src/v111/kernel/cell/fault_log.c
 M src/v111/kernel/cell/gate.c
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
 M tests/v111/independent/m0/scripts/tree_isolation_probe.py
 M tests/v111/independent/m6c/config/probes.conf
 M tests/v111/independent/m6c/probes/m6cv_fixture.c
 M tests/v111/independent/m6c/probes/m6cv_fixture.h
 M tests/v111/independent/m6c/probes/m6cv_p03_update.c
 M tests/v111/independent/m6c/scripts/build_probe.sh
 M tests/v111/independent/m6c/scripts/compile_check.sh
 M tests/v111/independent/m6c/scripts/run_all.py
 M tests/v111/independent/m6c/scripts/static_surface_probe.py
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
?? audit/verification/v111/M0/M10.4-drift-and-pre-signoff.md
?? audit/verification/v111/M1/M10.4-drift-and-pre-signoff.md
?? audit/verification/v111/M1/runs/20261220-m10-4-final4-real-abi-01/
?? audit/verification/v111/M10/
?? audit/verification/v111/M6c/runs/20261220-m6cv-p06-dry-01/
?? audit/verification/v111/M6c/runs/20261220-m6cv-p06-dry-02/
?? audit/verification/v111/M6c/runs/20261220-m6cv-p06-dry-03/
?? audit/verification/v111/M8/oracle/O4-m10-hotpath-reverification.md
?? audit/verification/v111/M8/reverify-m10/
?? include/lvmps/kernel/ownership.h
?? src/v111/internal/assembly/assembly_lookup.h
?? src/v111/internal/assembly/assembly_verify_internal.h
?? src/v111/internal/fault/
?? src/v111/internal/initial/initial_host_ops.h
?? src/v111/internal/initial/initial_loader_internal.h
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
?? tests/v111/negative/neg_m10_manifest_unlisted.c
?? tests/v111/negative/neg_m10_observer_bridge_contract.c
?? tests/v111/negative/neg_m10_ownership_dual_owner.c
?? tests/v111/negative/neg_m10_ownership_unknown_effect_drain.c
?? tests/v111/negative/neg_m10_task_roles_protocol_scope.c
?? tests/v111/negative/neg_m10_task_roles_unknown_bits.c
?? tests/v111/negative/neg_m10_type_compare_bad_anchor.c
?? tests/v111/negative/neg_m10_type_derived_duplicate_conflict.c
?? tests/v111/negative/neg_m10_type_derived_self_member.c
?? tests/v111/negative/neg_m10_type_derived_unknown_parent.c
?? tests/v111/negative/neg_m10_unit_cycle_chain.c
?? tests/v111/perf/results/20261220-m10-hotpath-01/
?? tests/v111/unit/m10_a1_real_test.c
?? tests/v111/unit/m10_a1_retain_test.c
?? tests/v111/unit/m10_a1_test_util.h
?? tests/v111/unit/m10_a1_unknown_test.c
?? tests/v111/unit/m10_assembly_disposal_states_test.c
?? tests/v111/unit/m10_assembly_stage8_test.c
?? tests/v111/unit/m10_assembly_test_util.h
?? tests/v111/unit/m10_auth_parent_depth_test.c
?? t
```

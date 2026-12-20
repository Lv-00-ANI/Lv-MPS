# WP-10 run 20261220-wp10-signoff-final6 environment

- mode: `signoff`
- timestamp_utc: 2026-12-20T01:56:25.575160+00:00
- repo: `/mnt/c/Users/xingg/Desktop/lv-MPS`
- git HEAD: `4963737ba9fff1c252fcb73857815bbb903683f6`
- build root: `/var/tmp/lv-mps-m10-wp10-signoff`
- platform: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- kernel: 6.18.33.2-microsoft-standard-WSL2
- compiler: ['cc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0']
- kplug dir: `/var/tmp/lv-mps-m10-wp10-signoff/v111/kplug`
- freeze manifest: `/mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt`
- freeze manifest SHA-256: `35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e`
- frozen artifacts SHA-256 verified: 25/25
- fresh rebuild reproduces all frozen artifacts: True

## Frozen artifact SHA-256 checks (lead manifest vs frozen files vs fresh rebuild)

| frozen path | expected | frozen actual | rebuilt actual | ok |
|---|---|---|---|---|
| `/var/tmp/lv-mps-lead-final6/v111/liblvmps_v111.a` | `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3` | `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3` | `85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3` | True |
| `/var/tmp/lv-mps-lead-final6/v111/libcic.a` | `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83` | `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83` | `360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_artifact.so` | `448ea3afa6bb511a26b769c68d47e203585878785e11219222d9b4fea1b3302f` | `448ea3afa6bb511a26b769c68d47e203585878785e11219222d9b4fea1b3302f` | `448ea3afa6bb511a26b769c68d47e203585878785e11219222d9b4fea1b3302f` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_base_checkers.so` | `560c24b6679e3f094c2c0e6ae095e9b54c3525c85ff47c8832c0a7ada669ba08` | `560c24b6679e3f094c2c0e6ae095e9b54c3525c85ff47c8832c0a7ada669ba08` | `560c24b6679e3f094c2c0e6ae095e9b54c3525c85ff47c8832c0a7ada669ba08` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_base_types.so` | `7ca48f46713e4f5037c0f412751b6396c378672f8175f3037941ffee338df32b` | `7ca48f46713e4f5037c0f412751b6396c378672f8175f3037941ffee338df32b` | `7ca48f46713e4f5037c0f412751b6396c378672f8175f3037941ffee338df32b` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_boot_update.so` | `de0ef508f40f67289b126a1d6891076a4c1ee8c8d91d8d02257320205fc378eb` | `de0ef508f40f67289b126a1d6891076a4c1ee8c8d91d8d02257320205fc378eb` | `de0ef508f40f67289b126a1d6891076a4c1ee8c8d91d8d02257320205fc378eb` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_bridge.so` | `d2bd4fb912460de9850dff1cc226687ef86f1b776ba362fe6327c4b7d28e5ad8` | `d2bd4fb912460de9850dff1cc226687ef86f1b776ba362fe6327c4b7d28e5ad8` | `d2bd4fb912460de9850dff1cc226687ef86f1b776ba362fe6327c4b7d28e5ad8` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_bridge_python.so` | `62c14889330cb40c3c576781cd5cafaf6ca01f67c7b227cac53b49e442d92230` | `62c14889330cb40c3c576781cd5cafaf6ca01f67c7b227cac53b49e442d92230` | `62c14889330cb40c3c576781cd5cafaf6ca01f67c7b227cac53b49e442d92230` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_constraint.so` | `aa981cc1d95a4e19b5208c0bafb602344d25ab19930cc7bb0b0535d5776d1720` | `aa981cc1d95a4e19b5208c0bafb602344d25ab19930cc7bb0b0535d5776d1720` | `aa981cc1d95a4e19b5208c0bafb602344d25ab19930cc7bb0b0535d5776d1720` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_control.so` | `8940828cb9c9d619a10a25dc140c5b9d6645913c5a1c64ac9c542d9c535df7b9` | `8940828cb9c9d619a10a25dc140c5b9d6645913c5a1c64ac9c542d9c535df7b9` | `8940828cb9c9d619a10a25dc140c5b9d6645913c5a1c64ac9c542d9c535df7b9` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_decider_cic.so` | `07893aad95f67d7b32809a2a63ddfbbf125116b705131418846150947e15a4ad` | `07893aad95f67d7b32809a2a63ddfbbf125116b705131418846150947e15a4ad` | `07893aad95f67d7b32809a2a63ddfbbf125116b705131418846150947e15a4ad` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_deps.so` | `3feac04e4d2e905dda41c194ae04caa78ae06603636fda59326a271c233100b1` | `3feac04e4d2e905dda41c194ae04caa78ae06603636fda59326a271c233100b1` | `3feac04e4d2e905dda41c194ae04caa78ae06603636fda59326a271c233100b1` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_diag.so` | `26acfd2baa3d05f8d22535c8fab3ee3c91097942533528871020f0d49dd88fc9` | `26acfd2baa3d05f8d22535c8fab3ee3c91097942533528871020f0d49dd88fc9` | `26acfd2baa3d05f8d22535c8fab3ee3c91097942533528871020f0d49dd88fc9` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_effects.so` | `fb186b2293a49a80bc2558c52cae8729ea467ba1acff144b2087732b9ab1e335` | `fb186b2293a49a80bc2558c52cae8729ea467ba1acff144b2087732b9ab1e335` | `fb186b2293a49a80bc2558c52cae8729ea467ba1acff144b2087732b9ab1e335` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_faults.so` | `43d6c8dceeee34954e7fd4195b4ed41c52faef9dc7fcb879abcc3fa40b9be1e8` | `43d6c8dceeee34954e7fd4195b4ed41c52faef9dc7fcb879abcc3fa40b9be1e8` | `43d6c8dceeee34954e7fd4195b4ed41c52faef9dc7fcb879abcc3fa40b9be1e8` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_kernel_auth.so` | `549d1927c31db1247ec65e06826a3a488aa7b48a35f0ceeb8e76418c51506dcc` | `549d1927c31db1247ec65e06826a3a488aa7b48a35f0ceeb8e76418c51506dcc` | `549d1927c31db1247ec65e06826a3a488aa7b48a35f0ceeb8e76418c51506dcc` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_lifecycle.so` | `f9ee69a361151339e0d807729f05be2788f6da519ce9c2592888a0040246499a` | `f9ee69a361151339e0d807729f05be2788f6da519ce9c2592888a0040246499a` | `f9ee69a361151339e0d807729f05be2788f6da519ce9c2592888a0040246499a` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_meta_loader.so` | `47d72213e5fd1c14318a3f6dec19800032728fdaec5d56038d71c993e14cbc99` | `47d72213e5fd1c14318a3f6dec19800032728fdaec5d56038d71c993e14cbc99` | `47d72213e5fd1c14318a3f6dec19800032728fdaec5d56038d71c993e14cbc99` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_outbox.so` | `bfa5ce1e0e292cc5165de5397e3b1a23e8c4548459f7c7e9d8559a0cb9274ab0` | `bfa5ce1e0e292cc5165de5397e3b1a23e8c4548459f7c7e9d8559a0cb9274ab0` | `bfa5ce1e0e292cc5165de5397e3b1a23e8c4548459f7c7e9d8559a0cb9274ab0` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_protocol_system.so` | `61b854ed743207e00c41cb6fe7063fbff02fa548e0428b83ac4af03db9db624a` | `61b854ed743207e00c41cb6fe7063fbff02fa548e0428b83ac4af03db9db624a` | `61b854ed743207e00c41cb6fe7063fbff02fa548e0428b83ac4af03db9db624a` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_recovery.so` | `0d732eb29b77628eb76db474f83bc5f27a87ebd4f89d0e89026245b0de28a4b4` | `0d732eb29b77628eb76db474f83bc5f27a87ebd4f89d0e89026245b0de28a4b4` | `0d732eb29b77628eb76db474f83bc5f27a87ebd4f89d0e89026245b0de28a4b4` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_resource.so` | `4df7a075b43f7163ff3ad4978f7aea897ec78b59dcdc41f72257489bf46d532c` | `4df7a075b43f7163ff3ad4978f7aea897ec78b59dcdc41f72257489bf46d532c` | `4df7a075b43f7163ff3ad4978f7aea897ec78b59dcdc41f72257489bf46d532c` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_slots_handover.so` | `7483afa9b46cd6758fa69af135b68971652f64efac023eca076e1172b3277fbd` | `7483afa9b46cd6758fa69af135b68971652f64efac023eca076e1172b3277fbd` | `7483afa9b46cd6758fa69af135b68971652f64efac023eca076e1172b3277fbd` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_store.so` | `cbb9ac074fcac9bf28c128158232d8b2299abc465001925c07643eddf53b127d` | `cbb9ac074fcac9bf28c128158232d8b2299abc465001925c07643eddf53b127d` | `cbb9ac074fcac9bf28c128158232d8b2299abc465001925c07643eddf53b127d` | True |
| `/var/tmp/lv-mps-lead-final6/v111/kplug/kplug_type_system.so` | `f447207b1d75426a8604d6c97453c8aa0c9734fc6d09cc42958a8c99b90015fe` | `f447207b1d75426a8604d6c97453c8aa0c9734fc6d09cc42958a8c99b90015fe` | `f447207b1d75426a8604d6c97453c8aa0c9734fc6d09cc42958a8c99b90015fe` | True |

## Input source SHA-256 (observed, not a lead freeze manifest)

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
| src/v111/kernel/ownership/ownership_service.c | True | `03366473406138d85fbb447051e87151404bddd6f4da6e302dd45f2fd2274bd7` |
| src/v111/plugins/initial/kplug_resource.c | True | `07cd8b506e013a21b9e3b5434bd235f84308911288a321b1c3208804bfdd9fcf` |
| src/v111/kernel/initial/kernel_plugin_manifest.c | True | `0896029040edcdaf2c1b156267b9a6b5a7cf203572d31035f5e2c9ca88cdce88` |
| src/v111/kernel/initial/kernel_plugin_snapshot.c | True | `c4ec3f29f51796e9431f1902bc5a8aeb78825ecf9d036d7666424d776565a439` |
| src/v111/boot/plugin_loader.c | True | `cf00ad4129bf83dd2a3bc87bfb4266a07dcb04af8f5c839d9e0e0a25e0178421` |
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
?? tests/v111/negative/neg_m10_manifest_unlisted.c
?? tests/v111/negative/neg_m10_observer_bridge_contract.c
?? tests/v111/negative/neg_m10_ownership_dual_owner.c
?? tests/v111/negative/neg_m10_ownership_unknown_effect_drain.c
?? tests/v111/negative/neg_m10_task_roles_protocol_scope.c
?? tests/v111/negative/neg_m10_task_roles_unknown_bits.c
?? tests/v111/negative/neg_m10_type_comp
```

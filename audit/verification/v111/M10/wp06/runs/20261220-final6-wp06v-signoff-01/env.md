# WP-06 run environment (20261220-final6-wp06v-signoff-01)

- timestamp: 2026-12-20T09:58:37+08:00
- platform: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- uname: Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64 x86_64 x86_64 GNU/Linux
- cc: cc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
- python: 3.10.12 (main, Dec  2 2026, 15:13:05) [GCC 11.4.0]
- git head: 4963737ba9fff1c252fcb73857815bbb903683f6
- git tracked dirty: True
- git status tracked:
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
```
- build root: /var/tmp/lv-mps-m10-wp06v-signoff-final6 (fresh: True)
- freeze manifest: /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt

## Input SHA-256

- `include/lvmps/kernel/fault.h`: `ec9f1b62db133286e65b02efd424a7b08ba94724a4e65528895cdaa03ec5f27b`
- `include/lvmps/kernel/gate.h`: `bc1cd207d0228deed3d1059f7d78c13ce18c3d31e1977db8535407546fd89a87`
- `src/v111/kernel/cell/gate.c`: `8e385bd0375d891ad7feb24de2fe102e56bde1c5d236bfd060f19eb500640765`
- `src/v111/kernel/fault/fault_service.c`: `39071c4dd1b9920bb2fa5de08336eee084c363038e708298320a4d5348352135`
- `src/v111/kernel/fault/gate_fault_bridge.c`: `f7975c53071352afba2f72b64c8da6e44d6f8fc3fa4c051f31d2ede7facdbca6`
- `src/v111/internal/fault/fault_internal.h`: `362a93a07b882831572c815f90aeb8923130a6dbafd694e820ec2f73c1d43a89`
- `src/v111/internal/fault/gate_fault_bridge.h`: `0c1f1365b0942f2c48a7375cc383a787ad5ab98b5a4c6dd6aeeebd9b247a5df9`
- `src/v111/internal/cell/gate_internal.h`: `e91c89eb924211f06e056be4a689ceb7fe7d1a86e532ab5d834bf77a934a7c1f`
- `tests/v111/independent/m10/wp06/probes/wp06_fixture.c`: `1cb94d0a913179c71d828636a6f658642effbe56caa5c7aa293748389d8104ff`
- `tests/v111/independent/m10/wp06/probes/wp06_fixture.h`: `b1f912696b0afab849c646e7b3382e7e953d23949cbf83eec458ddbabff653cc`
- `tests/v111/independent/m10/wp06/probes/wp06_p01_gate_observer.c`: `3d844ec6718a76d07cb5a2246f702f7e1d472428df0d984ec96c30bd8df664cd`
- `tests/v111/independent/m10/wp06/probes/wp06_p02_bridge_capacity.c`: `05f32b171c8dbdab4e418aa47c750fde593c9fc342b42e7fa65d08115d1e9311`
- `tests/v111/independent/m10/wp06/probes/wp06_p03_hotpath.c`: `0bde68dc648e9a45a90f973b1ed9c68e008a76625280c0b1fedad647c193efa7`
- `tests/v111/independent/m10/wp06/probes/wp06_probe_common.c`: `011cbe9ead9b2b43d325ef43a222907fd4d754ea39e992725a3e2fa4302e2835`
- `tests/v111/independent/m10/wp06/probes/wp06_probe_common.h`: `f77f14217d0d6772e2cc835dfad0a206b9d394a60bb1d7901f1dd89ed21ab703`
- `tests/v111/independent/m10/wp06/scripts/build_probes.sh`: `3ec48c1ec1c1e94270524cfb5424950fe73b7bfe2f83f71efbc14e70ee75333c`
- `tests/v111/independent/m10/wp06/scripts/run_all.py`: `51c03b63a699513a246b8e31fa1838fb98c967346ba97cd701eb25f1040c9875`
- `tests/v111/independent/m10/wp06/scripts/run_binaries.sh`: `00030476f3a25c148cff786bc0bbfafc673938d58ed011fc41ecef476436ba45`
- `tests/v111/independent/m10/wp06/scripts/static_surface_probe.py`: `686f597cfd73d4ed57ac7ab7a3bfe8036530ab00285004d6f15fa01424208761`

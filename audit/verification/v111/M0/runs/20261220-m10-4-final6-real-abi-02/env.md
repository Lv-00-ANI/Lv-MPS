# M0 independent verification environment

- run_id: 20261220-m10-4-final6-real-abi-02
- backend: real-abi
- started_utc: 2026-12-20T02:09:57Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: 4963737ba9fff1c252fcb73857815bbb903683f6
- worktree_dirty: True
- tree_hash: 666aaaf84c80a62c
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m10-4-m0-final6-02/real-abi
- v111_lib: /var/tmp/lv-mps-m10-4-m0-final6-02/real/build/v111/liblvmps_v111.a
- v111_lib_sha256: 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
GNU Make 4.3
git version 2.34.1
~~~

## oracle / independence

- Oracle: D13 v1.11 (Appendix B/C, 14/16/17-19), P-013 D1-D4/D9, architecture 3.4/18/19,
  T5 G0/G1 and the independent oracles in audit/verification/v111/M0/oracle/.
- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.
- Model-backed P01-P05 runs are probe self-tests/mutation controls only and are never counted as acceptance.

## commands

~~~sh
python3 tests/v111/independent/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m10-4-m0-final6-02 --run-id 20261220-m10-4-final6-real-abi-02 --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binaries/scripts SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

## freeze-sha (all manifest entries; final6 = 25)

- manifest: /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt
- checked=25 expected_entries=25 all_match=True mismatches=0
- MATCH 85f461b0438dd5c9bbacce79623bd4a07c4486368a0ec62d3bd9d6f15ced18a3 /var/tmp/lv-mps-lead-final6/v111/liblvmps_v111.a
- MATCH 360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83 /var/tmp/lv-mps-lead-final6/v111/libcic.a
- MATCH 448ea3afa6bb511a26b769c68d47e203585878785e11219222d9b4fea1b3302f /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_artifact.so
- MATCH 560c24b6679e3f094c2c0e6ae095e9b54c3525c85ff47c8832c0a7ada669ba08 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_base_checkers.so
- MATCH 7ca48f46713e4f5037c0f412751b6396c378672f8175f3037941ffee338df32b /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_base_types.so
- MATCH de0ef508f40f67289b126a1d6891076a4c1ee8c8d91d8d02257320205fc378eb /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_boot_update.so
- MATCH d2bd4fb912460de9850dff1cc226687ef86f1b776ba362fe6327c4b7d28e5ad8 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_bridge.so
- MATCH 62c14889330cb40c3c576781cd5cafaf6ca01f67c7b227cac53b49e442d92230 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_bridge_python.so
- MATCH aa981cc1d95a4e19b5208c0bafb602344d25ab19930cc7bb0b0535d5776d1720 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_constraint.so
- MATCH 8940828cb9c9d619a10a25dc140c5b9d6645913c5a1c64ac9c542d9c535df7b9 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_control.so
- MATCH 07893aad95f67d7b32809a2a63ddfbbf125116b705131418846150947e15a4ad /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_decider_cic.so
- MATCH 3feac04e4d2e905dda41c194ae04caa78ae06603636fda59326a271c233100b1 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_deps.so
- MATCH 26acfd2baa3d05f8d22535c8fab3ee3c91097942533528871020f0d49dd88fc9 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_diag.so
- MATCH fb186b2293a49a80bc2558c52cae8729ea467ba1acff144b2087732b9ab1e335 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_effects.so
- MATCH 43d6c8dceeee34954e7fd4195b4ed41c52faef9dc7fcb879abcc3fa40b9be1e8 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_faults.so
- MATCH 549d1927c31db1247ec65e06826a3a488aa7b48a35f0ceeb8e76418c51506dcc /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_kernel_auth.so
- MATCH f9ee69a361151339e0d807729f05be2788f6da519ce9c2592888a0040246499a /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_lifecycle.so
- MATCH 47d72213e5fd1c14318a3f6dec19800032728fdaec5d56038d71c993e14cbc99 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_meta_loader.so
- MATCH bfa5ce1e0e292cc5165de5397e3b1a23e8c4548459f7c7e9d8559a0cb9274ab0 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_outbox.so
- MATCH 61b854ed743207e00c41cb6fe7063fbff02fa548e0428b83ac4af03db9db624a /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_protocol_system.so
- MATCH 0d732eb29b77628eb76db474f83bc5f27a87ebd4f89d0e89026245b0de28a4b4 /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_recovery.so
- MATCH 4df7a075b43f7163ff3ad4978f7aea897ec78b59dcdc41f72257489bf46d532c /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_resource.so
- MATCH 7483afa9b46cd6758fa69af135b68971652f64efac023eca076e1172b3277fbd /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_slots_handover.so
- MATCH cbb9ac074fcac9bf28c128158232d8b2299abc465001925c07643eddf53b127d /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_store.so
- MATCH f447207b1d75426a8604d6c97453c8aa0c9734fc6d09cc42958a8c99b90015fe /var/tmp/lv-mps-lead-final6/v111/kplug/kplug_type_system.so

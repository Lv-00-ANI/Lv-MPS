# M6b independent verification environment

- run_id: 20261219-e1f1a39dc7b5-dirty-f49bc1b5-real-abi-01
- backend: real-abi
- started_utc: 2026-12-18T21:59:57Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: f49bc1b544db1dd3
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m6bv-dry/lib
- v111_lib: /var/tmp/lv-mps-m6bv-dry/lib/v111/liblvmps_v111.a
- v111_lib_sha256: ba367f56d48aae635d7064b8ed50a3a73377c6fb6c621d0f456c89f87fbb07e8
- libcic_sha256: fba3893013a37ddfb33756b2e79f3689bb5624442340dac3f372c644531ac0b0
- kplug_sha256:
  - kplug_type_system.so: 96e73a486efe7ed92c5d1df7941e256981824bd6260dd4ef69fb41929fddebb6
  - kplug_base_types.so: d8b2f9ba200f52c6b3e257d6c520ef15c20e232415f3ffbf5aefb65c381e7714
  - kplug_base_checkers.so: d638aea1d658fd8009e598dda9a30c82818f0bcaabd5a903f04d8fa5aac23e31
  - kplug_meta_loader.so: 9138fd17924a34a42072369e081457fcc51a5048ee806a6c97b7ea8778f0ef89
  - kplug_kernel_auth.so: 39718f139b7272dfaf246aaa933726bec23b559257a7c3c153baaa56e4735dd9
  - kplug_constraint.so: b72125e912e42a3d06a681049c7104bf69a1266be9559b3c95372b6c45a3b67e
  - kplug_decider_cic.so: c8178097b09d80008276b2c8a3e86675e73c5b0312825956c918d88169872073

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0
GNU Make 4.3
git version 2.34.1
~~~

## oracle / independence

- Oracle: D13 v1.11 (10.4/10.6, 11, 12.1-12.5, 15.4, 18, Appendix B/C),
  P-013 (D5/D6/D7/D9), T5 MPS-12/14/15/18/32/54, frozen M6b/M0/M1/M2/M3/M4 public
  headers, lead D-1..D-12 and L0-M6b-01, and audit/verification/v111/M6b/oracle/O1-O9.
- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.
- Independent model: FNV-1a 64, SHA-256, LVMPS-RM, LVMPS-BR, binding canonical bytes,
  LVMPS-TS header/hashes and first-diff are reimplemented in tests/v111/independent/m6b/probes/m6b_model.c.
- D-3/D-4 input records are built through documented helper entries and checked independently
  for public magic/digest/anchoring; internal codecs are not used as oracle.
- Scope: M6b slice only; planning/self-check runs never count as acceptance.

## commands

~~~sh
python3 tests/v111/independent/m6b/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6bv-dry
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.
- Scratch repositories/stores/artifacts and probe binaries live under /var/tmp; no repo build artifacts are modified.

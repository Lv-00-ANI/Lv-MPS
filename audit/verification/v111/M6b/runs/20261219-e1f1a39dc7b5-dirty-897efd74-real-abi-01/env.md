# M6b independent verification environment

- run_id: 20261219-e1f1a39dc7b5-dirty-897efd74-real-abi-01
- backend: real-abi
- started_utc: 2026-12-18T23:07:32Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 897efd7422287c78
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m6bv-signoff/lib
- v111_lib: /var/tmp/lv-mps-m6bv-signoff/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 88cdd725044feffe12e3b3a37349ba6b982447f390f1d700853254b757c66b9b
- libcic_sha256: 360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83
- kplug_sha256:
  - kplug_type_system.so: 98abc94a32beda6e18c421086ef95a66ce397cea70a2d2f9fc9e50730d54c321
  - kplug_base_types.so: 5cc2495e8d4407c7953aa471d63a4800de531bf2321ae6c9321d996c8ae2edf8
  - kplug_base_checkers.so: c020c2eb9a6ff441f98704deeddbd4250840af1fd2e8c8a0b5e62232f4357a7d
  - kplug_meta_loader.so: a0fb0d363692236a95a4dd861eb2f6527805a304e1bf168922238827845ce949
  - kplug_kernel_auth.so: e8b51e0cecaf9175945a5fbdfd27c5721c6778180f8807b728b08308fd312334
  - kplug_constraint.so: 91090dfffc21de6319cc145bd1584cc1c06d80f2bd7df8c8fa2132e373cf1030
  - kplug_decider_cic.so: 5d9850f6264582590eae0e1eb7b862a5383e347a7f8dbaac8c531781d961f69f

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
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
python3 tests/v111/independent/m6b/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m6bv-signoff
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.
- Scratch repositories/stores/artifacts and probe binaries live under /var/tmp; no repo build artifacts are modified.

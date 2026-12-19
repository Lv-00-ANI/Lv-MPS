# M6b independent verification environment

- run_id: 20261219-e1f1a39dc7b5-dirty-f49bc1b5-planning-01
- backend: planning
- started_utc: 2026-12-18T21:57:11Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: f49bc1b544db1dd3
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m6bv-plan/lib
- v111_lib: None
- v111_lib_sha256: None
- libcic_sha256: None
- kplug_sha256:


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
python3 tests/v111/independent/m6b/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m6bv-plan
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.
- Scratch repositories/stores/artifacts and probe binaries live under /var/tmp; no repo build artifacts are modified.

# M2 independent verification environment

- run_id: m9-final4-compat-real-abi-01
- backend: real-abi
- started_utc: 2026-12-19T05:59:45Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 1ac09a9f2c867f6a
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m9-m2-compat/lib
- v111_lib: /var/tmp/lv-mps-m9-m2-compat/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
GNU Make 4.3
git version 2.34.1
~~~

## oracle / independence

- Oracle: D13 v1.11 (5.1/5.4/6.3/6.5/7/9.5/11/12/17/19/20, Appendix B/C), P-013 D2/D3/D7/D9,
  T5 MPS-41/42/43/45/47 and section 1-2, architecture report section 7/11, frozen M2 public
  headers/contract (L0-04..07 + L0-M2-01/02), and audit/verification/v111/M2/oracle/O1-O10.
- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.
- Scope: M2 slice only (MPS-41/42/43/45/47 M2 slice); planning/self-check runs never count as acceptance.
- P04 fresh fixtures: kplug dirs copied to /var/tmp and booted independently (M2 decider is single-instance
  per .so mapping); equivalent to a fresh process loading the same plugin path for snapshot/binding logic,
  NOT a claim of product cross-process recovery (M6b/M8); no repository build artifact is modified.

## commands

~~~sh
python3 tests/v111/independent/m2/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m2-compat --runs-dir /var/tmp/lv-mps-m9-runs/M2 --run-id m9-final4-compat-real-abi-01
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

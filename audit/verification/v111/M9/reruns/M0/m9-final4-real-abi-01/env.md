# M0 independent verification environment

- run_id: m9-final4-real-abi-01
- backend: real-abi
- started_utc: 2026-12-19T05:34:38Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 1ac09a9f2c867f6a
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m9-m0/real-abi
- v111_lib: /var/tmp/lv-mps-m9-m0/real/build/v111/liblvmps_v111.a
- v111_lib_sha256: 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f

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
python3 tests/v111/independent/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m0 --runs-dir /var/tmp/lv-mps-m9-runs/M0 --run-id m9-final4-real-abi-01
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binaries/scripts SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

# M0 independent verification environment

- run_id: 20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03
- backend: real-abi
- started_utc: 2026-12-18T08:23:53Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 467bc26dbbf91fe7
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m0v/real-abi
- v111_lib: /var/tmp/lv-mps-m0v/real/build/v111/liblvmps_v111.a
- v111_lib_sha256: 58c18feb0670dddb23b8521d0e6df7744a54665af1be1764beafe9b067903584

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0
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
python3 tests/v111/independent/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m0v
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binaries/scripts SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

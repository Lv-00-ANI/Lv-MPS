# M1 independent verification environment

- run_id: 20261218-e1f1a39dc7b5-dirty-5a999bc3-real-abi-01
- backend: real-abi
- started_utc: 2026-12-18T12:55:56Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 5a999bc3694c3f6b
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m1v/lib
- v111_lib: /var/tmp/lv-mps-m1v/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 11f33324b605dab3a7adc3e1534f22a18a33e2b0a2ab39b7c90c66f1a4e61a77

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0
GNU Make 4.3
git version 2.34.1
~~~

## oracle / independence

- Oracle: D13 v1.11 (5.1/5.4/6/7/8/12.5/17/18/19, Appendix B/C), P-013 D1-D4/D7/D9,
  T5 G0-G2 and MPS-05/06/23/29/35/41/44/50/51/52, and audit/verification/v111/M1/oracle/O1-O8.
- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.
- M1 is restricted-mode minimal closure; planning/self-check runs never count as acceptance.

## commands

~~~sh
python3 tests/v111/independent/m1/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m1v
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

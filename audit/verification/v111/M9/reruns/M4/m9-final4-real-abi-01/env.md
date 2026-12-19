# M4 independent verification environment

- run_id: m9-final4-real-abi-01
- backend: real-abi
- started_utc: 2026-12-19T05:30:49Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 4ef41b76e1659600
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m9-m4/lib
- v111_lib: /var/tmp/lv-mps-m9-m4/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f
- kplug_dir: /var/tmp/lv-mps-m9-m4/lib/v111/kplug

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
GNU Make 4.3
git version 2.34.1
~~~

## oracle / independence

- Oracle: D13 v1.11 (6.1-6.7/7/8/9.5/10.4/10.6/12.1/12.5/19.1-19.4, Appendix C),
  P-013 D3/D4/D7/D9, T5 MPS-33/34/39/40/46/51/54, architecture report 6/8/10/18,
  frozen M4 five headers + v111-m4-contract-review.md rulings, and
  audit/verification/v111/M4/oracle/O1-O10.
- No implementation expected table, implementation test assertion, tests/negative/expected.json
  or old 309 result is used as oracle. Probes use public headers/loader/resolve and the public
  bind_provider ABI with probe-local user provider ops; no src/v111/internal include.
- Scope: M4 slice only (MPS-33/34/39/40/46/51/54 M4 slice); planning/self-check runs never count as acceptance.
- build_skipped: False (diagnostic runs with prebuilt lib are not signoff evidence).

## commands

~~~sh
python3 tests/v111/independent/m4/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m4 --runs-dir /var/tmp/lv-mps-m9-runs/M4 --run-id m9-final4-real-abi-01
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

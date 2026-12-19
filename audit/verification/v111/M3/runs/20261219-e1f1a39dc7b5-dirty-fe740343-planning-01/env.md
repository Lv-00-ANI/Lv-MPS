# M3 independent verification environment

- run_id: 20261219-e1f1a39dc7b5-dirty-fe740343-planning-01
- backend: planning
- started_utc: 2026-12-18T18:52:28Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: fe7403436d15efb7
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m3v-plan/lib
- v111_lib: None
- v111_lib_sha256: None
- kplug_sha256:


## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0
GNU Make 4.3
git version 2.34.1
~~~

## oracle / independence

- Oracle: D13 v1.11 (3.2/5.1-5.4/6.1/8.2/9.1-9.5/10.2-10.5/17.4/18.2, Appendix A.4/B/C),
  P-013 (D1/D3/D6/D8/D9), T5 MPS-01/04/10/11/21/25/26/27/30/45/47, frozen M3/M1/M2 public
  headers and contract review, and audit/verification/v111/M3/oracle/O1-O9.
- No implementation expected table, tests/negative/expected.json or old 309 result is used as oracle.
- Scope: M3 slice only; planning/self-check runs never count as acceptance.

## commands

~~~sh
python3 tests/v111/independent/m3/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m3v-plan
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

# M3 independent verification environment

- run_id: m9-final4-real-abi-01
- backend: real-abi
- started_utc: 2026-12-19T05:29:18Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 4ef41b76e1659600
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m9-m3/lib
- v111_lib: /var/tmp/lv-mps-m9-m3/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f
- kplug_sha256:
  - kplug_protocol_system.so: 3b51537e4d461f5aff1418b90ec83a2c5aea538dc2af3b6294554b7105bf5965
  - kplug_slots_handover.so: 57bd7458e15fe12c3ee519e88497cc2b91bfef73dffde79548371ea68a6684bf
  - kplug_lifecycle.so: 06b6dbf2b76cf2e1940d66ccbd13f2a0def43bf8e4b9fbaa617ea56efaf440ec
  - kplug_meta_loader.so: a0fb0d363692236a95a4dd861eb2f6527805a304e1bf168922238827845ce949
  - kplug_type_system.so: 98abc94a32beda6e18c421086ef95a66ce397cea70a2d2f9fc9e50730d54c321

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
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
python3 tests/v111/independent/m3/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m3 --runs-dir /var/tmp/lv-mps-m9-runs/M3 --run-id m9-final4-real-abi-01
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

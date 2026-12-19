# M3 independent verification environment

- run_id: 20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01
- backend: real-abi
- started_utc: 2026-12-18T19:40:04Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: fe7403436d15efb7
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m3v-signoff/lib
- v111_lib: /var/tmp/lv-mps-m3v-signoff/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 973bc31004ac0201b2794102c1f46d4edd3bd8ece0dce23d6c543a3a5ad8dc50
- kplug_sha256:
  - kplug_protocol_system.so: 458a9dfe74742cfdff5165fd17ec3f741d836be013401e19de1d854c33c50714
  - kplug_slots_handover.so: 3ea14745bfa7e96e027133661129367bc6f64cabae4095fc791d80067adcc5a4
  - kplug_lifecycle.so: b509475bf15b0a58eee7f0410c43c9b0b63165e213ea4e372369640c116e8da0
  - kplug_meta_loader.so: 087fb3e2a2fffefc660e2efdc4f49f5c906e97f41596943d022b371e0abc3a5b
  - kplug_type_system.so: 902c75d888434552ded6da653c6ae8c3c6a9e9986b4d2badaa769f12f0529d00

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
python3 tests/v111/independent/m3/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m3v-signoff
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

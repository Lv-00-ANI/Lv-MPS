# M7 independent verification environment

- run_id: m9-final4-real-abi-01
- backend: real-abi
- started_utc: 2026-12-19T05:33:39Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 1ac09a9f2c867f6a
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m9-m7/lib
- v111_lib: /var/tmp/lv-mps-m9-m7/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f
- c_fixture_sha256: 3772788b4c9ef377bc7f46d38341eead8824f778b7ead1c67656117b5e8237d3

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
GNU Make 4.3
git version 2.34.1
Python 3.10.12
~~~

## oracle / independence

- Oracle: D13 v1.11 (11/14/17/6.7/8.4, Appendix C), P-013 D3/D6/D7/D9,
  T5 MPS-13/17/29, architecture report 12/14/18, frozen include/lvmps/{bridge,abi,common,plugin/*}.h,
  M7 contract (src/v111/kernel/bridge/README.md, internal/bridge/bridge_service.h),
  and audit/verification/v111/M7/oracle/O1-O10.
- Probes include public headers, the documented M7 service surface (bridge_service.h), local headers, standard/CPython headers.
  No other src/v111/internal include; no implementation test assertion, no tests/negative/expected.json, no old 309,
  no m7-bridge self-built tests/v111/independent/m7/** reused as oracle.
- Fixtures are probe-owned (tests/v111/independent/m7v/fixtures); real CPython 3.10 + real liblvmps_v111.a + real C .so.
- Scope: M7 slice only (MPS-13/17/29 M7 slice); planning/self-check runs never count as acceptance.
- build_skipped: False (diagnostic runs with prebuilt lib are not signoff evidence).

## commands

~~~sh
python3 tests/v111/independent/m7v/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m9-m7 --runs-dir /var/tmp/lv-mps-m9-runs/M7 --run-id m9-final4-real-abi-01
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.
- Probe runtime writes only /var/tmp/M7V_* temp files and this run directory; the repository is not modified.

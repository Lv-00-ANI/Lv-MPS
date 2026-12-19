# M7 independent verification environment

- run_id: 20261219-e1f1a39dc7b5-dirty-2d0c3efd-real-abi-04
- backend: real-abi
- started_utc: 2026-12-18T21:16:48Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- worktree_dirty: True
- tree_hash: 2d0c3efde67dcb8d
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m7v-pre/lib
- v111_lib: /var/tmp/lv-mps-m7v-pre/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 072dc76d6ceae4f9b7a1dffa49646e3e6afa046aa0f3fc99f104165c117125b7
- c_fixture_sha256: 4a3aee6aa5a162c4fd0433a809bb32b161ce703c0368b494d8476bdb486936a5

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0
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
python3 tests/v111/independent/m7v/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m7v-pre
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.
- Probe runtime writes only /var/tmp/M7V_* temp files and this run directory; the repository is not modified.

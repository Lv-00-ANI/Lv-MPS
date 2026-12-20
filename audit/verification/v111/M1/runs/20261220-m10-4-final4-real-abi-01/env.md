# M1 independent verification environment

- run_id: 20261220-m10-4-final4-real-abi-01
- backend: real-abi
- started_utc: 2026-12-19T23:37:32Z
- host: Linux-6.18.33.2-microsoft-standard-WSL2-x86_64-with-glibc2.35
- repo_root: /mnt/c/Users/xingg/Desktop/lv-MPS
- git_commit: 4963737ba9fff1c252fcb73857815bbb903683f6
- worktree_dirty: False
- tree_hash: e3b0c44298fc1c14
- python: 3.10.12
- build_dir: /var/tmp/lv-mps-m10-4-m1-final/lib
- v111_lib: /var/tmp/lv-mps-m10-4-m1-final/lib/v111/liblvmps_v111.a
- v111_lib_sha256: 58c6f88782971d187c1e9ced5f03015c998df8e5a254dbdb24d2425688b2b5e8

## toolchain

~~~text
Linux localhost 6.18.33.2-microsoft-standard-WSL2 #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026 x86_64
gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0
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
python3 tests/v111/independent/m1/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m10-4-m1-final --run-id 20261220-m10-4-final4-real-abi-01 --freeze-sha /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M9/freeze-sha-final4.txt
~~~

## evidence policy

- Evidence is append-only; this run directory was created exclusively and will not be overwritten.
- Probe binary/script SHA-256 are recorded in result.json; raw stdout/stderr are in raw/.

## freeze-sha (15-item final4 manifest)

- manifest: /mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M9/freeze-sha-final4.txt
- checked=15 expected_entries=15 all_match=False mismatches=1
- MISMATCH 58c6f88782971d187c1e9ced5f03015c998df8e5a254dbdb24d2425688b2b5e8 lib/v111/liblvmps_v111.a
- MATCH 360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83 lib/v111/libcic.a
- MATCH c020c2eb9a6ff441f98704deeddbd4250840af1fd2e8c8a0b5e62232f4357a7d lib/v111/kplug/kplug_base_checkers.so
- MATCH 5cc2495e8d4407c7953aa471d63a4800de531bf2321ae6c9321d996c8ae2edf8 lib/v111/kplug/kplug_base_types.so
- MATCH 427abb3fc3198406b32f45690e5713f83552422c6cabce4f35f834d237bbf03c lib/v111/kplug/kplug_boot_update.so
- MATCH 91090dfffc21de6319cc145bd1584cc1c06d80f2bd7df8c8fa2132e373cf1030 lib/v111/kplug/kplug_constraint.so
- MATCH 99bb44c80417972b0a3b9874c9fb9cbd80699e79c8da1813921f854e0152a144 lib/v111/kplug/kplug_control.so
- MATCH 5d9850f6264582590eae0e1eb7b862a5383e347a7f8dbaac8c531781d961f69f lib/v111/kplug/kplug_decider_cic.so
- MATCH 6ea1a30e4d2fe56516b2fe3a7707a48afc959c986d3e9b3b55eb614b06c80b53 lib/v111/kplug/kplug_deps.so
- MATCH e8b51e0cecaf9175945a5fbdfd27c5721c6778180f8807b728b08308fd312334 lib/v111/kplug/kplug_kernel_auth.so
- MATCH 06b6dbf2b76cf2e1940d66ccbd13f2a0def43bf8e4b9fbaa617ea56efaf440ec lib/v111/kplug/kplug_lifecycle.so
- MATCH a0fb0d363692236a95a4dd861eb2f6527805a304e1bf168922238827845ce949 lib/v111/kplug/kplug_meta_loader.so
- MATCH 3b51537e4d461f5aff1418b90ec83a2c5aea538dc2af3b6294554b7105bf5965 lib/v111/kplug/kplug_protocol_system.so
- MATCH 57bd7458e15fe12c3ee519e88497cc2b91bfef73dffde79548371ea68a6684bf lib/v111/kplug/kplug_slots_handover.so
- MATCH 98abc94a32beda6e18c421086ef95a66ce397cea70a2d2f9fc9e50730d54c321 lib/v111/kplug/kplug_type_system.so
- MISMATCH lib/v111/liblvmps_v111.a want=280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f got=58c6f88782971d187c1e9ced5f03015c998df8e5a254dbdb24d2425688b2b5e8

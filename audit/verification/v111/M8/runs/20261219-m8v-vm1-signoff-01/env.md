# M8 run 20261219-m8v-vm1-signoff-01

- date_utc: 2026-12-19T05:29:47Z
- backend: real-abi
- acceptance: true (signoff)
- git_head: e1f1a39dc7b5057e27a200eda804ed88c39ea408
- tree_hash: bcb3b96f20d716dc (sha256(git status --porcelain || git diff --binary)[:16])
- dirty: yes
- kernel: Linux version 6.18.33.2-microsoft-standard-WSL2 (root@f1bbfb02316b) (gcc (GCC) 13.2.0, GNU ld (GNU Binutils) 2.41) #1 SMP PREEMPT_DYNAMIC Thu Jun 18 21:54:43 UTC 2026
- python: 3.10.12 (main, Dec  2 2026, 15:13:05) [GCC 11.4.0]
- build_root: /var/tmp/lv-mps-m8v-signoff
- budget_declared: False (U9: observations only; MPS-17 not pass)
- closes_any_mps_or_gate: false (MPS-12/48 partial/blocked; MPS-17 budget undeclared)

## artifact sha256

- 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f  lib/v111/liblvmps_v111.a
- 360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83  lib/v111/libcic.a
- c020c2eb9a6ff441f98704deeddbd4250840af1fd2e8c8a0b5e62232f4357a7d  lib/v111/kplug/kplug_base_checkers.so
- 5cc2495e8d4407c7953aa471d63a4800de531bf2321ae6c9321d996c8ae2edf8  lib/v111/kplug/kplug_base_types.so
- 427abb3fc3198406b32f45690e5713f83552422c6cabce4f35f834d237bbf03c  lib/v111/kplug/kplug_boot_update.so
- 91090dfffc21de6319cc145bd1584cc1c06d80f2bd7df8c8fa2132e373cf1030  lib/v111/kplug/kplug_constraint.so
- 99bb44c80417972b0a3b9874c9fb9cbd80699e79c8da1813921f854e0152a144  lib/v111/kplug/kplug_control.so
- 5d9850f6264582590eae0e1eb7b862a5383e347a7f8dbaac8c531781d961f69f  lib/v111/kplug/kplug_decider_cic.so
- 6ea1a30e4d2fe56516b2fe3a7707a48afc959c986d3e9b3b55eb614b06c80b53  lib/v111/kplug/kplug_deps.so
- e8b51e0cecaf9175945a5fbdfd27c5721c6778180f8807b728b08308fd312334  lib/v111/kplug/kplug_kernel_auth.so
- 06b6dbf2b76cf2e1940d66ccbd13f2a0def43bf8e4b9fbaa617ea56efaf440ec  lib/v111/kplug/kplug_lifecycle.so
- a0fb0d363692236a95a4dd861eb2f6527805a304e1bf168922238827845ce949  lib/v111/kplug/kplug_meta_loader.so
- 3b51537e4d461f5aff1418b90ec83a2c5aea538dc2af3b6294554b7105bf5965  lib/v111/kplug/kplug_protocol_system.so
- 57bd7458e15fe12c3ee519e88497cc2b91bfef73dffde79548371ea68a6684bf  lib/v111/kplug/kplug_slots_handover.so
- 98abc94a32beda6e18c421086ef95a66ce397cea70a2d2f9fc9e50730d54c321  lib/v111/kplug/kplug_type_system.so

## freeze comparison
- file: audit/verification/v111/M8/freeze-sha-vm1.txt; checked=15 all_match=True

# M0 independent verification summary - 20261218-e1f1a39dc7b5-dirty-467bc26d-real-abi-03

- backend: **real-abi**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=467bc26dbbf91fe7
- v111 lib sha256: 58c18feb0670dddb23b8521d0e6df7744a54665af1be1764beafe9b067903584

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M0-P01 | pass | 9/9 | 9/0/0 |  |
| M0-P02 | pass | 10/10 | 10/0/0 |  |
| M0-P03 | pass | 12/12 | 12/0/0 |  |
| M0-P04 | pass | 7/7 | 7/0/0 |  |
| M0-P05 | blocked | 1/0 | 0/0/1 | L0_real_backend_uses_P15 |
| M0-P06 | pass | 33/33 | 33/0/0 |  |
| M0-P07 | pass | 8/8 | 8/0/0 |  |
| M0-P08 | pass | 5/5 | 5/0/0 |  |
| M0-P09 | pass | 5/5 | 5/0/0 |  |
| M0-P10 | pass | 6/6 | 6/0/0 |  |
| M0-P11 | pass | 9/9 | 9/0/0 |  |
| M0-P12 | pass | 18/18 | 18/0/0 |  |
| M0-P13 | pass | 8/8 | 8/0/0 |  |
| M0-P14 | pass | 12/12 | 12/0/0 |  |
| M0-P15 | pass | 10/10 | 10/0/0 |  |
| M0-P16 | pass | 12/12 | 12/0/0 |  |

## M0 exit criteria

| unit | status |
|---|---|
| EC1 固定点 | 通过 |
| EC2 调用门 | 通过 |
| EC3 故障事实 | 通过 |
| EC4 构建锁与树隔离 | 通过 |
| EC5 合成内核插件装载 | 通过 |
| EC6 旧 309 不计 | 通过 |
| EC7 诊断/证据自检 | 通过 |

## verdict

- **M0: 全部验收单元通过**（仍需 lead 复跑与用户审批；不自动等于 MPS 整项通过）。

## uncovered

- Stage-0 A1-A3 candidate checks, old-generation retention/rollback/roll-forward, and meta-process rebuild are M6c (not M0); P16 verifies the M0 A0 boot attempt only (select/verify/load_initial/commit/abort, trusted commit, dev/release profile consistency, no signature verification).
- physical power-loss durability (fault log is M0 in-memory; durable reporting is M6a), multi-process Stage-0 supervision, git supply primitive/write path and full kernel-plugin ABI matrix are outside this M0 probe scope.
- MPS-16/17/29/30/35/44/50/51/52 only receive M0-level pre-verification here; none is a full pass.
- model-selftest runs are probe logic/mutation controls only and never count as implementation evidence.
- Adapter-backed P05 is a model-only abstract-port probe and is reported blocked; real loader evidence is the direct public-ABI probe M0-P15.
- The abstract-port gate adapter invokes the target callback directly after admit (it does not exercise lvmps_gate_invoke's callback path); M0-P14 direct probe exercises the real invoke path, hooks, version revalidation and finish semantics.

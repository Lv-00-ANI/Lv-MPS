# M0 independent verification summary - 20261218-e1f1a39dc7b5-dirty-467bc26d-model-selftest-01

- backend: **model-selftest**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=467bc26dbbf91fe7
- v111 lib sha256: None

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M0-P01 | pass | 5/5 | 5/0/0 |  |
| M0-P02 | pass | 7/7 | 7/0/0 |  |
| M0-P03 | pass | 10/10 | 10/0/0 |  |
| M0-P04 | pass | 4/4 | 4/0/0 |  |
| M0-P05 | pass | 7/7 | 7/0/0 |  |
| M0-P09 | pass | 5/5 | 5/0/0 |  |

## M0 exit criteria

| unit | status |
|---|---|
| EC1 固定点 | 未执行（仅模型自检，非验收） |
| EC2 调用门 | 未执行（仅模型自检，非验收） |
| EC3 故障事实 | 未执行（仅模型自检，非验收） |
| EC4 构建锁与树隔离 | 未执行 |
| EC5 合成内核插件装载 | 未执行（仅模型自检，非验收） |
| EC6 旧 309 不计 | 未执行（构建/证据探针未运行） |
| EC7 诊断/证据自检 | 通过 |

## verdict
- **M0: 未执行/未完成**。本次为模型自检与变异对照（证明探针逻辑有效），**不是** v1.11 机制内核验收证据。

## uncovered

- Stage-0 boot A0 path (lvmps_boot_select/verify_image/load_initial/commit/abort) is not yet independently executed; m0-boot stage0 work pending. P15 covers the kernel plugin loader (load/failure cleanup) only.
- physical power-loss durability (fault log is M0 in-memory; durable reporting is M6a), multi-process Stage-0 supervision, git supply primitive/write path and full kernel-plugin ABI matrix are outside this M0 probe scope.
- MPS-16/17/29/30/35/44/50/51/52 only receive M0-level pre-verification here; none is a full pass.
- model-selftest runs are probe logic/mutation controls only and never count as implementation evidence.
- Adapter-backed P05 is a model-only abstract-port probe and is reported blocked; real loader evidence is the direct public-ABI probe M0-P15.
- The abstract-port gate adapter invokes the target callback directly after admit (it does not exercise lvmps_gate_invoke's callback path); M0-P14 direct probe exercises the real invoke path, hooks, version revalidation and finish semantics.

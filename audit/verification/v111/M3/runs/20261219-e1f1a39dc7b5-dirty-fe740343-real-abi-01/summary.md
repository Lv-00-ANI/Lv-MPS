# M3 independent verification summary - 20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01

- backend: **real-abi**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=fe7403436d15efb7
- v111 lib sha256: 973bc31004ac0201b2794102c1f46d4edd3bd8ece0dce23d6c543a3a5ad8dc50

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M3-P01 | pass | 75/75 | 75/0/0 |  |
| M3-P02 | pass | 64/64 | 64/0/0 |  |
| M3-P03 | pass | 45/45 | 45/0/0 |  |
| M3-P04 | pass | 54/54 | 54/0/0 |  |
| M3-P05 | pass | 75/75 | 75/0/0 |  |
| M3-P06 | pass | 82/82 | 82/0/0 |  |
| M3-P07 | pass | 66/66 | 66/0/0 |  |
| M3-P08 | pass | 59/59 | 59/0/0 |  |
| M3-P09 | pass | 12/12 | 12/0/0 |  |
| M3-P10 | pass | 8/8 | 8/0/0 |  |

## M3 acceptance units (EU1-EU9)

| unit | status |
|---|---|
| EU1 协议定义/内容身份/兼容性/模块组谓词 | 通过 |
| EU2 实例/系统/域表/元协议治理 | 通过 |
| EU3 装配九阶段/四段来源/逆序撤回 | 通过 |
| EU4 槽位五态/lease/稳定代理/身份敏感 | 通过 |
| EU5 交接全程/fence/commit 重验/普通 vs 受控 | 通过 |
| EU6 生命周期 stop/drain/END/移交/服务权分离 | 通过 |
| EU7 retire tombstone/引用拒绝/base 不退休/不复活 | 通过 |
| EU8 MPS-21 单元/原子/层号/可达集/环/层号不作优先级 | 通过 |
| EU9 静态面/独立性/无假通过/运行器自检 | 通过 |

## MPS slice mapping (M3 slice only; no item closed)

| MPS | M3 slice status |
|---|---|
| MPS-01 任务与固化插件共享契约 | 通过 |
| MPS-04 协议先于实现，配置可追溯 | 通过 |
| MPS-10 依赖视图在退出期间可追溯 | 通过 |
| MPS-11 交接只有一个有效准入代 | 通过 |
| MPS-21 原子性与引用深度分别计算 | 通过 |
| MPS-25 协议实例可独立组合和替换 | 通过 |
| MPS-26 协议系统与模块组职责分离 | 通过 |
| MPS-27 元协议作用于协议本身 | 通过 |
| MPS-30 除固定点外内核由 C 插件组成 | 通过 |
| MPS-45 统一生命周期与内核/半内核角色 | 通过 |
| MPS-47 交接中的类型/检查/授权兼容 | 通过 |

## verdict

- **M3 在声明范围内通过（M3 切片）**：EU1–EU9 均有真实 public-ABI 证据；不关闭任何 MPS 整项或 G 门。

## uncovered

- M3 切片只补充 MPS-01/04/10/11/21/25/26/27/30/45/47 的 M3 证据；不关闭任何 MPS 整项或 G 门。
- Crash/durability/recovery orchestration, persistent tombstones/retirement records and structure-layer recovery (M6b/M6c) are not covered; M3 retire evidence is in-memory tombstone semantics within the public retire extension.
- Dependency-view D/R/V, incremental refresh and service-resolution strategies (M5); user authorization plugins/multi-source/unrestricted modes (M4); Python bridge (M7); cross-process/isolation/real race stress/performance/TSan (M8) are not covered.
- install_meta A0-A3 actual validation/evidence is M6c; M3 records checks bits and verifies old/current control rules, candidate non-self-validation and audit.
- TRIAL_ONLY is verified only as a slot binding flag exposed at fence and cleared at commit; enforcement on external effects belongs to M6a/callers and is not claimed here.
- Handover revalidation is verified fail-closed against the configured public revalidate hook; the real type/checker/auth binding semantics behind that hook belong to M2/M4.
- M3 service wiring was verified through the public kernel-plugin loader and public configure/instance binding as documented; cross-service assembly stage 8/9 effects are asserted only when the implementation wiring is observable (otherwise recorded BLOCKED, never passed).
- Concurrency is limited to single-process deterministic ordering/interleaving checks; no stress/race/thread-sanitizer coverage.
- Old 309 tests (legacy v1.2), old expected.json and implementation expected tables are excluded from v1.11/M3 evidence and counts.
- Internal recursion termination is not proven by unit structure analysis (limitations flags asserted); face behavior (root not inlining domain rules, faces not replicating selection) is observed structurally/behaviorally only as far as public records expose it.
- Power-loss durability, real release/signing, GPU/Lean and untrusted isolation deployment are external/future (U1-U10).

## notes

- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.
- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。
- Model/planning runs never count as acceptance evidence.

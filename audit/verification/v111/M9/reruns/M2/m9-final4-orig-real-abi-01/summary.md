# M2 independent verification summary - m9-final4-orig-real-abi-01

- backend: **real-abi**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=1ac09a9f2c867f6a
- v111 lib sha256: 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M2-P01 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P02 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P03 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P04 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P05 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P06 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P07 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P08 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P09 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M2-P10 | pass | 11/11 | 11/0/0 |  |
| M2-P11 | pass | 7/7 | 7/0/0 |  |

## M2 acceptance units (EU1-EU8)

| unit | status |
|---|---|
| EU1 类型注册绑定、检查链根/无环/构成对应/自证拒绝 | 阻断 |
| EU2 所有权描述与基础类型目录 | 阻断 |
| EU3 版本化/supersede 与旧实例固定 | 阻断 |
| EU4 检查器预算/依赖/失败关闭/fast-slow | 阻断 |
| EU5 类型快照导出/导入/恢复同绑定/不可伪造/不可复活 | 阻断 |
| EU6 编译检查视图/重验/缓存失效/view_epoch/gate 版本拒绝 | 阻断 |
| EU7 CIC IND/CONSTRUCT/CASE/FIX、判定池/缓存/失效/三态 | 阻断 |
| EU8 生命周期/半内核角色、静态面与无假通过 | 阻断 |

## MPS slice mapping (M2 slice only; no item closed)

| MPS | M2 slice status |
|---|---|
| MPS-41 类型注册绑定 CIC 模型+检查插件 | 阻断 |
| MPS-42 类型模型/检查插件/构成/依赖版本化与恢复 | 阻断 |
| MPS-43 检查插件半内核拦截、最小资源与依赖对应 | 阻断 |
| MPS-45 统一生命周期与内核/半内核角色 | 阻断 |
| MPS-47 交接中的类型/检查/授权兼容 | 阻断 |

## verdict

- **M2 阻断/未完成**：['M2-P01', 'M2-P02', 'M2-P03', 'M2-P04', 'M2-P05', 'M2-P06', 'M2-P07', 'M2-P08', 'M2-P09'] 未执行或待对接；未阻断单元见上表。不得宣称 M2 通过。

## uncovered

- M2 切片只补充 MPS-41/42/43/45/47 的 M2 证据；不关闭任何 MPS 整项或 G2/G3/G4/G6 门。
- Durable git type-snapshot repository/segments/anchors, crash-recovery orchestration (M6b) are not covered; M2 snapshot evidence is canonical bytes/export/import/restore within the public type-system contract.
- Real handover/dual-admission (M3/M6c), user authorization plugins/multi-source/unrestricted mode (M4), protocols/dependency views/withdrawal (M3/M5), Python bridge (M7), cross-process/isolation/performance/TSan (M8) are not covered.
- Kernel update/rollback/A1-A3 self-bootstrap and real CIC version rotation need owner/external inputs (CIC-001/M6c); M2 covers only what the frozen M2 contract exposes.
- M2-observed checker fast-path allocation/syscall instrumention, real performance percentiles and CIC kernel feature gaps (Fix/indexed) that the CIC owner has not implemented are recorded as unsupported fail-closed or uncovered, never as pass.
- Old 309 tests (legacy v1.2), old expected.json and implementation expected tables are excluded from v1.11/M2 evidence and counts.
- Power-loss durability, real release/signing, GPU/Lean and untrusted isolation deployment are external/future (U1-U10) and not covered.

## notes

- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.
- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。
- Model/planning runs never count as acceptance evidence.

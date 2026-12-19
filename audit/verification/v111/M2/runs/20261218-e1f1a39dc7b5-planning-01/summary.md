# M2 independent verification summary - 20261218-e1f1a39dc7b5-planning-01

- backend: **planning**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=False tree=e3b0c44298fc1c14
- v111 lib sha256: None

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M2-P10 | fail | 10/9 | 7/2/1 | S1_plan_oracle_and_focus; S5_scope_honesty_statements; S7_m2_contract_on_disk |
| M2-P11 | pass | 7/7 | 7/0/0 |  |

## M2 acceptance units (EU1-EU8)

| unit | status |
|---|---|
| EU1 类型注册绑定、检查链根/无环/构成对应/自证拒绝 | 未执行（仅探针/运行器自检，非验收） |
| EU2 所有权描述与基础类型目录 | 未执行（仅探针/运行器自检，非验收） |
| EU3 版本化/supersede 与旧实例固定 | 未执行（仅探针/运行器自检，非验收） |
| EU4 检查器预算/依赖/失败关闭/fast-slow | 未执行（仅探针/运行器自检，非验收） |
| EU5 类型快照导出/导入/恢复同绑定/不可伪造/不可复活 | 未执行（仅探针/运行器自检，非验收） |
| EU6 编译检查视图/重验/缓存失效/view_epoch/gate 版本拒绝 | 未执行（仅探针/运行器自检，非验收） |
| EU7 CIC IND/CONSTRUCT/CASE/FIX、判定池/缓存/失效/三态 | 未执行（仅探针/运行器自检，非验收） |
| EU8 生命周期/半内核角色、静态面与无假通过 | 未执行（仅探针/运行器自检，非验收） |

## MPS slice mapping (M2 slice only; no item closed)

| MPS | M2 slice status |
|---|---|
| MPS-41 类型注册绑定 CIC 模型+检查插件 | 失败 |
| MPS-42 类型模型/检查插件/构成/依赖版本化与恢复 | 未执行 |
| MPS-43 检查插件半内核拦截、最小资源与依赖对应 | 失败 |
| MPS-45 统一生命周期与内核/半内核角色 | 未执行 |
| MPS-47 交接中的类型/检查/授权兼容 | 未执行 |

## verdict

- **非验收 run**：planning 仅验证独立探针/运行器/静态面与证据机制，不能作为 M2 实现证据。
- M2 实现验收：**未执行/未完成**。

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

# M1 independent verification summary - 20261218-e1f1a39dc7b5-dirty-a4cd4a17-planning-01

- backend: **planning**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=a4cd4a17f56cbeca
- v111 lib sha256: None

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M1-P10 | pass | 9/9 | 9/0/0 |  |
| M1-P11 | pass | 7/7 | 7/0/0 |  |

## M1 acceptance units (EU1-EU8)

| unit | status |
|---|---|
| EU1 初始材料与启动根 | 未执行（仅探针/运行器自检，非验收） |
| EU2 基础类型/检查器根与无自证 | 未执行（仅探针/运行器自检，非验收） |
| EU3 类型注册 + CIC 最小绑定 | 未执行（仅探针/运行器自检，非验收） |
| EU4 内核默认授权最小 + 默认拒绝 | 未执行（仅探针/运行器自检，非验收） |
| EU5 检查+占用同一提交 | 未执行（仅探针/运行器自检，非验收） |
| EU6 C 直接插件受查 | 未执行（仅探针/运行器自检，非验收） |
| EU7 受限任务准入/拒绝/结算 | 未执行（仅探针/运行器自检，非验收） |
| EU8 故障事实/默认处置/无假通过 | 仅自检；非验收 |

## MPS slice mapping (M1 slice only; no item closed)

| MPS | M1 slice status |
|---|---|
| MPS-05 生效前校验授权包含 | 未执行 |
| MPS-06 额度不得重复消费 | 未执行 |
| MPS-23 服务匹配不能代替运行授权 | 未执行 |
| MPS-29 类型/所有权/约束唯一普遍约束 | 未执行 |
| MPS-35 类型及派生所有权本地强制 | 未执行 |
| MPS-41 类型注册绑定 CIC 模型+检查插件 | 未执行 |
| MPS-44 约束执行独立于类型、默认阻断+报告 | 未执行 |
| MPS-50 默认禁止与无法做出基线 | 未执行 |
| MPS-51 受限/非受限两模式与显式授予 | 未执行 |
| MPS-52 故障事实与处置 | 未执行 |

## verdict

- **非验收 run**：planning 仅验证独立探针/运行器/静态面与证据机制，不能作为 M1 实现证据。
- M1 实现验收：**未执行/未完成**。

## uncovered

- M1 is restricted-mode only: user authorization plugins, multi-source independent authorization, unrestricted grants, cross-object modification and key-binding persistence are M4 (not exercised).
- Full CIC frontend/normalized model/decider pool/cache/recovery and full type snapshot/versioning/recovery are M2; M1 gets minimal type-CIC binding, tri-state, budget and fail-closed evidence only.
- Protocols/assembly/slots/handover/dependency views/effects/outbox/durable fault reporting are M3/M5/M6a; M1 fault evidence is minimal (contract-declared capability), not durability/outbox.
- Stage-0 A1-A3, bootstrap update, meta-process rebuild, cross-process/isolation/performance and Python bridge are M6c/M7/M8; M1 is same-process.
- MPS-05/06/23/29/35/41/44/50/51/52 receive only M1 slice evidence; no MPS item or G2/G3 gate is closed by M1.
- Old 309 tests (legacy v1.2) and old expected.json are excluded from v1.11/M1 evidence and counts.
- Power-loss durability, real release/signing, GPU/Lean and untrusted isolation deployment are external/future (U1-U10) and not covered.

## notes

- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.
- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。
- Model/planning runs never count as acceptance evidence.

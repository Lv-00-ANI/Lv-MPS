# M1 independent verification summary - m9-final4-real-abi-01

- backend: **real-abi**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=1ac09a9f2c867f6a
- v111 lib sha256: 280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M1-P01 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P02 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P03 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P04 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P05 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P06 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P07 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P08 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P09 | blocked | 1/0 | 0/0/1 | blocked_pending_contract_or_implementation |
| M1-P10 | pass | 9/9 | 9/0/0 |  |
| M1-P11 | pass | 7/7 | 7/0/0 |  |

## M1 acceptance units (EU1-EU8)

| unit | status |
|---|---|
| EU1 初始材料与启动根 | 阻断 |
| EU2 基础类型/检查器根与无自证 | 阻断 |
| EU3 类型注册 + CIC 最小绑定 | 阻断 |
| EU4 内核默认授权最小 + 默认拒绝 | 阻断 |
| EU5 检查+占用同一提交 | 阻断 |
| EU6 C 直接插件受查 | 阻断 |
| EU7 受限任务准入/拒绝/结算 | 阻断 |
| EU8 故障事实/默认处置/无假通过 | 阻断 |

## MPS slice mapping (M1 slice only; no item closed)

| MPS | M1 slice status |
|---|---|
| MPS-05 生效前校验授权包含 | 阻断 |
| MPS-06 额度不得重复消费 | 阻断 |
| MPS-23 服务匹配不能代替运行授权 | 阻断 |
| MPS-29 类型/所有权/约束唯一普遍约束 | 阻断 |
| MPS-35 类型及派生所有权本地强制 | 阻断 |
| MPS-41 类型注册绑定 CIC 模型+检查插件 | 阻断 |
| MPS-44 约束执行独立于类型、默认阻断+报告 | 阻断 |
| MPS-50 默认禁止与无法做出基线 | 阻断 |
| MPS-51 受限/非受限两模式与显式授予 | 阻断 |
| MPS-52 故障事实与处置 | 阻断 |

## verdict

- **M1 阻断/未完成**：['M1-P01', 'M1-P02', 'M1-P03', 'M1-P04', 'M1-P05', 'M1-P06', 'M1-P07', 'M1-P08', 'M1-P09'] 未执行或待对接；未阻断单元见上表。不得宣称 M1 通过。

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

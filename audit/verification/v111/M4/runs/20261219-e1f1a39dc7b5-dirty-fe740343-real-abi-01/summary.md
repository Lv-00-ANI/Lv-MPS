# M4 independent verification summary - 20261219-e1f1a39dc7b5-dirty-fe740343-real-abi-01

- backend: **real-abi**
- git: e1f1a39dc7b5057e27a200eda804ed88c39ea408 dirty=True tree=fe7403436d15efb7
- v111 lib sha256: a7a94706b4818bfd5105069713142cd92a8dbd743c452d4aa793aecf2e1d6729

## probes

| probe | verdict | expected/checked | pass/fail/blocked | notes |
|---|---|---|---|---|
| M4-P01 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P02 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P03 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P04 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P05 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P06 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P07 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P08 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P09 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P10 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P11 | blocked | 1/0 | 0/0/1 | blocked_pending_implementation_or_lane_freeze |
| M4-P12 | pass | 12/12 | 12/0/0 |  |
| M4-P13 | pass | 8/8 | 8/0/0 |  |

## M4 acceptance units (EU1-EU9)

| unit | status |
|---|---|
| EU1 内核默认模型 P/T/B/L 与签发不越权 | 阻断 |
| EU2 多来源委托/独立、父不可借用、独立可超父 | 阻断 |
| EU3 撤销/到期/响应期限/策略版本/决策计划 | 阻断 |
| EU4 跨对象修改与无隐式特权 | 阻断 |
| EU5 关键绑定规范字节/状态/显式默认/恢复不升级 | 阻断 |
| EU6 用户授权插件绑定/失败关闭/内核边界/strict-hot | 阻断 |
| EU7 模式授予/权威/禁自授/受限父/跨模式/恢复同模式/模式!=信任 | 阻断 |
| EU8 生命周期与独立授权 | 阻断 |
| EU9 静态面、独立性与范围诚实 | 通过 |

## MPS slice mapping (M4 slice only; no item closed)

| MPS | M4 slice status |
|---|---|
| MPS-33 每项授权不越签发者权限/子域独立授权/内核边界 | 阻断 |
| MPS-34 所有权有主/转移无双主（授权连续性切片） | 阻断 |
| MPS-39 授权插件绑定与内核授权边界 | 阻断 |
| MPS-40 多来源独立授权与跨对象修改 | 阻断 |
| MPS-46 生命周期所有权与独立授权 | 阻断 |
| MPS-51 受限/非受限两模式与显式授予 | 阻断 |
| MPS-54 关键绑定持久化与存储降级（记录层/恢复不升级切片） | 阻断 |

## verdict

- **M4 阻断/未完成**：['M4-P01', 'M4-P02', 'M4-P03', 'M4-P04', 'M4-P05', 'M4-P06', 'M4-P07', 'M4-P08', 'M4-P09', 'M4-P10', 'M4-P11'] 未执行或待对接；未阻断单元见上表。不得宣称 M4 通过。

## uncovered

- M4 切片只补充 MPS-33/34/39/40/46/51/54 的 M4 证据；不关闭任何 MPS 整项或 G3/G4/G5 门。
- Key-binding durable storage (git structure repo/segments/fsync/power-loss), crash recovery orchestration and storage downgrade (M6b) are not covered; M4 covers the structure-record codec/validate/state layer, provider binding host and same-binding/no-auto-upgrade semantics.
- Full M3 lifecycle/handover/retire-guard/user-plugin-loader orchestration is not assumed passed; where M3 is not on disk, integration points (real unload hold, real user plugin symbol resolution, parent-stop/transfer orchestration) are recorded blocked/uncovered while M4 verifies the auth/mode consumption semantics and public-ABI observable combinations.
- Effect settlement/outbox/response-deadline convergence execution (M6a), real user plugin loading/bridge/trust placement (M7), cross-process/isolation/trust anchor/performance/fast allocation-syscall instrumentation (M8), kernel update/self-bootstrap (M6c) are external to M4.
- Ownership dimensions beyond the authorization-continuity slice, transfer dual-confirmation and five-dimension ownership records belong to M3/M5/M6b; M4 does not close MPS-34.
- Mode != trust/isolation is verified only as observable non-implication (no trust API/field, no automatic rights from mode); untrusted native isolation requires real process/OS rights (M8).
- Old 309 tests (legacy v1.2), old expected.json and implementation expected tables are excluded from v1.11/M4 evidence and counts.

## notes

- Evidence is append-only; raw stdout/stderr and binary SHA-256 are in raw/ and result.json.
- 超时/信号/启动/编译失败不计为成功拒绝；零判据/计数不平/空检查判失败。
- Model/planning runs never count as acceptance evidence.

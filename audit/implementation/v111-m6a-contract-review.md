# M6a 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 审核对象 | M6a 5 头：新增 `kernel/{effect.h,outbox.h,disposal.h}`；追加 `kernel/fault.h`、`plugin/disposal.h`；`v111-m6a-contract-report.md` |
| 验证 | 5 头逐一 C17 -Werror 自包含；`M6A CONTRACT SELFTEST` PASS；`check-headers` 48 头 PASS；`check-ascii` 146 files；M5 `revocation.h`+`effect.h` 组合编译通过；未跑机制/故障/崩溃（无实现） |
| 结论 | **M6a 公共头与契约冻结**；effect.h 自 M5 快照后未改、仅向后兼容追加；未提交。 |

## 1 裁定（对应报告 §4）

- **D-3（MPS-52 全字段）**：M0 gate 保持最小 `lv_fault_log` 语义；M6a 全字段事实由 M6a 自己的 effect/outbox/disposal/recovery 路径 emit；对 gate-origin 拒绝/UNKNOWN，允许 M6a 实现为 M0 fault_log 增加**可选 observer**（需 lead 批准、不改 M0 公共 API/语义、M0 测试保持），或在调用方/捕获层补发全字段事实；任何仅由最小记录投影的事实必须标 `MINIMAL_PROJECTION`；M6a 证据必须逐来源列明 full vs minimal，不把最小投影宣称为 MPS-52 全字段。
- **D-4**：`fault.h` include `store.h` + `plugin/disposal.h` 复用 `lv_at_level`/`lv_store_outcome`/`lv_disposal_outcome` 接受；不要求改前向声明；M0 最小 API 保持。
- **D-5**：outbox 外发/查询/补偿适配 ABI 暂放 `plugin/disposal.h` 接受（与 M5 `plugin/dependencies.h` 的 `lv_compensation_*` 不重名/不互相 include）；后续如独立成 `plugin/outbox.h` 走 L0。
- **D-6**：处置插件仅在该事实已记录且内核默认 containment 已施加后调用；不得把 `EFFECTIVE`/`BYPASS` 改记为阻断/无效果；动作仅 `REPORT/ISOLATE/TERMINATE/PENDING/HANDOVER`；接受。
- **D-7**：保留 `lvmps_fault_action_from_disposition` 辅助（需实现）；接受。
- **D-12**：当前公共头 48（41 + M5 4 + M6a 3 新；fault/plugin disposal 为追加）；README/harness/contract_check/入口矩阵由 lead 派 **task-55** 给 m0-contract 统一更新（L0-13+）；接受。
- 其余：effect/outbox/disposal 9 态/at-least-once/未知不完成/不盲重试/被阻断不入 outbox、影子九步、逆/补偿、独立性证据、处置宿主、审计面/响应期限按报告；不关闭任何 MPS 整项/G 门。

## 2 后续

- M6a 实现（effect/outbox/disposal/faults + 可选 gate observer）在 M6b/M5 之后/并行排期；M5 已冻结并依赖 effect.h；M6a 头保持向后兼容。
- M6b 实现与验证、M7 验证进行中；task-55 统一 48 头与 harness；最终 M9 全量复验。
- 本文件与全部 M6a 证据未提交；最终统一审核/重构与批准后提交。


## 2 契约澄清 L0-M6a-01（错误映射注释，2026-12-19）

- 问题：`fault.h` 对 fact/audit 容量耗尽的 reason 同时写 `FAULT_LOG_FULL` 与 `CAPACITY`；`outbox.h`/`fault.h` 对 send_claimed/unknown id 的映射明确，但实现 V-M6a-01/02 有偏差。
- 裁定：事实表满 → `E_ARENA_FULL/FAULT_LOG_FULL`；审计满/append → `E_ARENA_FULL/CAPACITY`（与 M0 fault_log 对齐）；`report_status` 未知 fact id 必须 → `E_STALE_HANDLE/HANDLE_STALE/fault.unknown`（`fault.h` 已明确，m6a-effects 修）；outbox send right claimed by another → `E_OWNER_MISMATCH/OWNER_MISMATCH/outbox.send_claimed`（`outbox.h` 已明确，m6a-outbox 修）；lead 已更新 fault.h 注释（无 ABI/行为变更）。

# O4 跨对象修改与无隐式特权

- 依据：D13 §19.2 末段（跨对象修改：任何插件经授权+受治理流程可修改其他对象；不设“只有所有者/元协议能改”的硬限制）、§6.3/§6.5（准入与流程）、§6.6；T5 MPS-40/34；P-013 D3；架构 §8.3；冻结 `kernel/auth.h`、`plugin/auth.h`。
- 论域：M4 模型与 AUTH hook 对跨对象操作的 facts/流程/授权判定；实际受治理流程与协议执行归 M3/M5 与用户授权插件。

## 不变量

1. **授权 + 流程**：任意插件（普通插件、任务、协议实例、用户元协议/元内容/授权插件）取得覆盖目标 `effect_kind/target_type/units` 的 T 且满足受治理流程，可修改其他对象；无授权或未过流程→零目标效果。
2. **无 owner-only 硬限制**：默认模型不得仅因 `subject != target_owner` 拒绝；目标 owner/authority_ref 作为 facts 透传；是否允许由 T 与流程决定。
3. **流程必须存在**：OP flag `REQUIRE_PROCESS` 且 `required_process == 0`（或 provider 不能核验流程）→ PROBLEM/AUTH_DENIED（`auth.process_required`）；`REVISION_BOUND` 且 `target_revision == 0` → UNDECIDABLE/MISSING_COVERAGE（`auth.facts`）。
4. **无隐式权限**：元/内核/内置/用户身份、名称、来源不带来任何权限；无 T 一律拒绝；内核组件/内核材料仍由内核授权管理。
5. **事实一致性**：query flag `CROSS_OBJECT` 与 OP flag `CROSS_OBJECT` 须一致；未知 OP flags/facts codec→失败关闭；`target_type` 与 query.target（若非零）不一致→失败关闭；跨对象 query 不改变 T 的覆盖集合判定。
6. **修订绑定**：实际目标 revision/代际须在真实受治理资源入口复核；模型只负责 facts 语义；不得仅在任务开始时检查一次（M3/M5 资源入口责任，M4 验证 facts 透传与失败关闭）。

## 可观察面

- `decide/explain` 对 OP facts 的判定；`lv_auth_op_facts` 编解码 helper；`diag.detail`（`auth.facts`/`auth.process_required`/`auth.target_mismatch`）；往返/失败时目标回调与效果计数（若经 gate）；`stats.allows/denies/undecidables`。

## 正例/对照

- 主体 C 对目标 owner=P0 的对象持覆盖 T + 有效流程（required_process 非零/process_version 匹配）→ ALLOW；同一 C 持仅覆盖目标类型的 T 但无流程→拒绝（对照）；C 对目标无 T→拒绝；移除非所有者身份后仍按 T+流程允许（证明无 owner-only 硬规则）。

## 负例/反例

- 无授权跨对象修改成功；跳过流程/required_process=0 仍允许；仅 owner 能改导致已授权非所有者被硬拒（反向缺陷）；元/内核/来源身份无 T 成功；query/OP CROSS_OBJECT 不一致仍允许；未知 flags/codec 仍允许；target 类型不一致仍允许；REVISION_BOUND 0 被当作无绑定；跨对象修改超出 T 范围/额度；目标效果在拒绝时发生。

## 故障注入

- 流程引用缺失/失效；目标 revision 变化（资源入口复核边界归 M3/M5，登记）；授权在修改在途被撤（收敛归 M6a）；并发授权/撤销（小规模）。

## 判定

- 有授权+流程允许（含非所有者）；无授权/无流程/身份特权/不一致 facts 全部失败关闭且零目标效果；无“仅所有者”硬规则；无隐式权限。

# src/v111/kernel/disposal/ — M6a 处置插件宿主（已实现）

- **状态**：M6a.A 实现；真实 C17 宿主，无桩。
- **文件**：disposal_host.c（lvmps_disposal_host_ops_v1：open/close/handle/get_binding/stats）。
- **公共契约**：include/lvmps/kernel/disposal.h、plugin/disposal.h（v1 冻结 hook + 扩展 hook/outbox adapter 由 M6a.B 使用）。
- **固定顺序**：已阻断/已 containment 且事实已记录 → 解析 DisposalBinding（显式键；否则 CELL→COMPONENT→DOMAIN；KERNEL_COMPONENT 仅查内核作用域）→ 校验 provider 身份/类别/API/版本/路径 → retire guard DISPOSAL_PROVIDER → 锁外调用（优先扩展 hook，否则 v1）→ 有界重试与响应期限 → 失效/超时/不可用回退默认并追加 DISPOSAL_PLUGIN_FAILED 关联事实 + 审计；重入 handle 拒绝。
- **不得**：放行/豁免/解除阻断、改写事实、删除/抑制审计、递归重试。
- **证据**：tests/v111/unit/m6a_disposal_host_test.c；报告 audit/implementation/v111-m6a-effect-report.md。

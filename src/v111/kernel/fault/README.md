# src/v111/kernel/fault/ — M6a 完整故障事实服务（已实现）

- **状态**：M6a.A 实现；真实 C17 服务，无桩。
- **文件**：fault_service.c（lvmps_faults_ops_v1 与 lvmps_fault_action_from_disposition）。
- **公共契约**：include/lvmps/kernel/fault.h（M0 记录/五函数/lv_fault_log 不变；M6a 追加 v2 全字段事实、默认动作表、append-only 审计、报告/刷新、ingest_minimal）。
- **边界**：无删除/清空/抑制/改写入口；默认动作表按 category+mode+phase（mode 不放宽）；phase/effect_state 一致；本地报告经 journal LV_LOG_KIND_FAULT 按策略耐久等级持久化，失败显式 UNRECORDED/FAILED 且 flush 返回 E_NOT_READY；M0 gate 日志保持不变，ingest_minimal 只做带 MINIMAL_PROJECTION 标志的有损投影。
- **规范编码**：本地报告 journal 载荷（LFF1）见 fault_service.c 头注释与报告 §4.4。
- **证据**：tests/v111/unit/m6a_fault_service_test.c、tests/v111/negative/neg_m6a_fault_emit_test.c、tests/v111/adversarial/adv_m6a_fault_capacity_test.c；报告 audit/implementation/v111-m6a-effect-report.md。

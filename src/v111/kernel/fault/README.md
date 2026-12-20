# src/v111/kernel/fault/ — M6a 完整故障事实服务（已实现）

- **状态**：M6a.A 实现；M10 C1 gate-origin 桥接；真实 C17 服务，无桩。
- **文件**：fault_service.c（lvmps_faults_ops_v1 与 lvmps_fault_action_from_disposition）；gate_fault_bridge.c（M10 C1 host/M6a gate-origin 全字段 observer 适配器与启动注入）。
- **公共契约**：include/lvmps/kernel/fault.h（M0 记录/五函数/lv_fault_log 不变；M6a 追加 v2 全字段事实、默认动作表、append-only 审计、报告/刷新、ingest_minimal；M10 C1 追加 lv_fault_observer/MINIMAL_PROJECTION）。
- **边界**：无删除/清空/抑制/改写入口；默认动作表按 category+mode+phase（mode 不放宽）；phase/effect_state 一致；本地报告经 journal LV_LOG_KIND_FAULT 按策略耐久等级持久化，失败显式 UNRECORDED/FAILED 且 flush 返回 E_NOT_READY；M0 gate 日志保留为显式回退（gate 写入时带 MINIMAL_PROJECTION），ingest_minimal 只做带 MINIMAL_PROJECTION 标志的有损投影。
- **M10 C1 gate-origin 桥接**：internal/fault/gate_fault_bridge.h（内部，非公共 ABI）提供 lvmps_gate_fault_bridge_open/init：打开/借用 kplug.faults 服务，为 gate-origin 事实预留事实槽（及 2 倍审计槽，DETECTED + 本地报告结果），初始化 lv_fault_observer；lvmps_gate_fault_bridge_inject 注入 lv_gate_config.fault_observer。observer.observe 同步调用内置 emit（使用预留容量）；普通 emit/append_audit 只能使用剩余容量，满时失败关闭。emit 失败返回给 gate，gate 写 M0 最小记录并置 MINIMAL_PROJECTION/FALLBACK_USED。预留仅可在服务尚未追加事实/审计时配置，且仅对内置 ops（非内置 ops 需 reserved_facts=0）。无新增公共头/删除入口。
- **规范编码**：本地报告 journal 载荷（LFF1）见 fault_service.c 头注释与报告 §4.4。
- **证据**：tests/v111/unit/m6a_fault_service_test.c、tests/v111/negative/neg_m6a_fault_emit_test.c、tests/v111/adversarial/adv_m6a_fault_capacity_test.c；M10 C1：tests/v111/unit/m10_observer_bridge_test.c、tests/v111/unit/m10_gate_fault_test.c、tests/v111/negative/neg_m10_observer_bridge_contract.c；报告 audit/implementation/v111-m6a-effect-report.md、audit/implementation/v111-m10-wp06-report.md。

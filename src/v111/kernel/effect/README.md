# src/v111/kernel/effect/ — M6a 效果服务（已实现）

- **状态**：M6a.A 实现；真实 C17 服务，无桩。
- **文件**：effect_service.c（lvmps_effect_ops_v1 的全部 ops 实现）、effect_codec.c（模板/贡献/记录/域/独立性证据的规范字节与 FNV 内容哈希）、internal/effect/effect_internal.h。
- **公共契约**：include/lvmps/kernel/effect.h（冻结）。
- **依赖**：kernel/fault.h（lvmps_faults_ops_v1 记录完整故障事实）、kernel/store.h（append_log 按请求耐久等级持久化容器记录）、kernel/recovery.h（lv_pending_item / lv_resolution）、plugin/disposal.h。
- **边界与验收要点**：先登记后效果；影子九步与真实写入为零；界内逆与界外补偿不混；共享写/别名无排他恢复权拒绝；未知/部分/失败保留待定且无盲重试；ROLLED_BACK 表示“已发生且已补偿”；resolve 整批先校验；独立性证据仅存证与校验不代替 M5 策略；export_pending 产出 lv_pending_item（action=0，不报完成）。
- **规范编码**：见 audit/implementation/v111-m6a-effect-report.md §4 与 internal/effect/effect_internal.h。
- **证据**：tests/v111/unit/m6a_effect_flow_test.c、tests/v111/negative/neg_m6a_effect_refusal_test.c、tests/v111/adversarial/adv_m6a_effect_concurrency_test.c；报告 audit/implementation/v111-m6a-effect-report.md。

# O4 — 检查+占用同一提交边界独立 oracle

- 条款：D13 §6.3（“检查与占用不得分离”）、§6.4、§14.2、附录 C MPS-06/50；P-013 D1/D3；架构 §8.1、§14.2；lead M1 验收口径第 3 条。
- 观察面：门公开 stats（admitted/rejected/finished/in_flight/reserved_units/callbacks_invoked/slow_hook_calls/fault_emit_failures）、票据、目标回调次数、外部效果（目标字节/计数器）、故障事实、拒绝原因与 diag；约束编译视图版本/配额上限。不读门内部票据表。

独立状态模型（每 Cell/任务）：
- `available = limit - reserved - in_flight_occupied`（具体字段按契约；核心：任一时点 `reserved + occupied <= limit`）。
- 准入 = 检查（类型/授权/约束视图）+ 版本复核 + 配额/在途预留 + 一次性票据，在**同一受保护提交边界**内完成；回调在锁外。
- finish 结算：PERFORMED/PARTIAL/NOT_PERFORMED/UNKNOWN 按契约释放预留/结束在途；同票同报告幂等，不同报告冲突；UNKNOWN 不报完成（保留责任）。

不变量：
1. 拒绝/未判定/版本不符/配额不足/过期/模式违规：目标回调次数=0、预留=0、外部效果=0，且 Admit 返回契约指定拒绝码/原因。
2. 允许：准入成功→回调恰 1 次→外部效果按目标实现；结算后 reserved/in_flight 归零；重复 finish 不二次释放。
3. 并发最后一份：limit=1、两个（或 K 个）并发允许请求，恰一个成功；输者因额度类拒绝；总成功数=1，不超卖；记录实际到达屏障数与赢家。
4. 检查与占用不可分离：检查通过后、提交前若版本/允许集合/配额变化→提交点拒绝、无票据、无预留、零回调（例如 hook 内更新版本）；不得出现“先按旧检查允许、再按新配额扣除”。
5. 拒绝不泄漏/不消耗额度；成功结算归还；崩溃/异常路径不产生负数或永久泄漏（M1 范围内可观察部分）。
6. 故障日志满：拒绝仍生效（失败关闭），diag 标 `FAULT_UNRECORDED`，stats.fault_emit_failures 增；不得因写事实失败而放行。
7. 约束执行独立于类型：类型 LEGAL 但约束/授权/额度不满足→仍阻断；类型 PROBLEM/UNDECIDABLE 但约束满足→仍阻断；两条路径可分别观察。
8. 门是唯一受治理入口：不存在绕过门的第二条效果路径（C 插件/任务/直接调用必须过门；探针通过可观察入口尝试旁路）。

正例与对照：
- 正例：允许操作准入→执行恰一次→结算；limit=2 顺序两次成功→第三次额度拒绝；结算后再次成功（无泄漏）。
- 对照：把 limit 从 2 降为 1 或先占一份→同一请求被拒；hook 内改版本→提交点拒绝；移除约束视图→违规输入被放行（证明检查是活的，对照必须观察到差异）。

负例：
- 超卖/双赢家/双准入→失败；拒绝仍预留或泄漏→失败；重复 finish 双释放→失败；版本变化后旧许可生效→失败；拒绝仍调用回调/产生外部效果→失败；绕过门直接写目标→失败。
- 空视图当全集、缺键当允许→失败。

对抗/故障注入：
- 并发屏障最后一份争用（记录实际到达数、超时数、赢家）；hook 抛错/超时/非法 verdict；hook 内 set_versions/改配额；故障日志满；结算冲突；deadline 到期边界（now == deadline 即过期）；非受限能力入受限域。

未覆盖：多来源/复杂额度递归守恒（MPS-06 完整，M4/M5）；跨进程门/远程（M8）；持久票据/崩溃恢复（M6a/M6b）；性能分位/热路径上界（MPS-17/M8）；完整约束执行策略替换（M6a）。

## 公共契约对齐（2026-12-18 M1 冻结）

- 接口：`lvmps_gate_admit/invoke/finish/set_versions/add_hook/stats`（`kernel/gate.h`）＋`kernel/constraint.h`（`compile/install/get_binding/uninstall`）＋`kernel/auth.h`。
- 版本元组：`{view_epoch, service_gen, binding_gen, task_gen, type_version, auth_version, constraint_version, disposal_version}`；`view_epoch/constraint_version` 取 allow binding；`auth_version/binding_gen/task_gen` 取 auth binding；`type_version` 取目标类型版本；M1 `LV_EFFECT_NONE`、`disposal_version=0`。
- 同一提交：门在 hook（锁外）后于提交点复核版本/配额/在途/票据；hook 内改版本→`E_CONSTRAINT_CHANGED`，零回调/零预留/零票据；quota/in-flight 争用恰一赢家（`E_POOL_FULL` 输者）。
- 探针：M1-P06；相关：M1-P04/P08。

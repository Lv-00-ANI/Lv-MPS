# O4 M10.3 V-M8-01 strict-hot 复验 oracle（lead 批准口径，2026-12-20）

- 背景：final4 签收的 M8 signoff 记录 V-M8-01：gate.invoke 逐 op pthread_mutex_lock/unlock（10–14/op）与 clock_gettime 2/op；静态可达 lock/clock ⇒ 严格热路径不成立。task-73/M10.3 修改 gate.c/cell_core.c/fault_log.c/handle.c/auth_model_bind.c/auth_model_internal.h 后请求独立复验。
- 权威口径（lead 2026-12-20 确认）：
  1. **动态**：稳态 `lvmps_gate_invoke` 必须无 `pthread_mutex_lock/unlock`、无堆分配、无内核系统调用；`clock_gettime` 允许 ≤1 次/admission（commit 处唯一真实取时，经 vDSO，strace syscall 增量仍须 0）；`time`/`gettimeofday` 仍须 0。
  2. **静态**：`lvmps_gate_invoke/admit/finish` 三根的可达闭包不得含 lock/blocking/allocator/syscall/file/socket/dlopen 类禁入符号；`clock_gettime`（commit 取时）与失败分支 `lvmps_fault_emit` 允许；间接 `hook->evaluate`/`target` 静态未知须由动态预算/轨迹补充。
  3. **auth 根**：`auth_hook_evaluate` 与 `lvmps_auth_model_hook_eval_locked` 两根本轮仍有 lock/clock/fault（M4 完整 B/控制面不在 task-73 写区）；只登记（观测），不判 gate 根失败；不据此宣称完整 M4 B/用户 provider 路径严格热路径。
  4. **MPS-17 仍不通过**：U9 预算/负载/目标硬件未声明；本次只按新口径重核 V-M8-01 并更新观测值，不改变 U9 结论。

## O4.1 独立更新点（相对 final4 signoff 探针）

- `m8v_p03_hotpath.c` P03.T10：旧“clock_gettime==0”改为 `1 <= clock_gettime_calls <= ops`（1000 ops → [1,1000]；实测 1000=1/admission）且 time=gettimeofday=0；T09 仍要求 mutex_lock/unlock==0；T07/T08 仍要求 alloc/free=0、socket/connect=0；strace（P06.S08/S09）仍要求 syscall 增量 0。
- `static_surface_probe.py` P06：FORBID 移除 clock_gettime/clock_gettime64（保留 time/gettimeofday 及其他禁入）；P06.S05 只对 gate 三根判禁入；另 BFS `auth_hook_evaluate`/`lvmps_auth_model_hook_eval_locked` 并在 P06.S05 actual 与 observe 中登记（预期仍可达 calloc/free/pthread_mutex_lock/unlock，仅登记）。
- P04/P07 判据不变（P04 可观测性 14/14，P07 runner 自检 14/14）。

## O4.2 adv_m1_constraint_concurrent_reinstall 复核方法

- 目标：判断 lead 提到的基线 3/30 vs 当前 15/30 是否语义/统计回归。
- 方法：A/B 交替运行同机同源码构建的基线（lead final4）与当前（m10-hotpath BUILD）测试二进制 30 对；再在 12 个 CPU 忙循环负载下交替 20 对；解析每条失败输出，逐断言核对安全不变量（no_bad_outcomes、all_attempts_classified、stats_reconcile、fault_facts_reconcile、stop_clean）与覆盖性断言（allowed_never_under_deny_and_denied_observed，要求 ok>0 && denied>0 && stale>0 && writes>0）。
- oracle：若失败仅出现在覆盖性断言且所有安全/对账断言 PASS，且基线在同等负载下也出现同类失败 ⇒ 判为测试的时序覆盖性 flake，不是语义/统计回归；频率差异仅记录。

## O4.3 ticket 墓碑保留设计评估

- 冻结头 `gate.h` 语义：`max_tickets` 为 outstanding + finished tombstones；同 ticket 同 report 的重复 finish 必须幂等 OK、不同 report 必须冲突。墓碑回收/复用会使旧 ticket 重复 finish 变为 E_STALE_HANDLE 或误判冲突 ⇒ 在冻结 ABI 下不可回收。
- task-73 消除的是 admit/finish 的 O(max_tickets) 线性扫描（ticket_id-1 直接映射槽）与逐 op 锁；未改变“gate 生命周期总准入上限 = max_tickets”。超过后 E_POOL_FULL，无 id 回绕/槽别名。
- 评估：这是冻结语义的已知容量边界而非回归；长稳/无限稳态部署需按生命周期重建 gate（或未来提案引入带代数/墓碑摘要的有界回收协议）。P03 大样本以每 60 op 重建有界 64 票 gate 的方式与之一致，不构成无限稳态证明。


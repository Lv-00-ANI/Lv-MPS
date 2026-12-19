# O6 detach、init 失败、fini 重试与在途卸载

- 来源：D13 v1.11 §11（detach 前 outstanding=0、无在途；退出绑定；失败/取消结束路径；清理失败保留责任）；架构报告 §12.3；T5 MPS-13（负例：异常后引用泄漏/半状态；解释器启动失败被当成功；失败清理路径）；冻结 `plugin/plugin.h`（init/fini 可达、非 OK 不蕴含 NOT_PERFORMED、outcome 显式）；M7 契约 README §2.7、`bridge_service.h`（load/unload/info/detach、`E_DRAINING`、`E_NOT_READY`、`E_STALE_HANDLE`、`UNLOAD_FAILED` 可重试）。
- 探针：M7-P08。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | 插件 init 抛异常：load 失败（非 OK、失败关闭）；**仍调用 fini**（恰好一次，trace 顺序 init→fini）；不留下活动插件/句柄/inflight（stats active_plugins=0、outstanding=0）；会话仍可用，随后可加载正常插件 | P08 init 失败段：knob init_fail；trace；stats |
| I2 | fini 抛异常：unload 返回非 OK（E_UNJUDGED）；插件状态 `UNLOAD_FAILED`（可重试）；错误不吞（diag/detail 非空）；期间调用被拒 `E_NOT_READY` 且不触达 Python（trace 无新 call）；清除故障后重试 unload 成功 → `UNLOADED`；trace fini 计数=2 | P08 fini 重试段 |
| I3 | 卸载成功后旧句柄 stale：再次 call → `E_STALE_HANDLE`；再次 unload → `E_STALE_HANDLE`；info 仍可读 state=UNLOADED | P08 |
| I4 | 在途调用时 unload → `E_DRAINING / NOT_READY`；插件保持 ACTIVE、inflight=1、不丢状态/不半卸载；在途调用正常完成（PERFORMED、计数推进）；之后 unload 成功 | P08 线程 A + 轮询 trace call_start |
| I5 | 会话 detach（`ops->fini`）：有活动插件（含其 Python 调用在途）→ `E_NOT_READY`；有在途 raw bridge invoke → `E_DRAINING`；不将解释器/finalize、不清状态；stats.state 仍 ACTIVE；解除/排空后 fini 成功、sessions 归零、会话 FINISHED | P08 D：插件在途 fini→E_NOT_READY；raw sleep 在途 fini→E_DRAINING |
| I6 | close 仅 NEW/FINISHED 且无在途/活动插件/未归还句柄；ACTIVE/有活动插件 close → `E_NOT_READY`；fini 后 close 成功；重复 close 不允许（句柄已释放） | P08 close 段 |
| I7 | 失败路径后 stats 一致：inflight=0、active_plugins、outstanding 对应；sessions 计数准确 | P08 汇总 |

## 反例/对照

- 反例：init 失败未调用 fini（部分初始化泄漏）→ 违例。
- 反例：fini 失败被吞、状态误报 UNLOADED、之后可继续调用 → 违例；或 fini 失败后不可重试 → 违例。
- 反例：在途 unload 成功/静默丢弃在途调用或状态 → 违例。
- 反例：有活动插件时会话 fini 成功并 finalize（丢弃插件/解释器）→ 违例。
- 对照：正常 load→call→unload→close 全成功；init 失败后重新加载成功。

## 边界

- 只做单线程调用 + 一个在途 worker；不做多调用并发/竞态压力（归 M8/T1）。
- “在途句柄未归还”无公开途径在调用外长期持有；通过插件活动/在途 += 会话 fini 拒绝与 P04 调用内句柄账覆盖；不伪造内部状态。
- 卸载后插件对象的内存回收由会话结束时释放；本探针只验证外部可观察状态（UNLOADED/stale/不崩溃）。

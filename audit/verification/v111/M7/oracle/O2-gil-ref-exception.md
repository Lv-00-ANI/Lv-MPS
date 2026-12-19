# O2 GIL、引用、异常与清理

- 来源：D13 v1.11 §11（GIL/线程状态、引用与退出、失败）；架构报告 §12.2/§12.3；T5 MPS-13（gil_states、neg_py_exception_halfstate、neg_interp_fail）；冻结 `bridge.h`（异常不自动等于零效果；失败零未记录效果；引用与桥转移引用分开）；M7 契约 README §2.2/§2.6、`bridge_service.h` raw invoke 约定。
- 探针：M7-P03。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | 桥调用前/后调用方不持 GIL；Python 回调内 `lv_mps.gil_held()` 为真 | 探针 `PyGILState_Check()`；夹具内断言 |
| I2 | 进入 Python 不持桥/会话锁；Python `time.sleep` 期间另一线程可进入同一解释器执行调用 | 线程 A sleep 250ms，主线程回显计时 <180ms |
| I3 | 参数/返回值/容器/异常对象引用正确释放：重复正常/异常调用后哨兵对象引用计数不增长，GC 对象数有界；句柄账/在途归零 | 150 次混合调用 + 30 次异常；`sys.getrefcount(_SENTINEL)`、`gc.collect()`、`len(gc.get_objects())`；stats |
| I4 | Python 异常（含 BaseException：KeyboardInterrupt/SystemExit）→ `E_UNJUDGED / UNDECIDABLE`、`flags` 与 `diag.flags` 含 `EFFECT_UNKNOWN`、detail 记录异常类型/消息；不崩溃/不终止进程；会话保持可用 | P03 异常组；对照后续调用成功 |
| I5 | 异常/超时/写回失败后不产生部分输出（零字节写入 canary 保持、out.len 不报告成功）；调用结束前句柄全部归还、inflight 归零 | P03/P05 canary；stats |
| I6 | 缺失模块/缺失入口：未执行（trace 无调用）、`E_NOT_READY / NOT_READY`、**不**带 `EFFECT_UNKNOWN`；非可调用入口/入口前缀错误 → `E_TYPE_MISMATCH` | P03 入口组 |
| I7 | 预算/超时失败关闭：超时 → `E_UNJUDGED/BUDGET_EXHAUSTED`、`diag.budget_kind=TIME_NS`、EFFECT_UNKNOWN；Python 捕获预算异常并正常返回仍失败；失败后 trace 恢复、后续调用正常 | P03 超时；P07 吞步数/深度 |
| I8 | 统计一致性：exceptions/timeouts/budget_exceeded/failures 随事件增加（D-M7-03 修复后 failures>=30）；任何失败后 inflight=0、outstanding_handles=0 | P03 读取 stats |

## 反例/对照

- 反例：Python 异常被吞为成功、或映射为 NOT_PERFORMED/零效果（无 EFFECT_UNKNOWN）→ 违例。
- 反例：KeyboardInterrupt/SystemExit 逃逸出桥或终止进程 → 违例。
- 反例：缺失入口却标 EFFECT_UNKNOWN（把未执行说成效果未知）→ 违例；或缺失入口仍调用 Python（trace>0）→ 违例。
- 反例：异常后会话不可用、句柄账不归零/泄漏 → 违例。
- 对照：同路径正常回显成功且 trace=1；fail→成功恢复调用成功。
- 引用计数以 `sys.getrefcount` 差值与 GC 对象数有界为口径（CPython 内部缓存允许有界噪声，阈值在探针中固定并记录）。

## 边界

- 不做全量内存泄漏分析/Valgrind；不做循环引用专项/饱和（`MAX_HELD` 表满）；不做 C 扩展内超时抢占（协作式 trace）。
- 预算步数/深度的角色路径见 O7；raw invoke 只验证时间预算与吞异常。

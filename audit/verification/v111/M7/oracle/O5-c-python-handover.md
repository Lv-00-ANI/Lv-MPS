# O5 C↔Python 调用与桥级交接

- 来源：D13 v1.11 §11（C 直接插件同 ABI、C↔Python 双向替换、交接状态导出/接管/撤回/retire）；架构报告 §12.2/§12.5；T5 MPS-13（pos_c_to_py、pos_py_to_c、ctrl_c_only_py_only、neg_py_exception_halfstate、fault_crash_mid_callback）；P-013 D6；冻结 `plugin/plugin.h`（C 直接 user ABI/outcome）、`bridge.h`（值/期望）；M7 契约 `bridge_service.h`（`lvmps_bridge_handover_run` 阶段/结果语义、endpoint ops）、README §5/§6。
- 探针：M7-P06。

## 夹具与不变量

- C 端：探针自建 C 共享库业务插件（`fixtures/m7v_c_business.c`，公开 user plugin ABI，8 字节 LE 计数状态，args=INT delta，output=INT 计数，写回不足 required/零写入）；探针以 `lv_bridge_endpoint_ops` 模拟 M3 槽位/生命周期外层，仅提供桥级状态搬运所需 prepare/drain/fence/export/import/commit/abort/retire 与故障注入。
- Python 端：探针自建 Python 业务插件（同协议/同 8 字节状态导出导入），endpoint via `lvmps_bridge_python_plugin_endpoint`。

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | C-only 与 Python-only 基线输出/状态一致（同输入 +5、+7 → 12，8 字节 LE 状态相同） | P06 基线段 |
| I2 | 提交路径：C→Python 与 Python→C 均按 prepare(new)→prepare(old)→drain(old)→export→import→fence→commit(new)→retire(old) 顺序执行；成功时 `stage=RETIRE_OLD(8)`、`committed=1`、`retire_pending=0`；新端计数等于旧端提交前状态；旧端标记 retired | P06 两方向；trace 顺序 |
| I3 | 提交前任何失败：不提交（`committed=0`）、候选与旧端按需 abort、`rollback_ok=1` 仅当所需 abort 均成功；旧端业务状态与提交前完全一致且仍可用（零半状态）；候选未提交 | P06 import 失败/export 异常/prepare 异常 |
| I4 | abort 失败不谎报：旧端 abort 失败时 `rollback_ok=0`、detail 记录 abort 失败、`committed=0`；不声称恢复基线 | P06 旧端 abort 失败 |
| I5 | 提交后 retire 失败：`committed=1`、`retire_pending=1`、`rollback_ok=0`、`stage=COMMIT(7)`；不回滚、不重放；新端已提交状态可用；责任保留可追溯 | P06 retire 失败 |
| I6 | 所有失败/异常路径零“未记录”业务增量：没有业务 call 被暗中执行/重放；状态迁移是版本化字节，不含 C/Python 指针；Python export 含活动 HANDLE 被拒 `E_TYPE_MISMATCH`；import 拒绝/异常失败关闭 | P06 计数/状态对照；P06/P08 状态 HANDLE 限制 |
| I7 | 阶段/错误具名：`stage` 为最后完成阶段（枚举：1 PREPARE_NEW、2 PREPARE_OLD、3 DRAIN_OLD、4 EXPORT_STATE、5 IMPORT_STATE、6 FENCE、7 COMMIT、8 RETIRE_OLD）：prepare(new) 失败→0、prepare(old) 失败→1、drain 失败→2、export 失败→3、import 失败→4、fence 失败→5、commit 失败→6、提交后 retire 失败→7、成功→8；status/reason 非 OK；detail 非空 | P06 各场景 |

## 反例/对照

- 反例：候选 import 失败但旧端被 drain 后不可用/状态被改 → 违例（半状态/静默丢弃）。
- 反例：旧端 abort 失败却 `rollback_ok=1` → 违例（谎报）。
- 反例：提交后 retire 失败被回滚/重放，或 `retire_pending=0` → 违例。
- 反例：失败路径中业务计数被额外推进（未记录效果）→ 违例。
- 对照：成功交接后旧端不再被调用、新端计数一致且可继续业务；C-only/Python-only 基线相同。
- 反例：C 插件初始化失败/半初始化残留被当作可用（P06 可加 C init 校验失败夹具）→ 违例；C 端错误/短写回由公开 ABI 行为验证。

## 边界

- 槽位/服务代/生命周期所有权/授权核验属于 M3/M4；本探针只验证桥级 handover 辅助的状态搬运、顺序、失败语义与不谎报，不把结果当 M3 交接证据。
- 只做单线程顺序交接；并发交接/在途 drain 由 P08 的 unload 在途与 P06 的 drain 失败（可选）覆盖，不声称完整并发交接。
- 状态迁移只验证 8 字节 LE 计数代表值；不验证任意大状态（handover 内部 4096→增长重试只由小状态触发一次）。

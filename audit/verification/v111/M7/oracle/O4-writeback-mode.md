# O4 写回不足、零写入、EFFECT_UNKNOWN 与模式违规

- 来源：D13 v1.11 §11（写回/失败）、§6.7/§8.4（模式与句柄标签、跨模式）；架构报告 §12.2；T5 MPS-13（负例：半状态）、MPS-29（把非受限当可信、句柄/能力模式）；冻结 `bridge.h`（out 容量/required/无部分输出）、`plugin/plugin.h`（outcome 语义与写回不足）、`common.h`（lv_bytes_out、EFFECT_UNKNOWN、MODE_VIOLATION）；M7 契约 README §2.5/§2.6、`bridge_service.h` 业务调用与错误映射。
- 探针：M7-P05。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | 调用方缓冲不足：返回 `E_ARENA_FULL`；`out.len` = 完整编码所需字节数（required）；缓冲区**零字节写入**（canary 保持）；无部分输出 | P05 业务插件 cap=4/0、raw invoke、C 恒等桥；canary 0xAA + 编码长度独立计算 |
| I2 | 用户插件适配写回不足：`outcome=NOT_PERFORMED`（公开 ABI 规定）且 `flags` 与 `diag.flags` 含 `EFFECT_UNKNOWN`，`reason=CAPACITY`；不推定零效果——Python 业务效果已发生须可由后续状态观察证明 | P05：先写回不足，再正常调用/export_state 观察计数已增加 |
| I3 | C 恒等桥无执行体：写回不足不带 `EFFECT_UNKNOWN`（无效果），仍 required/零写入 | P05 C 恒等桥 |
| I4 | 容量恰好等于 required 成功且输出完整；cap>required 成功、len≤cap | P05 |
| I5 | 写回失败后句柄账/在途归零；无残留输出长度被误报为成功；插件适配与 raw 路径的写回不足计入 `stats.writeback_short`（D-M7-04 修复后 P05 观测 short>=3） | P05 stats、out.len |
| I6 | 模式违规：调用目标句柄 mode ≠ call.mode → `E_OUT_OF_SCOPE / MODE_VIOLATION`，Python 目标/插件调用 0 次（trace=0）、outcome=NOT_PERFORMED、无输出、业务状态不变；C 恒等桥同码 | P05 两方向（restricted target + unrestricted call；unrestricted target + restricted call） |
| I7 | 对照：target.mode==call.mode 时调用成功（trace=1、输出正确）；模式标签本身不授予权限/不豁免参数/句柄校验 | P05 |
| I8 | 非受限/受限均为标签：不接受非法 mode 值（>1）作为合法；未知/保留 flags 拒绝 | P05/P04 |

## 反例/对照

- 反例：写回不足返回 OK、返回 PARTIAL、写入部分字节、out.len 不是 required → 违例。
- 反例：异常/写回不足不带 EFFECT_UNKNOWN 且被上层当零效果 → 违例（用户 ABI 侧必须带）。
- 反例：模式不匹配时仍调用 Python/仍写输出/仍改变业务状态 → 违例。
- 反例：调用方缓冲为 NULL 且 cap>0 时被当作成功/崩溃 → 违例（应具名失败）。
- 对照：恰好容量成功；同模式调用成功；写回不足后业务状态确实推进（证明 EFFECT_UNKNOWN 非虚设）。

## 边界

- EFFECT_UNKNOWN 只验证信封标志与 diag；上层效果/对账/outbox 记账归 M6a，不在 M7。
- `call->out` 为调用方提供缓冲（不是桥分配）；不验证异步写回/跨调用保留缓冲（禁止）。
- 模式违规只验证桥/适配入口的 target.mode 校验；gate/资源入口的语义校验归 M4/M0。

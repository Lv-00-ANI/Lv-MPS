# O7 用户插件角色慢路径与失败关闭

- 来源：D13 v1.11 §11（用户 Python 插件可承担业务/检查/授权/处置；角色不豁免、不因语言获信任）、§14（热/慢路径）、§17（类型/检查/授权/处置）；P-013 D3；架构报告 §12.4；T5 MPS-13（负例：Python 回调异常/半状态、解释器启动失败当成功）、MPS-17（negl slow path/慢路径计入）、MPS-29（角色/语言不授予权限）；冻结 `plugin/{plugin,checker,auth,disposal}.h`、`kernel/gate.h`（hook path class、strict-hot）；M7 契约 `bridge_service.h` 角色 ops 注释与 README §5。
- 探针：M7-P07（角色）、M7-P09（strict-hot）。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | checker/auth/disposal 的 ops 强制 `LV_*_SLOW`；元数据声明 `path_class="fast"` 在装载时被拒（`E_TYPE_MISMATCH`），不进入 active_plugins；不存在“Python 作为 fast hook”的可观察路径 | P07 ops 字段 + 三个 fast 夹具装载；P10 静态 |
| I2 | checker 只做类型层三态：合法输入返回 LEGAL/PROBLEM/UNDECIDABLE；任何失败（异常、非 OK status、坏 verdict、步数/深度/超时预算）**不得** LEGAL，status 非 OK 或 verdict=UNDECIDABLE，reason/budget_kind 具名；吞掉 BudgetExceeded 仍失败关闭 | P07 checker 组 |
| I2b | checker 声明的 dependencies（checker_id/checker_id_hash/min_version）必须原样暴露在 `lv_checker_ops`（类型系统的依赖闭合/根校验依赖该字段）；声明 1 项则 `dependency_count==1`、`dependencies!=NULL` 且字段有效 | P07：checker 元数据声明 1 项依赖，断言 ops 暴露 |
| I3 | auth 仅 `status==OK && verdict==LEGAL && action==ALLOW` 才允许；异常、非 OK、坏 verdict、矛盾组合（PROBLEM+ALLOW、LEGAL+DENY、UNDECIDABLE+ALLOW）一律不得 ALLOW（断言三条件不同时成立），归一化为 UNDECIDABLE/DENY/UNDECIDED 之一；不因语言回退内核默认放行 | P07 auth 组 |
| I4 | disposal 只在阻断后（本切片验证 ops 语义）：outcome ∈ {HANDLED, DEFERRED, FAILED}；异常/非 OK/非法 outcome（含 "allow"/"exempt"/"delete"/数值越界）→ FAILED + status 非 OK；LEGAL verdict 在成功路径被归一化（不得作为放行/豁免）；接口无 allow/exempt/delete 字段/函数；`max_retries∈[0,16]`、`categories` 合法 | P07 disposal 组 + 静态 |
| I5 | 业务插件：返回 dict 的显式 outcome 映射到 `lv_user_call_result`；异常/非 dict/缺或坏 outcome → UNKNOWN + E_UNJUDGED + EFFECT_UNKNOWN；非 OK status 不自动改成 NOT_PERFORMED；写回不足见 O4 | P07 业务组 |
| I6 | 角色失败后会话/插件保持可用（后续合法调用成功）、句柄账/在途归零；stat（exceptions/timeouts/budget_exceeded/failures）随事件增加（D-M7-03 修复后 failures>=20） | P07 |
| I7 | 语言/角色不授予权限：checker/auth/disposal 的 ops 调用不产生任何业务调用或状态变更；授权/模式/门仍由上层判定 | P07 计数/trace；P09 gate |

## 反例/对照

- 反例：非 OK 状态 + verdict LEGAL 被当 LEGAL；PROBLEM+ALLOW/LEGAL+DENY 被当 ALLOW；disposal 返回 "allow" 被映射为 HANDLED → 违例。
- 反例：fast 声明被接受或 ops 报告 FAST；strict-hot 下慢 hook 被调用（trace>0）→ 违例。
- 反例：budget 异常被 Python 捕获并返回 LEGAL 却通过 → 违例。
- 对照：同插件合法输入返回 LEGAL/ALLOW/HANDLED 且 trace=1；失败后再次合法调用成功。
- 超时/崩溃不算成功拒绝；进程级 trace 计数证明 Python 是否被实际调用。

## 边界

- 真实 type_system/auth host/disposal host 的端到端准入未接线（M2 类型系统当前拒绝 SLOW checker；auth host M4；处置 host M6a）；本探针只验证 M7 角色适配 ops 的契约语义 + 真实 gate 对慢 hook 的拒绝路径，不冒充端到端 MPS 证据。
- disposal 是阻断后插件，不是 gate 每操作 hook；strict-hot 拒绝对 checker/auth hook 与业务目标（准入前拒绝）验证，disposal 仅验证路径分类与失败关闭。
- 不验证完整 P/T/B/L 授权策略或 checker 依赖图/类型注册（M2/M4）。

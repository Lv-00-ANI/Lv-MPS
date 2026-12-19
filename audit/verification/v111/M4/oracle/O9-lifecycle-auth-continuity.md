# O9 生命周期与独立授权连续性

- 依据：D13 §9.5（独立授权与生命周期所有权、父停止/退役/终止、移交同代/新代、独立账保留）、§6.1/§6.6、§19.2；T5 MPS-46/33/40；架构 §6.6/§10.4；冻结 `kernel/auth.h`、`kernel/modes.h`、`kernel/binding.h`、`kernel/lifecycle.h`。
- 论域：M4 auth/mode 对生命周期事件的消费语义与可观察行为；M3 生命周期/交接完整编排、M6a 效果结算、M6b 崩溃恢复不在本 oracle 范围。

## 不变量

1. **父停止/终止**：父级停止/退役/终止子域后，子域不能继续使用其任何权利（含独立 T）；gate/CellCore 祖先检查与生命周期通知共同阻断新准入；父/兄弟不得借用；签发者/资源所有者独立授权账务保留（不被抹除、不转移给父）。
2. **同代移交**：OWNER_TRANSFERRED + SAME_GENERATION：独立 T 按原签发者约束继续有效；父级委托 T 不随移交延续（新父级需重新委托）；服务权/控制权转移不转移授权；不产生双主授权。
3. **新代/新映像/REAUTH**：NEW_GENERATION/NEW_IMAGE/REAUTH_REQUIRED 使受影响 Cell/实例的 T/B 失效；旧授权不得自动延续，须签发者重新签发；独立账保留供审计但旧 T 不用于新代。
4. **DESTROYED**：B/L 丢弃；独立授权账保留（不可用、不可被父使用）；FAILED：新工作失败关闭、未结责任保留（清理/外部效果撤回归 M6a）。
5. **事件语义**：notify 幂等；未知 Cell→`E_STALE_HANDLE/HANDLE_STALE`；无效参数→`E_INTERNAL`；模式侧：新代/新映像/REAUTH 使旧 Cell 代授予失效，域授予记录保留但新 Cell 仍需显式 cell_add 授予（不自动带模式）；STOP/ADMISSION_CLOSED/DESTROYED 使该 Cell 检查失败关闭而授予历史保留。
6. **不误报**：终止不等于外部效果已撤回；M4 不把生命周期通知当作效果结算证据（登记边界）。

## 可观察面

- `notify_lifecycle` 返回码/幂等；`decide`/`explain` 与 `grant_get/list`（flags/账务可见）；`task_get_binding`；`cell_mode/grant_check`；`stats.lifecycle_events`；gate/CellCore 状态与准入结果；父/子/兄弟三元组对照。

## 正例/对照

- 父停止前子独立 T 决策 ALLOW；父停止（notify+CellCore 祖先停止）后同一请求失败关闭、子不能使用、父/兄弟不能借用；独立账在 issuer 侧仍可查/保留；重复通知幂等。
- 同代移交后：独立 T 仍 ALLOW（签发者不变）、委托 T 失效（须新父重签）；新代/新映像/REAUTH 后旧 T 失效、重签后新代可 ALLOW（对照）。

## 负例/反例

- 父停止后子继续用权；父借用/吞并子独立授权；兄弟借权；移交自动延续父委托；新代沿用旧授权；DESTROYED 抹除独立账或父可用；双主授权；终止被当作外部效果已撤回；事件重复改变结果；未知 Cell 被接受。

## 故障注入

- 父停止时子在途；子/父崩溃（FAILED）；移交中签发者撤权；重启恢复重新取得 T（归 M6b）；事件顺序异常/重复（小规模稳定断言）。

## 判定

- 父停止零子权利、无借用、独立账保留；同代移交独立延续/委托不延续；新代重签；DESTROYED/ FAILED 语义正确；与 gate/CellCore 可观察组合一致；M3/M6a/M6b 未落盘部分明确登记不冒充。

# O3 撤销、到期、响应期限、策略版本与决策计划

- 依据：D13 §6.6、§7（授权变化/时间）、§8.3、§12.5、§19.2；T5 MPS-33/40/46；P-013 D3；架构 §6.5/§8.3；冻结 `kernel/auth.h` 规范规则。
- 论域：T 的撤销/到期/前驱版本、response_deadline、policy/plan 版本一致性；在途结算细节归 M6a。

## 不变量

1. **撤销权限**：仅签发者本身或有权上级可撤销（内核 scope 走内核路径；域所有者撤销其签发者范围的授权）；非授权者拒绝；CAS `expected_auth_version` 不符→`E_CONSTRAINT_CHANGED/VERSION_MISMATCH`；撤销为该版本终态，保留历史、不复活。
2. **到期边界**：`expires_at` 非零时，同 boot 代下 `now >= expires_at` 即失效（不依赖定时器）；时钟 boot 代不同→失效；`expires_at == 0` 无期限。到期动作 RECLAIM/ESCALATE 记录在 T，不硬编码全局期限。
3. **前驱/版本**：supersede 需 `predecessor_ref` + 期望当前版本；同 `grant_id` 新 `auth_version = old+1`；旧版 SUPERSEDED 不再用于新准入；被撤/过期前驱不可 supersede；未知 grant→E_STALE_HANDLE。
4. **响应期限**：`response_deadline` 界定变更后在途收敛窗口；不延长新准入、不恢复已撤/到期授权。
5. **策略版本**：`policy_version` 非零且不降；同版本同哈希幂等、同版本异哈希 `auth.policy_conflict`、降版 `auth.version_changed`；新策略递增 `policy_generation` 并使旧计划 stale。
6. **决策计划**：B 绑定 plan/policy；新策略后旧 plan 的请求返回 `out.status = E_CONSTRAINT_CHANGED`（非 LEGAL；不得发起新效果）；`plan_compile` 在当前策略下重判、递增 plan_version、更新 B；`plan_get` 缺失/旧计划可区分；已在途旧操作可结算但不产生新权。
7. **M1 兼容**：策略/计划变化不破坏 M1 显式默认最小绑定语义（无 M4 完整 B 时按 M1 规则）。

## 可观察面

- `grant_get/list` 的 flags（REVOKED/SUPERSEDED/EXPIRED）；`grant_revoke` 返回；`decide` 的 verdict/reason/out.status；`policy_install` 的 `policy_generation`；`plan_compile/get` 版本/内容哈希/状态；`stats`（grants_revoked/expired/superseded、plans_active）；`explain` 逐来源。

## 正例/对照

- 合法撤销（issuer 自身）→拒绝新决策；合法 supersede→新版本 ALLOW、旧版本 stale；期限前 ALLOW、到界/超界后拒绝；新策略安装后旧计划请求返回 `E_CONSTRAINT_CHANGED`，`plan_compile` 后同请求恢复 ALLOW；同版本同哈希幂等成功。

## 负例/反例

- 非授权者撤权成功；CAS 不符仍撤；撤后旧版复活/被用于新准入；过期边界被当作有效（`now == expires` 仍通过）；跨 boot 代仍用旧期限；降版/同版异哈希被接受；新策略后旧计划仍 ALLOW；旧计划发起新效果；旧许可随新策略生效；supersede 已撤前驱。

## 故障注入

- 撤销发生在操作在途；策略替换时 B 在途；时钟/重启（boot 代变化）；撤销/策略后新准入与在途结算区分；检查旧账保留与失败关闭。

## 判定

- 撤销/到期/版本/策略/计划契约边界精确；失败关闭且无新效果；旧在途可按期限收敛但不延权；原因与 detail 可区分；允许/拒绝有对照。

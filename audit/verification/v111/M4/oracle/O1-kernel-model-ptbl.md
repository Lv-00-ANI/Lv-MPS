# O1 内核默认授权模型 P/T/B/L 与签发不越权

- 依据：D13 §6.1（约束材料与两次绑定）、§6.2（合成/子集/缺键）、§6.6（授权不扩张与额度守恒）、§19.2（参考模型）；T5 MPS-33/40；P-013 D3；架构 §6.4；冻结 `kernel/auth.h` 规范规则。
- 论域：仅内核默认授权插件（`kplug.kernel_auth`）的 P/T/B/L 参考模型，不把 P/T/B/L 强加给用户授权插件。

## 不变量

1. **P（能力快照）**：`Cp` 是编译允许视图条目集；**空 Cp = 显式空能力范围（拒绝一切），绝不是无限**。P 按 `snapshot_version` 精确引用；未知 P 不得被 T 引用。`content_hash` 覆盖 P 规范字段且确定性。
2. **T 不越签发者权限**：任一授权 T 的 Ct ⊆ 签发者范围（父委托时 ⊆ 父 T 的 Ct；资源所有者/域所有者/内核/其他权威时 ⊆ P.Cp），且每项 ALLOW 的额度 ≤ 有效上限（min(非零 P.param_limit_units, 非零 resource_limit_units, 匹配条目 max_units)）；父委托另受父 T 额度上限约束。签发者无权/不可用、父授权缺失或不可委托、非父子、目标实例/p_ref 不一致→签发拒绝。
3. **两次绑定**：P 在实例侧；B 在任务/子 Cell 侧把 subject 绑定到 target_instance/P/T；B 的 subject 必须属于 T（T.subject 或其后代），target_instance/p_ref 必须一致，mode 必须等于 subject Cell 权威模式；替换 B 使 `effective_generation` 单调递增，旧 B stale。
4. **L 只读**：运行账镜像门/CellCore 的在途与预留；L 不写回 P/T。
5. **失败关闭**：缺 B/损坏 B/缺 facts/未知 facts codec/未知 OP flags/目标不一致→不 LEGAL；空 Ct 为显式拒绝，缺键为未判定；二者可区分。
6. **M1 兼容**：M1 显式默认 v1 绑定继续有效并保持失败语义；存在完整 B 时 B 权威，不一致失败关闭；M4 不削弱 M1 拒绝路径。

## 可观察面

- model ops：`capability_install/get`、`grant_issue/get/list/revoke`、`task_bind/unbind/get_binding`、`ledger_get`、`decide/explain`、`stats`；记录字段、`content_hash`、`source_kind`、flags、`diag.reason/detail`。
- 对照：同一模型下合法签发/绑定/决策成功（ALLOW/LEGAL），逐项移除必要前提→具名拒绝且零副作用。

## 正例/对照

- 资源所有者对子 Cell 签发 Ct⊆Cp 的 T；域所有者（同 realm 根 Cell）签发；内核路径签发；父 Cell 以 DELEGABLE 父 T 委托子集/降额；B 绑定后 decide ALLOW/LEGAL；`explain` 列出来源；M1 v1 显式默认绑定可建立。
- 对照：P 空 Cp 时同请求不得 ALLOW（须显式拒绝/未判定）；Ct 缩小后越界键不再覆盖。

## 负例/反例

- 引用未知 P；父 T 未标 DELEGABLE/已撤/过期仍委托；非父签发委托；子 Ct 超父或额度超父/P/资源上限；伪造资源所有者/域所有者/内核身份签发；T 的 subject 不属 B；B 缺/损坏/模式不符；缺 facts 仍放行；元/内核身份无 T 仍放行；缺键当全集。

## 故障注入

- 签发者不可用/停止；P 不存在；B 代际陈旧；grant 被 supersede/revoke；故障后合法路径仍成功。

## 判定

- 逐项授权不越权；两次绑定一致；空集/缺键/越界/缺绑定失败关闭且可区分；允许路径有对照；错误映射与冻结头一致。

# O6 授权 provider 绑定、失败关闭与内核授权边界

- 依据：D13 §19.1/§19.3（内核授权边界、用户插件绑定、失效失败关闭）、§6.7、§8.2、§12.5；T5 MPS-39/51/33；P-013 D3/D4；架构 §8.2/§8.5/§8.6；冻结 `kernel/auth.h`、`plugin/auth.h`、`kernel/binding.h`。
- 论域：AuthBinding 解析/路由、显式 kernel default、用户 provider 多套绑定与失败关闭、内核组件边界、strict-hot/慢路径；真实插件加载/retire guard 集成归 M3/M7。

## 不变量

1. **显式默认 vs 缺失**：只有 ACTIVE 的 `KERNEL_DEFAULT_EXPLICIT` AuthBinding 才走内核默认；缺失（ABSENT）或损坏→失败关闭（`AUTH_MISSING`/`binding.absent`），绝不隐式回退内核默认放行；“未指定”须由装配/域所有者物化为显式记录。
2. **解析顺序与多套并存**：用户 provider 可分别绑定 CELL/COMPONENT/DOMAIN；解析 CELL > COMPONENT > DOMAIN > KERNEL_COMPONENT；不同作用域/域绑定不同 provider 各自路由；绑定缺失/损坏在所用作用域失败关闭，不尝试其他 provider。
3. **provider 失败关闭**：用户 provider 非 OK、非法 verdict、UNDECIDABLE、异常、超预算、不可用→治理域失败关闭并报告（若故障事实可观察）；不回退内核默认，不换其他 provider；`result.policy_version != query.policy_version` 不得 ALLOW。
4. **M4 special**：跨对象/模式授予查询只发给导出 `lvmps_auth_m4_v1` 且具对应 `LV_AUTH_M4_CAP_*` 的 provider；v1-only provider 不接收 special 查询，不能放行（`auth.provider_unsupported`）。
5. **内核边界**：KERNEL_COMPONENT/KERNEL_MATERIAL 仅内核默认+内核路径；用户 provider 绑内核组件→`binding.user_manages_kernel`；provider id 声称内核授权→`binding.user_replaces_kernel`；域授权插件自绑→`binding.self_binding`；用户不能解绑内核 scope；内核组件请求由内核授权处理，无隐式特权。
6. **版本/切换/恢复**：provider 切换或版本更新须显式新绑定代；旧 B/决策 stale（`E_CONSTRAINT_CHANGED`）直至重判/重绑；无自动升级；相同 ACTIVE 内容幂等；恢复同绑定。
7. **路径分类**：记录并校验 provider path_class；strict-hot 部署拒绝慢 provider 或失败关闭（`auth.provider_slow`/SLOW_PATH_DISALLOWED）；慢决策在提交锁外并计数；fast 不得在 strict-hot 走慢路径。
8. **引用保护**：已绑定 provider 在 live hold 期间不可卸载（`E_DRAINING/retire.refs`）；解绑/排空后 release；指针不跨 unload 缓存；M3 未落盘时登记未覆盖。

## 可观察面

- `bind_provider/get_provider_binding/unbind_provider/list_provider_bindings`；`stats`（provider_bindings_active/kernel_default/user、explicit_default_decisions、user_manages_kernel_denied、self_grants_denied）；AUTH hook 经 gate 的返回码/零回调/故障事实；provider 夹具调用计数与观察到的 query flags；`model_ops->decide` 的 flags（EXPLICIT_DEFAULT）；`diag.detail`。

## 正例/对照

- 显式内核默认绑定→请求 ALLOW；两个用户 provider 按域/CELL 绑定分别路由；provider ALLOW→执行一次；provider 切换后新绑定生效、旧 B stale；v1-only provider 普通查询 ALLOW；M4-capable 跨对象查询 ALLOW；同内容重绑幂等；非 strict-hot 慢 provider 可运行并计数。

## 负例/反例

- 无 AuthBinding 却放行/隐式内核默认；损坏记录仍加载/回退旧代；provider 失败/异常/UNDECIDABLE/非法 verdict→ALLOW 或回退内核默认；v1-only 收到 special 查询或放行；用户绑内核组件/冒充内核授权/自绑/解绑内核成功；provider 切换自动升级/旧 B 仍被接受；strict-hot 调 slow provider/放行；已绑定 provider 被卸载；策略版本不匹配仍 ALLOW；多 provider 时回退其他 provider。

## 故障注入

- provider 不可用/抛错/超预算/自报 UNDECIDABLE；绑定缺失/损坏/过期/撤销；切换/解绑竞态（小规模）；strict-hot 配置；retire guard hold/release（若 M3 可用）。

## 判定

- 显式默认与缺失可区分且缺失失败关闭；多套绑定正确路由；任何 provider 失效均失败关闭且不回退；内核边界拒绝精确；无自动升级；strict-hot 慢路径被拒/关闭；引用保护可观察（或明确登记未覆盖）。

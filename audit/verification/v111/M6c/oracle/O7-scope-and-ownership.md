# O7 范围、归属边界与证据口径

## 1 本验证关闭什么

- 只产出 **M6c 切片** 的独立证据：EU1–EU10 中实际执行通过的探针检查点；不关闭 MPS-12/19/31/48/49/51 整项，不关闭 G 门，不宣称生产可用。
- 任何 blocked/未执行/仅 planning 的项不计入通过；实现自测与旧 309 不计入。

## 2 归属（不在 M6c 独立验证内重新证明）

| 主题 | 归属 | M6c 的界面 |
|---|---|---|
| 类型注册/CIC/检查插件/所有权派生 | M2/M4 | update 捕获 base types/checkers hash 与 kernel-auth 绑定；rebuild 读取 recovery 分类与绑定存在性 |
| 生命周期/交接/handover of instances | M3 | host 只监督进程；rebuild 对 ALIVE 实例只读不重启 |
| 授权/模式/跨模式入口 | M4 | trust 两轴独立；proof 不替代本地 gate |
| 依赖视图/撤销 | M5 | 不涉及 |
| 效果/outbox/故障/处置 | M6a | rebuild pending 只读对账不重放（与 M6b/M6a 界面） |
| 存储/恢复/制品/git | M6b | update 的 store/git/artifact/retire 与 rebuild 的 recovery 调用；M6c 只验这些调用的外部可观察契约（如 retire hold 阻止释放） |
| 多进程/隔离联调/性能/压力 | M8 | 本验证提供单机小规模真实进程/通道证据，不外推到性能 |

## 3 剩余风险与登记

- 探针不能证明"所有可能输入"：每项为等价类/边界/负例/单点变异的确定性搜索；未观察到反例限定于所列观察面。
- 跨机分布式、真实 GitHub Releases/独立制品区、真实密钥验签、断电耐久不在本地范围（U2/U3/U4）。
- A1 真实候选执行、commit unknown 故障注入、完整 rebuild_recover 若未实跑：在 report.md 的"未覆盖/blocked"逐项登记，不计通过。
- 依赖变更（实现自报的 Q-M6c-04/05 限制）若经 real-abi 复现，登记为接口限制或缺陷，不静默接受。

# M5 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 审核对象 | M5 4 头：新增 `kernel/{views.h,deps.h,revocation.h}`、`plugin/dependencies.h`；`v111-m5-contract-report.md` |
| 验证 | 4 头逐一 C17 -Werror 自包含；组合/结构体探针；ASCII；plugin/dependencies.h 不 include kernel 头；`revocation.h` include M6a `kernel/effect.h` 快照（1517 行）通过（m5-contract 实跑） |
| 结论 | **M5 公共头与契约冻结**（条件：M6a `kernel/effect.h` 保持向后兼容追加，冻结后由 lead 复跑头检查）；未提交。 |

## 1 接受事项

- 依赖视图：`kernel/deps.h`/`views.h` 定义依赖边 D/R/V、两索引、变化键增量刷新与传播去重、身份敏感、稳定代理、provider/binding 代际、committed 冻结、retiring 旧代清理、无裸名解析；`plugin/dependencies.h` 用户依赖声明/服务暴露/跨域补偿适配（不 include kernel 头）。
- 撤销：`kernel/revocation.h` 定义撤销单位/唯一执行权/冻结排空/独立性策略（默认 DENY 或 ISOLATE，M5 校验 M6a evidence 全部前提/测试位）/共享写默认 REFUSE 或隔离重建/跨域仅补偿/依赖排序暂停/四栏报告（undone/skipped/refused/residual，compensated/pending 另记）/未知不完成/export+resume；不重定义 M6a 的 effect/contribution/independence/disposal 类型。
- 符号：`lvmps_deps_ops_v1`（kplug.deps 17 操作）、`lvmps_revocation_ops_v1`（kplug.effects 可选扩展 9 操作）；M5 实现 lane 后续分派（deps/views/service 与 revocation 编排）。
- 契约边界：M5→M6a（M5 可 include `kernel/effect.h`；M6a 不 include M5）；M5 只做撤销编排/策略/四栏报告，不重定义效果数据。
- MPS-03/09/10/36/37/38 仅 M5 切片；本任务未实现/未验证运行时语义，不关闭整项/G 门。

## 2 交接待办

- `m0-contract` 在 M6a 头落盘后统一更新 README（头数）、`check-headers` required/user-surface（加 M5 头与 `plugin/dependencies.h`）、`contract_check`/入口矩阵；登记 L0-M5-01（4 头/ops 符号）等。
- 冻结后变更走 L0 并通知 M5 实现/验证 lane；M6a `effect.h` 若需破坏性变更须先协调（当前冻结依赖其兼容追加）。
- 本文件与全部 M5 证据未提交；最终统一审核/重构与批准后提交。

# M10 C1–C6 契约冻结评审（D-1..D-10）

日期 2026-12-20；审核对象：`v111-m10-contract-report.md` 与 8 头（fault/gate/assembly/update/ownership/initial/type 修改；binding 未改）。m10-contract 自测：8 头逐个 C17 -Werror PASS、组合 selftest PASS、check-ascii 186、check-headers 53/52、13 受影响源 -fsyntax-only PASS。

## 接受裁定
- **D-1**：接受新增 `kernel/ownership.h` 为第 53 个公共头；README/check-headers required 53/contract_check 符号/入口矩阵由 task-80（m0-contract）整合；不动既有 52 头声明值。
- **D-2**：接受 C1 单 observer 回调（非 hook kind、无设置/移除 API），`LV_FAULT_FLAG_MINIMAL_PROJECTION=1<<3`，`RESERVED_MASK` 扩至 ~15u；旧 flags 值保持。
- **D-3**：接受“一事件一事实”：observer 成功只写全字段事实，不另写最小日志；observer NULL/失败→最小日志 + MINIMAL_PROJECTION；最小也失败→FAULT_UNRECORDED；不得静默降级/删事实/改拒绝语义。
- **D-4**：接受可选 `verifier` 配置，NULL 时由内核真实服务解析/失败关闭；stage 9 全量就绪先检后发，零部分发布。
- **D-5**：接受 admission `auth_version`/`disposal_version` 作为期望值：0=采用真实观测(auth)/未声明(disposal)；gate tuple 用观测值；移除合成 auth_version=1；旧 M3 测试按新语义适配。
- **D-6**：接受 C3 受治理派生类型注册 + 快照比较路线（非独立模型复算）；`LVMPS_TYPE_SYSTEM_API_VERSION` 3，旧 `_M2=2` 保留；首差异正例需真实第二合法 registry 状态。
- **D-7**：接受 A1 执行上下文/执行器 ops 与 `LVMPS_UPDATE_API_VERSION=2`（旧 `_V1=1` 保留）；真实候选启动/隔离/旧规则/保留旧代/commit 前 candidate_rules_active=0 不得弱化；具体执行放置由 WP-15 实现。
- **D-8**：接受 ownership.h 五维单主/双确认/义务移交结清/END 三选一；`kplug.resource` 符号 `lvmps_ownership_ops_v1`。
- **D-9**：接受 C6 manifest 口径：9 个新包装器 REQUIRED|AVAILABLE；resource/scheduler 仅声明（无 REQUIRED，待 WP-10/后续）；verify_hooks OPTIONAL；manifest=loaded 需 matched==required 且无 unlisted/mismatch/duplicate；P-013 D1 修订由 lead 登记。
- **D-10**：`contract_check.c` 两处版本断言更新（update==2、type==3）与 53 头 required、M10 符号断言由 task-80 更新；README 53 头/L0-17 登记。

## 冻结范围与依赖
- 本冻结自 lead 消息起生效：C1–C6 头/D-1..D-10 可按此启动实现（WP-06/07/08/09/10/15）；`m10-auth-unit-gaps` 仍可在 auth.h/unit.h 追加（已单独批准，不影响本头）；其余人不得改这些头。
- 旧声明/结构前序/错误码闭集保持；`check-headers` 当前 required 52（ownership.h 需 task-80），`contract_check` 版本断言暂未更新；在 task-80 完成前不得宣称 `v111-check` 通过。
- WP-06 与 WP-02 串行热路径文件（gate.h/gate.c），待 m8-hotpath-fix 停写后再开写。


## L0-M10-01（2026-12-20）

- m6c-verifier 发现 `update.h` legacy A1 fail-closed 注释写 `LV_E_NOT_READY / LV_REASON_UNJUDGED`，但 `common.h` 的 `lv_reason` 闭集无 `LV_REASON_UNJUDGED`（只有错误码 `LV_E_UNJUDGED`）。
- 裁定：保持闭集不增原因码；legacy A1 fail-closed（旧 struct_size / exec==NULL）用 `LV_E_NOT_READY / LV_REASON_NOT_READY (update.a1)`，`a1_state=NOT_STARTED`。lead 已修正头注释（纯注释，无 ABI/行为变化）。

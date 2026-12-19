# M6c 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 审核对象 | M6c 4 头：新增 `kernel/{update.h,process.h,host.h,trust.h}`；`v111-m6c-contract-report.md` |
| 验证 | 4 头 C17 -Werror 独立/组合编译；`M6C CONTRACT SELFTEST` PASS；`check-headers` 52 头 PASS；`check-ascii` 162 files（m6c-contract 实跑）；未跑机制/真实多进程 |
| 结论 | **M6c 公共头与契约冻结**；D-1..D-13 默认裁定接受；未提交。 |

## 1 裁定（报告 §5 D-1..D-13）

- D-1：新头 4（48→52）；README/harness/required/contract_check/入口矩阵/L0-16 由 lead 交 m0-contract 统一整合（task 另派）；本任务未改。
- D-2：A2 可检查契约（MANIFEST/TYPE_PROTOCOL/BUDGET/BEHAVIOR/INSTALL/CUSTOM + canonical contract_hash）作为实现契约/P-013 候选；候选 product 仅被验证输入。
- D-3：`boot_update`/`control` 为内核插件（`lvmps_boot_update_ops_v1`、`lvmps_control_ops_v1`）；host/xproc/trust 为直接 API；不新增固定点。
- D-4：A3 拒绝 IDENTICAL/VERSION_ONLY；仅声明且可核验的实质观察面差异通过。
- D-5：rollback=新 reverse commit+新代；旧代 release 需独立服务+责任完整+无 live retire hold；不删历史。
- D-6：旧/当前规则与旧/当前 kernel-auth 捕获；候选新规则/新 auth 在 commit 前不得生效；commit CAS。
- D-7：控制代持久唯一；Stage-0 监督独立于控制进程；无法确认旧控制终止不得生成新控制。
- D-8：重建报告 ISOLATED 不发布；INCOMPLETE/BLOCKED 仅 ALLOW_BLOCKED_AFFECTED 且受影响 blocked；pending 只读探测不重放。
- D-9：takeover list 完整性（list_ref/digest）；未证明完整不得接权。
- D-10：信任锚/签名责任/隔离部署两轴独立；底层不验签（lower_layer_signature_verified=0）；untrusted 必须独立进程+最小 OS 权限+实际 enforced 资源入口。
- D-11：不改 retire.h；live retire hold 阻止旧材料 release；与 M3/M6b retirement 对接。
- D-12：远程四态（发送≠执行、UNKNOWN≠零效果）；最小授权证明不替代本地 gate；共享内存权限/所有权/撤销/世代；SCM_RIGHTS fd 授权。
- D-13：实现/验证分工：M6c 实现 lane（boot_update/control/host/xproc/trust）与独立 M6c verifier；MPS-12/19/31/48/49/51 仅 M6c 切片，不关闭整项/G 门。

## 2 后续

- 统一整合 52 头（m0-contract task）；M6c 实现/验证在 M5/M6a 收尾后或并行排期；真实多进程/socket/SCM_RIGHTS/shm/隔离/签名需实现与独立证据。
- 本文件与全部 M6c 证据未提交；最终统一审核/重构与批准后提交。

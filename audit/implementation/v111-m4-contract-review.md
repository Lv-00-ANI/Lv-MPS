# M4 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 审核对象 | M4 5 头：新增 `kernel/{binding.h,modes.h}`；`kernel/auth.h`、`plugin/auth.h` 追加 M4（M1 API=1/布局/符号保持）；`v111-m4-contract-report.md` |
| 验证 | `check-headers` 41 头 PASS；`M4_SELFTEST_OK`；`check-ascii` 100 files；`check-doc`；`v111-check` RC=0（104 checks、41 headers；M1/M2 lib 构建通过） |
| 结论 | **M4 公共头与契约冻结**；M4 全追加、不破坏 M1/M2；未提交。 |

## 1 裁定（对应报告 §6）

1. **冻结 M4 头与 L0-M4-01..07**；`kernel/auth.h`/`plugin/auth.h` 保持 API=1/旧结构/符号/错误映射，M4 全追加；错误码/lv_reason 闭集不扩，用 `auth.*`/`mode.*`/`binding.*` detail token。
2. **未指定 vs 缺失**：运行时 `ABSENT`=失败关闭，不隐式回退；所谓“未指定使用内核默认”必须由装配/域所有者物化为显式 `KERNEL_DEFAULT_EXPLICIT` 记录；缺失/损坏≠未指定。
3. **受限父 + 非受限子**：允许**显式独立授予**（合法独立权威：域所有者/授权插件/内核路径，非父授予）创建非受限子 Cell；禁止父自动/派生/继承；仅有父级委托或堡垒式声明不得产生；授予须为结构记录且带权威证据；检查/类型/用户插件不得自声明。
4. **resolve_symbol**：接受 M3.2 `lvmps_meta_loader_ext_ops.resolve_symbol` 用法；缺失→`provider_caps=0`、M4 专用功能失败关闭，不静默回退。
5. **模式 ops 归属**：由 `kplug.kernel_auth` 导出 `lvmps_mode_ops_v1`；模式服务与内核默认授权同插件、共享域/控制权威边界；M4 实现可拆模块，但包装导出由 m4-auth 统一集成。
6. **域所有者/安装关系核验来源**：来自内核/装配/结构记录/控制代/域表与绑定权威证据；不由被授予者/其检查/类型插件自报；无权威证据→拒绝；独立授予可超父但仍受限目标的资源所有者上限/域治理范围。
7. **binding/facts helper 归属**：m4-auth 实现 `lvmps_binding_content_hash/encode/decode/validate` 与 auth facts 编解码 helper；M6b 调用，不重复实现；规范字节/代际/缺失/损坏/显式默认映射按 `binding.h`。
8. **decide facts**：M4 完整授权 decide 要求 `OP_V1` facts（含跨对象/模式授予 facts）；缺 facts/不支持 codec→失败关闭；M1 最小 kernel_default 路径保持兼容（无 facts 的最小调用仅用于 M1 兼容，不用于 M4 多来源/跨对象判定）。
9. **v1 绑定与完整 B 共存**：M1 显式 kernel_default 最小绑定与 M4 AuthBinding/DisposalBinding/ModeGrant/TypeBinding 共存；v1 记录不丢失；新域/安装按 M4 记录；恢复同绑定、不自动升级；旧 M1 记录语义不静默改变。
10. **模式 gate hook/热路径**：模式检查在门/句柄边界以 fast/有界方式执行；`strict-hot` 不得调用慢路径；模式不绕过类型/所有权/授权；模式≠信任/隔离；`TRIAL_ONLY` 仍不宣称强制（M6a/后续）。
11. **时间/恢复**：到期边界 `now >= expires`；monotonic 带 boot_generation；恢复同模式/同授予，不延期旧票据、不恢复已撤回授权；时钟/重启不比较跨代；持久化由 M6b 结构层/绑定记录承载。
12. **README/harness/contract_check**：由 lead 在 task-42（m0-contract，待 M3/M4/M6b 头齐备与 M7 构建稳定）统一整合为当前 41 头、required/user-surface、M3/M4/M6b 断言、L0 登记；本任务不改。
13. **M4 实现拆分**：`m4-auth`（auth model/provider/binding helper/facts/多来源/决策计划 + `kplug_kernel_auth` 包装与 mode ops 导出）；`m4-modes`（mode service/cell modes/cross-check/notify_lifecycle/gate hook 模块）；`m4-verifier`（独立验收 P/T/B/L/多来源/独立/撤销/到期/自授拒绝/受限父/绑定/模式/恢复）；M6b 负责持久化/恢复编排。

## 2 集成/后续

- 当前树 41 头（26 旧 + M3 10 + M4 5 + M6b 5? 说明：M4 报告为 41；以实测 `check-headers` 为准）；M3/M4/M6b/M7 合约完成后统一 README/harness/required/user-surface/contract_check。
- M4 头冻结后变更走 L0 变更并通知 m4-auth/m4-modes/m4-verifier；不修改 M1/M2 冻结语义。
- 本文件与全部 M4 证据未提交；最终统一审核/重构与批准后提交。


## 3 契约澄清 L0-M4-09（授权绑定失效与模式授予，2026-12-19）

- 问题：`DOMAIN_AUTH_PLUGIN` 签发的 ModeGrant 若在 AuthBinding 被移除/替换后继续有效，将绕过授权权威变更/失败关闭语义（m4-modes 报告 §6 遗留提示）。
- 裁定：**纳入 M4 强制**。AuthBinding 的移除、替换、损坏/过期或 provider 生命周期失效时，由旧 AuthBinding 权威签发的 DOMAIN_AUTH_PLUGIN ModeGrant 必须被失效（revoked/invalidated）或在 grant_check 时重新核验 authority binding 版本/状态并拒绝陈旧授予；恢复/重建不自动复活旧授予，须重新授予。
- 责任：m4-auth 在 AuthBinding 生命周期事件中携带 provider/binding 版本与失效原因；m4-modes 在 notify_lifecycle/ grant_check 实现失效或重验并补测试；m4-verifier 增加反例（provider 解绑/换版本→旧模式授予不通过；重新授予后才通过）。
- 其余提示：gate 不传 hook diag.detail 为既有设计，m4 断言经 ops/cell_mode/grant_check；DOMAIN{0} 口径已对齐。

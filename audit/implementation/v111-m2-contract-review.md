# M2 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-18 |
| 审核对象 | M2 契约报告、26 个公共头（新增 `kernel/cic.h`；`type.h`/`kernel/type.h` 追加式 M2；`kernel/meta.h`/`constraint.h` 注释澄清）、README、harness、`v111-m2-contract-report.md` |
| 独立复核 | `bash tests/v111/harness/check-headers.sh` PASS 26/26（C17 -Werror、必需集合、user/kernel 隔离）；`check-ascii` 72 files、`check-doc` OK（m2-contract 实跑）；完整 `v111-check`/`v111-test` 待各 lane 稳定后由 lead 复跑（m2-cic WIP 曾致集成编译告警，非契约问题） |
| 结论 | **M2 公共头与契约冻结**；接受 L0-04–L0-07；M1 语义/前缀不变；未提交。 |

## 1 接受的裁定（对应报告 §6）

1. **冻结 26 头与 L0-04..07**；`LVMPS_TYPE_SYSTEM_API_VERSION=2`、`LVMPS_CIC_EVIDENCE_VERSION=2` 为 M2 基线；M1 测试/探针/decider 常量按编译期/证据版本同步，不改变 M1 语义断言；所有 lane 终态后统一复跑。
2. **CIC 缓存键方案**：不改 `judge.h`、不新增 keyed decide；CIC 缓存键 = model/facts/codec/预算/judge kind/config·evidence digest，不含 type/checker/view_epoch；绑定/视图/重验由 `kplug.type_system` 负责；缓存命中只复用同键证据、不替代视图/绑定/门；池/缓存失败关闭；keyed 缓存留待 M3/M4 另立契约。
3. **快照 merge/current**：旧快照接受不回退；仅在快照含当前 R 标 SUPERSEDED 且新 S 未在 registry 时前移；S 已非 current/分叉/异内容→`snapshot.conflict`；checker/base 根不来自快照（须已注册/内核材料已装且逐项一致）；快照自包含闭包；只增合并；空表导入还原 generation；同绑定同字节；原子导入；失败零变更；VERIFY_ONLY 零变更。
4. **视图语义**：新类型版本不使旧版本视图失效（MPS-42 旧实例固定）；仅显式失效/CIC 证据变化/绑定丢失/重验失败使旧视图 STALE/INVALID；STALE→`E_CONSTRAINT_CHANGED`（保留 stale_reason/detail）；INVALID 保留精确绑定失败码/预算；`view_epoch` 类型域与门 Cell 域不数值比较；门版本仍由 gate commit+constraint hook 复核；零回调/零预留/BLOCKED。
5. **M2 范围边界**：M2 不含 checker/type unregister/retire/delete（引用保护/插件卸载归 M3，MPS-45 切片不冒充整项）；不含持久缓存/恢复编排（M6b）；不声称完整 MPS-41–47。
6. **ownership 扩展**：base_types 11 项填完整扩展；用户类型可选（M1 档允许）；扩展存在即须完整（dim_decls 覆盖全部声明维一次 + effect_attribution 非空；action_rules 可空）；11 项基础/必需根不变。
7. **冻结后流程**：m2-types/m2-cic 按冻结头对接；lead 在 lane 停写后复跑 `v111-check`/`v111-test`/`v111-harness`/`v111-plugins`/`check-*`/`lock-test`；m2-verifier 真实 ABI signoff 用新 run-id 记录 tree/lib SHA；实现/验证证据另见 task-28/29/30。

## 2 实施注意

- `API=2`/`evidence=2`：m2-types 更新 type tests/harness 期望；m2-cic 同步 `LVCIC_DECIDER_VERSION`/证据与 `kernel/cic.h` 可选 ops（若导出 `lvmps_decider_cic_ops_v1`）；m2-verifier 探针按新版本断言；不得修改 M1 冻结语义。
- 快照/视图契约实现量大：若 m2-types 发现不可实现/需简化，必须走 L0 变更并通知 lead/verifier，不静默偏离；快照哈希 FNV 非密码学，安全依赖结构/根/CIC 重判/绑定/门，verifier 需反例覆盖重算哈希伪造。
- CIC 外部内核仍只读；CIC 能力边界（Fix/indexed/IND/CONSTRUCT/CASE）按 CIC-001 记录；不支持项必须明确 FAIL 关闭，不得伪装 LEGAL。
- M2 证据不关闭 MPS 整项/G 门；旧 309 不计入；未提交/未推送。

## 3 待办

- m2-contract（task-27）交付完成；后续如需 diff 由 lead 联系。
- m2-types（task-29）、m2-cic（task-28）实现；m2-verifier（task-30）计划/oracle/真实 ABI；lead 最终冻结复跑与 M2 出口评审。


## 4 契约澄清 L0-M2-01（插件描述符版本 vs 证据版本，2026-12-18）

- 集成问题：m2-cic 将 `LVCIC_DECIDER_VERSION=LVMPS_CIC_EVIDENCE_VERSION=2` 同时用于 `kplug_decider_cic` 描述符 `.version`，与 `initial_plan.c` 的 `kplug.decider_cic.expected_version=1` 冲突（启动即 `E_TYPE_MISMATCH`）。
- 裁定：**插件描述符版本与判定证据/decider 版本分离**。`LVMPS_CIC_EVIDENCE_VERSION=2` 仅用于 evidence/decider 版本/诊断；`kplug.decider_cic` 插件描述符 `.version` 保持 1（`LVCIC_PLUGIN_VERSION=1` 或等价常量），与 M1 初始目录/`initial_plan` 期望一致；不改 `initial_plan.c`/M1 初始材料测试。
- 影响：m2-cic 调整 `kplug_decider_cic.c` 与 `cic_plugin_test` 期望；证据/decider 相关测试仍按 2；m2-verifier P01 预期恢复；不改变公共头与 M2 证据版本契约。


## 5 契约澄清 L0-M2-02（仅注释，2026-12-18）

- m2-types 建议：`kernel/type.h` 的 generation 规则中“empty registry”应明确为“无 USER 类型记录（仅内核 base 根）”，与 P04 预期和实现一致（仅 base 无 USER 的已 boot 实例导入按空表还原 generation；有 USER 时无变化不变、有变化 max(cur,snap)+1）。
- 裁定：接受为纯注释澄清，不改变行为/字段/ABI；已由 lead/L0 更新 `include/lvmps/kernel/type.h`；须重跑头自包含检查（check-headers）。

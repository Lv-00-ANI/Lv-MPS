# lv-MPS M4.B 模式服务实现报告（task-44）

| 项 | 内容 |
|---|---|
| 任务 | task-44：M4.B 模式服务/非受限授予/Cell 模式/跨模式检查（含 L0-M4-09） |
| 执行者 | m4-modes |
| 日期 | 2026-12-19 |
| 状态 | 实现与实现侧测试完成；**未提交、未推送**；已停写；待 lead 冻结快照/m4-verifier signoff |
| 依据 | AGENTS.md；D13 v1.11 §6.7/§8.4/§12.1/§12.5/§19.3；P-013 D4；M4 冻结契约；include/lvmps/kernel/{modes,binding,auth}.h、plugin/auth.h；T5 MPS-33/34/39/40/46/51/54；lead 裁定：CellCore 最小扩展、DOMAIN{0} 口径、constraint 豁免、**L0-M4-09（AuthBinding 失效→旧模式授予失效）** |
| 写区 | src/v111/kernel/modes/**、src/v111/internal/modes/**、tests/v111/{unit,negative,adversarial}/*m4_modes*、本报告；经 lead 明确授权另改：src/v111/internal/cell/cell_internal.h、src/v111/kernel/cell/cell_core.c（仅内部扩展）、src/v111/kernel/constraint/constraint_service.c（仅 CHECK hook 豁免）；包装导出由 m4-auth 的 kplug_kernel_auth.c 完成（未由本任务编辑） |
| 不改动 | 公共头、Makefile、scripts、harness、旧树、external/、D13/提案、kplug_kernel_auth.c、kplug_constraint.c；未 git commit/push/reset/checkout |

## 0 结论摘要

1. 完整模式服务：默认受限；显式非受限 ModeGrant（DOMAIN/CELL/KERNEL_COMPONENT，追加式代际 + 内容哈希 + 撤销追加代）；权威校验（KERNEL_PATH+MATERIAL、DOMAIN_OWNER 根 Cell/登记 owner、ASSEMBLY 登记、DOMAIN_AUTH_PLUGIN 的 AuthBinding hash + owner basis + provider CAP_MODE_GRANT + ALLOW/LEGAL）；禁自授；CHECKER/TYPE 插件声明拒绝；受限父不自动/不派生/不继承但允许独立授予；Cell 代际不可变；缺授予恢复失败关闭；跨模式/能力洗白；生命周期通知；统计；fast gate hook；权威登记按实例键控、跨 boot 失效、DESTROYED 清理。
2. **L0-M4-09 已实现**：DOMAIN_AUTH_PLUGIN 授予在 grant_get/grant_check/cell_mode/notify_lifecycle 经 auth host resolve_auth_binding 重验绑定（ACTIVE、hash、provider_id、CAP_MODE_GRANT、owner proof）；失效即追加 REVOKED 新代并失败关闭；重绑/恢复不复活旧授予，须重新 grant_issue；签发时把授予到期收敛为 min(授予期限, 绑定期限) 使 fast hook 在绑定到期点自然失败关闭；另暴露 lvmps_mode_service_revalidate_bindings 供 auth host 在 bind/unbind/provider 失效后立即失效旧授予。m4-verifier P08 E2 独立复验 77/77 通过（lead 2026-12-19 03:1x 通报）。
3. 与 m4-auth 集成：kplug.kernel_auth 在 init 创建 auth 服务、填 lvmps_modes_auth_host 回调并创建 modes，导出 lvmps_mode_ops_v1；fini 先销毁 modes 再销毁 auth。m4-auth 侧绑定生命周期 notifier（bind/unbind/provider 失效→调用 revalidate_bindings）与其 auth 测试配套。
4. CellCore 扩展：仅 mode service 的受治理 cell_add 使用 lvmps_cell_internal_add_ex；公共 lvmps_cell_core_add 仍拒绝 LV_MODE_UNRESTRICTED（M0 不变）；非受限父经 mode service 创建受限默认子 Cell。
5. constraint 豁免：constraint_service.c CHECK hook 对 CellCore actor mode==UNRESTRICTED 返回 LEGAL（仅跳过 allow-set 覆盖；type/owner/auth/disposal/gate 仍强制；restricted 路径不变）。
6. 测试：unit {grant 99、boundary 74、revalidate 41、wrapper 19、revalidate_wrapper 15}、adversarial {concurrent 14、tamper 26}、negative 10 项全部通过（WSL，真实源 ad hoc 构建；最终树 03:20 复跑 wrapper 两测通过）；check-ascii/check-doc 通过。make 全量因共享 build lock 未由本 lane 取得（见 §5.2），以 m0-contract/task-42 与 m4-verifier 冻结快照复跑为准。
7. 未关闭任何 MPS/G 门；M6b 持久化/恢复编排、M8 跨进程/隔离/性能、M6a 处置、M6c 自举不在本任务范围。

## 1 交付物

| 文件 | 说明 |
|---|---|
| src/v111/kernel/modes/modes_service.c | 实例/记录表/权威/重验/grant_issue-get-revoke-check/生命周期/统计/权威登记/create-destroy |
| src/v111/kernel/modes/modes_boundary.c | cell_add/cell_mode/cross_check/fast gate hook（含 lazy 绑定重验） |
| src/v111/kernel/modes/modes_priv.h | 私有结构/共享声明 |
| src/v111/kernel/modes/README.md | 语义、域模型、L0-M4-09、错误映射、hot path、边界 |
| src/v111/internal/modes/modes_internal.h | 宿主 API：host 回调、create/destroy/notify_lifecycle、revalidate_bindings、权威登记 setter |
| src/v111/internal/cell/cell_internal.h、src/v111/kernel/cell/cell_core.c | 经授权最小增量：lvmps_cell_internal_add_ex（公共 add 不变） |
| src/v111/kernel/constraint/constraint_service.c | 经授权最小增量：CHECK hook unrestricted 豁免（其余/ m3-protocol getter 不变） |
| tests/v111/unit/m4_modes_test_util.h | 真实宿主 + fake auth host / wrapper 加载工具 |
| tests/v111/unit/m4_modes_grant_test.c | 权威/默认受限/受限父/自授/插件/登记/撤销/到期/幂等/统计（99） |
| tests/v111/unit/m4_modes_boundary_test.c | cross_check 矩阵/生命周期/gate hook/缺授予恢复/constraint 豁免（74） |
| tests/v111/unit/m4_modes_revalidate_test.c | L0-M4-09：解绑/换版本/损坏/到期/通知/CELL 授予/不复活/重授（41） |
| tests/v111/unit/m4_modes_wrapper_test.c | 真实 kplug_kernel_auth.so + lvmps_mode_ops_v1 集成（19） |
| tests/v111/unit/m4_modes_revalidate_wrapper_test.c | 真实 wrapper+auth host：bind_provider→grant/cell→unbind→失败→rebind 不复活→重授（15） |
| tests/v111/negative/neg_m4_modes_*.c | 10 项（含 neg_m4_modes_binding_removed） |
| tests/v111/adversarial/adv_m4_modes_{concurrent,tamper}.c | 并发签发/撤销/准入（14）；伪造/洗白矩阵（26） |

## 2 关键实现决策

### 2.1 域模型（与 binding_codec 对齐）
- DOMAIN scope 要求 realm!=0；经 lead 裁定与 m4-auth 放宽：DOMAIN{0} 仅允许带 KERNEL_MATERIAL 的记录（kernel root 域）；非 material 域记录 domain!=0。
- 受限根（parent 零、普通 add）owned domain=root.instance；非受限根经 cell_add 以 DOMAIN 授予的 key.domain 创建（kernel root 可为 0），根→domain 映射按实例保存（32 项）；非 root Cell 的 domain=根 owned domain；根创建时校验 key.realm==新根 realm（不符则 FAILED→DESTROYED 并 mode.grant_scope）。
- DOMAIN_OWNER 根路径要求 grantor_cell 为根且 owned domain==授予 domain；domain==0 的 DOMAIN_OWNER 失败关闭（mode.user_authority_required）；kernel root 用 KERNEL_PATH+KERNEL_MATERIAL。
- CELL-scope key 的 domain 可为 0 或该 Cell 的 domain；解析：精确 domain 优先，其次 0，再域级记录；CELL 记录优先于 DOMAIN 记录。

### 2.2 规则落地
- 受限父规则仅在父为 RESTRICTED 且 (a) parent_grant_generation!=0（派生；要求父/授予者 unrestricted 且当前授予代际匹配；root 创建/无父同样拒绝）或 (b) grantor_cell==直接父 Cell 时触发 mode.restricted_parent；独立授予（parent_gen=0、grantor 为根/登记权威且 != 直接父）在受限父下允许。
- 派生 DOMAIN 授予与父共享逻辑键：签发校验父/授予者当前代==parent_gen；cell_add 接受父当前代==派生新代（或 parent_gen）。
- 撤销追加 REVOKED 新代（不重写旧代）；expected_generation 仅当前代 CAS；已撤销幂等 OK。grant_issue 在权威校验后幂等（相同内容+当前代 ACTIVE 返回现有代）；provider 拒绝/缺绑不能借幂等绕过。
- 代际/内容哈希/规范校验复用 m4-auth 的 lvmps_binding_content_hash/validate。

### 2.3 L0-M4-09（lead 裁定，2026-12-19）
- **重验入口**：grant_get / grant_check / cell_mode（lazy）与 notify_lifecycle（每次通知扫描全部当前 DOMAIN_AUTH_PLUGIN 授予）；另暴露 lvmps_mode_service_revalidate_bindings(state, diag) 供 auth host 在 bind_provider/unbind_provider/provider 失效后调用（fast hook 不调用 host；m4-auth notifier 负责立即失效）。
- **重验条件**：resolve_auth_binding(realm, domain) 成功且 ACTIVE；key=DOMAIN realm/domain；auth_kind=USER_PLUGIN；content_hash==authority_binding_hash 且非零；provider_id_hash==grantor_id_hash；含 CAP_MODE_GRANT；authority_proof 非空。任一不满足→把当前代追加为 REVOKED 新代（grants_revoked++，历史保留），返回失败关闭：cell_mode/hook→E_OUT_OF_SCOPE/MODE_VIOLATION/mode.grant_revoked；grant_check→E_OUT_OF_SCOPE/OUT_OF_SCOPE/mode.grant_revoked；grant_get→E_OUT_OF_SCOPE/binding.revoked；重新授予时按新绑定重验。
- **不复活**：REVOKED 代成为当前代；恢复同一绑定后旧授予仍为 REVOKED，须重新 grant_issue（新课按当前绑定 hash 通过权威校验并生成新代）。
- **CELL-scope 插件授予**同样重验并在失效后保持 CELL 优先（须重签 CELL 授予；DOMAIN 重授不自动清除已撤销的 CELL 记录）——测试覆盖并写入 README。
- **到期收敛**：grant_issue 在权威校验后再次 resolve 绑定；若 binding.expires_at_ns!=0 且（授予无期限或晚于绑定）→ 授予 expires_at=绑定 expires、boot_generation=绑定 boot；否则保持授予原值。这样绑定到期点 fast hook 自然失败关闭。
- **provider 失效**：由 auth host 反映为 resolve_auth_binding 非 OK（m4-auth 的 provider-unavailable 路径/notifier）或调用 revalidate_bindings；本模块不直接持有 provider 指针。

## 3 契约澄清/变更登记
- L0-M4-08：DOMAIN{0} 仅 KERNEL_MATERIAL；kernel root 用 DOMAIN{0}；受限根 domain=root.instance；子 Cell 继承根 owned domain（m4-auth 改 codec，m4-modes 配合；lead 已接受）。
- L0-M4-09：AuthBinding 移除/替换/损坏/到期/provider 失效→旧 DOMAIN_AUTH_PLUGIN ModeGrant 失效；重验/失效/不复活/重授；到期收敛（本报告 §2.3；lead 裁定；m4-auth 配合 notifier/测试）。
- 澄清：cross_check 中 tags 已为 restricted→unrestricted 时 mode.cross_denied 优先于 direction 一致性 launder；非 transfer destination 非零→mode.launder；requested_mode=LVMPS_MODE_ANY→E_INTERNAL。

## 4 协作
- m4-auth：modes_internal.h host 回调 + kplug_kernel_auth 集成；binding codec/store；L0-M4-09 的 auth 侧绑定生命周期 notifier（bind/unbind/provider unavailable→revalidate_bindings）与 auth host resolve 语义；实跑 P08 E2 通过。
- 发现并报告 m4-auth 的 RESERVED_MASK 反向检查 bug（binding_codec/auth_model/auth_facts），已修复；M3 同类模式已修复。
- m3-protocol：constraint_service.c per-instance host getter 先落盘；本任务仅追加 CHECK hook unrestricted 豁免并已通知。

## 5 验证证据
环境：WSL Ubuntu 22.04；GCC 11.4.0；仓库 /mnt/c/Users/xingg/Desktop/lv-MPS；共享树 dirty（各 lane 未提交产物）；未提交/未推送；本报告为最终写入。

### 5.1 实现侧 ad hoc 构建（WSL；真实源严格 flags；无锁）
| 测试 | 结果 |
|---|---|
| unit/m4_modes_grant_test | PASS — passed=99 failed=0 |
| unit/m4_modes_boundary_test | PASS — passed=74 failed=0 |
| unit/m4_modes_revalidate_test | PASS — passed=41 failed=0 |
| unit/m4_modes_wrapper_test（真实 kplug_kernel_auth.so；加载 lvmps_mode_ops_v1） | PASS — passed=19 failed=0 |
| unit/m4_modes_revalidate_wrapper_test（真实 wrapper+auth host：bind/unbind/rebind） | PASS — passed=15 failed=0 |
| adversarial/adv_m4_modes_concurrent | PASS — passed=14 failed=0 |
| adversarial/adv_m4_modes_tamper | PASS — passed=26 failed=0 |
| negative/neg_m4_modes_*（self_grant, plugin_declares, restricted_parent, grant_missing, gate_revoked, cross_launder, plugin_no_cap, plugin_owner_basis, cell_escalation_public, binding_removed） | 10/10 OK-NEG（退出码 1 + LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0 + 精确 detail/零副作用断言） |

运行时间：L0-M4-09 前核心测试 03:00；L0-M4-09 后 03:15–03:21 复跑：grant 99、boundary 74、revalidate 41、adv 14+26、10 neg、wrapper 19、revalidate_wrapper 15 全部通过。

### 5.2 独立验证（m4-verifier，lead 通报）
- m4-verifier P08 E2（L0-M4-09 反例，16 case）在冻结前树上复验 77/77 通过：unbind→grant_revoked/binding.generation；rebind 不复活；重授 ACTIVE（lead 2026-12-19 03:1x 通报）。此前 03:06 构建的 4 项失败（grant_check/cell_mode/rebind/旧 cell）已由本实现修复。
- 其余 P08–P11 探针以 m4-verifier 冻结快照 signoff 为准。

### 5.3 make 入口与锁情况
- 2026-12-19 02:25–02:55 多次 make BUILD=/var/tmp/lv-mps-m4 v111-build v111-plugins 因共享 build lock 被其他 lane（_legacy_test、_v111_test、_v111_cic 等，单次 >10 分钟）占用而 180s 超时；随后 LOCK_SECS=900 排队，数分钟仍 [lock] waiting 未开始编译；按 lead 收尾裁定取消（job_kill）。**本报告不声称本 lane 的 make v111-test 通过**。
- 无锁检查：bash scripts/check-ascii.sh → OK ascii: 123 files（RC=0）；bash scripts/check-doc.sh → OK docs: current v1.11 layout consistent（RC=0）；modes/CellCore/constraint/binding_codec strict -fsyntax-only 通过。
- m0-contract/task-42 全量（03:01）：v111-test 273/273、harness 31/31、build/plugins/check/lock/legacy/ascii/doc 全绿（但该快照早于 L0-M4-09；lead 冻结快照将复跑含新增测试的全量）。冻结快照的 v111-test 应覆盖：m4_modes_{grant,boundary,revalidate,wrapper,revalidate_wrapper}_test、10 项 neg_m4_modes_*、adv_m4_modes_{concurrent,tamper}。

### 5.4 源码 SHA-256（最终落盘；未再修改，文档除外）
| 文件 | SHA-256 |
|---|---|
| src/v111/kernel/modes/modes_service.c | de65c9aeac517dfccf5975392ab1134a8cb8526aa7c7beb27f79b9815a815525 |
| src/v111/kernel/modes/modes_boundary.c | 53fd986b1ebecf096a85890d4852b3d2d1c3b960521a84e937a7088cf754e11b |
| src/v111/kernel/modes/modes_priv.h | ac095a42fd5f6ad6348c2329d5c66c24f9af9701ffd4cf2e382e3e33ceb63724 |
| src/v111/internal/modes/modes_internal.h | 7bed1cb14b8ffa2ab9cc69912503224242621714009b57b47c49da4ae1d75286 |
| src/v111/internal/cell/cell_internal.h | 6f775fb70cfeb6b4139e2202b968151b38716876088d376007d50e07dac481b8 |
| src/v111/kernel/cell/cell_core.c | 42ca4c32941f32a6bed4d74ccce9b9f3a09f049c47dbb8bb0894255529b935df |
| src/v111/kernel/constraint/constraint_service.c | 21074cb2ba9251def294a5df185daca59207c3db698a6b3537645d498c63866c |
| (参考) binding_codec.c | e7c9f66b36030a37bc1ab26adb693dc1cbaf708c27b8bf9e122dfb9cbd76a8ac |
| (参考) kplug_kernel_auth.c | f4ee411598eca47c2926b3e2ffc276c4c8cd9d17b29cdb785eeceffb5f69e227 |
库产物 SHA：本 lane 未构建库归档（make 被锁取消）；以冻结快照/ m0-contract 构建的 liblvmps_v111.a SHA 为准。

## 6 未覆盖/限制与风险
- 持久化/恢复：ModeGrant 仅内存表；M6b 负责 store/recovery、恢复同模式（重放/重建 grant 与生命周期状态）；恢复编排创建 unrestricted Cell 而 grant 缺失/损坏/过期/撤销时，本模块在 cell_mode/hook 失败关闭（已测模拟恢复路径）。
- fast hook 与绑定失效：fast hook 不调用 auth host；依赖 (a) m4-auth 在 bind/unbind/provider 失效后调用 revalidate_bindings 立即失效，或 (b) 首个 grant_get/grant_check/cell_mode/notify_lifecycle 惰性失效。若 provider 静默失败而 auth host 既不反映于 resolve 也不通知，hook 的失败窗口持续到下一次控制路径/通知。
- 绑定到期：仅签发时收敛授予期限；若绑定被替换为更晚到期的绑定，旧授予已因 hash 变化失效；若绑定被替换为更早到期的绑定，旧授予已失效。不依赖定时器。
- CELL-scope 插件授予失效后保持 CELL 优先（需重签 CELL 授予）；已在 README/测试中明确。
- gate 拒绝不透传 hook diag.detail：detail 在 grant_check/cell_mode/grant_issue 精确断言；gate 按 status/reason。
- 权威登记为 M4 内 per-instance 内存表（无持久域权威表）；M3/M6b 统一域/装配表可对接。
- 非本任务：M6a 处置、M6b 存储、M6c 自举/内核更新、M7 慢路径授权插件、M8 跨进程/隔离/性能；TRIAL_ONLY 不在 M4。

## 7 给 lead 的复核要点
1. L0-M4-09：重验入口（grant_get/grant_check/cell_mode/notify_lifecycle + revalidate_bindings helper）、REVOKED 新代失效、不复活、重授、到期收敛；m4-auth notifier 接线与 P08 E2 77/77。
2. CellCore 最小扩展与 constraint 豁免：公共 add 语义不变；restricted 缺 view 仍 E_UNJUDGED；m3-protocol getter 未受影响。
3. DOMAIN 模型与 L0-M4-08：kernel root DOMAIN{0}；受限根 root.instance；DOMAIN_OWNER 根/登记路径；DOMAIN_AUTH_PLUGIN 以 resolve_auth_binding 的 content_hash 为 owner basis。
4. 冻结快照全量复跑包含新增 L0-M4-09 测试；库 SHA 以冻结构建为准。

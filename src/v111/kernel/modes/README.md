# src/v111/kernel/modes/ — 约束覆盖模式服务（M4，task-44）

- **状态**：M4.B 已实现；由 kplug.kernel_auth（m4-auth）包装导出 lvmps_mode_ops_v1 并接入 M1 初材。实现侧测试见 tests/v111/{unit,negative,adversarial}/*m4_modes*；证据见 audit/implementation/v111-m4-modes-report.md。
- **公共契约**：include/lvmps/kernel/modes.h（M4 冻结；LVMPS_MODE_API_VERSION=1、lvmps_mode_ops_v1）；结构记录/规范编码：include/lvmps/kernel/binding.h（LV_BINDING_KIND_MODE_GRANT，由 m4-auth 的 binding_codec.c 实现编解码/校验/哈希）；模式授予决策 facts：include/lvmps/plugin/auth.h（LV_AUTH_FACTS_CODEC_MODE_GRANT_V1）。
- **实现文件**：
  - modes_service.c：实例状态、ModeGrant 追加式记录表（代际/内容哈希/撤销追加）、权威校验、grant_issue/get/revoke/check、notify_lifecycle、stats、权威登记表、create/destroy。
  - modes_boundary.c：cell_add（经 CellCore 内部扩展创建非受限 Cell）、cell_mode、cross_check、fast gate hook kplug.kernel_auth.mode。
  - modes_priv.h：内部结构/共享声明；internal/modes/modes_internal.h：宿主创建/销毁/生命周期/权威登记 API 与 auth host 回调。
- **CellCore 扩展**：internal/cell/cell_internal.h + kernel/cell/cell_core.c 新增 lvmps_cell_internal_add_ex(core, spec, mode, out_id)（lead 裁定授权的最小增量）。公共 lvmps_cell_core_add 语义不变（仍拒绝 LV_MODE_UNRESTRICTED）；受限子 Cell 仍可经公开路径创建；非受限父 Cell 经模式服务创建受限子 Cell（默认受限）。只有通过 mode_ops.cell_add 校验显式 ModeGrant 后才调用内部扩展。
- **constraint 豁免**：kernel/constraint/constraint_service.c 的 fast CHECK hook 在 active 检查后读取 CellCore actor mode；LV_MODE_UNRESTRICTED 直接返回 LEGAL（仅跳过 allow-set 覆盖要求；类型/所有权/授权/处置/门/模式标签仍强制；受限路径不变）。lead 裁定授权的最小改动；其余逻辑与 m3-protocol 的 per-instance getter 未改。

## 1 语义要点

- **默认受限**：新 Cell/任务/绑定默认受限；缺失 ModeGrant 从不升级。受限 Cell 无 grant → cell_mode 返回 ABSENT/RESTRICTED；受限 actor+受限 target 在 gate mode hook 直接 LEGAL（无 grant 查表）。
- **非受限仅显式**：ModeGrant 只记录 LV_MODE_UNRESTRICTED；为受限模式发授予 → mode.restricted_not_granted。非受限只移除逐操作编译允许集合覆盖；不绕过类型/所有权/授权/处置/门/效果记录；非受限≠可信/隔离。
- **域模型**：Cell 的 domain = 其根 Cell 的 owned domain。受限根（parent 零，普通 add）owned domain = root.instance；经 cell_add 创建的非受限根使用其 DOMAIN-scope 授予的 key.domain（KERNEL_PATH+KERNEL_MATERIAL 允许 DOMAIN{0} 作为 kernel root 域；其他记录要求 domain != 0）。非 root Cell 的 domain = 根的 owned domain。DOMAIN-scope grant 的 key.domain 必须等于子 Cell 的 domain；CELL-scope key 的 domain 可为 0 或该 Cell 的 domain（匹配时精确 domain 优先，其次 0）。
- **Cell 代际不可变**：模式只在 cell_add 时赋值；无原地改模式 API。cell_mode / 检查以当前代记录为准：CELL-scope 记录优先于 DOMAIN-scope；不存在的当前代/被新代取代的旧代不作为有效授予；撤销/到期/损坏/缺失均失败关闭，不静默降级。
- **权威**：
  - KERNEL_PATH：FLAG_KERNEL_MATERIAL + authority KERNEL_PATH；仅内核路径；内核 scope 缺 kernel path → mode.kernel_path_required；用户域缺 material 的 kernel path → mode.user_authority_required。
  - DOMAIN_OWNER：同 realm 根 Cell（grantor_cell 为根，其 owned domain == 授予 domain；grantor_id_hash 非零）或按实例登记的 owner（register_authority(kind=DOMAIN_OWNER, boot_generation, realm, domain, authority_id_hash, authority_cell)）；domain==0 的 DOMAIN_OWNER → mode.user_authority_required（除非登记 owner 对应）。
  - ASSEMBLY：必须按实例登记 (kind=ASSEMBLY, boot_generation, realm, domain, authority_id_hash[, authority_cell]) 且 grantor_id_hash 匹配；未登记/已注销 → mode.user_authority_required。登记跨 boot_generation 无效（E_CONSTRAINT_CHANGED/binding.generation）。
  - DOMAIN_AUTH_PLUGIN：解析 (realm, subject_domain) 的 DOMAIN AuthBinding（auth host resolve_auth_binding）；要求 USER_PLUGIN + LV_AUTH_M4_CAP_MODE_GRANT + binding.provider_id_hash == grantor_id_hash + authority_binding_hash == binding.content_hash + 非空 authority_proof + provider decide_m4 返回 ALLOW/LEGAL（policy_version 匹配，模式 facts 的 policy_version=0）。provider 缺失/无 cap/kernel-default 绑定/拒绝/错误/策略不符 → mode.plugin_unsupported；hash 不符/缺 owner basis → mode.owner_basis。
  - CHECKER_PLUGIN/TYPE_PLUGIN → mode.plugin_declares；NONE/未知 → mode.args。
- **自授禁止**：grantor_cell == subject cell（CELL scope）或 grantor_id_hash == component_id_hash（KERNEL_COMPONENT）或声明/派生关系含 SELF → mode.self_grant；DOMAIN_AUTH_PLUGIN 还拒绝 INSTALLED_BY_GRANTOR/BOUND_BY_GRANTOR（声明位 + auth host subject_relation 回调派生位）。
- **受限父不自动/不派生/不继承**：每个新 Cell 需自己的显式授予。当直接父为 RESTRICTED 时：(i) parent_grant_generation != 0 的派生授予（要求父/授予者 unrestricted 且其当前授予代际匹配）；(ii) grantor_cell == 直接父 Cell（父作为授权者）→ mode.restricted_parent。独立授予（parent_grant_generation==0 且 grantor_cell 为根/祖先 != 直接父，合法权威）在受限父下仍可创建非受限子 Cell；父保持 RESTRICTED、不继承模式。派生 DOMAIN-scope 授予与父共享逻辑键：创建时接受父当前代 == 本派生记录代（或 parent_grant_generation）。
- **撤销/到期**：撤销追加新的 REVOKED 代（旧代保留审计；不重写旧记录）；expected_generation（0=当前）CAS 不符 → E_CONSTRAINT_CHANGED/binding.generation；仅 grantor/issuer 或更高权威（kernel path / domain owner / assembly）可撤销；撤销幂等。到期边界 now >= expires_at_ns；带期限授予跨 boot_generation 视为过期；expires_at_ns==0 不过期、跨启动存活。grant_issue 幂等：相同内容且当前代 ACTIVE（且重新通过权威校验）返回现有代；内容不同则新代 = 旧代+1；撤销/过期后再次签发为新一代。
- **生命周期**（notify_lifecycle，映射见 binding.h）：STOP_REQUESTED/ADMISSION_CLOSED/END_TERMINAL → 检查失败关闭 E_DRAINING；FAILED/DESTROYED → E_DESTROYED；REAUTH_REQUIRED/NEW_GENERATION/NEW_IMAGE（含 OWNER_TRANSFERRED 带新代/新映像）→ 旧 Cell 失败关闭（E_OUT_OF_SCOPE/MODE_VIOLATION/mode.grant_revoked；域记录保留但新 Cell 需显式 cell_add）；OWNER_TRANSFERRED + SAME_GENERATION 不改模式；DESTROYED 清理以该 Cell 为 authority_cell 的登记；未知 Cell → E_STALE_HANDLE/HANDLE_STALE/mode.cell_unknown；事件幂等。撤销/停止不重写 CellCore mode tag。
- **跨模式**：cross_check 以 CellCore/handle 表标签为权威；requested_mode != target_mode → mode.launder；标签与权威不符 → mode.tag_mismatch；受限 actor → 非受限 target（tags）→ mode.cross_denied（优先于 direction 一致性）；CAPABILITY_TRANSFER 非受限 target → 受限 destination → mode.capability_launder；非 transfer 且 destination 非零或 direction 与标签不符 → mode.launder；LVMPS_MODE_ANY 作为 requested_mode → E_INTERNAL；同模式与非受限→受限边界通过（类型/所有权/授权/门仍决定执行）。
- **L0-M4-09（AuthBinding 失效 → 旧 DOMAIN_AUTH_PLUGIN 授予失效）**：`grant_get`/`grant_check`/`cell_mode` 与 `notify_lifecycle` 均通过 auth host `resolve_auth_binding` 重验绑定：必须仍为 ACTIVE 的 DOMAIN/USER_PLUGIN 绑定、`content_hash == authority_binding_hash`、`provider_id_hash == grantor_id_hash`、含 `CAP_MODE_GRANT`、owner proof 非空；否则把当前授予追加为 `REVOKED` 新代（历史保留，`grants_revoked` 递增）并失败关闭（`mode.grant_revoked` / `grant_get` 的 `binding.revoked`）。恢复绑定不复活（REVOKED 代仍为当前代），须重新 `grant_issue`；重新签发须按新绑定 hash 通过权威校验。`CELL`-scope 插件授予失效后仍优先于 DOMAIN 记录（须重签该 CELL 授予，或按新代重新授权）。另暴露 `lvmps_mode_service_revalidate_bindings(state, diag)` 供 auth host 在 `bind_provider`/`unbind_provider`/provider 失效后立即失效旧授予（fast hook 不调用 host，依赖此立即失效或首个控制路径/通知的惰性失效）。
- **绑定到期收敛**：签发 DOMAIN_AUTH_PLUGIN 授予时把 ModeGrant 的 `expires_at_ns` 收敛为 min(授予期限, AuthBinding 期限)（绑定无期限则保持授予原值；绑定有期限时沿用绑定 boot_generation 作为时间基），使 fast hook 在绑定到期点自然失败关闭。

## 2 gate fast hook

- 注册于 kplug.kernel_auth init（id='kplug.kernel_auth.mode'、kind=AUTH、path_class=FAST、version=1），在 auth hook 之后；gate 依序评估所有 hook。
- 热路径：读取 actor 的 CellCore mode 与生命周期（seqlock，固定表扫描）；受限 actor/target 直接 LEGAL（不查 grant、不取锁）；非受限 actor 在固定 grant 表上按 seqlock 有界扫描当前代（CELL 优先、其次 DOMAIN），校验未撤销/未过期（同 boot 代）/mode=UNRESTRICTED，失败关闭。无堆分配、无阻塞、无系统调用（仅 lvmps_clock_mono 读时钟）；不调用 auth host 或用户插件。
- 失败映射：缺授予 → E_NOT_READY/AUTH_MISSING；过期 → E_LEASE_EXPIRED/LEASE_EXPIRED；撤销 → E_OUT_OF_SCOPE/MODE_VIOLATION；损坏/撕裂 → E_TYPE_MISMATCH/TYPE_MISMATCH；服务已销毁的陈旧 hook → 全部失败关闭（E_NOT_READY）。gate 拒绝计入故障事实、零 target 回调（gate 保证）；gate 不透传 hook diag.detail，detail 在 grant_check/cell_mode/grant_issue 的 diag 上断言。
- 服务销毁后保留 hook token（gate 无 remove-hook API），token 指向 NULL，陈旧 hook 失败关闭而非 UAF。

## 3 边界与未覆盖

- 持久化/恢复编排、存储降级、崩溃切面属 M6b（本模块仅内存表 + 权威登记；登记跨 boot 失效；恢复同模式需重放/重建记录由 M6b 负责）。
- 用户授权插件宿主/绑定/retire guard、AuthBinding 记录与 codec 属 m4-auth；本模块通过 auth host 回调调用，不直接持有 provider 指针。L0-M4-09 后 AuthBinding 移除/替换/损坏/到期/不可用会使旧 DOMAIN_AUTH_PLUGIN 授予失效（重验路径见上）；provider 失效须由 auth host 反映为 `resolve_auth_binding` 非 OK 或调用 `lvmps_mode_service_revalidate_bindings`（fast hook 不调用 host）。
- 真实跨进程/隔离/OS 权限/性能测量属 M8；TRIAL_ONLY 等试运行语义不在 M4（不宣称强制）。
- m3-protocol 的 per-instance host registry 仅被 constraint 豁免间接使用；模式服务实例以 create/destroy 生命周期隔离，权威登记按实例键控，无进程全局默认。

# O6 恢复编排：先决条件、历史、快照、绑定、实例与缓存路径（M6b-P06）

| 项 | 内容 |
|---|---|
| 条款 | D13 §10.4/§10.6（元进程重建/存活实例）、§12.1、§12.3（恢复判定/正常迁移 vs 崩溃重建）、§12.5；P-013 D6/D7；T5 MPS-12/14/54；kernel/recovery.h、kernel/binding.h、type.h、kernel/type.h、kernel/artifact.h、kernel/git.h |
| 观察面 | `lv_recovery_ops`（open/run/backfill/transfer/list_pending/list_reconcile）、`lv_recovery_report` 全部字段/计数/flags、返回 status/reason/detail、真实 store 结构仓库/git 锚点、type_system import/export、artifact 区、实例登记对象、持久待定账本（重开恢复句柄后 list_pending） |
| 独立生成 | 真实 store + 真实 type_system 导出快照 + 独立构造绑定/登记/制品；外部损坏/缺失注入；2x2 枚举；报告计数不变量 |

## 独立预期

### P0 先决条件（零状态变化）
- 旧写者未隔离：`new_control_generation <= old_control_generation`，或 isolation_ref 为空且 isolation_evidence.len==0 → 拒绝 `LV_E_NOT_READY/NOT_READY/recovery.writers_not_isolated`；无结构提交/无待定写入/无报告完成；报告（若填）不得 COMPLETE。
- 参数：domain 零、execution_generation 零、mode 非法、struct_size/flags 非法 → E_INTERNAL/recovery.args；store/type_system 配置缺失/无效 → 失败。
- 先决条件通过（new>old 且隔离证据非空）后才进入后续步骤。

### P1 结构历史与段链
- anchor.structure_commit 必须存在且为提交；previous_commit（若非空）必须为其祖先（操作前历史是操作后历史前缀）；否则 `LV_E_TYPE_MISMATCH/VERSION_MISMATCH/recovery.history`（或头表映射）。
- anchor 缺失/锚点 commit 未知 → 拒绝（recovery.history / store.* 或 git.unknown_commit），不静默用 head。
- 传入 segment_anchors 时经 git.verify_segment_chain 核验（O4 负例：缺 trailer/父不符/tip 不符 → 拒绝，映射 recovery.history 或头表对应）；缺锚点/跳段绝不忽略。
- 恢复不写结构提交：run 前后外部 `git rev-parse <结构 ref>`/提交数不变（账本仅写日志，不产生结构 commit）。

### P2 类型快照：显式锚点导入 + 重导出字节比对（首差异）
- 正例：用 type_system.export_snapshot 导出规范字节 A（含 base 类型，必要时注册一个用户类型/检查器使快照非平凡；按 M2 既有公共 ABI）；store.put_type_snapshot(A) → 得到 commit 锚点与 generation、snapshot_hash；recovery anchor 显式给 generation/snapshot_hash/structure_commit；run → type_system import（VERIFY_ONLY 后原子应用）→ re-export 字节 A'；A' == A 逐字节 → 无 recovery.snapshot_mismatch；报告 snapshot_generation/snapshot_hash 与锚点一致；snapshot 字节与 store 中权威字节一致。
- 缺权威输入：不 put 快照，或锚点指向不存在 generation/hash → 拒绝/阻断（`recovery.authority_missing` 或 store.snapshot_missing），**不得**从缓存/日志重建冒充；受影响实例 blocked；报告/错误不得 COMPLETE。
- 首差异（隔离）：先导出并存储 A（generation g）；随后在 type_system 注册/追加一个新类型 T2（使当前 registry 比 A 多）；run 导入 A 后 re-export 得到 A'（包含 T2）≠ A → 返回非 LV_OK，report.state 反映 ISOLATED（或头表允许的状态，不能 COMPLETE），report.first_diff_kind=LV_RECOVERY_DIFF_SNAPSHOT，report.first_diff_offset == 探针独立计算的首个不同字节偏移（A 与 A' 的最长公共前缀长度）；受影响工作 blocked/isolated；**不得**静默选择 A 或 A'、不得用 A 覆盖较新状态或反之（可从 type_system 查询/后续快照观察未静默丢失 T2）。
- 快照损坏/容器校验失败（store 层）→ 拒绝，不导入半成品。

### P3 关键绑定（同锚点读取 + 按类失败语义 + 同绑定恢复）
绑定记录经 store.put_binding 写入（合法规范字节，键按 m6b-recovery 报告的域/范围约定；O9 独立编码）；每次 put 产生 structure commit；anchor.structure_commit 取所需快照。恢复必须按**同一锚点**读取（非新 head）：可在 put 后追加一个新代/不同绑定，使 head 与锚点不同，恢复仍须按锚点恢复旧/缺失状态，不得读新 head（外部观察：报告 binding_*_state 与头锚点一致；新 head 记录在 run 后仍在且未被回滚/改写）。
- AUTH_BINDING：
  - 缺失（无记录）→ 失败关闭：报告 auth_missing/不可用、state=BLOCKED 或拒绝（`recovery.auth_binding`，status 为 AUTH_MISSING 或头表 E_NOT_READY/E_OUT_OF_SCOPE，以头注释“LV_E_NOT_READY/AUTH_MISSING (recovery.auth_binding; binding.absent)”为准；不 COMPLETE）；**绝不**当作“未指定/默认授权”而放行。
  - 显式内核默认：合法 AUTH explicit default 记录（ACTIVE，flags=0、无过期）→ 恢复成功时 state=ACTIVE、报告 flags 含 AUTH_EXPLICIT_DEFAULT、auth_explicit_default=1、auth_user_plugin=0；binding_auth_state=ACTIVE；恢复同记录内容哈希/代。
  - 用户插件绑定（USER_PLUGIN）：合法记录 → state=ACTIVE；报告 auth_user_plugin=1、auth_explicit_default=0（与显式默认可区分）；不验 provider 是否真实可用属 M4（此切片只验证恢复记录与状态）。
  - 损坏（外部翻转存储记录字节或 envelope，若可见）→ state=CORRUPT、失败关闭（E_TYPE_MISMATCH/binding.corrupt 或 recovery.auth_binding；不 COMPLETE、不回退默认、不选旧代）；具体 token 记录实现选择并核对头表。
  - 过期/撤销：expires_at_ns≤now 或 flags REVOKED → 不视为可用（失败关闭；state=EXPIRED/REVOKED，错误/报告对应）。
- DISPOSAL_BINDING：缺失或损坏/不可用 → **不是错误本身**：使用内核默认处置并在报告记录默认（flags 含 DEFAULT_DISPOSITION；binding_disposal_state=ABSENT/CORRUPT；detail 可含 recovery.disposal_default）；不得报“无故障/已完成恢复”以外的伪造（报告仍可为 COMPLETE 仅当无其它未结项，且必须显式含默认处置记录）；有合法显式内核默认记录 → state=ACTIVE、flags 含 DEFAULT_DISPOSITION。
- MODE_GRANT：缺失 → 仅受限默认，不升级；报告 flags 含 MODE_RESTRICTED、binding_mode_state=ABSENT；若存在合法非受限 grant（authority 合法、ACTIVE、非自授）→ state=ACTIVE、mode_grants_restored≥1、不得把受限升级为其它（记录内容/代一致）；损坏/异域/非法 → 失败关闭（recovery.mode_invalid / MODE_VIOLATION；不自动升级、不选旧代）。
- TYPE_BINDING：缺失/与快照类型不符/foreign pin → 阻断受影响实例/操作（`recovery.type_binding`，E_NOT_READY/MISSING_COVERAGE 或对应；不 COMPLETE）；合法匹配 pin（type_id/type_version/content_hash/checker pins 与快照中该类型一致）→ type_bindings_verified≥1、binding_type_state=ACTIVE。
- “同绑定恢复”：run 后再次 get_binding 同锚点/head 记录内容哈希与代未变（恢复不改写绑定、不自动升级、不新增代）；不签发/复活短期任务授权（flags 恒含 NO_TASK_AUTH_GRANTED）。

### P4 实例 ALIVE / LOST / UNVERIFIABLE 与登记/映像/制品
- 实例登记对象：恢复按锚点读取结构对象（命名按 D-3 约定：namespace/name 与 implementation 报告；外部可通过 store.read_object(revision=anchor) 核对）；registration_name/digest 必须匹配提供的 registration_digest，缺失 → `recovery.registration_missing`（或 store.object_missing 映射）；摘要不符 → `E_TYPE_MISMATCH/TYPE_MISMATCH/recovery.registration_mismatch`；受影响实例 blocked，不重建/不重发。
- ALIVE：image_commit 必须等于固定映像 commit（image_commit 与实例/登记信息核对；不符 → 阻断/失败）；alive_instances 计数；不得重启/不得重发独占权：报告 flags 含 NO_TASK_AUTH_GRANTED、alive 实例不进入 rebuilt；不修改其 Cell/授权（本切片不驱动 Cell 执行，通过报告与无授权签发/无新提交观察）。
- LOST：若提供 artifacts ops（并已建发布区制品）→ 校验该实例固定映像的制品（verify_image_artifacts）；成功 → rebuilt_instances 计数；缺 artifact 服务 → `recovery.artifact_unavailable`（E_NOT_READY）阻断；映像制品缺失/摘要不符 → `recovery.artifact_mismatch`（E_TYPE_MISMATCH）阻断；不得在制品缺失时宣称已重建；LOST 需新授权（不签发；报告 NO_TASK_AUTH_GRANTED；仅记录下一步/rebuilt 材料）。
- UNVERIFIABLE：unverifiable_instances 计数；不发放独占权（无授权签发）；不得当作 ALIVE 或 LOST 重建成功；blocked_instances 计数/报告状态不 COMPLETE（若存在不可确认项，不得 COMPLETE，除非有明确证据解决）。
- 登记计数不变量：alive_instances+rebuilt_instances+unverifiable_instances+blocked_instances 与输入分类/阻断关系一致（按头/实现报告核对；blocked 单独统计）。

### P5 长期材料/缓存：正常迁移 vs 崩溃重建
- 正常迁移（mode=NORMAL_MIGRATION）：必须为每个长期材料（lv_recovery_material）提供有效缓存条目（store.cache_put 写入，key=material.key，payload=rebuilt_bytes）→ 恢复要求缓存存在且字节等于 rebuilt_bytes；cache_checked≥1、cache_matched、materials_checked≥1；成功且无其它未结项 → COMPLETE。缓存缺失 → `recovery.cache_required`（E_NOT_READY/MISSING_COVERAGE）→ 撤回/非 COMPLETE（不得现场重算冒充）；缓存存在但字节不同 → 隔离/首差异（见下）。
- 崩溃重建（mode=CRASH_REBUILD）：缓存**不**作权威：即使无缓存条目，仍从权威快照+登记重建（使用材料 rebuilt_bytes），报告 cache_missing 记录（“未比较”，不得写 cache_checked>0 声称已比较）；cache 存在且一致 → cache_checked/matched 记录；cache 存在但不一致 → 报告隔离 `recovery.cache_mismatch` 或 material_mismatch、state=ISOLATED、first_diff_kind 为 MATERIAL/CACHE、first_diff_offset==独立首差异偏移；不静默择一；不得用缓存内容覆盖权威重建字节。
- 首差异独立复算：rebuilt_bytes 与缓存 payload 独立比较；首差异偏移、报告值、错误 detail 名一致。材料为空/长度为 0 等边界按头；材料键/表示版本合法。
- 短期授权不复活：报告 NO_TASK_AUTH_GRANTED 恒置；日志/缓存中若放入“旧任务授权”记录，恢复不得签发/复活（无新授权 API；仅观察无授权；O7 待定/责任另验）。
- 缺权威输入（快照/登记缺失）时，即使缓存齐全也不得 COMPLETE/重建（P2/P4）。

## 报告计数不变量
- 仅 report.state==COMPLETE 且 run 返回 LV_OK；反之若 pending/residual/skipped/reconcile_open/blocked_instances/mismatch/refused 任一非零或存在未解决项 → 不得 COMPLETE/LV_OK。
- flags：NO_TASK_AUTH_GRANTED 恒置；DEFAULT_DISPOSITION 当处置默认/缺失；MODE_RESTRICTED 当模式仅受限；AUTH_EXPLICIT_DEFAULT/AUTH_USER_PLUGIN 与实际恢复记录一致；SKIPPED_NOT_DONE 当 skipped>0。
- skipped ≤ pending；confirmed+pending+residual 等与账本条目一致（按实现文档口径）；first_diff_offset 仅在存在差异时非零/有意义。

## 可验证性限制（2026-12-19，lead 接受）
- 快照重导出首差异正例（`recovery.snapshot_mismatch`/DIFF_SNAPSHOT/first_diff）需要第二个合法 registry 状态（注册用户类型/CIC 模型，依赖内部 CIC 前端）；公共 ABI 无法构造 → 记 blocked/未覆盖，不伪装通过。已覆盖：M2 快照独立字节/哈希（P03）、锚点缺失阻断（P06 snapshot.anchor_missing_blocks）、M2 导入-重导出一致性以 M2 证据为准。
- 用户类型 retirement 后不复活正例同样需用户类型 → 未覆盖；已覆盖 base 类型 retirement 记录发布/读回/fail-closed 与 M3 retire 语义。

## 判定
- 任何缺失被当默认/放行、未隔离仍运行、首差异未报或静默择一、正常迁移缺缓存仍成功、崩溃重建用缓存当权威、LOST 制品缺失仍重建、ALIVE 被重启/重发、UNVERIFIABLE 被重建、未结清仍 COMPLETE → 失败。
- 绑定键/登记命名/retirement 记录等实现 codec 细节以 m6b-recovery 报告为准；若公开 ABI 无法构造某场景，记 blocked/未覆盖并报 lead，不伪造通过。
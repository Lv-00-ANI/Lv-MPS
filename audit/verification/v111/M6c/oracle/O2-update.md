# O2 内核更新 / 自举 oracle（A0–A3、commit、rollback、release）

依据：D13 §5.3/§10.6/§12.5/§18.2；P-013 D4/D5/D6；T5 MPS-19/31/49；冻结 `update.h`（错误映射 L155–L235、状态机 L143–L154、结构/ops 定义）。

## 1 捕获与禁止自证（D-6）

- open 时从 `lv_update_config` 深拷贝 old/current `active_rules`、`active_a2`、`active_kernel_auth`、`operator_anchor`；调用方随后修改原对象不得影响服务（探针在 open 后污染原结构再 stage 验证仍用捕获值——仅在公开 API 允许时做，以不改变调用方义务为限）。
- stage 时 `candidate.new_rules.rule_generation <= 当前规则代` → `LV_E_OUT_OF_SCOPE/OWNER_MISMATCH` + detail `update.self_approval`，不创建 attempt。
- 每个 check 结果：`validated_rule_generation` = 旧规则代；`validated_kernel_auth_ref` = 旧 kernel-auth 引用；`candidate_rules_active` = 0；`old_generation_retained` 在 commit 前为 1（旧代仍为活动）。attempt 在 COMMITTED 前 `candidate_rules_active=0`。
- A2 请求的 contract 必须与 stage 捕获的旧契约一致（rule_generation、contract_hash、逐项内容）；候选自带/调用方自造契约 → `LV_E_OUT_OF_SCOPE/OWNER_MISMATCH` + `update.self_approval`，A2 不通过。

## 2 检查顺序与 A0–A3

状态：IDLE→STAGED→CHECKING→CHECKED→COMMITTING→COMMITTED；失败→REJECTED；commit 前撤回→ABORTED；commit 失败→FAILED；被 reverse commit 替换→ROLLED_BACK。
- 乱序（如未 A0 先 A1/A2/A3）→ `LV_E_NOT_READY` + `update.check_order`，attempt 不推进。
- **A0**：image 形状/ABI/codec/schema/dev-release、artifact 形状与（带 VERIFY_ARTIFACTS 时）真实摘要校验、mechanism 掩码覆盖、部署经 `lvmps_deployment_check` 为 ADMIT 且 `lower_layer_signature_verified==0`；否则拒绝（`update.deployment_refused` 或 `update.a0`）。
- **A1**：budget_steps/bytes/depth 非零且不超服务上限；耗尽/超界→`LV_E_NOT_READY/BUDGET_EXHAUSTED` + `update.a1_budget`，A1 不得记通过；staging 必须等于 staged 路径；只运行有界旧规则自检（真实候选执行缺口见 U-A1）。
- **A2**：逐项 old-rule 契约；required 项缺失→`update.a2_missing`；不符/不可判定→`update.a2_item`；可选缺失不拒；PASS 项数/输出 cap 语义按头（容量不足填 cap 并返回 LV_E_ARENA_FULL + 总数）。product 的 artifact_set_digest 必须等于独立复算的候选 image 摘要集合。
- **A3**：basis==旧规则声明；`old_product_verified=1`；正常升级 old_generation/old_image_commit/old_artifact_set_digest 必须等于对应 RETAINED 旧代（初始引导 old_generation=0 且 INITIAL_BOOTSTRAP，比对 active_rules.image_commit）。逐声明面 (kind,name) 匹配候选观察；未声明观察忽略。
  - 所有声明内容面候选摘要==旧摘要 且无版本元数据差异 → IDENTICAL → 拒绝 `LV_E_OUT_OF_SCOPE/OUT_OF_SCOPE` + `update.a3_copy`；
  - 仅版本元数据面差异 → VERSION_ONLY → 拒绝 `update.a3_version_only`；
  - 内容面缺失/不可核验摘要 → UNDECIDABLE → 拒绝 `update.a3_undecidable`；
  - 至少一个声明内容面差异且无问题 → SUBSTANTIVE → 通过。
  - 单点变异对照：同旧代/basis，仅把一个声明内容面的候选摘要由相等改为不同（或反之），分类须从 IDENTICAL 翻为 SUBSTANTIVE；仅改未声明观察面不得翻转。
  - 请求/产物/basis 引用不一致 → `update.a3_mismatch`。
- **兼容（MPS-31）**：按 required mechanisms ⊆ bottom supported、ABI 兼容、image_format/codec/type_schema 实际相等、required capabilities ⊆ supported、mode requirements 与当前一致/兼容、compat_manifest_ref 非空；版本字符串仅信息位（version_only_used=0）。兼容→COMPATIBLE；硬失败无迁移计划→INCOMPATIBLE 且非 LV_OK（detail 对应 first failure）；有显式 migration_plan_ref→MIGRATION_REQUIRED（LV_OK 决策、不自动执行）；无法判定→UNDECIDABLE 且拒绝。版本号远/近不改变结论。

## 3 commit / abort / rollback / release

- commit 前置：attempt CHECKED、A0–A3 全部通过、compat=COMPATIBLE、a3_class=SUBSTANTIVE、candidate_rules_active=0、decision_evidence 非空、required_durability 足够。
- CAS：`expected_old_generation`/`expected_old_rule_generation`/`expected_old_kernel_auth_ref` 任一与当前活动状态不符 → 拒绝且**无新代/git tip 不前进/store 无新 generation 记录**（detail 按头：`update.stage` / `update.old_rules_mismatch` / `update.old_kernel_auth_mismatch`）。
- 提交前旧 kernel-auth 绑定被替换（更新代/内容不一致）→ `LV_E_CONSTRAINT_CHANGED/BINDING_STALE` + `update.old_kernel_auth_mismatch`，attempt 仍 CHECKED，无新代。
- 提交前候选规则已被他处安装（active generation 前进且新规则匹配候选）→ `LV_E_OUT_OF_SCOPE/OWNER_MISMATCH` + `update.candidate_rules_active`。
- 成功：新 generation ACTIVE（新 image/新 rules effective）、旧代 RETAINED、`old_generation_retained=1`、`candidate_rules_active=1`、`rules_effective_generation=new`、新 commit_ref 存在；旧 commit 仍可达（新提交父链包含旧 tip）。
- commit 后 abort → `LV_E_NOT_READY` + `update.abort_after_commit`，状态/代不变。
- abort 仅 commit 前；要求 expected_old_generation 匹配 + candidate_stopped_evidence 非空；结果 ABORTED，旧代仍 ACTIVE，candidate_rules_active=0。
- rollback：from_generation==当前 active、to_generation 为 RETAINED/ROLLED_BACK 且有 commit；产生 **新** generation（> 全部已有代）与新 git commit（parent=当前 tip），恢复目标代 image/rules；`history_rewritten=0`、flag 含 REVERSE_COMMIT|HISTORY_PRESERVED；被替换 from 代保持保留（ROLLED_BACK/RETAINED）；目标代不变为两个 active；旧 tip 仍是新 tip 祖先。
- release_old：必须携带非空 serves_independently_evidence 和 responsibilities_complete_evidence；目标为 RETAINED/ROLLED_BACK；active_generation CAS 匹配；旧代 kernel auth provider/base types/base checkers 有 live retire hold → `LV_E_NOT_READY` + `update.old_refs_live` 且状态不变；缺证据→`update.old_release_blocked`；满足后→RETIRED、`released=1`、`history_retained=1`，git 历史仍含旧代；重复释放拒绝；释放后不能再次成为 ACTIVE（rollback 到 RETIRED 非保留目标应被拒）。
- 跨服务重开（close 后同一 store/repo/配置 open）：status/generations 与关闭前一致（持久恢复）。

## 4 证据

每个完成/失败/拒绝的结果含状态/原因/detail 与可核验证据（attempt 字段、generation 列表、git 图）。正确拒绝不等于实现有 bug；未覆盖的故障注入（commit unknown）不得以正常路径冒充。

## 5 M10 C4 / D-7 追加：update API version 2 与 A1 真实候选执行（2026-12-20）

依据：M10 冻结头 `update.h`（L143–L184, L296–L297, L846–L1021）、M10 契约评审 D-7、lead “P03 适配” 指示。旧 API v1 断言保留；新增以下 oracle：

- **ops 表版本**：`lvmps_boot_update_ops_v1()` 返回的 `lv_update_ops.api_version == LVMPS_UPDATE_API_VERSION == 2`（`LVMPS_UPDATE_API_VERSION_V1 == 1` 仅保留常量）；`struct_size == sizeof(lv_update_ops)`；16 个函数指针完整。旧实现（api_version=1/旧结构）不满足当前契约。
- **合法 A1 请求**：`lv_update_a1_request.struct_size == sizeof(lv_update_a1_request)`（含追加的 `exec`），`exec != NULL` 指向完整 `lv_update_a1_exec_context`（`struct_size == sizeof`），其中 `loader/cells/handles/gate/faults` 为真实旧/当前服务、`exec` 为完整 `lv_update_a1_exec_ops`（`api_version == LVMPS_UPDATE_A1_EXEC_API_VERSION == 1`、`struct_size == sizeof`、launch/stop 非空）、`staging_isolation` 为主机上报告实际隔离、`candidate_entry_artifact` 为候选 image 中的制品名、`candidate_entry_path` 为已暂存的真实候选入口插件路径、`max_candidate_plugins >= 1`。
- **A1 通过的必要充分观察**（在旧断言 passed=1、A0|A1 bits、budget_used_steps>0、budget_used_bytes>0 之外）：`a1_started == 1`、`a1_state == LV_UPDATE_A1_EXEC_PASSED`、`a1_cleanup_done == 1`、`a1_launch_id != 0`、`a1_cell` 有效、`a1_budget_used_depth > 0`、`a1_isolation_form` 为实际施加的隔离形态（本探针候选为 host-trusted 同进程部署，实际=SAME_PROCESS）、`candidate_rules_active == 0`（A1 期间与结果均不得生效候选规则）、`validated_rule_generation/kernel_auth_ref` 为捕获的旧/当前值。探针的主机隔离执行器为真实适配器：launch 在真实 CellCore 创建候选 Cell 并驱动至 RUNNING（launch_id 递增），stop 在每次成功 launch 后被调用并报告清理完成。
- **legacy A1 必须 fail-closed**（不是 A1 通过证据；不发布、不改变活动代/候选规则不生效）：
  1. 旧 `struct_size`（止于 `exec` 之前，旧 56 字节布局；即使旧布局之后的字节位置写了非空 exec 指针也不得采信）：`check_a1` 返回 `LV_E_NOT_READY`，detail `update.a1`，`ck.passed == 0`，`ck.a1_state == LV_UPDATE_A1_EXEC_NOT_STARTED`，`ck.a1_started == 0`，A1 位未通过，`candidate_rules_active == 0`，无 launch/stop 调用，无新代（初始根场景 `get_active_generation → LV_E_STALE_HANDLE`）。
  2. 当前 `struct_size` 但 `exec == NULL`：同上 fail-closed（`LV_E_NOT_READY` + `update.a1` + `a1_state == NOT_STARTED` + `a1_started == 0` + 无 launch + 无新代）。
  3. `exec` 指向 legacy `struct_size` 的 `lv_update_a1_exec_context`：非 OK、`passed == 0`、`a1_started == 0`、`a1_state != PASSED`、无 launch、无新代。
  4. `exec->exec->api_version != LVMPS_UPDATE_A1_EXEC_API_VERSION`（错误/旧执行器 API 版本）：非 OK、`passed == 0`、`a1_started == 0`、无 launch、无新代。
- **契约不一致登记（C-1，lead 已裁定 L0-M10-01）**：`update.h` L155 原写 `LV_E_NOT_READY / LV_REASON_UNJUDGED`，但 `common.h` 的原因闭集无 `LV_REASON_UNJUDGED`。lead 正式裁定 + m10-a1 实现/测试同步：legacy A1 fail-closed 用 `LV_E_NOT_READY / LV_REASON_NOT_READY / update.a1`（不新增 reason）。**P03.N16/N17 仅接受 LV_REASON_NOT_READY（不再接受 UNDECIDABLE，无双口径）**。
- **实现状态**：WP-15（task-84，m10-a1）已落盘并稳定；P03 v2 已按公共头/实现报告对齐（真实 loader 校验候选 plugin_id_hash=FNV1a64(plugin_id)；executor 真实 load/unload + Cell 创建/销毁）。dry run `20261220-m6cv-m10-dry-01`：P03 56/56、全 8 探针 219/219 pass（非验收）；正式 signoff 待 lead 新冻结。

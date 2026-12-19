# lv-MPS M6c.A boot_update / A0–A3 / 旧代保留与回滚实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-61：M6c.A boot_update/A0–A3/旧代保留/rollback 实现 |
| 执行者 | m6c-update |
| 日期 | 2026-12-19 |
| 状态 | 实现 + 定向自测完成；未提交、未推送；待 lead 复核与独立 verifier |
| 设计权威 | D13 v1.11 §5.3/§10.6/§12/§18.2；P-013 D1/D4/D5/D6；`audit/implementation/v111-m6c-contract-review.md`；冻结头 `include/lvmps/kernel/{update,trust,binding,store,git,image,artifact,retire,initial}.h` |
| 写区 | `src/v111/kernel/update/**`、`src/v111/internal/update/**`、`src/v111/plugins/initial/kplug_boot_update.c`、`tests/v111/unit/m6c_update_*`、`tests/v111/negative/neg_m6c_update_*`、本报告 |
| 未改动 | 公共头 `include/lvmps/**`、`Makefile`、`scripts/**`、旧树、`external/`、其他 lane 文件、D13/提案；未 commit/push/reset/checkout |

## 0 结论

1. 实现了冻结契约 `lv_update_ops` 的 16 个操作：open/close、stage、check_a0/a1/a2/a3、check_compat、commit、abort、rollback、release_old、status、list_generations、get_active_generation、get_evidence；提供内部实现符号 `lvmps_update_service_ops_v1()`，真实 kplug 包装 `kplug_boot_update.so` 导出 `lvmps_kernel_plugin_v1` 与 `lvmps_boot_update_ops_v1`。
2. 旧/当前规则与内核授权在 stage 前从配置（活动代/受信初始根）深拷贝捕获；候选 `new_rules` 只作为待安装输入；候选规则在 commit 前从不生效；A2 只接受捕获的旧规则契约；`candidate_rules_active` 在 COMMITTED 前恒 0。
3. A0–A3 在上旧/当前规则下执行：A0 载入性 + 真实制品内容校验 + `trust.h` 部署/信任隔离准入；A1 有界 staged 自检（见 §4 限制）；A2 旧规则契约逐项检查 + 规范 contract_hash；A3 仅允许在旧规则声明的实质观察面上通过，IDENTICAL/VERSION_ONLY/UNDECIDABLE 拒绝。
4. commit 以真实 git ref CAS + store 不可变记录持久化；旧代置 RETAINED；提交结果未知返回 `update.commit_unknown` 且可由 status 查询归位；commit 后 abort 被拒（`abort_after_commit`）。
5. rollback 生成新的 reverse commit 与新代（历史只增），被替换当前代保留；release_old 要求请求携带独立服务/责任完整证据，检查旧代内核材料 live retire hold，用真实 retire guard 阻止；释放只改状态为 RETIRED，不删历史。
6. 所有实现均为真实逻辑，无桩函数、无静默降级、无“编译通过冒充完成”；定向测试使用真实 store/git/artifact/trust/retire guard 与真实临时 WSL 文件系统。

## 1 交付物

| 文件 | 行数 | 职责 |
|---|---:|---|
| `src/v111/internal/update/update_internal.h` | 285 | 内部记录/服务结构、编解码、持久化/ git/检查辅助声明；仅内部 ABI |
| `src/v111/kernel/update/update_util.c` | 804 | 诊断、字符串/证据/规则引用/契约/部署/映象/计划/代/attempt 深拷贝与释放 |
| `src/v111/kernel/update/update_codec.c` | 547 | 小端记录格式（attempt/generation/state）、证据编码、A2 contract_hash、artifact_set_digest、A2 内容比较 |
| `src/v111/kernel/update/update_service.c` | 757 | open/close/status/list/get_active/get_evidence、store 记录读写与 revision 恢复、git state 读取/提交、kernel-auth 校验、证据视图 |
| `src/v111/kernel/update/update_checks.c` | 544 | 公共检查状态机、活动权威一致性、计划校验、A0、A1、检查结果/失败证据 |
| `src/v111/kernel/update/update_rules.c` | 449 | A2 契约/产物校验与逐项评估、A3 观察面判定/分类 |
| `src/v111/kernel/update/update_compat.c` | 201 | 兼容自举逐项判定（机制/ABI/codec/格式/schema/能力/模式/清单/迁移计划） |
| `src/v111/kernel/update/update_stage.c` | 219 | 候选深拷贝暂存、staging 隔离/初始引导/单调规则代校验、commit 前 abort |
| `src/v111/kernel/update/update_commit.c` | 794 | commit CAS/未知结果、持久化、rollback reverse commit、release_old + retire hold 检查 |
| `src/v111/kernel/update/update_ops.c` | 46 | `lv_update_ops` 表与 `lvmps_update_service_ops_v1()` |
| `src/v111/plugins/initial/kplug_boot_update.c` | 93 | kplug.boot_update 描述符（id hash `0xf51a7e6b47903168`，依赖 kernel_auth/type_system/constraint）与 ops 导出；init 前/fini 后返回 NULL（失败关闭） |
| `tests/v111/unit/m6c_update_test_util.h` | 600 | 真实临时 WSL 环境/setup 与候选流辅助（真实 store/git/artifact/trust/retire） |
| `tests/v111/unit/m6c_update_test.c` | 506 | 主正例：初始引导→A0–A3→commit→二次升级→rollback→retire hold 阻止 release→释放→commit 前 abort |
| `tests/v111/unit/m6c_update_wrapper_test.c` | 67 | 真实 `kplug_boot_update.so` dlopen/描述符/init/fini/ops 导出验证 |
| `tests/v111/negative/neg_m6c_update_a1_budget.c` | 59 | A1 预算不足拒绝（update.a1_budget） |
| `tests/v111/negative/neg_m6c_update_a2_contract.c` | 67 | 候选提交被削弱的 A2 契约→self_approval 拒绝 |
| `tests/v111/negative/neg_m6c_update_a3_copy.c` | 40 | A3 逐字节复制对照→update.a3_copy |
| `tests/v111/negative/neg_m6c_update_a3_version_only.c` | 34 | A3 仅版本元数据差异→update.a3_version_only |
| `tests/v111/negative/neg_m6c_update_old_auth_replaced.c` | 59 | commit 前内核授权绑定被替换→update.old_kernel_auth_mismatch |
| `tests/v111/negative/neg_m6c_update_self_approval.c` | 39 | 候选 new_rules 使用当前规则代→stage 即 self_approval |

## 2 关键实现语义

### 2.1 捕获与禁止自证（D-6）

- open 深拷贝 `active_rules`、`active_a2`、`active_kernel_auth`、`operator_anchor` 与路径；调用方随后释放/修改原配置不影响服务。
- stage：校验活动规则/捕获 A2/捕获 KERNEL_COMPONENT AUTH_BINDING（`lvmps_binding_validate` ACTIVE + kernel default/kernel path/fast/provider hash 等）；重新读取 git state 的活动代并比对规则代/内容哈希/内核授权引用；候选 `new_rules.rule_generation <= 当前规则代` 直接 `update.self_approval`。
- 候选 `new_rules` 仅深拷贝为安装输入；候选状态/规则从未被用于 A0–A3 判定；A2 捕获契约仅存在 attempt 捕获值 + 服务旧契约。
- commit：要求 attempt 为 CHECKED、A0|A1|A2|A3 全通过、`compat_class==COMPATIBLE`、`a3_class==SUBSTANTIVE`、`candidate_rules_active==0`；校验请求 CAS 三项；重新读取 git state，比对 active generation、旧规则代/哈希、旧 kernel-auth 引用；重新校验 store 当前 kernel-auth 绑定（存在则必须同 content_hash/record_generation，缺失可接受配置捕获但任何存在的不一致/过期/撤销/损坏都失败）。失败不发布任何新代。
- 提交前候选规则被他处提前安装时：git state active 与 attempt.old_generation 不同且当前活动规则匹配候选 `new_rules`，返回 `LV_E_OUT_OF_SCOPE/OWNER_MISMATCH` + `update.candidate_rules_active`（commit 与 A0 均有该探测）。
- A0–A3 的 `candidate_rules_active` 输出恒 0；只有 COMMITTED 后 `commit_result.candidate_rules_active=1`。

### 2.2 候选隔离/状态机

- stage 把 candidate image、artifacts、initial_plan、deployment、new_rules、staging_path、deployment_id 全部深拷贝进 attempt；候选不在任何活动代中，不会接收调用；staging_path 不得等于 kernel repo 或 structure repo，需非空有界。
- 初始引导：`active_generation==0` 时必须 `LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP`；已有活动代时该标志被拒。正常升级从已提交代开始。
- attempt 状态：STAGED→CHECKING→CHECKED→COMMITTING→COMMITTED；检查失败→REJECTED；commit 失败→FAILED；commit 前撤回→ABORTED；commit 后被回滚替换的 attempt→ROLLED_BACK。每次状态/证据变化都写一条新的 store 不可变 revision（`attempts/<id>/<rev>.rec`）。
- checks 必须 A0→A1→A2→A3；乱序返回 `LV_E_NOT_READY/NOT_READY` + `update.check_order`；失败后再次检查被拒。
- 每个失败/成功检查及阶段事件写入有界 `lv_update_evidence_item` 列表（≤64）；`get_evidence` 组装 `lv_update_evidence`（旧/新 image/规则代/规则引用/kernel-auth 引用/A0–A3/兼容/A3 类/环境/失败与撤回原因/逐项项）。

### 2.3 A0/A1

- **A0**：`lvmps_boot_image_check_base`（commit/ABI/格式/codec/schema/dev-release 形状）+ 非空 artifact 形状 + 初始计划引用/依赖序校验；`required_mechanisms_mask` 必须被已实现固定点机制掩码覆盖；候选部署经 `lvmps_deployment_validate` + `lvmps_deployment_check(deployment, operator_anchor, request.staging_isolation, ...)`，仅 `ADMIT` 且 `lower_layer_signature_verified==0` 通过，否则 `update.deployment_refused`；部署 image_commit/artifact 集/dev-release 标志与候选 image 交叉校验；带 `VERIFY_ARTIFACTS` 或 release image 时调用真实 `lv_artifact_ops.verify_image_artifacts`，任何缺失/摘要不符失败。
- **A1**：预算三项必须非零且在服务上限内（steps ≤1,048,576；bytes ≤1 GiB；depth ≤64），超界/耗尽→`LV_E_NOT_READY/BUDGET_EXHAUSTED` + `update.a1_budget`；在 staging 中按旧规则验证候选 image 基础属性、7 项 M1 必需初始材料完整且依赖有序（允许候选另含 boot_update）、artifact 形状；统计计划/映象/路径元数据步数与字节并记录 `budget_used_steps/bytes`。A1 只运行有界 staged 结构自检，不执行候选任意代码、不加载候选插件（见 §5 限制）。

### 2.4 A2/A3/兼容

- **A2**：请求契约必须与 stage 捕获的旧契约逐字段一致（rule_generation、contract_hash、规范排序后的 items 内容）；不一致（含候选/调用方自造更宽松契约并重算 hash）→`LV_E_OUT_OF_SCOPE/OWNER_MISMATCH` + `update.self_approval`，不评估任何项。规范 contract_hash 按冻结头公式：FNV-1a64(u32 count || 排序后 u32 kind/u32 required/str item_id/str expectation/str expected_ref/u32 has_digest/(digest))。产物检查 image_commit 与 artifact_set_digest（FNV-1a64 排序 name+SHA-256）一致；逐项输出 PASS/FAIL/UNDECIDABLE，required 项缺失→`update.a2_missing`，不符/无法判定→`update.a2_item`；支持 REF/DIGEST 期望与各类别结构要求（BUDGET 预算/维度、BEHAVIOR observation_ref、INSTALL permissions、TYPE_PROTOCOL 双 manifest、CUSTOM digest/evidence）；可选缺失不拒绝；输出容量不足按约定填 cap 后 `LV_E_ARENA_FULL` + 总数。
- **A3**：basis 必须 `old_product_verified==1`、旧代匹配（正常升级比对 retained generation 的 image_commit/artifact_set_digest；初始引导 `old_generation==0` 仅 INITIAL_BOOTSTRAP 且比对初始根 image commit）；产物 image/artifact_set_digest 与候选一致；逐声明表面按 (kind,name) 匹配候选观察，未声明观察忽略。内容表面上旧/候选摘要必须可核验（缺失/非法→UNDECIDABLE）；全部内容面相同且无版本元数据差异→IDENTICAL（`update.a3_copy`）；仅版本元数据面 ref/digest 差异→VERSION_ONLY（`update.a3_version_only`）；至少一个声明内容面差异且无可核验问题→SUBSTANTIVE 通过。请求/产物/basis 引用不一致→`update.a3_mismatch`。
- **check_compat**：真实依赖判定而非版本排序：required mechanisms ⊆ bottom supported；ABI `lvmps_abi_compatible(bottom, target)`；codec/image_format/type_schema 实际相等；required capabilities ⊆ supported；mode requirements 要求同 kind/identity 的当前模式、旧规则 `compat_class` 为 SAME/ADDITIVE、实际 content hash 自洽且当前 hash 与 bottom 不冲突；`compat_manifest_ref` 必须非空有界；版本字符串只计 `jump_versions` 信息位且 `version_only_used=0`。硬失败无迁移计划→`INCOMPATIBLE` + `LV_E_TYPE_MISMATCH`（按首失败给 VERSION_MISMATCH 或 MISSING_COVERAGE，detail=`update.compat_*`）；有显式 `migration_plan_ref`→`MIGRATION_REQUIRED`（LV_OK 决策、不自动执行）；不可判定→`UNDECIDABLE` 拒绝；`COMPATIBLE` 才可 commit。

### 2.5 持久化/git/commit 未知

- store（STRUCTURE 区，`update` namespace）保存不可变 revision 记录：`attempts/<attempt_id:016x>/<rev:08x>.rec`、`generations/<generation:016x>/<rev:08x>.rec`；要求真实 store effective durability ≥ AT2（Structure 写入按 store 规则 AT3）。每次发布校验 store 返回 COMPLETED/persisted；open 重放 attempt 最新 revision 与 generation 的下一 revision（避免重开后覆盖已有不可变 revision）。
- 权威活动状态写入 kernel git 仓库分支的 `update/state.rec`（branch 选择优先 `refs/heads/main`，其次 `master`，否则创建 main；已有 HEAD 时以 HEAD 为父）；state 含全部 generation 记录与唯一 active 指针，映射关系见 `update_service.c`/`update_commit.c`。git ref 更新是 CAS（expected_old=当前 tip），历史始终追加。
- commit 先构造包含新 ACTIVE 代/旧代 RETAINED 的 state 并 `lvmps_git_commit` CAS；成功后新 `commit_ref` 即新提交 id，再把 attempt 置 COMMITTING、持久化记录并在完成全部 store 记录/状态后将 attempt 置 COMMITTED。任何 git/store 写入失败或未知→不报成功：`LV_E_NOT_READY/UNKNOWN_OUTCOME` + `update.commit_unknown`，`commit_result.flags=COMMIT_UNKNOWN`、`candidate_rules_active=0`、`old_generation_retained=0`、状态 COMMITTING；后续 `status`/`commit` 经 `upd_finalize_committing()` 重读 git state 查询：若新代已 ACTIVE 则完成持久化/COMMITTED，否则置 FAILED 保留旧代。

### 2.6 commit / abort / rollback / release

- 首次 commit（旧代 0）创建 gen1（INITIAL_ROOT|RULES_EFFECTIVE）；后续 commit 生成 max+1、previous=old、旧代 RETAINED。`max_retained_generations` 超限时 commit/rollback 在发布前拒绝（`update.capacity`）。
- abort 仅 STAGED/CHECKING/CHECKED 且 `expected_old_generation` 与当前一致；要求 `candidate_stopped_evidence` 非空；记录 withdraw_reason、置 ABORTED、候选不生效、旧代保持 ACTIVE。COMMITTED/COMMITTING/ROLLED_BACK 一律 `LV_E_NOT_READY` + `update.abort_after_commit`。
- rollback：要求 `from_generation`==当前 active、`to_generation` 为 RETAINED/ROLLED_BACK 且有原 commit；新代 `rollback_of=to`、`previous=from`、规则恢复为 to 代规则，flags=ROLLBACK|REVERSE_COMMIT|RULES_EFFECTIVE|OLD_RETAINED；被替换 from 代状态 ROLLED_BACK（保留），目标代保持保留。reverse commit 通过真实 git tree 对比构造一次新 commit：恢复目标代 tree（含删/增/改）并写入新 state，parent=当前 tip，expected_old=当前 tip；`history_rewritten=0`。提交后把原创建 from 代的 attempt 置 ROLLED_BACK 并持久化。
- release_old：要求 `active_generation` 与当前一致、目标为 RETAINED/ROLLED_BACK、携带 `serves_independently_evidence` 与 `responsibilities_complete_evidence` 且非空；写回 active 代 `can_serve_independently=1`、`responsibilities_complete=1`；用真实 `lv_retire_guard_ops.query` 对旧代 kernel auth provider（多种 provider hash/version 选择器）、base types/base checkers content hash（TYPE）与 checker hash 查询 live holds；任何 live hold/查询失败→`LV_E_NOT_READY` + `update.old_refs_live`，其它不满足→`update.old_release_blocked`，均不改状态。通过后以新 git commit 更新 state 并将目标代置 RETIRED、写 released_at，store 留历史；重复释放被拒（`old_release_blocked`）。

### 2.7 kplug 包装

- 描述符：`plugin_id="kplug.boot_update"`、hash `0xf51a7e6b47903168`、version 1、ABI 当前、dependencies `kplug.kernel_auth`/`kplug.type_system`/`kplug.constraint`、`build_id="m6c-boot-update-v1"`。
- `init` 解析 host 导出的 `lvmps_update_service_ops_v1()`，校验 ops 完整后发布；`lvmps_boot_update_ops_v1()` 在 init 前/fini 后返回 NULL；每个加载映射只允许一个发布实例；fini 清空。

## 3 验证证据（WSL2 Ubuntu 22.04，GCC 11.4.0）

- 环境：`uname` Linux 6.18.33.2-microsoft-standard-WSL2；`gcc` 11.4.0；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`，HEAD `e1f1a39`（工作树 dirty，未提交）；构建目录 `/var/tmp/lv-mps-m6c-update`。
- 1) `make -j8 BUILD=/var/tmp/lv-mps-m6c-update v111-build`：**成功**，`[ok] /var/tmp/lv-mps-m6c-update/v111/liblvmps_v111.a`；update 9 个实现 .c 在 `-Werror -Wswitch-enum -Wshadow -Wstrict-prototypes -Wmissing-prototypes ...` 下无警告；`v111-cic` 建出 `libcic.a`。
- 2) `make -j8 BUILD=/var/tmp/lv-mps-m6c-update v111-plugins`：**成功**，build 13 个 wrapper，含 `kplug_boot_update.so`；`kplug_control.so` 等由 host lane 同时建出。
- 3) Makefile 实际测试规则（`LV_MPS_INTERNAL=1` 特定目标）编译并运行：
  - `tests/v111/unit/m6c_update_test` → `M6C UPDATE TEST: PASS (57 checks)`；覆盖 stage/兼容/A0(真实制品校验)/A1/A2/A3/commit CAS 失败→成功/commit 后 abort 拒绝/证据/重开服务二次升级/旧代保留/rollback 新代+reverse commit/release 被 live retire hold 阻止→解除后释放/重复释放拒绝/新服务 abort 前撤回与证据。
  - `tests/v111/unit/m6c_update_wrapper_test` → `M6C UPDATE WRAPPER TEST: PASS`；真实 dlopen `kplug_boot_update.so`，校验描述符/哈希/依赖/ops 前 NULL→init 发布→fini 后 NULL。
  - 六个 negative 全部以退出码 1 断言精确拒绝与无副作用；首行 directive 与唯一 `LVMPS-NEG-RESULT` 行的 reason 使用测试断言的实际 `diag.reason` 的 `lv_reason_name`（无 `E_` 前缀），二者一致：
    - `neg_m6c_update_a1_budget`：API 返回 `E_NOT_READY`、diag reason `BUDGET_EXHAUSTED`、detail `update.a1_budget`；directive/result reason=`BUDGET_EXHAUSTED`；checks_failed 含 A1、passed 不含 A1、attempt REJECTED、candidate_rules_active=0。
    - `neg_m6c_update_a2_contract`：`E_OUT_OF_SCOPE`/`OWNER_MISMATCH`/`update.self_approval`，A2 未记通过。
    - `neg_m6c_update_a3_copy`：API 返回 `E_OUT_OF_SCOPE`、diag reason `OUT_OF_SCOPE`、detail `update.a3_copy`；directive/result reason=`OUT_OF_SCOPE`；a3_class=IDENTICAL，attempt REJECTED，无 active generation。
    - `neg_m6c_update_a3_version_only`：API 返回 `E_OUT_OF_SCOPE`、diag reason `OUT_OF_SCOPE`、detail `update.a3_version_only`；directive/result reason=`OUT_OF_SCOPE`；a3_class=VERSION_ONLY，attempt REJECTED。
    - `neg_m6c_update_old_auth_replaced`：A3 通过后 store 中替换更高代内核授权绑定，commit 返回 `E_CONSTRAINT_CHANGED`、diag reason `BINDING_STALE`、detail `update.old_kernel_auth_mismatch`；directive/result reason=`BINDING_STALE`；attempt 仍 CHECKED、无新代、kernel repo ref 未前进。
    - `neg_m6c_update_self_approval`：候选 new_rules 使用当前规则代，stage 返回 `E_OUT_OF_SCOPE`、diag reason `OWNER_MISMATCH`、detail `update.self_approval`；directive/result reason=`OWNER_MISMATCH`；不创建 attempt。
- 4) **官方运行器复跑**：`make LV_MPS_INTERNAL=1 -j8 BUILD=/var/tmp/lv-mps-m6c-update _v111_test_bins` 成功；`python3 scripts/run-v111-tests.py --suite negative --build /var/tmp/lv-mps-m6c-update/v111 --timeout 60` → `summary suites=negative:198/198 total=198 passed=198 failed=0`（RC=0）。六个 m6c update 负例均为 `PASS negative/neg_m6c_update_* exit=1 reason=<各自 diag.reason lv_reason_name> side_effect=0`（见下列对应行）：`neg_m6c_update_a1_budget` BUDGET_EXHAUSTED、`neg_m6c_update_a2_contract` OWNER_MISMATCH、`neg_m6c_update_a3_copy` OUT_OF_SCOPE、`neg_m6c_update_a3_version_only` OUT_OF_SCOPE、`neg_m6c_update_old_auth_replaced` BINDING_STALE、`neg_m6c_update_self_approval` OWNER_MISMATCH。本轮只修正测试输出协议的 directive/result reason 文本（断言未弱化）并更新本报告；未改实现/公共头/构建脚本。
- 5) `bash scripts/check-ascii.sh`：`OK ascii: 184 files`；`git diff --check -- <update 源/测试>` 无输出（无空白错误）。
- 上述测试全部真实落盘 `/var/tmp/lvmps-m6c-upd-*`（真实 store structure git、真实 kernel repo git、真实 artifact/cache、真实 retire guard 与 CellCore），运行后由测试自清理临时目录；未使用内存 store 桩或伪实现。

## 4 失败路径与边界（已实现但未全部以故障注入实跑）

- 未执行故障注入式 commit 未知（store `sync_unknown`/git I/O 中途失败）实跑；实现了 `COMMIT_UNKNOWN` 决策与 `status` 查询归位逻辑，但本次测试只覆盖正常路径与 CAS 拒绝路径。独立 verifier 可用 store 故障注入/权限阻断验证未知路径。
- 并发多写者竞争只由 git ref CAS + store 不可变名称/冲突语义防护；未跑双线程/双进程同时 commit 的对抗测试（git ref CAS 由既有 git lane 验证，本 lane 未重复注入）。
- `retire_old` live hold 查询覆盖 kernel auth provider、base types/base checkers 的 TYPE/CHECKER 选择器与常见 hash 字段；retire guard 若以更细粒度 type_pin（单类型 id/version）登记持有，本查询的聚合 content hash 选择器不一定命中，独立 verifier 应以实际 hold 记录核对（父层应按实际旧材料目标登记为 provider/聚合 hash）。
- `open` 时从 git state 恢复 generation 的 `persisted_rev` 通过扫描 store 顺序 revision 得到；store 损坏/记录缺口按 `update.record_missing` 失败关闭，不猜测修复。

## 5 明确未覆盖/未实现（不冒充完成）

1. **A1 不执行真实候选进程/插件装载**：冻结 `update.h` 的 A1 请求只有 attempt_id/预算/staging_path，`lv_update_config` 不提供 loader/固定点/CellCore/隔离执行器；当前 A1 是对 staged image/plan/artifacts 的有界旧规则结构自检与预算计量，未启动候选代码、未加载候选新 kernel auth/base types/checkers。若按要求“在隔离暂存中启动候选自检”，需要 host/loader 在 `lv_update_a1_request` 之外提供执行环境并接入 M6c host（本写区禁止改公共头），此部分未声称 MPS-19 A1 全部满足；不得把本 A1 计为真实候选执行证据。
2. **未做完整独立 verifier 探针**：本报告测试为实现方定向自测；T5 MPS-12/19/29/31/48/49/51 的独立黑盒/对照/隔离证据由独立 verifier 产出，本任务不关闭整项/G 门。
3. **未做真实多进程/控制代/SCM_RIGHTS/shm/签名验证**：属 `process.h`/`host.h`/`trust.h` 其他 lane；本 lane 仅按 A0 调用 `lvmps_deployment_validate/check` 并校验返回值，不实现签名验证（底层恒不验签）。
4. **未做 A0–A3 的额外合法对照/单点变异实验矩阵**：实现支持声明面实质差异判定，但本 lane 只做了 A3 正例（不同内容摘要）与 IDENTICAL/VERSION_ONLY 负例；完整“合法对照 + 单点变异”证据由 verifier 建。
5. **未修改/未运行的全局工作**：未改 README/harness/contract_check/入口矩阵（lead 统一整合）；未跑 legacy 309 或全量 v111-unit/negative/adversarial（其他 lane 测试受并发改动影响，本 lane 只跑定向构建/测试）；未提交、未推送。

## 6 给 lead / verifier 的复核要点

- A2 canonical hash 与 artifact_set_digest 公式请按 `update.h` 注释独立复算；`upd_a2_contract_hash`/`upd_artifact_set_digest` 是 FNV-1a 64 小端规范字节，digest 全 40 字节（u32 algorithm+u32 reserved+32 bytes）按小端写。
- A3 初始引导约定：`old_generation==0` 只允许 `INITIAL_BOOTSTRAP` 候选，basis.old_generation 也须 0 且 old_image_commit==cfg.active_rules.image_commit；正常升级要求 retained 代匹配。
- commit 的 `expected_old_*` 是请求级 CAS：generation mismatch → `E_CONSTRAINT_CHANGED/BINDING_STALE` + `update.stage`；rule generation mismatch → `update.old_rules_mismatch`；kernel-auth ref mismatch → `update.old_kernel_auth_mismatch`。
- release 的独立服务/责任完整证明目前来自 release 请求的两个 required evidence 字段（非空）；没有别的公开 API 可先置位，这是冻结 `update.h` 的接口形状；若独立 verifier 要求“先证明再释放”的两阶段语义，需要 contract change/ops 补充。
- 写区核对：本 lane 新增仅上述文件；未改公共头/Makefile/scripts/旧树/external/D13；未 commit/push。

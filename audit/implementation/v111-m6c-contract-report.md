# lv-MPS M6c.1 契约与公共头报告（A1–A3/内核更新/元进程重建/跨进程通道/信任隔离）

| 项 | 内容 |
|---|---|
| 任务 | task-59：M6c.1 M6c 契约与公共头（A1–A3/内核更新/元进程重建/跨进程通道/信任隔离） |
| 执行者 | m6c-contract（lead 委派） |
| 日期 | 2026-12-19 |
| 状态 | **lead 审核通过并冻结（2026-12-19）**：4 头与契约冻结，D-1..D-13 按建议默认接受（评审 `audit/implementation/v111-m6c-contract-review.md`）；本代理未提交、未推送；冻结后变更须走显式契约变更 |
| 设计权威 | D13 v1.11（§5.3、§9.5、§10.4、§10.6、§11.2–11.3、§12、§15、§18.2、§18.3）；P-013（D1、D4、D5、D6、D7、D9）；架构报告 §3.4/§5.3/§10.6/§13/§15/§18；M3/M4/M6b/M7 出口评审与 M6a/M6b 契约评审 |
| 依据 | AGENTS.md（本次任务开始前）；P-013；M3/M4/M6b/M7 出口评审；架构报告 §3.1–3.5、§5.1–5.6、§10、§13、§15、§18、§20；T5 验证计划 MPS-12/19/29/31/48/49/51；冻结头 include/lvmps/**（common/abi/boot/image/initial/channel/binding/auth/modes/store/recovery/artifact/retire/handover/lifecycle/slots/protocol/cell/gate/effect/outbox/fault 等） |
| 写区 | `include/lvmps/kernel/{update.h,host.h,process.h,trust.h}`（全部新增）、本报告 |
| 未改动 | 既有冻结头与所有 include/lvmps/** 其他文件；README/harness/Makefile/scripts；旧 `src/`、`tests/`、`examples/`；`external/`；D13/提案正文；未执行 commit/push/reset/checkout |
| 实现边界 | 本任务只定义 M6c 公共 ABI/契约，不写实现、不写桩；update/control/host/trust 实现与独立验证由后续 lane 落地；旧 309 项与 M0–M7 证据不计入 M6c；不关闭任何 MPS 整项或 G 门 |

## 0 结论摘要

1. **4 个新增 M6c 公共头**（共 3458 行）：`kernel/update.h`（1219 行，内核更新/自举，kplug.boot_update）、`kernel/process.h`（1205 行，跨进程通道/远程面孔/最小授权证明/控制代交接/元进程重建，kplug.control + host transport supply）、`kernel/host.h`（438 行，Stage-0 宿主/监督/进程生成与隔离执行）、`kernel/trust.h`（596 行，信任锚/隔离/部署记录）。未修改任何既有冻结头；公共头总数 48 → 52（待 lead 统一登记 L0）。
2. **A0–A3 与 A2 可检查契约**：`update.h` 定义候选暂存、A0 可加载（含部署/信任隔离准入）、A1 隔离暂存自检（有界预算）、A2 旧规则预先声明的可检查项契约（MANIFEST/TYPE_PROTOCOL/BUDGET/BEHAVIOR/INSTALL/CUSTOM，逐项结果）、A3 非逐字节复制（旧产物参考核验；IDENTICAL/VERSION_ONLY 拒绝；仅在已声明允许的实质面上有实质差异才通过）；A0–A3 全通过才可提交。
3. **禁止自证**：验证用的旧/当前规则引用、旧/当前内核授权引用、A2 契约在暂存时从活动代（或受信初始根）捕获，绝不取自候选；候选 `new_rules` 仅是待安装输入；提交前候选规则不生效（`candidate_rules_active=0`）；候选新规则充当验证规则或提前生效被拒（`update.self_approval`、`update.candidate_rules_active`）；提交时用 CAS 校验旧规则/旧内核授权仍为当前，防止提交前被换掉。
4. **提交/旧代/回滚**：提交原子发布新代并使新规则生效、旧代保留；失败/撤回保留旧代且候选永不生效；提交后禁止 abort；回滚/前滚产生**新提交（reverse commit）与新代**，历史不改写；旧代只有在新代被证明可独立服务、责任完整且无 live retire hold 时才可 release（`update.old_release_blocked`/`update.old_refs_live`）；提交结果未知报 UNKNOWN_OUTCOME，须查询，不得同时前滚与撤回，任何时刻不得两个活动根。
5. **兼容自举（MPS-31）**：按实际机制/ABI/codec/image format/type schema/能力/协议与类型模式/兼容清单判定，版本号与版本距离仅作审计，不参与判定；同版本不同 ABI 拒绝；跳版本但实际兼容可通过；不兼容只有存在显式 migration plan 才返回 MIGRATION_REQUIRED（不自动执行）；未判定拒绝。
6. **跨进程/控制代/重建**：`process.h` 定义进程身份（PID+start_time+boot gen+issuance domain，防 PID 复用）、控制代（realm/boot/gen，持久单调、不复用、至多一个发布有效）、复用 `lv_channel_frame` 的逻辑帧 + LVMPS-XF 版本化线编码 + SCM_RIGHTS 显式描述符（控制端点/共享内存句柄）、共享内存授权（权限/描述符所有者/撤销条件/世代/期限，非裸指针）、远程面孔与四态结果（NOT_DELIVERED/ACCEPTED/EXECUTED/UNKNOWN；发送≠执行，UNKNOWN≠零效果）、最小授权证明（holder-bound、单操作/期限绑定、非 grant/ACL/capability、不替代本地门）、控制端点交接（prepare→inner_stable→transfer→switch→release/abort；未确认保持旧状态；只有一个有效控制代）、元进程重建（先隔离旧控制代；ALIVE/LOST/UNVERIFIABLE；存活不重启不重授权；仅实际丢失 Cell 经正常门重新取得短期授权；UNVERIFIABLE 不发独占权；绑定缺失阻断受影响实例；pending 只读探测不对账重放；不改内核绑定；旧控制代命令被拒）。
7. **宿主/隔离**：`host.h` 定义 Stage-0 监督者为独立进程（不解释业务目标、不发布控制代，只经 kplug.control 分配唯一控制代并监督/重启）、控制/工作/隔离工作进程的生成、artifact digest 校验、由 OS 实际施加并回报的隔离状态、untested/未达到隔离则终止子进程且不返回 RUNNING、控制进程重启先隔离旧控制代（无法确认则不生成新控制进程）、Stage-0 崩溃由 OS/部署重启并重新引导、不复活临时授权。
8. **信任/部署**：`trust.h` 把信任/隔离与约束模式保持两条独立轴；信任锚与 operator 声明分离（candidate 自己的 anchor/record 永远不是权威）；不可信原生/Python 须独立或隔离进程 + 最小 OS 权限 + **实际强制**的资源入口；仅声明或观测不算强制（`observed_only` 拒绝）；隔离机制不可用则给出具体不可满足项并拒绝，不静默降级；签名/信任锚由操作者/部署/用户策略验证，底层从不验签并恒报 `lower_layer_signature_verified=0`，验证责任与证据显式；部署记录含外部依赖声明（MPS-18）。
9. **与既有头对接**：不改 channel/boot/image/store/recovery/binding/retire 等冻结头；通过类型/函数直接对接：`lv_channel_frame`/`lv_delivery_state`、`lv_program_image`/`LV_BOOT_CHECK_*`/`lv_boot_config`、`lv_artifact_ops`/`lv_store_ops`、`lv_recovery_ops`/`lv_recovery_instance_state`/`lv_recovery_report`/`lv_pending_item`、`lv_binding_record`（KERNEL_COMPONENT AUTH_BINDING）、`lv_retire_guard_ops`（live hold 阻止旧材料 release；不新增 retire target 类型）、`lv_initial_plan`（LV_INIT_BOOT_UPDATE 保留项）、`lv_op_id`/`lv_cell_id`/`lv_mono_time`/`lv_evidence`。
10. **自测**：WSL Ubuntu 22.04 / cc GCC 11.4.0；4 头及组合 CJT 独立编译通过；ad hoc `M6C CONTRACT SELFTEST: PASS`（静态断言 + token/符号/掩码 + 结构大小）；`check-headers.sh` 52 个公共头全部独立通过、required 48 齐全并保持 user/kernel 表面隔离；`check-ascii.sh` 160 files OK。**未运行** v111-test/v111-plugins/legacy（本任务只做头/契约）；未做真实进程、socket、SCM_RIGHTS、共享内存、内核更新、重建、隔离或签名验证；未写实现/桩。
11. **未更新 README/harness/contract_check/入口矩阵**（按任务写区）；契约变更登记建议 L0-16，由 lead/m0-contract 统一整合。本报告 §5 列 13 项待 lead 审核/裁定事项（建议默认）。

## 1 交付物与头清单

| 文件 | 变更 | 行数 | 符号/版本 | 关键内容 |
|---|---|---:|---|---|
| include/lvmps/kernel/trust.h | **新增** | 596 | LVMPS_TRUST_API_VERSION=1；直接函数 | 信任锚 lv_trust_anchor（operator 声明；底层不解析/不验签）；trust_class（TRUSTED_HOST/UNTRUSTED）；isolation_form（SAME/MANAGED/INDEPENDENT/ISOLATED）；OS 权限 profile + 资源入口声明；外部依赖声明；lv_deployment_record（部署 ID、operator、anchor 引用、image/artifacts、mode_axis、trust_class、isolation_form、language、signature_policy、failure_policy、bridge、failure_conditions、verification_responsibility、OS/资源入口、证据）；requirements；applied isolation；decision/refusal 位；validate/requirements/check；恒 0 的 lower_layer_signature_verified/trust_inferred_* |
| include/lvmps/kernel/update.h | **新增** | 1219 | LVMPS_UPDATE_API_VERSION=1；`LVMPS_UPDATE_OPS_SYMBOL "lvmps_boot_update_ops_v1"`；lvmps_update_ops（16 操作） | A0–A3/A2 契约；旧/当前规则与 kernel-auth 引用（lv_update_rule_ref）；候选/产品/A2 项与结果/A3 surface+observation/compat；generation/attempt/evidence；stage/check_a0..a3/check_compat/commit/abort/rollback/release_old/status/list_generations/get_active_generation/get_evidence；A2 contract_hash、artifact_set_digest、takeover_list_digest canonical 输入；错误映射/token |
| include/lvmps/kernel/process.h | **新增** | 1205 | LVMPS_CONTROL_API_VERSION=1；`LVMPS_CONTROL_OPS_SYMBOL "lvmps_control_ops_v1"`；lvmps_control_ops（33 操作）；host supply `lvmps_xproc_*` | 进程身份/角色；控制代/端点；LVMPS-XF 线编码/帧/四态；SCM_RIGHTS fd grant；共享内存授权；远程面孔/调用/结果/接收/回复/查询；最小授权证明 issue/verify；控制代 handover 6 步 + rebuild 6 步；控制命令准入；allocate_generation；txn/record/command/instance 记录；stats；错误映射/token |
| include/lvmps/kernel/host.h | **新增** | 438 | LVMPS_HOST_API_VERSION=1；直接函数 `lvmps_host_*`（13 个） | Stage-0 host 配置/状态；process spawn spec/record/exit；spawn/start_control/restart_control/allocate_control_generation/wait/terminate/get/list/status/stop/admit；artifact digest 校验、OS 实际隔离 apply+admit、失败终止不留 RUNNING、旧控制代隔离确认、Stage-0 崩溃重引导语义；错误映射/token |

**兼容性核对**：4 头全部新增，未触碰 any 既有声明；未修改 common.h（错误码/原因闭集、ABI 1.0）、boot.h、image.h、initial.h、channel.h、binding.h、auth.h、modes.h、store.h、recovery.h、artifact.h、retire.h、handover.h、lifecycle.h、slots.h、protocol.h、cell.h、gate.h、effect.h、outbox.h、fault.h 等。所有新枚举值/位仅属新头；不改变既有 ABI 或旧枚举语义。

**公共头计数**：原 48 + 4 = 52。`check-headers.sh` 当前仍 list 48 required；4 个新头因脚本遍历 include/lvmps/**/*.h 已自动逐个独立编译通过（52 头 PASS），但 required 清单与 `contract_check.c` 尚未由本任务追加（写区限制）。建议 lead 指派统一整合时登记 L0-16，并把 4 新头加入 required、contract_check 静态断言/符号检查、README 的 M6c 摘要与头清单。

## 2 契约设计要点

### 2.1 内核更新/自举（update.h，kplug.boot_update）

**职责边界**：M0 `boot.h` 只做 A0 select/verify/load initial/commit/abort；`update.h` 在其上定义 M6c 的候选暂存、A0–A3 完整检查、兼容自举、提交/旧代保留/回滚/释放、证据与 kplug.boot_update 操作。不修改 boot.h 的 M0 语义；A0–A3 位使用既有 `LV_BOOT_CHECK_A0..A3`。

**A0–A3 定义（与 D13 §5.3/T5 对齐）**：

| 判据 | 头内要求 | 失败/拒绝 |
|---|---|---|
| A0 可加载 | image format/ABI/codec/type-schema；artifact digest 经 lv_artifact_ops 校验；机制支持/依赖/入口/元数据；dev/release 规则；部署与信任隔离 admission（候选部署 vs operator anchor vs staging actual isolation） | 不兼容/缺失/未准入 → 不置 A0，拒绝；不凭版本号推定 |
| A1 自检可运行 | 隔离暂存中启动候选自检：固定点、初始材料、类型/检查根、必需内核组件；budget_steps/bytes/depth 必须非零且有界；使用旧/当前规则 | 失败/超预算 → 不提交；候选新规则不参与自检审批 |
| A2 旧规则契约 | 旧/当前规则预先声明的 `lv_update_a2_contract`（item_id/kind/required/expectation/expected digest，按 item_id 规范排序，contract_hash 固定）；候选 `lv_update_product` 逐项提供 actual/evidence；旧规则核验 | 缺失/不符/不可判定 → 拒绝；候选声明仅是被验证输入 |
| A3 非复制 | 旧规则声明允许观察面 `lv_update_a3_surface`（kind/name/version_metadata/old digest）；候选提供 `lv_update_a3_observation`；要求旧产物 verified 且匹配保留的旧代 | IDENTICAL（逐字节复制）拒绝；VERSION_ONLY（仅版本元数据差异）拒绝；实质面缺摘要/不可核验 UNDECIDABLE 拒绝；仅 SUBSTANTIVE 通过 |

A2 的项类型已钉住：MANIFEST、TYPE_PROTOCOL、BUDGET、BEHAVIOR、INSTALL、CUSTOM（自定义项由旧规则解释）。A3 合法对照/单点变异属于验证证据（T5），不是候选可选择的字段；候选不能靠额外未声明 observation 取得实质差异（额外 observation 忽略）。

**禁止自证（结构性约束）**：

- `lv_update_config` 的 `active_rules` / `active_a2` / `active_kernel_auth` 是旧/当前（初始引导时为受信初始根）规则和 KERNEL_COMPONENT AUTH_BINDING；`stage` 捕获它们，之后的 A0–A3 结果记录 `validated_rule_generation` / `validated_kernel_auth_ref` / `candidate_rules_active=0`。
- 候选的 `new_rules` 只是"将被安装的规则"；`check_a2` 要求传入的 contract 与捕获的旧契约一致（rule_generation/contract_hash），候选自带的更宽松契约被拒（`update.self_approval`）。
- 提交前若发现候选规则已生效（`candidate_rules_active` 为 1 或服务状态显示新规则已安装）→ 拒绝（`update.candidate_rules_active`）。
- 提交时 CAS 校验 `expected_old_rule_generation` / `expected_old_kernel_auth_ref` / `expected_old_generation` 仍等于当前；提交前旧规则/旧内核授权被替换 → 拒绝（`update.old_rules_mismatch`/`update.old_kernel_auth_mismatch`），不能用新规则给旧候选盖章。
- 候选的新内核授权/基础类型/基础检查器仅在 commit 点之后生效（commit_result.rules_effective_generation、candidate_rules_active=1）。候选不得用自身新 kernel auth 审批自身；旧/当前 kernel auth 必须可用（`old_kernel_auth_missing/mismatch`）。

**提交/旧代/回滚/释放**：

- `commit`：要求 A0|A1|A2|A3 全通过、compat 非 INCOMPATIBLE/UNDECIDABLE、A3=SUBSTANTIVE、旧规则/kernel-auth 仍为当前；原子发布新 generation + 新 rules + git commit；旧代置 RETAINED，两代不并存为 ACTIVE；结果未知 → `LV_E_NOT_READY/UNKNOWN_OUTCOME`（`update.commit_unknown`），状态 COMMITTING，查询后决定，不报成功。
- `abort`：仅 commit 前；停止/清理暂存、候选规则不生效、旧代继续 ACTIVE；commit 后 → `update.abort_after_commit`（须走 rollback/reverse commit）。
- `rollback`：commit 后；from=当前 ACTIVE，to=保留代；产生**新的 commit（reverse commit）和新的 generation**，历史只增；被替换的当前代仍保留；旧代规则在 reverse commit 后生效；不重用已失效票据。
- `release_old`：仅当活动代被证明 `can_serve_independently` 且 `responsibilities_complete`，且无 live retire hold（`update.old_release_blocked`/`update.old_refs_live`）；release 后旧代 RETIRED，历史仍在 git；旧代永不恢复写权。
- 回滚/释放都记 `lv_update_generation` 与证据；`list_generations/get_active_generation/get_evidence` 提供公共观察面。

**兼容自举（MPS-31）**：`lv_update_compat_decl`（need mechanisms mask / ABI / codec / image format / type schema / required capabilities / mode requirements / compat_manifest_ref / migration_plan_ref）对 `lv_update_current_bottom`（supported）逐项比较；`lv_update_compat_mode.compat_class` 由旧规则给出（SAME/ADDITIVE 可兼容，INCOMPATIBLE/UNDECIDABLE 不可）；结果 `failure_mask` 区分机制/ABI/codec/image format/type schema/能力/模式/清单/不可判定；`version_only_used` 恒 0，`jump_versions` 仅信息。不兼容且无任务 migration plan → INCOMPATIBLE；有显式 migration_plan_ref → MIGRATION_REQUIRED（不自动执行）；同版本不同 ABI → ABI 失败；跳版本但实际兼容 → COMPATIBLE。

**证据**：`lv_update_evidence` 每轮包含 attempt id/state、candidate/old image commit、staging path、commit ref、old/new rules_ref、rule generation、old/new kernel auth ref、A0–A3 位与逐项 `lv_update_evidence_item`、compat class、A3 class、environment、failure_reason、withdraw_reason、evidence；满足 D13 "每轮记录映像、制品、旧/当前规则与内核授权引用、A0–A3 输入/结果/证据、提交点、环境、失败/撤回原因"。

**规范哈希输入**（update.h 头注释已钉住）：A2 contract_hash = FNV1a64(canonical items sorted by item_id)；artifact_set_digest = FNV1a64(sorted (name, SHA-256))；takeover_list_digest（process.h）为完整 list；其余 rules_content_hash/declaration_digest 由声明的 codec 版本定义并记入证据。FNV-1a 64 只是完整性/追溯（非密码学）；安全决策不单靠摘要。

### 2.2 跨进程/远程面孔/控制代/重建（process.h，kplug.control + host transport）

**(a) 进程与控制代**：`lv_process_identity` = role + issuance_domain + boot_generation + pid + start_time + control_generation + instance_generation + evidence；PID 复用被 start_time/boot gen 拒绝。`lv_control_id` = realm + boot_generation + generation；`allocate_generation` 持久、单调、不复用；失败/未知不返回 generation。控制代与实例代/执行代/服务绑定代分离：重建不改实例、不重载 ProgramImage、不转移业务资源所有权、不改内核绑定。

**(b) 通道/帧/SCM_RIGHTS**：逻辑帧即 `lv_channel_frame`（channel.h），线格式 LVMPS-XF（magic 8 字节、wire version、codec、显式字段、little-endian、无 C 结构布局、无指针）；四态复用 `lv_delivery_state`。`lvmps_xproc_listen/connect/accept/send/receive/pending/close`。发送端 sender_* 由本机身份填充（不信任调用方声明）；接收端 peer 身份来自 OS 凭据+注册（`SO_PEERCRED` 等），不匹配 → `xproc.sender_mismatch`。`lv_xproc_fd_grant` 仅经 SCM_RIGHTS 显式传递 control endpoint/shared memory/shm handle/other，带 expected kind/id/generation；接收方验证，不足/多余/失败时关闭全部 fd，绝不静默截断；payload 不放 fd。接收帧/载荷借用至下次 receive/close；发送成功只表示传输已接受，不是执行。

**(c) 共享内存**：`lv_shm_grant` 含 shm_id/grant_id/generation、size/offset、permissions（READ/WRITE，从不 EXEC）、revoke_on 位（EXPIRY/OP_END/OWNER/TARGET_END/CONTROL_CHANGE）、owner_cell/target_cell、creator/descriptor_owner、target_process、authorizing op、auth_ref、expires_at、evidence；shm_create 返回 fd，shm_attach 校验收到的 fd 与 grant（缺失/过期/撤销/世代/owner/target 不符分别拒绝），shm_revoke 使 generation 失效，shm_close 释放本地映射/描述符。撤销只阻止新的 attach/使用；不能收回已读字节（文档明确），敏感数据须生命周期绑定，接收方使用前重验 grant；不得放内核指针/权限数据。

**(d) 远程面孔/最小授权证明/结果**：`lv_remote_face_spec` 绑定 face_id、realm、target instance/generation、protocol content hash、allowed op kinds、max_payload、deadline、path_class=slow（远程调用不得进热路径）。`lv_min_auth_proof`：proof_id（作为 frame.auth_ref）、auth_ref、issuer/subject、subject_process（holder-bound，必须等于 transport-derived sender）、target instance/generation、op、op_kind、mode、control_generation、policy/binding gen、issued/expires、minimal evidence（<=256B）；不是 grant/ACL/capability，不可转移/重用，不替代本地门；`verify_proof` 对 sender/frame/current state 重验并输出 `must_revalidate_gate=1`、replay 标志；receipt/core 只回执已结算的结果。`face_call` 返回 LV_OK 且 out.state 为 NOT_DELIVERED/ACCEPTED（本地校验/proof/参数错误返回非 OK 并填 NOT_DELIVERED），不阻塞等远端；EXECUTED/UNKNOWN 经 query_call/face_reply 观察。`lv_remote_result` 四态 + effect_state（0 无/1 有/2 未知）+ receipt_id（ACCEPTED/EXECUTED 才有）+ status/reason/evidence；EXECUTED 必须有回执；UNKNOWN 不得当零效果，不得盲重放，须 query/recovery/outbox；重复 op id 返回既有结果或冲突，非幂等操作绝不执行两次。`face_receive` 返回 sender+accept 决策（accepted=0 不调用门、不产生效果；accepted=1 由调用方走本地 gate 后 face_reply）；`face_reply` 只在结算后发送 EXECUTED/UNKNOWN，UNKNOWN 保留责任。

**(e) 控制端点交接（旧控制存活）**：严格阶段：prepare（旧控制仍服务；候选取得完整 takeover list，只读检查；不发布候选根）→ inner_stable（存活实例确认本地 generation/image/refs；未变化绑定不重建）→ transfer（控制端点+描述符经可验证跨进程通道移交；未确认保持旧状态）→ switch（单一原子发布新控制代；旧代命令拒绝；旧者对已交部分只读不写不释放）→ release（新者独立服务且责任完整后才释放旧引用）。abort 仅 switch 前：候选停止并撤回；若旧控制代曾被失效，须以新控制代恢复旧控制者（不复用已失效代）；switch 之后只能反向交接/新提交。任何时刻不得两个控制代都可发布有效命令。

**(f) 元进程重建（旧控制无正常回执）**：rebuild_begin 先 fence/isolate 旧控制代（旧命令拒绝；不能证明隔离则拒绝，不发布新控制）；要求完整 takeover list（`takeover_list_ref/digest`，从持久登记+存活事实取得；缺失 → `rebuild.registration_list_missing`）；new gen > old，由 allocate_generation 分配。rebuild_classify 校验每个实例：ALIVE 须有进程身份/端点/映像/代；LOST 须能重建长期材料；UNVERIFIABLE 不得发独占权；计数并记录。rebuild_recover 调 recovery.h（anchor/snapshot/bindings/registration/artifacts/pending/probes）：缺失/损坏/版本不符的绑定阻断受影响实例/操作（`control.binding_missing`/`rebuild.binding_missing`，绝不回退默认放行）；AUTH 缺失失败关闭，DISPOSAL 缺失默认并记录，MODE 不自动升级，TYPE_BINDING 缺失/不符阻断；快照/材料 mismatch 隔离并首差异；pending/外部效果仅只读探测 + 回填/责任移交，不重放；内核绑定不变（`kernel_bindings_changed=0`；试图改 → `control.kernel_binding_change`）。rebuild_publish：要求分类完成、recovery 报告；报告 ISOLATED → 拒绝发布（`rebuild.recovery_isolated`）；INCOMPLETE/BLOCKED 仅在 `ALLOW_BLOCKED_AFFECTED` 下发布且把受影响实例标 blocked（无默认放行、blocked ≠ 成功、pending 保留）；原子发布唯一新控制代，存活者接受新代并拒绝旧代；只允许实际丢失 Cell 经正常门重新取得短期授权（不能是存活实例/unverifiable；`regrant_survivor`/`duplicate_task`/`unverifiable_exclusive` 拒绝）。rebuild_finish 仅新代独立服务且责任完整时释放旧控制引用；释放失败保留清理责任，不恢复旧写权。rebuild_abort 仅 publish 前；旧控制代保持 fenced；无新控制（服务不可用，fail closed），不复活旧控制。

**(g) 命令准入**：`authorize_command` 接收 control id、endpoint、transport-derived sender、op、target/generation、auth_ref、deadline；只接受当前唯一发布控制代的匹配命令；旧代拒绝（`control.old_generation`）、未发布拒绝（`control.not_published`）、端点/身份/目标代不符拒绝；fence/switch 后 `old_command_accepts` 必须为 0。

### 2.3 Stage-0 宿主/监督/进程（host.h）

- **角色与独立性**：Stage-0 supervisor 与受监督 control process 是不同进程/OS 主体；supervisor 不解释业务目标、不发布控制代、不做业务判定；固定点/镜像选择/boot（boot.h）与内核更新（update.h）由 Stage-0/kplug 组合，不把策略放入固定点。
- **控制代唯一性**：`lvmps_host_allocate_control_generation` 委托 kplug.control 的持久单调分配器；start_control 仅允许 CONTROL_INITIAL 且无存活 control/running generation；restart_control 先 fence/terminate 旧控制并确认其不能再发命令（不能确认 → `host.old_control_unconfirmed`，不生成新控制），然后新唯一代 + CONTROL_RESTART 进程；控制进程自己通过 process.h rebuild 发布新代；supervisor 不复活临时授权、不重启存活任务。planned handover 用 CONTROL_CANDIDATE 生成候选控制进程（旧控制仍活）。
- **进程生成/隔离**：`lv_process_spawn` 显式 argv/envp/cwd（无 shell、无隐式继承）、image_commit+artifact_name/path+artifact_digest、instance_generation、control id/fd、stdio fds、deployment、max_restarts。host 校验 operator anchor + deployment、验证 artifact、施加 OS 权限/资源入口（来自 deployment，trust.h），构建 `lv_isolation_applied` 实际值，调 `lvmps_deployment_check` 必须 ADMIT；REFUSE 则终止子进程、不产生 RUNNING 记录并返回明确错误；无静默降级。所有部署记录/OS 权限要求/实际应用情况进入 process_record/admission 证据。
- **生命周期**：wait（supervisor 阻塞路径，非热路径；timeout → host.wait_timeout 保留跟踪）；terminate（identity 校验，PID 复用拒绝；timeout 保留清理责任）；stop 先停接新、按界终止、记录结果（未结责任留 recovery/outbox，不静默完成）；close 不隐式杀死/不谎报完成。worker 失败交隔离/恢复/资源所有者，不盲目以原权利重启。Stage-0 自身崩溃由 OS/部署重启，重新引导固定点+受信初始根；旧控制代无效、临时授权不复活。
- **admit**：`lvmps_host_admit` 用 host 的 operator anchor + trust.h 做准入，返回 ADMIT/REFUSE decision。

### 2.4 信任/隔离/部署（trust.h）

- **两轴独立**：`mode_axis`（lv_mode）与 `trust_class/isolation_form` 分离；不因 non-restricted 推定可信/隔离，不因 restricted 推定隔离；decision 的 `trust_inferred_from_mode/signature/language/origin` 恒 0。
- **信任锚**：`lv_trust_anchor` 为 operator/deployment 声明（kind/id/operator/key_ref/policy_ref/scope/可选 fingerprint/有效期/证据）；本层不解析 key、不验证签名，仅做形状/一致性校验；`operator_anchor` 由 host/update 配置显式传入，candidate 的 record/anchor 永不作为权威；anchor 不匹配 → REFUSE（`deploy.trust_anchor_mismatch`）。
- **部署记录**：`lv_deployment_record` 含 image/commit+artifacts（非空）、manifest_root/signature_ref（release 必需）、mode_axis、trust_class、isolation_form、language、bridge_ref（非 C 必需）、signature_policy、failure_policy、failure_conditions、verification_responsibility、os_permissions（INDEPENDENT/ISOLATED 必需）、resource_entries（untrusted 必需）、external_deps、evidence、verification_evidence；dev 强制无签名（signature_policy NONE、无 release manifest），release 强制签名引用且 policy 非 NONE；签名是引用，不是信任。
- **最小 OS 权限/实际资源入口**：`lv_os_permission_profile`（uid/gid/euid/egid、flags: NO_NEW_PRIVS/DROP_CAPS/SECCOMP/READ_ONLY_ROOT/NO_NETWORK、capability_mask、seccomp_profile_ref+digest、namespace_mask、read_only_paths）；`lv_resource_entry_decl`（cgroup CPU/MEM/PIDS/IO、rlimit、fd table、other；REQUIRED/ENFORCED_BY_OWNER）。`lv_isolation_applied` 由 host 按实际 OS 施加结果填（form、applied_os_flags、namespace、capabilities、applied_resource_entries、observed_only、seccomp/no_new_privs 实际值、evidence）。
- **派生要求与判定**：`lvmps_deployment_requirements`：trusted → min form 可 SAME_PROCESS；untrusted → min form INDEPENDENT_PROCESS、require_actual_enforcement=1、required_resource_entries>=1；`lvmps_deployment_check(record, operator_anchor, actual, decision)`：未达隔离形态/OS 权限/实际资源入口/observed_only → REFUSE（isolation_required/os_permissions/resource_entry/observation_only 等）；untrusted + same/managed 且 mode_axis=UNRESTRICTED（以非受限替代隔离）→ 同时记 `deploy.mode_trust_conflation`；required signature verification 且无 verification_evidence → `deploy.signature_not_verified`；OS 机制不可用 → `deploy.unsatisfiable`（具体不可满足项，不静默降级）；decision 的 status/reason 映射到闭集错误/原因；REFUSE 必须拒绝装载。
- **外部依赖**：`lv_external_dependency_decl`（LINUX_ISOLATION/CLOCK/STORAGE_MEDIUM/STRUCTURE_REPO/LANGUAGE_RUNTIME/CIC_KERNEL/GIT/SIGNING_RELEASE/OTHER + status ASSUMED/REALIZED/VIOLATED + identity/version/contract/evidence），与 MPS-18 登记对齐；部署记录带 external_deps 数组。

## 3 错误映射摘要

closed lv_err（0/10/11/12/20–23/30–32/40–43/50/51/255）与 lv_reason 闭集不扩；新操作用 `(status, reason, diag.detail)` 三元组；全部 token 宏化在对应头。仅按既有约定在 binding 相关失败转发 `LV_E_CONSTRAINT_CHANGED`（如 binding.generation / 版本/phase CAS）。完整表见各头注释；摘要：

- **trust.h**：`deploy.args`（E_INTERNAL）；`deploy.trust_anchor/operator/image/artifacts/mode_axis/trust_class/isolation_form/language/bridge/signature_responsibility/failure_policy/external_dep/evidence`（E_TYPE_MISMATCH/MISSING_COVERAGE）；`deploy.isolation_required/os_permissions/resource_entry/resource_not_enforced/observation_not_enforcement`（E_OUT_OF_SCOPE/MODE_VIOLATION）；`deploy.trust_anchor_mismatch/anchor_expired`、`deploy.signature_not_verified`（E_OUT_OF_SCOPE/OWNER_MISMATCH 或 E_NOT_READY/AUTH_MISSING）；`deploy.unsatisfiable`（E_OUT_OF_SCOPE/MISSING_COVERAGE）。
- **update.h**：`update.args/capacity`；`update.old_rules_missing/mismatch`、`old_kernel_auth_missing/mismatch`（E_NOT_READY/AUTH_MISSING 或 CONSTRAINT_CHANGED）；`update.self_approval/candidate_rules_active`（E_OUT_OF_SCOPE/OWNER_MISMATCH）；`update.deployment_refused`（E_OUT_OF_SCOPE/MODE_VIOLATION 或 MISSING_COVERAGE）；`update.compat_*`（E_TYPE_MISMATCH/VERSION_MISMATCH；机制/能力/模式/清单）；`update.a0/a1/a2/a3`、`a1_budget`、`a2_item`、`a2_missing`、`a3_copy`、`a3_version_only`、`a3_mismatch`、`a3_undecidable`、`check_order`（E_NOT_READY/UNJUDGED/OUT_OF_SCOPE/BUDGET_EXHAUSTED）；`update.commit_unknown`（E_NOT_READY/UNKNOWN_OUTCOME）；`update.abort_after_commit`、`old_release_blocked`、`old_refs_live`（E_NOT_READY）；`update.rollback`；`update.durability/record_missing/unknown`。
- **process.h**：`process.args`；`xproc.args/capacity/wire/version/codec/malformed/payload/peer/sender_mismatch/deadline/fd/fd_capacity/io/closed/delivery/unknown`；`proof.args/unknown/expired/revoked/replay/subject_mismatch/process_mismatch/target_mismatch/generation_mismatch/policy_stale/binding_stale/unauthorized/capacity`；`face.args/unknown/unavailable/op_denied/target_mismatch/deadline/duplicate/conflict/capacity`；`shm.args/missing/permission/expired/revoked/generation/owner_mismatch/target_mismatch/capacity`；`control.args/capacity/not_ready/not_published/two_active/old_generation/endpoint_mismatch/identity_mismatch/handover_phase/handover_unconfirmed/release_blocked/binding_missing/kernel_binding_change/unknown/durability`；`rebuild.args/old_alive/old_not_isolated/phase/evidence/instance_mismatch/duplicate_task/regrant_survivor/unverifiable_exclusive/registration_missing/registration_list_missing/artifact_mismatch/recovery_blocked/recovery_isolated/recovery_incomplete/binding_missing/release_blocked/publish`。
- **host.h**：`host.args/capacity/not_ready/stopping/deployment_refused/operator_anchor/artifact/isolation_required/isolation_insufficient/isolation_not_applied/isolation_unavailable/control_unavailable/control_gen/control_running/control_not_running/old_control_unconfirmed/spawn_failed/process_unknown/pid_reuse/process_role/wait_timeout/stop_timeout/terminate`；trust.h `deploy.*` 透传。

## 4 对接清单

| 对接方 | 接口/文件 | 约定 | 状态 |
|---|---|---|---|
| 固定点通道 | kernel/channel.h `lv_channel_frame`/`lv_delivery_state` | 跨进程逻辑帧复用同一帧契约；线编码 LVMPS-XF 不传 C 布局/指针；四态原值保持（0..3） | 头已对齐；实现待 M6c/M8 |
| M0 boot/Stage-0 | kernel/boot.h、image.h `lv_program_image`/`lv_boot_config`/`LV_BOOT_CHECK_*` | update 的 A0/A1 用 M0 image/boot 记录；不改 M0 规则；boot_update 是 LV_INIT_BOOT_UPDATE 保留目录项（实现期 available=1、ops_symbol=LVMPS_UPDATE_OPS_SYMBOL，在 7 项必需初材之后装载） | 头已对齐 |
| 制品/发布 | kernel/artifact.h `lv_artifact_ops` | A0 用 verify_image_artifacts/verify_release；仅形状/摘要校验；底层不验签，trust.h 记录 policy owner 责任 | 头已对齐 |
| 存储/绑定 | kernel/store.h、kernel/binding.h、kernel/image.h | update 记录/代/证据持久化到 store；active_kernel_auth 是 KERNEL_COMPONENT AUTH_BINDING；commit 用 CAS 旧规则/旧 kernel auth；旧材料 release 受 retire hold 阻止 | 头已对齐 |
| 恢复 | kernel/recovery.h `lv_recovery_ops`/`lv_recovery*_report`/`lv_recovery_instance`/`lv_pending_item` | process.h 的 rebuild 直接使用 recovery 的 ALIVE/LOST/UNVERIFIABLE 与报告；先决条件（旧写者隔离、new>old、isolation evidence）由 control 提供；recovery 不执行原操作/不授权/不改内核绑定 | 头已对齐 |
| retire/引用保护 | kernel/retire.h `lv_retire_guard_ops` | 不新增 retire target kind（不改冻结 retire.h）；update 的旧 kernel auth/base types/base checkers 在 live hold 未释放前不得 release（update.old_refs_live）；control 的 provider/plugin holds 不因重建被 control 释放 | 头已对齐 |
| 授权/模式/协议 | kernel/auth.h、modes.h、protocol.h | update 走内核 gate + 内核授权；mode 轴与 trust/isolation 独立；protocol.h `install_meta` 的 A0–A3 位/证据由本契约旧规则产生；候选不能自批；元协议控制代与 process.h 控制代相关但不等同（meta install_meta 是控制器替换，process.h 控制代是进程治理） | 头已对齐；实现接线 M6c |
| 交接/生命周期/槽位 | kernel/handover.h、lifecycle.h、slots.h | 控制代交接不替代槽位交接；不转移业务资源所有权；不重启存活任务；控制代/实例代/执行代/服务代分别记账 | 头已对齐；不 include/drive M3 头 |
| 元装载/初始材料 | kernel/initial.h、meta.h | kplug.boot_update/kplug.control 为内核 C 插件（非固定点、非用户可替换）；初材/用户插件 ABI 不变 | 头已对齐 |
| host/trust | host.h、trust.h、update.h、process.h | Stage-0 组合 boot/update/control/recovery；host 用 operator anchor 与 actual isolation 做准入；不可信无隔离拒绝；Stage-0 崩溃重新引导 | 头已对齐 |
| 外部依赖登记 | 部署记录 external_deps；MPS-18 | LINUX_ISOLATION/CLOCK/STORAGE_MEDIUM/STRUCTURE_REPO/LANGUAGE_RUNTIME/CIC_KERNEL/GIT/SIGNING_RELEASE/OTHER + status | 头已支持；真实登记/证据后续 |

## 5 待 lead 审核/裁定事项（建议默认）

| 编号 | 事项 | 建议/当前契约 | 影响 |
|---|---|---|---|
| D-1 | 新增 4 头，公共头 48→52；README/harness/check-headers required/contract_check/入口矩阵/契约变更登记（建议 L0-16） | 接受 4 新头；本任务未改 README/harness/Makefile/scripts，待 lead 统一整合；`check-headers.sh` 当前 required 仍 48，但已自动逐个编译 52 头并 PASS | 文档/检查一致性 |
| D-2 | A2 可检查契约的钉住位置 | 接受 `update.h` 的 A2 kinds/items/candidate product/逐项结果与 canonical contract_hash 作为 P-013 候选/实现契约；若要求并入 D13 或 P-013 正文，另走提案文本更新（不改 D13） | MPS-19/31 A2 验收口径 |
| D-3 | 服务/符号归属 | `kplug.boot_update` → `lvmps_boot_update_ops_v1`；`kplug.control` → `lvmps_control_ops_v1`；`lvmps_xproc_*` 为 host transport supply；`lvmps_host_*`、`lvmps_deployment_*`、`lvmps_trust_anchor_validate` 为 Stage-0/host 直接 API；不新增固定点/kplug、不改用户 ABI | 实现接线/构建符号 |
| D-4 | A3 判定 | 逐字节复制 = IDENTICAL 拒绝；仅版本字符串/元数据差异 = VERSION_ONLY 拒绝；仅在旧规则声明的允许实质面上有可核验差异 = SUBSTANTIVE 通过；额外候选 observation 不计；旧产物必须 verified 且匹配保留旧代；合法对照/单点变异属验证证据 | MPS-19 负例/正例 |
| D-5 | 提交后回滚与旧代释放 | commit 后禁止 abort；rollback/forward 产生新的 reverse commit + 新 generation，历史不改写；旧代在新代独立服务+责任完整+无 live retire hold 后才可 release；旧代 RETIRED 后历史保留、不再写 | MPS-19/31/49 |
| D-6 | 旧/当前规则与 kernel auth 的捕获/CAS | 在 stage 时从活动代/初始根捕获到 attempt；A2 contract 与捕获一致；commit 以 CAS 校验旧 rule generation/kernel auth ref/旧 generation；候选 new_rules 仅作待安装输入；`candidate_rules_active=0` 至 commit | 禁止自证/旧规则授权 |
| D-7 | 控制代分配与 host 监督边界 | kplug.control `allocate_generation` 持久单调分配（host 委托）；host 管监督/生成/终止；control 自己 publish/rebuild；restart_control 先隔离旧控制（不能确认则不生成新控制）；planned handover 用 candidate 控制进程；Stage-0 不发布控制代 | MPS-12/48 |
| D-8 | 重建发布与 recovery 报告 | recovery ISOLATED → 不发布；COMPLETE → 发布；INCOMPLETE/BLOCKED → 仅 `ALLOW_BLOCKED_AFFECTED` 可发布并把受影响实例标 blocked（无默认放行，blocked ≠ 完成）；`kernel_bindings_changed=0`；abort 仅 publish 前且不复活旧控制；finish 仅在独立服务+责任完整后释放旧引用 | MPS-12/48/54 |
| D-9 | takeover list 完整性 | 以 `takeover_list_ref/digest` 绑定从持久登记+存活事实取得的完整清单；缺失/不一致拒绝；canonical digest 规则见 update.h 注释（实现版本化注册 codec） | 防候选根半发布 |
| D-10 | 信任锚/签名责任/隔离 | operator anchor 由 host/update 外部传入；candidate 自带 anchor/record 永不作为权威；底层不验签、恒 `lower_layer_signature_verified=0`；验证责任与证据显式；untrusted 必须 independent/isolated + 最小 OS 权限 + actually enforced 资源入口；observed_only 拒绝；mode 与 trust/isolation 独立；失败默认拒绝；不静默降级 | MPS-29/49/51/U4 |
| D-11 | retire 对接 | 不新增/不改 retire target 类型；旧 kernel auth/base types/checkers 的 release 受 live hold 阻止（`update.old_refs_live`）；重建不丢弃不属于 control 的 provider/plugin holds | MPS-45/47 交叉 |
| D-12 | 远程结果/证明/共享内存语义 | face_call 记录 NOT_DELIVERED/ACCEPTED 并返回 LV_OK；EXECUTED 必须回执；UNKNOWN 保留责任、不盲重放、经 recovery/outbox；proof 为单操作/期限绑定、holder-bound、不替代本地门；shm 授权含权限/所有者/撤销条件，撤销不收回已读字节；无裸指针 | MPS-12/15/48/54 交叉 |
| D-13 | 验证与实现分工 | 建议实现分 update、control/host、trust/deploy 三个 lane（或合并两 lane）；verifier 按 T5 MPS-12/19/31/48/49/51 建独立探针（A0–A3/A2/A3 复制对照、旧规则/旧 kernel auth、真实多进程/控制代 SIGKILL、SCM_RIGHTS/shm、隔离实际执行）；本任务不写实现/桩 | 后续排期 |

## 6 未覆盖/未完成（显式保留）

1. **无实现/无桩**：4 头仅声明与契约；`lvmps_boot_update_*`、`lvmps_control_*`、`lvmps_xproc_*`、`lvmps_host_*`、`lvmps_deployment_*` 等均未实现；本任务不宣称任何 MPS/G 门通过。
2. **未执行真实机制**：未运行 A0–A3 真实检查/候选暂存/旧代保留/回滚/释放；未做真实多进程、Unix socket、SCM_RIGHTS、共享内存、控制代交接/SIGKILL 重建、ALIVE/LOST/UNVERIFIABLE 分类、实际 OS 隔离（seccomp/cgroup/namespace/uid/gid）；未验证签名（底层不验签为设计；真实发布签名/信任锚 U4 由用户/外部提供）；未做真实 GitHub Releases/可复现构建；未做性能/热路径测量。
3. **未运行构建/测试**：未运行 `make v111-check/v111-test/v111-plugins/v111-harness`、legacy 309、lock-test、v111 探针（本任务只做公共头/契约；且写区不允许改动实现/Makefile/scripts）；未做 M0–M7 回归；旧 309 不计入。
4. **未更新文档/检查**：README（include/lvmps/README.md）、tests/v111/harness（required/contract_check/README）、tests/v111/README、scripts/README、docs 索引、P-013/register 未改（写区限制）；待 lead/m0-contract 按 D-1 统一整合；本报告 §5 的 D-1..D-13 待 lead 裁定。
5. **留给实现版本化的细节**：实例登记/pending 账本 codec（沿用 M6b D-3）；xproc wire 的精确字段布局/序列化 codec（已定 magic/version/无指针/边界原则，具体字节布局由实现版本化并在报告登记）；proof/verification evidence 的精确规范字节；takeover list 持久登记 codec；retire hold 与 control 的精确接线；A1 自检的 staging 启动器集成（boot.h/loader）；这些不改变本契约的不变量/错误/语义，若需公共 ABI 细节追加走显式契约变更。
6. **语义边界/残余**：shared memory 撤销不收回已读字节；远程结果 UNKNOWN 需外部对账；A2/A3 的“实质差异”判定依赖旧规则声明的观察面与证据质量，不能证明行为正确性；类型/检查/授权仍承担各自边界；隔离/OS 机制可用性依环境，不可用时拒绝而非降级；不保证跨机器分布式一致性。
7. **未冻结/未提交**：状态为待 lead 审核；未执行 commit/push/reset/checkout；写区外文件未改（见 §7 未改动核对）。

## 7 自测与证据（WSL Ubuntu，2026-12-19）

环境：WSL2 Ubuntu 22.04（Linux 6.18.33.2-microsoft-standard-WSL2），cc GCC 11.4.0；仓库 /mnt/c/Users/xingg/Desktop/lv-MPS；`git rev-parse HEAD` = e1f1a39dc7b5057e27a200eda804ed88c39ea408（工作树 dirty/未提交；include/ 整体为其他 lane 的未跟踪新树，本代理只新增 4 头）；独立编译均在 /var/tmp/Windows 临时目录（C:/Users/xingg/AppData/Local/Temp 下 m6c-*.c/.sh，未入库）。

| # | 命令 | 结果 |
|---:|---|---|
| 1 | `cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only -x c include/lvmps/kernel/<h>`（trust/update/process/host） | 4 头全部 OK（RC=0，无警告） |
| 2 | 组合编译 `#include <lvmps/kernel/{host,update,process,trust}.h>`（含互相包含/顺序） | COMBINED_OK；运行 RC=0 |
| 3 | ad hoc selftest（未入库；m6c-selftest.c） | `M6C CONTRACT SELFTEST: PASS`（RC=0）；静态断言：ABI 1.0/错误码闭集值/A0–A3 位/API 版本/状态值/A3 类/compat 类/delivery 状态/角色/trust/isolation/recovery liveness 兼容/decision/gen 状态/control phase/txn/host/process 状态/边界；运行期检查符号与 40+ token 字符串、掩码保留位；打印结构大小（见下） |
| 4 | `bash scripts/check-ascii.sh` | RC=0：`OK ascii: 160 files`（含 4 新头；公共头全 ASCII/LF） |
| 5 | `bash tests/v111/harness/check-headers.sh` | RC=0：`[headers] PASS: 52 public headers compile standalone (C17, -Werror); required set (48) present; user/kernel surface separated`（required 仍 48；新头由遍历自动编译通过） |
| 6 | `sha256sum` + `wc -l` | 见下表；4 头 3458 行 |

**最终头指纹（自测时点）**：

| 文件 | 行数 | SHA-256 |
|---|---:|---|
| include/lvmps/kernel/trust.h | 596 | 720963026329a59c2632ca6832d58b8bfedd442845a1078f8810846b4146ba4c |
| include/lvmps/kernel/update.h | 1219 | 4a0e35f267305e6eaad129b9283b478ba8df46aac31ea75a7d26614bee24002a |
| include/lvmps/kernel/process.h | 1205 | 4f1fa42da694ae1b30c14ec82b9687f2479decfd48ae9eadc3d1a824c4722fcd |
| include/lvmps/kernel/host.h | 438 | 2c95d79104506e4186a169a671d4c8000c458ce090ff3d8d2fb046e682d96145 |

注：上表 SHA 为写入本报告前的最终头（本报告自身不改头）；若 lead 后续对头做契约变更，须重算并登记。

**selftest 结构大小（cc GCC 11.4.0 x86_64，仅 ABI 形状观察，不是冻结布局）**：

- update: rule_ref=88、a2_item=128、a2_contract=80、product=120、a3_surface=128、a3_basis=112、compat_decl=136、compat_result=128、generation=248、candidate=176、attempt=248、check_result=224、commit_result=144、evidence=216、config=128、update_ops=144。
- process: process_identity=104、control_id=24、fd_grant=80、proof=336、face_spec=144、remote_result=168、shm_grant=320、control_instance=256、control_step=616、control_txn=600、control_record=328、control_ops=280；xproc_channel 为不透明指针（8）。
- trust: anchor=176、os_perm=160、resource_entry=80、external_dep=48、deployment=288、requirements=40、applied=152、decision=112。
- host: host_config=144、process_spawn=240、process_record=456、process_exit=208、host_status=584。

**未改动核对**：只新增 4 个 include/lvmps/kernel 头与 `audit/implementation/v111-m6c-contract-report.md`；未改 README/harness/Makefile/scripts、旧树、external、D13/提案、既有公共头；未 commit/push/reset/checkout。git status 中 include/ 与其他 lane 文件仍为未跟踪/修改，不能据整体 status 判断归属；本代理写区外未动。

## 8 协调记录

- **lead**：task-59 已 claim（owner m6c-contract，rev 2，in_progress）；已读 AGENTS.md、P-013、M3/M4/M6b/M7 出口评审、M6a/M6b 契约评审、架构报告 §3/§5/§10/§13/§15/§18/§20、T5 MPS-12/19/29/31/48/49/51、冻结头；按写区只落 4 头 + 本报告；完成后通知 lead 并请求冻结/裁定，随后 claim/complete task-59（本报告落盘后执行）。
- **既有 lane**：未改任何既有头/实现；对接面已在 §4 登记；update.h 引入 retire.h/binding.h/auth.h 等仅为类型/契约对接，不反向改其头；process.h 通过 recovery.h 复用实例分类与 pending 记录，不重定义 M6b 类型。
- **M6c 后续实现/验证 lane**：按 §5 D-13 分工；实现前先确认 lead 对 D-1..D-12 的裁定；任何公共 ABI 追加走显式契约变更并通知相关 lane。

## 9 后续步骤（建议）

1. lead 审核 4 头与报告，裁定 §5 D-1..D-12；如接受则统一更新 README（52 头/L0-16）、check-headers required、contract_check 静态断言/符号、tests/harness/scripts 文档；本代理保持停写。
2. 冻结后实现：先 update 的 A0–A3/A2/A3/兼容/提交/回滚/释放与 kplug.boot_update 包装；同时 host/trust 的部署校验、进程生成/实际隔离；再 process/control 的 xproc/SCM_RIGHTS/shm/proof/face/handover/rebuild 与 kplug.control 包装；按 M3/M4/M6b 现有接口接线（recovery/binding/retire/artifacts/store）。
3. 独立 verifier：按 T5 MPS-12/19/29/31/48/49/51 建黑盒/故障注入探针（旧规则/旧 kernel auth、自制候选复制/仅改版本、A2 缺项、A3 单点变异；SIGKILL 旧控制进程、三条 liveness、旧命令拒绝、只对 LOST 重授、绑定缺失/损坏阻断、pending 不重放；SCM_RIGHTS/shm 权限/撤销；不可信无隔离拒绝、observed_only 拒绝、实际 OS 隔离证据；签名责任/不验签；MPS-18 外部依赖状态），不依赖实现预期表/旧 309。
4. 全量 M9 时与 M8 的隔离/性能/真实多进程集成；U2/U3/U4（GitHub Releases/断电/真实验签与信任锚）登记用户/外部证据；最终统一审核后由 lead 决定提交，本代理不提交。

## 10 lead 审核裁定补记（2026-12-19，审核后；仅文档更新，公共头停写）

lead 审核通过 4 头与契约并冻结；评审文件：`audit/implementation/v111-m6c-contract-review.md`。裁定接受报告 §5 D-1..D-13 的建议默认：

- **D-1**：新头 4（48→52）；README/harness required/contract_check/入口矩阵/L0-16 由 lead 另派 m0-contract 统一整合；本任务未改、不冒充已完成。
- **D-2**：A2 可检查契约（MANIFEST/TYPE_PROTOCOL/BUDGET/BEHAVIOR/INSTALL/CUSTOM + canonical contract_hash）作为实现契约/P-013 候选；候选 product 仅作被验证输入。
- **D-3**：`kplug.boot_update`/`kplug.control` 为内核插件（`lvmps_boot_update_ops_v1`/`lvmps_control_ops_v1`）；host/xproc/trust 为直接 API；不新增固定点。
- **D-4**：A3 拒绝 IDENTICAL/VERSION_ONLY；仅声明且可核验的实质观察面差异通过。
- **D-5**：rollback = 新 reverse commit + 新代；旧代 release 需独立服务 + 责任完整 + 无 live retire hold；不删历史。
- **D-6**：旧/当前规则与旧/当前 kernel-auth 捕获；候选新规则/新 auth 在 commit 前不生效；commit CAS。
- **D-7**：控制代持久唯一；Stage-0 监督独立于控制进程；无法确认旧控制终止不得生成新控制。
- **D-8**：重建报告 ISOLATED 不发布；INCOMPLETE/BLOCKED 仅 `ALLOW_BLOCKED_AFFECTED` 且受影响 blocked；pending 只读探测不重放。
- **D-9**：takeover list 完整性（list_ref/digest）；未证明完整不得接权。
- **D-10**：信任锚/签名责任/隔离部署两轴独立；底层不验签（`lower_layer_signature_verified=0`）；untrusted 必须独立进程 + 最小 OS 权限 + 实际 enforced 资源入口。
- **D-11**：不改 retire.h；live retire hold 阻止旧材料 release；与 M3/M6b retirement 对接。
- **D-12**：远程四态（发送≠执行、UNKNOWN≠零效果）；最小授权证明不替代本地 gate；共享内存权限/所有者/撤销/世代；SCM_RIGHTS fd 授权。
- **D-13**：实现/验证分工：M6c 实现 lane（boot_update/control/host/xproc/trust）与独立 M6c verifier；MPS-12/19/31/48/49/51 以 M6c 切片记，不关闭整项/G 门；M6c 实现/验证在 M5/M6a 收尾后或并行排期。

**后续**：统一整合 52 头（m0-contract 另派任务）；真实多进程/socket/SCM_RIGHTS/shm/隔离/签名需实现与独立证据；本文件与全部 M6c 证据未提交，最终统一审核后由 lead 决定提交。**公共头停写；task-59 已 complete（rev 3）。**

# lv-MPS M10.C 契约与公共头报告（C1–C6：gate-origin 全字段故障、assembly stage 8/9、第二合法 registry、A1 真实候选执行、五维所有权、kplug 清单）

| 项 | 内容 |
|---|---|
| 任务 | task-75：M10.C 契约/公共头子代理（owner m10-contract） |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | **待 lead 审核/冻结**；公共头已落盘并通过 ad hoc 头自检；本代理未冻结、未写实现、未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11（§5.3/5.4/6.7/8.1/8.2/9.5/12.5/14/19.2/附录 C）；P-013（D1/D2/D3/D5/D7/D8/D9）；M9 REV 1.0（final-acceptance-report / mps-evidence-detail / evidence-matrix）；`v111-m10-gap-plan.md` §4 C1–C9、§7 WP-06..15；`v111-m10-decisions.md`（lead 裁定 C1–C6）；M1/M2/M3/M4/M6a/M6b/M6c 既有公共头与实现；T5 `v111-verification-plan.md` §3.0 内核插件清单 |
| 写区 | `include/lvmps/kernel/{fault,gate,assembly,update,ownership,initial,type}.h` + 本报告；`binding.h` 未改（无需追加）；未改其他公共头、实现、tests、README、harness、Makefile、scripts、旧树、`external/`、D13/提案 |
| 实现边界 | 本任务**只定稿 M10 Wave 1 公共 ABI 与契约**；不写实现/桩/测试；不关闭任何 MPS 整项或 G 门；C8/U1–U10 未裁定项不在本任务处理 |

## 0 结论摘要

1. **C1（fault.h + gate.h，追加）**：定义 `lv_fault_observer`（`LVMPS_FAULT_OBSERVER_API_VERSION=1`，`observe(ctx, const lv_fault_fact*, lv_diag*)`），由 `lv_gate_config.fault_observer` 在 gate 创建时一次配置、不可由用户插件删除/替换/抑制、无 setter/remove API。gate 在拒绝（phase BLOCKED）与 UNKNOWN 结算（phase UNKNOWN）的失败路径上构造全字段 `lv_fault_fact`（门锁外、栈上、有界）交给 observer；observer LV_OK 时不另写最小记录（一事件一权威全字段事实）；observer 缺失/失败时写 M0 最小记录并显式置 `LV_FAULT_FLAG_MINIMAL_PROJECTION`（M0 flags bit 3，新增），diag 置 `LV_DIAG_FLAG_FALLBACK_USED`；最小记录也写失败才置 `LV_DIAG_FLAG_FAULT_UNRECORDED`；成功热路径零额外成本。`lv_gate_config`/`lv_gate_stats` 仅尾部追加字段；M0 `lv_fault_record`/五函数布局与语义保持。
2. **C2（assembly.h，追加）**：新增五维验证模型 `lv_assembly_verify_item/report`、`lv_assembly_verifier`（`LVMPS_ASSEMBLY_VERIFIER_API_VERSION=1`）与 ops `verify_admission`/`get_verification`。stage 8 对每个 admission 做真实深层核验（TYPE/AUTH/DISPOSAL/MODE/CONSTRAINT），具名 state/status/reason/diag，报告落服务存储可查询（失败后仍可读）；gate tuple 使用真实观测版本，`auth_version` 不再合成常量 1（admission 值 0=采用真实观测版本，非 0=必须相等）；缺失/损坏/过期/撤销/版本不符/不可用失败关闭并反向撤回、旧版本保留。stage 9 改为**全量就绪才发布**（先检查所有 entry；任一未就绪则零发布并具名失败/撤回）。旧声明/字段不变，仅追加。
3. **C3（kernel/type.h，追加；`LVMPS_TYPE_SYSTEM_API_VERSION` 2→3，保留 M2 常量）**：新增受治理第二合法 registry 构造入口 `register_derived_type`（复用已注册父类型规范 CIC model bytes 派生新 USER 类型版本，走与 `register_type` 相同的 CIC 判定/根/闭包/内容哈希/视图编译，不暴露模型编码器、不信任调用方模型字节），以及首差异观察入口 `compare_snapshot` 与纯函数 `lvmps_type_snapshot_first_diff` + `lv_type_snapshot_diff`（equal/kind/first_diff_offset/hashes）。`binding.h` 不需要追加。
4. **C4（update.h，追加；`LVMPS_UPDATE_API_VERSION` 1→2，保留 V1 常量）**：A1 扩展真实执行上下文 `lv_update_a1_exec_context`（真实 `lv_plugin_loader`/`lv_cell_core`/`lv_handle_table`/`lv_gate`/`lv_fault_log`、隔离执行器 `lv_update_a1_exec_ops{launch,stop}`、staging 实际隔离与候选 entry artifact/path/symbol）与执行记录 `lv_update_a1_exec_record`；`lv_update_a1_request`/`lv_update_check_result` 仅尾部追加字段（a1_started/a1_state/isolation/cleanup/launch_id/load_id/cell/depth/elapsed/plugins_loaded）。legacy 无上下文请求 fail closed（`update.a1`），候选规则始终 `candidate_rules_active=0`，超预算/失败/未知/清理失败均不提交且旧代保留。
5. **C5（新增 `include/lvmps/kernel/ownership.h`，684 行）**：`LVMPS_OWNERSHIP_API_VERSION=1`、`LVMPS_OWNERSHIP_OPS_SYMBOL="lvmps_ownership_ops_v1"`（kplug.resource）。定义五维所有权（复用 `LV_OWNERSHIP_DIM_*`：资源/效果/生命周期/定义/域治理）、每对象每维唯一所有者记录、带 `ownership_generation` 的代际、`acquire/derive/transfer_begin/transfer_confirm/end/check_write`、义务 `obligation_add/obligation_resolve`、`get/list/get_transfer/list_transfers/list_obligations/stats`、`open/close`。转移须接收者确认且全部未决义务结清或显式移交；未知效果保留责任不可丢弃；END 三选一 RELEASE/TRANSFER/POOL；旧主在 confirm 生效后即时失权（generation/身份校验失败）；持久化失败/未知不报完成。
6. **C6（initial.h，追加）**：扩展 `lv_initial_material_id` 追加 9..25（protocol_system/lifecycle/slots_handover/deps/control/effects/outbox/faults/store/recovery/artifact/diag/bridge/bridge_python/resource/scheduler/verify_hooks）；新增内核插件清单 API `lvmps_kernel_plugin_manifest`、装载快照 `lvmps_kernel_plugin_loaded_snapshot`、清单=装载核对 `lvmps_kernel_plugin_manifest_check`（`LVMPS_KPLUG_MANIFEST_API_VERSION=1`）。T5 §3.0 全清单入声明；effects/outbox/faults/store/recovery/artifact/diag/bridge/bridge_python 为 REQUIRED|AVAILABLE；resource/scheduler 仅声明（无 REQUIRED，随 WP-10/后续）；verify_hooks 为 OPTIONAL；M1 `lv_initial_catalog`/7 项必需组语义不变。
7. **自测**：WSL2 Ubuntu 22.04、GCC 11.4.0 下 8 个目标头逐个 `cc -std=c17 ... -Werror -fsyntax-only` 全 PASS；组合 include + 运行期 selftest `M10 CONTRACT SELFTEST: PASS`（结构尺寸/静态断言/token 字符串/符号）；`scripts/check-ascii.sh` RC=0（186 files）；`tests/v111/harness/check-headers.sh` RC=0（53 public headers standalone，required set 52 present，user/kernel separated）；受影响既有实现源 13 个文件 `-fsyntax-only` 全部通过。
8. **需 lead 整合/裁定（§6）**：新头 53 个→`check-headers` required 集合/README/contract_check/L0 登记需由 lead 另派整合；`tests/v111/harness/contract_check.c` 中 `LVMPS_UPDATE_API_VERSION==1`、`LVMPS_TYPE_SYSTEM_API_VERSION==2` 的静态断言需随本契约更新为 2/3；以及 C2/C3/C4/C5/C6 的设计默认项（D-1..D-10）待审核确认。

## 1 交付物与头清单

| 文件 | 变更 | 行数（前→后） | +/- 行 | 符号/版本 | 关键内容 |
|---|---|---:|---:|---|---|
| `include/lvmps/kernel/fault.h` | 追加（M0 布局/值保持） | 681→806 | +126/-1 | `LVMPS_FAULT_OBSERVER_API_VERSION=1`；`lv_fault_observer`；`LV_FAULT_FLAG_MINIMAL_PROJECTION=1<<3` | 观察者桥接契约、全字段 gate 字段口径、显式最小回退与 MINIMAL_PROJECTION 标记；`RESERVED_MASK` 从 ~7u 扩为 ~15u（仅纳入新 bit 3；原低 3 位值不变） |
| `include/lvmps/kernel/gate.h` | 追加 | 312→359 | +48/-1 | 沿用 `LVMPS_GATE_HOOK_API_VERSION=1` | `lv_gate_config.fault_observer`、`lv_gate_stats` 四个故障投递计数、观察者校验与 C1 语义 |
| `include/lvmps/kernel/assembly.h` | 追加 | 495→731 | +243/-8 | `LVMPS_ASSEMBLY_API_VERSION=1`；`LVMPS_ASSEMBLY_VERIFIER_API_VERSION=1`；`LVMPS_ASSEMBLY_VERIFY_DIM_COUNT=5` | 五维验证 item/report/verifier；ops `verify_admission`/`get_verification`；config 追加 `verifier`；admission 注释更新；stage 8/9 契约 |
| `include/lvmps/kernel/update.h` | 追加（+API 版本 2） | 1219→1387 | +172/-4 | `LVMPS_UPDATE_API_VERSION=2`（`_V1=1`）；`LVMPS_UPDATE_A1_EXEC_API_VERSION=1` | A1 执行上下文/执行器 ops/执行记录/结果字段；real A1 语义与失败保留旧代 |
| `include/lvmps/kernel/ownership.h` | **新增** | 0→684 | +684 | `LVMPS_OWNERSHIP_API_VERSION=1`；`LVMPS_OWNERSHIP_OPS_SYMBOL="lvmps_ownership_ops_v1"` | 五维所有权记录/取得/派生/双确认转移/义务/END/查询/失败关闭；`ownership.*` detail 串仅本头定义 |
| `include/lvmps/kernel/initial.h` | 追加 | 224→415 | +192/-1 | `LVMPS_KPLUG_MANIFEST_API_VERSION=1`；enum id 9..25 | 清单 entry/flags/loaded entry/check 报告与三个 API；M1 catalogue 不变 |
| `include/lvmps/kernel/type.h` | 追加（+API 版本 3） | 506→643 | +138/-1 | `LVMPS_TYPE_SYSTEM_API_VERSION=3`（`_M2=2`） | `lv_type_snapshot_diff`/纯 helper、`lv_type_derived_registration`、ops `register_derived_type`/`compare_snapshot` |
| `include/lvmps/kernel/binding.h` | **未改** | 646→646 | 0 | `LVMPS_BINDING_API_VERSION=1` | 现有 record encode/decode/validate 与 detail token 足够；C2 经各服务真实查询并由 verifier 汇总，不扩 binding ABI（若 lead 要求公开只读 binding 查询另立追加） |
| `audit/implementation/v111-m10-contract-report.md` | 新增 | — | — | — | 本报告 |

**旧声明保持核对**：
- `fault.h`：`lv_fault_phase`、`lv_fault_disposition`、`LV_FAULT_FLAG_NONE/CRITICAL/DISPOSITION_FAILED/FALLBACK_USED` 值（0/1/2/4）不变；`lv_fault_record` 字段顺序/类型不变；`lv_fault_log_config`、`lv_fault_log`、`lvmps_fault_log_create/emit/count/get/find` 签名不变；M6a 的 `lv_fault_fact`/`lv_faults_ops` 等全部不变，仅在其后新增 `lv_fault_observer`。
- `gate.h`：`lv_gate_hook`、`lv_gate_request`、`lv_ticket`、`lv_finish_report`、`lv_gate_versions`、`lv_gate_stats` 既有字段顺序/含义不变，`lv_gate_config` 仅尾部追加 `fault_observer`，`lv_gate_stats` 仅尾部追加 4 个计数器；原有全部函数签名不变。
- `assembly.h`：`lv_assembly_admission`、`lv_assembly_service_entry`、`lv_assembly_request`、`lv_assembly_stage_record`、`lv_assembly_info`、`lv_assembly_abort`、`rollback_report`、`lv_assembly_stats`、`lv_assembly_ops` 既有字段/顺序不变；`lv_assembly_service_config` 仅尾部追加；ops 仅尾部追加。
- `update.h`：`lv_update_a1_request` 既有字段前序不变、仅尾部追加 `exec/reserved3`；`lv_update_check_result` 既有字段前序不变、仅尾部追加 a1_*；其余 A0–A3/compat/commit/abort/rollback/release/evidence/config/ops 结构逐字保留；`LVMPS_UPDATE_API_VERSION` 数值变为 2，旧值以 `_V1` 保留。
- `type.h`：`lv_type_system_ops` 既有 14 个函数指针顺序不变，仅尾部追加 2 个；`lv_type_registration`/`lv_type_record`/checker/view/snapshot 结构不变；`LVMPS_TYPE_SYSTEM_API_VERSION` 数值变为 3，旧值以 `_M2` 保留。
- `initial.h`：`lv_initial_material_id` 原 1..8 值不变（仅尾部加 9..25）；`lv_initial_material_desc`、`lv_initial_plan`、`lv_initial_services`、`lvmps_initial_catalog`、`lvmps_initial_plan_validate`、`lvmps_boot_load_initial_group` 签名/语义不变；`LVMPS_INITIAL_M1_REQUIRED_COUNT`/`LVMPS_INITIAL_API_VERSION` 不变。
- `common.h` 未改：`lv_err` 闭集（含 22/50 保留值）、`lv_reason` 闭集、`lv_tri`、`lv_mode`、`lv_evidence`、`lv_diag` 标志位全部不变；未新增错误码或 reason。

## 2 契约设计要点

### 2.1 C1 gate-origin 全字段故障事实与显式最小回退（fault.h / gate.h）

- **观察面**：`lv_fault_observer { api_version=1; struct_size=sizeof; ctx; observe(ctx, const lv_fault_fact *fact, lv_diag *out_diag); }`。gate 经 `lv_gate_config.fault_observer` 一次性配置（借用到 gate 生命周期结束），无设置/移除/禁用 API；用户插件无获得/抑制路径，观察者不是 gate hook kind。NULL 合法=所有 gate-origin 事实走显式最小回退。
- **触发路径**：仅失败路径——(a) admission 拒绝（phase `LV_FAULT_PHASE_BLOCKED`，先完成 containment：无 ticket、无预留、target 不调用）；(b) `finish` UNKNOWN（phase `LV_FAULT_PHASE_UNKNOWN`，在途预留已释放、责任保留）。成功 admit/finish 热路径不读观察者、不额外分配/取锁/取钟。
- **全字段口径**（头注释已逐项钉住）：mode、phase、reason、category（blocked 原因对应类；UNKNOWN=EFFECT_UNKNOWN）、effect_state（NO/UNKNOWN）、default_action/actual_action（BLOCKED→BLOCK/BLOCK；UNKNOWN→PENDING/PENDING；无 allow/exempt）、fallback_used=0（disposition 插件未参与；观察者回退不算 disposition fallback）、boot_generation/occurred_at（仅失败路径取单调钟）、subject/domain=actor、execution_generation=actor.generation、op、commit_ref（UNKNOWN 结算为 ticket_id；拒绝时 0 或已知）、decision evidence（触发 hook 的证据拷贝）、disposition hook 身份（id_hash/version/path/api，仅在 hook 致拒时）、affected_inflight（发送时在途数，已扣该次预留）、affected_outbox=0、affected_pending=0（gate 不持该账；0 不是无外部责任的声明）、component_id_hash=FNV1a(gate 组件 id)/version、detail 复用既有 token。gate 没有的 ref（type/constraint/auth/effect/disposal/outbox/pending、boundary/rule）置 0 并注明。
- **阶段边界**：`EFFECTIVE`/`BYPASS` 事实不是 gate-origin，由内核 containment/报告路径经 `kplug.faults` 产生（M6a 全字段记录已覆盖四阶段）；本契约不新增 gate 放行/事后改判 API。
- **投递与回退**：observer 在 gate 锁外、containment 决定后同步调用，必须有限（无无界重试/不等待用户代码/不重入同一 gate）；仅借用 fact 到调用结束。`LV_OK`=全字段事实已接受，**不**再写最小记录（避免一事件双事实/有损重复）。非 `LV_OK`：写 M0 最小记录并置 `LV_FAULT_FLAG_MINIMAL_PROJECTION`（`lv_fault_record.flags` bit 3），`out_diag.flags |= LV_DIAG_FLAG_FALLBACK_USED`，`fault_minimal_fallbacks++`、`fault_observer_failures++`；原始错误码/reason/containment 不变。最小记录也写失败（满）：`LV_DIAG_FLAG_FAULT_UNRECORDED`、`fault_emit_failures++`、`fault_minimal_emit_failures++`，仍不改变拒绝语义。observer 返回错误时不得修改/删除事实。
- **接口校验**：非 NULL observer 的 `api_version`/`struct_size`/`observe` 非法→`lvmps_gate_create` 返回 `LV_E_INTERNAL`。`fault_full_emits`/`fault_minimal_fallbacks`/`fault_observer_failures`/`fault_minimal_emit_failures` 追加于 `lv_gate_stats`。
- **与 M6a 衔接**：host 将 `lv_fault_observer.observe` 适配到 `lvmps_faults_ops.emit`（全字段服务须为 gate-origin 预留容量；满时 emit 返错→gate 最小回退）。`ingest_minimal` 仍是仅对有损最小记录（显式 MINIMAL_PROJECTION）的幂等导入，绝不覆盖全字段事实；不把投影冒充全字段。
- **错误映射**：不新增错误码/reason/detail token；拒绝沿用既有 gate 映射；仅新增明确诊断标志 `LV_DIAG_FLAG_FALLBACK_USED` 的 C1 用法（原标志已存在）。

### 2.2 C2 assembly stage 8 真实深层核验与 stage 9 全量就绪发布（assembly.h）

- **五维**：`LV_ASSEMBLY_VERIFY_TYPE=1`（type pin 精确注册/版本/content hash、checker 注册/可用/版本/闭包/根、VALID check view）；`AUTH=2`（真实 AuthBinding：显式内核默认 vs 用户插件、或已安装授权快照；缺失/损坏/过期/撤销/版本不符/不可用分别映射）；`DISPOSAL=3`（`admission.disposal_version!=0` 时必须存在活动 DisposalBinding，观察 `record_generation`；显式 KERNEL_DEFAULT 记 DEFAULT_BINDING|FALLBACK_DEFAULT）；`MODE=4`（admission.mode 必须等于 Cell 实际 mode；UNRESTRICTED 需活动合法 ModeGrant，非插件/检查器自授）；`CONSTRAINT=5`（allow view 编译安装 + gate tuple 安装 + 强制门路径）。
- **报告**：`lv_assembly_verify_item`（dimension/state/flags/status/reason/expected/observed version+generation+ref_hash/diag/evidence，checked 语义）；`lv_assembly_verify_report`（all_ready、first_failed_dimension/status/reason、mode、auth_version、type_version、disposal_version、constraint_version、view_epoch、observed_generation、items[5]、diag、evidence）。state：`NONE/READY/ABSENT/MISMATCH/CORRUPT/UNAVAILABLE/UNDECIDABLE/NOT_APPLICABLE`；仅 READY 或 NOT_APPLICABLE 为 `LV_OK`，REQUIRED 维度非 READY 即 stage 8 失败。
- **验证器**：`lv_assembly_verifier { api_version=1; struct_size; ctx; verify(ctx, admission, report, diag); }`。`lv_assembly_service_config.verifier` 可选；NULL 时 engine 必须解析真实内核 type/auth/disposal/mode/constraint 服务（无法解析→stage 8 `LV_E_NOT_READY`/`assembly.binding` 失败关闭）。verifier 只读校验 + stage 8 既有 view 安装，不调用用户 hook/checker、不改注册表、不授权、不绕门、确定性、容量有界。`verify_admission` 为无副作用的预检（不装 view/不写 tuple），返回比较完成（all_ready 可为 0）或 verifier 失败状态；`get_verification(assembly_id, cell)` 读取已存储的 stage-8 报告（失败/中止后仍保留供观察）。
- **auth_version 去合成**：engine 不再写常量 `auth_version=1`。gate tuple 的 auth_version = 真实观测的已安装授权版本（READY 时非零）；`admission.auth_version==0` 表示采用观测值，非 0 必须等于观测值（否则 `E_CONSTRAINT_CHANGED/VERSION_MISMATCH`）；缺失→`E_NOT_READY/AUTH_MISSING`；损坏→`E_TYPE_MISMATCH/TYPE_MISMATCH`；过期→`E_LEASE_EXPIRED/LEASE_EXPIRED`；撤销→`E_OUT_OF_SCOPE/AUTH_DENIED`；provider 不可用→`E_UNJUDGED/AUTH_UNAVAILABLE`。协议治理记录（`lvmps_protocol_governance.auth_version` 等）同样使用已验证的真实授权版本。
- **disposal/mode/type 映射**（头注释表）：TYPE 缺 checker/view→`E_UNJUDGED/CHECKER_UNAVAILABLE`（或 `E_OUT_OF_SCOPE/MISSING_COVERAGE`）、版本/hash 不符→`E_CONSTRAINT_CHANGED/VERSION_MISMATCH` 或 `E_TYPE_MISMATCH`；DISPOSAL 缺失→`E_NOT_READY/DISPOSAL_UNAVAILABLE`、generation 不符→`E_CONSTRAINT_CHANGED/VERSION_MISMATCH`、损坏→`E_TYPE_MISMATCH`、provider 不可用→`E_UNJUDGED`；MODE 不符/无有效 grant→`E_OUT_OF_SCOPE/MODE_VIOLATION`、过期/撤销→`E_LEASE_EXPIRED` 或 `E_OUT_OF_SCOPE`；CONSTRAINT 服务缺失→`E_NOT_READY/NOT_READY`、编译/安装/gate 设置失败透传其状态。所有 stage 8 失败 detail 复用 `assembly.binding`（配置/参数仍用 `assembly.args` 等既有 token）。
- **反向撤回/旧版本**：任一 admission 验证或安装失败→该 stage 失败→按既有 attempt 规则反向撤回已完成阶段；本 attempt 不得留下任一 view/tuple 发布，前一版本 view/tuple/绑定保留；`get_verification` 仍可读失败报告。
- **stage 9**：先对全部 entry 做就绪检查（provider Cell RUNNING、stage 8 admission 已安装且 report.all_ready==1、实现已声明、slot/protocol 必需服务可用、无重复发布冲突），全部就绪才发布全部 entry；任一未就绪→stage 9 失败（具名 status/reason，detail `assembly.relation`/`assembly.binding`）、**零 entry 发布**、反向撤回。禁止先发布后撤回造成的可见半发布。

### 2.3 C3 受治理的第二合法 registry/快照与首差异观察（kernel/type.h）

- **问题**：MPS-14/42 的「导入→重导出首差异」正例需要第二个合法 registry 状态 B≠A；公共 ABI 缺 CIC model 编码器，无法在不依赖内部前端的情况下构造 B。
- **构造入口** `register_derived_type(ctx, const lv_type_derived_registration*, lv_type_record *out, diag)`：父 `(parent_type_id, parent_type_version)` 必须已注册（base 或 user）；复制父记录的规范 CIC model bytes（format/encoding/len/content_hash），**不**接受调用方提供的模型字节；新 `type_id/type_version/type_id_name/handle_type_tag`（USER 范围：type_id 非 base 区间、tag>=0x2000 且不与既有 type_id 冲突）；`inherit_checker=1` 复用父 checker 绑定，`=0` 用 `checker` 引用一个已注册有根的 USER checker；`scope/composition/ownership` 为显式新声明。之后走与 `register_type` 完全相同的受治理校验：CIC 固定点判定（同预算）、checker 闭包/根/版本、成员构成对应、ownership 完整性、内容哈希、不可变记录、视图编译；绝不修改父记录/base 根、绝不声明 BASE_ROOT、不自证；成功原子追加新版本并递增 registry generation，随后 `export_snapshot` 得到规范第二合法状态 B。幂等/冲突：相同 (type_id,version) 相同内容幂等 LV_OK，异内容 `E_TYPE_MISMATCH/VERSION_MISMATCH`；容量 `E_POOL_FULL/CAPACITY`；失败零变更。
- **观察入口** `compare_snapshot(ctx, lv_bytes_in anchor, lv_type_snapshot_diff *out, diag)`：只读地把当前 registry 规范重导出并与 anchor 比对；anchor 必须是合法 LVMPS-TS 容器（magic/format/schema/len/hash；坏容器→`E_TYPE_MISMATCH`，detail 复用既有 `snapshot.malformed`/`snapshot.version`/`snapshot.hash`）。返回 `LV_OK` 表示比对完成：`equal`、`kind`（EQUAL/CONTENT/LENGTH）、`first_diff_offset`（0-based，首个差异字节；前缀情形为较短长度）、`anchor_len/current_len`、FNV 哈希、可用时的容器 `snapshot_hash`、`common_prefix`。不改 registry/views。等价性：未变 registry 重导出字节与 `export_snapshot` 全等；导入回放 anchor 得 equal=1；合法新增派生类型后得精确首差异偏移。
- **纯函数** `lvmps_type_snapshot_first_diff(a,alen,b,blen,out)`：无状态、无分配、仅字节比较；NULL 参数→`LV_E_INTERNAL`，否则填 diff（不校验容器，snapshot_hash 字段为 0）。
- **版本**：`LVMPS_TYPE_SYSTEM_API_VERSION` 由 2 升 3（`LVMPS_TYPE_SYSTEM_API_VERSION_M2` 保留旧值）；M1/M2 既有 ops 顺序与语义不变，新 ops 追加在 `lv_type_system_ops` 尾部，`api_version>=3` 且 `struct_size` 覆盖时可用。旧调用方/测试若硬编码 `==2` 需更新（见 §5/§6）。

### 2.4 C4 update.h A1 真实候选执行上下文与结果（update.h）

- **请求扩展**：`lv_update_a1_request` 尾部追加 `const lv_update_a1_exec_context *exec`（required）与 `reserved3`。legacy struct_size（不含 exec）或 `exec==NULL`：不构成 A1 通过证据，`check_a1` 失败关闭 `LV_E_NOT_READY/LV_REASON_UNJUDGED`（`update.a1`），结果 `a1_state=LV_UPDATE_A1_EXEC_NOT_STARTED`。
- **执行上下文** `lv_update_a1_exec_context`：真实 `lv_plugin_loader *loader`、`lv_cell_core *cells`、`lv_handle_table *handles`、`lv_gate *gate`、`lv_fault_log *faults`、`const lv_update_a1_exec_ops *exec`、`const lv_isolation_applied *staging_isolation`（实际隔离）、`candidate_entry_artifact/path/symbol`（真实 loader 装载候选 kernel 插件）、`max_candidate_plugins>=1`、evidence。候选只在隔离 staging 执行域内启动；旧/当前规则与旧/当前内核授权检验；候选新规则不安装（commit 前不生效）。
- **隔离执行器** `lv_update_a1_exec_ops { api_version=LVMPS_UPDATE_A1_EXEC_API_VERSION(1); struct_size; ctx; launch(ctx, request, exec, lv_update_a1_exec_record *out, diag); stop(ctx, launched, out, diag); }`：launch 成功仅当真实候选执行域启动（`started=1`、合法 cell、launch_id 非零、实际 isolation_form），并遵守 trust.h 部署/操作者锚/隔离准入（REFUSE→不启动、`update.deployment_refused`、`LV_E_OUT_OF_SCOPE/MODE_VIOLATION` 或 `MISSING_COVERAGE`）；stop 对每次成功 launch 都必须尝试（成功或失败），清理失败记录 `a1_cleanup_done=0` 并保留残余责任，绝不报通过。
- **执行记录** `lv_update_a1_exec_record`：struct_size/flags、state（`NONE/NOT_STARTED/RUNNING/PASSED/FAILED/BUDGET_EXHAUSTED/REFUSED/UNKNOWN/STOPPED`）、started、实际 isolation_form/observation_only、cell、launch_id、load_id、plugins_loaded、steps/bytes/depth_used、elapsed_ns、status/reason/evidence/diag。
- **结果扩展**：`lv_update_check_result` 尾部追加 `a1_started/a1_state/a1_isolation_form/a1_cleanup_done/a1_launch_id/a1_load_id/a1_cell/a1_budget_used_depth/a1_elapsed_ns/a1_plugins_loaded/reserved2`。A1 通过当且仅当 `passed==1 && a1_started==1 && a1_state==PASSED && candidate_rules_active==0`；任何「声称通过但未真实启动」的结果无效并失败关闭。预算 `budget_steps/bytes/depth` 仍必须非零且有界；耗尽→停止清理、记录实际用量、`LV_E_NOT_READY/LV_REASON_BUDGET_EXHAUSTED`（`update.a1_budget`）。失败/拒绝/未知/预算耗尽/清理失败**均不提交**，active generation/规则不变，old generation 保留；`candidate_rules_active` 始终 0（含 cleanup 残留时的结果）。
- **版本**：`LVMPS_UPDATE_API_VERSION` 由 1 升 2（`LVMPS_UPDATE_API_VERSION_V1=1` 保留）；ops 符号仍 `lvmps_boot_update_ops_v1`，ops 表无新函数指针；验收/契约检查读取 `api_version>=2` 与扩展 struct_size。

### 2.5 C5 五维所有权（新增 ownership.h；kplug.resource）

- **维度**：复用 `lvmps/type.h` 的 `LV_OWNERSHIP_DIM_RESOURCE/EFFECT/LIFECYCLE/DEFINITION/DOMAIN`（bit0..4）；同一对象可五维分别有不同所有者，一维权利不推出另一维。
- **记录** `lv_ownership_record`：object_id/generation、dimension、state（NONE/HELD/TRANSFER_PENDING/ENDING/ENDED/ISOLATED）、`lv_ownership_owner`（cell 或逻辑标识；id_hash 非零）、`ownership_generation>=1`、record_generation、record_id、pending_transfer_id、义务计数（open/handed_over/settled/unknown_effects）、type_pin、op 引用、evidence、时间。每 `(object_id, object_generation, dimension)` 至多一个活动所有者；`acquire` 仅对未持有键成功，已持有返回 `E_OWNER_MISMATCH/OWNER_MISMATCH` detail `ownership.dual_owner`。
- **取得/派生**：`acquire` 经 gate 准入后建立初始所有（核验 type_pin 的 ownership 声明声明了该维度，否则 `E_OUT_OF_SCOPE`/`E_NOT_READY` detail `ownership.type`）；`derive` 由父对象当前所有者派生新子对象（父 generation 校验、type 声明允许派生/可分离；COATTACHED 强制子所有者=类型默认；子键已持有→`ownership.dual_owner`）。
- **双确认转移**：`transfer_begin`（当前所有者，expected_ownership_generation 必须等于当前代）创建 `lv_ownership_transfer`（PENDING_RECEIVER，记录 open obligations 快照；所有权未变）。`transfer_confirm` 必须由接收者 `to` 发起：`accept=0` → CANCELED、旧主不变；`accept=1` 需对每个未结义务给出 resolution（SETTLE 需非空证据；HANDOVER 移交给本转移接收者）——任一 open 义务未处理→`E_DRAINING/NOT_READY` detail `ownership.obligations`，转移保持 pending、旧主仍是所有者、零变更；全部处理→原子生效：owner=receiver、`ownership_generation++`、义务 SETTLED/HANDED_OVER、`unknown_effects` 仍计数、transfer CONFIRMED；旧主以旧代/旧身份立即失权。非接收者确认→`E_OWNER_MISMATCH/OWNER_MISMATCH`（`ownership.not_owner`）；generation 过期→`E_CONSTRAINT_CHANGED/BINDING_STALE`（`ownership.stale`）。并发同代转移至多一成功（CAS），其余具名失败。转移不恢复已撤销授权/不延长期限（授权仍由 gate/授权模型判定）。
- **写权检查** `check_write`：呈现 actor 身份与 `ownership_generation`；仅当前所有者且 state 为 HELD/TRANSFER_PENDING（旧主在 confirm 前仍是所有者）通过；ENDED/旧主/旧代失败（`not_owner`/`stale`）；未知键→`E_STALE_HANDLE`（`ownership.unknown`）。仅机制守卫，不是授权/能力。
- **义务/未知效果**：`obligation_add`（当前所有者或内核 effect/outbox 集成注册；kind `PENDING_EFFECT/UNKNOWN_EFFECT/OUTBOX/INFLIGHT_OP/CHILD_TASK/OTHER`，ref/op 记录；容量→`E_POOL_FULL/CAPACITY`）；`obligation_resolve`：SETTLE 需非空证据（UNKNOWN_EFFECT 无解决证据→`E_NOT_READY` detail `ownership.unknown_effect` 保持 OPEN）；HANDOVER 需新责任所有者与接受/移交证据，状态变 HANDED_OVER、unknown 仍计数且责任不消失；已 SETTLED 义务不可变（`E_NOT_READY/ownership.obligations`）。任何操作不得删除/丢弃未知效果义务。
- **END** `end`：action 仅 `RELEASE/TRANSFER/POOL`（其余→`E_INTERNAL/ownership.args`）。RELEASE：无接收方，要求全部义务已 SETTLED（open→`E_DRAINING/ownership.obligations`），原子置 ENDED、generation++、永久撤写权（义务/未知效果记录保留在账，不表示外部效果撤回）。TRANSFER：与 `transfer_begin` 同语义返回 pending transfer（须接收者确认；登记 END 意图/ENDING）；POOL：要求 `target` 为已注册活动 POOL 所有者，原子接管（generation++），open/未知义务移交池并保留责任。非可转移/COATTACHED 违规→`E_OUT_OF_SCOPE/OUT_OF_SCOPE`（`ownership.non_transferable`）。冲突/未知 action 在任何效果前拒绝。
- **查询/持久化**：`get/list/get_transfer/list_transfers/list_obligations/stats` 只读；容量不足→`E_ARENA_FULL` 且 `*out_count` 为总数；未知→`E_STALE_HANDLE`。配置含 store/required_durability：有 store 时先持久化再报成功，未知/失败→`E_NOT_READY/ownership.store` 且不报完成；无 store 仅允许 `AT0` 上下文局部（不得冒称可恢复）。服务可经 `lv_fault_log` 记录失败事实（不可删/不可抑制）。
- **错误/原因闭集**：未新增 `lv_err`/`lv_reason`；detail 串（`ownership.args/unknown/not_owner/dual_owner/stale/non_transferable/obligations/unknown_effect/transfer_state/type/store/capacity`）仅在本新头定义，不改既有头 token。

### 2.6 C6 内核插件包装器清单与装载记录（initial.h）

- **id 扩展**：原 1..8 保持；追加 9 protocol_system、10 lifecycle、11 slots_handover、12 deps、13 control、14 effects、15 outbox、16 faults、17 store、18 recovery、19 artifact、20 diag、21 bridge、22 bridge_python、23 resource、24 scheduler、25 verify_hooks。
- **静态清单** `lv_kernel_plugin_manifest_entry`：id/class（INITIAL_ROOT/BOOT_UPDATE/KERNEL_PLUGIN/OPTIONAL_VERIFY）、flags（REQUIRED/AVAILABLE/OPTIONAL/MERGED_SO）、plugin_id + hash、expected_version、artifact_name、ops_symbol、depends_on[]。T5 §3.0 全部条目入清单：effects/outbox/faults/store/recovery/artifact/diag/bridge/bridge_python 为 KERNEL_PLUGIN（契约目标 REQUIRED|AVAILABLE；由 WP-07 实现装载后方可 manifest_ok=1）；resource/scheduler 仅声明（无 REQUIRED，随 WP-10/后续，界内不阻塞 WP-07 manifest 核对）；verify_hooks 为 OPTIONAL 且非生产必需。`lvmps_kernel_plugin_manifest(out,count)` 返回静态声明（规范 id 序）。
- **装载记录** `lvmps_kernel_plugin_loaded_snapshot(loader, out, cap, out_count, diag)`：枚举真实 loader 全部记录（含失败/卸载尝试）；`lv_kernel_plugin_loaded_entry` 含 id/plugin_id/hash/version/kind/state/load_id/cell/flags（UNLISTED/VERSION_MISMATCH/ID_MISMATCH/DUPLICATE）/manifest_matches/expected_version/last_error/reason。容量不足：填 cap、`*out_count`=总数、`LV_E_ARENA_FULL`；`out==NULL && cap==0` 仅计数。
- **清单=实际装载核对** `lvmps_kernel_plugin_manifest_check(loader, out, diag)`：报告 `manifest_ok/manifest_count/manifest_required/loaded_count/matched/missing/not_active/mismatched/unlisted/duplicate/optional_loaded/first_error/reason/first_missing_id` 等。`manifest_ok=1` 当且仅当 `missing==0 && not_active==0 && mismatched==0 && unlisted==0 && duplicate==0 && matched==manifest_required`：每个 REQUIRED 条目恰有一条身份/版本匹配且 ACTIVE 的真实装载记录，无清单外插件、无重复。清单外/版本不符/缺失/失败/重复均具名且 `manifest_ok=0`，绝不报通过。
- **边界**：仅声明与观察；不新增固定点、不改供给原语、不加载/卸载任何插件；内核材料/内核授权/基础类型/基础检查/outbox 用户不可替换的语义保持（由既有 gate/binding/loader 规则与 WP-07 实现落实）。`lv_initial_catalog` 保持 7 项必需组的原语义（M1 计划校验不变）。

## 3 错误码/detail token 闭集核对

- 未修改 `include/lvmps/common.h`/`abi.h`；未新增 `lv_err` 常量（闭集 0/10/11/12/20–23/30–32/40–43/50/51/255）；未新增 `lv_reason` 常量（0–28）。
- 既有 detail token 宏未改名/改值；新增字符串仅限：`ownership.*`（新头自有）；C1 未新增 detail 宏（复用既有 `fault.*`/gate 映射）；C2 复用 `assembly.*`（含 `assembly.binding`）与各服务既有 diag detail；C3 复用既有 `snapshot.*`/`type.*`；C4 复用既有 `update.a1`/`update.a1_budget`/`update.deployment_refused`；C6 失败由计数器+diag.detail（借用 plugin id 或既有 detail）表达，无新错误码。
- 所有新操作失败时均不产生半成品（C3 失败零变更；C4 失败不提交且旧代保留；C5 失败零变更；C6 只读；C2 stage 8/9 反撤撤回旧版本保留；C1 拒绝保持失败关闭）。

## 4 自测与证据（WSL Ubuntu，2026-12-20）

环境：`wsl.exe -d Ubuntu` → Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；`cc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`；仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`；`git rev-parse HEAD` = `4963737ba9fff1c252fcb73857815bbb903683f6`（工作区含其他 lane 未提交修改/未跟踪头；本代理只改 §1 所列文件）。

| # | 命令（要点） | 结果 |
|---:|---|---|
| 1 | `cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only -x c include/lvmps/kernel/<h>.h`（fault/gate/assembly/update/ownership/initial/type/binding 逐个） | 8/8 RC=0，零警告 |
| 2 | 组合 include + 运行 selftest（`C:/Users/xingg/AppData/Local/Temp/m10_contract_selftest.c`，未入库；逆序 include ownership/initial/type/binding/update/assembly/gate/fault） | 编译 RC=0；输出 `M10 CONTRACT SELFTEST: PASS`，打印 §4.1 结构尺寸；静态断言 ABI 1.0、错误码 22/50/51、LV_REASON=28、fault flag/phase 值、各 API version、enum id 值、ownership dim 值；运行期比对 8 个既有 detail token 字符串与符号串 |
| 3 | `bash scripts/check-ascii.sh` | RC=0：`OK ascii: 186 files` |
| 4 | `bash tests/v111/harness/check-headers.sh` | RC=0：`[headers] PASS: 53 public headers compile standalone (C17, -Werror); required set (52) present; user/kernel surface separated`（新 ownership.h 被自动遍历；required 列表仍 52，待 lead 整合） |
| 5 | 13 个受影响既有实现源 `cc <V111_CFLAGS 等价> -Iinclude -Isrc/v111 -Iexternal/level-cic-kernel/src -fsyntax-only`：gate.c、fault_log.c、fault_service.c、assembly_service.c、update_service.c、update_ops.c、type_system.c、type_snapshot.c、kplug_meta_loader.c、kplug_type_system.c、kplug_boot_update.c、initial_group.c、initial_plan.c | 13/13 语法检查通过（仅语法；未链接/未运行） |
| 6 | `git diff --check -- <改动的6个既有头>` | 无空白/冲突标记错误 |

**未运行**：未运行 `make v111-check`/`v111-test`/`v111-plugins`/`v111-harness`，未运行 M0–M8/独立探针/旧 309；本任务只做契约与公共头，不做实现/集成验收。**已知**：`tests/v111/harness/contract_check.c` 的静态断言 `LVMPS_UPDATE_API_VERSION == 1u`（行 446）与 `LVMPS_TYPE_SYSTEM_API_VERSION == 2u`（行 173）将被本契约的版本追加触发失败；按写区禁令本代理未改 harness，需 lead 另派更新。

### 4.1 selftest 结构尺寸（GCC 11.4.0 x86_64，仅形状观察，非冻结布局）

`lv_fault_observer=24`、`lv_gate_config=64`、`lv_gate_stats=96`、`lv_assembly_verifier=24`、`lv_assembly_verify_report=960`、`lv_update_a1_request=72`、`lv_update_check_result=312`、`lv_update_a1_exec_context=144`、`lv_update_a1_exec_record=208`、`lv_update_a1_exec_ops=32`、`lv_ownership_config=112`、`lv_ownership_ops=144`、`lv_ownership_record=304`、`lv_ownership_obligation=208`、`lv_ownership_transfer=304`、`lv_type_snapshot_diff=88`、`lv_type_derived_registration=416`、`lv_kernel_plugin_manifest_entry=72`、`lv_kernel_plugin_loaded_entry=88`、`lv_kernel_plugin_manifest_check=144`。

### 4.2 头指纹（写入本报告前；SHA-256）

| 文件 | 行数 | SHA-256 |
|---|---:|---|
| include/lvmps/kernel/fault.h | 806 | ec9f1b62db133286e65b02efd424a7b08ba94724a4e65528895cdaa03ec5f27b |
| include/lvmps/kernel/gate.h | 359 | bc1cd207d0228deed3d1059f7d78c13ce18c3d31e1977db8535407546fd89a87 |
| include/lvmps/kernel/assembly.h | 731 | e615a93fce9b542114914c6473691533b9f1a34aef9176031b5dba704048ab68 |
| include/lvmps/kernel/update.h | 1387 | 33a42338043d3cbb81a98fc224ec4394edbe9b9f880511f0935b91bcbe8f1b7c |
| include/lvmps/kernel/ownership.h | 684 | 619d1aa34c27d2a34644896bd78a45c1be1daa7fc53aaef65157d2dca8e81908 |
| include/lvmps/kernel/initial.h | 415 | 6159a2e10d0aa126b688fd13a5fb4bf4b2dbfd13233c38e4c26d02755f5b9f11 |
| include/lvmps/kernel/type.h | 643 | 919533f6381d38fd7b76356f8c41c4193667cef182939607f958da03989b78d9 |
| include/lvmps/kernel/binding.h（未改） | 646 | 8d1a58f01b5e7a3bdd1dd23ae3ff4a19c6e947d608330d47f6b9f9c9a7eb1a34 |

## 5 未覆盖/不宣称

1. **无实现**：本任务未写任何实现/桩/测试；C1–C6 全部新符号/字段仅声明，C1 observer 桥接、C2 五维验证与 stage 9 原子发布、C3 derived type/compare_snapshot、C4 A1 真实启动、C5 ownership 服务、C6 manifest/loaded API 均待对应 WP 实现。
2. **未验证真实机制**：未运行真实 gate 拒绝/UNKNOWN、未运行真实装配/派生类型/CIC 判定/候选进程启动/所有权并发转移/插件装载；不宣称任何 MPS 整项或 G 门通过，旧 309 与 M0–M8 证据不计入 M10。
3. **未更新整合件**：README（include/lvmps/README.md、M4 README 等）、`tests/v111/harness/**`（required 列表、contract_check 静态断言/符号表）、`Makefile`/`scripts`、P-013 候选修订记录/register、D13 正文均未改；由 lead 审核后统一整合。C6 的 P-013 D1 修订（清单口径追加包装器）建议由 lead 以既有 P-013 修订/契约报告登记，不改 D13。
4. **语义边界/残余**：C1 全字段事实仍取决于 `kplug.faults` 服务可用与预留容量（不可用即显式最小回退，非全字段）；C2 的「实质真实核验」取决于 verifier 实现/内核服务真实接线与独立探针；C3 的「首差异」正例要求派生类型注册成功（依赖实际 type system 对 derived checker/composition 规则的一致实现）；C4 的 U2/U4/U5 外部证据与 U-A1 独立验证仍待后续；C5 的断电恢复/真实并发（U3/WP-17/18）待独立验证；C6 的 resource/scheduler 延迟到 WP-10/后续，verify_hooks 仅可选。
5. **未冻结/未提交**：状态待 lead 审核；未 `git commit/push/reset/checkout`；未触碰其他 lane 未提交文件（`git status` 中 `auth.h`/`unit.h` 等改动非本代理）。

## 6 待 lead 审核/裁定事项（建议默认）

| 编号 | 事项 | 本代理建议/现状 | 影响 |
|---|---|---|---|
| D-1 | 新增头与 required 集合：公共头 52→53（`kernel/ownership.h`） | 接受新头；`check-headers` 自动编译通过但 required 列表/README/contract_check 符号表/入口矩阵需 lead 另派整合 | 文档/harness 一致性 |
| D-2 | C1 观察者形态（单 observer 回调，非 gate hook kind；无设置/移除 API）与 `LV_FAULT_FLAG_MINIMAL_PROJECTION` 加入 M0 flags bit 3 | 接受；bit 3 选择避开既有测试用作非法位的 0x10；`RESERVED_MASK` 只扩为 ~15u | WP-06/M0 旧测试若断言 flags==0 需适配（real_fault_probe 用 0x10 作非法位；其余 flags 断言需实现方复核） |
| D-3 | C1 最小回退是否同时保留最小日志（observer 成功时不写最小记录） | 建议按契约：全字段成功→仅全字段事实；observer NULL/失败→最小日志+MINIMAL_PROJECTION。若要求「无论成功都同时写最小日志」需 lead 明确，本代理可追加但会产生双事实 | WP-06/M6a 集成口径 |
| D-4 | C2 验证器：config 追加可选 `verifier`，NULL 时用内核解析的真实服务；五维验证报告可查询；stage 9 全量就绪先检后发（零部分发布） | 接受；如 lead 要求 verifier 必填或改由独立服务提供，需调整 config 语义（当前保证无 verifier 仍失败关闭而非放行） | WP-08/独立验证夹具 |
| D-5 | C2 `auth_version`/`disposal_version` 语义：admission 字段为期望值，0=采用真实观测（auth）或未声明（disposal）；gate tuple 使用观测值；不再合成 1 | 接受；现有 M3 测试传真实 `g_auth1.auth_version` 应兼容；传 0/合成值的旧探针需按新语义更新 | WP-08/M3 旧测试、WP-16 |
| D-6 | C3 选择「受治理派生类型注册 + 快照比较」路线（非独立模型复算）；`LVMPS_TYPE_SYSTEM_API_VERSION` 2→3 | 接受；若 lead 更倾向单独 model encoder 或独立模型复算（后者须所有者书面批准），请裁定，本路线当前不暴露模型字节信任入口 | WP-09/M2 旧 contract_check 断言 |
| D-7 | C4 A1 执行上下文/执行器 ops 的具体字段与 `LVMPS_UPDATE_API_VERSION` 1→2 | 接受；候选 entry 启动/隔离执行器的精确放置（host/executor 进程或同进程受控 Cell）由 WP-15 实现细化，但不得弱化真实启动/旧规则/保留旧代/`candidate_rules_active=0` | WP-15/U-A1、M6c 旧 contract_check 断言 |
| D-8 | C5 ownership.h 作为新公共头及 `kplug.resource` 符号 `lvmps_ownership_ops_v1`；`ownership.*` detail 串；每维每对象单主、双确认、义务移交/结清、END 三选一 | 接受；如 lead 要求把 ownership 合并入 type.h 或改符号名，请在冻结前指出 | WP-10/11/17/18、C6 |
| D-9 | C6 manifest 口径：T5 §3.0 全量入声明；9 个新包装器 REQUIRED|AVAILABLE；resource/scheduler 仅声明（无 REQUIRED）待 WP-10/后续；verify_hooks OPTIONAL；manifest=loaded 需 matched==manifest_required 且无 unlisted/mismatch/duplicate | 接受；P-013 D1 清单修订记录由 lead/所有者登记（本代理未改 P-013/D13） | WP-07/WP-10/P-013 修订、M0/M1 旧探针 |
| D-10 | `tests/v111/harness/contract_check.c` 两处版本静态断言与 required 集合更新；`include/lvmps/README.md` 53 头登记 | 本代理按写区禁令未改 harness/README；需 lead 在冻结后另派整合再复跑 `make v111-check` | 门禁构建 |

## 7 协调与后续步骤

1. lead 审核本报告与 §1 头文件，裁定 §6 D-1..D-10；如需调整头契约，本代理可在冻结前按裁定修改（保持旧声明、ASCII、C17 -Werror）。
2. 冻结后建议分派：WP-06（gate/fault observer 实现，与 WP-02 串行热路径文件）；WP-08（assembly verifier 真实接线与 stage 8/9）；WP-09（type system `register_derived_type`/`compare_snapshot`）；WP-15（A1 真实执行上下文/执行器）；WP-10（`kplug.resource` + ownership 服务 + 持久化）；WP-07（9 个包装器 `.so` 与 manifest/loaded 核对、initial 目录登记）；各 WP 验证方按新公共面建独立探针（不得以本报告或实现自测替代）。
3. 跨模块接口提醒：C2 与 C5 在 auth/type/binding 真实查询上对齐；C5 的 ownership 服务需要 wire `lv_type_system_ops`/store/faults/gate；C4 的 `lv_update_a1_exec_context` 依赖 `lv_plugin_loader`/`lv_cell_core`/`lv_gate` 公开类型（由 initial.h/plugin.h 间接提供）；C1 observer 适配器由 host 在 `kplug.faults` 服务打开后注入 `lv_gate_config`。
4. 本代理完成后通知 lead 待审核冻结，claim/complete task-75（状态以本报告落盘为准）。

## 8 lead 审核裁定补记（2026-12-20，审核后；仅报告更新，公共头停写）

lead 审核通过 C1–C6 公共头与契约并**冻结**，评审文件：`audit/implementation/v111-m10-contract-review.md`。裁定接受 D-1..D-10，摘要：

- **D-1**：接受 `kernel/ownership.h` 为第 53 个公共头；README/check-headers required 53/contract_check 符号/入口矩阵由 task-80（m0-contract）整合；不动已有 52 头声明值。
- **D-2**：接受 C1 单 observer 回调（非 hook kind、无设置/移除 API）、`LV_FAULT_FLAG_MINIMAL_PROJECTION=1<<3`、`RESERVED_MASK` 扩至 ~15u（旧 flags 值保持）。
- **D-3**：接受“一事件一事实”：observer 成功只写全字段事实，不另写最小日志；observer NULL/失败→最小日志 + MINIMAL_PROJECTION；最小也失败→FAULT_UNRECORDED；不得静默降级/删事实/改拒绝语义。
- **D-4**：接受可选 `verifier`，NULL 时由内核真实服务解析/失败关闭；stage 9 全量就绪先检后发、零部分发布。
- **D-5**：接受 admission `auth_version`/`disposal_version` 期望值语义（0=采用真实观测(auth)/未声明(disposal)）；gate tuple 用观测值；移除合成 `auth_version=1`；旧 M3 测试按新语义适配。
- **D-6**：接受 C3 受治理派生类型注册 + 快照比较路线（非独立模型复算）；`LVMPS_TYPE_SYSTEM_API_VERSION=3`，旧 `_M2=2` 保留；首差异正例需真实第二合法 registry 状态。
- **D-7**：接受 A1 执行上下文/执行器 ops 与 `LVMPS_UPDATE_API_VERSION=2`（旧 `_V1=1` 保留）；真实候选启动/隔离/旧规则/保留旧代/commit 前 `candidate_rules_active=0` 不得弱化；具体执行放置由 WP-15 实现。
- **D-8**：接受 ownership.h 五维单主/双确认/义务移交结清/END 三选一；`kplug.resource` 符号 `lvmps_ownership_ops_v1`。
- **D-9**：接受 C6 manifest 口径：9 个新包装器 REQUIRED|AVAILABLE；resource/scheduler 仅声明（无 REQUIRED，待 WP-10/后续）；verify_hooks OPTIONAL；manifest=loaded 需 matched==required 且无 unlisted/mismatch/duplicate；P-013 D1 修订由 lead 登记。
- **D-10**：`contract_check.c` 两处版本断言（update==2、type==3）与 53 头 required、M10 符号断言由 task-80 更新；README 53 头/L0-17 登记。

冻结范围：自 lead 裁定消息起生效，C1–C6 头/D-1..D-10 可按此启动实现（WP-06/07/08/09/10/15）；仅 task-80 可整合 harness/README/contract_check，m10-auth-unit-gaps 仅 auth.h/unit.h 追加（已单独批准）；其余人不得改这些头。`check-headers` 当前 required 仍 52（ownership.h 待 task-80），`contract_check` 版本断言暂未更新，task-80 完成前不得宣称 `v111-check` 通过。WP-06 与 WP-02 串行热路径文件（gate.h/gate.c），待 m8-hotpath-fix 停写后再开写。

**本补记仅改本报告；§4.2 头指纹/全部公共头保持冻结时的内容不变。task-75 已 complete；本代理保持停写。**

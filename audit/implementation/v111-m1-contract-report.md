# lv-MPS M1.1 契约与公共头报告（M1 公共 ABI 定稿，供 lead 审核冻结）

| 项 | 内容 |
|---|---|
| 任务 | task-17：M1.1 M1 契约与公共头（plugin/plugin.h、checker.h、auth.h、disposal.h；类型注册/类型系统；约束编译视图；初始材料清单/启动接口） |
| 执行者 | m1-contract（L0 委托） |
| 日期 | 2026-12-18 |
| 状态 | **待 lead 审核冻结**；公共头/契约未由本代理冻结；未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11（§5.1/§5.4/§6.2–§6.3/§6.7/§7/§8/§12.5/§13/§17–§19、附录 B/C）；P-013（D1–D4/D7/D9）；CIC-001；架构报告 §3.4/§7/§8/§12/§15/§18；T5 的 G1–G3 与 MPS-05/06/23/29/35/41/44/50/51/52；M0 契约/出口评审；m1-verifier 的 M1 验收计划与 O1–O8 |
| 写区 | `include/lvmps/**`、`tests/v111/harness/{contract_check.c,check-headers.sh,README.md}`、本报告 |
| 未改动 | 旧 `src/`、`tests/`、`examples/`；`external/`；D13 正文/提案正文；`Makefile`/`scripts/**`；`src/v111/**` 实现；未执行 git commit/push/reset/checkout |
| 实现边界 | 本任务只定稿公共 ABI/契约与契约检查，**不写实现/桩**；M1 服务（type_system/constraint/kernel_auth/meta_loader/初材/用户插件宿主）由 M1 实现 lane 落地并接受独立验证；旧 309 项不计入 |

## 0 结论摘要

1. 新增 6 个 M1 公共头：`include/lvmps/type.h`、`kernel/type.h`、`kernel/constraint.h`、`kernel/auth.h`、`kernel/meta.h`、`kernel/initial.h`；终稿 `plugin/{plugin,checker,auth,disposal}.h`；`kernel/plugin.h` 仅增 `lvmps_plugin_loader_resolve`（L0-02，lead 已批准）；其余 M0 公共头未改。公共头共 **25** 个。
2. M1 契约覆盖 lead 要求的全部目标：用户插件 ABI（含 C 直接插件受治理 call 入口与显式 outcome）、TypeRegistration/模型引用/范围/检查器绑定/构成/ownership/基础目录/根与自证禁止、约束编译允许视图（格式/版本可扩展、不预设 grant 结构）、内核默认授权最小（显式绑定 vs 缺失）、初始材料 7 项清单/依赖序/启动与失败清理、用户 C 插件装载/目标调用/检查器 hook 获取。
3. 初材名单按 lead 裁定：`meta_loader → kernel_auth → type_system → decider_cic → base_checkers → base_types → constraint`（7 项必需）；`boot_update` 保留为初始/引导更新目录项（M6c，M1 计划中出现即拒）。
4. 契约检查已更新：`contract_check.c` 增加 M1 编译期常量/布局断言与符号名字符串检查（89 checks）；`check-headers.sh` 增加 M1 必需头集合与 user/kernel 表面隔离检查（25 头独立 C17 `-Werror` 编译）；`tests/v111/harness/README.md` 合并保留 m0-contract 的 CIC 构建节。
5. WSL 实跑：`make check-ascii` OK（57 files）；`make BUILD=/var/tmp/lv-mps-m1c-check v111-check` RC=0（contract-check 89 checks；25 headers PASS）。`make check-doc` 在 task-20 的 `v111-m1-cic-build-report.md` 落盘后已通过（RC=0，`OK docs: current v1.11 layout consistent`）。`v111-harness` 内契约项 PASS，但在 m0-contract 的 CIC flag 检查项失败（非 M1 契约；已同步）；不把 harness 记通过。
6. **未完成**：M1 实现（初材 .so、用户插件示例/宿主、type/constraint/auth/meta 服务、`lvmps_initial_*` / `lvmps_base_type_catalog` / `lvmps_plugin_loader_resolve` 实现）与 M1 独立验证均未在本任务范围；本报告不宣称任何 MPS/G 门通过。初材/用户插件构建与链接已由 lead M1 冻结评审裁定（宿主导出符号 + whole-archive；产物 `$(BUILD)/v111/kplug/`；包装源 `src/v111/plugins/initial/` 排除自动发现；见冻结评审 §2 与 §4 补记），由 m0-contract task-21 承接落地。

## 1 交付头清单与分层

| 文件 | 层/成熟度 | 内容 |
|---|---|---|
| `type.h`（新） | type / M1 冻结 | 类型数据契约：`lv_cic_model_ref`（格式/编码版本、规范字节、FNV-1a64 内容哈希、非空）、`lv_model_scope`（summary/residual_note 必填 + 抽象/残留/义务列表）、基础类型目录 `LV_BASE_TYPE_*`（0x1001–0x100B）与 `lv_base_type_entry` / `lvmps_base_type_catalog`、`lv_checker_dep/budget/path_class`、`lv_checker_ref` / `lv_checker_binding`、`lv_type_ref` / `lv_type_composition`、`lv_type_ownership`（五维 + 默认所有者/转移/END/义务/派生规则）、`lv_type_registration` / `lv_type_record` / `lv_type_status` |
| `kernel/type.h`（新） | kernel M1 服务 | `kplug.type_system` ops：`register_checker/get_checker/register_type/get_type/get_type_by_tag/resolve_root/seal/stats`；`lv_checker_registration/record`、`lv_type_root_info`、`lv_type_system_stats`；bootstrap/seal 分相、根/自证/环/版本规则、CIC judge 校验、type CHECK hook 语义与错误映射 |
| `kernel/constraint.h`（新） | kernel M1 服务 | 编译允许视图：`lv_allow_entry`（effect_kind+target_type+flags+max_units）、`lv_allow_view_spec`（view_format/entry_format/entry_size，M1=1/sizeof，≤64 项）、`lv_allow_view_info`、`lv_allow_binding`（view_epoch/constraint_version/content_hash）、`lv_constraint_ops`（compile/install/get_binding/uninstall/stats）；DENY/显式空集/缺键/超限/版本不符语义与 gate 版本对接 |
| `kernel/auth.h`（新） | kernel M1 服务 | 内核默认授权最小：`lv_auth_binding_record`（仅 `LV_AUTH_BINDING_KERNEL_DEFAULT`，policy_version/binding_gen/task_gen 非零，服务分配 auth_version）、`lv_kernel_auth_ops`（bind/get_binding/unbind/stats）；AUTH hook 缺绑/版本不符失败关闭 |
| `kernel/meta.h`（新） | kernel M1 服务 | 最小 meta loader：`lv_user_plugin_load/record`、`lv_meta_loader_ops`（load_user/get_user/unload_user/count_user/get_target/get_checker_ops）；C 用户插件装载/受治理目标回调/checker hook 获取；失败清理与在途/子代语义 |
| `kernel/initial.h`（新） | kernel M1 启动 | 初材 ID（7 必需 + BOOT_UPDATE 保留）、`lv_initial_material_desc` / `lvmps_initial_catalog`、`lv_initial_plan` / `lvmps_initial_plan_validate`、`lv_base_checkers_ops` / `lv_base_types_ops`、`lv_initial_services`、`lvmps_boot_load_initial_group`、服务符号宏；与 `boot.h` / `plugin.h` / `image.h` 对齐 |
| `plugin/plugin.h` | 用户 ABI / M1 冻结 | 终稿：`lv_user_plugin_env/desc`（增 struct_size、call）、`lv_user_call` / `lv_user_call_result` / `lv_user_call_outcome`（NONE/NOT_PERFORMED/PERFORMED/PARTIAL/UNKNOWN）、hook 族位与导出符号对应、C 直接插件受查/无内核指针 |
| `plugin/checker.h` | 用户 ABI / M1 冻结 | 复用 `type.h` 的 dep/budget/path_class；检查器仅类型层三态；query facts M1 为空；明确 ops.content_hash=checker 内容哈希、query.content_hash=类型注册内容哈希；fast 预算非零/超预算不通过 |
| `plugin/auth.h` | 用户 ABI / M1 冻结 | 机制钩子形状/失败语义/快慢路径/策略版本/不固定 grant 结构；用户 auth 绑定 M4，M1 不接线 |
| `plugin/disposal.h` | 用户 ABI / M1 冻结 | 仅阻断后/无放行删除/失效回退默认；用户处置插件接线 M6a，M1 不接线 |
| `kernel/plugin.h` | kernel supply / M0 冻结 + L0-02 | 仅新增 `lvmps_plugin_loader_resolve`（增量；ACTIVE 插件可选符号解析；不解释符号；不暴露给用户 ABI） |
| `README.md` | — | 分层/成熟度、M1 契约摘要、绑定配方、无假桩、契约变更 L0-01/L0-02 登记 |

## 2 关键契约决策

### 2.1 用户插件 ABI（C 直接插件）

- 用户插件 .so 导出 `lvmps_user_plugin_v1` → `lv_user_plugin_desc`；hook 族位仅 ABI 表面、非权限类别。`LV_PLUGIN_HOOK_CHECKER/AUTH/DISPOSAL` 对应导出 `lvmps_checker_v1` / `lvmps_auth_v1` / `lvmps_disposal_v1`；`BUSINESS/META` 要求 `desc.call` 非空。loader（meta）校验 mask 与导出符号一致；`struct_size` 必须 ≥ 当前描述符大小。
- `lv_user_call`（op/subject/target/mode/effect_kind/args/out/timeout）由 meta loader 从 `lv_gate_request` 适配并作为 gate 目标回调调用；M1 args 为空（协议负载 M3），效果以 target 回调/输出/计数观察。`lv_user_call_result` 的 outcome 显式；NONE/非法→UNKNOWN（gate 记 UNKNOWN 事实，不报完成）；非 OK status 不推断未发生；输出缓冲不足 `LV_E_ARENA_FULL` + `out.len=required` + NOT_PERFORMED。
- C 直接插件是普通插件：无翻译桥、无豁免；同进程 M1 为宿主受信 C，不声称不可信隔离（M8）；不取得机制表/内部指针/内核地址；任何受治理效果仍过 gate。嵌套受治理调用/用户元协议面 M3。
- `plugin/auth.h`、`plugin/disposal.h` 仅冻结形状与失败/边界语义；用户 auth 绑定 M4、处置插件 M6a，M1 不接线。

### 2.2 类型注册与类型系统

- 记录形状：`lv_type_registration`（请求，借用的字符串/数组在成功时被复制）→ `lv_type_record`（记录，指针由 type system 持有）。字段：type_id/type_version/handle_type_tag/type_id_name、model/scope/checker(ref)/composition/ownership；记录含由 type system 填充的 `lv_checker_binding`（id/hash/version/content_hash/path_class/budget/deps/BASE_ROOT flag）与计算出的 content_hash。
- 版本不可变：同 (type_id,type_version) 相同内容幂等、不同内容 `LV_E_TYPE_MISMATCH`；模型/范围/检查器/构成/ownership/依赖任一变化必须新版本；旧版本保留可查，状态可标 SUPERSEDED 但不可改写；版本号不推定顺序（M2 快照语义）。
- 基础目录：`LV_BASE_TYPE_MEMORY/CPU/GPU/PATH/HANDLE/QUOTA/EFFECT/OWNERSHIP/SERVICE/EXTERNAL_IO/EXEC`（0x1001–0x100B 保留区间；`LVMPS_BASE_TYPE_*_NAME` 宏给出规范名）。`lvmps_base_type_catalog()` 返回 11 项，`required=1` 为 M1 必需根：**memory、cpu、handle、ownership**；其余（GPU/path/quota/effect/service/external_io/exec）已列目录、可用时注册，M1 证据不得把未注册项当已实现。
- 根/自证分相：`seal` 前只准 `LV_TYPE_ORIGIN_BASE_ROOT` 注册基础检查器/类型（基础 ID、tag==ID、基础名；需 rooted 基础检查器）；`seal` 要求至少一个基础根检查器且 catalog 必需要素全部登记；seal 后 base 注册/base ID/base tag/base 名一律拒绝（`LV_E_NOT_READY` / `LV_E_OUT_OF_SCOPE`），只准 USER 注册（handle_type_tag>=0x2000、type_id 非 base 区间、tag 不与其他 type_id 冲突；同 type_id 多版本可共享 tag）。用户检查器须依赖闭合、版本匹配、拓扑已注册且依赖链到 base-root（无根/自环/互证环/缺失拒绝）；用户类型须绑定 rooted 检查器、至少一个已注册成员且构成链到 base 类型。候选自批（base 声明/基础 ID 复用/基础名伪造）拒绝。
- CIC 最小判定：`register_type` 经固定点 judge 调 `decider_cic` 校验模型（`LV_JUDGE_TYPE`、view_codec=`LVMPS_TYPE_MODEL_VIEW_CODEC_V1`、view=规范模型字节、M1 空 facts、预算 STEPS=200000/BYTES=65536/DEPTH=128）；PROBLEM→`LV_E_TYPE_MISMATCH`，UNDECIDABLE/缺 decider/预算→`LV_E_UNJUDGED`（保留 reason/budget），错误传播；绝不 LEGAL on error。
- 类型检查 hook：`kplug.type_system` init 注册 fast CHECK hook；以 target handle 类型标签（`request.target_type` 非零优先，否则 `target.type`）+ `request.versions.type_version` 解析类型并调用绑定检查器；未知类型/版本、检查器缺失/出错/UNDECIDABLE/非法 verdict 一律不通过；type hook 不执行约束/处置。M1 facts 为空（facts_codec=0）；M2 可定义操作事实 codec。
- 错误映射见 `kernel/type.h` 头注释（invalid→E_INTERNAL、phase→E_NOT_READY、缺项/无根/缺依赖/成员→E_OUT_OF_SCOPE、缺检查器/缺模型范围构成 ownership→E_TYPE_MISMATCH、版本/hash/tag/内容冲突→E_TYPE_MISMATCH、CIC→E_TYPE_MISMATCH/E_UNJUDGED、未知查询→E_OUT_OF_SCOPE）。
- content_hash：M1 用 FNV-1a 64（与 M0 证据/身份哈希一致，明确非密码学内容地址；M2 可经新格式/版本引入 SHA-256 等，不改 M1 版本语义）。`lv_checker_ops.content_hash` 是 checker 内容哈希（非零、不透明、不重算，只校验 ops/record/binding 一致）；`query.content_hash` 是类型注册内容哈希（消除 M0 暂定注释的循环定义）。

### 2.3 Ownership 派生与基础目录

- `lv_type_ownership` 声明五维（resource/effect/lifecycle/definition/domain）、默认所有者/派生规则、转移规则、END 动作、持有者义务；dimensions 非零且为五维子集，default_owner 非空，至少一条转移/END/义务/派生规则。类型层只判允许性；实际所有权变更由内核资源/所有权机制执行（M2/M4 完整执行，M1 为声明性描述 + 注册校验）。
- 基础类型定位为资源与所有权根：memory（缓冲/容量/可访问范围）、cpu（计算配额）、handle（句柄/代际/模式）、ownership（所有者/转移/END）为 M1 必需；GPU/路径/额度/效果/服务/外部 I/O/执行入口为目录扩展项（按可用性注册）。

### 2.4 约束/编译允许视图

- 视图格式/版本可扩展：view_format/entry_format/entry_size + 保留字段；M1 仅接受 `LVMPS_ALLOW_VIEW_FORMAT_M1=1` / `ENTRY_FORMAT_M1=1` / entry_size=sizeof(lv_allow_entry)，其余 `LV_E_TYPE_MISMATCH`。M2/M4 新格式使用新 format 常量与扩展字段，不重解释 M1 字段；constraint_version/view_epoch 语义与 gate 对接保持；旧视图/版本记录不因扩展失效。
- M1 允许键 =(effect_kind, target_type)（gate request 无 op_kind；读=`LV_EFFECT_NONE`、状态写=`LV_EFFECT_STATE`；target_type=0 任意、effect `LVMPS_ALLOW_ANY` 任意；max_units=0 无逐操作上限）。明确不固定 grant/ACL/capability/P-T-B-L 结构。
- 判定：DENY 优先→PROBLEM/OUT_OF_SCOPE；显式空集（count=0）→PROBLEM/OUT_OF_SCOPE；缺键（count>0 无匹配）→UNDECIDABLE/MISSING_COVERAGE；匹配 allow 且 reserved_units≤max_units（或 0）→LEGAL，超限→PROBLEM/OUT_OF_SCOPE；缺视图/版本不符失败关闭（UNDECIDABLE）。gate 映射 PROBLEM→E_OUT_OF_SCOPE、UNDECIDABLE→E_UNJUDGED，保留 diag.reason。
- 同一提交边界：约束检查在 gate hook（锁外）；版本复核、配额/在途预留、一次性票据在 gate 提交点（M0 已实现并验证）；hook 内版本变化由提交点返回 `E_CONSTRAINT_CHANGED`，无票据/无预留/零回调。总额度/在途由 Cell quota_units/max_inflight 与 gate 提交保证；entry max_units 为逐操作上限（hook 校验，不自行预留/改状态）。
- 操作：compile 赋非零 view_id、单调 view_version、内容哈希；install(task,view_id,view_version) 绑定受限任务并赋 view_epoch（每次 install 递增）与 constraint_version=view_version；get_binding 缺失 E_NOT_READY；uninstall 移除。未知视图/任务错误映射见头注释。

### 2.5 内核默认授权最小

- M1 明确的最小策略：**显式 `LV_AUTH_BINDING_KERNEL_DEFAULT` 绑定**（policy_version/binding_gen/task_gen 非零，服务分配单调 auth_version）是放行前提；缺绑/损坏/版本不符→UNDECIDABLE/AUTH_MISSING（gate E_UNJUDGED），不回退放行；"缺失"（get_binding E_NOT_READY）与显式默认可区分。范围/允许集合由编译允许视图与类型判定承担；授权结构不固定；完整 P/T/B/L、多来源独立授权、父级不构成上限、用户授权插件绑定、非受限授予与恢复属 M4。
- AUTH hook 只做绑定校验，不评估 allow set/quota/type，不修改其他服务；USER_PLUGIN 绑定与非受限任务 M1 拒绝。

### 2.6 用户 C 插件装载

- `lv_meta_loader_ops`：load_user 接受任意路径的真实 C 用户插件 .so（探针可自编，不依赖实现夹具）；校验 ABI/符号/hooks/id/hash/version，建受限 Cell，init/fini 清理；失败不报半启用。get_user 未知 E_STALE_HANDLE；unload_user 在途/活子代 E_DRAINING、fini 失败保留可重试；count_user；get_target 返回 `lv_gate_target_fn`+ctx（探针传给 `lvmps_gate_invoke`）；get_checker_ops 供用户 checker 注册走 root 链（USER checker 依赖 base checker，见 §2.2）。
- 装载不等于授权：调用仍经 gate + 类型/约束/授权 binding；用户插件不能顶替初材/基础类型/基础检查器。

### 2.7 初始材料清单与启动接口

- 清单（依赖偏序即顺序）：meta_loader(无)→kernel_auth(meta_loader)→type_system(kernel_auth)→decider_cic(type_system)→base_checkers(decider_cic)→base_types(base_checkers)→constraint(base_types,kernel_auth)；均 M1 必需（required=1, available=1, expected_version=1）。boot_update required=0/available=0（M6c 保留）。
- `lvmps_initial_catalog()` 返回静态目录；`lvmps_initial_plan_validate(plan,image,diag)` 校验必需齐全/无重复未知保留项/顺序满足依赖/artifact 非空且在 ProgramImage.artifacts 中/path 非空（image 可 NULL 仅查顺序完备）；不重排、不猜测路径。
- `lvmps_boot_load_initial_group(boot,plan,&services,records,cap,&count,diag)`：仅 STAGING；按 plan 顺序经 `lvmps_boot_load_initial`（kernel loader，expected id/hash/version）装载；全部成功后经 `lvmps_plugin_loader_resolve` 解析 7 个服务符号（见下），依次调 base_checkers.install(ts)、base_types.install(ts)、ts.seal()，填 `lv_initial_services{meta_loader,kernel_auth,type_system,constraint,type_decider}`；任一步失败→已装载材料逆序卸载（fini/Cell/记录 FAILED）、boot FAILED、services 清零、无 ACTIVE；out_count 反映失败前已装载数，out_records 按容量写记录。成功后可 `lvmps_boot_commit`（CHECKED→COMMITTED→ACTIVE）。
- 服务导出符号：`lvmps_meta_loader_ops_v1`、`lvmps_kernel_auth_ops_v1`、`lvmps_type_system_ops_v1`、`lvmps_decider_cic_v1`（const lv_decider *）、`lvmps_base_checkers_ops_v1`、`lvmps_base_types_ops_v1`、`lvmps_constraint_ops_v1`；base_*_ops.install(ctx, ts, diag) 由 group load 调用。
- 宿主接线：loader config 提供 gate（max_hooks>=3；required_hook_kinds 含 CHECK|AUTH）、cells、handles、faults、arena、judge；decider_cic init 绑 LV_JUDGE_TYPE 到 env->judge；type_system/constraint/kernel_auth init 向 env->gate 注册 fast CHECK/CHECK/AUTH hook。缺 hook/decider 失败关闭。可观察面：out_records/loader get/count、boot status、各服务 stats、gate stats/diag、fault log（M0 公共面）。
- 构建与链接（lead M1 冻结评审裁定，2026-12-18）：采用**宿主导出符号 + 静态库 whole-archive**，M1 不引入共享库。宿主/测试/探针以 `-Wl,--whole-archive $(BUILD)/v111/liblvmps_v111.a $(BUILD)/v111/libcic.a -Wl,--no-whole-archive -rdynamic -ldl -lm -pthread` 链接；初材 `.so` 以 `-fPIC -shared` 构建且**不链接**两库，对 `lvmps_*/lz2_*` 的引用在 dlopen 时由宿主导出符号解析，同一进程只有一份状态（boot generation/clock 不分叉）。源/目标约定见 §4。

### 2.8 M1 受限任务绑定配方（无独立 task.h）

- M1 不新增 task.h：任务即受限子 Cell（`lvmps_cell_core_add(parent, mode=RESTRICTED, quota_units, max_inflight)`，READY→RUNNING；停止用 DRAINING，新准入被门拒 E_DRAINING）。
- 顺序：选定/注册类型 → constraint.compile/install(task,...) → kernel_auth.bind(task,{KERNEL_DEFAULT,policy_version,binding_gen,task_gen}) → `lvmps_gate_set_versions(task,{view_epoch,service_gen,binding_gen,task_gen,type_version,auth_version,constraint_version,disposal_version=0})` → 目标 handle（type=类型 tag、mode=RESTRICTED）→ `lvmps_gate_admit/finish` 或 `lvmps_gate_invoke`（C 用户插件用 meta loader get_target 的 fn/ctx）。service_gen 调用方取非零；binding_gen/task_gen 与 auth binding 一致；view_epoch/constraint_version 取 allow binding；type_version 取目标类型版本。
- M1 最小闭环使用 `LV_EFFECT_NONE`（读/计算/目标回调计数与输出可观察）；STATE/EXTERNAL 在 M0 gate 仍需 disposal_ref+version+DISPOSAL hook，M1 未接处置绑定→按 M0 拒绝（M6a 完整处置/outbox）。默认处置 = 阻断 + M0 故障事实（BLOCKED；UNKNOWN 结算记 UNKNOWN），不豁免、不报完成。

### 2.9 错误/诊断口径摘要

- 闭集沿用 common.h（不扩码）；具名原因用 lv_reason。各 M1 服务在对应头注释给出映射表；关键可区分项：缺键（MISSING_COVERAGE/E_UNJUDGED）vs 显式空集/DENY/越界（OUT_OF_SCOPE/E_OUT_OF_SCOPE）vs 版本不符（VERSION_MISMATCH/E_CONSTRAINT_CHANGED 于 gate）vs 缺授权绑定（AUTH_MISSING/E_UNJUDGED）vs 检查器/模型不可用（CHECKER_UNAVAILABLE/E_UNJUDGED）；diag.budget_kind 区分预算。
- 拒绝零回调/零预留/零效果与失败关闭沿用 M0 gate 保证；故障日志满时 gate 仍失败关闭并标 `LV_DIAG_FLAG_FAULT_UNRECORDED`（M0 已实现）。

## 3 契约变更登记

| 编号 | 变更 | 状态/影响 |
|---|---|---|
| L0-01（M0） | `lvmps_git_read_file` 改 `lv_bytes_out *out` | 既有，无改动 |
| **L0-02（M1）** | `kernel/plugin.h` 新增 `lvmps_plugin_loader_resolve(loader,load_id,symbol,out)` | lead 已批准；增量；只在 ACTIVE 插件解析可选导出符号；未知 load id E_STALE_HANDLE、非 ACTIVE E_NOT_READY、缺符号 E_OUT_OF_SCOPE/MISSING_COVERAGE、空参 E_INTERNAL；不改既有 loader/用户 ABI 语义 |
| M1 新增头 | `type.h` + `kernel/{type,constraint,auth,meta,initial}.h` | M1 冻结（待 lead 审核）；M2/M4/M6a 经格式/版本扩展 |
| plugin 头冻结 | `plugin/{plugin,checker,auth,disposal}.h` M1 冻结 | plugin.h 增 struct_size/call 与 call/outcome；checker.h 复用 type.h 的 dep/budget/path_class（原名不变）；ops.content_hash=checker 内容哈希、query.content_hash=类型注册内容哈希；auth/disposal 仅语义澄清 |
| 用户/内核面隔离 | 新增 type 层；kernel/type.h 可包含 plugin/checker.h；user-facing 头不包含 kernel/ | 由 check-headers.sh 强制 |
| **L0-03（M1 实现期）** | `plugin/checker.h` 的 `lv_checker_ops` 增加 `lv_checker_budget budget`（content_hash 后、dependencies 前）；checker 显式声明非零 steps/bytes/depth；type system 校验并复制、无默认预算；零/缺失→`E_TYPE_MISMATCH`/`MISSING_COVERAGE` | lead 在 M1 实现期裁定（见 `v111-m1-contract-review.md`）；修正冻结语义中“声明预算”与结构缺字段的不一致；不影响其它公共契约；m1-types 已按新头实现/测试，m1-verifier 夹具需同步声明 budget |

## 4 构建/源布局约定（交 lead/build owner；本代理未改 Makefile）

- 初材源：`src/v111/plugins/initial/kplug_meta_loader.c`、`kplug_kernel_auth.c`、`kplug_type_system.c`、`kplug_decider_cic.c`、`kplug_base_checkers.c`、`kplug_base_types.c`、`kplug_constraint.c`；**从 `V111_SRC` 自动发现中排除 `src/v111/plugins/**`**（包装源不作为库对象编译，避免重复入口符号）；服务实现代码放各 lane 模块目录并编入宿主库；包装源只导出 `lvmps_kernel_plugin_v1` 与对应 ops 符号（可调用宿主导出的内部实现）。
- 初材产物：`$(BUILD)/v111/kplug/kplug_<name>.so`（<name> = plugin_id 点换下划线：kplug_meta_loader.so 等；`make v111-plugins` 构建）；entry `lvmps_kernel_plugin_v1` + 对应服务符号（§2.7）。ProgramImage.artifacts 的 artifact 名 = 基名；`lv_initial_material_entry.artifact` 同名；path = `<kplug_dir>/<artifact>`。测试编译宏：`-DLVMPS_V111_KPLUG_DIR='"$(abspath $(V111_BUILD)/kplug)"'`；探针亦可用同名环境变量 `LVMPS_V111_KPLUG_DIR` 覆盖。失败注入：探针复制真实 kplug 目录到 `/var/tmp` 后损坏/移除后序 `.so`，并将 `LVMPS_V111_KPLUG_DIR` 指向副本，不改仓库构建产物。
- 用户示例 C 插件：`examples/v111/user_plugin_demo.c`（或测试夹具；导出 `lvmps_user_plugin_v1`，按 hooks 导出 checker 等）；单独 `-fPIC -shared -Iinclude` 构建、不链接宿主库；产物目录 `$(BUILD)/v111/examples/`（构建规则由 build owner 定）；探针可自编任意路径 .so，不依赖实现夹具。
- 链接（lead 裁定）：宿主导出符号 + whole-archive（命令见 §2.7）；初材 `.so` 不链接 `liblvmps_v111.a`/`libcic.a`；M1 不引入共享库。真实 `lvmpsd`/独立宿主同样须 whole-archive 链接两库并 `-rdynamic`（M8 可迁移共享库，保持契约）。
- 初材 7 个 .so + 示例用户插件构建规则由 build owner 承接（m0-contract task-21：`v111-plugins` 目标、`plugins/initial` 排除、tests/probes 链接 flags、`LVMPS_V111_KPLUG_DIR`、harness 更新）；本代理只给出约定，不改 Makefile/scripts。

## 5 契约检查与验证证据

### 5.1 更新内容

- `tests/v111/harness/contract_check.c`：包含全部 25 头；新增 M1 编译期 _Static_assert（CIC 模型常量、预算深度、基础 ID/保留区间/计数、origin/base-root flags、ownership 五维、checker path、allow view 格式/上界/ANY/DENY、auth binding 种类、初材 ID 与 7 必需、user outcome、hook 位、各服务 ABI 版本）与运行期符号名字符串检查（test_m1_symbol_names）；不调用未实现 M1 服务符号、不伪造通过。
- `tests/v111/harness/check-headers.sh`：25 头逐个 C17 -Werror 自包含；必需头集合；拒绝引号/内部 include；强制 user-facing 头不得含 <lvmps/kernel/...> 或 lv_mechanism_table/lv_kernel_plugin_env/lv_gate */src/v111/internal/ 表面。
- `tests/v111/harness/README.md`：更新 contract_check/check-headers 描述与 M1 口径；**保留** m0-contract 的 CIC 构建/harness 20 项节（未整文件覆盖）；run-build-checks.sh/runner-selftest.py 未由本代理改动（m0-contract 所有）。

### 5.2 WSL 实跑（2026-12-18，仓库 /mnt/c/Users/xingg/Desktop/lv-MPS，独立 BUILD）

| # | 命令 | 结果 |
|---:|---|---|
| 1 | `make check-ascii` | RC=0；OK ascii: 57 files (Makefile, scripts, include/lvmps/*.h, src/v111/**/*.c, tests/v111/harness) |
| 2 | `make BUILD=/var/tmp/lv-mps-m1c-check v111-check` | RC=0；[contract-check] PASS: 89 checks；[headers] PASS: 25 public headers compile standalone (C17, -Werror); required set present; user/kernel surface separated |
| 3 | `make BUILD=/var/tmp/lv-mps-m1c-harness v111-harness` | 契约相关项 PASS（`contract-check 89`、`headers 25/25`、构建隔离项）；**harness 在 m0-contract 的 CIC 编译 flag 检查项失败**（`FAIL: CIC compile flags wrong (std=c11 lines=0 ...)`），属 task-20/build owner 范围，非 M1 契约改动；已同步 m0-contract/lead；不把 harness 记通过 |
| 4 | `make check-doc` | 初跑因 MISS audit/implementation/v111-m1-cic-build-report.md（task-20 报告未落盘）失败；该报告落盘后复跑 RC=0（`OK docs: current v1.11 layout consistent`） |

### 5.3 说明与限制

- check-ascii 覆盖新头（ASCII-only 通过）；check-headers.sh 独立运行亦 PASS 25/25。
- v111-harness 实跑（日志 `/tmp/m1c-harness.log`）：`contract-check 89` 与 `headers 25/25` 在 harness 内 PASS；失败仅在 m0-contract 的 CIC flag 检查项 `[harness] FAIL: CIC compile flags wrong (std=c11 lines=0 std=c17 lines=0 src/v111 lines=0)`，该脚本归 m0-contract/task-20，本代理未改；已通知 m0-contract/lead。harness 其余构建项在其修复后由 lead 复跑确认；本报告不把 harness 记通过。
- 本任务**未**实现 lvmps_base_type_catalog/lvmps_initial_catalog/lvmps_initial_plan_validate/lvmps_boot_load_initial_group/lvmps_plugin_loader_resolve 与各初材服务；这些符号在 M1 实现 lane 前不存在属预期，不得以桩补齐。未执行 M1 独立验证（m1-verifier 待冻结头对接）。

## 6 并行协调记录

- **lead（17:00 前后）**：认可总体方向；明确 7 项必需初材与 boot_update 归 M6c；允许视图须带格式/版本可扩展、不固定唯一结构、保留 DENY/空集/缺键与 gate versions 对接；批准 L0-02；call/outcome 需表达四态与拒绝原因；初材/示例 .so 构建由 m0-contract 承接、本代理在报告给约定；其余按拟案。本报告据此落盘待审核冻结。
- **m1-cic（16:45/17:00）**：已对齐不新增 CIC 公共头；decider_cic 实现 lv_decider（LV_JUDGE_TYPE），init 绑 env->judge 并导出 lvmps_decider_cic_v1；type.h 定义模型 ref/格式/编码/FNV 哈希/judge view codec/预算常量；base_types 需其内部 lvcic-model helper 构造最小合法模型；不改 public headers/Makefile/我写区。
- **m1-verifier（16:45–17:05）**：已发头计划与对接点（初材/类型/约束/auth/meta/任务/故障口径），并逐项答复：初材 .so 命名/位置与 artifact/path 映射；load_user 接受任意路径 C 插件；gate 版本元组设置顺序与 binding_gen/task_gen 与 auth 绑定一致；checker content_hash 约定与自建 USER checker/type 走 base root 的合法路径；M1 必需基础类型集合；M1 默认处置/effect NONE/处置插件 M6a 未接线。头已落盘，待其编译对接。
- **m0-contract（17:03–17:10）**：其看到的 3 个头错误来自本代理 17:00–17:03 中间状态（type.h 已写、checker.h 未去重、meta.h 注释未修），均已修复并 WSL v111-check PASS；已同步 check-headers.sh 归我、run-build-checks.sh 归其、harness README 合并保留 CIC 节；初材/共享 lib 状态构建问题其已转报 lead（超出 task-20），最终由 lead M1 契约冻结评审裁定为宿主导出符号 + whole-archive（见 §4 补记）。

## 7 未完成/未覆盖与风险（显式保留）

1. **实现未开始**：M1 初材 7 个 .so、示例 C 用户插件、kplug.type_system/constraint/kernel_auth/meta_loader 实现、lvmps_initial_*/lvmps_base_type_catalog/lvmps_plugin_loader_resolve 均由 M1 实现 lane 落地；本任务不写实现/桩。
2. **未验证**：未跑 M1 真实闭环/独立探针；未关闭任何 MPS/G 门；未执行性能/隔离/持久化/CIC 完整前端（M2+）。check-doc 已随 task-20 报告落盘转绿（见 §5.2）；v111-harness 的 CIC flag 检查项归 task-21/m0-contract 处理。
3. **初材/用户插件构建**：lead 已裁定（宿主导出符号 + whole-archive；初材不链接两库；`$(BUILD)/v111/kplug/` 产物；包装源 `src/v111/plugins/initial/` 从自动发现排除；`make v111-plugins`；`LVMPS_V111_KPLUG_DIR`），由 m0-contract task-21 落地；在 task-21 完成前 `v111-harness`/初材探针的构建项可能失败（当前 harness 还受 CIC flag 检查项影响），不据此判契约失败。
4. **CIC 规范模型编码**：公共头只定 lv_cic_model_ref（formats/bytes/hash）与 judge 调用口径；lvcic-model 具体编码与 base_types 最小模型 helper 由 m1-cic/实现 lane 在内部头约定（公共头不出现 lz2_*）；若 base_types 无法构造合法模型，seal/类型注册会失败关闭（可见而非假通过）。
5. **M1 范围边界**：用户 auth 绑定与多来源/非受限/恢复 M4；用户处置插件/STATE-EXTERNAL 处置绑定/outbox/持久故障 M6a；类型快照/恢复/完整 CIC 前端/判定池 M2；协议/装配/用户元协议 M3；Python 桥 M7；不可信隔离 M8。M1 证据不得外推。
6. **能力/资源边界**：M1 类型检查 facts 为空（facts_codec=0）；checker 预算为声明式（M1 不测步数，超预算由 checker 返回 UNDECIDABLE/BUDGET_EXHAUSTED；MPS-43 完整插桩属后续）；allow entry 键为 (effect_kind,target_type) 而非协议 op-kind（M2/M3 扩展）。
7. **基础类型集合**：M1 必需根暂定 memory/cpu/handle/ownership（lead 可调整）；GPU/path/quota/effect/service/external_io/exec 为目录扩展项，M1 未实现项须在 M1 证据中登记未覆盖，不冒充。
8. **未提交**：按规则无 commit/push；公共头/契约待 lead 审核冻结；冻结后变更须显式契约变更（版本/兼容/测试/证据/通知 lane）。

## 8 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make check-ascii
make BUILD=/var/tmp/lv-mps-m1c-check v111-check
make BUILD=/var/tmp/lv-mps-m1c-check v111-harness   # 注意并行构建锁；harness 归 m0-contract
bash tests/v111/harness/check-headers.sh
make check-doc                                     # 依赖 audit/implementation/v111-m1-cic-build-report.md（task-20）
```

## 9 待 lead 审核/裁定事项

1. **冻结 M1 公共头与契约**：type.h、kernel/{type,constraint,auth,meta,initial}.h、plugin/* 终稿、L0-02；README/本报告登记；交各 lane 与 m1-verifier 对齐。
2. **基础类型 M1 必需集合**：确认 memory/cpu/handle/ownership 为必需根、其余为目录扩展项（§2.2/§7.7）。
3. **初材顺序**：确认 base_checkers → base_types（根检查器先于类型注册）与 decider_cic → base_checkers 依赖序（与架构表中“base_types/base_checkers”并列的写法差异，理由：类型注册校验要求检查器已登记）。
4. **内容哈希口径**：M1 用 FNV-1a 64（非密码学），M2 可经新格式引入更强内容地址；确认可接受。
5. **内核默认授权最小口径**：显式 kernel-default 绑定 + 约束允许视图/类型判定；完整 P/T/B/L 与多来源 M4；确认 M1 证据按此口径（不把该最小实现宣称为完整授权模型）。
6. **构建/链接方案**：已由 lead M1 契约冻结评审裁定（宿主导出符号 + whole-archive；`$(BUILD)/v111/kplug/`；`LVMPS_V111_KPLUG_DIR`；初材不链接两库；M1 不引入共享库），见冻结评审 §2；待 m0-contract task-21 落盘与 lead 复跑。
7. **check-doc 依赖**：audit/implementation/v111-m1-cic-build-report.md（task-20）需落盘以便 check-doc 全绿；本任务未越权创建。
8. **M1 实现 lane 派发**：建议按初材/类型与 CIC/约束与授权/用户插件与任务闭环拆分，写区互斥；本契约已给出服务边界与观察面，m1-verifier O1–O8 可直接对接。

## 10 交付清单

- 公共头：include/lvmps/type.h；include/lvmps/kernel/{type,constraint,auth,meta,initial}.h；终稿 include/lvmps/plugin/{plugin,checker,auth,disposal}.h；include/lvmps/kernel/plugin.h（L0-02）；include/lvmps/README.md。
- 契约检查：tests/v111/harness/contract_check.c、tests/v111/harness/check-headers.sh、tests/v111/harness/README.md（保留 CIC 节）。
- 报告：本文件 audit/implementation/v111-m1-contract-report.md。

## 11 冻结后补记（2026-12-18，lead M1 契约冻结评审）

- Lead 审核通过并冻结 M1 公共头/契约，见 [v111-m1-contract-review.md](v111-m1-contract-review.md)：接受 type/kernel/plugin 头、L0-02、基础必需根 memory/cpu/handle/ownership、初材顺序、FNV-1a 64 M1、最小默认授权、允许视图可扩展口径；未改头。
- **路径/链接覆盖（本报告 §2.7/§4 与 README 已同步更新）**：初材产物统一 `$(BUILD)/v111/kplug/kplug_<name>.so`（不是 `plugins/`）；包装源 `src/v111/plugins/initial/` 从 `V111_SRC` 自动发现排除；M1 采用**宿主导出符号 + 静态库 whole-archive**（`-Wl,--whole-archive liblvmps_v111.a libcic.a -Wl,--no-whole-archive -rdynamic`），初材 `.so` 不链接两库，M1 不引入共享库；`make v111-plugins`、`LVMPS_V111_KPLUG_DIR`；用户示例 `examples/v111/user_plugin_demo.c` 产物 `$(BUILD)/v111/examples/`。
- 构建规则由 m0-contract task-21 承接；实现由 task-22–task-25、task-18 并行推进；验证由 m1-verifier task-19 按冻结头 + kplug 约定适配。本代理 task-17 收口，不再改头/实现。
- **task-23（m1-types）完成确认（20:10 后）**：8 项失败已修，当前树 `v111-test` **118/118 PASS**（unit 37/37、negative 57/57、adversarial 24/24；日志 `/var/tmp/lv-mps-m1-types-v111-test.log`；`check-ascii`/`check-doc` OK；报告 `audit/implementation/v111-m1-types-report.md`；task-23 complete、测试树停写）。CIC 两例为测试在 get_type/stats 后读被覆盖的 diag；deep 140 层模型实际命中 `CUT_DEPTH→DEPTH_EXCEEDED/DEPTH`；concurrent_hook 为测试复用同名 checker。L0-03（`lv_checker_ops.budget`，lead 在实现期裁定）已按新头实现；本报告 §3/README 已补记 L0-03。已通知 m1-cic 复跑刷新 `/var/tmp/lv-mps-m1-cic-final-evidence.log`。
- **task-18 最终复跑（m1-cic，20:24，`BUILD=/var/tmp/lv-mps-m1-cic`）**：`v111-plugins` `PLUGINS_RC=0`（7 初材 wrapper + 7 examples）；`v111-test` unit 37/37、negative 57/57、adversarial 24/24，**total=118/118 PASS，`TEST_RC=0`**；CIC 20 项全部 PASS；日志 `/var/tmp/lv-mps-m1-cic-final-evidence.log`；m1-cic 报告 §5.2 已记；task-18 保持 completed。至此 M1 契约/构建/实现/测试层面的集成复跑在本报告记录范围内全绿；M1 独立验证（m1-verifier task-19 真实 ABI 探针与证据）与 M1 出口评审仍以 lead/m1-verifier 为准，本报告不代替之。
- **task-18（m1-cic）完成确认（18:17）**：`src/v111/plugins/initial/kplug_decider_cic.c` 导出 `lvmps_kernel_plugin_v1` + `lvmps_decider_cic_v1`；init 校验 `env->judge` 并 `lvmps_judge_bind(..., LV_JUDGE_TYPE, ...)`，缺 judge/绑定失败/重复实例失败关闭；fini 解绑可重试；`view_codec=1`、`facts_codec=0`/空 facts、预算 200000/65536/128；三态以 `status=LV_OK+verdict` 返回（错误不 LEGAL），type_system 侧按 `kernel/type.h` 映射 PROBLEM→`E_TYPE_MISMATCH`、UNDECIDABLE→`E_UNJUDGED`——与冻结契约一致。lvcic-model helper 位于 `src/v111/cic/cic.h`（`lvcic_model_build_minimal/lvcic_model_encode/lvcic_model_hash`），base_types 可 include `cic/cic.h`（`-Isrc/v111`）；规范/样例见 `src/v111/cic/README.md` §1 与 `m1-samples.txt`。报告：`audit/implementation/v111-m1-cic-report.md`。本代理未改其文件。

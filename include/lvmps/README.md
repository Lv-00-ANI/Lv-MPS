# include/lvmps — v1.11 公共契约唯一声明点

本目录是 lv-MPS v1.11 公共 ABI 的唯一声明点。除本目录外，任何头文件不得被 lane 当作公共契约使用；用户插件、内核插件、桥与宿主/控制面只经这里的声明协作。实现位于 `src/v111/`，内部头位于 `src/v111/internal/`（不进入公共 ABI）。本目录不写策略、类型目录实例、业务语义或内部可变结构。

## 分层

| 层 | 头文件 | 面向 | 成熟度 |
|---|---|---|---|
| common | `common.h` | 全部 | M0 冻结 |
| abi | `abi.h` | 全部（句柄/版本化值/ABI 兼容） | M0 冻结 |
| type | `type.h` | 类型系统、检查器、类型权威（共享声明数据，无内部指针） | **M1 冻结 + M2 增量**：M2 增 ownership 扩展、规范类型快照容器、编译检查视图、TypePin、M2 上界/诊断 token；M1 字段/语义不变 |
| protocol | `protocol.h`（M3 新） | 协议/元协议声明数据、模块组、哈希规范、兼容性三态（共享，无内部指针） | **M3 冻结**（不 include `kernel/`；L0-08） |
| kernel | `kernel/fixed_point.h`、`judge.h`、`channel.h`、`cell.h`、`gate.h`、`fault.h` | 机制内核与内核 C 插件 | M0 冻结 |
| kernel supply | `kernel/mechanism.h`、`plugin.h`、`image.h`、`git.h`、`boot.h` | 内核插件、Stage-0、供给原语 | M0 冻结；`kernel/plugin.h` 在 M1 仅增 `lvmps_plugin_loader_resolve`（L0-02）；`image.h`/`git.h` 在 M6b 追加发布清单/签名引用与 git 写入/段归档（L0-11） |
| kernel M1 服务 | `kernel/type.h`、`constraint.h`、`auth.h`、`meta.h`、`initial.h` | 初材内核插件（type_system/constraint/kernel_auth/meta_loader）、Stage-0 启动与服务装配 | **M1 冻结 + M2/M4 追加**：`kernel/type.h` 追加 M2 操作（快照/current/TypePin/编译视图），`LVMPS_TYPE_SYSTEM_API_VERSION=2`；`kernel/auth.h` 追加 M4 完整内核默认授权模型（API=1，L0-10）；`constraint/meta/initial` M1 语义不变 |
| kernel M2 服务 | `kernel/cic.h`（新） | kplug.decider_cic 的判定池/缓存/配置版本/边界能力观察面 | **M2 冻结**（可选导出 `lvmps_decider_cic_ops_v1`；M1 `lvmps_decider_cic_v1` 不变；不暴露 lz2_*） |
| kernel M3 服务 | `kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h`（新） | 协议系统、九阶段装配、槽位/稳定代理、交接、任务生命周期、retire/引用保护、MPS-21 单元/根/层号 | **M3 冻结**（API=1；L0-08/L0-09） |
| kernel M4 服务 | `kernel/{binding,modes}.h`（新） | 关键绑定结构记录/规范编码、模式授予服务与跨模式检查 | **M4 冻结**（API=1；L0-10） |
| kernel M5 服务 | `kernel/{views,deps,revocation}.h`（新） | 依赖边/视图/稳定代理/变化键刷新、撤销编排/独立性策略/四栏报告 | **M5 冻结**（API=1；L0-13；`revocation.h` 依赖 M6a `effect.h` 兼容快照） |
| kernel M6a 服务 | `kernel/{effect,outbox,disposal}.h`（新）+ `kernel/fault.h`（追加） | 效果记录/影子与逆/补偿、outbox at-least-once/未知不完成、处置插件宿主、完整故障事实/默认动作/审计/报告 | **M6a 冻结**（API=1；L0-14；M0 fault 最小 API 与 layout 不变） |
| kernel M6b 服务 | `kernel/{store,recovery,artifact}.h`（新） | 存储三平面/日志/缓存/归档、恢复编排、制品/可复现构建/发布清单 | **M6b 冻结**（API=1；L0-11） |
| kernel M6c 服务 | `kernel/{update,process,host,trust}.h`（新） | A0–A3 更新/回滚/代际、控制进程与 xproc/共享内存 ABI、Stage-0 host 监督、信任锚/隔离部署 | **M6c 冻结**（API=1；L0-16；kernel-only，不加入 user-surface） |
| kernel M10 服务 | `kernel/ownership.h`（新，第 53 头）+ `kernel/{fault,gate,assembly,update,type,initial,auth,unit}.h`（追加） | C1 gate-origin 全字段故障/observer、C2 assembly 五维验证与 stage 9 原子发布、C3 受治理派生类型/快照比较、C4 A1 真实候选执行、C5 五维所有权、C6 kplug 清单、WP-13 授权父深度/单元循环链 | **M10 冻结**（`LVMPS_UPDATE_API_VERSION=2`、`LVMPS_TYPE_SYSTEM_API_VERSION=3`；L0-17；ownership 为 kernel-only） |
| plugin | `plugin/{plugin,checker,auth,disposal,protocol,meta,dependencies}.h` | 用户插件 ABI | **M1 冻结**（call/outcome、checker、disposal）；M3 增 `protocol.h`/`meta.h`（L0-08）；M4 追加 `auth.h` 绑定/多来源/模式参与（L0-10）；M5 增 `dependencies.h` 依赖声明/服务暴露/跨域补偿（L0-13）；M6a 追加 `disposal.h` ext/outbox adapter（L0-14）；用户 auth 绑定/处置接线由实现与独立验证落地 |
| bridge | `bridge.h` | 语言桥（C/Python） | 暂定（M7 冻结） |
| control | `control.h` | 宿主/嵌入/独立观察 | M0 冻结（只读运行信息） |

“暂定”头文件已给出可编译的契约形状与不变量，但字段/接口在对应里程碑评审时可显式调整；调整须登记契约变更。已冻结头的任何布局/语义变更须显式契约变更（版本/兼容声明/测试/证据并通知各 lane）。本目录共 **53 个公共头**：M0 19 + M1 新增 6 + M2 新增 1（`kernel/cic.h`）+ M3 新增 10（`protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h`、`plugin/{protocol,meta}.h`）+ M4 新增 2（`kernel/{binding,modes}.h`）+ M5 新增 4（`kernel/{views,deps,revocation}.h`、`plugin/dependencies.h`）+ M6a 新增 3（`kernel/{effect,outbox,disposal}.h`）+ M6b 新增 3（`kernel/{store,recovery,artifact}.h`）+ M6c 新增 4（`kernel/{update,process,host,trust}.h`）+ M10 新增 1（`kernel/ownership.h`）；另 M6a 对 `kernel/fault.h`、`plugin/disposal.h` 做向后兼容追加；M10 对 `kernel/{fault,gate,assembly,update,type,initial}.h`（C1–C6）及 `kernel/{auth,unit}.h`（WP-13 追加）做向后兼容追加。M1/M2 冻结头全部保留；M2/M3/M4/M5/M6a/M6b/M6c/M10 对既有头只做追加式增量或新头，不改变 M1/M2 字段、错误码/原因闭集或冻结操作语义。

## M1 契约摘要（完整说明与不变量见各头注释与 `audit/implementation/v111-m1-contract-report.md`）

### 用户插件（`plugin/`）

- C 直接插件（无翻译桥）使用同一用户 ABI 并受同等类型/所有权/约束/门/生命周期检查；语言/角色/来源不带来权限或豁免。
- `plugin/plugin.h`：`lvmps_user_plugin_v1` 导出 `lv_user_plugin_desc`；`desc.call` 为受治理调用入口（由 meta loader 适配为 gate 目标回调），`lv_user_call`/`lv_user_call_result`/`lv_user_call_outcome` 显式区分未发生/已发生/部分/未知；NONE/非法 outcome 失败关闭为 UNKNOWN；非 OK status 不蕴含“未发生”；输出缓冲不足 `LV_E_ARENA_FULL` 且 `out.len=required`，不得部分成功。hook 族位是 ABI 表面而非权限类别；按 `hooks` 导出 `lvmps_checker_v1`/`lvmps_auth_v1`/`lvmps_disposal_v1`。
- `plugin/checker.h`：检查器只做类型层三态判断（LEGAL/PROBLEM/UNDECIDABLE + 证据/原因），不执行约束、不做处置、不查命题兑现；M1 查询 facts 为空（`facts_codec=0`）；fast 必须有界（步数/字节/深度预算非零）。`ops.content_hash` 是 checker 内容身份（非零、不透明，type system 不重算，只校验与 checker record、类型绑定一致）；`query.content_hash` 是类型注册内容哈希。
- `plugin/auth.h`：授权提供者机制钩子（三态 + 策略版本 + 预算/快慢路径），不固定 grant/ACL/capability 结构；用户授权插件绑定属 M4，M1 不接线。
- `plugin/disposal.h`：处置只在阻断后、无放行/删除入口、失效退回默认；M1 不接线用户处置插件，默认处置为内核阻断 + 故障事实（M0 `fault.h`），完整处置插件路径属 M6a。

### 类型、根与 CIC（`type.h` + `kernel/type.h`）

- `lv_type_registration`：`type_id/type_version/handle_type_tag/type_id_name` + `lv_cic_model_ref`（规范模型字节、格式/编码版本、FNV-1a64 内容哈希、非空）+ `lv_model_scope`（summary/residual_note 必填，列抽象/残留/义务）+ `lv_checker_ref` + `lv_type_composition`（构造/字段/协议/效果面/成员）+ `lv_type_ownership`（资源/效果/生命周期/定义/域五维、默认所有者与转移/END/义务/派生规则）。
- 类型注册成功后 `lv_type_record` 暴露完整记录（含由 type system 填充的 `lv_checker_binding` 与由 type system 计算的 `content_hash`）。同 `(type_id,type_version)` 不可变：相同内容幂等，不同内容 `LV_E_TYPE_MISMATCH`；模型/范围/检查器/构成/ownership/依赖任一变化必须新版本。
- 基础类型目录：`LV_BASE_TYPE_MEMORY/CPU/GPU/PATH/HANDLE/QUOTA/EFFECT/OWNERSHIP/SERVICE/EXTERNAL_IO/EXEC`（0x1001–0x100B，保留区间；`lvmps_base_type_catalog()` 提供 required 标记）。M1 必需根 = `base.memory`、`base.cpu`、`base.handle`、`base.ownership`；其余已列入目录、可用时注册（GPU/其他未实现时不在 M1 证据中冒充）。
- 根/自证禁止：bootstrap 阶段（seal 前）只准 `LV_TYPE_ORIGIN_BASE_ROOT` 注册基础检查器/基础类型（基础 ID、tag==ID、基础名）；`seal` 要求必需基础类型与至少一个基础根检查器已登记；seal 后 base 注册/base ID/tag/名一律拒绝，只准 USER 注册（user `handle_type_tag >= 0x2000`、`type_id` 非 base 区间）。用户检查器依赖必须闭合、版本匹配、拓扑已注册且能解析到 base-root 检查器；用户类型必须绑定 rooted 检查器、成员类型已注册且构成链到 base 类型；自引用、互证环、缺根/缺依赖/缺成员、候选自批均拒绝。权威/阶段/错误映射见 `kernel/type.h` 注释。
- CIC 模型校验：type system 经固定点 judge（`LV_JUDGE_TYPE`，`view_codec=LVMPS_TYPE_MODEL_VIEW_CODEC_V1`，view=规范模型字节，M1 空 facts，预算 `LVMPS_TYPE_MODEL_BUDGET_{STEPS=200000,BYTES=65536,DEPTH=128}`）调用 `kplug.decider_cic` 的 `lv_decider`；非 LEGAL/缺 decider/超预算失败关闭，保留三态与预算/原因证据。type system 在 init 注册 fast CHECK hook：按 target handle 类型标签 + `request.versions.type_version` 解析类型并调用绑定检查器；未知类型/版本、检查器缺失/出错/UNDECIDABLE 不通过；不执行约束/处置。

### 约束/编译允许视图（`kernel/constraint.h`）

- `lv_allow_view_spec`（格式 `LVMPS_ALLOW_VIEW_FORMAT_M1`/`ENTRY_FORMAT_M1`，entry 上界 64）→ `compile` → `lv_allow_view_info{view_id,view_version,content_hash}` → `install(task,view_id,view_version)` → `lv_allow_binding{view_epoch,constraint_version,content_hash,...}`。`view_epoch`/`constraint_version` 进入 `lv_gate_versions`；提交点版本变化 `LV_E_CONSTRAINT_CHANGED`。格式/版本可扩展；M2/M4 新格式走新 format 常量，不重解释旧字段。
- M1 允许 entry 键 = `(effect_kind, target_type)`（读=`LV_EFFECT_NONE`，状态写=`LV_EFFECT_STATE`；`target_type=0`/effect `LVMPS_ALLOW_ANY` 为任意）；支持 `ALLOW`/`DENY`、显式空集与缺键区分：DENY/空集/超 `max_units` → PROBLEM/`OUT_OF_SCOPE`（gate `E_OUT_OF_SCOPE`）；缺键 → UNDECIDABLE/`MISSING_COVERAGE`（gate `E_UNJUDGED`）；缺视图/版本不符失败关闭。不预设 grant/ACL/capability/P-T-B-L 结构。
- 不变量：约束执行与类型判断分离；允许集合不是类型证明；检查/授权/约束 hook 与配额/在途预留/票据在 gate 同一提交边界内（hook 锁外、提交点复核版本并原子预留，拒绝零回调零预留）；quota 总额与在途由 Cell `quota_units`/`max_inflight` + gate 提交保证，entry `max_units` 为逐操作上限。

### 内核默认授权最小（`kernel/auth.h`）

- `lv_kernel_auth_ops`：`bind`（仅 `LV_AUTH_BINDING_KERNEL_DEFAULT`，task 为受限 Cell，`policy_version/binding_gen/task_gen` 非零，服务分配单调 `auth_version`）、`get_binding`（缺失 `LV_E_NOT_READY`）、`unbind`、`stats`。USER_PLUGIN 绑定/非受限模式 M4 拒绝。
- kernel_auth 注册 fast AUTH hook：actor 有显式默认绑定且 `request.versions.auth_version/binding_gen/task_gen` 匹配 → LEGAL；缺绑/损坏/版本不符 → UNDECIDABLE/`AUTH_MISSING`（失败关闭，不回退放行）。M1 的最小策略：显式内核默认绑定 + 编译允许视图/类型判定；完整 P/T/B/L、多来源独立授权、委托/撤销、用户授权插件绑定与模式授予属 M4，本层不固定其结构。

### C 直接用户插件装载（`kernel/meta.h`）

- `lv_meta_loader_ops`：`load_user(path,parent,expected_id/hash/version,...)`（任意路径的真实 C 用户插件 .so；校验用户 ABI/符号/hooks 一致/id/版本；建受限 Cell、init/fini；失败调用 fini、清理 Cell/记录 FAILED，不报半启用；容量不足不产生 ACTIVE 记录）、`get_user`（未知 `LV_E_STALE_HANDLE`）、`unload_user`（在途/活子代 `LV_E_DRAINING`；fini 失败保留可重试）、`count_user`、`get_target`（返回 `lv_gate_target_fn`+ctx，供 `lvmps_gate_invoke` 使用；映射 call/outcome → `lv_finish_report`）、`get_checker_ops`（用户 checker hook ops，可交 `register_checker` 走根链）。
- M1 用户插件为同进程受信 C（无隔离声明）；所有受治理效果仍过 gate；用户插件不能顶替内核初材/基础类型/基础检查器。

### 初始材料与启动（`kernel/initial.h`）

- M1 必需 7 项（顺序即依赖偏序）：`kplug.meta_loader → kplug.kernel_auth → kplug.type_system → kplug.decider_cic → kplug.base_checkers → kplug.base_types → kplug.constraint`；`kplug.boot_update` 仅保留为初始/引导更新目录项（M6c，M1 计划中出现即拒绝）。
- `lvmps_initial_catalog()` 给出每项 plugin_id/hash/expected_version/required/depends_on/ops_symbol/available；`lvmps_initial_plan_validate(plan,image,diag)` 校验必需齐全、无重复/未知/保留项、顺序满足依赖、`artifact` 在 `ProgramImage.artifacts` 中、`path` 非空。
- `lvmps_boot_load_initial_group(boot,plan,&services,records,cap,&count,diag)`：仅 STAGING；按 plan 顺序经 kernel loader 装载；全部装载后解析服务 ops 符号（`lvmps_plugin_loader_resolve`，L0-02）、调 `kplug.base_checkers`→`kplug.base_types` 的 `install` 注册基础检查器/类型、`type_system.seal`，填充 `lv_initial_services{meta_loader,kernel_auth,type_system,constraint,type_decider}`；任一步失败→已装载材料逆序清理、boot `FAILED`、services 清零、无 ACTIVE。成功后可 `lvmps_boot_commit` 完成 CHECKED→COMMITTED→ACTIVE。
- 服务符号：`lvmps_meta_loader_ops_v1`、`lvmps_kernel_auth_ops_v1`、`lvmps_type_system_ops_v1`、`lvmps_decider_cic_v1`（`const lv_decider *`）、`lvmps_base_checkers_ops_v1`、`lvmps_base_types_ops_v1`、`lvmps_constraint_ops_v1`。初材 .so 构建/链接约定见下条（lead M1 冻结评审裁定；构建规则由 build owner task-21 承接；完整约定见 M1 契约报告 §4）。
- 宿主接线（M1）：loader config 需提供 gate（`max_hooks>=3`，`required_hook_kinds` 含 `CHECK|AUTH`）、cells、handles、faults、arena、judge；缺 hook/decider 失败关闭。M1 最小受治理闭环使用 `LV_EFFECT_NONE`；`STATE/EXTERNAL` 仍需 disposal_ref/version/hook（M6a）。
- 初材/用户插件构建与链接（lead M1 冻结评审裁定，2026-12-18，取代早期 `plugins/` 路径与共享库方案）：初材包装源 `src/v111/plugins/initial/kplug_<name>.c` 从 `V111_SRC` 自动发现中排除；产物 `$(BUILD)/v111/kplug/kplug_<name>.so`（`make v111-plugins`；`LVMPS_V111_KPLUG_DIR` 默认 `$(abspath $(V111_BUILD)/kplug)`，探针可用同名环境变量覆盖）；初材 `.so` 以 `-fPIC -shared` 构建且**不链接** `liblvmps_v111.a`/`libcic.a`；宿主/测试/探针以 `-Wl,--whole-archive $(BUILD)/v111/liblvmps_v111.a $(BUILD)/v111/libcic.a -Wl,--no-whole-archive -rdynamic -ldl -lm -pthread` 链接，初材对 `lvmps_*/lz2_*` 的引用在 dlopen 时由宿主导出符号解析，同一进程只有一份状态；M1 不引入共享库（M8 再评估）。用户示例 C 插件（如 `examples/v111/user_plugin_demo.c`）单独 `-fPIC -shared -Iinclude` 构建、不链接宿主库，产物目录 `$(BUILD)/v111/examples/`（规则由 build owner 定）。

### M1 受限任务绑定配方（无独立 task.h）

- M1 任务 = 受限子 Cell：`lvmps_cell_core_add(parent, mode=RESTRICTED, quota_units, max_inflight)`，状态 `READY→RUNNING`；停止用 CellCore `DRAINING`（新准入被门拒绝）。
- 绑定顺序（推荐）：注册/选取类型（基础或 USER）→ `constraint.compile` + `install(task,...)` 得 `view_epoch/constraint_version` → `kernel_auth.bind(task,{KERNEL_DEFAULT,policy_version,binding_gen,task_gen})` 得 `auth_version` → `lvmps_gate_set_versions(task,{view_epoch, service_gen, binding_gen, task_gen, type_version, auth_version, constraint_version, disposal_version=0})`（`service_gen` 调用方非零常量；`binding_gen/task_gen` 与 auth 绑定一致；`view_epoch/constraint_version` 取 allow binding；`type_version` 取目标类型版本）→ 目标 handle `type` = 类型 `handle_type_tag`、`mode=RESTRICTED` → `lvmps_gate_admit/finish` 或 `lvmps_gate_invoke`（C 用户插件目标用 meta_loader `get_target`）。
- 拒绝语义沿用 M0 gate 映射（PROBLEM→`E_OUT_OF_SCOPE`，UNDECIDABLE→`E_UNJUDGED`，版本变化→`E_CONSTRAINT_CHANGED`）；拒绝写 BLOCKED 故障事实，UNKNOWN 结算写 UNKNOWN 事实，不报完成。

## M2 契约摘要（完整说明与不变量见各头注释与 `audit/implementation/v111-m2-contract-report.md`）

M2 只做**追加式**增量：M1 的 25 个头与全部 M1 字段/操作语义保持兼容；错误码闭集与 `lv_reason` 集合不扩，M2 新操作的细分拒绝原因用“status + reason + 稳定 `diag.detail` token”表达（token 定义在 `type.h`/`kernel/cic.h`）。M1 独立探针/测试重编即可继续通过。

### 类型快照导出/导入/恢复（`type.h` + `kernel/type.h`）

- **规范容器**：64 字节头（magic `LVMPS-TS`、format/schema/type_contract、generation、checker/type 计数、payload_len/hash、snapshot_hash）+ 规范 payload（小端、无填充/指针/句柄；checker 按 (checker_id,checker_version) 升序、type 按 (type_id,type_version) 升序）。哈希用 FNV-1a 64（与 M1 一致，非密码学；结构/根/CIC 校验才是权威）。`payload_hash=FNV(payload)`，`snapshot_hash=FNV(header[0..55]||payload)`，可用公共 `lvmps_fnv1a64` 独立复算。
- **内容**：全部已注册 checker 元数据（id/hash/version/binding/content_hash/budget/path_class/deps/origin/flags）与全部 type 记录（含 SUPERSEDED 版本；model/scope/checker binding/composition/ownership+M2 扩展/content_hash/status/current 标记）；只含定义，**不含** checker 函数指针、pins、Cell/任务、租约、授权、故障事实、缓存或视图。
- **导出** `export_snapshot`：确定性（同状态两次导出字节相同）；不改状态；`lv_bytes_out` 语义（容量不足零写入、`out->len=required`、`LV_E_ARENA_FULL/CAPACITY`、detail `snapshot.size`）；`buf=NULL,cap=0` 可查大小。
- **导入** `import_snapshot`：校验容器/规范 payload/每记录（content_hash、binding 与 checker 记录一致、model hash、budget 非零、ownership/M2 扩展等）/闭包（快照自包含：被引用 checker、依赖、成员、base 根均在快照中）/根与自证/CIC 重判（新追加 type 经当前 decider 重判，非 LEGAL 拒绝），然后**原子应用**；任何失败零状态变化。`VERIFY_ONLY` 只校验与出计划、不改状态。
- **checker 不来自快照**：快照里的每个 checker 必须已在注册表中（base checker 由初始材料重装，用户 checker 由其插件路径重注册）且元数据逐项一致；缺失/不一致拒绝。快照绝不创建可执行 checker，也不创建/替换 base 根（base 记录必须与内核材料完全一致；缺失→`E_NOT_READY`，不符/伪造→`E_OUT_OF_SCOPE`）。
- **只增合并/不可回退/不可复活**：已存在 (id,version) 同内容幂等、异内容 `snapshot.conflict`；已有记录不删不改（仅当快照可证更新时把旧 current 标 SUPERSEDED）；current 只在“快照含当前版本 R 标 SUPERSEDED 且新 current S 尚非既有非 current 版本”时前移；旧快照/不含 R 的快照保持 R，新登记旧版本只作 SUPERSEDED；试图重新激活已 SUPERSEDED 版本或历史分叉 → `snapshot.conflict` 拒绝。快照不含短生命周期对象，导入不会复活任务授权/租约/故障/缓存。`generation`：空表导入还原快照值（同绑定→同字节）；合并无变化不变、有变化 `max(cur,snap)+1`。
- **恢复同绑定/首差异**：不取 latest；TypePin 只按精确 `(type_id,type_version,content_hash)` 解析。若重建字节与权威快照不等，调用方比较规范字节并报告首个差异偏移（M2 不静默择一）；持久化/存储/恢复编排属 M6b。
- **快照错误映射**：见 `kernel/type.h` 表（magic→`snapshot.magic`；format/schema→`snapshot.version`；截断/尾随/非规范/重复→`snapshot.malformed`；外哈希→`snapshot.hash`；记录哈希/binding→`snapshot.record`；闭包→`snapshot.closure`；checker 缺失/不符→`snapshot.checker`；CIC→`snapshot.cic`；根/自证→`snapshot.root`；base→`snapshot.base`；阶段→`snapshot.phase`；冲突→`snapshot.conflict`；容量→`snapshot.capacity`）。

### 编译检查视图、重验、缓存失效与 view_epoch（`type.h` + `kernel/type.h`）

- **编译视图** `lv_check_view_info`：类型版本+content_hash、绑定 checker（id/hash/version/content_hash/path_class/budget）、依赖闭包（`closure_hash`/`closure_count`）、模型 hash、根信息、**CIC 证据三元组**（kind/version/digest）、表示版本 `LVMPS_CHECK_VIEW_REPR_V1`、`content_hash`、`view_id/view_version/view_epoch/state`。视图是**派生缓存**（可重建、不可自证），权威仍是类型记录与 checker 注册表；注册 type 时自动编译有效视图，门 hook 只用 VALID 视图。
- **`compile_check_view`**：同绑定/证据的有效视图幂等返回（hit）；否则新视图（id/version/epoch 单调递增，旧 VALID 视图→STALE，CIC 重判并绑定新证据）。
- **`invalidate_check_views(filter, reason, ...)`**：显式使匹配视图 STALE（reason 必须为已知非 NONE 的 `lv_reason`）；不改类型记录/其他版本；旧 pin/实例不被删除或改写。
- **`revalidate_check_views(filter, ...)`**：对每个所选 (type,version) 的最新视图重验绑定/闭包/根并重跑 CIC 判定；绑定与证据三元组不变→保持 VALID；显式失效/证据变化且新判定 LEGAL→编译新视图（旧→STALE）；绑定缺失或新判定非 LEGAL→视图 INVALID（保留映射错误/预算），继续处理其余；旧（非最新）视图不复活。返回 `LV_OK` 表示已处理 filter，逐视图失败在 `result.failed/last_error/last_reason`。
- **版本语义**：注册**新类型版本不会使旧版本视图失效**（旧实例固定旧版本，MPS-42）；旧版本视图保持 VALID 直至显式失效/重验失败/CIC 证据变化。显式失效、CIC 证据变化/重验失败、绑定丢失都会让门 hook 以 **`LV_E_CONSTRAINT_CHANGED`** 拒绝（reason=视图 stale_reason 或具体失败原因；detail `view.stale`/`view.invalid`；零回调/零预留/BLOCKED 事实）；重验成功后新请求通过。
- **view_epoch 对接**：`lv_check_view_info.view_epoch` 是**类型系统视图集 epoch**（编译/失效时递增）；门 `lv_gate_versions.view_epoch` 是 **Cell 任务绑定 epoch**（M1 由 constraint install 赋值的允许视图 epoch）。二者是不同域，**不按数值比较**。门 hook 把 `request.versions.view_epoch` 原样传入 `lv_checker_query.view_epoch` 并绑定到视图证据；门提交点与 M1 constraint hook 继续对 Cell 已安装版本元组（view_epoch/type_version/constraint_version 等）做精确复核，版本变化返回 `LV_E_CONSTRAINT_CHANGED`。视图失效与门版本变化统一走同一版本变更拒绝路径。`kernel/constraint.h` 的允许视图格式/entry/epoch 语义在 M2 不变。
- **旧 type_version**：旧版本仍可查、仍可过门（视图 VALID 时）；只有其视图被显式失效/重验失败/CIC 证据变化，或请求版本元组与已安装/有效绑定不符时，才按 `E_CONSTRAINT_CHANGED`（或 `view.invalid` 的具体绑定失败码）拒绝——不因“已有更新版本”而失效。
- **`check_view_stats`**：view 计数、view_epoch、compiles/compile_hits/invalidations/revalidations/revalidate_ok/recompiled/revalidate_failed/state_rejects。

### TypePin / current / supersede（`type.h` + `kernel/type.h`）

- `lv_type_pin` 固定 `(type_id,type_version,content_hash)`；`verify_type_pin` 只精确核验（缺失 `pin.missing`，hash 不符 `pin.mismatch`），绝不取 latest。TypePin 是独立结构记录（M4/M6b），不入快照。
- `get_current_type` 返回 type_id 唯一的 REGISTERED 版本；新版本注册使旧 current→SUPERSEDED；旧版本、旧 checker 绑定、旧视图、旧 pin 不受影响。
- **检查器卸载/替换**：M2 不提供 checker/type 的 unregister/retire/delete；替换只能经新 checker 版本+新类型版本（supersede）。引用保护卸载与共享生命周期属 M3（MPS-45）；M2 保证版本固定与旧版本不被静默改写。

### 所有权扩展与基础目录（`type.h`）

- `lv_type_ownership` 末尾追加可选 M2 扩展：`dim_decls`（每维 `default_holder` + `derivation_rule` + flags：`SEPARABLE/COATTACHED/NON_TRANSFERABLE/END_ON_TERMINATE`；SEPARABLE 与 COATTACHED 互斥）、`action_rules`（动作名→所需维度集合，非零子集；动作名唯一）、`effect_attribution_rules`（效果归属文本）。全零= 精确 M1 档；**扩展存在**（任一字段非零/非 NULL）即须完整：dim_decls 恰好覆盖全部声明维度一次（按位）、effect_attribution_rules 非空、action_rules 可空；部分扩展拒绝（`E_TYPE_MISMATCH/MISSING_COVERAGE`）；字符串非空且有界。类型层只判声明可采纳性；实际转移/END/授权由内核机制执行。
- **内容哈希兼容**：M1 档（扩展全零）content_hash **与 M1 完全相同**；扩展存在时在 M1 哈希输入后追加 `LVMPS_TYPE_OWNERSHIP_HASH_MARKER` 与扩展字段（顺序见 `kernel/type.h`）。任何扩展变化→新 content_hash→须新 type_version。
- **基础目录**：11 项 ID/名称/保留区间/必需集（memory/cpu/handle/ownership）不变；base_types 内核材料为全部 11 项注册并填充 M2 所有权扩展；GPU 等条目表示类型层描述可用，不表示无 GPU 环境已具备设备执行证据（外部/部署声明 U7）；base 类型/检查器只能内核路径，快照/用户不能新增或替换。
- **用户类型/检查插件路径**：沿用 M1 用户 ABI：`meta_loader.load_user(HOOK_CHECKER)` → `get_checker_ops` → `type_system.register_checker(USER)`（依赖/预算/fast 分类/type 绑定）→ `register_type(USER)`（绑定 rooted checker、成员链到 base、构成-依赖对应）。M2 type hook 只宿主 fast checker，SLOW 注册拒绝（`SLOW_PATH_DISALLOWED`）；已注册 checker 的 ops 必须保持有效，M2 不卸载 checker；用户插件装载/绑定不是权限，所有受治理效果仍过门。

### CIC 判定池/缓存公共面（`kernel/cic.h`，新）

- **不暴露 lz2_***；`lvmps_decider_cic_v1`（`const lv_decider *`）与 `kernel/judge.h` 不变；M2 由 kplug.decider_cic 可选导出 `lvmps_decider_cic_ops_v1`，提供 `get_config_info/configure/get_pool_stats/get_cache_stats/invalidate_cache`（同一实例；M1 插件可不导出）。
- **配置/版本**：`lv_cic_config_info` 报告 adapter/decider/codec/cache/evidence 版本、CIC commit/config digest、config_digest、能力/边界位与上限；`LVMPS_CIC_EVIDENCE_VERSION=2` 是 `LV_EVIDENCE_CIC` 判定的 `evidence.version`（M1 为 1；CIC commit/config/adapter/decider 语义变化必须改变该值）；类型视图绑定并重验该三元组。边界：IND/CONSTRUCT/CASE/LETIN 支持；FIX 可翻译但判定为边界（无 WellFounded 环境）、indexed/nested positivity 为边界；边界项绝不 LEGAL（不支持→OUT_OF_SCOPE/MISSING_COVERAGE；可翻译不可判→UNDECIDABLE/MISSING_COVERAGE 或预算原因），detail token `cic.fix_wellfounded`/`cic.indexed_positivity`/`cic.nested_positivity`。
- **判定池**：`configure` 只能首次判定前调用一次；默认 instances=1、queue=8、cache 关闭（M1 兼容）。`instances 1..8` 独立工作区；`queue_max 0..64`；每实例独立 arena/pool/kernel/翻译表，不共享句柄/可变状态；自检/隔离/排空/替换计数可观察；无健康实例→`E_UNJUDGED/CHECKER_UNAVAILABLE`（detail `cic.pool_unavailable`）；队列满→`E_POOL_FULL/CAPACITY`（detail `cic.pool_full`）；两者 verdict 均 UNDECIDABLE、绝不 LEGAL。
- **缓存**：默认关闭；键含 model content_hash+逐字节、format/encoding/schema、view_codec、facts codec/hash、完整预算、judge kind、evidence/cic/config digest、cache format/key 版本；命中必须整键匹配且条目校验通过；INC 只按该预算缓存；缓存命中只复用同键 CIC 证据，**不替代**类型/检查器绑定、根、视图与门校验；**绑定/view_epoch 不在 CIC 缓存键中**（由类型侧视图/重验处理）。失效范围 `ALL/BY_MODEL_HASH/BY_KEY_DIGEST/BY_CONFIG`；`stale_rejects/verify_failures` 观察损坏/不匹配缓存被拒绝；持久缓存/恢复/跨进程校验属 M6b。

### 诊断/错误口径（M2 新操作）

- 闭集不变；M2 新操作以 `(status, reason, diag.detail)` 三元组区分拒绝：见 `type.h` 的 `LVMPS_DETAIL_*` 与 `kernel/cic.h` 的 `LVMPS_CIC_DETAIL_*`。M1 操作（register/get/seal/stats/hook）错误映射与 detail 口径不变。快照/视图/TypePin 失败均零副作用；原子导入失败不改状态/视图/generation。

## M3 契约摘要（完整说明与不变量见各头注释与 \`audit/implementation/v111-m3-contract-report.md\`、\`v111-m3-contract-review.md\`）

- **协议（\`protocol.h\` + \`kernel/protocol.h\`）**：定义/方法/能力/七项语义/模块组/元协议共享记录；规范哈希口径与 worked example（\`interface_hash\`/\`content_hash\`/group content_hash）；兼容性三态（SAME/CAPABILITY_ADDED/…/UNDECIDABLE；仅能力增加同接口语义可 CAPABILITY_ADDED LEGAL，语义变化新 content_hash+UNDECIDABLE，必需接口变化不可交接）。\`kplug.protocol_system\`（\`lvmps_protocol_system_ops_v1\`）覆盖定义/实例（CONSTRUCTED→PUBLISHED→WITHDRAWN→RETIRED）、实现声明、模块组、域表、\`install_meta\`（INITIAL_ROOT/REPLACE；旧/新控制代与候选非自审；A0–A3 仅记录、M6c 执行）与 selfcheck/stats；不新增 kplug/固定点。
- **装配（\`kernel/assembly.h\`）**：九阶段（读取配置→…→启用服务入口）与四段配置（ENTRY→MODULE_GROUP→RUN_GROUP→PLUGIN，逐键来源）；阶段记录、失败逆序撤回与残留责任（ABORTED/ISOLATED）；合法输入排列不变；\`lvmps_assembly_ops_v1\`。
- **槽位/代理/绑定代（\`kernel/slots.h\`）**：槽位五态、\`slot_epoch\` 复用、单调 \`binding_gen\`、\`acquire/release\` 服务级 lease（非 gate 票据/非权限）、稳定代理 \`backend_gen\`、身份敏感 acquire；经槽位操作时 gate \`service_gen\` = 槽位 \`binding_gen\`；\`lvmps_slots_ops_v1\`。
- **交接（\`kernel/handover.h\`）**：六相 INIT→DRAINING→DRAINED→FENCED→COMMITTED→RETIRED + ABORTED/ISOLATED；prepare/drain/fence/commit/abort/retire；普通交接要求 type pin/auth/constraint/disposal/mode/协议 content_hash/interface_hash 一致，受控更新按 kind 处理；\`revalidate\` 在 prepare/fence/commit/abort 重验，非 LEGAL/非 OK 失败关闭；\`lvmps_handover_ops_v1\`。
- **生命周期（\`kernel/lifecycle.h\`）**：任务计划/创建/修订/激活、四独立停止事实、drain 责任与权威计数、destroy/fail、同代所有权移交、两阶段 END（声明→终态证据；REFUSED/RESIDUAL/PENDING 保留责任）；事件观察；\`lvmps_lifecycle_ops_v1\`。
- **retire/引用保护（\`kernel/retire.h\`）**：live 引用 hold/release/query、type/checker tombstone 与 retire 报告、meta loader 扩展（\`get_hook_ops\`/\`unload_checked\`/\`resolve_symbol\`）；可选扩展符号 \`lvmps_retire_guard_ops_v1\`/\`lvmps_type_system_retire_ops_v1\`/\`lvmps_meta_loader_ext_ops_v1\`；不修改 M2 冻结的 \`kernel/type.h\`。
- **MPS-21 单元（\`kernel/unit.h\`）**：单元 \`(unit_id,unit_version)\` 内容寻址；face visibility PUBLIC/PRIVATE、kind DOMAIN/ORCHESTRATION/CONTROL；entry ATOMIC/ROOT/AUX；edge ORCHESTRATES/REFERENCES；层号 0..64（叶 0，1+max(target)，>64 → \`E_DEPTH_EXCEEDED\`）；可达集 hash、原子/根/叶规则、内部递归另验；\`lvmps_unit_ops_v1\` 归 meta_loader 可选扩展；分析标志固定 \`LAYER_STRUCTURAL_ONLY\`/\`INTERNAL_RECURSION_UNCHECKED\`/\`FACE_BEHAVIOR_NOT_PROVEN\`。
- **用户协议/元协议 ABI（\`plugin/protocol.h\`、\`plugin/meta.h\`）**：\`lvmps_protocol_v1\`（implements/handover class/export_state/restore_state）与 \`lvmps_meta_protocol_v1\`（治理 op 位/范围/control state）；无第二 call 入口、无固定 payload 编解码。

## M4 契约摘要（完整说明与不变量见各头注释与 \`audit/implementation/v111-m4-contract-report.md\`、\`v111-m4-contract-review.md\`）

- **绑定结构记录（\`kernel/binding.h\`）**：统一 \`lv_binding_record\`（AUTH_BINDING/DISPOSAL_BINDING/MODE_GRANT/TYPE_BINDING；键 \`(kind, lv_binding_key)\`）；\`record_generation\` 只增、历史保留、不可回退/复活；规范字节与 \`lvmps_binding_content_hash/encode/decode/validate\`；缺失/损坏/显式默认/过期/撤销可区分；恢复同绑定、不自动升级、TypeBinding 绝不取 latest。
- **模式授予（\`kernel/modes.h\`）**：默认受限；非受限须显式 ModeGrant（仅内核路径/域所有者/装配/域绑定授权插件；禁止自授；受限父域不得自动派生；按 Cell 代际不可变；恢复同模式/同授予；句柄模式标签与跨模式检查；模式≠信任/隔离）；\`lvmps_mode_ops_v1\`。
- **完整内核默认授权（\`kernel/auth.h\` 追加）**：P（能力快照 Cp）/T（授权 Ct、签发者/主体/有效/到期/响应期限/前驱/父授权）/B（本地绑定）/L（运行账）；多来源与父级委托/独立授权、逐项生效/撤回、策略版本与决策计划、跨对象 OP facts、提供者绑定宿主与生命周期；\`lvmps_kernel_auth_model_ops_v1\`；M1 \`lv_kernel_auth_ops\`/\`LVMPS_KERNEL_AUTH_API_VERSION=1\` 保持兼容。
- **用户授权插件（\`plugin/auth.h\` 追加）**：AuthBinding 区分显式 kernel-default 与用户插件；缺失/损坏/不可用失败关闭、绝不回退默认放行；多套用户插件按 CELL/COMPONENT/DOMAIN 并存；内核组件仅内核路径；\`lvmps_auth_m4_v1\` 与 \`LV_AUTH_M4_CAP_*\`；facts codecs \`lv_auth_op_facts\`/\`lv_auth_mode_grant_facts\` 及 helper；跨对象/模式查询仅发给支持 caps 的 provider。

## M6b 契约摘要（完整说明与不变量见各头注释与 \`audit/implementation/v111-m6b-contract-report.md\`）

- **存储（\`kernel/store.h\`）**：三平面（结构版本库/运行日志/派生缓存）+ 辅助区；AT0–AT4 与能力位；显式非持久必须显式请求；写结果 NOT_PUBLISHED/PUBLISHED_UNSYNCED/COMPLETED/UNKNOWN，只有 COMPLETED 且达到请求等级才算成功；对象/日志/缓存/归档/类型快照/关键绑定持久化（\`LVMPS-BR\` 64B envelope + \`lv_binding_record\` 规范字节）；\`lvmps_store_ops_v1\`。
- **恢复（\`kernel/recovery.h\`）**：正常迁移/崩溃重建；锚点（结构提交/前驱/快照/段链）；实例 ALIVE/LOST/UNVERIFIABLE 分类；cache 比对；2x2 只读探测；待定项与四类对账；责任结清/移交；未结清/跳过/残留/开放对账不得报 COMPLETE；不执行原操作、不签发/复活短期授权、不写结构提交；\`lvmps_recovery_ops_v1\`。
- **制品/发布（\`kernel/artifact.h\`）**：DEV_LOCAL/RELEASE 两区；制品 put/verify/locate、镜像核验、构建 attestation 与可复现比较；发布清单（\`LVMPS-RM\` 64B 头 + 确定 payload + FNV evidence + SHA-256 content_digest）；\`verify_release\`/\`publish_release\`；**底层只校验引用形状/摘要一致，从不验签**（恒报 \`signature_verified=0\`）；\`lvmps_artifact_ops_v1\`。
- **git 写入/段归档（\`kernel/git.h\` 追加）**：create_repo、commit（显式文件、CAS、\`Continues-From\` trailer）、update_ref（只快进，无 force/删除）、annotated tag、rollback（新提交）、archive_segment、verify_segment_chain（锚点/父连续/trailer/线性/归档副本/前缀）；M0 只读函数与错误映射不变。
- **发布/映像（\`kernel/image.h\` 追加）**：dev/release 规则、分离式 \`lv_signature_ref\`、发布清单容器与 \`manifest_root=content_digest\`；M0 \`ProgramImage\`/boot/A0–A3 不变。

## M5 契约摘要（完整说明与不变量见各头注释与 \`audit/implementation/v111-m5-contract-report.md\`、\`v111-m5-contract-review.md\`）

- **依赖边/索引（\`kernel/deps.h\`）**：依赖边 D（稳定标识、类型/方向/域/代际）、提供者发布与候选/实际引用索引、变化键与增量刷新、传播去重、身份敏感与稳定代理语义、provider/binding 代际、committed 冻结与 retiring 旧代清理、无裸名解析；\`lvmps_deps_ops_v1\`（kplug.deps，17 操作）。
- **视图（\`kernel/views.h\`）**：解析绑定 R、视图 V（desired/committed/retiring、epoch、状态、循环链；\`LVMPS_VIEW_MAX_CYCLE=16\`）、发布/释放请求与结果、身份敏感/稳定代理/提供者代语义；不重新定义 deps 边类型。
- **撤销（\`kernel/revocation.h\`）**：撤销单位/唯一执行权、冻结排空、独立性策略（默认 DENY 或 ISOLATE，校验 M6a evidence 全部前提/测试位）、共享写默认 REFUSE 或隔离重建、跨域仅补偿、依赖排序暂停、四栏报告（undone/skipped/refused/residual，compensated/pending 另记）、未知不完成、export+resume；\`lvmps_revocation_ops_v1\`（kplug.effects 可选扩展，9 操作）；不重定义 M6a effect/contribution/independence/disposal 类型；M5→M6a 单向依赖（\`revocation.h\` include \`effect.h\`）。
- **用户依赖/补偿 ABI（\`plugin/dependencies.h\`）**：\`lvmps_dependencies_v1\`：依赖声明、服务暴露、跨域/界外补偿适配（\`lv_compensation_*\`、\`LV_COMPENSATION_STATE_*\`/\`OUTCOME_*\`/\`CAP_*\`）；**不 include kernel 头**，与 M6a \`plugin/disposal.h\` 的 outbox adapter ABI 不重名/不互相 include。

## M6a 契约摘要（完整说明与不变量见各头注释与 \`audit/implementation/v111-m6a-contract-report.md\`、\`v111-m6a-contract-review.md\`）

- **效果记录（\`kernel/effect.h\`）**：贡献记录/效果域/模板/逆与补偿计划/影子九步/独立性证据/逆或补偿/处置结果/恢复；in-bound（可验证逆）与 out-of-bound（仅前向补偿）；\`lvmps_effect_ops_v1\`；不提供“直接回滚提交”语义。
- **outbox（\`kernel/outbox.h\`）**：九态 INTENT→ARMED→SENT→CONFIRMED/UNKNOWN/PENDING→RESOLVED/NOT_SENT/WITHDRAWN；at-least-once、未知不报完成、不盲重试、被阻断不入 outbox；责任保留/移交、查询/回填/补偿、去重键/回执证据/适配器能力；\`lvmps_outbox_ops_v1\`；外发/查询/补偿适配 ABI 位于 \`plugin/disposal.h\`（\`lvmps_outbox_adapter_v1\`）。
- **处置宿主（\`kernel/disposal.h\` + \`plugin/disposal.h\` 追加）**：固定调用顺序：先有阻断/containment 与已记录事实 → 解析 DisposalBinding（CELL>COMPONENT>DOMAIN/KERNEL_COMPONENT）→ 显式默认/缺失/损坏/过期/撤销分别记录并走默认 → 仅允许 REPORT/ISOLATE/TERMINATE/PENDING/HANDOVER 后置动作；不得把 EFFECTIVE/BYPASS/UNKNOWN 改记为阻断/无效果；默认动作表无 allow/exempt/delete；\`lvmps_disposal_host_ops_v1\`、\`lvmps_disposal_ext_v1\`、\`lvmps_outbox_adapter_v1\`；M1 v1 disposal hook 布局/符号不变。
- **完整故障事实（\`kernel/fault.h\` 追加）**：M0 的 \`lv_fault_record\`/五函数/枚举/低 3 位 flags 逐字保留；追加 \`lv_fault_fact\` 全字段（D13 §12.5 + 响应/报告期限 + 组件/绑定解析线索）、\`LV_FAULT_CAT_*\`、默认动作表 \`lv_fault_action\`（无 allow/exempt/delete）、append-only 审计 \`lv_fault_audit_record\`、报告策略/状态、\`LVMPS_FAULT_RECORD_VERSION_M6A=2\`、\`lvmps_faults_ops_v1\`；M0 最小记录投影须标 \`MINIMAL_PROJECTION\`，不冒充全字段。

## M6c 契约摘要（完整说明与不变量见各头注释与 \`audit/implementation/v111-m6c-contract-report.md\`、\`v111-m6c-contract-review.md\`）

- **更新/回滚/代际（\`kernel/update.h\`）**：A0–A3 自举/更新评估；A2 可检查契约类 MANIFEST/TYPE_PROTOCOL/BUDGET/BEHAVIOR/INSTALL/CUSTOM 与 canonical \`contract_hash\`（候选 product 仅被验证输入）；更新状态 IDLE/STAGED/CHECKING/CHECKED/COMMITTING/COMMITTED/REJECTED/FAILED/ABORTED/ROLLED_BACK 与代际状态 ACTIVE/RETAINED/RETIRED/REJECTED/ABORTED/FAILED/ROLLED_BACK；A3 拒绝 IDENTICAL/VERSION_ONLY，仅实质可核验差异通过；旧/当前规则与旧/当前 kernel-auth 捕获，候选新规则/新 auth 在 commit 前不得生效、commit CAS；rollback = 新 reverse commit + 新代（历史保留）；旧代 release 需独立服务+责任完整+无 live retire hold；\`lvmps_boot_update_ops_v1\`（\`lvmps_boot_update\` 内核插件，LV_INIT_BOOT_UPDATE，16 操作）；A2 契约/记录/兼容模式/证据/保留代上限。
- **控制进程/xproc/共享内存（\`kernel/process.h\`）**：控制系统 ops \`lvmps_control_ops_v1\`（33 操作）：控制代持久唯一、handover/rebuild 阶段、事务记录/观测/步骤 flags（\`ALLOW_BLOCKED_AFFECTED\`）、重建报告（ISOLATED 不发布；INCOMPLETE/BLOCKED 仅受影响 blocked）；旧控制无法确认终止不得生成新控制；Stage-0 监督独立于控制进程；远程四态（发送≠执行、UNKNOWN≠零效果）；xproc wire \`LVMPS-XF\`（version 1、max payload 1MiB、4 fds、路径 107、frame 4096 头）；共享内存权限/所有权/撤销/世代；SCM_RIGHTS fd 授权；最小授权证明不替代本地 gate。
- **Stage-0 host（\`kernel/host.h\`）**：直接 API \`lvmps_host_*\`（create/close/allocate_control_generation/start_control/restart_control/spawn/wait/terminate/get_process/list_processes/status/stop）；host 状态 INIT/BOOTSTRAPPING/RUNNING/RESTARTING/STOPPING/STOPPED/FAILED；进程角色 STAGE0/CONTROL/WORKER/ISOLATED_WORKER 与状态、spawn flags（CONTROL_CANDIDATE/INITIAL/RESTART）；限额 children 128/restarts 8/args 64/env 64/token 64；不新增固定点。
- **信任锚/隔离部署（\`kernel/trust.h\`）**：直接函数与锚（OPERATOR_POLICY/KEY/IMAGE_SOURCE/OTHER；operator 声明；底层不解析/不验签，\`lower_layer_signature_verified=0\`）；trust_class TRUSTED_HOST/UNTRUSTED；isolation_form SAME/MANAGED/INDEPENDENT/ISOLATED；untrusted 必须独立进程 + 最小 OS 权限 + 实际 enforced 资源入口；信任与隔离两轴独立，非受限≠可信/隔离；锚/证据/文本上界。
- **非初材 kplug**：\`src/v111/plugins/initial/kplug_boot_update.c\` → \`$(BUILD)/v111/kplug/kplug_boot_update.so\`（\`lvmps_boot_update_ops_v1\`）、\`kplug_control.c\` → \`kplug_control.so\`（\`lvmps_control_ops_v1\`），以及 M5 \`kplug_deps.c\`，均由既有 \`v111-plugins\` 自动发现（\`kplug_*.c\`）构建；**不新增公开 BUILD 目标**，入口矩阵不变（v111-plugins 覆盖）。

## M10 契约摘要（完整说明与不变量见各头注释与 \`audit/implementation/v111-m10-contract-report.md\`、\`v111-m10-contract-review.md\`）

- **C1 故障观察者（\`kernel/{fault,gate}.h\` 追加）**：\`lv_fault_observer\`（\`LVMPS_FAULT_OBSERVER_API_VERSION=1\`，\`observe(ctx,const lv_fault_fact*,lv_diag*)\`）；\`lv_gate_config.fault_observer\` 一次配置、不可由用户插件删除/替换/抑制；无 setter/remove API；gate 拒绝（BLOCKED）/UNKNOWN 结算失败路径在门锁外构造全字段事实交 observer；observer OK 时不另写最小日志（一事件一事实）；observer 缺失/失败→M0 最小日志 + \`LV_FAULT_FLAG_MINIMAL_PROJECTION=1<<3\`（\`RESERVED_MASK\` 扩至 \`~15u\`，低 3 位不变）+ \`FALLBACK_USED\`；最小也失败→\`FAULT_UNRECORDED\`；成功热路径零额外成本；\`lv_gate_stats\` 追加 4 个投递计数。
- **C2 装配五维验证（\`kernel/assembly.h\` 追加）**：\`lv_assembly_verifier\`（\`LVMPS_ASSEMBLY_VERIFIER_API_VERSION=1\`，ops \`verify_admission\`/\`get_verification\`）；五维 \`LVMPS_ASSEMBLY_VERIFY_DIM_COUNT=5\`（TYPE/AUTH/DISPOSAL/MODE/CONSTRAINT）；具名状态 READY/ABSENT/MISMATCH/CORRUPT/UNAVAILABLE/UNDECIDABLE/NOT_APPLICABLE；报告可查询（失败后仍可读）；gate tuple 用真实观测版本，admission \`auth_version\`/\`disposal_version\` 0=采用真实观测/未声明、非 0 必须相等，不再合成 auth_version=1；缺失/不可用失败关闭并反向撤回；stage 9 全量就绪才发布（先检后发、零部分发布）。
- **C3 受治理派生类型与快照比较（\`kernel/type.h\` 追加；\`LVMPS_TYPE_SYSTEM_API_VERSION=3\`，\`_M2=2\` 保留）**：\`register_derived_type\`（从已注册父类型规范 CIC model bytes 派生 USER 类型版本，走相同判定/根/闭包/哈希/视图；不暴露模型编码器/不信任调用方模型字节）；\`compare_snapshot\` 与纯函数 \`lvmps_type_snapshot_first_diff\`/\`lv_type_snapshot_diff\`（EQUAL/CONTENT/LENGTH/偏移/hash）；binding.h 未改。
- **C4 A1 真实候选执行（\`kernel/update.h\` 追加；\`LVMPS_UPDATE_API_VERSION=2\`，\`_V1=1\` 保留）**：\`lv_update_a1_exec_context\`（真实 plugin loader/cell core/handle/gate/fault log + 隔离执行器 \`lv_update_a1_exec_ops{launch,stop}\`、staging 实际隔离与 artifact/path/symbol）与 \`lv_update_a1_exec_record\`；请求/结果尾部追加 a1_* 字段；A1 状态 NOT_STARTED/RUNNING/PASSED/FAILED/BUDGET_EXHAUSTED/REFUSED/UNKNOWN/STOPPED；legacy 无上下文请求 fail closed（\`update.a1\`）；候选规则始终 \`candidate_rules_active=0\`；失败/未知/清理失败不提交且旧代保留。
- **C5 五维所有权（\`kernel/ownership.h\`，第 53 头）**：\`LVMPS_OWNERSHIP_API_VERSION=1\`、\`LVMPS_OWNERSHIP_OPS_SYMBOL="lvmps_ownership_ops_v1"\`（kplug.resource）；复用 \`LV_OWNERSHIP_DIM_*\` 五维；每对象每维唯一所有者记录（owner kind CELL/LOGICAL/POOL，\`ownership_generation\`，状态 NONE/HELD/TRANSFER_PENDING/ENDING/ENDED/ISOLATED）；\`acquire/derive/transfer_begin/transfer_confirm/end/check_write\`、\`obligation_add/obligation_resolve\`、\`get/list/get_transfer/list_transfers/list_obligations/stats\`、\`open/close\`；转移须接收者确认且义务结清或显式移交；未知效果保留责任；END 三选一 RELEASE/TRANSFER/POOL；旧主 confirm 后即时失权；持久化失败/未知不报完成；错误码/原因闭集不扩，新增 \`ownership.*\` detail。
- **C6 kplug 清单（\`kernel/initial.h\` 追加）**：\`lv_initial_material_id\` 追加 9..25（protocol_system/lifecycle/slots_handover/deps/control/effects/outbox/faults/store/recovery/artifact/diag/bridge/bridge_python/resource/scheduler/verify_hooks）；\`LVMPS_KPLUG_MANIFEST_API_VERSION=1\`；\`lvmps_kernel_plugin_manifest\`/\`lvmps_kernel_plugin_loaded_snapshot\`/\`lvmps_kernel_plugin_manifest_check\`；类 INITIAL_ROOT/BOOT_UPDATE/KERNEL_PLUGIN/OPTIONAL_VERIFY；flags REQUIRED/AVAILABLE/OPTIONAL/MERGED_SO；loaded flags UNLISTED/VERSION_MISMATCH/ID_MISMATCH/DUPLICATE；effects/outbox/faults/store/recovery/artifact/diag/bridge/bridge_python 为 REQUIRED|AVAILABLE；resource/scheduler 仅声明（无 REQUIRED）；verify_hooks OPTIONAL；M1 catalogue/7 项必需组语义不变。
- **WP-13 auth/unit 追加（m10-auth-unit-gaps）**：\`auth.h\` 追加 \`LVMPS_AUTH_MAX_PARENT_DEPTH=16u\` 与 \`auth.parent_depth\` token（超过深度界失败关闭 DEPTH_EXCEEDED）；\`unit.h\` 追加 \`LVMPS_UNIT_CYCLE_CHAIN_MAX=64u\`、\`lv_unit_analysis_report.cycle_chain/len/truncated\`、\`LVMPS_UNIT_ANALYSIS_REPORT_V1_SIZE\`（旧前缀兼容；循环观察仅限 §12 边界）；既有字段/前序不变。
- **C6 后续 kplug 包装器**：WP-07 已落盘 `kplug_resource.c`；当前 \`src/v111/plugins/initial/kplug_*.c\` 共 14 个（含 kplug_resource），由既有 \`v111-plugins\` 自动发现；**不新增公开 BUILD 入口**，入口矩阵不变。

## 约定

- **C17、ASCII-only（头文件）、Linux-only**。公共头必须可独立包含（每个头自包含）；`make v111-check` 逐个验证并检查必需头集合与 user/kernel 表面隔离。
- **用户面/内核面隔离**：`common.h`、`abi.h`、`type.h`、`bridge.h`、`control.h`、`protocol.h`、`plugin/*`（含 M3 `plugin/protocol.h`/`plugin/meta.h`、M5 `plugin/dependencies.h`、M6a `plugin/disposal.h` ext/adapter ABI）不得包含 `kernel/` 或暴露机制表/内部插件环境/内部指针；`kernel/` 只面向内核 C 插件与 Stage-0（M6c `kernel/{update,process,host,trust}.h` 与 M10 `kernel/ownership.h` 均为内核层，不加入 user-facing），`kernel/type.h` 复用 `plugin/checker.h` 的检查器 hook ABI；`protocol.h` 只含共享协议声明数据。
- **错误码闭集**：`common.h` 的 0/10/11/12/20/21/22/23/30/31/32/40/41/42/43/50/51/255；未知数值不解释为成功。22/50 仅由声明它们的接口发出（gate 声明两者）。诊断原因用 `lv_reason` 单独表达，不扩错误码；各 M1 服务错误映射见对应头注释（实现与探针按该映射对齐）。
- **三态不可折叠**：`LV_TRI_LEGAL/PROBLEM/UNDECIDABLE`；非法值在聚合时按 `UNDECIDABLE`（失败关闭）。未知不等于通过。`lv_checker_budget`/`lv_auth_budget` 耗尽与缺失/版本不符/检查器失败必须可区分并可观察。
- **失败关闭**：缺失/损坏/不可用/超预算/版本不符不产生效果；错误路径与成功路径同样显式。
- **回调不在锁内**：gate 的 hook 与目标回调在锁外调用；提交点只做版本复核、预留与票据；句柄表/判定器/CellCore 不持锁调用插件。
- **结构体布局**只是同域同 ABI 主版本的本地接口，不是跨进程/跨版本线格式；跨域用版本化 codec（`codec_version`）与结构校验。改变布局/错误语义须 ABI 主版本变更或显式契约变更。
- **句柄/票据不是权限本身**：句柄表是权威；派生权可追溯，父代失效级联；非受限能力不得传入受限域；票据一次性、不转授。
- **模式 ≠ 信任/隔离**：`LV_MODE_UNRESTRICTED` 不等于可信或已隔离；受限也不等于物理隔离。M1 只创建/绑定受限 Cell；非受限授予/恢复 M4。
- **类型/检查/约束/行为分离**：类型层只判断；检查器不执行约束/处置/命题兑现；约束执行由内核边界与 gate 完成；行为正确性不由类型证明（残余由运行时边界、测试、对抗审核承担）。
- **无假桩**：声明但尚未实现的机制/服务不得以桩/静默降级“通过”。M0 实现（fixed point/gate/fault/loader/boot A0）已冻结并由 M0 证据覆盖；M1 服务（type/constraint/auth/meta/initial）由 M1 实现与独立验证落地；M2 服务增量（快照/视图/TypePin/CIC 池缓存）由 M2 实现与独立验证落地；M3（协议/装配/槽位/交接/生命周期/retire/unit）、M4（完整授权/多来源/绑定/模式）、M5（依赖视图/撤销编排/补偿适配）、M6a（效果/outbox/处置宿主/完整故障事实）、M6b（存储/恢复/制品/发布）、M6c（更新/回滚/代际、控制进程/xproc、host、信任/隔离）、M10（C1–C6：故障 observer、装配五维验证、派生类型/快照比较、A1 真实候选执行、五维所有权、kplug 清单）与 M7（Python 桥）由对应实现 lane 与独立验证落地；旧树 309 项不计入 v1.11。

## 契约变更登记

- **L0-01（M0）**：`lvmps_git_read_file` 改为 `lv_bytes_out *out`（cap 不足零写入、`out->len=required`、`LV_E_ARENA_FULL`）。
- **L0-02（M1，lead 批准；报告/README 登记）**：`kernel/plugin.h` 新增 `lvmps_plugin_loader_resolve(loader, load_id, symbol, out)`（增量；只在 ACTIVE 插件解析可选导出符号，未知 load id `E_STALE_HANDLE`、非 ACTIVE `E_NOT_READY`、缺符号 `E_OUT_OF_SCOPE/MISSING_COVERAGE`、空参 `E_INTERNAL`）；用于初材服务 ops 符号解析。不改变既有 loader 语义与用户 ABI 隔离。
- **M1 新增头（M1 冻结）**：`type.h`、`kernel/{type,constraint,auth,meta,initial}.h`；`plugin/plugin.h` 增加 call/outcome；`kernel/type.h` 复用 `plugin/checker.h` 的 checker ops；`lv_checker_dep`/`lv_checker_budget`/`lv_checker_path_class` 移至 `type.h` 由 `plugin/checker.h` 包含（原名不变）；`lv_checker_ops.content_hash` 明确为 checker 内容哈希、`lv_checker_query.content_hash` 为类型注册内容哈希（消除 M0 暂定注释的循环依赖）。
- **L0-03（M1 实现期，lead 裁定；见 `audit/implementation/v111-m1-contract-review.md`）**：`plugin/checker.h` 的 `lv_checker_ops` 在 `content_hash` 之后、`dependencies` 之前增加 `lv_checker_budget budget`；checker 必须在 ops 中显式声明 steps/bytes/depth（非零），type system 只校验并复制到 record/binding，不提供隐式默认；零/缺失预算→`LV_E_TYPE_MISMATCH`（reason `MISSING_COVERAGE`）；base checker 同样在 ops 中声明；不改变其它公共契约/服务语义。
- **L0-04（M2，追加式）**：`type.h` 增 M2 常量/上界/诊断 token；`lv_type_ownership` 末尾追加可选 M2 扩展（`dim_decls`/`action_rules`/`effect_attribution_rules`）；新增快照容器/信息/导入选项/结果、`lv_type_pin`、编译检查视图（spec/info/filter/result/stats）类型；M1 字段/布局前缀/语义不变；M1 档内容哈希不变，扩展存在时在 M1 哈希后追加 marker+扩展块。
- **L0-05（M2，追加式）**：`kernel/type.h` 的 `LVMPS_TYPE_SYSTEM_API_VERSION` 1→2；`lv_type_system_ops` 末尾追加 `export_snapshot/import_snapshot/get_current_type/verify_type_pin/compile_check_view/get_check_view/invalidate_check_views/revalidate_check_views/check_view_stats`；M1 操作与字段不变；明确快照只增合并/禁止复活/禁止改版本、视图失效→`E_CONSTRAINT_CHANGED`、`view_epoch` 双域语义与 TypePin；M1 type system 实现（m2-types）须同步 `api_version=2` 与 `struct_size`。调用方须按 `struct_size` 探测。
- **L0-06（M2，新增头）**：新增 `kernel/cic.h`（内核层，不暴露 lz2_*）；`lvmps_decider_cic_v1`/`kernel/judge.h`/`lv_decider` 不变；M2 可选符号 `lvmps_decider_cic_ops_v1`（`get_config_info/configure/get_pool_stats/get_cache_stats/invalidate_cache`）；`LVMPS_CIC_EVIDENCE_VERSION=2`（`LV_EVIDENCE_CIC` 的 `evidence.version`；m2-cic 须将判定证据版本置 2 并同步内部测试/常量）；能力/边界位与 `cic.*` 诊断 token；池/缓存语义见头注释。
- **L0-07（M2，契约检查/文档）**：`tests/v111/harness/{contract_check.c,check-headers.sh,README.md}`、`tests/v111/README.md`、本 README 更新为 26 头并加入 M2 编译期断言/必需头/口径；非 ABI 变更。
- **L0-08（M3.1，新增 9 头）**：新增 `protocol.h`（用户面共享协议声明）、`kernel/{protocol,assembly,slots,handover,lifecycle,retire}.h`、`plugin/{protocol,meta}.h`；M3 服务 API=1，可选扩展符号 `lvmps_retire_guard_ops_v1`/`lvmps_type_system_retire_ops_v1`/`lvmps_meta_loader_ext_ops_v1`；M1/M2 冻结头不改（见 `v111-m3-contract-review.md`）。
- **L0-09（M3.2，MPS-21 补丁）**：新增 `kernel/unit.h`（单元/原子/根/层号/可达集）；`lvmps_unit_ops_v1` 归 meta_loader 可选扩展；`kernel/retire.h` 追加 `resolve_symbol` 与 D-4 说明；不新增 kplug/固定点；M3 共 10 新头。
- **L0-10（M4，新增 2 头 + 2 头追加）**：新增 `kernel/{binding,modes}.h`；`kernel/auth.h` 追加 P/T/B/L、多来源、策略/计划、绑定宿主与模型 ops（`lvmps_kernel_auth_model_ops_v1`）；`plugin/auth.h` 追加绑定语义、facts、`lvmps_auth_m4_v1`；M1 API=1/布局/符号不变；L0-M4-01..07 见 `v111-m4-contract-review.md`。
- **L0-11（M6b，新增 3 头 + 2 头追加）**：新增 `kernel/{store,recovery,artifact}.h`；`kernel/git.h` 追加写入/段归档/回滚/链校验；`kernel/image.h` 追加发布清单/签名引用/可复现构建；M0 只读/ProgramImage 与既有枚举/布局不变；M6b API=1。
- **L0-12（M3/M4/M6b 整合，本次 task-42；非 ABI 变更）**：本 README 更新为 41 头并登记 L0-08..11；\`check-headers.sh\` required 补 15 头（41）并把 \`protocol.h\`/\`plugin/{protocol,meta}.h\` 纳入 user-surface；\`contract_check.c\` 增 M3/M4/M6b 静态断言与符号/诊断 token 检查；\`tests/v111/README.md\`、\`tests/v111/harness/README.md\`、\`scripts/README.md\`、\`scripts/check-doc.sh\` 与 \`tests/v111/independent/config/entrypoints.conf\` 入口矩阵同步；无公共头字段/ABI 变更。
- **L0-13（M5，新增 4 头）**：新增 \`kernel/{views,deps,revocation}.h\` 与 \`plugin/dependencies.h\`；\`lvmps_deps_ops_v1\`、\`lvmps_revocation_ops_v1\`、\`lvmps_dependencies_v1\`；M5→M6a 单向依赖（\`revocation.h\` 使用 M6a \`effect.h\` 兼容快照）；不重定义 M6a effect/contribution/independence/disposal 类型；见 \`v111-m5-contract-review.md\`。
- **L0-14（M6a，新增 3 头 + 2 头追加）**：新增 \`kernel/{effect,outbox,disposal}.h\`；追加 \`kernel/fault.h\`（v2 全字段事实/默认动作/审计/报告；M0 最小 API/layout 不变）与 \`plugin/disposal.h\`（ext/outbox adapter ABI；v1 hook 不变）；\`lvmps_effect_ops_v1\`、\`lvmps_outbox_ops_v1\`、\`lvmps_disposal_host_ops_v1\`、\`lvmps_faults_ops_v1\`、\`lvmps_disposal_ext_v1\`、\`lvmps_outbox_adapter_v1\`；D-3/D-4/D-5 等按 \`v111-m6a-contract-review.md\`；当前公共头 48。
- **L0-15（M5/M6a 整合，本次 task-55；非 ABI 变更）**：本 README 更新为 48 头并登记 L0-13/L0-14；\`check-headers.sh\` required 补 7 头（48）并把 \`plugin/dependencies.h\` 纳入 user-surface；\`contract_check.c\` 增 M5/M6a 静态断言与 ops/魔数/诊断 token 检查；\`tests/v111/README.md\`、\`tests/v111/harness/README.md\`、\`scripts/README.md\`、\`scripts/check-doc.sh\` 同步；入口矩阵复核不变；无公共头字段/ABI 变更。
- **L0-16（M6c，新增 4 头；task-66 整合；非 user-facing）**：新增 `kernel/{update,process,host,trust}.h`（48→52 头）；`lvmps_boot_update_ops_v1`（`kplug_boot_update`）、`lvmps_control_ops_v1`（`kplug_control`）；host/xproc/trust 为直接 API；不新增固定点；非初材 kplug 由既有 `v111-plugins` 自动发现 `src/v111/plugins/initial/kplug_*.c` 构建（13 个 wrapper，无新公开 BUILD 入口）；M6c 4 头均为 `kernel/` 层，不加入 user-surface；README 更新为 52 头，`check-headers` required 52，`contract_check` 增 M6c 静态断言/符号/token 检查，`tests/v111/README`、`harness/README`、`scripts/README`、`scripts/check-doc.sh` 与入口矩阵同步；无公共头字段/ABI 变更。
- **L0-17（M10，新增 1 头 + 8 头追加；task-80 整合；`ownership.h` kernel-only）**：新增 `kernel/ownership.h`（52→53 头，`lvmps_ownership_ops_v1`）；追加 `kernel/{fault,gate,assembly,update,type,initial}.h`（C1–C6）与 `kernel/{auth,unit}.h`（WP-13 parent depth/cycle chain）；`LVMPS_UPDATE_API_VERSION=2`（`_V1=1`）、`LVMPS_TYPE_SYSTEM_API_VERSION=3`（`_M2=2`）；`LVMPS_FAULT_OBSERVER_API_VERSION=1`、`LVMPS_ASSEMBLY_VERIFIER_API_VERSION=1`、`LVMPS_UPDATE_A1_EXEC_API_VERSION=1`、`LVMPS_KPLUG_MANIFEST_API_VERSION=1`；`ownership.h` 为 kernel-only，不加入 user-surface；README 53 头、`check-headers` required 53、`contract_check` 版本断言（update=2/type=3）与 M10 静态断言/符号/token、tests/harness/scripts README/check-doc 同步；入口矩阵无新公开入口（C6 WP-07 kplug_resource 已落盘，当前 14 个 wrapper 仍由 v111-plugins 自动发现）；错误码/原因闭集与既有 52 头声明值不变。

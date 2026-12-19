# lv-MPS v1.11 M1.B 类型系统/基础类型/基础检查器/CIC 接入报告（task-23）

| 项 | 内容 |
|---|---|
| 任务 | task-23：M1.B 类型系统/基础类型/基础检查器/CIC 接入 |
| 执行者 | m1-types |
| 日期 | 2026-12-18 |
| 状态 | **实现、测试与集成复跑完成**；本报告只陈述已执行证据；不宣称任何 MPS 整项或 G2/G3 门通过；不提交 |
| 写区 | `src/v111/kernel/type/**`、`src/v111/internal/type/**`、`src/v111/plugins/initial/kplug_{type_system,base_checkers,base_types}.c`、`tests/v111/{unit,negative,adversarial}/…m1_type…`、本报告 |
| 未改动 | `include/lvmps/**`（L0-03 由 lead 修改，本代理只按新头实现）、`Makefile`、`scripts/**`、`tests/v111/harness/**`、旧 `src/tests/examples`、`external/`、`tests/v111/independent/**`（探针归 m1-verifier）、D13/提案正文；未执行 git commit/push/reset/checkout |
| 依据 | AGENTS.md；D13 v1.11（§5.1/§5.4/§6.2–§6.3/§6.7/§7/§8/§12.5/§13/§17–§19、附录 B/C）；P-013（D1–D4/D7/D9）；CIC-001；`v111-architecture-plan.md` §3.4/§7/§8/§12/§15；`v111-m1-contract-report.md` §2.2–§2.9/§4/§7；`v111-m1-contract-review.md`（含 L0-03）；M0 契约/出口评审；`v111-m1-cic-report.md`；`tests/v111/independent/m1` 探针与验收计划 |
| 环境 | WSL2 Ubuntu 22.04；GCC 11.4.0；独立构建 `BUILD=/var/tmp/lv-mps-m1-types`；CIC 只读编译为 `libcic.a`（未改 `external/`） |

## 0. 结论摘要

1. **类型系统服务 `kplug.type_system` 完成**：实现 `kernel/type.h` 的全部 ops（`register_checker/get_checker/register_type/get_type/get_type_by_tag/resolve_root/seal/stats`）与 fast CHECK 门钩子；注册、seal 前后分相、基础根/无自证/无环、版本不可变、内容哈希、CIC 模型经固定点判定器校验、根解析、错误映射与统计均落盘为真实实现，无桩、无默认放行。
2. **基础根完成**：`lvmps_base_type_catalog()` 返回 11 项目录（必需根 `memory/cpu/handle/ownership` + `gpu/path/quota/effect/service/external_io/exec` 扩展）；`kplug.base_checkers` 注册 11 个 base-root 检查器（每个基类型一个，绑定到该基类型 v1，fast/O(1)、显式声明预算 1024/4096/8、无堆分配/无阻塞/无系统调用）；`kplug.base_types` 注册 11 个 `BASE_ROOT` 类型（最小规范 CIC 模型经 `lvcic_model_build_minimal` 构造、模型范围/残留/义务、声明性构成与五维所有权、base-root 检查器绑定）；`seal()` 要求必需基类型齐全并拒绝之后的 base 注册。
3. **CIC 接入完成**：`register_type` 经固定点 judge（`LV_JUDGE_TYPE`、view_codec=1、空 facts、预算 STEPS=200000/BYTES=65536/DEPTH=128）调用 `kplug.decider_cic`；LEGAL 才注册，PROBLEM→`LV_E_TYPE_MISMATCH`，UNDECIDABLE/缺 decider/预算→`LV_E_UNJUDGED` 并保留 decider 原因与 `budget_kind`；非规范/损坏模型→`LV_E_TYPE_MISMATCH`；任何非 LEGAL/错误路径都不注册类型。
4. **三个初材包装源完成**：`kplug_type_system.c`、`kplug_base_checkers.c`、`kplug_base_types.c` 导出 `lvmps_kernel_plugin_v1` 与 `lvmps_{type_system,base_checkers,base_types}_ops_v1`，调用宿主导出实现；由 `make v111-plugins` 构建为 `$(BUILD)/v111/kplug/kplug_<name>.so`（不链接两库）。实例状态按包装映射隔离，支持同进程多 boot 尝试（P01 失败注入场景）。
5. **L0-03 已按裁定实现**：`lv_checker_ops.budget` 为显式声明；base/USER 检查器均须声明非零 steps/bytes/depth，type system 只校验并复制，**不提供隐式默认**；缺失/零预算→`LV_E_TYPE_MISMATCH`（reason `MISSING_COVERAGE`）。
6. **测试**：新增 4 个 unit、6 个 negative、3 个 adversarial（共 13 个测试二进制 + 1 个测试工具头）。本机独立 BUILD 实跑 `make BUILD=/var/tmp/lv-mps-m1-types v111-test`：**118/118 PASS**（unit 37/37、negative 57/57、adversarial 24/24；含 `v111-check` 的 89 checks + 25 headers 编译）；`make check-ascii` OK（71 files）。独立验证侧：lead/m1-verifier 报告真实 ABI M1 探针 **202/202 PASS**（P01–P11、EU1–EU8）；本代理在 19:20 私有复跑中 P01/P02/P04/P05/P06/P09/P10/P11 通过，其余探针/夹具侧问题已逐项定位并交 m1-verifier 修正（§5.3），本代理未改探针。
7. **未覆盖/不外推**：M1 仅受限模式最小切片；类型快照/持久版本/恢复、完整 CIC 前端/判定池/缓存、完整所有权执行、慢路径/跨进程检查器、GPU/Lean、协议/装配/Python/隔离/性能均属后续（§7）；M1 通过不等于 MPS 整项或生产可用。

## 1. 交付文件

| 文件 | 内容 |
|---|---|
| `src/v111/internal/type/type_internal.h` | 内部契约（非公共 ABI）：插件 id/hash/version、hook id、依赖 id、base checker 命名、base 检查器声明预算、注册表容量、宿主导出 helper 原型、base-root 表结构 |
| `src/v111/kernel/type/type_system.c` | 类型系统服务：每实例状态、检查器/类型槽（原子发布、不可变）、重依赖/根解析、CIC judge 映射、fast CHECK 钩子、seal/stats、生命周期 |
| `src/v111/kernel/type/base_checkers.c` | base-root 表（11 项）与 `kplug.base_checkers` 宿主实现：11 个 base 检查器、安装、init/fini、显式预算声明 |
| `src/v111/kernel/type/base_types.c` | `lvmps_base_type_catalog()`（11 项，4 必需）、`kplug.base_types` 宿主实现：最小规范模型、scope/ownership/composition、安装、init/fini |
| `src/v111/plugins/initial/kplug_type_system.c` | `kplug.type_system` 包装源（入口 + ops 符号；dep `kplug.kernel_auth`） |
| `src/v111/plugins/initial/kplug_base_checkers.c` | `kplug.base_checkers` 包装源（入口 + ops 符号；dep `kplug.decider_cic`） |
| `src/v111/plugins/initial/kplug_base_types.c` | `kplug.base_types` 包装源（入口 + ops 符号；dep `kplug.base_checkers`） |
| `tests/v111/unit/m1_type_test_util.h` | 实现侧测试夹具（真实 arena/handle/CellCore/fault/judge/gate + 真实 type/base 实现 + 真实 CIC decider；无桩） |
| `tests/v111/unit/m1_type_registry_test.c` | 目录/必需根记录、seal 前后相、注册/查询/根解析、版本不可变与 supersede、检查器/类型负例、未知查询 |
| `tests/v111/unit/m1_type_hook_test.c` | 经真实 gate 的 fast CHECK 钩子：LEGAL/PROBLEM/UNDECIDABLE/budget/error/invalid、查询信封、未知版本/标签、零回调 |
| `tests/v111/unit/m1_type_cic_binding_test.c` | CIC 判定映射：PROBLEM、深度预算、损坏/尾随字节、模型哈希伪造、缺 decider/重绑恢复 |
| `tests/v111/unit/m1_type_multi_instance_test.c` | 同进程多实例隔离与停止/重启（P01 多 boot 尝试所需） |
| `tests/v111/negative/neg_m1_type_{base_after_seal,unrooted_checker,cic_problem,missing_decider,self_member,zero_budget}.c` | 6 个具名拒绝负例（精确退出码 + 原因 + 零副作用断言） |
| `tests/v111/adversarial/adv_m1_type_{self_cert,concurrent_hook,verdict_forgery}.c` | 3 个对抗：自证/基础根伪造/标签冲突、注册与钩子并发、伪造 verdict/状态/目标标签 |
| 本报告 | `audit/implementation/v111-m1-types-report.md` |

未改：`include/lvmps/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、`tests/v111/independent/**`、`src/v111/boot/**`、`external/**`、旧树。构建/链接/整库编排由 m0-contract（task-21）与 lead 完成；本代理只提供包装源与通道/模块路径。

## 2. 设计要点

### 2.1 实例与并发模型

- `kplug.type_system` 的每个已加载包装映射拥有一个实例（`ops->ctx`）：init 时 `calloc` 实例状态、注册 fast CHECK 钩子并返回本实例 ops；fini 释放。状态含互斥锁、judge/gate 指针、原子统计与定长槽表（检查器 128、类型 128、依赖 16、成员 16、列表 16）。同一进程可有多个实例（P01 中 fx1 保持 ACTIVE 时 fx2/fx3 再次装载/卸载 type_system），fixture 各用独立 gate/judge。
- 已发布槽不可变；注册/seal/stats 在实例锁内串行化，**CIC judge 调用在锁外**（不持 ts 锁调用 decider）。槽的 `used` 以 release/acquire 原子发布；fast 钩子与根解析对已发布槽做无锁扫描（无堆分配、无互斥、无系统调用），满足 fast 路径要求。
- 已知 M1 限制：同一 `.so` 路径被两个活跃实例同时装载时由动态链接器共享包装静态变量（M1 单实例/路径限制）；初始材料组与探针均为不同路径复制或单实例使用。钩子注册后无卸载接口，gate 生命周期必须不超出 type_system 插件生命周期（初材组卸载顺序由 boot/fini 决定；钩子在卸载后不得再被调用）。

### 2.2 检查器注册（`register_checker`）

- 基本校验：`struct_size`/flags/reserved/ops、`api_version`、`checker_id`（非空、长度上限）、`checker_id_hash==fnv1a64(id)`、version/type_id/type_version/content_hash 非零、`check` 非空、依赖数/依赖指针结构合法。
- **L0-03**：`ops->budget.steps/bytes/depth` 必须全部非零（reserved=0）；type system 校验并复制到 record/binding，未提供任何默认预算；缺失/零预算→`LV_E_TYPE_MISMATCH`/`MISSING_COVERAGE`。
- 路径类别：M1 类型钩子为 fast CHECK，仅接受 `LV_CHECKER_FAST`；`LV_CHECKER_SLOW` 注册即拒绝（`LV_E_OUT_OF_SCOPE`/`SLOW_PATH_DISALLOWED`），不静默降级为快路径，也不把它放进 fast 钩子。
- 分相：seal 前仅 `BASE_ROOT`；seal 后 base→`LV_E_NOT_READY`，仅 `USER`。
- 基础根检查器：必须绑定目录中的 base 类型（`type_id` 基础区间、`type_version=1`）、使用规范 base 命名空间中的**该类型对应** `base.checker.<name>` id，且不得有依赖（根即根）；root 信息指向自身；`flags=BASE_ROOT`。
- 用户检查器：不得使用 base 类型 id / base 命名空间；必须至少一个依赖；逐依赖校验 `checker_id` 非空且 hash 匹配、非自依赖（`E_OUT_OF_SCOPE`）、无重复依赖；按 `(id, min_version)` 解析已注册检查器（缺失→`E_OUT_OF_SCOPE`/`MISSING_COVERAGE`），版本满足 `>= min_version`；所有依赖必须解析到同一个 base root 检查器/基类型（多根→拒绝）。因此依赖链闭合、版本匹配、根可达；顺序注册使自环/互证环不可表示（A→B 时 B 未注册即拒）。
- 版本不可变：同 `(checker_id, version)` 内容相同（origin/flags/path_class/绑定类型/content_hash/budget/依赖/check 回调）幂等返回既有记录；不同内容→`LV_E_TYPE_MISMATCH`。
- 实现选择：契约要求调用方 ops 在 type system 生命周期内有效；本实现仍将 `lv_checker_ops` 结构体复制进注册表（并把 checker_id/dependencies 重指向注册表自有存储），避免调用方栈上 ops/依赖在注册返回后悬垂；`check` 回调指针与 `ctx` 按调用方提供值保留（用户检查器 ctx 生命周期仍由插件负责）。

### 2.3 类型注册（`register_type`）

校验顺序（与 M1 探针与错误映射对齐）：

1. 参数/结构（`struct_size`、reserved、flags 保留位、origin、id/version/tag 非零）→`LV_E_INTERNAL`。
2. 分相：seal 前 USER / seal 后 BASE_ROOT→`LV_E_NOT_READY`（`NOT_READY`）。
3. 来源身份与自证禁止：BASE_ROOT 必须使用目录 id、`type_version=1`、tag 等于 base id、规范名、flags=BASE_ROOT（否则 `E_OUT_OF_SCOPE`）；USER 不得有 BASE_ROOT 标志、不得使用 base 区间 id、tag 必须 `>=0x2000` 且不在 base 区间、名字不得为 `base.*` 保留命名空间（否则 `E_OUT_OF_SCOPE`）。
4. 模型/范围/构成/所有权完整性：模型 format/encoding 版本、`bytes` 非空、`content_hash==fnv1a64(bytes,len)` 且非零；scope `summary`/`residual_note` 必填、flags=0、列表合法；composition flags/reserved、成员角色/flags、列表上限与总项非空；ownership 维度为五维非零子集、default_owner 非空、至少一条转移/END/义务/派生规则。（缺项→`E_TYPE_MISMATCH`/`MISSING_COVERAGE`；结构非法→`E_INTERNAL`。）
5. 构成成员：自引用→`E_OUT_OF_SCOPE`；成员未注册→`E_OUT_OF_SCOPE`；USER 必须至少一个成员；沿已注册成员递归收集可达类型集合并计算深度（USER 深度 = 成员最大深度 + 1）；成员链必然到 base（已注册成员均以 base 为根）。
6. **CIC 模型判定**（在锁外）：见 §2.4。任何非 LEGAL/错误均不注册、不发布类型。
7. 检查器绑定：按 ref `(id, version)` 精确查找（缺失→`E_TYPE_MISMATCH`/`MISSING_COVERAGE`）；ref 与记录 id_hash 一致；检查器 `type_id/type_version` 必须等于候选类型（别绑→`E_TYPE_MISMATCH`）；BASE_ROOT 类型必须绑定 base-root 检查器（USER 类型绑定 base 检查器→`E_OUT_OF_SCOPE`）；ref 的 BASE_ROOT 标志与来源一致。
8. 依赖/构成对应（USER）：绑定检查器的每个直接依赖，其绑定类型必须落在候选类型构成成员的可达集合中；检查器链根的 base 类型也必须在可达集合中（对应性/根一致性失败→`E_TYPE_MISMATCH`）。
9. 内容哈希与版本不可变：用规范字段流（含契约版本、origin/flags/tag/id/version/名、原始模型字节、scope 文本与列表、解析后的 checker binding（id/hash/version/path_class/content_hash/budget/依赖）、composition（列表、成员引用）、ownership）计算 FNV-1a 64 内容哈希（非零；明确非密码学，仅为完整性/追溯与幂等判断）；同 `(type_id, type_version)` 内容相同→幂等 OK（不重复发布）；不同→`E_TYPE_MISMATCH`。
10. tag 唯一性：同一 tag 可属于同一 type_id 的多个版本；不得属于不同 type_id（冲突→`E_TYPE_MISMATCH`/`TYPE_MISMATCH`）。
11. 发布：选取空闲槽、复制模型字节与所有字符串/列表到实例自有存储、原子发布、标记同 type_id 旧版本为 `SUPERSEDED`（旧记录仍可查询且不可变）、更新统计与拒绝计数。

错误优先级说明：CIC 判定先于检查器类型别绑校验，使“模型 PROBLEM/缺 decider”在检查器绑定不匹配时仍按 CIC 错误报告（P03 语义）；成员自引用/缺失与结构完整性仍先于 CIC。该顺序已在本报告 §6 登记。

### 2.4 CIC 判定接入

- 请求：`judge_kind=LV_JUDGE_TYPE`、`view_codec=LVMPS_TYPE_MODEL_VIEW_CODEC_V1(1)`、`view=模型规范字节`、`facts_codec=0`、`facts.len=0`、`mode=RESTRICTED`、预算 `STEPS=200000/BYTES=65536/DEPTH=128`；由固定点 judge 调用 `kplug.decider_cic`（decider 由初材组绑定到同一 judge）。
- 映射：`LEGAL`→继续；`PROBLEM`→`LV_E_TYPE_MISMATCH`（`cic_problem++`，原因保留 decider 值并回退 `TYPE_MISMATCH`）；`UNDECIDABLE`→`LV_E_UNJUDGED`（`cic_undecidable++`，保留 decider 原因与 `budget_kind`，如 `DEPTH_EXCEEDED`+`LV_BUDGET_DEPTH`、`BUDGET_EXHAUSTED`）；judge 返回 `LV_E_UNJUDGED`（缺 decider）→`LV_E_UNJUDGED`/`CHECKER_UNAVAILABLE`（`cic_undecidable++`）；判定器返回的其他错误（损坏/非规范模型→`E_TYPE_MISMATCH`、容量→`E_ARENA_FULL` 等）按原错误传播并保留诊断；decider 永不返回 LEGAL on error，调用方也不把非 LEGAL 升级为通过。
- 模型字节超过固定 M1 字节预算（>65536）在 CIC 之前即失败关闭为 `LV_E_UNJUDGED`/`BUDGET_EXHAUSTED`/`LV_BUDGET_BYTES`（不注册）。
- 本实现不改 CIC，不折叠三态，不重试/放大预算。

### 2.5 fast CHECK 钩子

- 在 type init 向 `env->gate` 注册：`id="kplug.type_system.check"`、kind=`LV_GATE_HOOK_CHECK`、path_class=`LV_HOOK_PATH_FAST`、version=1。init 要求 `env->gate` 与 `env->judge` 非空（缺任一→`LV_E_NOT_READY`，失败关闭）；缺 gate 无法注册钩子、缺 judge 无法做 CIC 校验，均不假装成功。
- 评估：未 seal→`LV_E_NOT_READY`；类型标签取 `request.target_type`（非零优先）否则 `request.target.type`；用 `request.versions.type_version` 在已发布槽中无锁解析；未知标签/版本→`E_UNJUDGED`/`MISSING_COVERAGE`；检查器缺失→`E_UNJUDGED`/`CHECKER_UNAVAILABLE`。
- 查询：`op/subject/target/mode` 取自请求；`type_id/type_version/content_hash` 为已注册类型记录；`facts_codec=0`、`facts.len=0`（M1 无操作事实）；`view_epoch=request.versions.view_epoch`；`budget=checker binding budget`（即 L0-03 声明值，探针可观察）。
- 结果：检查器返回错误→gate 得到该错误状态（如 `LV_E_INTERNAL`）且 verdict 强制 UNDECIDABLE；`status!=LV_OK`→不通过并保留状态；非法 verdict 枚举→`LV_E_UNJUDGED`；`PROBLEM`→`LV_E_OUT_OF_SCOPE`（保留原因，如 `OUT_OF_SCOPE`）；`UNDECIDABLE`→`LV_E_UNJUDGED`（保留原因，如 `BUDGET_EXHAUSTED`/`UNDECIDABLE`）；`LEGAL`→LEGAL。退出前校验 evidence 形状（非法则清空为 NONE）；evidence 仅随判决传递，不作为权限。
- 钩子不读/不执行 allow view、授权或处置；不修改对象；不使能约束处置。拒绝由 gate 统一写 BLOCKED 故障事实并保持零回调/零预留（M0 门语义）。
- 目标类型标签检查与句柄校验由 gate 先做：请求的 `target_type` 与句柄真实类型不符在钩子前被 gate 拒绝（`E_TYPE_MISMATCH`）；`target_type=0` 时钩子仍按句柄真实类型解析并检查。

### 2.6 基础类型目录与基础根

- `lvmps_base_type_catalog()`：11 项静态目录，顺序即 `LV_BASE_TYPE_* (0x1001–0x100B)`；`handle_type_tag==type_id`；`required=1` 仅 `memory/cpu/handle/ownership`；名字为 `LVMPS_BASE_TYPE_*_NAME`。
- `kplug.base_checkers`：为 11 项各注册一个 base-root 检查器（`base.checker.<name>`，绑定到对应基类型 v1，依赖为空），检查器逻辑为 O(1) 类型层判断：校验查询绑定到该类型版本、内容哈希非零、mode/op/subject 合法、M1 facts 为空、声明预算非零、若带 target 句柄则类型标签与该基类型一致；任何模型外情况 UNDECIDABLE、绑定不符 PROBLEM，绝不放行；不做约束/处置。预算在 ops 中显式声明（1024/4096/8）。
- `kplug.base_types`：为 11 项各注册一个 `BASE_ROOT` 类型（`type_version=1`）：最小合法 CIC 模型（`lvcic_model_build_minimal`，scope=基类型名；如 `base.memory` 为 107 字节模型；经 judge 判定 LEGAL 后才注册）、scope（summary/residual_note + 抽象/残留/义务列表）、声明性 composition（构造/字段/协议/效果面各 1 项，无成员）、五维所有权描述（按类型声明维度、默认所有者、转移/END/义务/派生规则）、绑定对应 base-root 检查器；install 前先检查参数/重复安装，安装失败返回首个错误并填 diag。
- **范围说明**：11 项目录均已作为声明性 base-root 类型/检查器注册；其中 `memory/cpu/handle/ownership` 是 M1 必需根。扩展项（gpu/path/quota/effect/service/external_io/exec）在 M1 仅提供类型目录项、模型、检查器与声明性所有权；不宣称具体资源分配/所有权转移/END 执行、GPU 设备可用性、外部 I/O 或执行入口已在 M1 实现（属 M2/M4/M6/M8）。`base.gpu` 的注册不依赖本机 GPU 设备（类型声明非设备实例）。
- `seal()`：幂等（已 seal 再调返回 OK）；要求至少 1 个 base-root 检查器且 4 个必需基类型均已注册为 BASE_ROOT；否则 `LV_E_NOT_READY`/`MISSING_COVERAGE`，不置 sealed。seal 后 base 检查器/类型注册一律 `LV_E_NOT_READY`。
- `resolve_root`：base 类型 depth=0，root 即自身与其 base-root 检查器（flags=BASE_ROOT）；user 类型 depth=成员最大深度+1，root 为绑定检查器链的 base 根（root_type/base 版本、root_checker id/hash/version），构成链根在注册时已核验在可达集合内。
- `stats`：sealed、检查器/类型总数、base 检查器/类型计数、拒绝计数、CIC PROBLEM/UNDECIDABLE 计数。

### 2.7 初材包装与构建对接

| 包装源 | plugin_id / hash | version | kind | deps | 导出 |
|---|---|---|---|---|---|
| `kplug_type_system.c` | `kplug.type_system` / `0x972a2cfc1c54e1a0` | 1 | GENERIC | `kplug.kernel_auth` | `lvmps_kernel_plugin_v1`、`lvmps_type_system_ops_v1` |
| `kplug_base_checkers.c` | `kplug.base_checkers` / `0xb6fc18b2397cf762` | 1 | GENERIC | `kplug.decider_cic` | `lvmps_kernel_plugin_v1`、`lvmps_base_checkers_ops_v1` |
| `kplug_base_types.c` | `kplug.base_types` / `0xeb3024a1cfa0fb43` | 1 | GENERIC | `kplug.base_checkers` | `lvmps_kernel_plugin_v1`、`lvmps_base_types_ops_v1` |

- 包装源只做入口转发：`init(env, &instance_state)` 调宿主导出 helper 获取本实例 state 与 ops，`fini` 释放；对 NULL/重复 init 失败关闭；ops 符号在 init 前返回 NULL（由 group loader 在装载成功后解析并校验非空）。
- 宿主实现与初始化顺序：`kplug.type_system` init 注册 fast CHECK 钩子并持有 gate/judge；group loader 在 7 项装载后依次解析 ops、调 `base_checkers.install(ts)`、`base_types.install(ts)`、`ts->seal()`；base_checkers 先于 base_types 使类型注册能解析 base-root 检查器。依赖顺序与 `kernel/initial.h`/`v111-m1-contract-review.md` 一致。
- 构建：`make BUILD=… v111-plugins` 由 build owner 生成 7 个 `.so` 于 `$(BUILD)/v111/kplug/`；包装源不编入 `liblvmps_v111.a`；宿主导出符号 + whole-archive + `-rdynamic` 使 `.so` 在 dlopen 时解析 `lvmps_*`/内部 helper。本代理未改 Makefile；构建目标由 m0-contract task-21 落盘并已在 20:10 复跑通过（7 个 wrapper 构建、202/202 探针、118/118 测试）。

## 3. 契约与实现裁定记录（交 lead/后续）

1. **L0-03（已裁定）**：`plugin/checker.h` 增加 `lv_checker_ops.budget`；本实现按新头要求显式声明/校验，无默认预算；base 检查器声明 1024/4096/8；测试 helper 的 USER 检查器声明 200000/65536/16。
2. **检查器类型绑定**：按冻结 `plugin/checker.h` 强制 `ops.type_id/type_version == 注册类型版本`；别绑拒绝（`E_TYPE_MISMATCH`）。P03 早期探针曾用同一检查器注册多个 type_id 并要求重绑后成功，与 P02 冲突；已报 m1-verifier/lead，最终探针与 202/202 证据按冻结契约处理。
3. **CIC 错误优先级**：模型判定先于检查器类型别绑校验（成员自引用/缺失与结构完整性仍先）；目的：CIC 模型错误可独立观察，且任何非 LEGAL 都不注册。若后续要求不同优先级，可在 M2 以显式错误优先级表统一。
4. **内容哈希口径**：FNV-1a 64 增量哈希覆盖规范字段流；明确非密码学；同 `(type_id, version)` 以内容哈希判等；模型字节原样纳入。M2 引入更强内容地址时走新格式/版本，不改 M1 版本语义。
5. **慢检查器**：M1 fast 钩子不接受 SLOW；注册即失败关闭（`SLOW_PATH_DISALLOWED`）。慢路径/解释器/跨进程检查器与严格热路径配置属后续里程碑。
6. **所有权**：注册校验 `lv_type_ownership` 声明完整性；base 类型给出五维声明性描述；实际所有权转移/END/资源执行不在本服务（类型层只判允许性）。
7. **基础扩展项**：11 项全部注册；不宣称扩展项对应资源/执行能力已在 M1 实现。
8. **ops 复制**：type system 复制调用方 `lv_checker_ops` 到注册表自有存储（重绑 id/依赖指针）；比“调用方保证 ops 生命周期”更严格保守，防止注册后悬垂；用户检查器 `ctx` 与 `check` 指针生命周期仍由插件负责（M2 需插件卸载与类型引用联动/墓碑化）。
9. **`lv_type_root_info.flags`**：base 根置 `LV_TYPE_FLAG_BASE_ROOT`，user 根为 0（头未细化；已在实现固定）。
10. **多实例/同路径限制**：每包装映射一实例；同一 `.so` 路径并发两活跃实例不在 M1 支持范围（会共享包装静态）；同进程不同路径/不同 BUILD 副本正常（P01）。
11. **钩子生命周期**：gate 无 remove-hook API；卸载 type_system 后 gate 不得再准入（M1 生命周期约定；M6/M8 需显式钩子回收/代际）。

## 4. 错误映射摘要（实现实际行为）

| 情形 | 返回 | reason（诊断） |
|---|---|---|
| 参数/结构/reserved/坏 struct_size/非法 origin/flags 保留位 | `LV_E_INTERNAL` | `INTERNAL` |
| 模型/范围/构成/所有权缺失；检查器缺失；别绑；内容冲突；tag 冲突；CIC PROBLEM；模型哈希不符 | `LV_E_TYPE_MISMATCH` | `MISSING_COVERAGE` / `TYPE_MISMATCH` / `VERSION_MISMATCH` |
| 未 seal 的 USER 注册、seal 后 BASE_ROOT、seal 缺必需基类型 | `LV_E_NOT_READY` | `NOT_READY` / `MISSING_COVERAGE` |
| base id/tag/name/checker 命名空间/root 声明误用；用户检查器无根/自依赖/未知依赖/多根；成员自引用/缺失；慢检查器 | `LV_E_OUT_OF_SCOPE` | `OUT_OF_SCOPE` / `MISSING_COVERAGE` / `SLOW_PATH_DISALLOWED` |
| CIC UNDECIDABLE / 缺 decider / 预算；模型超固定字节预算 | `LV_E_UNJUDGED` | 保留 decider 原因（`DEPTH_EXCEEDED`、`BUDGET_EXHAUSTED`、`CHECKER_UNAVAILABLE`、`MISSING_COVERAGE` 等）与 `budget_kind` |
| 未知 type/checker/root 查询 | `LV_E_OUT_OF_SCOPE` | `MISSING_COVERAGE` |
| 注册表/模型存储满 | `LV_E_POOL_FULL` / `LV_E_ARENA_FULL` | `CAPACITY` |
| 钩子：PROBLEM / UNDECIDABLE / 检查器错误 / 非法 verdict / 未知类型版本 | gate `E_OUT_OF_SCOPE` / `E_UNJUDGED` / 错误状态透传 / `E_UNJUDGED` / `E_UNJUDGED` | 保留检查器原因（`OUT_OF_SCOPE`、`UNDECIDABLE`、`BUDGET_EXHAUSTED`、`CHECKER_FAILED`、`MISSING_COVERAGE`…） |

## 5. 验证与证据

### 5.1 构建与测试（实现侧，WSL，2026-12-18 20:10–20:12）

命令（仓库根，独立 ext4 BUILD）：

```sh
make -j8 BUILD=/var/tmp/lv-mps-m1-types v111-test
make check-ascii
```

结果（完整日志 `/var/tmp/lv-mps-m1-types-v111-test.log`）：

- `[contract-check] PASS: 89 checks`；`[headers] PASS: 25 public headers compile standalone (C17, -Werror)`。
- `[run-v111-tests.py] summary suites=unit:37/37,negative:57/57,adversarial:24/24 total=118 passed=118 failed=0`。
- 本任务新增/相关：unit `m1_type_registry_test`、`m1_type_hook_test`、`m1_type_cic_binding_test`、`m1_type_multi_instance_test` 全 PASS；negative 6 项全 PASS（exit=1、具名原因、side_effect=0）；adversarial 3 项全 PASS。
- `make check-ascii`：`OK ascii: 71 files (Makefile, scripts, include/lvmps/*.h, src/v111/**/*.c, tests/v111/harness)`。

说明：v111-test 的 118 项包含各 lane 测试；本报告只对本任务 13 个测试与类型相关行为负责。测试入口由 build owner/lead 提供，未由本代理修改。

### 5.2 定向证据（本任务测试覆盖）

- **注册/根/不可变**（registry test）：目录 11 项/4 必需；seal 后 stats=sealed、base_type_count=11、base_checker_count=11；4 必需根记录逐字段校验（origin/flags/tag/name/model hash/scope/checker binding/base-root flag/budget/ownership/root depth=0）；扩展根 `base.gpu` 可解析 depth=0；USER pair 根 depth=1、root=base.memory/checker=base.checker.memory；绑定预算与依赖复制；同内容幂等 vs 改内容冲突；新版本 v2 注册后旧版本 `SUPERSEDED`、新旧均可取回且内容哈希不同；base id/tag/低 tag/基地名/BASE_ROOT 声明、缺检查器、别绑、自成员、缺成员、模型/范围/构成/所有权缺失均具名拒绝；零预算/无根/自依赖/未知依赖/慢检查器拒绝；seal 前置（USER 预 seal 拒绝、无必需基类型拒绝、非规范 base checker id 拒绝）；seal 后 base checker/type 均 `E_NOT_READY`；未知查询具名失败。
- **钩子/门**（hook test）：LEGAL 经真实 gate 恰一次回调，检查器收到 type_id/version、注册内容哈希、声明预算（200000/65536/16）、mode、view_epoch；PROBLEM→`E_OUT_OF_SCOPE/OUT_OF_SCOPE`、UNDECIDABLE→`E_UNJUDGED/UNDECIDABLE`、budget→`E_UNJUDGED/BUDGET_EXHAUSTED`、checker error→`E_INTERNAL/CHECKER_FAILED`、invalid verdict→`E_UNJUDGED`，全部零目标回调且 gate 落 BLOCKED 故障事实（每条拒绝 +1）；未知类型版本（task/请求 type_version=99）与未知目标标签→`E_UNJUDGED/MISSING_COVERAGE`、零回调；拒绝后合法对照仍成功。
- **CIC 绑定**（cic test）：PROBLEM 模型→`E_TYPE_MISMATCH/TYPE_MISMATCH`、`cic_problem+1`、rejected_types 增加、类型不注册不可查；140 层嵌套 Pi 模型→`E_UNJUDGED/DEPTH_EXCEEDED`、`budget_kind=DEPTH`、`cic_undecidable+1`、不注册；坏 magic/尾随字节→`E_TYPE_MISMATCH`；模型哈希伪造在 CIC 前被拒；解绑 decider→`E_UNJUDGED/CHECKER_UNAVAILABLE`、`cic_undecidable+1`、不注册；重绑后同类型重试成功（检查器幂等）。说明：reason 完全保留 decider 真实输出（不改写、不归一化）；本测试采用的 140 层模型实际命中 CUT_DEPTH（`DEPTH_EXCEEDED/DEPTH`）；若其他深层形状先命中 LOOKUP，decider 返回 `MISSING_COVERAGE` 并被原样保留（契约仅强制 `E_UNJUDGED`，原因诊断性保留）。
- **多实例**（multi_instance test）：同进程两实例并发 start/seal；各注册不同 USER pair；互查对方类型均 `E_OUT_OF_SCOPE`；stats 各 12 类型/11 基类型；停实例 2 后实例 1 仍可查；重启新实例可再注册。
- **负例**（6 项）：base_after_seal→`E_NOT_READY`（base 计数不变）；unrooted_checker→`E_OUT_OF_SCOPE`（检查器计数不变）；cic_problem→`TYPE_MISMATCH`（cic_problem+1、类型计数不变）；missing_decider→`CHECKER_UNAVAILABLE`（类型计数不变）；self_member→`E_OUT_OF_SCOPE`（类型计数不变）；zero_budget→`MISSING_COVERAGE`（检查器计数不变）。
- **对抗**：self_cert——用户 base 命名空间/base 绑定/BASE_ROOT 声明/跨 type_id tag 冲突均拒绝，base 根与类型计数不变，合法 rooted pair 仍成功；concurrent_hook——1 线程注册 24 个 USER pair 同时主线程 40 次门准入全部成功且检查器调用 40 次，结束后 36 类型全部可见、末个可查；verdict_forgery——LEGAL+错误状态、非法 verdict、LEGAL+非 OK 状态均零回调失败关闭，合法对照恰一次执行；`target_type=0` 仍按句柄真实类型受检；伪造目标类型标签被 gate 在钩子前拒绝且零回调。

### 5.3 与独立验证/probe 的对接记录

- 19:20 在真实初材组（7 个 `kplug_*.so` + 静态库 whole-archive + `-rdynamic`）下私有复跑 `tests/v111/independent/m1`：P01/P02/P04/P05/P06/P09/P10/P11 通过；P03/P07/P08 的失败逐项定位为探针/夹具侧问题并已同步 m1-verifier/lead：P03 深模型 1024B 缓冲不足（实际需 ~6.6KiB）、P03 unknown_type_version 未填请求 versions、P03 重绑控制与 P02 检查器别绑要求冲突、P07/P08 未初始化 `m1_bound_task` 致请求元组垃圾、P07 复用已卸载 load_id 与夹具 .so 旧于源文件。m1-verifier 已按冻结契约修正并记录；lead 通告最终真实 ABI **P01–P11 202/202 PASS、EU1–EU8 通过**。本代理未改 `tests/v111/independent/**`。
- type_system 与 m1-init（初材组/seal）、m1-cic（decider）、m1-auth（constraint/auth 钩子）、m1-loop（用户插件/任务）经冻结头与 ops 符号对接；初材顺序下钩子为 AUTH→type CHECK→constraint CHECK，任一非 LEGAL 即拒；本服务只做类型层判断，不重复约束/授权。
- m1-contract/m1-cic 反馈的两项集成阻断（type_internal.h 注释 `/*` 嵌套、base_checkers 未使用/未读取 table、L0-03 预算）已修复并复跑验证。

## 6. 未覆盖与限制（显式保留）

1. **M1 范围**：仅受限模式最小闭环；用户授权插件/多来源独立授权/非受限授予/跨对象修改/关键绑定持久化（M4）；完整 CIC 前端/判定池/缓存/恢复（M2）；协议/装配/槽位/交接/生命周期编排（M3）；依赖视图/服务解析/选择性撤销（M5）；效果/outbox/持久故障（M6a）；存储恢复/git 写/发布（M6b）；Stage-0 A1–A3/自举/元进程重建（M6c）；Python 桥（M7）；跨进程/隔离/性能（M8）均未覆盖。
2. **类型系统后续**：类型快照/持久版本/恢复、完整版本保留/固定引用（TypePin）、检查器插件卸载与类型引用联动/墓碑化、判定池/缓存、慢/解释器/跨进程检查器与严格热路径、完整 CIC 命题/证明义务（区间/额度/路径/时序）均未实现；当前仅内存注册表（实例生命周期内有效）。
3. **所有权**：仅声明性描述 + 注册校验；所有权转移/END/资源执行、效果归属、域治理执行不在本服务；GPU/路径/额度/外部 I/O/执行入口等扩展 base 类型仅为目录项/模型/检查器/声明，未实现具体资源能力。
4. **CIC 能力边界**：M1 仅模型声明/义务最小判定（TYPE）；Fix/带索引归纳/完整翻译/证明搜索等按 m1-cic 报告与 CIC-001 限制；facts 为空（facts_codec=0）。
5. **验证局限**：本任务测试为同进程、实现侧；未执行性能/TSan/跨进程/断电耐久；M1 探针由独立验证方执行，本报告引用其最终结论但不替代证据文件；不关闭任何 MPS 整项或 G2/G3。
6. **新增实现选择的契约留白**：见 §3（错误优先级、根 flags、ops 复制、慢检查器、扩展基类型范围、多实例同路径限制、钩子生命周期）。如需调整，要求公共头/契约显式变更并由 lead 裁定；本代理未改公共头。

## 7. 复跑命令

```sh
# WSL Ubuntu；仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make BUILD=/var/tmp/lv-mps-m1-types v111-build
make BUILD=/var/tmp/lv-mps-m1-types v111-plugins
make BUILD=/var/tmp/lv-mps-m1-types v111-test      # 含 v111-check；2026-12-18 20:12: 118/118 PASS
make check-ascii
# 独立验证（m1-verifier 入口；本代理未改探针）：
# python3 tests/v111/independent/m1/scripts/run_all.py --backend real-abi --build-root <BUILD>
```

证据：`/var/tmp/lv-mps-m1-types-v111-test.log`（本机 20:12 复跑）、`/var/tmp/lv-mps-m1-cic-final-evidence.log`（m1-cic/lead 复跑）、`audit/verification/v111/M1/runs/**`（m1-verifier 独立验收证据，归其写区）。

## 8. 未提交与写区声明

- 本任务未执行 `git commit/push/reset/checkout/clean`；未改 `include/lvmps/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、`tests/v111/independent/**`、旧树、`external/`。所有改动限于 §1 列出的写区文件。
- 本报告落盘后本代理停止测试树/实现写操作，供 lead 冻结快照做最终复跑与 M1 出口评审。

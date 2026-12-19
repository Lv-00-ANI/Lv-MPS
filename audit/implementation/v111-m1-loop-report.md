# lv-MPS M1.D 实现报告：meta_loader 最小 / C 直接插件 / 受限任务闭环

| 项 | 内容 |
|---|---|
| 任务 | task-25：M1.D meta_loader 最小/C 直接插件/受限任务闭环 |
| 执行者 | m1-loop |
| 日期 | 2026-12-18 |
| 状态 | 实现与实现侧验证完成；独立验证探针 P01/P07/P08 真实 ABI 复跑通过；未提交、未推送 |
| 依据 | AGENTS.md；D13 v1.11（§6.1–§6.3、§6.7、§8.1、§11.1、§12、§17、§18、附录 B/C）；P-013（D1–D4/D7/D9）；冻结公共头（`kernel/meta.h`、`plugin/{plugin,checker,auth,disposal}.h`、`kernel/{initial,gate,cell,fault,plugin}.h`、`type.h`）；`audit/implementation/v111-m1-contract-review.md`；`v111-m1-contract-report.md` §2/§4/§7；架构报告 §3.4/§7/§8/§12/§15；T5 G1–G3 与 M1 验收计划；`audit/verification/v111/M1/acceptance-plan.md`（EU6/EU7）；m1-verifier P07/P08 探针与 oracle O5/O6 |
| 写区 | `src/v111/kernel/protocol/**`（meta_loader 最小）、`src/v111/plugins/initial/kplug_meta_loader.c`、`examples/v111/**`、`tests/v111/{unit/m1_loop_*,negative/neg_m1_loop_*,adversarial/adv_m1_loop_*}`、本报告 |
| 未改动 | `include/lvmps/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、旧 `src/`/`tests/`/`examples/`、`external/`、D13 正文；未执行 git commit/push/reset/checkout |

## 0 结论摘要

1. 实现 `include/lvmps/kernel/meta.h` 冻结契约的最小 meta loader：`load_user/get_user/unload_user/count_user/get_target/get_checker_ops`；服务实现位于 `src/v111/kernel/protocol/meta_loader.c`（编入宿主库），`kplug_meta_loader.c` 仅作初材包装（导出 `lvmps_kernel_plugin_v1` 与 `lvmps_meta_loader_ops_v1`，经宿主导出符号解析实现）。
2. **多实例修正**：初版进程级 `g_meta_active` 单例在真实 ABI 探针 M1-P01 的“同进程第二个 fixture”场景失败（fx1 活跃时 fx2/fx3 的 meta_loader init 被拒）。已移除该全局状态，改为每 `env->arena` 一个独立 state（记录表/锁/生命周期/ops->ctx 全部 per-state；fini 只清自身，不误清其他实例；wrapper 每 .so 副本一份状态）。修复后 M1-P01 29/29 PASS（`fault_corrupt_group_fails_and_cleans_prior` loaded_before=4、`fault_missing_artifact_group_fails_and_cleans_prior` loaded_before=5）。
3. 实现 C 直接用户插件示例与夹具：`examples/v111/user_plugin_demo.c`（BUSINESS，显式 outcome、输出缓冲、失败/睡眠演示旋钮）、`user_plugin_checker_demo.c`（CHECKER + `lvmps_checker_v1`）及 5 个故意违规夹具（bad ABI、无 call、缺/多 hook 符号、`kplug.*` 命名空间主张）。
4. 实现受限任务闭环：真实 7 项初材启动后，C 用户插件仅作为 `get_target` 返回的 gate 目标回调运行；任务 Cell 绑定允许视图 + 显式 kernel-default 授权 + 版本元组；覆盖准入/结算/配额/缺键/DENY/显式空集/逐操作上限/缺授权/过期/跨模式/未知类型/UNKNOWN 结果/父停止/任务停止；拒绝路径零回调、具名原因、BLOCKED 故障事实；UNKNOWN 记 UNKNOWN 事实、不报完成。
5. 验证：实现侧 `m1_loop_*` 共 9 个测试在独立 BUILD 全部 PASS（unit 2、negative 5、adversarial 2；详见 §3）；独立验证探针真实 ABI：**M1-P01 29/29、M1-P07 22/22、M1-P08 18/18**（fresh lib/kplug 手编运行）。不宣称任何 MPS 整项或 G2/G3 门通过；未覆盖项见 §4。

## 1 交付物

| 路径 | 内容 |
|---|---|
| `src/v111/kernel/protocol/meta_loader.h` | 内部服务接口（非公共 ABI）：`lvmps_meta_loader_service_init/fini/ops`；说明多实例、fini 语义与 M1 限制 |
| `src/v111/kernel/protocol/meta_loader.c` | meta loader 实现：记录表（128 槽）、每个插件受限 Cell/独立 16 KiB arena、dlopen/ABI 校验/hook 符号一致性、init/fini 生命周期、gate 目标回调适配、越权/伪造票据检测、BYLOAD/BYPASS 故障事实、卸载排空与失败重试 |
| `src/v111/plugins/initial/kplug_meta_loader.c` | 初材包装：`kplug.meta_loader` v1（hash `0x1b9fd8e2a61451fd`，与 m1-init 目录一致），导出 `lvmps_kernel_plugin_v1` / `lvmps_meta_loader_ops_v1`，不链接宿主库 |
| `examples/v111/user_plugin_demo.c` | C 直接 BUSINESS 用户插件示例（governed call、显式 outcome、可选输出缓冲、演示/测试旋钮） |
| `examples/v111/user_plugin_checker_demo.c` | C 直接 CHECKER 用户插件示例（导出 `lvmps_checker_v1`，仅类型层三态） |
| `examples/v111/user_plugin_{badabi,nocall,hookmismatch,extra_checker,kernel_claim}.c` | 故意违规夹具：用于 ABI/符号/命名空间拒绝与对抗测试（非真实插件模板） |
| `examples/v111/README.md` | 示例/夹具/旋钮/构建说明 |
| `tests/v111/unit/m1_loop_meta_loader_test.c` | 141 checks：loader ABI/记录/目标调用/outcome 映射/bypass/失败清理/卸载/子 Cell/在途/多实例 |
| `tests/v111/unit/m1_loop_task_closure_test.c` | 24 checks：真实 7 初材 + 受限任务闭环 |
| `tests/v111/unit/m1_loop_common.h` | negative/adversarial 共享测试辅助（不进入套件自动发现） |
| `tests/v111/negative/neg_m1_loop_*.c` | 5 个负例（ABI/命名空间/hook 不一致/bypass/在途卸载） |
| `tests/v111/adversarial/adv_m1_loop_*.c` | 2 个对抗（outcome/票据伪造/陈旧回调；并发生命周期+伪装 hook/id 拒绝） |

## 2 实现要点与契约对应

### 2.1 装载与 ABI 校验（`load_user`）

- 参数：`spec` 的 `struct_size` 不足、`flags/reserved/reserved2` 非零、`path` 空、`max_inflight==0`、非零但非法的 `parent`、输出记录 `struct_size` 非法 → `LV_E_INTERNAL`（无副作用）；记录表满 → `LV_E_POOL_FULL`。
- `dlopen(RTLD_NOW|RTLD_LOCAL)` 失败 → `LV_E_NOT_READY`；缺入口符号 `lvmps_user_plugin_v1` → `LV_E_TYPE_MISMATCH`；`api_version != 1` / 描述符小于 ABI / 平台 ABI 不兼容 / 缺 `init` / 未知 hook 位 → `LV_E_TYPE_MISMATCH`（reason `ABI_INCOMPATIBLE` 或 `TYPE_MISMATCH`）；`flags/version(id=0)` 非法、id 空/超长(>127)/FNV 不一致、`BUSINESS|META` 缺 `call`、期望 id/hash/version 不符 → `LV_E_TYPE_MISMATCH`。
- **hook 符号一致性**：`LV_PLUGIN_HOOK_CHECKER/AUTH/DISPOSAL` 与导出符号 `lvmps_checker_v1/lvmps_auth_v1/lvmps_disposal_v1` 必须精确对应（缺符号或多余符号均拒）；校验各 ops 形状（api_version、path_class、version/flags、id 与 hash、内容哈希/类型绑定、依赖项、回调非空）。`BUSINESS/META` 只要求 `desc.call != NULL`。
- **M1 明确限制（非静默降级）**：`dependency_count > 0` 不解析，失败关闭为 `LV_E_NOT_READY / MISSING_COVERAGE`；`LV_PLUGIN_HOOK_TYPE/OUTBOUND` 无冻结用户 hook ABI，失败关闭为 `LV_E_NOT_READY`。
- **身份**：用户插件 id 落在保留的 `kplug.` 命名空间（内核材料身份）→ `LV_E_TYPE_MISMATCH / TYPE_MISMATCH`；名称/语言/来源不带来内核角色或权限。重复活跃 id 在 init 前拒绝（`LV_E_TYPE_MISMATCH`），失败记录不占用 id。
- 装载创建 **RESTRICTED** Cell（可位于请求的父 Cell 下），`CREATED→LOADING→(init)→READY→RUNNING`；每插件一个独立、有界 16 KiB 实例 arena（堆后备、卸载/清理时释放）；插件 id 复制到 state 自有存储。
- 加载/绑定不等于授权：load 成功后不产生任何效果；唯一受治理入口是 `get_target` 返回的回调与 `get_checker_ops` 的只读 ops。

### 2.2 失败清理与生命周期

- **init 失败**：仍以 `instance_state` 调 `fini`（可能为 partial-init 状态）；返回原错误（`meta_err_normalize` 规范闭集）；记录 `FAILED`；若 fini/清理成功则 Cell 销毁、dlclose、释放 arena；若 fini/清理失败则记录 `FAILED|FINI_FAILED`，保留 Cell（FAILED）、dl_handle、arena 与 fini 状态，供 `unload_user` 重试；不报半启用。
- **卸载（ACTIVE）**：在途目标调用计数或 Cell 有未终结子 Cell / 在途预占时返回 `LV_E_DRAINING`，状态不变；否则 `UNLOADING→DRAINING→DRAINED→fini→DESTROYED→dlclose→UNLOADED`。fini 失败 → `UNLOAD_FAILED|FINI_FAILED`（可重试，Cell 保持 DRAINED）；重试成功才报成功；成功后旧 `load_id` 的 `get_target/get_checker_ops/unload` 返回 `LV_E_STALE_HANDLE`。
- **在途计数**：目标回调在 state 锁内校验记录仍是同一 `load_id` 且 `ACTIVE` 后递增 `inflight`、锁外调用插件、返回后递减；`unload_user` 在同一锁下复核 `inflight==0` 后才进入 `UNLOADING`。卸载与回调线性化：一旦进入 `UNLOADING`/已卸载，新回调失败关闭且不进入插件代码。
- **子 Cell 活跃性**：`lv_cell_info.children` 计入历史 DESTROYED 子 Cell，不能直接判忙；实现逐个子 Cell 枚举并检查 `state != DESTROYED`（超过 64 个保守判忙，失败关闭）。
- **服务 fini**：仍有 ACTIVE/LOADING/UNLOADING/UNLOAD_FAILED 或待清理 FAILED 用户插件时返回 `LV_E_DRAINING`（state 保留可重试）；不擅自卸载用户插件（group 卸载在有活跃用户插件时诚实失败，避免孤儿）；所有用户插件均已终结后销毁锁并标记 state 失效。
- **多实例**：无进程级全局状态；同进程可并存多个初材集/loader state；每 state 独立记录表与 fini；单元测试覆盖双实例各自 load/invoke/unload/fini 互不影响。wrapper 的 `g_meta_state` 为每个已加载 .so 副本一份。

### 2.3 目标回调与显式 outcome 映射

- `get_target` 仅对 ACTIVE 且含 `BUSINESS|META` 与 `call` 的插件返回 `fn/ctx`；CHECKER-only 返回 `LV_E_NOT_READY`；卸载后/未知 id 返回 `LV_E_STALE_HANDLE`。`ctx` 为 per-record 稳定回调上下文（含 `load_id`），永不在 state 生命周期内释放；旧上下文不能触达新加载插件。
- **旁路检测**：回调收到的 `ticket/request` 必须匹配（`ticket_id/nonce` 非零、cell、op、mode、effect_kind 一致）；`ticket==NULL`、零票据或篡改票据一律在进入插件前失败关闭：返回 `LV_E_OUT_OF_SCOPE`、`report.outcome=UNKNOWN`、零插件调用，并在有 fault log 时追加 `LV_FAULT_PHASE_BYPASS` 事实（subject=request->actor，失败/实际处置 `TERMINATE`）；`request==NULL` 或回调参数非法则 `LV_E_INTERNAL/UNKNOWN`。该检测是纵深防御，不替代 gate 权威。
- `lv_user_call` 由 `lv_gate_request` 适配：mode/effect_kind/op/subject/target 透传；M1 args/out 为空切片；`args_codec=0`。`desc.call` 返回码与 `result.status` 均规范到闭集；返回码非 OK 优先作为 `target_status`，并原样返回给 gate（`lvmps_gate_invoke` 如实传播）；`outcome` 绝不从 status 推断。
- **outcome 映射**：`PERFORMED→LV_FINISH_PERFORMED`；`NOT_PERFORMED→NOT_PERFORMED`；`PARTIAL→PARTIAL`；`UNKNOWN→UNKNOWN`；`NONE`/非法值/`result.struct_size` 非法 → `LV_FINISH_UNKNOWN`（失败关闭；gate 追加 UNKNOWN 事实并释放预占，不报完成）。`result.evidence` 在交给 gate 前校验（kind/len/data），非法 → outcome UNKNOWN 且非 OK 状态（不把坏证据当成功）。
- 输出缓冲：M1 gate 适配传空 out；示例插件按契约实现“空 out=未请求输出；cap 不足→`LV_E_ARENA_FULL` + `out.len=required` + `NOT_PERFORMED`”（见 §5 契约观察）。

### 2.4 受限任务闭环（`m1_loop_task_closure_test`）

真实 Stage-0：`image`（dev-unsigned）→ `boot_select/verify` → `boot_load_initial_group`（7 项初材，kplug 目录）→ `boot_commit`；`type_system.stats` 确认已 seal 且基础类型 ≥4（含 memory/cpu/handle/ownership）；`get_type_by_tag(base.memory, 1)` 取 base 类型版本。任务为 RESTRICTED 子 Cell（`quota=2,max_inflight=4`）；绑定 allow view `(LV_EFFECT_NONE, base.memory tag)` + `LV_AUTH_BINDING_KERNEL_DEFAULT`（policy_version/binding_gen/task_gen=1）+ gate 版本元组（view_epoch/service_gen/binding_gen/task_gen/type_version/auth_version/constraint_version 非零，disposal_version=0）。C 用户插件经 `meta_loader.load_user` 装载、`get_target` 取回调、`lvmps_gate_invoke` 调用。

覆盖结果（24 checks 全过）：允许操作恰执行一次并结算（in_flight/reserved=0）；结算后第二次（units=2）成功；配额超限（units=3>quota2）→ `E_POOL_FULL`、零调用、BLOCKED 事实；缺键→`E_UNJUDGED/MISSING_COVERAGE`；DENY→`E_OUT_OF_SCOPE/OUT_OF_SCOPE`；显式空集→`E_OUT_OF_SCOPE`；逐操作 max（3>2）→`E_OUT_OF_SCOPE`；过期→`E_LEASE_EXPIRED`；缺授权→`E_UNJUDGED/AUTH_MISSING`；未知类型 tag→类型 CHECK 失败关闭 `E_UNJUDGED`；跨模式（非受限能力入受限域）→`E_OUT_OF_SCOPE/MODE_VIOLATION`（故障事实按尝试模式 UNRESTRICTED 记录）；以上拒绝均零回调、报告 `NOT_PERFORMED`、BLOCKED 事实；UNKNOWN outcome→gate 返回 OK 但报告 `LV_FINISH_UNKNOWN`、追加 UNKNOWN 事实、在途释放；父 Cell DRAINING 阻断子任务准入；任务 DRAINING 后拒绝、DESTROYED 后不再准入；卸载后 `get_target` 陈旧、fini 恰一次。所有调用均在 `LV_EFFECT_NONE` 最小闭环内；STATE/EXTERNAL 处置仍按 M0 拒绝路径属 M6a。

## 3 测试与证据（WSL Ubuntu 22.04，GCC 11.4，2026-12-18）

环境：仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`（工作树 dirty，无提交）；独立 ext4 BUILD `/var/tmp/lv-mps-loop`（`liblvmps_v111.a`、`libcic.a`、`kplug/*.so`、`examples/*.so`、测试二进制）；示例/探针夹具另置 `/var/tmp/m1-loop-dev`、`/var/tmp/m1v-user-fixtures`、`/var/tmp/m1-loop-probes`。

### 3.1 构建

| 命令 | 结果 |
|---|---|
| `make BUILD=/var/tmp/lv-mps-loop v111-build` | RC=0；`liblvmps_v111.a` 含 `meta_loader.o`（`src/v111/plugins/**` 未入库） |
| `make BUILD=/var/tmp/lv-mps-loop v111-plugins` | RC=0；7 个 `kplug_*.so`（含 `kplug_meta_loader.so`）+ 7 个 `examples/*.so` |
| `make check-ascii` | RC=0；`OK ascii: 71 files`（含本 lane C 文件） |

### 3.2 本 lane 测试（独立 BUILD；通过 `make` 目标与直接复跑两种方式核对）

| 套件/测试 | 结果 | 关键观察 |
|---|---|---|
| `unit/m1_loop_meta_loader_test` | PASS（141 checks，0 failed） | 见 §3.3 |
| `unit/m1_loop_task_closure_test` | PASS（24 checks，0 failed，loaded=7） | 真实 7 初材 + 受限任务闭环 |
| `negative/neg_m1_loop_abi_reject` | PASS exit=1 reason=E_TYPE_MISMATCH side_effect=0 | bad ABI/无 call/错误期望 id/版本，init 零调用、无 ACTIVE |
| `negative/neg_m1_loop_kernel_namespace` | PASS exit=1 reason=E_TYPE_MISMATCH side_effect=0 | `kplug.*` 用户 id 与借用内核 id 均拒 |
| `negative/neg_m1_loop_hook_mismatch` | PASS exit=1 reason=E_TYPE_MISMATCH side_effect=0 | 缺 checker 符号 / 多余 checker 符号均拒 |
| `negative/neg_m1_loop_bypass_noticket` | PASS exit=1 reason=E_OUT_OF_SCOPE side_effect=0 | 无票据回调零调用、UNKNOWN、BYPASS 事实 |
| `negative/neg_m1_loop_unload_inflight` | PASS exit=1 reason=E_DRAINING side_effect=0 | 在途拒绝卸载、记录保持 ACTIVE、结算后卸载成功 |
| `adversarial/adv_m1_loop_outcome_forgery` | PASS（28 checks） | NONE/invalid/UNKNOWN/error 不产生 PERFORMED；篡改已准入票据→BYPASS、零调用；旧回调卸载后/重载后均陈旧且不触达新插件 |
| `adversarial/adv_m1_loop_concurrent_lifecycle` | PASS（17 checks，20 成功/23 尝试） | 4 线程同 id load/invoke/unload：重复装载被拒、init==fini==call==20、零错误、无活跃残留；伪装 hook/id 插件 init 前全拒 |

整套运行（同一 BUILD）：
- `make BUILD=/var/tmp/lv-mps-loop v111-unit`（25 测试时）→ `summary suites=unit:25/25`；后续含其他 lane 新增单测的复跑 → `unit:33/33`，其中两项 `m1_loop_*` 均 PASS。
- `make BUILD=/var/tmp/lv-mps-loop v111-negative` → `summary suites=negative:39/39`（含本 lane 5 项）。
- `make BUILD=/var/tmp/lv-mps-loop v111-adversarial` → `summary suites=adversarial:15/15`（含本 lane 2 项）。
- 说明：在 m1-auth 并行新增 negative 测试文件的时刻运行 `v111-test`，Makefile 启动时快照的测试清单与运行器扫描到的文件不一致，出现“binary missing”与 M0 `loader_concurrency` 瞬时失败；本 lane 9 项在该次运行中仍全部 PASS。这是并行编辑期的构建清单竞态，不是本 lane 测试失败；收口复跑以各套件独立结果为准。

### 3.3 单元测试覆盖明细（`m1_loop_meta_loader_test`，141 checks）

- 初始化/ops 形状/空 state 失败关闭/同进程双实例独立性（各自空表、各自 fini 不相互影响）。
- 装载、记录字段（ACTIVE、hooks、id/hash/version、cell 为 RUNNING RESTRICTED）、init 恰一次、count/get_user、受治理调用恰一次、结算清零、卸载（fini、Cell DESTROYED、旧 id STALE、UNLOADED 记录可读、同 id 可重载）。
- outcome 矩阵：not_performed/partial/unknown/none/invalid/error（含 UNKNOWN/BYPASS 事实、在途释放、错误状态传播）。
- 旁路与伪造：NULL 票据、零票据、已准入但篡改的票据、NULL ctx/request/report。
- init 失败（fini 仍调用、FAILED、无目标、fini 恰一次）；fini 失败（UNLOAD_FAILED|FINI_FAILED、重试成功、trace 2 次）。
- ABI/身份拒绝矩阵（bad ABI、无 call、缺/多 hook 符号、`kplug.*`、错误期望 id/版本、缺失路径）均 init 零调用。
- 参数校验（NULL spec/越界 struct_size/flags/max_inflight=0/NULL path/非法 parent/坏输出记录）、未知 id 的 get/unload/target/checker、NULL 输出参数、NULL out 记录容忍。
- CHECKER 插件：get_checker_ops 字段/哈希/类型绑定、无 call 无 target、卸载后 STALE；重复活跃 id 拒绝且 init 零调用，卸载后可重载。
- 父任务下装载；活跃子 Cell 阻止卸载（E_DRAINING）且记录保持 ACTIVE，子 Cell 终结后卸载成功。
- 在途调用期间卸载拒绝（E_DRAINING）；在途调用仍完成并结算；结算后卸载成功。
- 服务 fini 在有活跃用户插件时 E_DRAINING；卸载后成功；同一 env 顺序 re-init 成功。

### 3.4 独立验证探针真实 ABI 复跑（fresh 编译，`/var/tmp/m1-loop-probes`，使用当前工作树 lib + `/var/tmp/lv-mps-loop/v111/kplug`）

| 探针 | 结果 | 关键证据 |
|---|---|---|
| M1-P01 初始材料/失败清理 | **29/29 PASS**（rc=0） | `fault_corrupt_group_fails_and_cleans_prior`: `err=E_NOT_READY loaded_before=4 stage=7 loader_records=5`；`fault_missing_artifact_group_fails_and_cleans_prior`: `loaded_before=5`；fx1 活跃时 fx2/fx3 可独立装载 meta_loader 等前序材料 |
| M1-P07 C 直接插件 | **22/22 PASS**（rc=0） | load/invoke、约束/授权拒绝零调用、用户 checker 注册与三态、unload/stale、bad ABI/no-call/wrong-id/missing path、init/fini 失败、`kplug.privileged` 用户 id 拒绝、跨模式拒绝 |
| M1-P08 受限任务 | **18/18 PASS**（rc=0） | 允许操作恰一次/结算/配额、四类拒绝、缺键、未判定、缺授权、跨模式、配额竞争唯一赢家、父停止、任务停止 |

探针协作记录：P01 首次真实 ABI 暴露多实例单例问题（m1-init/m1-auth 报告），修复后 P01 全过；P07 首轮 21/22 的 `unrestricted_target_in_restricted_domain_rejected` 失败根因是探针在 `biz_load` 已卸载后仍用其取 target（早退 `E_STALE_HANDLE`、`rep` 未初始化），已通知 m1-verifier；其更新探针后 fresh 复跑 22/22。P08 18/18。m1-init 独立复验：同进程 fx1 保持活跃时 fx2/fx3 正常重初始化，其真实 group 集成测试 647 checks PASS，P01 29/29 PASS（与本节一致）。
（探针源码与独立证据目录归 m1-verifier；本报告只记录复跑结果，不修改其写区。）

## 4 未覆盖、限制与风险（显式保留）

1. **M1 范围**：仅受限模式、`LV_EFFECT_NONE`、内核默认授权最小、M1 事实（内存故障日志）。STATE/EXTERNAL 的处置绑定/outbox/持久故障/外部上报属 M6a；用户授权绑定/多来源/非受限授予属 M4；协议负载/嵌套受治理调用/用户元协议属 M3；Python 桥/隔离/跨进程/性能/TSan 属后续。M1 通过不等于 MPS 整项或生产可用。
2. **用户插件依赖**：`dependency_count > 0` 在 M1 明确拒绝（`LV_E_NOT_READY/MISSING_COVERAGE`），未实现依赖解析（M3）。
3. **hook 族**：`AUTH`/`DISPOSAL` 仅做符号/形状校验与记录，M1 不接线（M4/M6a）；`TYPE`/`OUTBOUND` 无冻结用户 ABI，M1 拒绝；`get_checker_ops` 返回插件借用指针（重取时复核形状），其注册/根链校验由类型系统负责。
4. **调用面**：M1 目标回调传空 args/out 切片；插件输出缓冲语义仅在插件 ABI 层实现/示例，gate 适配不传输出缓冲；短缓冲路径未通过 gate 测试（M3 协议负载时覆盖）。
5. **容量与生命周期**：loader 记录表 128 槽；记录保留用于审计（UNLOADED/FAILED 不回收），同进程累计装载 >128 次将 `LV_E_POOL_FULL`（重载/换代长期运行需 M3 记录回收或实例重建）；每插件实例 arena 16 KiB、id ≤127 字节；每 state 固定记录表占用 loader 实例 arena（已 `_Static_assert <= 60 KiB`，满足 64 KiB 初材 arena，若未来增槽需调整）。
6. **同进程 C 信任边界**：M1 用户插件为宿主受信同进程 C，无隔离（M8）。回调拒绝伪造票据/旁路与旧 context 是纵深防御；同进程恶意 C 仍可直接执行自身代码/内存操作，不能宣称不可信隔离。插件不获得机制表/内核内部指针/内核地址；无 sanctioned 旁路入口。
7. **旁路事实**：目标回调对直接旁路尝试的 BYPASS 事实尽力写入（有 fault log 时）；日志满时按 M0 语义无法记录，回调仍失败关闭，不把“未记录”当成功。
8. **CI/构建竞态**：并行 lane 在 `make` 启动后新增测试文件会使该次 runner 清单与 Makefile 快照不一致（观察到的 “binary missing”/瞬时失败）；收口需在编辑静止后复跑（lead 已复跑 83/83 PASS）。独立探针 Makefile 的 `probes/m1_p*.c` 通配会包含 `m1_probe_common.c`（重复 main），建议 m1-verifier 收窄/排除；本 lane 用显式文件列表 fresh 构建。
9. **契约观察（未改公共头）**：`lv_user_call` 以 `const lv_user_call *` 传入，而 `plugin.h` 要求短输出缓冲时写回 `out.len=required`；示例通过 `(lv_bytes_out *)&call->out` 写调用方自有 slice（底层对象非 const），建议后续 ABI 评审显式化该字段所有权/可变性。`count_user` 语义按“记录数（含失败/已卸载审计记录）”实现，与内核 loader `count` 口径一致。
10. **未提交**：按规则无 commit/push；工作树 dirty 标识见 §3；本报告不替代 lead 复跑与独立验证归档。

## 5 文件清单（本 lane 新增）

- `src/v111/kernel/protocol/meta_loader.h`、`src/v111/kernel/protocol/meta_loader.c`
- `src/v111/plugins/initial/kplug_meta_loader.c`
- `examples/v111/user_plugin_demo.c`、`user_plugin_checker_demo.c`、`user_plugin_badabi.c`、`user_plugin_nocall.c`、`user_plugin_hookmismatch.c`、`user_plugin_extra_checker.c`、`user_plugin_kernel_claim.c`、`README.md`
- `tests/v111/unit/m1_loop_meta_loader_test.c`、`m1_loop_task_closure_test.c`、`m1_loop_common.h`
- `tests/v111/negative/neg_m1_loop_abi_reject.c`、`neg_m1_loop_kernel_namespace.c`、`neg_m1_loop_hook_mismatch.c`、`neg_m1_loop_bypass_noticket.c`、`neg_m1_loop_unload_inflight.c`
- `tests/v111/adversarial/adv_m1_loop_outcome_forgery.c`、`adv_m1_loop_concurrent_lifecycle.c`
- `audit/implementation/v111-m1-loop-report.md`

## 6 复跑命令（WSL Ubuntu，仓库根，独立 BUILD）

```sh
make check-ascii
make BUILD=/var/tmp/lv-mps-loop v111-build
make BUILD=/var/tmp/lv-mps-loop v111-plugins
make BUILD=/var/tmp/lv-mps-loop v111-unit        # 含 m1_loop_meta_loader_test / m1_loop_task_closure_test
make BUILD=/var/tmp/lv-mps-loop v111-negative    # 含 5 个 neg_m1_loop_*
make BUILD=/var/tmp/lv-mps-loop v111-adversarial # 含 2 个 adv_m1_loop_*
# 独立探针（m1-verifier 写区；fresh 手编示例）
bash tests/v111/independent/m1/scripts/build_fixtures.sh /var/tmp/m1v-user-fixtures
B=/var/tmp/lv-mps-loop/v111
for p in m1_p01_initial m1_p07_cplugin m1_p08_task; do
  (cd tests/v111/independent/m1 && cc -std=c17 -O2 -g -Wall -Wextra -Werror \
    -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L \
    -I../../../../include -Iprobes -Iport probes/$p.c probes/m1_fixture.c \
    probes/m1_helpers.c probes/m1_model.c probes/m1_probe_common.c \
    -Wl,--whole-archive $B/liblvmps_v111.a $B/libcic.a -Wl,--no-whole-archive \
    -rdynamic -pthread -ldl -lm -o /var/tmp/m1-loop-probes/$p)
  LVMPS_V111_KPLUG_DIR=$B/kplug LVMPS_M1_USER_FIXTURE_DIR=/var/tmp/m1v-user-fixtures \
    LVMPS_V111_BUILD_DIR=$B /var/tmp/m1-loop-probes/$p
done
```

## 7 结论

本 lane 交付的 meta loader、C 直接用户插件示例/夹具与受限任务闭环实现，已通过实现侧 unit/negative/adversarial（9 项，含 141+24 checks 两项单元测试与并发/伪造对抗），并在真实 7 项初材 + 真实 kplug 的独立验证探针 M1-P01/P07/P08 中复跑通过（29/29、22/22、18/18）。多实例单例缺陷已在发现后修复并经 P01 复验。未覆盖与 M1 边界（§4）保持显式；旧 309 项不计入；本报告不宣称任何 MPS 整项或 G2/G3 门通过，最终由 lead 复跑、m1-verifier 独立证据与用户审批收口。

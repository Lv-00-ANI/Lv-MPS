# v1.11 M1.A 初材装配/启动报告（task-22）

| 项 | 内容 |
|---|---|
| 状态 | **实现与实现侧测试完成**（M1.A 范围内）；真实 7 初材联调 + 故障注入通过；独立探针 M1-P01 修复后 29/29；本代理独立 BUILD 最终 `v111-test` **105/105 全绿**（unit 33、negative 51、adversarial 21）；待 lead 复核/整合，不提交 |
| 日期 | 2026-12-18 |
| 任务 | task-22（M1.A 初材装配/启动：catalog/plan/validate、group load/seal/失败逆序清理、services 绑定） |
| 执行者 | m1-init |
| 写区 | `src/v111/initial/**`、`src/v111/internal/initial/**`、`tests/v111/unit/m1_initial_*`、`tests/v111/negative/neg_m1_initial_*`、`tests/v111/adversarial/adv_m1_initial_*`、`audit/implementation/v111-m1-init-report.md`；经 lead 明确授权追加：`src/v111/boot/boot.c`、`src/v111/internal/boot/boot_internal.h`（group 事务内部增量）、`src/v111/boot/plugin_loader.c`（L0-02 `lvmps_plugin_loader_resolve` 实现） |
| 依据 | AGENTS.md；P-013；`v111-m1-contract-review.md`（冻结评审 §2/§3）；`v111-m1-contract-report.md` §2/§4/§7；`include/lvmps/kernel/initial.h`（冻结）；`v111-architecture-plan.md` §3.4/§7/§8/§12/§15/§18；`audit/verification/v111/M1/oracle/O1-initial-material.md`；m1-verifier M1 验收计划；m0-exit-review |
| 未改 | `include/lvmps/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、旧 `src/tests/examples`、`external/`、D13/提案正文；未 commit/push |

## 0. 结论摘要

1. **catalogue + plan 校验完成**：`lvmps_initial_catalog` 返回 8 项静态目录（7 项 M1 必需/可装载 + `kplug.boot_update` 保留 M6c，required=0/available=0）；`lvmps_initial_plan_validate` 无副作用校验完整性、无重复/未知/保留项、依赖偏序、artifact/path 非空、artifact 属于 ProgramImage.artifacts（image 可为 NULL），并给出具名 reason 与点名 entry 的 detail。
2. **group loader 完成**：`lvmps_boot_load_initial_group` 在 boot 事务内（STAGING、持 boot 锁）按 plan 顺序经 `lvmps_boot_load_initial` 装载 7 项；全部装载后经 `lvmps_plugin_loader_resolve` 解析 7 个服务符号并零参调用；校验 ops API/结构大小后依次 `base_checkers.install(ts)` → `base_types.install(ts)` → `ts.seal()`，最后填 `lv_initial_services`。任一失败：boot FAILED、已装载项逆序 unload（fini/Cell DESTROYED/记录 UNLOADED）、services 清零、无 ACTIVE；`out_count`=失败前已装载数，`out_records` 在清理后刷新为最终非 ACTIVE 记录。
3. **boot 内部增量（lead 授权）**：`src/v111/boot/boot.c` + `internal/boot/boot_internal.h` 增 `lvmps_boot_internal_group(boot, fn, on_failed, ctx, diag)`，boot 锁改 recursive 以在整组装载期间保持事务原子性；M0 公共 API 行为不变（`boot_stage0` 等既有测试通过）。`lvmps_plugin_loader_resolve`（L0-02）在 `plugin_loader.c` 实现（锁内查记录 + dlsym，不调用插件回调）。
4. **测试**：实现侧新增 10 项（unit 4、negative 4、adversarial 2）：
   - `m1_initial_plan_test`（253 checks）、`m1_initial_group_test`（146）、`m1_initial_group_real_test`（647，真实 7 个 .so + 故障注入）、`m1_initial_resolve_test`（35）、`adv_m1_initial_plan_order`（126，7! 全排列）、`adv_m1_initial_resolve_race`（342，resolve/unload 竞争）、negative ×4。
   - 独立 BUILD `/var/tmp/lv-mps-m1init-test` 的 `make v111-test`：修复前 82/83（唯一失败为 m1-auth WIP 测试 `m1_auth_service_test`，非本 lane；本 lane 10 项全部 PASS）；修复后最终复跑 **105/105 PASS**（unit 33、negative 51、adversarial 21；日志 `/var/tmp/m1init-final-v111-test.log`，见 §5.3）。
5. **真实 7 初材联调**：happy path 装载顺序/身份/ACTIVE/services/type stats(sealed=1, base_types=11, base_checkers=11)/commit ACTIVE/重复 group 拒绝全部通过；故障注入覆盖损坏/缺失后序 .so（3/4/5 项已装载后失败）、resolve 缺符号、ops API 版本不符、install 失败、seal 失败，全部 FAILED + 逆序清理 + 无半成品。
6. **独立探针 M1-P01**：首跑 25/27；2 个失败定位为同进程多 fixture 下 m1-loop 的 meta_loader 宿主单例（`g_meta_active`），非 group 逻辑；已报 lead/m1-loop。m1-loop 移除单例、m1-auth per-instance 重构后，本代理直编 P01 复核 **29/29 PASS**（fault_corrupt loaded_before=4/loader_records=5；fault_missing loaded_before=5；见 §5.4）。
7. **未覆盖/边界**：M1 仅受限模式与 7 项初材；boot_update/A1–A3/旧代保留/回滚属 M6c；decider_cic 每 .so 映射单例（M1 限制）、resolve 无 diag、committed group 无公共卸载入口等见 §6。

## 1. 交付文件

| 文件 | 内容 |
|---|---|
| `src/v111/initial/initial_plan.c` | 静态 catalogue（id/plugin_id/FNV hash/version/required/available/deps/ops symbol）、`lvmps_initial_catalog`、`lvmps_initial_plan_validate`、内部 desc/catalog 查找与诊断 helper |
| `src/v111/initial/initial_group.c` | `lvmps_boot_load_initial_group`：事务回调、plan/image 校验、按序装载（spec 期望 id/hash/version、kernel role、cell max_inflight=1/quota=1）、7 服务符号解析与零参调用、ops 校验、base checkers/types install、seal、services 填充、失败后记录刷新 |
| `src/v111/internal/initial/initial_internal.h` | 内部组件名/版本、catalog 上限、cell 几何常量、内部 helper 原型（不对外） |
| `src/v111/internal/boot/boot_internal.h` | 增 `lvmps_boot_internal_group_fn` / `lvmps_boot_internal_group_fail_fn` / `lvmps_boot_internal_group` 声明与语义注释（内部） |
| `src/v111/boot/boot.c` | 递归 boot 锁；`lvmps_boot_internal_group` 实现（STAGING 校验、持锁回调、失败 cleanup→FAILED→on_failed）；其余公共行为不变 |
| `src/v111/boot/plugin_loader.c` | L0-02 `lvmps_plugin_loader_resolve` 实现（锁内查记录/dlsym、状态与错误映射） |
| `tests/v111/unit/m1_initial_test_util.h` | 独立期望的初材顺序/名字/artifact/ops 表与 plan/image fixture 构造（不读实现 catalogue） |
| `tests/v111/unit/m1_initial_plan_test.c` | catalogue 字段/哈希/依赖/保留项；plan 正例、参数/缺失/重复/未知/保留/空字段/artifact 成员/顺序违例与诊断点名（253 checks） |
| `tests/v111/unit/m1_initial_group_test.c` | 无 .so 依赖的 group 语义：参数前置、SELECTED/VERIFYING/ABORTED 拒绝、校验失败/加载失败（缺失/损坏/错误身份）→ FAILED、count、loader 计数、services 清零、commit/abort（146 checks） |
| `tests/v111/unit/m1_initial_group_real_test.c` | 真实 ABI：真实 7 个 kplug .so happy path + commit；复制目录故障注入（损坏 base_checkers/decider、缺 base_types）；运行时编译假 base_types 注入 resolve/ops 版本/install/seal 失败（647 checks） |
| `tests/v111/unit/m1_initial_resolve_test.c` | L0-02 正/负：解析并调用真实导出符号、缺符号、未知 load id、FAILED/UNLOADED 非 ACTIVE、空参、独立第二插件（35 checks） |
| `tests/v111/negative/neg_m1_initial_*.c` | 4 项负例：plan 缺必需项、group 非 STAGING、错误身份插件、M1 plan 含 boot_update |
| `tests/v111/adversarial/adv_m1_initial_plan_order.c` | 7! 全排列仅规范序通过；逐项删 artifact；未知 id/entry flags；校验不改写入参（126 checks） |
| `tests/v111/adversarial/adv_m1_initial_resolve_race.c` | resolve 与 unload 并发竞争 48 轮；只允许 OK（非空符号）或 E_NOT_READY，绝不崩溃/误码（342 checks） |
| `audit/implementation/v111-m1-init-report.md` | 本报告 |

## 2. 契约实现

### 2.1 catalogue（`initial.h` §catalogue）

| # | id | plugin_id | FNV-1a64 hash | ver | req | avail | depends_on | ops_symbol |
|---:|---|---|---|---:|---:|---:|---|---|
| 1 | LV_INIT_META_LOADER | kplug.meta_loader | 0x1b9fd8e2a61451fd | 1 | 1 | 1 | – | lvmps_meta_loader_ops_v1 |
| 2 | LV_INIT_KERNEL_AUTH | kplug.kernel_auth | 0xf04b5d7ad3765230 | 1 | 1 | 1 | meta_loader | lvmps_kernel_auth_ops_v1 |
| 3 | LV_INIT_TYPE_SYSTEM | kplug.type_system | 0x972a2cfc1c54e1a0 | 1 | 1 | 1 | kernel_auth | lvmps_type_system_ops_v1 |
| 4 | LV_INIT_DECIDER_CIC | kplug.decider_cic | 0x8494e549f1a772ac | 1 | 1 | 1 | type_system | lvmps_decider_cic_v1 |
| 5 | LV_INIT_BASE_CHECKERS | kplug.base_checkers | 0xb6fc18b2397cf762 | 1 | 1 | 1 | decider_cic | lvmps_base_checkers_ops_v1 |
| 6 | LV_INIT_BASE_TYPES | kplug.base_types | 0xeb3024a1cfa0fb43 | 1 | 1 | 1 | base_checkers | lvmps_base_types_ops_v1 |
| 7 | LV_INIT_CONSTRAINT | kplug.constraint | 0x4ccdf96f26799ceb | 1 | 1 | 1 | base_types, kernel_auth | lvmps_constraint_ops_v1 |
| 8 | LV_INIT_BOOT_UPDATE | kplug.boot_update | 0xf51a7e6b47903168 | 1 | 0 | 0 | kernel_auth, type_system, constraint | – |

- 7 项必需/可装载项与冻结头顺序、各 lane 包装描述符（id/hash/version/deps）逐项一致（已与 m1-cic/m1-types/m1-auth/m1-loop 对齐并实跑）。
- `kplug.boot_update`：保留目录项，required=0/available=0；其依赖仅作 M6c 目录语义说明，M1 plan 出现即拒（available=0 先于依赖检查）。ops_symbol=NULL。
- `lvmps_initial_catalog`：out 指针任一 NULL → `LV_E_INTERNAL`（非 NULL 的输出先清零）；成功返回静态 8 项数组与 count=8。

### 2.2 plan 校验（`lvmps_initial_plan_validate`）

- 无副作用；`out_diag` 可 NULL；`image` 可 NULL（仅校验顺序/完整性/字段）。
- 参数/结构：plan NULL、`struct_size < sizeof(lv_initial_plan)`、`flags != 0`、`reserved != 0`、`entry_count > 0 && entries == NULL`、entry `flags != 0`、image artifact_count>0 但 artifacts NULL、image artifact name NULL → `LV_E_INTERNAL`/`INTERNAL`。
- 逐 entry（按 plan 顺序，不重排）：
  - 未知 id → `LV_E_OUT_OF_SCOPE`/`OUT_OF_SCOPE`；
  - 重复 id → `E_OUT_OF_SCOPE`/`OUT_OF_SCOPE`，detail 点名该材料；
  - available=0（保留/不可用）→ `E_OUT_OF_SCOPE`/`OUT_OF_SCOPE`，detail 点名（如 kplug.boot_update）；
  - artifact 空/NULL、path 空/NULL → `E_OUT_OF_SCOPE`/`OUT_OF_SCOPE`，detail 点名；
  - 任一依赖未在前序出现 → `E_OUT_OF_SCOPE`/`OUT_OF_SCOPE`，detail 点名当前 entry（如把 base_types 放在 base_checkers 前 → 点名 kplug.base_types）；
  - image != NULL 且 artifact 不精确等于任一 image artifact 名 → `E_OUT_OF_SCOPE`/`MISSING_COVERAGE`，detail 点名；image artifact_count=0 同样视为不在 image。
- 完整性：遍历 catalogue，任一 required 项未见 → `E_OUT_OF_SCOPE`/`MISSING_COVERAGE`，detail 点名缺失材料（空 plan 点名 kplug.meta_loader）。
- 说明：删除中间某项会先被后续材料触发“依赖顺序违例”（点名后续材料），删除末项由完整性检查点名（kplug.constraint）；两者均 `E_OUT_OF_SCOPE` 且满足冻结头 reason 允许集；单测/负例均按此断言。
- 不做：不检查 artifact 文件名必须等于 `kplug_<name>.so`（只要求列于 ProgramImage；约定由构建/宿主提供）；不校验 digest（M6b）；不读取文件系统；不重排。

### 2.3 group loader（`lvmps_boot_load_initial_group`）

- 公共前置（`LV_E_INTERNAL`，不改变 boot 状态、输出清零）：boot/plan/out_services/out_count 任一 NULL；`out_records==NULL && out_cap!=0`；`out_records!=NULL && out_cap < plan->entry_count`。`out_records==NULL && out_cap==0` 合法。
- 事务：`lvmps_boot_internal_group` 持 boot 递归锁；仅 STAGING 允许（否则 `E_NOT_READY/NOT_READY`，状态不变）；回调内完成：
  1. `lvmps_initial_plan_validate(plan, image, &diag)`（image 来自 boot 选中映像）；失败 → 回调返回，事务置 FAILED、清理（0 项）、out_count=0；
  2. 按 plan 顺序逐项 `lvmps_boot_load_initial`：spec = `{expected_id=plugin_id, expected_id_hash, expected_version, role=KERNEL, parent=0, cell_max_inflight=1, cell_quota_units=1, flags=0}`；每项 init 由 kernel loader 以宿主 loader config 的完整 env（arena/cells/handles/gate/faults/judge/mechanisms）调用；失败时 loader 已置 FAILED 并清理前序，group 返回 loader 错误（diag 透传），out_count=已装载数；
  3. 7 项全部装载后，按 plan 顺序对 `ops_symbol != NULL` 的材料调用 `lvmps_plugin_loader_resolve(loader, load_id, symbol, &sym)`，再把符号当零参函数调用得到 ops/decider 指针（`const lv_*_ops *(*)(void)` / `const lv_decider *(*)(void)`）；resolve 缺符号 `E_OUT_OF_SCOPE` → group 补 `reason=MISSING_COVERAGE` 与点名 detail；返回值 NULL → `E_NOT_READY/MISSING_COVERAGE`；
  4. 校验 ops：api_version 分别为 META=1/KERNEL_AUTH=1/TYPE_SYSTEM=1/CONSTRAINT=1/INITIAL=1；`struct_size >= sizeof(ops)`；base install 回调非 NULL。版本不符 → `E_TYPE_MISMATCH/VERSION_MISMATCH`；结构/回调缺失 → `E_INTERNAL/INTERNAL`；
  5. `base_checkers->install(bc->ctx, ts, &diag)` → `base_types->install(bt->ctx, ts, &diag)` → `ts->seal(ts->ctx, &diag)`（严格此序）；失败返回其错误并透传 diag（无 status 时按 err 映射 reason）；
  6. 成功后填 `lv_initial_services`：api_version=LVMPS_INITIAL_API_VERSION、struct_size=sizeof、meta_loader/kernel_auth/type_system/constraint/type_decider、loaded_count=7、reserved=0；out_count=7；out_records[0..6] 为装载记录（ACTIVE）。boot 保持 STAGING，由调用方 `lvmps_boot_commit` 完成 CHECKED→COMMITTED→ACTIVE。
- 失败统一语义：事务置 boot FAILED（last_error/reason 来自回调 diag 或 err 映射）、`boot_cleanup_initial_locked` 逆序 unload 所有本 attempt 跟踪项（fini/Cell 销毁；fini 失败项保留可经 `lvmps_boot_abort` 重试）、services 保持清零；随后调用 `on_failed` 在清理后刷新 out_records 为最终记录（UNLOADED/FAILED，绝无 ACTIVE 声称）并写 out_count=已装载数。已 FAILED 的 attempt 再调用 group → `E_NOT_READY` 且状态不变。
- 几何/限制说明：初材为内核材料 Cell（非用户任务），M1 取 `max_inflight=1`、`quota_units=1`（最小非零）；M1 启动路径不对其准入。boot commit 不把 Cell 转 RUNNING（loader 留 READY，M0 语义）。

### 2.4 boot 内部增量（`boot.c` / `boot_internal.h`，lead 授权）

- `boot->lock` 由普通 mutex 改为 `PTHREAD_MUTEX_RECURSIVE`：group 事务全程持锁（阻止并发 commit/abort/load/status 插入半装状态），回调内可重入公共 `lvmps_boot_load_initial`。公共单操作语义与 `boot_stage0` 等 M0 测试不变。
- `lv_err lvmps_boot_internal_group(lv_boot *boot, lvmps_boot_internal_group_fn fn, lvmps_boot_internal_group_fail_fn on_failed, void *ctx, lv_diag *out_diag)`：
  - 参数/阶段前置（`E_INTERNAL`/`E_NOT_READY`）不调用回调、不改状态；
  - `fn(ctx, boot, boot->cfg.loader, &boot->image, &diag)` 成功 → 返回 OK、保持 STAGING；
  - `fn` 失败 → cleanup（逆序）→ stage=FAILED、last_error=err、reason=diag.reason（或 err 映射）→ `on_failed(ctx, loader)`（持锁、清理后；供 group 刷新 out_records）→ 返回 err 并复制 diag；
  - 不改变 M0 公共 API 的既有失败/清理/commit/abort 语义；`lvmps_boot_load_initial` 自身失败仍按 M0 行为置 FAILED 并清理，事务再次 cleanup 为幂等。

### 2.5 `lvmps_plugin_loader_resolve`（L0-02，`plugin_loader.c`）

- 签名按冻结 `kernel/plugin.h`（无 diag 参数）：`(loader, load_id, symbol, out)`。
- 语义：空参/空符号 → `E_INTERNAL`（`*out` 先清 NULL）；loader 锁内查记录：未知 load_id → `E_STALE_HANDLE`；记录状态 != ACTIVE → `E_NOT_READY`；dl_handle 空 → `E_NOT_READY`；锁内 `dlsym`（先 `dlerror()` 清错，失败或 NULL → `E_OUT_OF_SCOPE`）；成功写 `*out` 返回 OK。不调用插件回调、不跨锁；返回指针仅在该插件卸载前有效。
- 已知边界（lead 接受并登记）：缺符号按头注释应带 `reason=MISSING_COVERAGE`，但函数无 diag 参数，只能返回 `LV_E_OUT_OF_SCOPE` 码；group loader 在该错误上补 diag reason=MISSING_COVERAGE。M2 如需带 diag 可增新接口，不改现签名。
- 锁安全：unload 在锁内先把状态置 UNLOADING 后才在锁外 fini/dlclose；resolve 仅在锁内且状态 ACTIVE 时 dlsym，故不会与 dlclose 竞争（`adv_m1_initial_resolve_race` 48 轮验证）。

## 3. 测试与证据

### 3.1 用例清单

| 用例 | 类型 | 检查数 | 覆盖 |
|---|---|---:|---|
| `m1_initial_plan_test` | unit | 253 | catalogue 8 项身份/hash/版本/required/available/依赖/ops；plan 正例（含 image NULL/额外 artifact/自定义名）；参数错误；缺项 7 种；重复/未知/保留/空 artifact/path/不在 image/大小写；顺序违例 7 种；诊断点名 |
| `m1_initial_group_test` | unit | 146 | 参数前置；SELECTED/VERIFYING/ABORTED 拒绝；校验失败（缺项/坏结构/不在 image/乱序/空 path/out_records NULL cap0）→ FAILED、0 装载；加载失败（缺失/损坏/错误身份）→ FAILED、count 0、loader 记录、commit 拒绝、abort；记录未污染 |
| `m1_initial_group_real_test` | unit(real ABI) | 647 | 真实 7 .so happy path（顺序/身份/ACTIVE/READY cells/services/type stats/sealed=11/base_types=11/commit ACTIVE/重复 group 拒绝/abort 拒绝）；故障注入 7 种（见 §3.2） |
| `m1_initial_resolve_test` | unit | 35 | resolve 正例（调用真实导出）、缺符号、空参、未知 id、FAILED/UNLOADED、第二插件、状态保持 |
| `neg_m1_initial_plan_missing` | negative | exit 1 | plan 缺 kplug.constraint → E_OUT_OF_SCOPE/MISSING_COVERAGE；正例对照 |
| `neg_m1_initial_group_not_staging` | negative | exit 1 | SELECTED 下 group → E_NOT_READY，状态/loader/services 不变 |
| `neg_m1_initial_wrong_plugin` | negative | exit 1 | 用 loader_ok.so 充当 meta_loader → E_TYPE_MISMATCH，loader 1 条 FAILED、0 ACTIVE、services 零 |
| `neg_m1_initial_boot_update` | negative | exit 1 | M1 plan 含 boot_update（即使 artifact 在 image）→ E_OUT_OF_SCOPE |
| `adv_m1_initial_plan_order` | adversarial | 126 | 7!=5040 全排列仅规范序通过；其余 E_OUT_OF_SCOPE/OUT_OF_SCOPE 且点名首个违例；校验不改入参；逐项删 image artifact；未知 id/flags |
| `adv_m1_initial_resolve_race` | adversarial | 342 | 48 轮 resolve 与 unload 竞争；只允许 OK(非空) / E_NOT_READY；卸载后必 E_NOT_READY；loader 计数 48 |

### 3.2 真实 group 故障注入结果（`m1_initial_group_real_test`）

| 注入 | 期望错误/原因 | out_count | loader 记录 | 清理断言 |
|---|---|---:|---:|---|
| 损坏 kplug_base_checkers.so | E_NOT_READY/NOT_READY | 4 | 5 | 前 4 项 UNLOADED、Cell DESTROYED、boot FAILED、commit 拒绝、abort OK |
| 损坏 kplug_decider_cic.so | E_NOT_READY/NOT_READY | 3 | 4 | 前 3 项同上 |
| 缺失 kplug_base_types.so | E_NOT_READY/NOT_READY | 5 | 6 | 前 5 项同上 |
| 假 base_types 无 ops 符号 | E_OUT_OF_SCOPE/MISSING_COVERAGE | 7 | 7 | 7 项全部逆序 UNLOADED、Cell DESTROYED、services 零、boot FAILED |
| 假 base_types ops API=99 | E_TYPE_MISMATCH/VERSION_MISMATCH | 7 | 7 | 同上 |
| 假 base_types install 返回 E_TYPE_MISMATCH | E_TYPE_MISMATCH/TYPE_MISMATCH | 7 | 7 | 同上 |
| 假 base_types install no-op（真实 ts.seal 失败） | E_NOT_READY/MISSING_COVERAGE | 7 | 7 | 同上 |

- 假 base_types 是测试运行时由系统 cc 从内嵌 ASCII C 源编译的**故障注入双**（仅导出真实内核插件入口与对应 ops，不链宿主库）；只用于注入 resolve/ops/install/seal 失败，**不用于 happy path 证据**；happy path 使用真实 `$(BUILD)/v111/kplug/kplug_*.so`。
- 故障注入目录均为 `/var/tmp` 私有副本（`m1init-kplug-XXXXXX`），不改构建产物，测试结束清理。

### 3.3 实跑记录（WSL2 Ubuntu，GCC 11.4.0；独立 BUILD `/var/tmp/lv-mps-m1init-test`）

| # | 命令 | 结果 |
|---:|---|---|
| 1 | 直编（cc C17 全 V111 flags）运行各测试（修复后构建复核） | plan 253、group 146、group_real 647、resolve 35、adv order 126、adv race 342 全 PASS；negative ×4 exit=1 且结果行匹配（对 lead BUILD 的库+真实 7 .so 复跑） |
| 2 | `make BUILD=/var/tmp/lv-mps-m1init-test v111-test`（m1-loop 修复前、m1-auth WIP 期间） | unit 27/28、negative 39/39、adversarial 16/16；唯一 FAIL=`unit/m1_auth_service_test`（m1-auth WIP，非本 lane）；本 lane 10 项全 PASS；日志 `/var/tmp/m1init-v111-test3.log` |
| 3 | 最终复跑（m1-auth/m1-loop 修复后） | 本代理独立 BUILD 最终 `make BUILD=/var/tmp/lv-mps-m1init-test v111-test`：**unit 33/33、negative 51/51、adversarial 21/21，total=105 passed=105 failed=0**，exit 0；日志 `/var/tmp/m1init-final-v111-test.log`。lead 较早的 BUILD `/var/tmp/lv-mps-lead-m1-c` 83/83 PASS 亦已全绿 |
| 4 | M1-P01 独立探针（直编 public-ABI 探针 + 修复后库 + 真实 7 .so） | 首跑 25/27（2 失败=多 fixture meta_loader 单例）；修复后 **29/29 PASS**（§5.4） |

### 3.4 P01 失败定位与修复结果

- 首跑 `M1-P01`：25/27 pass；失败 2 项 `fault_corrupt_group_fails_and_cleans_prior`、`fault_missing_artifact_group_fails_and_cleans_prior`，detail 均 `loaded_before=0 stage=7 loader_records=1`。
- 定位：非 group/plan/清理逻辑（真实 group 测试已覆盖 3/4/5 项装载后失败、resolve/ops/install/seal 失败与逆序清理）；根因是 m1-loop 的 meta_loader 宿主单例 `g_meta_active`（`src/v111/kernel/protocol/meta_loader.c`）在 p01 同进程 fx1 保持活跃时拒绝 fx2/fx3 的第一项 init。
- 已报 lead/m1-loop/m1-verifier/m1-auth；m1-loop 已移除单例（每 env->arena 独立 state，fini 只清本 state）。m1-auth 同步完成 kernel_auth/constraint per-instance 重构（消除同时活跃 fixture 的全局状态覆盖）。
- 修复后本代理以 lead BUILD 的库+真实 7 .so 直编并运行 M1-P01（m1-verifier 更新后的探针）：**29/29 PASS**（`fault_corrupt_group_fails_and_cleans_prior` loaded_before=4 stage=7 loader_records=5；`fault_missing_artifact_group_fails_and_cleans_prior` loaded_before=5 stage=7；commit 后拒绝等均 pass；日志 `/var/tmp/m1init-test/p01b.out`）。

## 4. 关键设计决定与理由

1. **group 作为 boot 事务**：只在 boot 锁内、STAGING 执行整组装载/解析/安装/seal；失败由 boot 统一置 FAILED 并逆序清理，避免 group 用公共 API 拼凑时无法把“装载后失败”置 FAILED、无法访问 loader/image、无法阻止并发 commit 抢先提交半装状态。
2. **out_records 反映清理后的最终状态**：p01/O1 以 out_records 观察“已装载者非 ACTIVE”；通过 `on_failed` 在 cleanup 后从 loader 刷新记录（UNLOADED/UNLOAD_FAILED），不谎报 ACTIVE。out_count 仍为失败前已装载数。
3. **服务符号“解析后调用”**：resolve 返回函数地址，按零参函数指针调用取 ops 结构体（m1-types/m1-auth 包装约定）；ops 再做 api_version/struct_size/install 校验，防止把结构地址误当函数或 ABI 不符仍继续。
4. **install 顺序**：base_checkers → base_types → seal（base_checkers 先于 base_types，使基础类型注册时基础检查器已登记；seal 后填 services 并保持 boot STAGING，等待显式 commit）。
5. **entry 诊断点名**：plan 校验用静态 detail 表按材料点名，满足冻结头“detail names the entry”。
6. **保留 boot_update 依赖**：作为 M6c 保留项目录项记录其将更新的当前内核材料依赖；M1 不可用先拒，不影响 M1 plan。
7. **real 测试顺序无关（已恢复 happy-path 优先）**：happy path 先装载并 commit 7 初材并保持活跃；随后失败场景各用私有复制 kplug 目录重新初始化。这验证 meta_loader/kernel_auth/constraint 的 per-instance 重初始化（m1-loop/m1-auth 修复后实测 647 checks PASS）；decider_cic 仍为每 .so 映射单例，故各失败场景使用独立复制映射（M1 限制见 §6）。

## 5. 复跑命令与结果

### 5.1 命令

```sh
# WSL Ubuntu，仓库根；独立 ext4 BUILD（字面路径，勿用变量）
make BUILD=/var/tmp/lv-mps-m1init-test v111-plugins
make BUILD=/var/tmp/lv-mps-m1init-test v111-test
# 定向单测（经运行器/或直编）：
/var/tmp/lv-mps-m1init-test/v111/tests/unit/m1_initial_plan_test
/var/tmp/lv-mps-m1init-test/v111/tests/unit/m1_initial_group_test
/var/tmp/lv-mps-m1init-test/v111/tests/unit/m1_initial_group_real_test
/var/tmp/lv-mps-m1init-test/v111/tests/unit/m1_initial_resolve_test
```

### 5.2 证据文件

- 实现侧日志：`/var/tmp/m1init-v111-test3.log`（m1-auth WIP 期间；本 lane 10 项 PASS，唯一失败为 m1-auth WIP 测试）；`/var/tmp/m1init-final-v111-test.log`（最终 105/105 PASS）。最终证据见 §5.3（本代理独立 BUILD 105/105 + lead BUILD 83/83 + 对 lead BUILD 的 10 项直编复跑 + check-ascii/check-doc）。
- 独立探针：直编 p01 输出 `/var/tmp/m1init-test/p01b.out`（见 §5.4）；m1-verifier 正式 real-abi run 由 V lane 写入 `audit/verification/v111/M1/runs/`。

### 5.3 最终复跑

- 本代理独立 BUILD（字面 `/var/tmp/lv-mps-m1init-test`）最终复跑（修复后，所有 lane 当前工作树）：`make BUILD=/var/tmp/lv-mps-m1init-test v111-test` → **unit 33/33、negative 51/51、adversarial 21/21，total=105 passed=105 failed=0**，exit 0；日志 `/var/tmp/m1init-final-v111-test.log`（含本 lane 10 项：unit 4、negative 4、adversarial 2 全部 PASS）。
- lead 集成实跑（字面 BUILD=`/var/tmp/lv-mps-lead-m1-c`，较早）：`v111-plugins` 成功；`make ... v111-test` **83/83 PASS**（unit 28、negative 39、adversarial 16）。
- 本代理独立 BUILD=`/var/tmp/lv-mps-m1init-test` 在修复前实跑：unit 27/28、negative 39/39、adversarial 16/16（唯一失败=`m1_auth_service_test`，m1-auth WIP，非本 lane；本 lane 10 项全 PASS），日志 `/var/tmp/m1init-v111-test3.log`。
- 修复后本代理在 lead BUILD（`/var/tmp/lv-mps-lead-m1-c/v111` 的库+真实 7 .so）上直编/实跑了本 lane 全部 10 项：`m1_initial_plan_test` 253、`m1_initial_group_test` 146、`m1_initial_resolve_test` 35、`m1_initial_group_real_test` 647（happy-path 优先，顺序无关）、`adv_m1_initial_plan_order` 126、`adv_m1_initial_resolve_race` 342 全部 PASS；negative ×4 均 exit=1 且 `LVMPS-NEG-RESULT` 行与声明一致。
- 仓库检查：`make check-ascii` RC=0（OK ascii: 71 files）；`make check-doc` RC=0（current v1.11 layout consistent）。

### 5.4 P01 复核结果

- 修复后直编 M1-P01（m1-verifier 更新版 29 cases）对 lead BUILD 的库 + 真实 7 个 kplug .so：
  - summary: expected=29 checked=29 passes=29 failures=0 blocked=0 count_formula_ok=true **verdict=pass**；
  - `fault_corrupt_group_fails_and_cleans_prior`：err=E_NOT_READY loaded_before=4 stage=7 loader_records=5；
  - `fault_missing_artifact_group_fails_and_cleans_prior`：err=E_NOT_READY loaded_before=5 stage=7；
  - `commit_active_and_services_usable`：sealed=1 base_types=11 base_checkers=11。
- 日志：`/var/tmp/m1init-test/p01b.out`；正式 real-abi run 由 m1-verifier 落盘 `audit/verification/v111/M1/runs/`。

## 6. 未覆盖、边界与风险

1. **M1 范围**：仅 7 项初材、受限模式、内核默认授权最小、LV_EFFECT_NONE 闭环；A1–A3/旧代保留/回滚/候选自证（M6c）、boot_update 装载、类型快照/恢复（M2）、协议/装配（M3）、用户授权/非受限（M4）、outbox/处置（M6a）、跨进程/隔离（M8）未实现，M1 证据不外推。
2. **boot_update**：目录保留但不可装载；M1 plan 含之即拒（E_OUT_OF_SCOPE）。
3. **多活跃组/服务实例**：m1-loop 的 meta_loader 已支持多实例（每 env->arena state）、m1-auth 的 kernel_auth/constraint 已 per-instance、type_system/base_checkers/base_types 为每实例 state；m1-cic 的 decider_cic 包装仍为**每 .so 映射单实例**（复制成不同路径可并行；同一 .so 路径第二实例 init 返回 E_NOT_READY）。因此同一进程内两个同时活跃且共享同一 decider .so 路径的初材组不受支持（M1 探针/本测试以复制目录规避；登记为 M1 限制，M2 判定池/实例化处理）。
4. **resolve 无 diag**：L0-02 接口无 diag 参数，缺符号的 reason=MISSING_COVERAGE 由 group 补；独立调用方只能得到 E_OUT_OF_SCOPE 码。M2 若需带 diag 新接口，不改现签名。
5. **已提交组无公共卸载入口**：commit 后 abort 被拒（M0 语义）；进程退出/新代由 M6c 处理。测试中 happy path 组保持到进程结束。
6. **初材 Cell 几何**：max_inflight=1/quota=1 为本 lane 选择；M1 不对初材 Cell 做用户准入，未验证其配额语义；Cell 留 READY（loader 语义），不转 RUNNING。
7. **plan 校验边界**：不强制 artifact 文件名规范、不校验 digest/文件存在性（加载时由 loader/dlopen 失败关闭）；image artifact 仅按名称精确匹配。
8. **真实测试运行时编译假插件**：依赖 WSL 的 `cc` 与 `LVMPS_V111_ROOT`/仓库 `include/`；若运行环境无 cc 该用例会失败（诚实失败，非跳过）；假插件仅用于故障注入。
9. **未跑**：独立验证正式 run（V lane）、ASan/TSan/性能、多线程并发 group（同进程两组同时装载）、fini 失败注入（M0 loader 已有夹具覆盖；本 lane 的 group 清理对 fini 失败路径由 boot 事务保留可重试，未在真实 7 初材上注入 fini 失败）。
10. **旧 309 项不计入**；未关闭任何 MPS/G 门；M1 通过不等于生产可用。

## 7. 协作记录

- **lead**：批准 boot 内部增量（`boot.c`+`boot_internal.h`，最小内部、保持 M0 语义、补测试）；批准 `plugin_loader_resolve` 实现（`plugin_loader.c`）；接受 resolve 无 diag 的 L0-02 边界；要求真实 7 初材 happy path + 故障注入 + P01 复核；提醒 BUILD 用字面路径。
- **m1-types**：对齐 plugin_id/hash/version/deps、ops 符号与“解析后调用”；base_checkers/base_types install 与 seal 顺序确认；反馈 type_system seal 需基础类型齐备（用于 no-op install 注入验证）。
- **m1-auth**：对齐 kernel_auth/constraint desc 与 ops 解析方式；提示全局单态与多 fixture 风险；其完成 per-instance 重构。
- **m1-loop**：对齐 meta_loader 目录项/ops/artifact 与 fini 语义；反馈 p01 多 fixture 失败（`g_meta_active`），其移除单例并支持多实例。
- **m1-cic**：复用其 decider_cic 包装（id/hash/version/依赖/ops 符号已核对）；复制目录规避其每映射单例。
- **m1-verifier**：同步 P01 实跑 25/27 与归因、修复后复核；m1-contract/m0-contract：转达 build 告警与 `v111-plugins`/链接约定。
- **m1-contract**：确认 task-21 仅构建/harness，不含 resolve；反馈 group_test snprintf 截断告警并已修复。

## 8. 待办/收口清单

- [x] m1-loop 修复后复核 M1-P01：29/29 PASS（§5.4）。
- [x] m1-auth 修复 `m1_auth_service_test` 后 lead 集成 `v111-test` 83/83 全绿（§5.3）。
- [x] `m1_initial_group_real_test` 已恢复 happy-path-first 且在修复后构建上 647 checks PASS（顺序无关；§5.2/§5.3）。
- [x] 本代理独立 BUILD 最终复跑 `v111-test`：105/105 PASS（§5.3）。
- [ ] lead 最终复跑 `v111-test`/`v111-check`/`v111-harness`/锁/文档；m1-verifier 正式 real-abi run 落盘。
- [ ] m1-cic decider_cic 单例/多实例若在 M1 收口前调整，复核本报告 §6.3 与 P01；本报告不把单实例限制外推。

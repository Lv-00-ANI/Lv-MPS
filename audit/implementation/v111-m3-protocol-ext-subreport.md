# v111 M3.A2 meta_loader 扩展 ops 实现子报告

| 项 | 内容 |
|---|---|
| 任务 | task-38（M3.A 协议系统/元协议/装配/单元-MPS-21 实现）子任务 task-47（M3.A2 meta_loader 扩展 ops） |
| 实现代理 | m3-protocol/m3-ext-impl（父代理 m3-protocol） |
| 日期 | 2026-12-19 |
| 状态 | 实现、单元测试、负例、真实 retire guard 集成测试均已落盘并通过；**未提交**；待父代理/lead 复核与冻结 |
| 写区 | 仅写：`src/v111/kernel/protocol/meta_loader.c`、`meta_loader.h`、`src/v111/plugins/initial/kplug_meta_loader.c`、`tests/v111/unit/m3_protocol_ext_*.c`、`tests/v111/negative/neg_m3_protocol_ext_*.c`、`audit/implementation/v111-m3-protocol-ext-subreport.md` |
| 契约依据 | `include/lvmps/kernel/retire.h`（`lv_meta_loader_ext_ops`、`LV_PLUGIN_HOOK_*`、`LVMPS_DETAIL_RETIRE_*`）、`include/lvmps/kernel/meta.h`、`include/lvmps/plugin/{plugin,auth,disposal,checker}.h`、`audit/implementation/v111-m3-contract-report.md`、task-47 任务说明、`audit/verification/v111/M3/oracle/O7-retire.md` §3 |

## 1 交付摘要

按 `kernel/retire.h` 实现可选扩展 `lv_meta_loader_ext_ops`（`api_version=1`、`struct_size=sizeof`、`ctx == meta_state`），并在 `kplug_meta_loader.so` 导出 `lvmps_meta_loader_ext_ops_v1`：

1. **`get_hook_ops(ctx, load_id, hook_kind, &out_ops, diag)`**：对 ACTIVE 用户插件返回对应 hook ops（`LV_PLUGIN_HOOK_AUTH -> lv_auth_ops*`、`DISPOSAL -> lv_disposal_ops*`、`CHECKER -> lv_checker_ops*`）；在检索时以 pin 保护并复用 `meta_validate_{auth,disposal,checker}_ops` 做与 load 时一致的形状校验；返回指针在插件 loaded/ACTIVE 期间有效。CHECKER 路径与冻结的 `get_checker_ops` 返回同一指针，但不改动 M1 `get_checker_ops` 行为。
2. **`unload_checked(ctx, load_id, guard, diag)`**：校验 guard 形状；构造 `lv_retire_target{kind=LV_RETIRE_TARGET_PLUGIN, load_id=该 load, cell=该插件 Cell}` 并在锁外调用 `guard->query`（可重入/不在 loader 锁内）；`live_holds>0 || live_refs>0` 时返回 `E_DRAINING / LV_REASON_NOT_READY / "retire.refs"` 且插件保持 ACTIVE、不调用 fini；否则调用既有 `meta_unload_user`，完整保留其状态与重试语义（fini 失败 `E_INTERNAL` + `UNLOAD_FAILED` 可重试、不报已卸载；live child 走原 drain 拒绝；UNLOADED 行为与 M1 相同为 stale）。
3. **`resolve_symbol(ctx, load_id, symbol, &out, diag)`**：仅 ACTIVE 插件，`dlsym(dl_handle, symbol)` 在 loader 锁外执行，pin 保护防并发 unload `dlclose` 竞争；不解释符号；缺符号 `E_OUT_OF_SCOPE / MISSING_COVERAGE`；指针在 loaded 期间有效。
4. **host 入口与包装导出**：`meta_loader.h` 新增 `const lv_meta_loader_ext_ops *lvmps_meta_loader_service_ext_ops(void *state)`（与既有 `lvmps_meta_loader_service_ops` 命名/语义对称）；`state==NULL` 或已 fini/无效 state 时返回非 NULL 的静态 fail-closed 表（三操作均 `E_INTERNAL/retire.args`）。`kplug_meta_loader.c` 仅追加 `lvmps_meta_loader_ext_ops_v1()` 导出；保留 `lvmps_kernel_plugin_v1`、`lvmps_meta_loader_ops_v1` 与单包装多状态约束，并保留父代理已追加的 `lvmps_unit_ops_v1`/`lvmps_assembly_ops_v1`（父代理编辑与本次修改已合并落盘，互不覆盖）。
5. **并发**：`meta_slot` 增加 `pins` 计数；`get_hook_ops` 校验期间与 `resolve_symbol` 的 `dlsym` 期间持 pin（锁外执行外部调用/校验），`meta_unload_user` 在 ACTIVE 分支及提交点检查 `pins != 0` 时返回 `E_DRAINING`（与 in-flight target call 同路径，可重试）；pin 仅在 ACTIVE 下同一锁内获取，转为 UNLOADING 后不会出现新 pin，故 `dlclose` 安全。不改动 M1 单线程可观察语义与既有 `inflight`/Cell drain 规则。
6. **多实例**：每个 `meta_state` 独立持有 `ext_ops`、记录表、锁与 pin；`lvmps_meta_loader_service_ext_ops(NULL)` 为静态 fail-closed 表；实例 2 看不到实例 1 的 load_id。

## 2 文件与改动

| 文件 | 改动 |
|---|---|
| `src/v111/kernel/protocol/meta_loader.c` | 新增 `pins` 字段与 unload 侧 pin 检查（`meta_unload_user` / `meta_unload_finish` / `meta_state_busy`）；新增 `meta_get_hook_ops`、`meta_unload_checked`、`meta_resolve_symbol`；`meta_state` 内嵌 `ext_ops` 并在 `service_init` 初始化；新增 `lvmps_meta_loader_service_ext_ops()`。未改 `load_user`/`get_user`/`get_target`/`get_checker_ops`/target callback 逻辑。 |
| `src/v111/kernel/protocol/meta_loader.h` | include `kernel/retire.h`；补充 `ext_ops(state)` 生命周期说明；声明 `lvmps_meta_loader_service_ext_ops`。 |
| `src/v111/plugins/initial/kplug_meta_loader.c` | 追加 `lvmps_meta_loader_ext_ops_v1()`（`lvmps_meta_loader_service_ext_ops(g_meta_state)`）与注释；其余（含父代理 unit/assembly 导出、init/fini 状态约束）保持不变。 |
| `tests/v111/unit/m3_protocol_ext_test.c` | 综合单元测试（267 checks）：服务/多实例、示例插件 hooks、嵌入编译的多 hook 夹具（AUTH/DISPOSAL/CHECKER，运行时 gcc 编到 `/var/tmp` 并清理）与 load 后变异重校验、FAILED/UNLOAD_FAILED/UNLOADED 状态、in-test 真实计数 guard 的 unload_checked 全套（NULL/坏 guard、query 错误传播、hold/release、按 cell/load_id/跨 kind hold、计数覆盖、锁外可重入、live child、fini 失败重试）、resolve_symbol、包装 pre-init/通过 kernel loader 加载后的集成、并发 resolve/get_hook_ops 与 unload 竞争。 |
| `tests/v111/unit/m3_protocol_ext_real_guard_test.c` | 真实跨 lane 集成测试（27 checks）：经 kernel plugin loader 真实加载 `kplug_lifecycle.so`（`lvmps_retire_guard_ops_v1`）与 `kplug_meta_loader.so`（`lvmps_meta_loader_ext_ops_v1`），以真实 guard 验证 PLUGIN/AUTH_PROVIDER/cell-only hold 阻止 `unload_checked`（`E_DRAINING/retire.refs`、插件仍 ACTIVE、无 fini）、release 后卸载成功、两包装可正常卸载。 |
| `tests/v111/negative/neg_m3_protocol_ext_{missing_guard,unknown_load,guard_refs,guard_query_fail,symbol_missing,bad_hook_kind,hook_undeclared}.c` | 7 个负例，均按 tests/v111 负例协议：首行指令、正常启动、约定退出码 1、精确 `LVMPS-NEG-RESULT` 行、零副作用断言。 |
| `audit/implementation/v111-m3-protocol-ext-subreport.md` | 本报告。 |

未改公共头 `include/**`、`Makefile`、`scripts/**`、其他 lane 文件、旧树、`external/**`、D13；未提交/未推送。

## 3 错误映射与细节 token（供 M4/M6a 与 O7 对齐）

`get_hook_ops`：

| 条件 | 返回 | reason | diag.detail |
|---|---|---|---|
| state 无效 / `out_ops==NULL` | `E_INTERNAL` | `INTERNAL` | `retire.args` |
| `hook_kind` 为 BUSINESS/META/TYPE/OUTBOUND/0/未知 | `E_OUT_OF_SCOPE` | `MISSING_COVERAGE` | `retire.unsupported` |
| 未知 load_id 或 UNLOADED 记录 | `E_STALE_HANDLE` | `HANDLE_STALE` | `retire.load` |
| 其他非 ACTIVE（FAILED/UNLOAD_FAILED/LOADING/UNLOADING） | `E_NOT_READY` | `NOT_READY` | `retire.load` |
| hook 未声明 / 已声明但 ops 为 NULL | `E_NOT_READY` | `MISSING_COVERAGE` | `retire.load` |
| 检索时形状校验失败（ops 被插件改坏） | `E_TYPE_MISMATCH` | load 时同一 `meta_validate_*` 结论（`ABI_INCOMPATIBLE`/`TYPE_MISMATCH`） | `meta_validate_*` 既有 detail |

`resolve_symbol`：

| 条件 | 返回 | reason | detail |
|---|---|---|---|
| state 无效 / `symbol==NULL` 或空串 / `out==NULL` | `E_INTERNAL` | `INTERNAL` | `retire.args` |
| 未知 load_id 或 UNLOADED | `E_STALE_HANDLE` | `HANDLE_STALE` | `retire.load` |
| 其他非 ACTIVE | `E_NOT_READY` | `NOT_READY` | `retire.load` |
| 符号缺失（`dlsym` 空 / `dlerror` 非空） | `E_OUT_OF_SCOPE` | `MISSING_COVERAGE` | `retire.unsupported` |

`unload_checked`：

| 条件 | 返回 | reason | detail |
|---|---|---|---|
| state 无效 | `E_INTERNAL` | `INTERNAL` | `retire.args` |
| `guard==NULL` 或 `guard->query==NULL` | `E_NOT_READY` | `NOT_READY` | `retire.guard` |
| `guard->api_version!=1` 或 `struct_size<sizeof` | `E_NOT_READY` | `NOT_READY` | `retire.unsupported` |
| 未知 load_id 或 UNLOADED（在 guard 查询前判定，不查询 guard） | `E_STALE_HANDLE` | `HANDLE_STALE` | `retire.load` |
| `guard->query` 返回错误 | 归一化后的该错误（关闭集内保持原错误，否则 `E_INTERNAL`） | 由 guard 写入的 diag 保留；若 guard 未填 diag 则 `meta_reason_for_err(err)` | guard 写入的 detail 保留；未填则 `retire.guard` |
| `live_holds>0 || live_refs>0` | `E_DRAINING` | `NOT_READY` | `retire.refs`（插件保持 ACTIVE） |
| 其他 | 委托 `meta_unload_user` 的既有结果与状态机（含 in-flight/live child `E_DRAINING`、FAILED 无待清理 `E_NOT_READY`、fini 失败 `E_INTERNAL`+`UNLOAD_FAILED` 可重试、UNLOADED `E_STALE_HANDLE`） | 既有逻辑 | 既有 detail |

优先级说明：
- `get_hook_ops` 先校验参数与 `hook_kind` 范围，再查记录；因此未知 load_id + 不支持的 hook_kind 返回 `E_OUT_OF_SCOPE`（不触碰记录）。
- `unload_checked` 先校验 state 与 guard，再查记录；故 `guard==NULL` 时即便 load_id 未知也返回 `E_NOT_READY/retire.guard`。
- `retire.h` 未为 `resolve_symbol` 缺符号与 `get_hook_ops` 不支持 hook 族规定 detail token；本实现统一采用 `retire.unsupported`（"extension unsupported" 语义），并在报告显式登记，便于 O7 对齐。

## 4 验证证据

环境：WSL Ubuntu，`gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0`；仓库 `C:\Users\xingg\Desktop\lv-MPS`（WSL `/mnt/c/Users/xingg/Desktop/lv-MPS`）；工作树未提交（v111 树为新增未跟踪文件）；日期 2026-12-19。

### 4.1 编译

- `make -j8 BUILD=/var/tmp/lv-mps-m3ext v111-build`：**通过**，生成 `liblvmps_v111.a`（含 `lvmps_meta_loader_service_ext_ops`、`lvmps_unit_service_create`、`lvmps_assembly_create`）。
- `meta_loader.c` 以完整 `V111_CFLAGS`（`-Wall -Wextra -Werror -Wswitch-enum -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wformat=2 ...`）单独编译通过。
- 当前 `kplug_meta_loader.c`（含父代理 unit/assembly 导出）以 `V111_PLUGIN_CFLAGS` 严格编译通过；导出符号 `lvmps_meta_loader_ext_ops_v1`、`lvmps_meta_loader_ops_v1`、`lvmps_unit_ops_v1`、`lvmps_assembly_ops_v1`。
- `scripts/check-ascii.sh`：`OK ascii: 123 files ...`；本次改动文件无 CRLF。

### 4.2 实际运行结果

构建锁当时被其他 lane（`m3-slots` 的 `v111-test`，另有多个等待者）长时间持有，官方 `make ... v111-plugins`/`v111-unit` 命令在 15s/120s 等待后未取得锁；因此以**官方编译产物 + 官方测试运行器**执行等价验证：测试二进制链接 `/var/tmp/lv-mps-m3ext/v111/liblvmps_v111.a`（以 `-u` 强制引入 meta_loader/lifecycle/unit/assembly 服务入口）、`-rdynamic`，并使用由当前源码严格编译的 `kplug_meta_loader.so`、`kplug_lifecycle.so` 与官方其余 kplug/示例 `.so`，以 `scripts/run-v111-tests.py` 运行。

| 套件/测试 | 命令/方式 | 结果 |
|---|---|---|
| unit `m3_protocol_ext_test` | `python3 scripts/run-v111-tests.py --suite unit --build /var/tmp/m3ext-run4 --timeout 60` | **PASS** `exit=0`；`checks=267 failed=0` |
| unit `m3_protocol_ext_real_guard_test` | 同上 | **PASS** `exit=0`；`checks=27 failed=0`（真实 `kplug_lifecycle.so` guard + 当前 `kplug_meta_loader.so`） |
| negative `neg_m3_protocol_ext_*` 7 项 | `python3 scripts/run-v111-tests.py --suite negative --build /var/tmp/m3ext-run4 --timeout 60` | **7/7 PASS**：`missing_guard`/`hook_undeclared` -> `E_NOT_READY`；`unknown_load` -> `E_STALE_HANDLE`；`guard_refs` -> `E_DRAINING`；`guard_query_fail`/`symbol_missing`/`bad_hook_kind` -> `E_OUT_OF_SCOPE`（均 `exit=1 side_effect=0`） |
| ASan | 最小对象 + 单元测试以 `-fsanitize=address -fno-omit-frame-pointer` 重建运行（`ASAN_OPTIONS=detect_leaks=0:abort_on_error=1`） | `checks=267 failed=0`，`ASAN_RC=0`（无内存错误） |
| M1 回归 | `m1_loop_meta_loader_test`（M1 原始单测）链接修改后的 `meta_loader.c` 运行；`neg_m1_loop_unload_inflight` | `checks=141 failed=0`；负例输出 `LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0`（M1 语义未破坏） |
| 真实 guard 集成（独立脚本探针） | `/var/tmp/m3ext-lc/realguard_probe`（同一真实 guard 流程的最初探针） | `fails=0`，`PROBE_RC=0` |

官方入口尝试记录：`make -j8 BUILD=/var/tmp/lv-mps-m3ext v111-plugins`（`LOCK_SECS=15`）与后台 `make BUILD=/var/tmp/lv-mps-m3ext v111-unit V111_TEST_TIMEOUT=60`（`LOCK_SECS=120`）均因构建锁被其他 lane（`m3-slots` 的 `v111-test`，pid 6719）持续持有而超时退出（日志 `/var/tmp/m3ext-official-unit.log` 显示 `[lock] timeout after 120s`、`OFFICIAL_UNIT_RC=2`）；**官方 `make v111-unit` 在本代理会话内未完成**，上述表格结果是使用官方存档/包装/运行器的等价证据，冻结前请 lead 在锁空闲时补跑官方目标。**未运行**全量 `v111-test`（含 adversarial/M7/CIC 全套）与 TSan；不以此报告宣称 M3 整项或任何 MPS/G 门通过。

## 5 未覆盖、限制与风险（显式）

1. **checker 绑定与 `unload_checked` 的分工**：`retire.h` 规定 checker 插件在 `retire_checker` 成功后才可卸载，而"仍被未退休 type 注册绑定"由 `retire_checker` 以 `E_DRAINING/retire.type_binding` 拒绝；`lv_meta_loader_ext_ops` 无 type_system 依赖，`unload_checked` 只执行 guard 查询 + 正常卸载，不直接读取 type 注册表。`O7-retire.md` §3 第 2 条写"checker 插件：未 retire_checker 成功前 unload_checked 被 type_binding 拒绝（或退款）"——若 O7 探针期望**直接对仍被绑定的 checker 插件调用 `unload_checked`** 也返回 `E_DRAINING/retire.type_binding`，则当前契约缺一个跨服务入口/类型绑定 hold；按头注释与本任务说明，应由编排方先 `retire_checker`（其拒绝 `type_binding`），或由 type_system 在绑定时对插件 load_id/cell 持 PLUGIN hold（当前 type_system 未创建该 hold）。**请父代理/lead 裁定并转告 m3-verifier**；本实现未擅自扩大契约。
2. **check-then-act 窗口**：`unload_checked` 先 `guard->query`（锁外）再调用 `meta_unload_user`；若另一并发线程在查询返回 0 后、卸载提交前新增 hold，该 hold 可能在本轮未被观察到（随后 hold 残留在已卸载插件上）。跨服务原子事务超出 meta loader 能力；编排方应在 drain/解绑后不再发放新引用再调用 `unload_checked`（M4/M6a/lifecycle 责任）。守护者 API 无"查询并锁定"原语，属于契约边界，已在此登记。
3. **`guard->query` 输出形状**：仅校验其返回错误并读取 `live_holds/live_refs`；未强制 `query.struct_size==sizeof`（允许 0 或已初始化值，兼容真实 guard）。`guard` 结构本身校验 `api_version==1`、`struct_size>=sizeof`、`query!=NULL`；`hold`/`release`/`stats` 不由本扩展调用。
4. **并发 unload 期间 `resolve_symbol` 返回的指针**：pin 仅保护查询/`dlsym` 过程；函数返回后调用方不得在已知并发 unload 时继续解引用（"valid while loaded"）。并发测试中工作线程只验证返回值/错误集，不跨线程解引用；真实调用方需以 guard hold/生命周期顺序保护。
5. **M1 `get_checker_ops` 未改**：其检索后形状校验仍在锁外无 pin（M1 冻结实现）；本次新增的 `get_hook_ops`/`resolve_symbol` 有 pin，`unload_user` 在 pin 存在时新增返回 `E_DRAINING`（仅在并发检索窗口可观察，单线程语义不变）。M1 原负例与单测回归通过。
6. **`unload_checked` 对非 ACTIVE（非 UNLOADED）记录**：不做提前拒绝，而是先 guard 查询再委托 `meta_unload_user`；因此 `FAILED` 记录也会触发一次 guard 查询（目标 load_id 非零、cell 可能为零），随后按既有路径返回 `E_NOT_READY`；`unload_checked` 查询到 hold 时优先 `E_DRAINING`。已由单测覆盖 `FAILED` 委托路径。
7. **真实 guard 测试依赖 `kplug_lifecycle.so`**：`m3_protocol_ext_real_guard_test.c` 需要 `v111-plugins` 产物 `kplug_lifecycle.so`；若 lifecycle lane 未提供该导出，该测试失败是预期的集成信号；`m3_protocol_ext_test.c` 使用自建真实计数 guard，不依赖 lifecycle 产物。
8. **未运行**：TSan（并发用例为单 worker + 主线程 × 2 场景交错；ASan 通过）、压力/多进程/崩溃恢复（不属于 M3 ext 范围）、M4/M6a 端到端使用（分别由 m4-auth/m6a 验证）。
9. **观察（非本写区，供 lead/verifier 参考）**：`tests/v111/independent/m3/probes/m3_services.c` 的 `resolve_sym()` 目前把 `lvmps_plugin_loader_resolve` 返回的 `dlsym` 结果直接写入 ops 指针（如 `svc->proto`、`svc->guard`、`svc->meta_ext`）；而 `kplug_*` 的 `lvmps_*_ops_v1` 均为**零参函数**（`const lv_*_ops *(*)(void)`），需先调用再取 ops。real-abi 运行前建议 verifier 复核该 helper，否则会解引用函数地址。本实现导出形式与既有 `lvmps_meta_loader_ops_v1`/`lvmps_type_system_ops_v1` 等一致（零参函数返回 ops）。
10. **`v111-m3-protocol-ext-subreport.md` 之外未写**：未新增 fixture 到 `tests/v111/fixtures/`（写区限制），多 hook 夹具在单元测试内嵌源码并在 `/var/tmp` 运行时编译、退出前清理。

## 6 结论与交接

- task-47 的 ext ops 三个操作、host 入口、wrapper 导出、并发 pin、自建 guard 单测、7 个精确负例、真实 `kplug.lifecycle` guard 集成均已实现并验证；M1 meta loader 原测试仍通过。
- 无未解决的编译/测试阻塞；**唯一待裁定契约问题**见 §5.1（checker 绑定与 `unload_checked` 的拒绝归属）与 §5.9（verifier helper 观察）。
- 未提交；等待父代理 m3-protocol 复核、lead 复核/冻结与后续独立验收。文件落盘后已同步通知父代理。

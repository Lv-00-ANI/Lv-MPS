# M7.1 Python 桥实现报告（task-35，C17 / CPython 3.10）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 任务 | task-35（M7.1 Python 桥实现；写区：`src/v111/kernel/bridge/**`、`src/v111/internal/bridge/**`、`examples/v111/python/**`、`tests/v111/unit/m7_bridge_*`、`tests/v111/negative/neg_m7_bridge_*`、`tests/v111/adversarial/adv_m7_bridge_*`、`tests/v111/independent/m7/**`、本报告） |
| 结论 | M7 **桥切片**已实现并通过独立构建/测试（真实 CPython 3.10.12、真实 C/Python 插件；task-52 修复后 18/18 M7 套件 + 3 独立探针 + 9 静态核验）；**不关闭 MPS-13/17/29 整项、不宣称生产可用**；未提交；仓库全量 `v111-test` 由 lead/m0-contract 复跑 |
| 修复记录 | 2026-12-19 m7-verifier 独立诊断发现 D-M7-01/02（真实缺陷）与 D-M7-03/04/05（统计/文档）；task-52 已全部修复并补测试，见 §8 |
| 设计依据 | D13 v1.11 §11（跨语言、信任、运行形态）、§14；P-013 D3/D6/D7；架构报告 §3.4/§12/§18 M7；T5 MPS-13/17/29；冻结 `include/lvmps/{bridge.h,abi.h,common.h,plugin/*.h}`（未改动公共头） |
| 环境 | WSL2 Ubuntu 22.04，GCC 11.4.0，CPython 3.10.12（`python3-config --includes / --embed --ldflags`），Linux x86_64 |

## 1 交付文件

实现（`src/v111/kernel/bridge/**`，6 个 .c，合计约 7.5k 行；全部 ASCII、无桩）：

| 文件 | 行数 | 职责 |
|---|---:|---|
| `bridge_value.c` | 628 | 桥值规范编解码 v1（NONE/BYTES/INT/BOOL/HANDLE/LIST/MAP/STRING）；48B 完整句柄身份线格式；严格 UTF-8、规范 MAP 序、深度/数量/句柄上限；C 侧 encode/decode 辅助 |
| `bridge_core.c` | 1019 | 会话状态机、诊断环、完整句柄身份账、调用形状校验、C 恒等桥（FAST：无 CPython/无堆分配）、会话统计/open/close |
| `bridge_python.c` | 1741 | 唯一 CPython 生命周期（唯一 `Py_InitializeEx`/`Py_FinalizeEx` 调用点）、GIL、借入/拥有解释器、多会话共享、raw invoke、值↔PyObject、`lv_mps.Handle` 值对象、trace 预算/超时、异常映射 |
| `bridge_python_plugin.c` | 2281 | Python 用户插件实例：load/call/unload、显式 outcome、状态导出/导入、prepare/drain/commit/abort/retire、endpoint；in-flight pin、fini 失败可重试 |
| `bridge_python_roles.c` | 1558 | 慢路径 checker/auth/disposal 公开 ops 适配；强制 `LV_*_SLOW`；失败关闭归一化（绝不 LEGAL/ALLOW） |
| `bridge_handover.c` | 322 | 桥级替换辅助：prepare→drain→export→import→fence→commit→retire；撤回失败不谎报 |

内部/服务头（`src/v111/internal/bridge/`，非公共头）：`bridge_internal.h`（245）、`bridge_python_internal.h`（58）、`bridge_plugin_internal.h`（94）、`bridge_service.h`（341，M7 服务面，供 kplug 包装/测试/独立探针）。`src/v111/kernel/bridge/README.md` 更新为完整契约说明。

示例（`examples/v111/python/`，真实可运行）：`py_calls.py`、`py_business.py`、`py_echo_plugin.py`、`py_checker.py`、`py_checker_fast.py`、`py_auth.py`、`py_disposal.py`、`c_business.c`（C 直接 user ABI 业务插件，与 Python 版同协议/同 8 字节状态）、`README.md`。

测试：

- 单元（`tests/v111/unit/`，task-52 后）：`m7_bridge_c_identity_test.c`（56 checks）、`m7_bridge_python_test.c`（88）、`m7_bridge_plugin_test.c`（69）、`m7_bridge_roles_test.c`（74）、`m7_bridge_interp_test.c`（41）、`m7_bridge_crosslang_test.c`（48），合计 376 checks。
- 负例（`tests/v111/negative/`，9 项）：entry_missing、writeback_short、handle_unheld、handle_construct（D-M7-01）、budget_exhausted、plugin_raise、checker_fast_claim、checker_bad_dep（D-M7-02）、auth_allow_nonok；均按 `LVMPS-NEG` 协议精确退出码/具名原因/零副作用。
- 对抗（`tests/v111/adversarial/`，3 项）：`adv_m7_bridge_handle_tamper.c`、`adv_m7_bridge_budget_evasion.c`、`adv_m7_bridge_concurrency.c`（6 线程回显 + hold 句柄 + 竞态 detach/插件 unload）。
- 独立（`tests/v111/independent/m7/`，task-52 后）：`probes/m7v_p01_public_bridge.c`（25 checks，**仅公共头**）、`m7v_p02_plugin_roles.c`（32）、`m7v_p03_strict_hot_crash.c`（6，strict-hot + fork 崩溃边界）、`scripts/run_all.py`（静态检查 9 项）、`scripts/build_standalone.sh`、`scripts/run_standalone.sh`、`README.md`。
- 示例新增（task-52）：`py_checker_deps.py`（2 项依赖）、`py_checker_bad_dep.py`（非法依赖负例）；`py_calls.py` 增 `handle_ctor_args` 并修正 `fabricate_like` 默认参数使 `lv_mps.Handle()` 真实被调用。

未改动：`include/lvmps/**`、`Makefile`、`scripts/**`、旧树 `src/{runtime,kernel,bridge,...}`、`external/`、D13/提案、`tests/v111/harness`。未提交。

## 2 设计要点与不变量

1. **唯一解释器生命周期**：仅 `bridge_python.c` 一处 `Py_InitializeEx(0)`、一处 `Py_FinalizeEx()`（经 `bridge_py_finalize_owned()` 单一站点；静态探针核验调用点=1/1 且仅该文件）。首个会话若宿主已初始化则**借入**（不 finalize）；否则初始化并拥有。后续会话共享同一解释器。最后一个拥有会话仅其初始化线程可 finalize，非属主线程返回 `E_OWNER_MISMATCH` 且会话保持 ACTIVE/可继续使用；借入解释器绝不 finalize。
2. **GIL**：全部 PyObject 操作位于 `PyGILState_Ensure/Release`；进入 Python 前不持桥/会话锁，调用前/后调用方不持 GIL；trace 结束恢复原有 trace（若宿主有 trace，调用期间被临时替换并在返回时恢复）。
3. **值/字符串/字节/容器与完整句柄身份**：值编解码 v1（kind 0..6 与 `lv_value_kind` 一致，kind 7=STRING）；HANDLE 为 48 字节完整身份（`issuance_domain, boot_generation, pool_epoch, resource_id, generation, type, mode, flags` 固定 LE 顺序，不依赖结构体布局/填充）；Python 只看到只读 `lv_mps.Handle` 值对象（不可从 Python 构造、按全字段比较/哈希、无指针）。Python `str` 与 `bytes` 可区分；int 限有符号 64 位（超界显式失败）；MAP 键限字符串并按 UTF-8 字节规范排序。
4. **句柄身份账**：按 (语言, 48B 完整身份) 计数；入站每次出现先预留；出站出现必须匹配本次调用已持有的一次出现（重复输出需重复入站；暂存/重放旧 Handle 被拒）；无论成功/失败/写回不足，调用结束前全部归还；饱和/表满显式 `E_POOL_FULL`。并发下账目在短临界区更新，无外部回调在锁内。
5. **写回**：调用方提供缓冲；容量不足返回 `LV_E_ARENA_FULL`、`out.len=required`、写入零字节；用户插件调用适配按公开 ABI 置 `outcome=NOT_PERFORMED`，同时在 `flags`/`diag.flags` 标 `LV_DIAG_FLAG_EFFECT_UNKNOWN`（Python 已执行，不推定零效果）。C 恒等桥无执行体，写回不足不带 `EFFECT_UNKNOWN`。
6. **失败关闭/无未记录效果/不静默丢弃**：
   - Python 异常（含 KeyboardInterrupt/SystemExit）→ `E_UNJUDGED/UNDECIDABLE + EFFECT_UNKNOWN`，detail 记录异常类型与消息；
   - 预算/超时 → `E_UNJUDGED/BUDGET_EXHAUSTED + budget_kind(STEPS/DEPTH/TIME_NS) + EFFECT_UNKNOWN`；Python 捕获 BudgetExceeded 并正常返回仍失败（exceeded 标志在调用后检查）；
   - 缺失模块/入口 → `E_NOT_READY/NOT_READY`（未执行，无 `EFFECT_UNKNOWN`）；非可调用入口/畸形结果 → `E_TYPE_MISMATCH`；
   - detach 在途 → `E_DRAINING`；活动插件/未归还句柄 → `E_NOT_READY`；不 finalize、不丢状态；
   - 插件 init 失败仍调 fini；fini 失败保留 `UNLOAD_FAILED` 可重试且调用被拒；卸载后旧句柄 stale；
   - 状态导出/导入只接受规范桥值且禁止活动 HANDLE；无指针跨语言。
7. **慢路径角色**：Python checker/auth/disposal 的 ops 一律 `LV_*_SLOW`；`path_class="fast"` 元数据在装载时以 `E_TYPE_MISMATCH` 拒绝；strict-hot gate 在调用任何 hook 前以 `SLOW_PATH_DISALLOWED` 拒绝（独立探针确认 Python trace=0、hook 次数=0）；checker 仅类型层三态；auth 失败/矛盾组合绝不 ALLOW；disposal 无 allow/exempt/delete 语义，失败→FAILED 供调用方退回内核默认；证据以 digest（data=NULL,len=0）传递，避免借用 Python 内存悬垂。
8. **C 恒等桥**：FAST、无 CPython、无堆分配、无系统调用（静态探针核验 `bridge_c_session_invoke` 函数体无 allocator/Py_ 调用）；完整值/句柄校验与身份账后逐字节回显；用于 C 侧身份对齐与桥核心验证。
9. **桥级交接**：`lvmps_bridge_handover_run` 仅编排桥侧状态搬运与引用冻结；提交前失败 abort 候选/旧端点，仅当所需 abort 均成功才 `rollback_ok=1`；提交后 retire 失败保持 `committed=1, retire_pending=1`，不回滚不重放。槽位/生命周期/服务代/授权核验属 M3/M4。

错误映射（桥级，闭集 + `lv_reason`）：`E_INTERNAL`（参数/形状非法、配置错）、`E_TYPE_MISMATCH`（编解码/ABI/角色/畸形结果）、`E_STALE_HANDLE`（结构非法句柄、未持有/失效输出句柄、已卸载插件）、`E_OUT_OF_SCOPE`（目标模式不匹配）、`E_UNJUDGED`（Python 异常/预算/失败关闭判定）、`E_NOT_READY`（会话未激活/入口缺失/忙碌）、`E_DRAINING`（在途或排空）、`E_ARENA_FULL`（写回/容量/值上限）、`E_POOL_FULL`（句柄账饱和/满）、`E_OWNER_MISMATCH`（非属主 finalize）。不发射桥未声明的 22/50。

## 3 构建接入（m0-contract/task-37）

M7 未改 `Makefile`/`scripts`；接入由 m0-contract 完成（已确认）：`PY_CONFIG ?= python3-config`，`PY_INC`/`PY_LIB`（`--embed --ldflags`）；`V111_SRC_INC/V111_TEST_INC` 加 `PY_INC`；所有链接 whole-archive `liblvmps_v111.a` 的目标追加 `PY_LIB`；`examples/v111/python/c_business.c` 由 `v111-examples` 编为 `$(BUILD)/v111/examples/c_business.so`；测试宏增 `LVMPS_M7_EXAMPLE_DIR`。

- m0-contract 在 2026-12-19 01:05 轮曾报 3 项 M7 失败：2 项是 01:04–01:05 新落盘测试未被该轮 make 解析（binary missing）；1 项 `m7_bridge_plugin_test` SIGSEGV，根因是 `bridge_py_call_with_budget` 在 `args==NULL`（fini 无参路径）时直接调用 `PyObject_Call(callable, NULL, NULL)`。已修复：helper 内部将 NULL 转为空 tuple 并正确 DECREF；该轮 M7 独立脚本与仓库侧均需重跑（本报告独立脚本已通过；仓库全量 `v111-test` 待 lead/m0 复跑确认）。
- 独立构建脚本 `tests/v111/independent/m7/scripts/build_standalone.sh` 仅编译 M7 依赖切片（bridge + abi + fp + cell/gate），不依赖/不改 Makefile，避免受其它 lane 正在编辑的 `src/v111/kernel/protocol/protocol_system.c` 等未完成文件影响；**不作为仓库构建替代**。

## 4 验证命令与结果（2026-12-19，WSL Ubuntu，/var/tmp/lv-mps-m7）

```sh
# 1) 独立构建 + M7 unit/negative/adversarial + 独立探针 + 静态核验（不改 Makefile）
bash tests/v111/independent/m7/scripts/run_standalone.sh /var/tmp/lv-mps-m7
# 结果（末次运行）：
# v111 runner (M7 suites): unit 6/6, negative 9/9, adversarial 3/3, total 18/18 PASS
# independent: P01 PASS (25 checks), P02 PASS (32 checks), P03 PASS (6 checks)
# static: 9/9 PASS
# result: /var/tmp/lv-mps-m7/v111/independent/result.json (failures=0; legacy_309_counted=false)
```

单元测试逐项（task-52 后直接运行二进制，0 failed）：c_identity 56、python 88、plugin 69、roles 74、interp 41、crosslang 48；合计 376 checks。独立探针 checks：25+32+6=63。静态核验（9 项）：`Py_Initialize*` 调用点=1、`Py_FinalizeEx`=1 且均在 `bridge_python.c`；`bridge_core.c` 无 CPython API；`bridge_c_session_invoke` 无 allocator/CPython；公共头无 Python 符号；角色适配强制 SLOW；Handle 显式拒绝 `tp_new`；checker 依赖计数独立保存并写回 ops；C 恒等桥 entry 名有文档。`bash scripts/check-ascii.sh` → `OK ascii: 117 files`（含全部 M7 源）。`git diff --check` 无空白错误（本报告落盘后复核）。

关键行为证据（非仅编译）：
- 单解释器：拥有/借入/多会话/属主 finalize（`m7_bridge_interp_test` 41 checks；静态 1/1）。
- GIL：调用前/后 `PyGILState_Check()==0`；Python 内 `lv_mps.gil_held()==True`；`time.sleep` 期间其他线程可进入（`m7_bridge_python_test`、P01）。
- 句柄：完整 48B 身份逐字节往返（独立构造线格式）；重复/暂存/伪造输出拒绝；目标模式不匹配 `E_OUT_OF_SCOPE/MODE_VIOLATION`；失败后账目归零（unit、adv、P01）。
- 写回：不足时 required/零写入/EFFECT_UNKNOWN；短写回不产生部分输出（unit、neg、P01）。
- 预算：吞 BudgetExceeded 仍失败；busy loop 在 40ms 预算内终止；C 阻塞（sleep）返回后检测；checker 步数/深度/时间预算均失败关闭（unit、adv、neg、P02）。
- 角色：strict-hot gate 拒绝慢 hook 且 Python trace=0（unit roles、P03）；auth 非 OK ALLOW 归一化不 ALLOW；checker 非 OK 不 LEGAL；disposal 失败→FAILED。
- C↔Python：真实 `c_business.so`（dlopen、公开 user ABI）与真实 Python 插件输出/状态一致；C→Python、Python→C commit；候选 import/commit 失败 abort 且旧服务可用；旧 abort 失败不谎报 rollback；retire 失败保持 committed/retire_pending（`m7_bridge_crosslang_test`）。
- 崩溃边界：fork 子进程回调内 `os._exit(7)`，父进程桥独立可用（P03-B）；同进程原生崩溃不声称可恢复。

## 5 MPS 覆盖（仅切片级，不关闭整项）

| MPS | 本切片证据 | 判定 |
|---|---|---|
| MPS-13 真实跨语言实例可替换 | 真实 CPython 模块/对象、值/句柄/写回/GIL/异常/生命周期；真实 C 插件与 Python 插件双向状态交接、commit/abort/异常/retire 失败；C-only/Python-only 输出一致 | **部分**：桥级交接辅助，不含 M3 槽位/服务代/生命周期与完整业务网关；不判整项通过 |
| MPS-17 高频机制路径上界 | C 恒等桥 FAST、无分配/无 CPython（静态核验）；Python 明确慢路径；strict-hot 拒绝慢 hook 且不调用 Python；无元域请求 | **部分**：无部署负载/预算/分位统计（U9）；不判整项通过；不宣称性能达标 |
| MPS-29 类型/能力完整与安全 | 完整句柄身份、模式不匹配拒绝、语言/角色不授予权限、Python 角色受慢路径/失败关闭约束、无内部指针暴露 | **部分**：不可信 Python 独立进程/最小 OS 权限/资源入口未实现（M8）；不声明能力类别完整；不判整项通过 |

其他 MPS（01/12/14/15/16/18/19/31/32/49/54 等）不在本切片范围。旧 309 项未计入。

## 6 已知限制与未覆盖

1. **不可信 Python 隔离（M8）**：同进程 CPython 崩溃/信号（SIGSEGV/SIGKILL/原生扩展崩溃）无法转为桥错误；不可信 Python 需独立进程 + 最小 OS 权限 + 实际资源入口（seccomp/cgroup/namespace）——未实现，未宣称。P03-B 只证明进程边界隔离与父进程独立。
2. **超时非抢占**：trace 预算不能中断阻塞在 C 扩展/系统调用中的线程；`time.sleep` 在返回时检测超时（测试覆盖），C 级无限循环需隔离进程。事件循环/异步取消未实现。
3. **句柄语义校验**：桥不持句柄表，只做完整身份结构校验；存在性/代际/所有者/失效由资源入口与调用门核验（gate/handle table 为权威）。测试覆盖结构篡改与目标模式不匹配，不替代句柄表语义测试。
4. **CPython 3.10 重建**：finalize 后重建对任意第三方扩展模块不保证；本桥仅自带 `lv_mps` helper 模块，简单函数重建已测；生产嵌入第三方扩展需再验。
5. **属主线程**：拥有解释器只能由初始化线程 finalize；非属主 `fini` 返回 `E_OWNER_MISMATCH` 且会话保持 ACTIVE，调用方须切回属主线程重试（文档与测试明确）。
6. **借入解释器命名**：若宿主已有 `lv_mps` 模块，桥 init 失败关闭（不覆盖宿主）；借入期间桥在 `sys.modules` 注册 helper，最后会话释放时移除。
7. **证据表示**：Python 返回的 evidence bytes 仅以 FNV-1a digest 进入 `lv_evidence`（data=NULL,len=0）；不向 C 暴露可能悬垂的 Python 缓冲。需要完整证据字节的上层需另行版本化值传输（未在 M7 实现）。
8. **outcome 语义**：写回不足时用户插件 ABI 强制 `outcome=NOT_PERFORMED`（公开头规定），但 Python 目标可能已执行；桥同时置 `EFFECT_UNKNOWN` 诊断标志。上层需以该标志保留未决责任；M6a 效果/对账计入时须结合。
9. **未接线宿主**：`kplug.bridge`/`kplug.bridge_python` 包装 `.so`、meta_loader 的 Python 装载路径、type_system 慢 checker 注册路径（M2 类型系统当前拒绝 SLOW checker）、用户 auth 绑定 host、处置 host（M6a）均未在本任务写区；M7 只提供适配 ops 与服务面。因此 Python 检查器/授权/处置尚未经真实 gate 非严格模式端到端准入；已测：直接 ops 调用 + strict-hot gate 拒绝 + 真实 gate 对慢 hook 的拒绝路径。
10. **未测/未覆盖**：真实多进程/跨进程句柄、隔离部署、性能分位/N/10N、负载预算（U9）、target 部署隔离证据（U6）、Lean/CUDA、完整 MPS-13 业务网关与 M3 生命周期、第三方 CPython 扩展、C 扩展内超时抢占、信号处理策略（桥以 `Py_InitializeEx(0)` 不安装信号处理器）。
11. **仓库全量构建状态**：m0-contract 01:05 轮后 M7 修复（NULL args、参数/资源路径等）已由独立脚本验证。本任务末次尝试 `make BUILD=/var/tmp/lv-mps-m7-repo v111-test`（约 01:40）时，构建在其它 lane 正在编辑的 `src/v111/kernel/auth/auth_model.c` 失败（`internal/auth/auth_model_internal.h` 注释内 "/*"、未用函数；非 M7 文件），故全量 `v111-test` 未在本轮完成；需 lead/m0 在树稳定后复跑签收。本报告不把未复跑的全量结果计为通过。
12. **task-52 修复后的验证侧复核**：m7-verifier 诊断 run-02 中 P05/P06 的余项为其探针自身缺陷（见 `audit/verification/v111/M7/report.md` §5.2），非实现缺陷；P04 2 项=D-M7-01、P07 1 项=D-M7-02 已修复。本任务用 verifier 自带探针/夹具在 `/tmp` 独立编译对照修复后库，P03 30/30、P04 66/66、P05 23/23、P06 42/42、P07 57/57 全过（非正式 signoff run；正式 run-id 由 m7-verifier 在 lead 冻结后生成，本报告不替代）。
13. **示例旋钮**：`examples/v111/python/*` 的 knob 文件是演示/测试注入，不是权限或信任来源；`os.environ` 为 CPython 启动快照，故采用 C 预置 knob 文件路径 + 每次调用读取，不改变生产行为。

## 7 结论与下一步

- M7 桥切片（唯一 CPython 生命周期、GIL、值/字符串/字节/容器/完整句柄身份、写回/引用/异常/清理、C 恒等桥、用户插件/检查器/授权/处置慢路径适配、桥级 C↔Python 交接、失败关闭）已实现并用真实 CPython+C/Python 插件验证；独立构建与测试全过。
- 待办（非本任务写区）：lead/m0 复跑仓库 `v111-check/v111-test/v111-harness` 并签收；M3/M4/M6a 接入 kplug 包装与各 host；M8 独立进程/隔离/性能；M9 逐项 MPS 证据矩阵。本报告不宣称 MPS-13/17/29 整项通过或生产可用。


## 8 M7.3 修复记录（task-52；m7-verifier 诊断 D-M7-01..05）

m7-verifier 独立验证（`audit/verification/v111/M7/report.md`，real-abi-02 诊断 run）发现 2 项真实缺陷与 3 项低危观察；lead 重开 task-52。全部修复如下，未改公共头/Makefile/scripts/旧树/external/D13，未提交。

| 编号 | 根因 | 修复 | 回归测试 |
|---|---|---|---|
| D-M7-01（真实缺陷） | `lv_mps.Handle` 由 `PyType_FromSpec` 创建时未设 `Py_tp_new`，继承 `object.__new__`，Python 可构造全零身份 Handle（违反“不可构造”） | `bridge_python.c` 增加 `bridge_py_handle_new` 并以 `Py_tp_new` 注册，固定抛 `TypeError("cannot create 'lv_mps.Handle' instances")`；内部仍用 `PyObject_New` 构造 | `m7_bridge_python_test`（`fabricate_like` 修正为真实调用 `Handle()` + `handle_ctor_args`，断言 TypeError/cannot create/零输出/账目干净）；负例 `neg_m7_bridge_handle_construct`；独立 P01；verifier P04 66/66 |
| D-M7-02（真实功能缺陷） | `lvmps_bridge_python_plugin_checker_ops` 先 `memset(&p->checker_ops)` 再用被清零的 `dependency_count` 选择依赖，且解析计数从未写回；Python checker 依赖恒 0/NULL | 插件结构增加独立 `checker_dep_count`（解析时写入）；getter 用该字段设置 `checker_ops.dependency_count` 与 `dependencies`（非 0 时指向 `checker_deps`）；依赖 id/hash/min_version 原样保留 | `m7_bridge_roles_test` 新增 `py_checker_deps.py`（2 项依赖：count=2、id/hash/min_version 校验）与 `py_checker_bad_dep.py`（`min_version=0` 在 init 前以 `E_TYPE_MISMATCH` 拒绝、无 init/fini trace）；负例 `neg_m7_bridge_checker_bad_dep`；独立 P02；verifier P07 57/57 |
| D-M7-03（统计） | `session.stats.failures` 只读不写，全桥无递增点 | 新增 `bridge_session_note_failure`（`bridge_core.c`）；在 `bridge_result_fail`、`bridge_fail_diag`、raw execute 失败外层、插件调用/装载/状态失败、角色失败关闭等外层边界各计一次 | `m7_bridge_python_test`（异常 +1；写回不足 +1）、`m7_bridge_plugin_test`（插件异常 +1；短写回 +1）、`m7_bridge_roles_test`（checker 异常 +1）、负例 `neg_m7_bridge_handle_construct`/`neg_m7_bridge_checker_bad_dep`；verifier P07 观测 failures=23（此前恒 0） |
| D-M7-04（统计） | 插件适配写回不足不递增 `session.stat_writeback_short` | 插件调用短写回分支调用 `bridge_session_note_writeback_short` 与 `bridge_session_note_failure` | `m7_bridge_plugin_test` 断言插件短写回后 `writeback_short+1`、`failures+1`；verifier P05 23/23 |
| D-M7-05（文档） | C 恒等桥 entry 名（`"identity"`/`"c"`）仅实现常量，未文档化 | `bridge_service.h` 顶部与 `lvmps_bridge_c_identity_v1` 注释、`src/v111/kernel/bridge/README.md` §2/§4 明确 entry 名与别名及非法 entry 的拒绝码；本报告 §2.9/§2.5 补充 | 独立静态检查 `c_identity_entry_documented`；P01/P02 使用文档化 entry |

修复后独立构建验证（2026-12-19，WSL，`/var/tmp/lv-mps-m7`）：

```sh
bash tests/v111/independent/m7/scripts/run_standalone.sh /var/tmp/lv-mps-m7
# M7 suite: unit 6/6, negative 9/9, adversarial 3/3 → 18/18 PASS
# unit checks: 56+88+69+74+41+48 = 376 checks, 0 failed
# independent: P01 25/25, P02 32/32, P03 6/6; static 9/9; result.json failures=0
```

另外用 verifier 自带探针/夹具（`tests/v111/independent/m7v/`，不改其目录与证据）在 `/tmp` 编译对照修复后库：P03 30/30、P04 66/66、P05 23/23、P06 42/42、P07 57/57 全过（仅本地回归确认，不替代 m7-verifier 正式 signoff run；正式 run 由 lead 冻结 tree/lib SHA 后由 m7-verifier 生成）。修复使 `liblvmps_v111.a` SHA 变化，lead 将重跑全量并给新冻结 SHA；仓库全量 `v111-test/harness` 以 lead/m0 复跑为准。

未覆盖/边界与 §6 相同（MPS-13/17/29 仅切片、M8 隔离/性能、C 阻塞超时不可抢占、桥不持句柄表、host 接线归 M3/M4/M6a、CPython 重建第三方扩展、证据仅 digest）。task-52 完成后 M7 侧停写，等待 m7-verifier signoff。

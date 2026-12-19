# M7 Python 桥与跨语言——独立验收计划（M7.V / task-51）

| 项 | 内容 |
|---|---|
| 报告人 / 角色 | m7-verifier（M7 独立验证子代理；与 m7-bridge / m0-contract 构建 lane 分离） |
| 日期 | 2026-12-19 |
| 论域 | D13 v1.11 M7 切片：CPython 唯一解释器生命周期（init/finalize 调用点、多会话、属主）、GIL/引用/异常/清理、桥值与完整 48B 句柄身份、写回不足 required/零写入/EFFECT_UNKNOWN、模式违规、C↔Python 调用与桥级交接/异常/失败零未记录效果/不静默丢弃、用户插件（业务/checker/auth/disposal）慢路径与失败关闭、strict-hot 拒绝时 Python 调用=0、init 失败仍 fini、fini 重试、在途 unload E_DRAINING、fork 崩溃隔离；对应 MPS-13/17/29 的 M7 切片 |
| 权威 | 用户指示 > D13 v1.11（§11 跨语言、§14 热路径、§17 类型/能力、附录 C）> P-013（D3/D6/D7/D9）> T5（MPS-13/17/29 与 §1–§2）> 架构报告 §12/§14/§18 M7 > 冻结公共头 `include/lvmps/{bridge.h,abi.h,common.h,plugin/*.h}` > M7 契约文档（`src/v111/kernel/bridge/README.md`、`src/v111/internal/bridge/bridge_service.h`）> M7 报告 `audit/implementation/v111-m7-bridge-report.md` |
| 写区 | 仅 `audit/verification/v111/M7/**`、`tests/v111/independent/m7v/**`；不改实现/公共头/Makefile/scripts/harness/旧树/external/D13；不提交 |
| 证据边界 | M7 切片只补充 MPS-13/17/29 的 M7 证据；不关闭任何 MPS 整项或 G6/G7/G3 门；旧 309 项、旧 `tests/negative/expected.json`、实现方测试预期表、m7-bridge 自建 `tests/v111/independent/m7/**` 均不计入；planning/自检 run 不是验收证据 |

## 1 目标与判定原则

1. **独立**：本目录与探针不读取、不复用 m7-bridge 自建的 `tests/v111/independent/m7/**`、实现方 `tests/v111/{unit,negative,adversarial}/**` 或其预期表。C 探针只 include：冻结公共头 `include/lvmps/**`、M7 文档化服务面 `src/v111/internal/bridge/bridge_service.h`（非公共头，契约注释声明供独立探针使用）、探针本地头与标准/CPython 头；不 include 其它 `src/v111/internal/**`，不读实现内部状态表。观察面 = 公共/服务面函数返回值、诊断信封、会话统计、真实 CPython 进程状态（GIL/初始化/退出码）、真实插件回调 trace、文件/进程外部事实。
2. **异源 oracle**：`oracle/O1–O10` 由本代理直接从 D13/T5/P-013/架构报告/冻结公共头/M7 契约注释推导；M7 报告只用于对齐公开入口与已知边界，不作为通过依据。契约头只对齐可观察入口与错误映射，不替代 D13/T5 语义；若契约与 D13/T5 冲突，以 D13/T5 判缺陷并报告 lead。
3. **失败关闭口径**：拒绝必须同时满足：返回码/具名 reason 精确（契约钉住处）；目标 Python 回调/trace 计数符合预期（拒绝前 0 次）；无部分输出（零写入、canary 保持）；状态/句柄账不变（outstanding/inflight 归零或保持）；允许时须有阳性对照（同路径合法输入成功、trace 计数增加）。超时、信号、启动失败、编译失败不算成功拒绝。
4. **独立字节 oracle**：桥值编码与 48B 句柄线格式由探针本地独立实现（按 M7 契约 §3 的 kind 表与 abi.h 字段序），对 C 恒等桥/Python 回显逐字节对照；不把实现编码函数作为 oracle。句柄有效性规则独立按 abi.h 语义实现（issuance_domain/boot_generation/resource_id/generation/type 非零、mode ∈ {RESTRICTED,UNRESTRICTED}、flags ⊆ DERIVED）。
5. **真实运行时**：使用真实 CPython 3.10.12、真实 `liblvmps_v111.a`（含真实 M7 桥）、真实 Python 插件文件（探针自建 fixtures）与真实 C 共享库插件（探针自建 C fixture，按公开 user plugin ABI）。无桩、无 mock 解释器、无“仅编译通过”。
6. **不复用与不外推**：不复用 m7-bridge 自建 independent、实现方预期表、旧 309；M7 只声明真实 ABI 观测；不把桥级交接当 M3 槽位/生命周期/服务代证据；不把 fork 进程边界当不可信 Python 隔离（M8）；不把 M7 切片写成 MPS 整项通过；真实 ABI signoff 必须在 M7 实现 lane 停写、lead 冻结快照通知后以新 run-id 执行。

## 2 验收单元（EU）与探针映射

| 单元 | 内容 | 探针 | 主 MPS |
|---|---|---|---|
| **EU1 唯一解释器生命周期与属主** | 自有解释器：首会话 init 拥有；多会话共享；非属主线程 finalize → `E_OWNER_MISMATCH` 且会话保持 ACTIVE 可继续调用；属主 finalize 递减/归零会话；FINISHED 后调用 `E_NOT_READY`、close 仅 NEW/FINISHED、ACTIVE close 拒绝；finish 后重 init 可重建；重复 fini 幂等；静态默认入口语言/路径；借入宿主解释器：不 finalize 宿主、`interpreter_owned=0`、宿主已有 `lv_mps` 时 init 失败关闭且不覆盖宿主；静态/运行调用点唯一 | M7-P01、M7-P02、M7-P10 | MPS-13 |
| **EU2 GIL / 引用 / 异常 / 清理** | 调用前/后调用方不持 GIL；Python 内 `lv_mps.gil_held()` 为真；`time.sleep` 期间另一线程可进入 Python；哨兵引用计数与对象数跨重复调用/异常无增长；ValueError/KeyboardInterrupt/SystemExit → `E_UNJUDGED/UNDECIDABLE + EFFECT_UNKNOWN`、detail 含异常类型、零部分输出、后续调用恢复；缺失模块/入口未执行且不标 EFFECT_UNKNOWN；非可调用入口具名失败；超时/吞预算仍失败关闭且 budget_kind 正确；失败后 inflight/outstanding 归零 | M7-P03 | MPS-13/17 |
| **EU3 值/完整 48B 句柄身份** | 值 kind 0..7（NONE/BYTES/INT/BOOL/HANDLE/LIST/MAP/STRING）逐字节回显（C 恒等桥 + Python 回显）；BYTES/STRING 区分；INT 有符号 64 位边界；MAP 规范序/重复键/坏 UTF-8/尾随/未知 kind/超限拒绝；48B 句柄固定 LE 字段序独立编码逐字节一致；逐字段任一不同即身份不同；出站句柄须匹配本次调用已持有的一次出现，重复输出需重复入站；暂存/重放/未持有输出 → `E_STALE_HANDLE + EFFECT_UNKNOWN`、零输出；Python 侧 `lv_mps.Handle` 只读、不可构造、按全字段比较；调用后句柄账归零；C 恒等桥 FAST 无 CPython/分配 | M7-P04、M7-P10 | MPS-13/29/17 |
| **EU4 写回不足/零写入/EFFECT_UNKNOWN/模式违规** | 调用方缓冲不足：`E_ARENA_FULL`、`out.len=required`、零字节写入（canary 保持）、无部分输出；用户插件适配：`outcome=NOT_PERFORMED` 且 `flags/diag.flags=EFFECT_UNKNOWN`（Python 已执行，不推定零效果），required 精确；恰好容量成功且输出完整；C 恒等桥无执行体写回不足不带 EFFECT_UNKNOWN；目标模式与调用模式不符 → `E_OUT_OF_SCOPE/MODE_VIOLATION` 且 Python trace=0、状态不变；合法同模式对照通过 | M7-P05 | MPS-13/29 |
| **EU5 C↔Python 调用/交接/失败零未记录效果** | C 直接插件与 Python 插件同协议基线输出一致；桥级 handover C→Python、Python→C commit 后状态迁移一致且旧端 retire；候选 import 失败/异常：未提交、旧端状态不变且仍可用、`rollback_ok=1`、`stage` 精确；旧端 export 异常：同上；候选 prepare 失败：旧端未触及；旧端 abort 失败：`rollback_ok=0` 不谎报基线恢复；提交后 retire 失败：`committed=1, retire_pending=1`、不回滚不重放、新端可用；所有失败路径业务调用计数零增量（零未记录效果） | M7-P06 | MPS-13 |
| **EU6 用户插件角色慢路径与失败关闭** | 业务插件 outcome/异常/非 OK/畸形结果映射（异常→UNKNOWN+EFFECT_UNKNOWN，非 OK 不蕴含 NOT_PERFORMED）；checker：ops 强制 SLOW、元数据 `fast` 拒绝、LEGAL/PROBLEM/UNDECIDABLE、异常/非 OK/坏 verdict/吞步数/深度/超时均不得 LEGAL；auth：SLOW、仅 OK+LEGAL+ALLOW 允许，异常/非 OK/矛盾组合（PROBLEM+ALLOW、LEGAL+DENY、UNDECIDABLE+ALLOW）不得 ALLOW；disposal：SLOW、HANDLED/DEFERRED/FAILED、异常/非 OK/非法 outcome（含 "allow"）→ FAILED、无 allow/exempt/delete 语义、`max_retries<=16`；会话统计与句柄账一致 | M7-P07 | MPS-13/29 |
| **EU7 detach/init 失败/fini 重试/在途卸载** | 业务插件 init 抛异常：仍调用 fini（trace 证明）、load 失败、无活动插件/句柄残留、会话仍可用；fini 抛异常：`UNLOAD_FAILED` 可重试、期间调用被拒 `E_NOT_READY`、失败不吞；清除故障后重试 unload 成功→`UNLOADED`、旧句柄 `E_STALE_HANDLE`；在途调用时 unload → `E_DRAINING`（在途完成前不卸载、不丢状态），完成后 unload 成功；会话 fini 在活动插件/在途调用时分别 `E_NOT_READY`/`E_DRAINING`，不静默丢弃；卸载插件后会话 fini 成功、会话数归零 | M7-P08 | MPS-13 |
| **EU8 strict-hot 拒绝时 Python=0 与 fork 崩溃隔离** | 真实 gate `STRICT_HOT` + 慢 Python checker hook → `E_NOT_READY/SLOW_PATH_DISALLOWED`，hook 包装计数=0、Python trace=0、目标回调=0、慢 hook 统计=0；对照非 strict 同 hook 被调用（trace=1）并准入，证明插桩/可达性；strict-hot + 慢 Python auth hook 同样拒绝且 trace=0；strict-hot + 快 C hook 正常准入；准入前置拒绝（模式/类型）时不调用 Python 业务目标（trace=0），合法对照调用一次；fork 子进程在 Python 业务回调中 `os._exit`：子进程以约定码退出，父进程桥会话/已有状态/后续调用与插件加载不受影响（仅进程边界隔离，不声称同进程崩溃恢复） | M7-P09 | MPS-17/13/29 |
| **EU9 静态面、独立性与范围诚实** | 探针 include 面/读取面独立（不读实现内部、实现测试、旧 309、m7 自建独立）；单解释器调用点静态唯一（`Py_Initialize*`=1、`Py_FinalizeEx`=1，仅 bridge_python.c）；C 恒等桥 fast 函数体无 allocator/CPython；公共头 Python-free；角色适配强制 SLOW；oracle 溯源/计划齐全；范围诚实（M7 切片/不关闭 MPS/未覆盖/旧 309 不计）；写区限定与运行时只写 run 目录/临时文件 | M7-P10 | — |
| **EU10 运行器/诊断诚实自检** | 零判据/不平衡/空检查失败；超时/信号/启动失败不算拒绝；负例四条件；blocked-only→blocked；run 目录只增不覆盖；合成假 pass 被后置校验拒绝；故障注入/变异对照；未知探针源→blocked | M7-P11 | — |

**MPS 切片映射（仅切片，不关闭整项）**：

| MPS | M7 切片 | 探针 |
|---|---|---|
| MPS-13 真实跨语言实例可替换 | 真实 CPython + 真实 C 共享库/Python 插件；唯一解释器/GIL/引用/异常/清理；值/完整句柄/写回；C↔Python 桥级交换、commit/abort/异常/retire；失败零未记录效果；fork 崩溃边界。**不含** M3 槽位/服务代/生命周期完整业务网关、不可信隔离 | P01–P09 |
| MPS-17 高频机制路径有可核查上界 | C 恒等桥 FAST 无 CPython/无分配（静态+运行）；Python 明确 SLOW；strict-hot 拒绝慢 hook 且 Python 调用=0；拒绝路径不触达 Python 目标。**无** U9 负载模型/预算/分位统计/目标硬件，不判 MPS-17 通过、不宣称性能达标 | P04、P09、P10 |
| MPS-29 类型/能力完整与安全 | 完整 48B 句柄身份不合并、模式不匹配拒绝、语言/角色不授予权限、角色失败关闭不 LEGAL/ALLOW、公共头无 Python/内部指针、`lv_mps.Handle` 只读无构造；不可信 Python 独立进程/最小 OS 权限/实际资源入口（M8）未覆盖，不声明能力类别完整 | P04、P05、P07、P09 |

## 3 探针清单

### M7-P01 自有解释器生命周期、多会话与属主（EU1）
- 进程初始：`Py_IsInitialized()==0`、`interpreter_owned()==0`、`sessions()==0`。
- 打开 s1/s2（NEW）：`sessions()==0`；s1 init → `owned()==1`、`sessions()==1`、stats state ACTIVE/interpreter_owned=1/interpreter_sessions=1；raw 回显成功；s2 init → sessions=2，两会话均可调用。
- 非属主线程对 s1 fini → `E_OWNER_MISMATCH / OWNER_MISMATCH`；sessions/owned 不变；s1 仍 ACTIVE 且可调用（不静默丢弃/不误 finalize）。
- ACTIVE 时 `close` → `E_NOT_READY`；s1 属主 fini → OK、sessions=1、s1 调用 `E_NOT_READY`、s2 正常；重复 fini → OK；close s1 → OK；s2 fini → sessions=0、owned=0、`Py_IsInitialized()==0`。
- s2 FINISHED 后重 init → 重建、owned=1、可调用；再次 fini → 0；close → OK。
- 静态默认入口 `lvmps_bridge_v1()`：language=PYTHON、path=SLOW；init/invoke/fini 正常；结束后 owned=0、sessions=0。
- 观察：返回码/reason/diag、stats、进程内 Python 初始化状态、trace（调用确实进入 Python）。

### M7-P02 借入宿主解释器与 init 失败关闭（EU1）
- 探针先 `Py_InitializeEx(0)` 拥有宿主解释器；在 `sys.modules` 放入伪 `lv_mps` 模块。
- 打开并 init 桥会话：必须失败（`E_NOT_READY / NOT_READY`），`owned()==0`、`sessions()==0`、宿主解释器仍初始化；伪 `lv_mps` 未被覆盖（仍无 `Handle` 属性）。
- 移除伪模块后重试 init：成功借入（`owned()==0`、sessions=1、stats interpreter_owned=0/interpreter_sessions=1）；raw 回显成功；Python 内 `lv_mps.gil_held()` 为真。
- 桥 fini → OK、sessions=0、owned=0、`Py_IsInitialized()==1`（宿主仍拥有）；宿主仍可执行 Python 代码；桥调用在 fini 后 `E_NOT_READY`。
- 宿主 `Py_FinalizeEx()` 后 `Py_IsInitialized()==0`；close 会话 OK。
- 观察：进程级宿主解释器状态、`sys.modules` 内容、返回码、stats；证明借用不关闭宿主、init 失败不覆盖宿主。

### M7-P03 GIL / 引用 / 异常 / 清理（EU2）
- 调用前后探针 `PyGILState_Check()==0`；Python 内 `lv_mps.gil_held() is True`（否则断言失败→调用失败）。
- GIL 释放对照：线程 A raw 调用 Python `sleep(250ms)`；启动后主线程（另一会话）调用回显并计时，须在睡眠结束前完成（<180ms），证明睡眠期间另一线程可进入 Python。
- 引用：`ref_sentinel` 返回 `sys.getrefcount(_SENTINEL)`；先记录基线，再执行 150 次混合调用（返回 LIST/MAP/BYTES/INT/NONE、抛异常 30 次、KV 异常 10 次），`gc.collect()` 后再取哨兵引用计数与 `gc.get_objects()` 数量：哨兵计数不增长；对象数增长有界（≤ 基线 + 64，允许 CPython 内部缓存）；哨兵模块级引用不变。
- 异常：`raise ValueError("m7v-boom")` → `E_UNJUDGED/UNDECIDABLE`、flags 与 diag.flags 含 `EFFECT_UNKNOWN`、detail 含 `ValueError` 与 `m7v-boom`、out.len==0 且哨兵输出字节未写；`raise KeyboardInterrupt`、`raise SystemExit(3)` 同样映射（不崩溃/不终止进程）；异常后会话仍可正常回显、stats.exceptions 增加、inflight/outstanding 归零、trace 显示调用确已进入 Python。
- 缺失/畸形入口：缺失模块、缺失属性 → `E_NOT_READY/NOT_READY` 且 flags 不含 EFFECT_UNKNOWN（未执行；trace 无调用）；非可调用属性 → `E_TYPE_MISMATCH`；入口不以 `call:` 开头 → `E_TYPE_MISMATCH`。
- 超时：raw 调用 `timeout_ms=60`、Python `sleep(300ms)` → `E_UNJUDGED/BUDGET_EXHAUSTED`、diag.budget_kind=TIME_NS、EFFECT_UNKNOWN；随后普通调用正常（trace 恢复，会话可用）。
- 清理：全部结束后 stats inflight=0、outstanding_handles=0、active_plugins=0。

### M7-P04 值/完整 48B 句柄身份（EU3）
- 独立编码器生成：NONE、BYTES（含 0x00/0xFF/空）、INT（INT64_MIN/MAX、-1、0）、BOOL(0/1)、STRING（空、ASCII、多字节 UTF-8）、LIST（嵌套、空）、MAP（多键按 UTF-8 字节升序、空）、HANDLE。
- C 恒等桥与 Python `echo` 均逐字节回显；BYTES 与 STRING 同内容不同 kind 不混淆；句柄 48 字节逐字段（independent LE 编码）一致。
- 畸形拒绝（C 恒等桥与 Python 各测）：尾随字节、非规范 MAP 序、重复 MAP 键、坏 UTF-8、未知 kind(8)、BOOL=2、截断、长度越界 → `E_TYPE_MISMATCH`；LIST 数超 4096 / MAP 数超 1024 / 值超 4 MiB / 句柄数 257 → `E_ARENA_FULL`；坏句柄字段（domain=0、boot=0、resource=0、generation=0、type=0、mode=2、flags=保留位）→ `E_STALE_HANDLE`；均零输出写入。
- 句柄身份逐字段：8 个字段各自单独改变构造 H0..H8；两两不同；`swap`（入站 [H0,H1] → 出站 [H1,H0]）成功；`alias`（仅入站 H1，出站 H0）→ `E_STALE_HANDLE + EFFECT_UNKNOWN`、零输出。
- 记账：`duplicate` 入站 1 次 H0、出站 [H0,H0] → `E_STALE_HANDLE`；入站 2 次 H0、出站 2 次 → 成功；`stash` 入站 H0 保存并返回 H0（成功）；后续调用仅入站 H1、`stash_return` 返回 H0 → `E_STALE_HANDLE`（跨调用暂存/重放被拒）；每次调用后 outstanding_handles=0，stats.handle_stale 增加。
- Python `lv_mps.Handle` 语义（探针夹具断言并返回位掩码）：`Handle()` 不可构造；类型名 Handle；不可设置属性；同一身份相等且哈希一致；单字段不同不相等；无指针/整数地址暴露；只读。
- C 恒等桥 FAST：调用不改变进程 Python 初始化状态（在桥 Python init 前调用 C 恒等桥，`Py_IsInitialized()==0` 保持）。

### M7-P05 写回不足/零写入/EFFECT_UNKNOWN/模式违规（EU4）
- Python 业务插件返回 9 字节 INT 编码；out cap=4（canary 0xAA 填充）→ `E_ARENA_FULL`、`call.out.len==9`（required）、out 缓冲区 4 字节保持 0xAA（零写入）、`outcome==NOT_PERFORMED`、`flags & EFFECT_UNKNOWN`、`diag.flags & EFFECT_UNKNOWN`、`diag.reason==CAPACITY`；插件计数已自增（业务效果已发生：通过后续正常调用/export_state 对照证明），故 NOT_PERFORMED 不得被理解为零效果；调用后 inflight/outstanding=0。
- cap=0、buf=NULL → 同上 required/零写入；cap=9 恰好 → 成功且输出完整；cap=10 → 成功。
- raw Python invoke 小缓冲：`E_ARENA_FULL`、`res.out.len=required`、缓冲区 canary 不变；C 恒等桥小缓冲：`E_ARENA_FULL`、required、canary 不变、无 EFFECT_UNKNOWN 标志（无执行体）。
- 模式违规：业务插件调用 target 句柄 mode=RESTRICTED 而 call.mode=UNRESTRICTED（及反向）→ `E_OUT_OF_SCOPE/MODE_VIOLATION`、outcome NOT_PERFORMED、Python trace=0、计数不变、无输出；C 恒等桥同构 → 同码；对照：target.mode==call.mode → 调用成功且 trace=1。
- 模式标签不授予信任：仅因 call.mode=UNRESTRICTED 或无 target 不会跳过参数/句柄校验（错误参数在 Python 前被拒，trace=0）。

### M7-P06 C↔Python 调用与桥级交接（EU5）
- 夹具：探针自建 C 直接业务插件（公开 user plugin ABI，8 字节 LE 计数器、args=INT delta、output=INT 计数）与 Python 业务插件（同协议、状态导出/导入）；C 端由探针 `lv_bridge_endpoint_ops` 包装（导出/导入/提交/撤回/retire 为探针测试夹具），Python 端用 `lvmps_bridge_python_plugin_endpoint`。
- 基线：C-only 与 Python-only 各自 +5、+7 → 输出 INT 12、状态 8 字节 12，逐字节一致。
- C→Python：旧 C 计数 12 → 新 Python 初始 0；`handover_run` → OK、stage=RETIRE_OLD(8)、committed=1、retire_pending=0；Python 调用 +0 输出 12；+3 → 15；旧 C 标记 retired。
- Python→C：旧 Python 计数 15 → 新 C 初始 0；handover → OK、committed=1；C 计数 15；+3 → 18；旧 Python retired；状态导出 8 字节 18。
- 候选 import 失败（Python 新端 knob 返回 False）：handover 失败、committed=0、rollback_ok=1、stage=IMPORT_STATE(5)；旧 C 计数不变（X）且仍可调用 → X（不产生部分效果）；候选未提交。
- 旧端 export 异常（Python 旧端）：失败、committed=0、rollback_ok=1、stage=EXPORT_STATE(4)；旧 Python abort 后仍可调用且状态不变；候选 C 状态不变。
- 候选 prepare 异常（Python 新端）：失败、stage=0、committed=0、rollback_ok=1（仅候选 abort）、旧 C 未触及且仍可调用。
- 旧端 abort 失败（C 夹具 knob）：候选 import 失败 → 失败、committed=0、rollback_ok=0、detail 指示旧端 abort 失败（不谎报基线恢复）；候选已 abort。
- 提交后 retire 失败（Python 旧端 retire 抛异常）：`committed=1`、retire_pending=1、rollback_ok=0、stage=COMMIT(7)；新 C 状态已迁移且可调用（+0 → Y）；旧 Python retire 失败不被回滚/重放。
- 全程业务调用计数/状态核对：每个失败场景零“未记录”业务增量；trace 证明各阶段实际执行顺序。

### M7-P07 用户插件角色慢路径与失败关闭（EU6）
- 业务：正常 call → outcome PERFERRED?（PERFORMED）、output 正确、evidence digest 与独立 FNV 一致（data=NULL,len=0）；异常 → outcome UNKNOWN、E_UNJUDGED/UNDECIDABLE、EFFECT_UNKNOWN；返回非 dict/缺 outcome/非法 outcome → UNKNOWN + E_UNJUDGED；status=非 OK + outcome=PERFORMED 保留显式 outcome 与 status（非 OK 不被改写为 NOT_PERFORMED）；outcome 数值 1..4 接受。
- checker：ops 强制 `LV_CHECKER_SLOW`、api/version/checker_id/hash/type/budget/dependencies 字段非零一致；元数据 `path_class="fast"` 装载拒绝 `E_TYPE_MISMATCH`；legal/problem/undecidable 三态；raise/非 OK status + legal verdict/坏 verdict/吞步数/深度递归/超时（spec timeout 80ms）均不得 LEGAL（status 非 OK 或 verdict UNDECIDABLE，reason/budget_kind 精确）；失败后 legal 仍可成功（会话可用）；stats.budget_exceeded/timeouts/exceptions 增量。
- auth：ops 强制 `LV_AUTH_SLOW`、provider_id/hash；allow 仅 OK+LEGAL+ALLOW；deny/undecided；PROBLEM+ALLOW、LEGAL+DENY、UNDECIDABLE+ALLOW、非 OK+LEGAL+ALLOW、异常、坏 verdict → 均不得 ALLOW（逐项断言 `!(status==OK && verdict==LEGAL && action==ALLOW)`）；observe 可选（不做前提）。
- disposal：ops 强制 `LV_DISPOSAL_SLOW`、categories/max_retries(0..16)；handled/deferred/failed 映射；异常/非 OK/非法 outcome/"allow"/"exempt"/"delete" → FAILED + status 非 OK；LEGAL+HANDLED 成功时 verdict 归一化非 LEGAL；所有 outcome ∈ {HANDLED,DEFERRED,FAILED}；结构上 `lv_disposal_ops` 无 allow/exempt/delete 字段或函数。
- fast 声明：checker/auth/disposal 三个 `path_class="fast"` 夹具各自装载被拒 `E_TYPE_MISMATCH`，active_plugins 不增。
- 每角色调用后 outstanding_handles=0、inflight=0。

### M7-P08 detach / init 失败 / fini 重试 / 在途卸载（EU7）
- init 异常：load 业务插件 knob `init_fail=raise` → load 返回非 OK（`E_UNJUDGED`）、trace 顺序含 `init` 后 `fini`（init 失败仍调 fini，恰好一次）；无活动插件（active_plugins=0）；随后加载正常插件成功。
- fini 失败重试：正常 load；`fini_fail=raise`；unload → 非 OK（E_UNJUDGED）、info.state=UNLOAD_FAILED、inflight=0；期间 call → `E_NOT_READY`（不调用 Python，trace 无新 call）；`fini_fail` 清除；再次 unload → OK、info.state=UNLOADED、trace fini 共 2 次；之后 call → `E_STALE_HANDLE`；再次 unload → `E_STALE_HANDLE`。
- 在途卸载：插件 call knob `sleep_ms=250`（trace 写 `call_start`）；线程 A 发起 call；主线程轮询 trace 到 `call_start` 后调用 unload → `E_DRAINING/NOT_READY`、info.state=ACTIVE、inflight=1；等待线程 A 完成（OK、PERFORMED、计数正确）；再 unload → OK；句柄变 stale（call → E_STALE_HANDLE）。
- 会话 detach 不静默丢弃：活动插件存在时 `ops->fini` → `E_NOT_READY`，stats.state 仍 ACTIVE，插件仍可调用（计数推进）；在途调用时 `ops->fini`（另起一个 sleep call）→ `E_DRAINING`；调用完成后仍因活动插件 E_NOT_READY；unload 后 fini → OK、sessions 归零、会话 FINISHED。
- close 前置：ACTIVE/带活动插件时 close → `E_NOT_READY`；fini 后 close → OK。

### M7-P09 strict-hot 拒绝 Python=0 与 fork 崩溃隔离（EU8）
- A1 慢 checker：真实 `lvmps_gate_create`（`LV_GATE_FLAG_STRICT_HOT`、required=CHECK）、慢 hook 包装 Python checker ops；admit → `E_NOT_READY/SLOW_PATH_DISALLOWED`；包装调用计数 0、Python trace "check" 0、目标回调 0、stats.slow_hook_calls=0、admitted=0。
- A2 对照：同配置去掉 STRICT_HOT → admit 成功、目标回调 1、Python trace "check"=1、slow_hook_calls=1、finish OK。
- A3 慢 auth：strict-hot + required=AUTH + 慢 Python auth hook → `E_NOT_READY/SLOW_PATH_DISALLOWED`、trace "decide"=0；非 strict 对照 → trace=1、admit 成功。
- A4 快 C checker hook：strict-hot → admit 成功、slow_hook_calls=0、Python trace 0（strict-hot 非“全拒”）。
- A5 拒绝不触达 Python 业务目标：gate required=CHECK（快 hook 合法）+ 目标回调调用 Python 业务插件；请求模式与 target 句柄模式不符 → admit 拒绝（`E_OUT_OF_SCOPE/MODE_VIOLATION`）、目标回调 0、Python trace "call"=0、插件计数 0；合法对照 → 目标回调 1、trace "call"=1、完成。
- B fork 崩溃隔离：父进程先建立桥会话并成功回显（内嵌 CPython 活跃）；fork 子进程在 Python 业务插件 call 中执行 `os._exit(9)`；父进程 waitpid 得 WIFEXITED 且退出码 9；父进程既有会话回显仍成功、插件仍可加载/调用、stats 无异常；证明崩溃被进程边界隔离（同进程 CPython 崩溃/信号不声称转为桥错误；不可信隔离归 M8）。

### M7-P10 静态面、独立性与范围诚实（EU9，Python）
- 计划/oracle 齐全且可溯源（D13/P-013/T5/架构 §12）；范围声明含“M7 切片/不关闭 MPS-13/17/29/旧 309 不计”。
- 探针源仅 include 公共头 + `internal/bridge/bridge_service.h` + 本地头/标准/CPython 头；无其它 `src/v111/internal`、无实现 .c include、无读取 `tests/v111/{unit,negative,adversarial,independent/m7}`、无旧 expected/旧 309。
- 静态唯一解释器：`src/v111/**/*.c` 去注释后 `Py_Initialize` 调用点=1、`Py_FinalizeEx` 调用点=1，均在 `bridge_python.c`；其它源无 `Py_Initialize*`。
- C 恒等桥 FAST：`bridge_c_session_invoke` 函数体无 `malloc/calloc/realloc/free/Py_`；`bridge_core.c/bridge_value.c/bridge_handover.c` 无 CPython API。
- 公共头 Python-free；`include/lvmps/bridge.h` 存在且声明 API 版本/语言/路径/完整句柄语义；M7 服务头声明唯一解释器/会话/角色/写回契约。
- 角色适配源含 SLOW 强制与 fast 拒绝；`lv_disposal_ops` 无 allow/exempt/delete。
- 写区/运行时不变量：探针运行时仅写 `/var/tmp` 与本 run 目录；不改仓库实现；`legacy_309_counted=false`；M7 自建独立目录不计入。

### M7-P11 运行器/诊断诚实自检（EU10，Python；非验收）
- 零判据/空检查/计数不平衡/期望≠检查判失败；超时/信号/启动失败分类；负例四条件；blocked-only→blocked；run 目录独占、只增不覆盖；合成假 pass（计数字段不符）被后置校验拒绝；变异对照；未知/缺失探针源→blocked。

## 4 环境、命令与证据

- 环境：WSL2 Ubuntu（GCC 11.4、CPython 3.10.12、GNU Make 4.3、git 2.34）；独立 ext4 BUILD（`/var/tmp/lv-mps-m7v`）；探针/夹具日志写 `/var/tmp`；不改仓库构建产物。
- 真实 ABI 构建（实现 lane 停写、lead 冻结快照后）：
  ```sh
  make -s -j8 BUILD=/var/tmp/lv-mps-m7v/lib v111-build v111-cic v111-plugins
  python3 tests/v111/independent/m7v/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m7v
  ```
- 规划/自检（非验收）：`--backend planning`；只跑 M7-P10/P11。
- 证据：`audit/verification/v111/M7/runs/<run-id>/`（`env.md`、`result.json`、`summary.md`、`raw/`），append-only；记录 commit/tree_hash/lib SHA/探针二进制 SHA、命令、环境、每探针 case、退出判据、MPS 切片、未覆盖、`legacy_309_counted=false`。
- **当前状态**：计划/oracle/探针/运行器落盘；真实 ABI 结果待实现停写与 lead 冻结快照通知后以新 run-id 记录。真实 run 之前 M7 结论为“未执行/未完成”，不得写成通过。

## 5 验收门与签收条件（M7 切片）

1. M7-P01–P09 全部 pass（无 fail/error/blocked/timeout/signal/start_error），每探针 expected>0、计数公式成立；P10/P11 pass。
2. 每个 EU1–EU8 均有真实 ABI 正例 + 负例/对照；关键负例具名 reason/detail、零 Python 调用（拒绝前）与零部分输出同时成立；错误后状态账归零/保持；故障/并发/进程边界有独立 case。
3. 异源 oracle 可追溯（每 case 注释 oracle 编号）；静态面/独立性检查通过；不使用实现预期表、m7 自建 independent、旧 309。
4. 真实 ABI signoff 以 lead 冻结快照（tree/lib SHA）与停写通知为准；signoff run 的 `result.json` 为判定权威；run 只增不改。

## 6 未覆盖与不能外推（计划口径）

- 不关闭 MPS-13/17/29 整项或 G6/G7/G3 门；M7 只验证 Python 桥与 C↔Python 桥级交接切片。
- M3 槽位/服务代/生命周期/授权/服务权编排、M4 用户 auth host 绑定、M6a 处置 host/效果结算/outbox、M6b 持久化/恢复/崩溃切面、M6c 内核更新、M8 不可信 Python 独立进程/最小 OS 权限/资源入口/性能分位/插桩均不在 M7；角色探针验证适配 ops 与真实 gate 对慢 hook 的拒绝路径，不冒充各 host 端到端准入。
- 桥不持句柄表：不验证句柄语义有效性（存在/代际/所有者），只验证完整身份结构/身份账/模式标签；语义有效性由资源入口/门（M0/M3）负责。
- C 恒等桥 entry 名实现为 `"identity"`/`"c"`（公共/服务头未写明，已作为契约文档缺口 D-M7-05 报 lead）；探针对齐实现事实，文档补齐后不改变语义。
- Python 插件适配调用不计入会话 `inflight`（按插件 inflight/active_plugins 拒绝 detach）；raw invoke 计入。探针按可观察拒绝语义（E_NOT_READY 或 E_DRAINING）判定，不把两者混为一谈。
- 超时/预算是协作式 trace 检查：不抢占阻塞在 C 扩展/系统调用/死循环中的线程；分位统计/U9 负载预算未声明，MPS-17 只作切片观测、不判通过。
- 同进程 CPython 崩溃/信号不可恢复；P09-B 仅证明进程边界隔离；不可信 Python 隔离归 M8。
- 借入解释器只验证普通宿主解释器与 `lv_mps` 冲突失败关闭；任意第三方扩展模块 finalize 后重建不保证。
- Python 证据仅 FNV digest（data=NULL,len=0），不验证完整证据字节传输。
- 旧 309/旧 expected/实现方预期表/m7-bridge 自建独立探针不计入；planning run 不计验收。

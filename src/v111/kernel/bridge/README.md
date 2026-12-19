# src/v111/kernel/bridge — 语言桥核心与 CPython 适配（M7）

| 项 | 内容 |
|---|---|
| 状态 | M7 切片实现已落盘（Python 桥 + C 恒等桥 + 慢路径角色适配 + 交接辅助）；不关闭 MPS-13/17/29 整项，不宣称生产可用 |
| 公共契约 | 冻结的 `include/lvmps/bridge.h`、`abi.h`、`common.h`、`plugin/*.h`（本模块未改动公共头） |
| M7 服务面 | `src/v111/internal/bridge/bridge_service.h`（供 kplug.bridge/kplug.bridge_python 包装、测试与独立探针使用；非公共头） |
| 构建 | 源码由 `V111_SRC` 自动发现；CPython include/embed 参数由 Makefile 的 `PY_INC/PY_LIB` 接入（m0-contract/task-37）；独立脚本见 `tests/v111/independent/m7/scripts/` |

## 1 文件与职责

| 文件 | 职责 |
|---|---|
| `bridge_value.c` | 规范桥值编解码（v1）：NONE/BYTES/INT/BOOL/HANDLE/LIST/MAP + STRING(7)；HANDLE 为 48 字节完整身份线格式；严格 UTF-8、规范 MAP 顺序、尺寸/深度/节点/句柄上限；C 侧 encode/decode 辅助 |
| `bridge_core.c` | 会话/状态机、一次性诊断环、完整句柄身份账（按 (语言, 48B 身份) 计数）、调用形状校验、C 恒等桥（FAST，无解释器、无堆分配）、会话统计与 open/close |
| `bridge_python.c` | 唯一 CPython 解释器生命周期（唯一 `Py_InitializeEx`/`Py_FinalizeEx` 站点）、GIL 进入/退出、借入解释器、多会话共享、raw invoke（`call:<module-or-file>:<dotted>`）、值↔PyObject 转换、Handle 值对象、trace 预算/超时、异常/超时映射 |
| `bridge_python_plugin.c` | Python 用户插件实例（load/call/unload/state export/import/prepare/drain/commit/abort/retire/endpoint） |
| `bridge_python_roles.c` | 慢路径角色适配：checker/auth/disposal 公开 ops，强制 `LV_*_SLOW`，失败关闭归一化（绝不 LEGAL/ALLOW） |
| `bridge_handover.c` | 桥级替换辅助：prepare→drain→export→import→fence→commit→retire；撤回失败不谎报 |
| `internal/bridge/*.h` | 内部结构；`bridge_service.h` 为 M7 服务面；`bridge_python_internal.h`/`bridge_plugin_internal.h` 仅实现使用 |

## 2 不变量

1. **唯一解释器生命周期**：仅 `bridge_python.c` 调用 `Py_InitializeEx(0)`/`Py_FinalizeEx()`（各自唯一站点，独立静态探针核验）。首个会话：若 `Py_IsInitialized()` 为真则**借入**（不 finalize）；否则初始化并拥有。后续会话共享同一解释器。最后一个拥有会话仅其初始化线程可 finalize；其他线程返回 `E_OWNER_MISMATCH` 且会话保持 ACTIVE。借入解释器绝不 finalize。
2. **GIL**：所有 Python 对象访问在 `PyGILState_Ensure/Release` 之间；调用前/后调用方不持 GIL；不持任何桥/会话锁进入 Python。
3. **值/句柄不暴露内部指针**：Python 只见到值对象与 `lv_mps.Handle`（只读、不可从 Python 构造、按完整身份比较/哈希、无指针）；HANDLE 线格式 48 字节固定字段序。
4. **完整句柄身份账**：每个入站 HANDLE 出现先预留一次；出站 HANDLE 必须匹配**本次调用**已持有的一次出现（身份全字段相等），否则 `E_STALE_HANDLE`；无论成功/失败/写回不足，调用结束前全部归还；饱和/表满显式失败。
5. **写回**：调用方提供缓冲；容量不足返回 `LV_E_ARENA_FULL`，`out.len=required`，不写任何字节（用户调用适配按公开 ABI 置 outcome=NOT_PERFORMED 并带 `EFFECT_UNKNOWN` 诊断标志）。
6. **失败不静默**：Python 异常（含 KeyboardInterrupt/SystemExit）→ `E_UNJUDGED/UNDECIDABLE + EFFECT_UNKNOWN`；预算/超时 → `E_UNJUDGED/BUDGET_EXHAUSTED + budget_kind + EFFECT_UNKNOWN`；写回/编码/句柄失败在 Python 已执行后均带 `EFFECT_UNKNOWN`，不推定零效果。
7. **detach/卸载**：在途调用→`E_DRAINING`；仍有活动插件或未归还句柄→`E_NOT_READY`；不 finalize、不静默丢弃。fini 失败保留 `UNLOAD_FAILED` 可重试；init 失败仍调用 fini。
8. **慢路径**：Python checker/auth/disposal 的 ops 一律 `LV_*_SLOW`；元数据声明 `path_class="fast"` 在装载时以 `E_TYPE_MISMATCH` 拒绝；strict-hot gate 在调用任何 hook 前以 `SLOW_PATH_DISALLOWED` 拒绝。
9. **C 恒等桥**：FAST，无 CPython、无堆分配、无系统调用；仅做形状/值/句柄校验、身份账与字节回显。独立探针静态核验其函数体内无 allocator/CPython 调用。
   入口名固定为 `entry="identity"`（别名 `"c"`）；其它名字以 `E_TYPE_MISMATCH/TYPE_MISMATCH` 拒绝（见 `bridge_service.h` 与 §4）。
10. **角色失败关闭**：checker 非 OK 状态不得伴随 LEGAL；auth 仅 `status==OK && verdict==LEGAL && action==ALLOW` 允许，其余归一化为不得 ALLOW；disposal 无 allow/exempt/delete 语义，失败/非 OK/畸形→`FAILED`。

## 3 桥值编解码 v1

线格式：单值 `[kind:u8][payload]`；kind 0..6 与 `lv_value_kind` 一致，kind 7 = STRING（UTF-8，区别于 BYTES）。

| kind | payload |
|---|---|
| 0 NONE | 无 |
| 1 BYTES | u32 LE 长度 + 原始字节 |
| 2 INT | int64 二补码，8 字节 LE（有符号 64 位；超界显式失败） |
| 3 BOOL | 1 字节 0/1 |
| 4 HANDLE | 48 字节：issuance_domain u64, boot_generation u64, pool_epoch u64, resource_id u64, generation u32, type u32, mode u32, flags u32（各 LE；不依赖结构体布局/填充） |
| 5 LIST | u32 LE 数量 + 顺序元素 |
| 6 MAP | u32 LE 数量 + (STRING 键, 值) 对；键按 UTF-8 字节严格升序、唯一 |
| 7 STRING | u32 LE 字节长度 + 合法 UTF-8 |

上限：编码 ≤ 4 MiB、深度 32、LIST 4096、MAP 1024、节点 16384、每值 HANDLE 256。畸形/尾部多余字节/非规范 MAP/坏 UTF-8/未知 kind → `E_TYPE_MISMATCH`；结构非法句柄 → `E_STALE_HANDLE`；超限 → `E_ARENA_FULL`。

## 4 raw invoke 约定（公开 bridge.h）

- `entry = "call:<source>:<dotted>"`；`<source>` 含 `/` 或以 `.py` 结尾时按源码文件执行（不读字节码缓存），否则经 `sys.path` 导入模块；`<dotted>` 为属性链，必须可调用。
- `args` 为空（len=0, args_codec=0）→ 零位置参数；非空编码值 → 一个位置参数（编码 NONE 传 Python None）。
- `out` = Python 返回值规范编码；NONE 编码为 1 字节 `[0]`。
- 句柄在 args/out 中以完整身份值出现；Python 侧为 `lv_mps.Handle` 值对象（只读、不可从 Python 构造：`Py_tp_new` 显式拒绝，仅桥内部 `PyObject_New` 构造）。插件实例不经 raw invoke 寻址，走插件适配服务面。
- C 恒等桥：`entry` 必须为 `"identity"`（别名 `"c"`）；其它值 `E_TYPE_MISMATCH/TYPE_MISMATCH`；输出为 args 字节原样回显，写回不足同 §2.5（无执行体，不带 `EFFECT_UNKNOWN`）。

## 5 Python 插件与角色协议

模块/文件级声明：`PLUGIN_ID`、`PLUGIN_VERSION`、`PLUGIN_ROLE`（business/checker/auth/disposal）；类默认 `Plugin`（`spec.class_name` 可覆盖）需 `init(env)`/`fini()`，business 需 `call(request)`，checker 需 `check(query)`，auth 需 `decide(query)`（可选 `observe(event)`），disposal 需 `dispose(request)`。

- 元数据：`CHECKER={checker_id,version,type_id,type_version,content_hash,budget:{steps,bytes,depth},dependencies?,path_class?}`；`AUTH={provider_id,version,path_class?}`；`DISPOSAL={categories,max_retries(0..16),version,path_class?}`；`path_class` 缺省即 slow，非 "slow" 拒绝。
- 业务 `call(request)` 返回 dict：`{"outcome": ..., "status": int, "reason": int, "output": value, "evidence": bytes}`；outcome 缺失/非法/非 dict → 失败关闭为 UNKNOWN。请求字段与返回语义见 `bridge_service.h`。
- 状态导出/导入：`export_state()` 返回任一桥值（常用 bytes）；`import_state(value)` 返回 True/None，False 或异常为失败；状态中禁止出现活动 HANDLE（`E_TYPE_MISMATCH`）。
- 交接：可选 `prepare/drain/commit/abort/retire`；`drain` 置 draining 并拒绝新调用（在途→`E_DRAINING`）；`abort` 成功后恢复接收；`export_state/import_state` 在 drained 端点仍可执行（采用 allow-draining pin）。fence 对 Python 端点检查 inflight==0。
- 预算：checker 用 query.budget.steps/depth；auth 用 query.budget.steps/depth；disposal 用 request.budget_steps；超时用插件 `timeout_ms`。trace hook 在 CALL/LINE/RETURN 事件计数并检查截止时间；即使 Python 捕获 BudgetExceeded 并正常返回，exceeded 标志仍使调用失败关闭。
- 证据：Python 返回的 evidence bytes 仅以 FNV-1a digest 形式进入 `lv_evidence`（`data=NULL,len=0`），避免借用 Python 内存悬垂；kind 分别 VERDICT/POLICY/DISPOSAL，version=1。

## 6 桥级替换辅助（非 M3 槽位状态机）

`lvmps_bridge_handover_run(old_ep, new_ep, out)`：prepare(new)→prepare(old)→drain(old)→export(old)→import(new)→fence(new/old)→commit(new)→retire(old)。提交前失败：abort 候选与旧端点；仅当所需 abort 均成功时 `rollback_ok=1`；abort 失败保留错误与 `drain` 状态，不谎称恢复基线。提交后 retire 失败：`committed=1, retire_pending=1`，不回滚、不重放。槽位、生命周期、服务代与授权核验归 M3/M4；本辅助只做桥侧状态搬运与引用冻结。

## 7 已知边界（详见 M7 报告）

- 原生崩溃/信号（SIGSEGV/SIGKILL/os._exit）不能同进程恢复；独立探针证明进程边界隔离（M8 负责不可信 Python 的独立进程/最小权限/资源入口）。
- trace 预算不能抢占长时间阻塞在 C 扩展/系统调用内的线程；如 `time.sleep` 的调用在返回时才检测超时（测试覆盖）；C 级死循环需隔离进程。
- 桥不持有句柄表，无法核验句柄语义有效性（存在/代际/所有者）；仅做完整身份结构校验，资源入口/门仍为权威。
- 解释器 finalize 必须由初始化线程执行（否则 `E_OWNER_MISMATCH` 并保持会话可用）；CPython 3.10 的 finalize 后重建对任意第三方扩展不保证（本桥仅自身 helper 模块；简单函数重建已测）。
- 借入解释器时若宿主已存在 `lv_mps` 模块，init 失败关闭（不覆盖宿主模块）。
- kplug.bridge/kplug.bridge_python 包装器、meta_loader/type_system/auth host/disposal host 接线不在本任务写区；M3/M4/M6a 接入后需再验端到端 MPS-13/17/29。

## 8 独立构建与测试

```sh
# 仅 M7 切片（不依赖 Makefile，不改公共头；用 python3-config）
bash tests/v111/independent/m7/scripts/run_standalone.sh /var/tmp/lv-mps-m7
# 仓库构建（m0-contract 已接入 PY_INC/PY_LIB；由 lead/m0 复跑）
make BUILD=/var/tmp/lv-mps-m7-repo v111-test
```

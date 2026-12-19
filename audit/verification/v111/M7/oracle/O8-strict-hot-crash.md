# O8 strict-hot 拒绝时 Python=0 与 fork 崩溃隔离

- 来源：D13 v1.11 §14（热路径上界）、§11/§12（崩溃/信号/隔离；同进程 Python 仅限受信插件；不可信须独立进程）；架构报告 §12.4/§13；T5 MPS-17（neg_hot_alloc、ctrl_slow_path、pos_static_reachability）、MPS-13（fault_crash_mid_callback）、MPS-29（不可信无隔离拒绝装载；隔离归 M8）；冻结 `kernel/gate.h`（`LV_GATE_FLAG_STRICT_HOT`、`LV_HOOK_PATH_SLOW`、`SLOW_PATH_DISALLOWED`、stats.slow_hook_calls）、`bridge.h`；M7 契约 README §2.8、`bridge_service.h` 角色慢路径注释。
- 探针：M7-P09。

## 不变量

| 编号 | 不变量 | 观察方式 |
|---|---|---|
| I1 | 真实 gate `STRICT_HOT` + 慢 Python checker hook：admit 在调用任何 hook 前失败，`E_NOT_READY / SLOW_PATH_DISALLOWED`；hook 包装计数=0、Python trace "check"=0、目标回调=0、stats.slow_hook_calls=0、admitted=0；无 fault 丢失（gate 自行处理） | P09 A1 |
| I2 | 对照：同配置非 strict → admit 成功、Python trace "check"=1、目标回调=1、slow_hook_calls=1、finish OK；证明慢 hook 实际可达、插桩有效（不是“永远不调用”） | P09 A2 |
| I3 | 慢 Python auth hook 在 strict-hot 下同样被拒（trace "decide"=0）；非 strict 对照 trace=1、admit 成功 | P09 A3 |
| I4 | strict-hot 非“全拒”：快 C checker hook 在 strict-hot 下正常准入、slow_hook_calls=0、Python trace=0 | P09 A4 |
| I5 | 准入前拒绝不触达 Python 业务目标：目标回调为 Python 业务插件；请求被 gate 拒绝（模式/类型/版本等）时目标回调=0、trace "call"=0、插件状态不变；合法对照调用一次 | P09 A5 |
| I6 | fork 崩溃隔离：子进程在 Python 业务回调中 `os._exit(N)`；父进程 waitpid 观察到子进程以 N 退出（非 0、非信号误判）；父进程已有桥会话、解释器状态、后续调用与插件加载不受影响；父进程无异常/泄漏 | P09 B |
| I7 | 不声称同进程 CPython 崩溃/信号可恢复；不把 fork 结果当不可信隔离（M8 需独立进程 + 最小 OS 权限 + 实际资源入口）；报告如实列边界 | 报告/计划 |

## 反例/对照

- 反例：strict-hot 下慢 hook 被调用（trace>0 或包装计数>0）却仍报 SLOW_PATH_DISALLOWED → 违例（先调用后拒绝）；或直接放行 → 违例。
- 反例：非 strict 也从不调用慢 hook（trace 恒 0）→ 插桩/可达性无效，对照失败。
- 反例：strict-hot 把快 hook 也拒绝 → 违例（非“全拒”）。
- 反例：被拒请求仍调用 Python 目标/推进业务计数 → 违例。
- 反例：子进程崩溃导致父进程桥不可用/数据损坏 → 违例（进程边界应隔离）；父进程崩溃/信号 → 违例。
- 超时/信号退出不算成功拒绝；子进程以信号退出而非约定退出码不算隔离通过（必须 WIFEXITED 且码=N）。

## 边界

- 不可信 Python 的独立进程/最小 OS 权限/seccomp/cgroup/namespace 资源入口未实现（M8）；P09-B 只证明 OS 进程边界隔离。
- 阻塞在 C 扩展/系统调用中的线程不能被 trace 抢占；P09 不做抢占验证。
- 热路径性能/分配/系统调用插桩、N/10N、分位统计与 U9 负载预算不在 M7；MPS-17 只作切片观测、不判通过。
- fork 子进程复用继承的 CPython 仅用于崩溃边界观察（调用方已 fork、无并发线程）；不作为通用 fork-safety 承诺。

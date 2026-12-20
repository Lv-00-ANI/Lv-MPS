# O2 热路径预算观测（独立 oracle）

> 2026-12-20 M10.3 复验注：final4 签收的“零 clock_gettime”与静态 clock 禁入判据已被 lead 批准的新口径取代，见 O4-m10-hotpath-reverification.md；O2 其余方法/预算未声明原则仍有效。

- 依据：D13 §14；P-013 D3；T5 MPS-17；T5 U9（无预算声明→只报观测，不判通过）。

## O2.1 观测原则

1. 指标必须来自独立于实现预期表的测量：探针以 `-Wl,--wrap`/LD_PRELOAD 拦截实际 `malloc/calloc/realloc/free`、`pthread_mutex_lock/unlock`、`clock_gettime`、`syscall`，并以 `strace -f -c` 复核真实系统调用增量（N 次操作与 0 次操作两次运行的差值）。
2. 所有实验同一 WSL 主机、同一私有 BUILD、固定 CPU 亲和（taskset 单核）、固定输入、固定预热（≥1000 次），记录硬件（/proc/cpuinfo）、内核、编译 flag、样本量、重复轮次。
3. 延迟以 `rdtsc` 逐次采样（lfence; rdtsc; 操作; rdtscp; lfence），用 1 秒 wall-clock 校准 TSC 得 ns；报告中位数/P95/P99/P99.9/max 与样本数。不把均值当尾延迟。
4. 分离三类成本：稳态机制热路径、变更/收尾路径（慢 hook、rebind、type 版本更新）、业务目标回调；分别报告，不相互扣除。
5. 观测本身不能改变判决：所有运行必须有相同返回码与 gate stats 成功/拒绝计数。

## O2.2 判定条件（在预算未声明时）

- `U9=true`（lead 2026-12-19 裁定）：无目标吞吐/尾延迟/并发/内存预算，不自行发明阈值；MPS-17 只报可复现观测值，不判通过。
- 冻结实现自报（m8-perf）：`gate_only` 每 op alloc 0/lock 22/clock 2/meta 0；`gate_type_auth` lock 24/clock 2；strict-hot 拒绝 slow；单实例 strace gate_only 88=88、gate_auth 96=96；静态 gate 根可达 lock/clock/fault_emit → **NOT strict-hot**。独立 P03/P06 将对这些事实做独立复算/观测（不以自报为证据）。
- 探针仍必须给出可核查事实：每条热路径入口的逐操作分配/系统调用/锁/时钟计数、N 与 10N 的元域增量、慢路径成本对照、返回码一致性、静态可达禁入符号清单。
- 若任一运行快路径在稳态出现堆分配/系统调用/阻塞（实测 >0），据实报告“不满足严格热路径”；不因缺阈值而隐藏。

## O2.3 静态可达性 oracle

- 用私有 BUILD 的 `liblvmps_v111.a` 目标文件 `nm -u`/`readelf -r` 建立定义→未定义符号调用图，从 `lvmps_gate_invoke`/`lvmps_gate_admit`/`lvmps_gate_finish` 出发做 BFS；禁入集合：`malloc/calloc/realloc/free/aligned_alloc/posix_memalign/mmap/munmap`、`pthread_mutex_lock/unlock`/`pthread_cond_wait`/`sem_wait`、`nanosleep/usleep/sleep/poll/select/epoll_wait`、`open/openat/read/write/fsync`、`clock_gettime/gettimeofday/time`、`syscall`、`socket`/`connect`、`dlopen`。
- 间接函数指针（hook->evaluate、target）静态不可解析 → 记“未知”，由动态计数与预算观测补充；不得把未知当零。
- 报告每个禁入符号所在目标文件与可达路径；以 gate 入口的可达集合为 MPS-17 静态证据，不外推到未纳入入口。
- 加“变异对照”：人为在探针内构造一个调用 malloc 的 fast hook（经公共 hook API 注册），动态计数必须上升，证明拦截器有效。

## O2.4 N/10N 与边界变更对照（MPS-02/17）

- 固定拓扑（同一 gate/type/auth/约束视图）与固定变更数 V，业务调用 N 与 10N：独立观测元域计数（内部 `lvmps_perf_snapshot` 的 meta 计数 + 探针自装跨进程/套接字/队列调用计数器）增量应为 0；授权/绑定版本切换（V+1）或慢 hook 控制（显式 note/真实 slow hook）必须产生非零可观察增量，证明计数有效。
- 元域计数器为空（expected>0, checked=0）判失败，不得以“零”空转。
- 有效期内的本地允许路径不依赖元进程：探针无元进程可停；至少验证热路径不发起任何 socket/connect/sendto/syscall（动态）；若实现有 pause 元进程入口则补，否则登记为未覆盖（M8 不宣称 MPS-02 全量通过）。

## O2.5 可观测性（零分配/可关闭/有界）

- 默认 flags=0：热路径内 `lvmps_perf_*` 观测 note 不产生 malloc/calloc/realloc/free、不调用 syscall/clock_gettime/pthread_mutex_lock（用独立拦截器计数）；与编译前 `active()==0` 一致。
- 开启 COUNTERS/TRACE 后：admit/reject/fast_hook/slow 计数正确；trace 容量 ≤64 且溢出有 dropped 计数；snapshot 不分配；越预算时 `budget_check` 返回 violation 位图；经 `configure(0)` 后再次运行计数不增长（关闭生效）。
- 观测开关不得改变 gate 返回码、admit/reject 结果与 gate stats（判决一致性）。
- 该部分是内部诊断面（非公共 ABI）：P04 探针明确标注其头/符号来自内部实现，仅用于“可观测性”属性验证，不作为公共契约外推；P03 也用同一内部计数器作为 N/10N 的 observer-fed 计数（admit 由探针按真实 gate 结果喂入），与独立拦截器/strace 交叉核对。

## O2.5a 夹具容量与样本口径（Q-M8-07，实现对接后确定）

- m1 独立夹具的 gate `max_tickets=128`，而冻结 gate 的票表墓碑只增不复用：因此真实 type/auth 夹具仅能承载小样本。P03 安排：真实 type/auth gate `warmup 30 + latency n=60 + counts n=30 = 120 <= 128`（p50/p95/max 报小样本，p99.9 不解释）；另在**同一真实 CellCore/句柄表/故障日志**上新建第二个 gate（max_tickets=400000，独立 160 MiB arena）加显式 FAST auth hook，用于 n=20000 延迟分位、2000 ops 逐 op 计数与 N=5000/10N=50000。
- 大票表 gate 只证明 gate 机制+显式 FAST hook；不得冒充真实 type/auth 组合路径的 20000 样本或 M4 完整绑定路径。真实 type/auth 的小样本延迟与 30-op 计数单独报告。

## O2.6 严格热路径（strict-hot）语义

- `LV_GATE_FLAG_STRICT_HOT` 下存在任何 `LV_HOOK_PATH_SLOW` 已注册 hook：`lvmps_gate_admit/invoke` 必须 `LV_E_NOT_READY / LV_REASON_SLOW_PATH_DISALLOWED`，且不调用任何 hook、不增 `slow_hook_calls`。
- 类型服务拒绝注册 SLOW checker（SLOW_PATH_DISALLOWED）。
- 若当前实现在 gate.admit/invoke 里静态可达 `pthread_mutex_lock`/`clock_gettime` 等，则报告“严格热路径未满足（按 D13 §14 静态可达集合）”，即便延迟很低；只报事实。

## O2.7 技术适用性边界

- WSL2 虚拟化环境、共享宿主 CPU、非隔离独占核：延迟数据仅本机观测，不外推到目标硬件/生产；无频率锁定/噪声隔离时尾延迟可能受调度影响，报告须注明。
- 无预算/目标吞吐/并发声明，不判“满足预算”；不把 N/10N 零增量当作全部 MPS-02/17 的充分证明。

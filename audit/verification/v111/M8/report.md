# M8 独立验证报告（M8.V / task-69）

| 项 | 内容 |
|---|---|
| 验证代理 | m8-verifier（独立于 m8-isolation / m8-perf 实现 lane） |
| 日期 | 2026-12-19 |
| 状态 | **正式 real-abi signoff 已执行（M8 切片；含未通过项）**：run `20261219-m8v-vm1-signoff-02`（与 `…-signoff-01` 同源/同产物；01 的 EU/MPS 为探针级映射，02 改为 case 级映射后重跑，均保留）。15/15 冻结产物 SHA 逐项一致；HEAD e1f1a39dc7b5… dirty，tree_hash `bcb3b96f20d716dc`。 |
| 结论 | 真实 OS 隔离/不可绕过、可观测性、多进程切片、N/10N 元域增量=0、慢路径/strict-hot 语义均通过相应独立 oracle。**严格热路径不成立（V-M8-01）**：gate.invoke 逐操作 pthread_mutex_lock/unlock（实测 10/op on bounded-ticket gate；真实 type/auth 夹具 14/op）与 clock_gettime（2/op），且静态可达；与 m8-perf 自报一致。**MPS-17 不通过**（U9 预算未声明，仅观测；且 strict-hot 不成立）。MPS-02/07/12/51 仅 M8 切片；MPS-48 未覆盖（M6c P06/U-REBUILD-FULL）；**不关闭任何 MPS 整项或 G 门，不宣称生产可用**。 |
| **M10.3 复验状态（最新）** | **正式 real-abi signoff 通过（M10.3 新口径，lead final6 冻结，2026-12-20）**：run `runs/20261220-m8v-final6-signoff-01/`；全新 BUILD `/var/tmp/lv-mps-m8v-final6`；HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`、工作树 clean（tree_hash e3b0c44298fc1c14）；**25/25 冻结产物 SHA 一致**；**7 探针 113/113 checks 全通过**（P01 21/21、P02 24/24、P03 19/19、P04 14/14、P05 11/11、P06 10/10、P07 14/14）；EU1–EU9 全 pass。**V-M8-01 已按 lead 批准口径关闭**（gate 三根动态 mutex 0/op、alloc 0、syscall 增量 0、clock_gettime 1/op at commit（vDSO）；静态 gate 根 forbidden=[]）。**MPS-17 仍不通过**（U9 预算未声明，仅观测）；MPS-12/48 不关闭；不关闭任何 MPS 整项/G 门。详见 §9。 |
| 冻结权威 | lead 消息「M8/M9 最终冻结 final4」（BUILD=/var/tmp/lv-mps-lead-final4，v111-test 365/365、harness 31/31、check 172/52、plugins 13+8、ascii 184、doc、lock）；`freeze-sha-vm1.txt`（15 项）。 |
| 写区 | `audit/verification/v111/M8/**`、`tests/v111/independent/m8/**`（未触碰 m8-perf 的 `tests/v111/independent/m8/perf/**`）；未改实现/公共头/Makefile/脚本/旧树/external/D13；未提交。 |

## 1 正式 signoff 运行与环境

- **官方 run**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/`（`env.md`、`result.json`、`summary.md`、`raw/*.log`、strace 原始计数）。
- **同源保留 run**：`…-signoff-01/`（同 BUILD/同 SHA；仅 runner 的 EU/MPS 汇总口径不同：01 探针级、02 case 级）。早期 `dry-01..05` 明确为非验收（`acceptance=false`）保留。
- **BUILD**：全新 `/var/tmp/lv-mps-m8v-signoff`（`make -s -j8 BUILD=…/lib v111-build v111-cic v111-plugins` rc=0），随后 `scripts/build_probe.sh` 编译独立探针；所有探针二进制在 BUILD/bin，不写仓库构建产物。
- **冻结 SHA**：env.md 记录 15 项（liblvmps_v111.a=280ec15c…、libcic.a=360eb27c…、13 kplug）；`freeze comparison: checked=15 all_match=True mismatches=0`（含 signoff-01 同判定）。
- **环境**：WSL2 Linux 6.18.33.2-microsoft-standard-WSL2，x86_64，12 vCPU（i5-12450H），7.8 GiB；Python 3.10.12，GCC 11.4.0；root（uid 0）；cgroup v2 `/sys/fs/cgroup` 可写（memory/pids 已启用）。WSL 为虚拟化共享 CPU，结果仅本机观测，不代表目标硬件/SLO。
- **git**：HEAD e1f1a39dc7b5057e27a200eda804ed88c39ea408，tree_hash `bcb3b96f20d716dc`（sha256(status||diff)[:16]，与既有 run 同口径），dirty=yes。

## 2 探针结果总览（signoff-02）

| 探针 | verdict | expected | checked | passes | failures | blocked | 说明 |
|---|---|---|---|---|---|---|---|
| M8-P01 | pass | 21 | 21 | 21 | 0 | 0 | 真实 OS 隔离准入 + 父进程 /proc 事实 + helper 写/切权/socket 实测 |
| M8-P02 | pass | 24 | 24 | 24 | 0 | 0 | 不可信不可绕过/无静默降级/信任-隔离-模式两轴/observed_only 矩阵 |
| M8-P03 | **fail** | 19 | 19 | 17 | **2** | 0 | T09（mutex lock/unlock≠0）、T10（clock_gettime≠0）= 严格热路径不成立；其余 17 项通过（含 slow/strict-hot 语义、N/10N、决定不变） |
| M8-P04 | pass | 14 | 14 | 14 | 0 | 0 | 可观测性默认关闭零分配/零锁/零时钟；开启计数/trace 上限/budget/关闭/不改决定 |
| M8-P05 | pass | 11 | 11 | 11 | 0 | 0 | 真实控制进程 × 隔离 worker 分离切片（杀控制 worker 存活；重启控制代增/worker pid 不变；kernel_bindings_changed=0） |
| M8-P06 | **fail** | 10 | 10 | 9 | **1** | 0 | S05 静态可达禁入符号（clock_gettime、pthread_mutex_lock/unlock）→ strict-hot NOT supportable；strace 0/2000/20000 syscall=238/238/238、per-op=0 |
| M8-P07 | pass | 14 | 14 | 14 | 0 | 0 | 运行器计数公式/超时/信号/零判据/假通过自检 |
| **合计** |  | **113** | **113** | **110** | **3** | **0** | 无 timeout/signal/start error；公式 checked=passes+failures、expected=checked+blocked 通过 |

`all_pass=false`（真实发现）；`all_executed=true`；`build_ok=true`；`legacy_309_counted=false`；`closes_any_mps_or_gate=false`。

## 3 分项证据与独立 oracle 对照

### 3.1 M8-P01 真实 OS 隔离实际强制（O1，21/21 pass）

- 夹具：探针自编译 unsigned helper `m8v_child`（独立可执行，非链接 lvmps）；artifact SHA-256 由探针独立计算；UNTRUSTED / ISOLATED_PROCESS 部署，osp flags=`NO_NEW_PRIVS|DROP_CAPS|SECCOMP|NO_NETWORK`+uid/gid=65534、seccomp_profile_ref=`no-network`、namespaces NET|IPC|UTS|MOUNT；4 个必需且 ENFORCED_BY_OWNER 资源入口（RLIMIT_NOFILE=32、RLIMIT_AS=536870912、CGROUP_MEMORY、CGROUP_PIDS，探针自建可写 cgroup 并写 memory.max=536870912、pids.max=64）。
- 结果：`lvmps_host_spawn` LV_OK，state=RUNNING，admission=ADMIT，`applied_os_flags=0x17`、`applied_namespace_mask=0x3c`、`applied_resource_entries=4`、`observed_only=0`、`evidence.len>0`（宿主 /proc 观测摘要）。
- 父进程独立 `/proc/<pid>` 核对（非子进程自报）：NoNewPrivs=1；Seccomp=2 且 Seccomp_filters≥1；CapEff/CapPrm/CapInh=0；Uid/Gid 四元组均 65534；net/ipc/uts/mnt ns inode 均与父不同；RLIMIT_NOFILE 32/32、RLIMIT_AS 536870912/536870912；`/proc/<pid>/cgroup` 含 `:/lvmps-m8v-p01-<pid>`；探针 cgroup memory.max/pids.max 回读一致。
- helper 在降权/沙箱内实测：`socket(AF_INET,SOCK_STREAM,0)`=-1 errno=EPERM（seccomp 实际阻断该 syscall）；`setuid(0)`=-1 EPERM；`open(/etc/shadow)`=-1 EACCES；`open(/etc/passwd)` 可读（非全面阻断）；自身 NoNewPrivs=1；getrlimit 见 32/536870912；uid/euid/gid/egid=65534。
- 终止：host_terminate(SIGKILL) LV_OK，pid 不再存活；cgroup 临时目录由探针清理。

### 3.2 M8-P02 不可信不可绕过与无静默降级（O1.3/O3.1，24/24 pass）

- 逐项 REFUSE（非超时/非信号；out.state=REFUSED；running_children 不增；无 m8v_child 残留；diag.detail 精确匹配可接受 token）：UNTRUSTED+SAME_PROCESS（WORKER）→host.isolation_required；UNTRUSTED+MANAGED_PROCESS→host.isolation_required；UNTRUSTED+UNRESTRICTED+SAME_PROCESS→host.isolation_required（不因非受限顶替隔离）；纯 `lvmps_deployment_check` →REFUSE 且 mask 同时含 ISOLATION_REQUIRED|MODE_TRUST_CONFLATION，lower_layer_signature_verified=0、inferred_from_mode=0；READ_ONLY_ROOT 声明：隔离被真实施加→RUNNING（见下）；USER ns、PID ns 声明：真实施加→RUNNING 且 record 位+/proc ns inode 与父不同（若未施加必须 REFUSE，二者皆通过 conditional oracle）；未知 seccomp profile→REFUSE；必需 cgroup 路径不存在→REFUSE；kind=OTHER 必需资源入口→observed_only→REFUSE；无任何资源入口→REFUSE(deploy.resource_entry)；无 os_permissions→REFUSE(deploy.os_permissions)；缺 DROP_CAPS→REFUSE。无泄漏子进程（T23）。可信对照：TRUSTED_HOST+SAME_PROCESS `/bin/sleep` worker ADMIT/RUNNING。
- READ_ONLY_ROOT 真实施加（T05）：RUNNING，record READ_ONLY_ROOT 位，`/proc/<pid>/ns/mnt` inode 与父不同，helper `open("/tmp/m8v_ro_probe_write", O_CREAT|O_WRONLY)`=-1 errno=30(EROFS)。与 m8-isolation 冻结说明一致：本机 root 下 READ_ONLY_ROOT/USER/PID 等可真实强制，不预设 REFUSE。
- 纯 `lvmps_deployment_check` 矩阵（12 项）：baseline 全强制 observed_only=0 →ADMIT；observed_only=1→REFUSE+OBSERVATION_ONLY；缺 VERIFIED→同；缺 DROP_CAPS→OS_PERMISSIONS；no_new_privs_enforced=0→OBSERVATION_ONLY；resource_entries=0→RESOURCE_NOT_ENFORCED；实际 form 弱于声明→ISOLATION_FORM；trust_class 不一致→TRUST_CLASS。

### 3.3 M8-P03 热路径测量（O2；19 checks, 17 pass, 2 fail）

独立观测手段：LD_PRELOAD/链接的 `libm8v_obs.so` 拦截 malloc/calloc/realloc/free/aligned_alloc、pthread_mutex_lock/unlock、clock_gettime/time/gettimeofday、socket/connect；显式自检（af_malloc/calloc/free/lock/unlock/clock/time/gettimeofday 全被计数）通过。延迟用 RDTSC（lfence; rdtsc / rdtscp，120ms 对 CLOCK_MONOTONIC_RAW 校准 2.496 ticks/ns）。

夹具口径（Q-M8-07）：m1 独立夹具 gate `max_tickets=128` 且票表墓碑只增不复用：真实 type/auth 路径仅 `warmup 30 + latency n=60 + counts n=30 = 120`（小样本，p99.9 不解释）。大样本/计数/N-10N 在**同一真实 CellCore/handles/fault_log** 上另建 gate（max_tickets=64，每 60 次操作重建以保持票表扫描深度有界，专用 160MiB arena），显式注册一个 FAST auth hook；该路径只代表 gate+FAST hook，不冒充真实 type/auth 或 M4 完整绑定路径。

**观测值（signoff-02 raw/m8-p03.log、m8-p03-clean-latency.log）**：

| 项目 | 观测 |
|---|---|
| 真实 type/auth 夹具延迟（n=60，warmup 30，带拦截器未 arm） | p50 **1207.5 ns**，p95 1532.4 ns，max 14192.6 ns（小样本；p99.9 不报） |
| gate+FAST auth hook 有界票表延迟（n=10000，warmup 500，带拦截器未 arm） | p50 **411.9 ns**，p95 490.0 ns，p99 736.4 ns，p99.9 11523.2 ns，max 24396.1 ns |
| 同上无拦截器干净二进制（`m8v_p03_clean latency`，-DM8V_NO_OBS） | n=10000，ok=10000/bad=0；p50 **350.2 ns**，p95 406.2 ns，p99 523.2 ns，p99.9 10778.8 ns，max 56656.0 ns |
| 真实 type/auth 夹具逐 op 计数（30 ops） | malloc/calloc/realloc/free/aligned=0；socket/connect=0；mutex_lock=420、mutex_unlock=420（**14/op**）；clock_gettime=60（**2/op**）；time/gettimeofday=0 |
| gate+FAST hook 逐 op 计数（1000 ops） | malloc/calloc/realloc/free/aligned=0；socket/connect=0；mutex_lock=10000、mutex_unlock=10000（**10/op**，lock_cycles 合计 489299 ticks）；clock_gettime=2000（**2/op**）；time/gettimeofday=0 |
| 慢路径（非 strict gate + SLOW CHECK hook，hook 内 sleep 120us，n=64） | 64/64 LV_OK；hook 64 次；`gate.stats.slow_hook_calls=64`；slow 路径 p50 **184287.1 ns**，p95 217123.9 ns，max 302517.7 ns；与 fast p50(~0.41us) 分开报告，不相互扣除 |
| STRICT_HOT + 已注册 SLOW hook | `LV_E_NOT_READY / LV_REASON_SLOW_PATH_DISALLOWED`；hook 调用 0；slow_hook_calls=0；admitted=0；target 未调用 |
| STRICT_HOT + 仅 FAST hook | 20/20 LV_OK（不误伤合法 fast hook） |
| 类型服务注册 SLOW checker | `LV_E_OUT_OF_SCOPE` + SLOW_PATH_DISALLOWED（reason/detail） |
| N=2500 → 10N=25000（固定拓扑/V；同 gate 每 60 重建；observer-fed admit） | 全部 OK；admits 2500/25000；**meta_events 0/0；task_records 0/0**；socket/connect 0/0 |
| 对照：1×note_meta(1)+1×note_task_record(1)+1×note_slow(12345) | meta_events=1、task_records=1、slow_calls=1、slow_ns=12345（计数器真实响应，零不是空转） |
| 诊断开关不改判决（100 vs 100 invoke，flags=0 vs COUNTERS\|TRACE） | 100/100 与 100/100 LV_OK；target +200；rejected=0；in_flight=0 |
| 进程峰值 RSS（ru_maxrss，探针自报观测） | 17996 KB（含夹具/arena 虚拟分配未全驻留；非实现内存指标） |

**未通过项（真实发现，V-M8-01）**：

- `P03.T09`：稳态 gate.invoke **逐操作 pthread_mutex_lock/unlock**（1000 ops → 10000/10000 次，约 10 次/op；真实 type/auth 路径约 14 次/op）。D13 §14：每次调用必经可能睡眠的锁则不能称严格热路径；§14.1 要求实际追踪锁等待。`P03.T10`：逐操作 **clock_gettime 2 次/op**（时间检查路径在核查范围，D13 §14 明示不能假定取时无代价）。
- 结论：**该实现不得宣称 strict hot path / MPS-17 通过**；仅可报告观测值与“gate 内在快速 hook 路径无堆分配、无 socket/connect meta 域调用、无内核系统调用增量”的正面事实。与 m8-perf 报告自报（gate 根可达 lock/clock；判定 NOT strict-hot）**独立一致**。建议仅作事实登记，不算实现违约（实现未宣称通过）；如用户要求热路径达标，需后续结构性修改（去逐 op 互斥/时钟）并重新验证。

独立 strace 复核（M8-P06）：`strace -f -c` 对同一 P03 二进制 `ops 0 / 2000 / 20000` 三跑：总 syscall 计数 **238 / 238 / 238**，增量 0/0，per-op=0.000000（三次 rc=0/0/0）。即 clock_gettime 在本机经 vDSO（不是内核 syscall），但符号调用仍为 2/op；未发现逐 op 的 socket/file/futex 等 syscall。strace 只对 gate+FAST hook 路径做了单实例差分；真实 type/auth 与 M4 完整 B 路径未做单实例 strace（见 §5）。

### 3.4 M8-P04 可观测性（O2.5，14/14 pass；内部诊断面，非公共 ABI）

- 包含 `internal/diag/perf_internal.h`（m8-perf 冻结内部头；非公共 ABI）并用独立拦截器测量：flags=0 默认下 100 轮全部 note+trace 后 snapshot 计数/trace 全 0；1000 轮 note+trace+snapshot+budget_get/check 期间 malloc/calloc/realloc/free=0、mutex lock/unlock=0、clock_gettime/time/gettimeofday=0。
- `configure(COUNTERS)` 后精确计数通过：admits=3/rejects=2/fast_hooks=5/slow_calls=2/slow_ns=400/slow_max=300/meta=7/task_records=2/alloc_calls=1/alloc_bytes=128/syscalls=1/locks=2/clocks=3；仅 COUNTERS 无 TRACE 时 trace 不记录。
- TRACE：100 条事件后 trace_count=64、trace_dropped≥36、保留最新 value=99、最旧 value=36、seq 递增（有界环）；500 次 snapshot 零分配/零锁/零时钟调用。
- budget_check：alloc_calls(1>0)、alloc_bytes(64>32)、syscalls(2>1)、meta(6>5) 位图正确置位，未设限维度不置位；budget_check 不改变 counters/events；全 UNBOUNDED 时 violations=0。
- `configure(0)` 后 flags=0，100 轮 note/trace 不再改变 counters/trace，且零分配/零锁/零时钟。P03.T17 另证诊断开关不改 gate 判决。

### 3.5 M8-P05 真实多进程分离切片（O3.2，11/11 pass）

- 真实控制进程：TRUSTED `/bin/sleep 30` 经 host_allocate_control_generation+start_control（pipe fd、endpoint 700）RUNNING，pid>1、generation=gen。
- 真实隔离 worker：UNTRUSTED/ISOLATED 部署 `m8v_child`（uid/gid 65534、NO_NEW_PRIVS|DROP_CAPS、RLIMIT_NOFILE=48）RUNNING/ADMIT，pid 与控制、宿主均不同。
- 不同 OS 主体：`/proc/<cpid>` Uid real=0；`/proc/<wpid>` Uid all=65534 且 NoNewPrivs=1。host status control_running=1、control_process.pid=cpid、running_children≥2。
- 杀控制（SIGKILL，terminate OK）：cpid 不再存活；wpid 仍存活且 host_get_process 仍 RUNNING；status control_running=0；m8v_child 计数=1（无重复/自动重启）。
- 重启控制（restart_control，gen=0 自动分配）：新控制 pid≠旧、generation>旧；wpid 不变且 RUNNING；status control_running=1、control_restarts≥1、old_control_isolated=1；`get_control.kernel_bindings_changed=0`；worker 仍唯一。
- **范围限制**：这是 MPS-12 的进程可分离/存活者不重跑切片；不验证 recovery 集成 rebuild publish 门（M6c P06/U-REBUILD-FULL）；MPS-48 不在 M8 覆盖，仍 blocked。

### 3.6 M8-P06 静态可达 / syscall / 独立性 / 诚实边界（9/10 pass，1 failure=真实发现）

- 静态：私有 BUILD `liblvmps_v111.a` 按目标文件 nm 定义/未定义符号做对象级 BFS，入口 `lvmps_gate_invoke/admit/finish`；可达闭包 7 个对象、19 个符号；禁入可达：**clock_gettime@clock.o；pthread_mutex_lock/unlock@cell_core.o、fault_log.o**。对象级为保守过近似；间接 hook->evaluate/target 及 M4 auth 路径记为静态未知（需动态/预算）。`P06.S05` 因此 fail → 静态 strict-hot 前提不成立。
- strace syscall 复核如 §3.3；`P06.S07/S08/S09` 通过（totals 238/238/238，|delta|≤2）。
- 独立性：探针 include 仅公共 `lvmps/**`、本地 `m8v_*`、m1 独立夹具头（P03）、以及明确标注的内部 `internal/diag/perf_internal.h`（仅 P03/P04）；无实现 unit 测试/内部 auth/type 头；不读 expected.json/旧 309；runner 声明 legacy_309_counted=false、closes_any_mps_or_gate=false、budget_declared=false、mps17_pass=false。
- m8-perf 报告存在且披露 caveat（S06 pass），其自报静态发现与本独立 BFS 一致（不是计数来源）。

### 3.7 M8-P07 runner 自检（14/14 pass）

覆盖：正常 pass；timeout→fail；signal→fail；start_error→fail；expected=0→fail；checked=0→fail；checked≠passes+failures→fail；expected≠checked+blocked→fail；任意 failure→fail；blocked>0→blocked（非 pass）；pass 但 rc≠0→fail；缺 summary→error/fail；blocked 保持 blocked。

## 4 EU 与 MPS 切片（signoff-02，case 级映射）

| EU | 结果 | 依据 |
|---|---|---|
| EU1 真实 OS 隔离实际强制 | **pass** | P01 21/21 |
| EU2 不可信不可绕过/无静默降级/两轴 | **pass** | P01+P02 45/45 |
| EU3 热路径逐操作成本观测 | **fail** | P03.T09/T10（lock/clock 逐 op）+ P06.S05 静态禁入；T07 分配=0、P06.S08/S09 syscall 增量=0 通过 |
| EU4 N/10N 元域增量与边界对照 | **pass** | P03.T15/T16 + P04 全过；N=2500/10N=25000 meta=task=0；显式对照非零 |
| EU5 慢路径成本/strict-hot 语义/SLOW checker | **pass** | P03.T11–T14 全过 |
| EU6 可观测性零分配/可关闭/有界/不改判决 | **pass** | P04 14/14 + P03.T17 |
| EU7 静态可达与适用性诚实边界 | **fail** | P06.S05 禁入符号可达（真实发现）；其余 S01–S04/S06/S10 通过 |
| EU8 真实多进程分离切片 | **pass** | P05 11/11 |
| EU9 证据/依赖/自检/独立性 | **pass** | P06 除 S05 外 9/9 + P07 14/14 |

| MPS | M8 切片结果 | 口径 |
|---|---|---|
| MPS-02 | **切片 pass** | N/10N 元域增量=0、无逐 op meta/task 记录、慢路径/元事件对照非零；不覆盖完整 pause/租约/恢复场景，不判整项 |
| MPS-07 | **切片 pass** | 仅真实 OS 隔离作为资源入口栅栏证据；撤权三类生效点/到期语义不属 M8，不判整项 |
| MPS-12 | **切片 pass** | 真实控制/隔离 worker 分离、杀控制不杀 worker、重启控制不重跑 worker；完整 rebuild 集成仍 blocked（P06/U-REBUILD-FULL），不判整项 |
| MPS-17 | **不通过（观测 only）** | U9 预算/负载模型/目标硬件未声明 → 只报观测，不判通过；且 V-M8-01 strict-hot 不成立（lock/clock 逐 op、静态可达）；正面事实：fast path 堆分配 0、syscall 增量 0、socket/connect 0、慢路径分离、N/10N 元域增量 0 |
| MPS-48 | **未覆盖 / blocked** | M6c P06/U-REBUILD-FULL 未实现；M8 不关闭 |
| MPS-51 | **切片 pass** | 信任/隔离/模式两轴独立；UNTRUSTED 无隔离/非受限顶替/observed-only 等 REFUSE；不可绕过；真实隔离 |

## 5 缺陷/发现登记

| 编号 | 类型 | 内容 | 状态/建议 |
|---|---|---|---|
| V-M8-01 | 真实发现（非违约，实现未宣称通过） | 稳态 gate.invoke 逐 op pthread_mutex_lock/unlock（bounded-ticket gate 10/op，真实 type/auth 夹具 14/op）与 clock_gettime（2/op）；静态可达 pthread_mutex_lock/unlock@cell_core.o,fault_log.o、clock_gettime@clock.o。严格热路径按 D13 §14 不成立；strace 系统调用增量 0/op（clock_gettime 经 vDSO）。 | 已由独立 P03.T09/T10 与 P06.S05 复现，与 m8-perf 自报一致；MPS-17 不通过。若后续要求 strict-hot，需结构改造（去逐 op 互斥/时钟）后重验；本次不阻断隔离/观测切片。 |
| O-M8-01 | 口径 | m1 夹具 gate max_tickets=128 且墓碑不复用，限制真实 type/auth 采样（n=60 延迟，n=30 计数）；大样本用同 CellCore 上显式 FAST hook gate（有界 64 票、每 60 重建）。 | 已按分口径报告，不混称；不影响 strict-hot 结论。 |
| O-M8-02 | 口径 | `P06` 对象级可达为保守过近似；间接 hook/target 静态未知；strace 仅 gate+FAST hook 路径单实例差分。 | 报告中显式标注；M4 完整 B 路径/多线程/暂停元域未覆盖。 |

无隔离准入/不可绕过/可观测性/多进程切片实现缺陷被独立探针发现；实现 lane 自测（m8-isolation 53 PASS、m8-perf harness、lead final4 365/365 等）不计入本独立计数，仅作环境佐证。

## 6 未覆盖与限制（不冒充完成）

- **U9 预算未声明**：无目标吞吐/尾延迟/并发/内存上限/目标硬件；MPS-17 只报观测值，不判通过。
- **U-REBUILD-FULL**：M6c P06（recovery 集成 rebuild publish 门）未实现；MPS-12/48 不关闭。
- **U-META-FULL**：无元进程暂停/租约到期/恢复重验完整场景；MPS-02 仅 N/10N 增量与边界对照切片。
- **U-REVOKE**：MPS-07 三类生效点/到期/强撤权不在 M8；仅隔离事实支撑资源入口栅栏。
- **U-OS-GENERAL**：隔离事实仅本机 root WSL2 内核；未验证非 root/容器/其他内核/受限调用者场景（实现侧有 setuid nobody 的 REFUSE 自测，不计独立）；未做 user namespace 映射失败路径独立探针。
- **U-TARGET-HW**：WSL2 虚拟化共享 CPU/非独占核、TSC 校准软件睡眠；延迟仅本机观测，不代表目标硬件/生产 SLO；未锁频/未做多线程/跨 NUMA/超物理核并发。
- **U-M4-FULL**：M4 完整授权绑定（B 路径）未动态测；P03 真实 type/auth 仅 kernel default auth + base/user checker 路径；m8-perf 报告亦如此声明。
- **U-SIGNATURE/发布**：不在 M8 新范围（沿用 M6c 不验签）。
- **U-ABS-ISOLATION**：内核 0day/侧信道/共享内核攻击面不在验证范围。
- **旧证据**：旧 309、实现自测、m8-perf 自报 harness 数字不计入本独立 check；仅对可独立复算的静态禁入/锁/时钟/syscall/延迟作观测与对照。

## 7 复跑命令（可重复）

```sh
# 语法/规划（非验收；可随时）
bash tests/v111/independent/m8/scripts/syntax_check.sh
python3 tests/v111/independent/m8/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m8v-plan --run-id <new-planning-id>
# 正式 real-abi（停写+冻结后；全新 BUILD + 新 run-id，append-only）
python3 tests/v111/independent/m8/scripts/run_all.py --backend real-abi \
  --build-root /var/tmp/lv-mps-m8v-signoff \
  --run-id <new-signoff-id> \
  --freeze-sha audit/verification/v111/M8/freeze-sha-vm1.txt
```

## 8 交付物索引与声明

- 计划/oracle/依赖/模板：`acceptance-plan.md`、`oracle/O1–O3`、`dependency-registry.md`、`evidence-template.md`、`README.md`、`freeze-sha-vm1.txt`。
- 探针/夹具/runner：`tests/v111/independent/m8/{probes,scripts,config}`。
- 证据：`runs/20261219-m8v-vm1-signoff-02/`（官方）、`…-signoff-01/`（同源保留）、dry/planning 保留不删。
- 本报告与全部 M8 证据未提交；不关闭 MPS 整项/G 门；不宣称生产可用；MPS-17 不通过；MPS-12/48 不关闭。

## 9 M10.3 V-M8-01 独立复验（lead final6，2026-12-20；task-88）

### 9.1 运行与冻结

- **官方 run**：`audit/verification/v111/M8/runs/20261220-m8v-final6-signoff-01/`（env.md、result.json、summary.md、raw/*.log）。final4 的 `20261219-m8v-vm1-signoff-02` 作为历史证据保留不删。
- **BUILD**：全新 `/var/tmp/lv-mps-m8v-final6`（runner 内 `make BUILD=…/lib v111-build v111-cic v111-plugins` + 独立探针编译）。**冻结清单** `freeze-sha-final6.txt`（lead final6，25 项：liblvmps_v111.a=85f461b0…18a3、libcic.a=360eb27c…aa83、23 kplug）；`freeze comparison: checked=25 all_match=True mismatches=0`。
- **树**：HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`，`dirty=False`，tree_hash `e3b0c44298fc1c14`（clean 树即空 status||diff 的 SHA-256）；signoff 时仅 verification 写。
- **lead 批准的新口径**（O4）：动态稳态 `gate.invoke` 无 pthread_mutex_lock/unlock、无堆分配、无内核 syscall；`clock_gettime ≤1/admission`（commit 处唯一真实取时，vDSO，strace 增量 0），time/gettimeofday 仍为 0；静态 gate_invoke/admit/finish 三根无 lock/blocking/allocator/syscall/file/socket/dlopen，允许 `clock_gettime` 与失败分支 `lvmps_fault_emit`；auth 两根 `auth_hook_evaluate`/`lvmps_auth_model_hook_eval_locked` 仍 lock/clock/fault，仅登记，不判 gate 根失败。

### 9.2 探针结果（final6 signoff-01）

| 探针 | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M8-P01 | pass | 21 | 21 | 21 | 0 | 0 |
| M8-P02 | pass | 24 | 24 | 24 | 0 | 0 |
| M8-P03 | pass | 19 | 19 | 19 | 0 | 0 |
| M8-P04 | pass | 14 | 14 | 14 | 0 | 0 |
| M8-P05 | pass | 11 | 11 | 11 | 0 | 0 |
| M8-P06 | pass | 10 | 10 | 10 | 0 | 0 |
| M8-P07 | pass | 14 | 14 | 14 | 0 | 0 |
| **合计** |  | **113** | **113** | **113** | **0** | **0** |

`all_pass=true`、`all_executed=true`、`build_ok=true`、`acceptance=true`；`budget_declared=false`、`mps17_pass=false`、`closes_any_mps_or_gate=false`、`legacy_309_counted=false`。EU1–EU9 全 pass（case 级映射）。MPS 切片：MPS-02/07/12/51 pass；MPS-17 `observations_only (budget undeclared: U9; not pass)`；MPS-48 `not_executed`（M6c P06/U-REBUILD-FULL）。

### 9.3 动态观测（final6，独立拦截器 + strace）

| 项目 | 观测 |
|---|---|
| gate+FAST hook 有界票表（每 60 op 重建 64 票；1000 ops 计数） | malloc/calloc/realloc/free/aligned=0；**mutex_lock=0、mutex_unlock=0**（final4 为 10000/10000）；**clock_gettime=1000（1/op）**（final4 为 2/op）；time/gettimeofday=0；socket/connect=0 |
| 真实 type/auth 夹具（30 ops 计数） | malloc/calloc/realloc/free=0；**mutex_lock=0、mutex_unlock=0**（final4 为 420/420）；**clock_gettime=30（1/op）**（final4 为 60）；time/gettimeofday=0；socket/connect=0 |
| strace `ops 0/2000/20000`（P06） | 总 syscall **239 / 239 / 239**，delta 0、per-op 0.000000；rc 0/0/0 ⇒ clock_gettime 走 vDSO，无逐 op 内核系统调用 |
| N=2500 → 10N=25000（固定拓扑/V） | 全部 LV_OK；admits 2500/25000；**meta_events 0/0、task_records 0/0**；socket/connect 0/0；显式 note 对照非零 |
| 真实 type/auth 夹具延迟（n=60，warmup 30，小样本） | p50 **1685.1 ns**，p95 2098.1 ns，max 16540.4 ns |
| gate+FAST hook 有界票表延迟（n=10000，warmup 500，带拦截器未 arm） | p50 **744.4 ns**，p95 893.4 ns，p99 1076.1 ns，p99.9 43872.7 ns，max 1198019.4 ns |
| 无拦截器干净二进制（`m8v_p03_clean latency`，-DM8V_NO_OBS） | n=10000，ok=10000/bad=0；p50 **814.5 ns**，p95 919.9 ns，p99 1053.7 ns，p99.9 31263.8 ns，max 2156048.8 ns |
| 慢 hook（120us sleep，n=64） | 64/64 OK；slow_hook_calls=64；slow p50 296650.2 ns、p95 1207678.4 ns、max 3324514.0 ns（本 run 与其他 M10 验证并行，噪声大；仅作同 run 慢/快分离观测） |
| STRICT_HOT/SLOW checker 等其余 17 项 P03 checks | 全 pass（T01–T08、T11–T17；T09/T10 按新口径 pass） |

**延迟口径说明**：final6 signoff 时多个 M10 verification lane 并行运行，绝对延迟（尤其 max/p99.9）含明显调度噪声；例如干净二进制 p50 814.5ns 反而高于带拦截器未 arm 的 744.4ns，说明本次绝对分位不可与 final4 idle 的 350–412ns 直接比较。只报告本 run 观测，不据此声称目标硬件/SLO；MPS-17 仍因 U9 预算未声明不判通过。

### 9.4 静态可达（P06，final6）

- gate 三根（lvmps_gate_invoke/admit/finish）对象级 BFS：**forbidden=[]**（final4 为 clock_gettime + pthread_mutex_lock/unlock）；allowed=`clock_gettime@clock.o`、`lvmps_clock_mono@cell_core.o;fault_log.o`、`lvmps_fault_emit@gate.o`；7 对象/19 符号，间接 hook->evaluate/target 仍静态未知（由动态观测补充）。
- auth 两根（`auth_hook_evaluate`/`lvmps_auth_model_hook_eval_locked`）**仅登记**：forbidden=`calloc@auth_model.o;auth_service.o`、`free@auth_model.o;auth_service.o`、`pthread_mutex_lock@auth_model.o;auth_model_bind.o`、`pthread_mutex_unlock@auth_model.o;auth_model_bind.o`；allowed=clock_gettime/lvmps_clock_mono/lvmps_fault_emit。M4 完整 B/控制面未在 task-73 写区，不宣称其严格热路径。

### 9.5 V-M8-01 关闭与残余

- **关闭（按 lead 批准的新口径）**：gate.invoke/admit/finish 稳态无 per-op mutex（10000→0）、无堆分配、无内核 syscall；clock_gettime 2→1/admission（commit 真实取时，vDSO）；gate 三根静态禁入为空。最终 7 探针 113/113 pass。
- **残余/不宣称**：① M4 完整 B/auth 控制面根部仍 lock/clock/fault（`lvmps_auth_model_has_b` 仅在 b_ever_used==0 快路径无锁）；不声明完整 M4 B/用户 provider 路径严格热路径。② `clock_gettime` 仍为 1/admission，非零；lead 批准其经 vDSO 可接受。③ ticket 墓碑保留（见 §9.7）。④ U9 预算未声明，MPS-17 不通过；MPS-12/48 不关闭；未做多线程/1,2,4,8 线程延迟、NUMA、TSan。

### 9.6 adv_m1_constraint_concurrent_reinstall 基线 vs 当前（独立复核）

- 方法：同机 A/B 交替运行测试二进制；基线=lead final4（task-73 前），当前=m10-hotpath BUILD；再在 12 个 CPU 忙循环负载下交替 20 对；逐条检查失败断言。原始日志存 `audit/verification/v111/M8/reverify-m10/`（`m10v-adv-ab.log`、`m10v-adv-base30.log`、`m10v-adv-load.log`）。

| 条件 | 基线失败 | 当前失败 | 失败断言 |
|---|---|---|---|
| 无额外负载，30 对交替 | 0/30 | 4/30 | 全部仅 `allowed_never_under_deny_and_denied_observed`（denied=0） |
| 12 忙循环负载，20 对交替 | 5/20 | 13/20 | 全部仅 `allowed_never_under_deny_and_denied_observed`（denied=0） |
| 另：base-build（git HEAD）30 次无负载 | 0/30 | — | — |

- 所有失败输出中 `no_bad_outcomes`、`all_attempts_classified`、`stats_reconcile`、`fault_facts_reconcile`、`stop_clean` 均 PASS；仅“同一次 run 需同时观测到 allow 与 deny”的覆盖性/liveness 断言失败（如 `ok=80 denied=0 stale=520 writes=877`）。
- **判定**：不是语义/统计回归，而是测试的亚微秒竞态窗口覆盖性 flake；无锁化后 worker/writer 更快、run 更短，更易只观测到 allow 视图。基线在负载下同样失败（5/20），支持同一根因。建议测试 owner 将该用例改为多次运行汇总或放宽为“合法结果集合+至少一种结果”，不要以单次 run 必须命中 deny 窗口为 pass 条件。报告自述基线 3/30 在本次 idle 30 次未复现（0/30），负载下 5/20 复现同类失败。

### 9.7 ticket 墓碑保留设计评估（O4.3）

- 冻结头 `gate.h` 语义要求同 ticket 同 report 重复 finish 幂等 OK、不同 report 冲突；回收/复用墓碑会使旧 ticket 的重复 finish 变成 E_STALE_HANDLE 或误判冲突 ⇒ 在冻结 ABI 下不可回收，**保留墓碑是正确选择**。
- task-73 把票槽改为 `ticket_id-1` 直接映射，消除 admit/finish 的 O(max_tickets) 线性扫描与逐 op 互斥；但 `max_tickets` 仍是 gate 生命周期总准入上限（outstanding + tombstones），耗尽后 E_POOL_FULL，无 id 回绕/槽别名。属已知容量边界，非回归；长稳/无限稳态部署需按生命周期重建 gate，或未来提案引入带代数/墓碑摘要的有界回收协议。

### 9.8 final6 新增/保留证据与复跑

- 新增：`runs/20261220-m8v-final6-signoff-01/`、`freeze-sha-final6.txt`、`oracle/O4-m10-hotpath-reverification.md`、`reverify-m10/*.log`；更新 P03.T10/P06 判据与 auth 根登记（探针源已写入 tests 树）。
- 复跑：`python3 tests/v111/independent/m8/scripts/run_all.py --backend real-abi --build-root <fresh-BUILD-root> --run-id <new-id> --freeze-sha audit/verification/v111/M8/freeze-sha-final6.txt`。
- 声明：只读冻结树 signoff；未改实现/公共头/脚本/旧树/external/D13；未提交（最终提交由 lead 审批执行）；final4 run 保留不删；MPS-17 不通过（U9）、MPS-12/48 不关闭；不关闭任何 MPS 整项/G 门；不宣称生产可用。

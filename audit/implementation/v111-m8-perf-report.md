# M8.B 热路径预算、N/10N 观测与性能测量报告

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 任务 | M8.B（task-68） |
| 范围 | 可选热路径 diag 观测面、真实 gate/type/auth fast path 基准、N/10N 元域增量、分配/锁/时钟/系统调用观测、慢路径成本与统计、静态可达性、内存归属计数 |
| 设计权威 | D13 v1.11 第 14 章、P-013 D3、MPS-02/MPS-17 验收口径、T5 验证方案（U9） |
| 结论 | **已实现并实测；不宣称严格热路径，不宣称 MPS-17/MPS-02 整项通过**。实测零堆分配、零系统调用斜率、零 meta/任务记录增量；但冻结 gate 每 op 有 mutex 加解锁与 2 次 clock_gettime，静态可达含禁入符号及未解析间接调用，且 ticket 墓碑只增不复用。 |
| 复跑 run | tests/v111/perf/results/20261219-m8b-vm2/（git HEAD e1f1a39 dirty；工作树状态哈希见 env） |
| 旧 run | 首跑 vm1 因 harness 的 admit/reject 观测计数缺陷作废并已移除；结果目录只保留修正后的 vm2，无陈旧数据混入 |

## 1. 交付物

- 内部诊断头：src/v111/internal/diag/perf_internal.h（仅内部，未改公共头）。
- 实现：src/v111/kernel/diag/perf_diag.c（被现有 src/v111/**.c 自动发现编入 liblvmps_v111.a）；src/v111/kernel/diag/README.md 已更新。
- 基准：tests/v111/perf/m8_perf_bench.c、m8_perf_obs.c、build_perf.sh、run_perf.py、m8_static_reach.py、README.md。
- 观测结果：tests/v111/perf/results/20261219-m8b-vm2/（summary.json、raw.jsonl、commands.json、static-reach.json、4 个 strace 文件、invariant-check.json）。
- 独立复算脚本：tests/v111/independent/m8/perf/m8_perf_invariant_check.py + README.md。
- 本报告：audit/implementation/v111-m8-perf-report.md。

未修改：include/lvmps/**、Makefile、scripts/**、tests/v111/harness/**、旧树、external/、D13、任何既有 gate/type/auth 源文件。未提交。

## 2. 诊断面实现（perf_diag）

API（全部在内部头，符号前缀 lvmps_perf_）：

- 开关：lvmps_perf_configure(flags, budget)，flags 为 LVMPS_PERF_FLAG_COUNTERS=1、LVMPS_PERF_FLAG_TRACE=2；**默认 flags=0**。lvmps_perf_flags()/counter_enabled()/trace_enabled() 只读；无 env 解析、无 getenv。可选编译期关闭宏 LVMPS_PERF_DIAG_ENABLE（默认 1）；本次运行验证的是运行期关闭（默认）与开启两条路径。
- 计数 note（均 lock-free relaxed/acquire atomics，固定静态存储，零堆/零阻塞/零 syscall）：note_admit、note_reject、note_fast_hook、note_slow(elapsed_ns)、note_meta(n)、note_task_record(n)、note_alloc(bytes)、note_syscall(n)、note_lock(n)、note_clock(n)。
- 追踪：lvmps_perf_trace(kind, detail, value)，64 槽有界环、每槽序列号（奇数写忙、偶数有效）；满后保留最新 64 条，trace_events/trace_dropped/trace_count 可查。追踪单独开关。
- 快照：lvmps_perf_snapshot(lvmps_perf_snapshot_t *out)（注意 typedef 为 lvmps_perf_snapshot_t，避免与函数同名；函数名仍为 lvmps_perf_snapshot）；固定结构，无分配。lvmps_perf_reset() 清计数与环。
- 预算：lvmps_perf_budget{struct_size, reserved, max_alloc_calls, max_alloc_bytes, max_syscalls, max_lock_calls, max_clock_calls, max_meta_events, max_task_records, max_slow_calls}；UINT64_MAX=不限。lvmps_perf_budget_set/get；lvmps_perf_budget_check(snapshot, budget, &violations) 返回位图（ALLOC_CALLS=1, ALLOC_BYTES=2, SYSCALLS=4, LOCKS=8, CLOCKS=16, META=32, TASK_RECORDS=64, SLOW=128）；只读，不改变任何判决/票据/授权/类型结果。
- 接线边界：**冻结热路径源文件未改**，所以 diag 的 note 调用点由外部观测面产生：观察二进制包装器在 armed 窗口内调用 note_alloc/lock/clock/slow；真实用户 fast checker 回调调用 note_fast_hook；harness 在每次真实 gate 结果后调用 note_admit/note_reject；slow hook 调用 note_slow。后续热路径所有者可在不改语义的前提下直接在 gate/type/auth 内加 note 调用。当前 diag 在本切片中已被真实使用并有控制对照，不是空桩。

## 3. 环境与方法

- 环境：WSL2 Ubuntu，Linux 6.18.33.2-microsoft-standard-WSL2 x86_64，glibc 2.35；CPU 12th Gen Intel(R) Core(TM) i5-12450H，12 逻辑核；内存 7,991,956 kB；GCC 11.4.0；Python 3.10.12。
- 构建：make -j8 BUILD=/var/tmp/lv-mps-m8b v111-plugins v111（v111-check：contract 172/172、52 公共头独立编译通过），随后 bash tests/v111/perf/build_perf.sh /var/tmp/lv-mps-m8b。库为 -O2 -g；二进制 SHA-256：lat=6d16d55e4e9217af103d8b372d2533f76fee442be7d3b9c7dcbaf9cb47ff3593，obs=6d72e2ec62a0d7424a62fa7fdbc403e3cb49dab8ccbbaa6df4a514b99ceaea4d。
- 真实组件：宿主固定点（arena/handle/clock/judge）、CellCore、fault log、gate、type 插件 + base checkers/types + 真实 CIC decider/judge、kernel_auth 服务（显式 kernel_default 绑定）与真实用户 fast checker（经冻结公共 ops 注册）。未使用桩或模拟判决。
- 基线（空回调）：gate_only（gate.invoke + 空 target，无 hook）；gate_type 加真实类型 CHECK fast 路径；gate_auth 加 AUTH fast 路径；gate_type_auth 两者叠加。所有请求含每次 op 的 lvmps_gate_op_id() 调用（真实调用方式，包含其锁）。
- 延迟方法：无 interposition 的 m8_perf_bench_lat；每 op 在真实公共调用外用 clock_gettime(CLOCK_MONOTONIC) 取前后时刻，记录单次原始样本（不取平均替代尾延迟），qsort 后按最近秩算 P50/P90/P95/P99/P99.9/max/mean；样本量与 iters x repeats 一致。计时本身开销用 timer_overhead 单独测（p50 16 ns、p99 17 ns），**报告值为未扣除计时开销的原始端到端值**。每批 64 次真实准入，批次间重建真实实例；批次 setup/teardown 不计入样本，也不计入观察计数。
- 观察方法：m8_perf_bench_obs 用 -Wl,--wrap 拦截 malloc/calloc/realloc/free/aligned_alloc/posix_memalign/strdup/strndup/clock_gettime/pthread_mutex_lock/pthread_mutex_unlock；仅 armed 窗口内计数（窗口内无 harness 自身的计时/打印/分配）。延迟与观察分开跑；观察二进制的时间不当作延迟证据。free 次数、>2us 的锁获取次数/耗时由局部计数器汇总。
- 批模型（必须声明的负载条件）：冻结 lvmps_gate_finish 把 ticket 槽置为永久墓碑(state=2)，admit 只找 state==0，从不复用墓碑；因此 max_tickets 是该 gate 实例**生命周期总准入数**上限，且 admit 对 ticket 的扫描随已用槽位线性增长。为了让“稳态”有界，主测量每个实例 max_tickets=64、最多执行 64 次准入；延迟统计因此是“每实例寿命 64 次准入的有界稳态”（第 1 次到第 64 次均匀覆盖）。单实例长跑不在主延迟表内；该发现是实测前从源码确认并在观察运行中验证（64 次后第 65 次会 E_POOL_FULL）。初始化/重建/回收成本未计入热路径数字。
- N/10N：观察运行 N=1024 次 op、10N=10240 次 op，同批模型/同拓扑；syscall 证据用 mini 场景单实例 batch（--batch-ops 20000，N=1024 / 10N=10240，单实例 measured batch 1 个，warmup 固定 2 个实例，故总 syscall 差只可能来自热路径）。D13 的“暂停元域消费”实验未独立实现；本切片的 gate/type/auth 热路径没有 meta 域调用，观测到的 meta 增量为 0，另有控制对照证明计数口有响应（见 §6）。N 为业务门调用数，变更数 V 在批内固定；change_rebind 单独测真实变更路径成本。
- 复跑命令：
  - python3 tests/v111/perf/run_perf.py --build /var/tmp/lv-mps-m8b --run-id <id>
  - python3 tests/v111/independent/m8/perf/m8_perf_invariant_check.py tests/v111/perf/results/20261219-m8b-vm2
  - 静态审计：python3 tests/v111/perf/m8_static_reach.py /var/tmp/lv-mps-m8b/v111/liblvmps_v111.a --summary。

## 4. 延迟分位（2026-12-19，vm2；单位 ns；含每样本 2 次计时调用开销）

| 场景 | samples | P50 | P90 | P95 | P99 | P99.9 | max | mean |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| timer_overhead | 16384 | 16 | 16 | 17 | 17 | 17 | 54 | 15.7 |
| gate_only | 16384 | 300 | 320 | 328 | 349 | 610 | 38763 | 306.6 |
| gate_type | 8192 | 504 | 553 | 594 | 781 | 2217 | 29860 | 526.75 |
| gate_auth | 16384 | 403 | 439 | 466 | 600 | 1564 | 58282 | 419.86 |
| gate_type_auth | 8192 | 623 | 677 | 740 | 1207 | 10099 | 50422 | 672.71 |
| auth_missing（拒绝） | 2048 | 344 | 369 | 393 | 936 | 1920 | 2125 | 363.55 |
| slow（100us sleep + 分配） | 512 | 161413 | 208157 | 242929 | 311058 | 389884 | 389884 | 174492.56 |
| strict_hot_slow（拒绝前不调用 slow hook） | 4096 | 166 | 173 | 180 | 190 | 223 | 385 | 167.31 |
| change_rebind（一次真实 bind+set_versions） | 8192 | 124 | 134 | 144 | 363 | 567 | 64910 | 140.90 |

说明：WSL 共享主机上尾部样本受调度/抢占影响明显（如 gate_only max 38.8us），max 不应当作机制上界；重复 run（vm1 被计数修正前的同一代码路径）P50 相对本次波动约数个百分点到十几个百分点（例如 gate_only 310 vs 300、gate_type_auth 674 vs 623），因此只报告本 run 的观测值，不把差异解释为实现变化。所有样本 ok_ops==ops、failed_ops==0；strict_hot_slow 的 target_calls=0，gate_stats.slow_hook_calls=0；slow 场景 slow_hook_calls=ops。

## 5. 预算对照（严格热路径零目标 B0）

D13 第 14 章没有给出统一数值化部署预算，T5 的 U9（负载模型/性能预算/目标硬件）仍未声明；因此下表把“稳态机制热路径”的文字约束落为**严格零目标 B0**：分配调用 0、分配字节 0、系统调用 0、锁调用 0、时钟调用 0、meta 事件 0、逐任务记录 0、slow 调用 0；同时报告观测值，不把观测当“满足预算”。所有观察行的 match_budget_violations=0（用快照自身值构造的预算反算，证明检查器自洽）；zero_budget_violations 按 B0 独立重算一致（invariant-check 320 checks / 0 failures）。

| 场景（N=1024 与 10N=10240 结果相同，均为每 op） | alloc calls | alloc bytes | lock calls | clock calls | syscall 斜率 | meta 事件 | task record | slow calls | B0 违例位 | 结论 |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|
| gate_only | 0 | 0 | 22 | 2 | 0（strace） | 0 | 0 | 0 | 24 (0x18 LOCKS+CLOCKS) | 不满足 B0；分配/syscall/meta 零 |
| gate_type | 0 | 0 | 22 | 2 | 未单测 | 0 | 0 | 0 | 24 | 同上；fast_hooks=1/op |
| gate_auth | 0 | 0 | 24 | 2 | 0（strace） | 0 | 0 | 0 | 24 | auth fast 路径多 2 次 lock/op |
| gate_type_auth | 0 | 0 | 24 | 2 | 未单测 | 0 | 0 | 0 | 24 | fast_hooks=1/op；类型不增加锁 |
| auth_missing（拒绝） | 0 | 0 | 16 | 2 | 未单测 | 0 | 0 | 0 | 24 | admits=0, rejects=ops；fault 记录零分配 |
| slow（正对照） | 1 | 64 | 24 | 4 | 未单测 | 0 | 0 | 1 | 155 (0x9B) | 观察器捕获到每 op 1 次 64B 分配和 slow 计数 |
| strict_hot_slow（拒绝） | 0 | 0 | 14 | 2 | 未单测 | 0 | 0 | 0 | 24 | 拒绝先于 slow hook；slow_hook_calls=0 |
| change_rebind（非准入） | 0 | 0 | 8 | 0 | 未单测 | 0 | 0 | 0 | 8 (LOCKS) | binds/set_versions 变更路径，不计入 admits/rejects |
| timer_overhead | 0 | 0 | 0 | 0 | 未单测 | 0 | 0 | 0 | 0 | 纯计时输入 |

- 每 op 22 次 lock/unlock（gate_only）包含 lvmps_gate_op_id() 的 2 次；gate_invoke 内及 cell/handle/fault 路径合计 20 次。auth 的 M1 显式绑定 fast 路径再 +2 次（24），动态 clock 仍为 2 次/op（均来自 gate 的 lvmps_clock_mono；clock_gettime 在本次 WSL 走 vDSO，strace 未出现新增系统调用）。static 图里 auth 可达 clock/lock/fault，包含未走到的 M4 完整绑定分支；M4 完整 B 路径未在本基准中动态测量（M1 显式 kernel_default 绑定才测了快路径）。
- syscall：strace -c -f 的总调用数在单实例 N=1024 与 10N=10240 均为 gate_only 88/88、gate_auth 96/96（各含固定启动/收尾，errors=2 相同），即新增 9216 次热路径 op 的 syscall 斜率=0。该结论只覆盖这两个单实例场景；gate_type/gate_type_auth 因 m1ty 宿主固定 max_tickets=64 未做单实例 strace，只做了分位与观察；其静态图没有 syscall/IO 外部调用（clock_gettime 被 gate 使用）。diag 的 syscalls 计数口本次未被喂数（恒 0），不作为 syscall 证据。
- meta/task record：所有场景 N=10N 观测增量均为 0；控制 meta 与 trace 见 §6。若把 B0 的 meta 位算入，控制 meta=7 时违例位为 56=0x38（LOCKS+CLOCKS+META），慢路径为 155=0x9B（另含 ALLOC_CALLS/ALLOC_BYTES/SLOW），均与独立重算一致。
- 锁获取时间 / 等待：arm 窗口内每次 lock 用真实 clock_gettime 计时；单线程无竞争，>2us 的锁定获取次数为 0–5 次/1024–10240 op（调度抢占噪声；最大单次获取时延可达 ~125us 的个别样本）；没有多线程竞争测量，因此不能给出锁等待上界或“无阻塞”强结论；从代码与调用计数看每 op 必经可阻塞 mutex。

## 6. N/10N 元域增量与可观测性控制

观察运行（N=1024 / 10N=10240，每 op 值；原始计数可整除为 10 倍）：

| 场景 | alloc N→10N | lock N→10N | clock N→10N | meta N→10N | task record N→10N | slow N→10N | admits/rejects(10N) |
|---|---:|---:|---:|---:|---:|---:|---|
| gate_only | 0→0 | 22528→225280 | 2048→20480 | 0→0 | 0→0 | 0→0 | 10240/0 |
| gate_type | 0→0 | 22528→225280 | 2048→20480 | 0→0 | 0→0 | 0→0 | 10240/0 |
| gate_auth | 0→0 | 24576→245760 | 2048→20480 | 0→0 | 0→0 | 0→0 | 10240/0 |
| gate_type_auth | 0→0 | 24576→245760 | 2048→20480 | 0→0 | 0→0 | 0→0 | 10240/0 |
| auth_missing | 0→0 | 16384→163840 | 2048→20480 | 0→0 | 0→0 | 0→0 | 0/10240 |
| slow | 1024→10240 | 24576→245760 | 4096→40960 | 0→0 | 0→0 | 1024→10240 | 10240/0 |
| strict_hot_slow | 0→0 | 14336→143360 | 2048→20480 | 0→0 | 0→0 | 0→0 | 0/10240 |
| change_rebind | 0→0 | 8192→81920 | 0→0 | 0→0 | 0→0 | 0→0 | 0/0 |

- 所有协议计数严格随 N→10N 放大 10 倍；meta_events 与 task_records 增量为 0。**注意**：这证明该切片 gate/type/auth 热路径内没有逐任务 meta 调用/记录，不等于完整 MPS-02 的暂停元域消费者后仍可稳态、期限后拒绝等端到端验收；那需要元域消费者与期限实验（未在本任务内做）。
- 正对照（证明观测器不是恒零）：gate_type_auth 观察结束时调用 lvmps_perf_note_meta(7) 一次 → meta_events=7，zero_budget 违例位 56（原 24 + META 32），match=0。trace 控制：100 次 op、trace_events=100、trace_count=64、trace_dropped=36、meta_events=3、alloc_calls=0、违例位 56；match=0。slow 控制：每 op 1 次 malloc(64)+free，alloc_calls/free 与 slow_calls 均精确等于 ops，slow_ns 累计 1,767,068,595 ns（10N）/176,313,914 ns（N），slow_max 571727/425809 ns（10N/N）。
- 诊断关闭路径：延迟二进制保持 diag flags=0，运行后快照 admits/fast_hooks/alloc/slow/meta/trace 全为 0（diag_disabled_snapshot），且延迟/flags 不被观测改变；与观察二进制的对应计数非零形成对照。关闭时 note 函数只读一次 relaxed flag 后返回。

## 7. 慢路径成本与统计

- slow 场景通过真实 gate.add_hook 注册 LV_HOOK_PATH_SLOW 的 CHECK hook：每次 malloc(64)+写+free、nanosleep(100us)，并用两次 clock_gettime 计时后调用 lvmps_perf_note_slow(elapsed)。观测：slow_calls=ops、gate_stats.slow_hook_calls=ops、alloc_calls=ops、alloc_bytes=64*ops、clock_calls=4/op（gate 2 + hook 计时 2）、slow_ns 累计约 1.767 s / 0.176 s（10N/N）、slow_max 571727 ns（约 572us）。延迟 P50 161413 ns（约为 gate_type_auth P50 623 ns 的 259 倍、gate_only 300 ns 的 538 倍），P99 311058 ns；平均值 174492 ns 不能替代尾延迟，本报告按分位列示，不把 slow 成本藏在平均值里。
- strict_hot_slow：同一 SLOW hook 注册，但 gate flags 含 LV_GATE_FLAG_STRICT_HOT；观测 slow_calls=0、gate_stats.slow_hook_calls=0、target_calls=0、admits=0、rejects=ops，返回 E_NOT_READY / SLOW_PATH_DISALLOWED；延迟 P50 166 ns、P99 190 ns。说明 STRICT_HOT 在调用任何 hook 前失败关闭，gate.stats 与 diag 都未记录 slow 调用。
- 统计边界：慢路径成本目前由调用方/hook 外部计时后喂入 note_slow；冻结的 gate 未在 hot 源内嵌 note，slow_hook_calls 仍可用公共 gate_stats 读到。没有把慢路径算进快速路径预算冒充通过。

## 8. 静态可达性（m8_static_reach.py，对 liblvmps_v111.a 全部 .o 做 objdump -dr 直接调用图）

入口根与结果：

| 根 | 可达函数数 | 间接调用点数 | 直接可达的禁入符号 | 其他外部符号 |
|---|---:|---:|---|---|
| lvmps_gate_invoke | 22 | 2 | lock: pthread_mutex_lock/unlock；clock: clock_gettime；fault_or_meta: lvmps_fault_emit | __stack_chk_fail, getpid, memcpy |
| lvmps_gate_admit | 20 | 1 | 同上 | 同上 |
| lvmps_gate_finish | 10 | 0 | 同上 | 同上 |
| ts_type_check_evaluate | 3 | 1 | 无 | __stack_chk_fail, strcmp |
| auth_hook_evaluate | 46 | 3 | lock；clock；fault_or_meta | __stack_chk_fail, getpid, memcmp, memcpy, strlen |
| lvmps_auth_model_hook_eval_locked | 43 | 3 | lock；clock；fault_or_meta | 同上 |

- 汇总违例：lock(pthread_mutex_lock/unlock)、clock(clock_gettime)、fault_or_meta(lvmps_fault_emit) 直接可达；间接调用点 10 个；脚本判定 NOT strict-hot（静态判据）。
- gate 根的 fault_emit 位于拒绝分支（gate_reject）；getpid 来自首次 lvmps_boot_generation() 初始化（静态可达、稳态不每 op 调用；与 strace 斜率 0 一致）。lvmps_arena_alloc 不在热路径可达集合内（无直接堆分配器/arena 分配）。
- ts_type_check_evaluate 没有禁入直接符号，只有 1 个间接调用（checker ops->check）——静态不可解析，按 D13 14.1 记 UNKNOWN；动态上真实 fast checker 计数与分配/锁/系统调用观测见前表。
- 间接调用点包含 gate 的 hook->evaluate 与 target 回调、type 的 checker->check、auth hook 的 M4 provider 调用等；静态图无法把 gate 与 type/auth hook 串起来，因此我们分别以 6 个根列出，且不把“静态不可解析”写成“不可达”。

## 9. 内存归属与分配计数

- 每 op 热路径堆分配：gate_only/gate_type/gate_auth/gate_type_auth/auth_missing/slow 之外的拒绝/变更路径均为 0 次、0 字节（观察窗口内 malloc/calloc/realloc/aligned_alloc/posix_memalign/strdup/strndup 全部包装并计数）。slow 正对照：1 次 malloc(64)/op、alloc_bytes=64*ops、free=ops；change_rebind 0 次。说明被观察的 lv-MPS gate/type/auth 的准入、检查、授权、拒绝（fault log 追加）与 bind/set_versions 变更路径在稳态下均不申请堆内存，分配归因为 0（每调用生命周期无堆分配）；slow hook 的分配被正确归属到 slow 路径。
- 实例寿命内存：gate/type/auth 状态由调用方主机构造，gate 的 tickets/hooks/versions、fault log 记录与 evidence、CellCore 等来自 arena 预分配；本基准每批 mini 主机的 arena 约 8MB + fault 容量*400B + max_tickets*512B，type 宿主 m1ty arena 8MB（每批重建）。这些实例构造发生在观察窗口之外，未计入上面的每 op 分配；初始化/批次重建成本未测，是残余。没有使用 per-call arena 的分配统计，因为该切片 gate/type/auth 不用 per-call arena（由每 op 分配=0 佐证）。
- 进程 RSS（仅参考，不作每 op 归属）：观察运行 rss_before 约 2.9–3.0MB；gate_only 单实例 10N 后约 8.5MB（arena+ticket 表）；gate_type_auth 观察运行批重建导致 glibc 保留 8MB/批 arena，rss_after 约 74MB（10N 批数 160；这是 harness 实例批重建的进程级表现，不是单次调用内存占用）。因此本报告不以 RSS 差值宣称每 op 内存；内存结论以上述分配计数为准。

## 10. 关键发现与残余（不得隐去）

1. **不是严格热路径**：冻结 gate 每条 op（含 op_id）有 22 次 pthread_mutex_lock/unlock 调用（auth 为 24），2 次 clock_gettime；静态可达含 lock/clock/fault_emit 与 10 个间接调用点；因此不能声称“无阻塞/无系统调用（库调用）/无锁”。clock_gettime 在此 WSL 为 vDSO（strace 0 斜率），但 D13 明确把取时路径纳入检查，不能假定所有平台每次读取时钟都无需系统调用。慢路径/拒绝路径的 fault_emit 也可达（拒绝路径 + 无分配）。
2. **ticket 墓碑导致容量与扫描增长**：lvmps_gate_finish 置 state=2 且不复用，admit 只扫 state==0，max_tickets 是生命周期总准入数；扫描 0..used 线性增长。这限制长期运行的单实例热路径并改变延迟分布；属冻结语义，本任务未改。建议 lead/M9 将其作为设计缺口评估（或在后续提案中明确回收/分片策略），本报告不宣称单实例无限稳态。
3. **auth M1 fast 路径**：每 op +2 次 lock（24 vs 22），无分配、无额外 clock、无 syscall（strace 96/96 斜率 0）。静态 auth_hook_evaluate 可达 M4 完整绑定分支的 lock/clock/fault，但本次未动态测量 M4 完整 B 路径；M4 路径成本不能由本报告外推。
4. **N/10N 口径**：N=1024、10N=10240 下 meta/task record 增量为 0，正对照 note_meta(7)/trace 控制有效；但没有独立运行“暂停元域消费者直到本地有效期之前/之后”和期限过期拒绝实验（属 MPS-02 完整验收），也没有固定业务量提高变更频率的系统实验；change_rebind 仅测了单次真实变更路径成本（P50 124 ns、8 次 lock/op、0 分配、0 clock）。因此不宣称 MPS-02 通过。
5. **未覆盖**：仅有单线程（1 线程）测量，未做 D13 14 要求的 1/2/4/8/超物理核、同槽竞争/不同槽并行、元域 CPU、队列增量、失败率；未做多进程/隔离部署下的性能；未测 m1ty 宿主外的完整 Stage-0 kplug .so 装载路径（基准直接调用真实服务初始化函数，与 m1ty 单测同一 host 方式）；未测切换部署预算阈值/目标硬件（U9）；未测 per-instance setup 分配计数；fault log 容量在严格拒绝场景每批 256（64 次拒绝足够，未触发满日志分支）；没有做 P99.9 以上的长期尾延迟稳定性统计。
6. **测量误差来源**：WSL 共享调度、频率变化与计时开销；P99.9/max 受抢占影响；两次 run 的 P50 有波动；观察二进制的 wrap 会增加观察运行开销，故未将其 wall 时间用作延迟；计时调用包装计数已单独验证（gate 2 clock/op、slow 4 clock/op）。

## 11. 复跑与验证结果

- 完整 run：run_id=20261219-m8b-vm2，all_ok=true；延迟 9 场景共 80,384 个原始样本（16384+8192+16384+8192+2048+512+4096+8192+16384）；观察 10 组（含 2 个 single 组）× N/10N 全部 ok_ops==ops、failed_ops=0；trace/meta 控制通过；strace 4 份；静态审计与 invariant-check（320 checks / 0 failures）通过。
- 复算脚本位置与结果：tests/v111/perf/results/20261219-m8b-vm2/invariant-check.json（checks=320, failures=[], ok=true）。
- v111 回归：见本报告末尾的回归记录（由本次任务在 /var/tmp/lv-mps-m8b 下运行）；本任务改动仅为新增 diag 文件、perf harness/results 与报告，不触碰公共头/既有热路径源码。

## 12. 结论

- **完成（已实现、已实测、可复跑）**：可选/默认关闭的 lock-free 零分配 diag 观测面；真实 gate/type/auth fast path 基准（空回调、gate、gate+type、gate+auth、gate+type+auth、拒绝、slow、strict-hot、change、timer）；N/10N 元域增量对照；分配/锁/时钟计数与 strace 系统调用证据；慢路径成本与统计；静态可达图；内存归因计数；可复跑脚本与独立复算脚本。
- **不宣称**：严格热路径、MPS-17 整项通过、MPS-02 整项通过、任何部署预算达标、生产可用、多线程/多进程性能或目标硬件性能。严格热路径的分配/syscall/meta 项在本切片观测为 0，但 lock/clock 项明确不满足 B0，且静态存在禁入符号与不可解析间接调用，故整体判为“未满足严格热路径预算”，需设计/实现变更后再验收。


## 13. 回归记录

- 命令：make -j8 BUILD=/var/tmp/lv-mps-m8b v111-test（2026-12-19，本任务 run 之后）。
- 结果：suites=unit:108/109, negative:198/198, adversarial:58/58，total=365，passed=364，failed=1。
- 唯一失败：unit/m8_isolation_host_test（exit=1，输出含 m8dbg 调试行与 entry/kind/ok 观测）。该文件由并行 lane m8-isolation 新增/修改（不在 M8.B 写区），本任务未触碰；其余 364 项通过。不能据此宣称全量回归绿；需在 m8-isolation 停写后由 lead 复跑。
- 其它构建自检：v111-harness RC=0，31/31 build-system checks passed（含 V111_SRC 自动发现匹配 105 个 src/v111/**.c）；v111-check 172/172 contract checks、52 公共头独立编译通过；make check-ascii OK（185 files）。
- M8.B 改动为新增 diag 源文件（自动编入库）与 tests/v111/perf/** 独立文件，不修改既有 gate/type/auth/Makefile/公共头。


# M10.3 V-M8-01 严格热路径修复报告（gate/CellCore/handle/fault/authorization-fast）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-20 |
| 任务 | task-73 / M10.3（V-M8-01 修复） |
| 写区 | `src/v111/kernel/cell/**`、`src/v111/internal/cell/**`、经 lead 批准的 `src/v111/fp/handle.c`、`src/v111/kernel/auth/auth_model_bind.c`、`src/v111/internal/auth/auth_model_internal.h`、`tests/v111/unit/m8_hotpath_*`、`tests/v111/perf/**`、本报告 |
| 未改 | 公共头 `include/lvmps/**`（但本工作期间其他 lane 有 M10 C1 等新增字段）、Makefile、scripts、harness、旧树、`external/`、D13、`tests/v111/independent/**`；未提交 |
| 测量/构建目录 | `/var/tmp/lv-mps-m10-hotpath`（WSL2 Ubuntu，GCC 11.4，12 vCPU） |

## 1 结论

- **动态已消除 V-M8-01 的逐 op 互斥锁**：独立 P03 观测中，简化 FAST gate（64 票）1000 op 的 `pthread_mutex_lock/unlock` 从 10000/10000 降为 **0/0**；真实 type/auth 夹具 30 op 从 420/420 降为 **0/0**。
- **不变量保持**：同一观测中堆分配 `malloc/calloc/realloc/free/aligned=0`，`socket/connect=0`；`gate_invoke` 仍为每个 admission 仅 1 次真实 `lvmps_clock_mono()`（commit 处；vDSO，strace 系统调用斜率仍为 0）。
- **并发与语义**：保留门原始语义（提交点版本/目标/有效期复核、配额与在途预留、一次性票据、finish 幂等/冲突、UNKNOWN 事实、拒绝事实、hook 中改版本/retire/停止 actor 后在 commit 被拒、并发 finish 只结算一次、并发 reserve/release/destroy 安全）。
- **ACL 口径（lead 批准）**：严格热路径要求无锁/无分配/无系统调用；commit 的 1 次 `clock_gettime` 经 vDSO、无 syscall，属于已核查的取时路径，不要求零次。旧独立 P03.T10 的“零 clock_gettime”oracle 仍报 fail（见 §4），需 m8-verifier 按新口径复核；本报告不宣称 P03 全绿，也不宣称 MPS-17 通过（U9 预算仍未声明）。
- **静态**：`lvmps_gate_invoke/admit/finish` 的静态可达闭包已无 `pthread_mutex_lock/unlock`、无 `sched_yield`；仅剩 `clock_gettime`（commit 取时与 fault_emit 取时）与失败分支的 `lvmps_fault_emit`。`auth_hook_evaluate` / `lvmps_auth_model_hook_eval_locked` 根仍可达 pthread mutex 与 clock（M4 完整 B 路径与 auth 控制面未改，见 §7 残余）。
- **v111 回归**：本工作相关单测/负例/对抗均通过（含新增 `m8_hotpath_lockfree_test` 83 checks、`m8_hotpath_stress_test` 74 checks）；完整 `v111-test` 在快照时刻失败 16 项均来自其他 lane 正在落盘的 M10 新测试（ownership/update A1/task_roles 等，见 §5），另 `adv_m1_constraint_concurrent_reinstall` 为基线已存在的时序敏感用例（见 §6）。

## 2 基线归因（修复前）

独立 P03（`tests/v111/independent/m8/probes/m8v_p03_hotpath.c`）修复前实测：
- 简化 gate + 显式 FAST auth hook：1000 op → `mutex_lock=10000 mutex_unlock=10000`（10 对/op），`clock_gettime=2000`（2/op），T09/T10 fail。
- 真实 type/auth 夹具：30 op → `mutex_lock=420 mutex_unlock=420`（14 对/op），`clock_gettime=60`（2/op）。

调用者归因（临时 LD_PRELOAD 记录 `pthread_mutex_lock` 返回地址并 `addr2line`，仅用于定位，未入库）：
- gate.c：admission_started、版本早查、commit、回调计数、finish（各 1 对）；
- cell_core.c：check_admit、reserve、release（各 1 对）；
- fp/handle.c：`lvmps_handle_require` 在预检与 commit 各 1 对（共 2 对）；
- 真实夹具额外：constraint CHECK hook 内 `lvmps_cell_core_get` 1 对；auth hook 内 `lvmps_auth_model_has_b` 1 对。type CHECK 快路径原本已无锁。

## 3 实现改动

### 3.1 `src/v111/kernel/cell/gate.c`

- 版本表：节点含 `_Atomic` 字段 + 每节点 seqlock；`versions`/`next` 为原子指针；`set_versions` 仅在写者自旋锁下更新，读者无锁重试并失败关闭（E_NOT_READY/NOT_READY）。
- 票据表：`state` 原子：0 free、1 outstanding、2 settled tombstone、3 settling。`ticket_id` 连续发放并**直接映射**槽 `ticket_id-1`（admit 以 CAS 在 `ticket_seq` 上分配，finish O(1) 定位，无线性扫描）。
- 结算：`state` CAS 1→3 选出唯一结算者；结算者释放 Cell、写报告字段、更新原子计数后 release 存 2；并发重复 finish 看到 2 后比较报告（相同 → OK；不同 → E_TYPE_MISMATCH/FINISH_CONFLICT）；看到 3 的线程 `pause` 等待后重读。
- 统计：`admitted/rejected/finished/callbacks_invoked/slow_hook_calls/fault_emit_failures/in_flight/reserved_units` 全原子更新/读取；`finish` 的 in_flight/reserved 采用 CAS 钳位减。
- 时钟：admission 在 hooks 前只用 `clock_floor_ns`（上次 commit 观测到的单调下界）做早拒：deadline boot generation 不符、deadline.ns==0 或 `deadline.ns <= floor` 直接 E_LEASE_EXPIRED（此时不调用任何 hook）；commit 处执行唯一一次 `lvmps_clock_mono()`，更新下界并用真实 now 检查 deadline（慢/耗时 hook 期间到期在 commit 被拒），ticket.issued_at 为真实 commit 时间。
- 控制面：`gate->lock` 由 `pthread_mutex_t` 改为 `atomic_flag` 自旋锁，仅用于 `add_hook`/`set_versions`/`get_versions` 与 admission-vs-add_hook 的启动密封握手；`gate_begin_admission` 稳态仅一次 acquire load，遇到 writer 时自旋等待（无锁、无 syscall）。`gate_op_id` 改为无锁 CAS 递增（不回绕到 0）。
- 拒绝路径：`gate_reject` 计数原子；`lvmps_fault_emit` 已无锁（见 3.3）。
- **票据墓碑评估**：保留墓碑不回收。`gate.h` 冻结“同 ticket 同 report 重复 finish 幂等 OK、不同 report 冲突”；回收/复用槽会使旧 ticket 的重复 finish 变成 E_STALE_HANDLE 或误判冲突，属于语义变更，不能在冻结 ABI/语义下做。`max_tickets` 仍是实例生命周期总准入上限（配置注释即“outstanding + finished tombstones”）；本次消除的是 admit/finish 的 O(max_tickets) 扫描与逐 op 互斥。若未来要支持无限稳态，需要单独的提案/ABI（例如带代数与墓碑摘要的有界回收协议）。

### 3.2 `src/v111/kernel/cell/cell_core.c`

- 槽字段全部改为 `_Atomic` + 每槽 seqlock；写者仍由 `core->lock`（改为 atomic_flag 自旋锁）串行化；`add/transition/children` 为写者路径。
- 快读路径无锁：`lvmps_cell_core_get`、`lvmps_cell_internal_check_admit`、`reserve`、`release`。查找先以 `used`+`id_instance` 过滤再做 seqlock 快照；父链通过槽内 `parent_index` 直接跳转（校验 id 不符时回退扫描）。
- `reserve`：在槽 refcount 下递增 `reserved_units`（CAS，配额）→ 递增 `in_flight`（CAS，max_inflight）→ **seq_cst 重验全链 state/`retiring` 与槽身份**；任何失败回滚两个计数并释放 ref。`release`：refcount 下 CAS 递减 in_flight/reserved_units（下溢返回 LV_E_INTERNAL）。
- `DESTROYED` 迁移：在 `core->lock` 下先 seq_cst CAS `retiring:0→1`，再 seq_cst 读 in_flight/reserved 与子槽状态；被阻塞则清 returning 并返回 E_DRAINING；成功后写 state=DESTROYED。与并发 reserve 的“先增计数再重验”构成 seq_cst 互斥：要么 reserve 看到 retiring/新 state 并回滚，要么 destroy 看到计数非零并拒绝。
- 槽复用：写者 seqlock begin 后 seq_cst 检查 `refs==0`，否则回退重选；reserve/release 通过“ref++ 后再快照验证 id”与复用协议配对，避免新 occupant 的计数器被旧读者污染。
- `children`：每个槽维护原子 `child_count`（含 DESTROYED 子槽），add/reuse 在写者锁下维护旧父减一、新父加一；`get` O(1) 读取。

### 3.3 `src/v111/kernel/cell/fault_log.c`

- 删除 mutex；`emit` 先校验、取时，再原子 CAS `reserved_count` 预留索引（critical 用 capacity，普通用 capacity-reserved），填充自己的不可变记录/证据后按索引顺序循环等待 `published_count == idx`，再 release 存 `idx+1`。`fault_id = idx+1`，索引前缀连续。
- `fault_count/get/find` 只需 acquire load `published_count` 并复制不可变记录；不再加锁。
- 并发 emit 中某个低索引线程被抢占时，高索引线程会自旋等待其发布（纯 `pause`，不 sleep、不 syscall）；这是顺序发布协议的必要等待，不进入稳态成功路径。

### 3.4 `src/v111/fp/handle.c`

- 新增每槽 `fp_handle_read` 读快照（`seq` seqlock + 全部原子字段：owner、token、父 token、depth），写者在持锁的 `fp_alloc_slot_locked` / `fp_release_slot_locked` 中 `fp_read_publish`。
- `lvmps_handle_require` 改为无锁快照线性扫描（最多 capacity 项，带 seqlock 重试上限）；完整 token 8 字段匹配 + owner/type/mode 校验；失败关闭（读不稳返回 E_INTERNAL）；不分配、不加锁。`lvmps_handle_resolve` 仍走原锁路径（不在 gate 热路径）。
- `table->lock` 改为 atomic_flag 自旋锁（issue/derive/retire 写者）；`lvmps_handle_require` 自身不触碰 pthread。

### 3.5 `src/v111/kernel/auth/auth_model_bind.c` + `internal/auth/auth_model_internal.h`

- `auth_model_state` 增加 `_Atomic uint32_t b_ever_used`；`op_task_bind` 成功写入任一 M4 B 时 release 置 1。
- `lvmps_auth_model_has_b`：`b_ever_used==0` 时 acquire 读后直接返回 false（此时不可能存在 B，M1 兼容快路径因此不再获取模型 mutex）；一旦曾安装过 B 则退回原加锁扫描，语义不变（B 仍优先于 M1）。
- 限制：未改 `auth_model_drop_b`（`auth_model.c` 不在批准写区），flag 只增不减；因此曾使用 M4 B 后即使全部撤销仍走加锁路径，但结果正确。

### 3.6 新增测试

- `tests/v111/unit/m8_hotpath_lockfree_test.c`（83 checks）：本测试可执行文件内本地 interpose `pthread_mutex_lock/unlock` 与 `clock_gettime`（arm 窗口只覆盖被测调用）。断言：64 次 FAST gate invoke → mutex 0/0、clock 恰好 64 次（1/op）、hook/target 各 64 次、统计 reconcile；64 次 gate_op_id → mutex/clock=0 且 id 唯一；带 FAST deny hook 的拒绝路径 → mutex 0/0 且只记录 1 条 fault。
- `tests/v111/unit/m8_hotpath_stress_test.c`（74 checks）：8 线程 × 32 轮 × 2 张在途票据并发 admit/finish（child_quota=64、max_inflight=16、max_tickets=1024）：512 次全部成功、ticket id 唯一且连续 1..N、统计/Cell 计数归零、无坏结果；Cell 复用/ref 生命周期（reserve 阻塞 DESTROYED、release 后可销毁、复用槽代数递增、旧 id stale、父 child_count 不因复用增加）；handle require vs retire+复用（4 读者 × 3000 次 + 写者 retire 后 200 次 issue/retire；retire 返回后旧 parent/child token 永不 OK、伪造 generation 永远 stale、无坏结果）；ticket id 边界（0/超 max/未分配槽 finish 均 stale 且不污染统计；重复/冲突 finish 保持语义）。

## 4 独立观测与性能测量

### 4.1 P03 / P04（实现方复跑，非独立 signoff）

命令（WSL）：
```sh
bash tests/v111/independent/m8/scripts/build_probe.sh /var/tmp/lv-mps-m10-hotpath /var/tmp/lv-mps-m10-probes m8v_p03_hotpath
LVMPS_V111_KPLUG_DIR=/var/tmp/lv-mps-m10-hotpath/v111/kplug /var/tmp/lv-mps-m10-probes/m8v_p03_hotpath
```
结果：
- `P03.fastpath_counts`: `ops=1000 malloc=0 calloc=0 realloc=0 free=0 aligned=0 mutex_lock=0 mutex_unlock=0 lock_cycles=0 clock_gettime=1000 time=0 gettimeofday=0 socket=0 connect=0`。
- `P03.real_fixture_counts`: `ops=30 malloc=0 calloc=0 realloc=0 free=0 mutex_lock=0 mutex_unlock=0 clock_gettime=30 time=0 gettimeofday=0 socket=0 connect=0`。
- P03 逐项：T07 pass、T08 pass、T09 pass、T10 fail（旧“零 clock_gettime”oracle，实际 1/op）；summary 18/19。其余 T01–T06、T11–T19 均 pass（slow/STRICT_HOT/N-10N/计数器对照）。
- P04：14/14 pass（默认关闭零分配/零锁/零时钟、计数、trace 上限、budget、关闭、不改判决）。

### 4.2 perf run `20261220-m10-hotpath-01`

命令：`bash tests/v111/perf/build_perf.sh /var/tmp/lv-mps-m10-hotpath && python3 tests/v111/perf/run_perf.py --build /var/tmp/lv-mps-m10-hotpath --run-id 20261220-m10-hotpath-01`。
结果（`tests/v111/perf/results/20261220-m10-hotpath-01/summary.json`，all_ok=true；binary sha 见 summary）：
- 观察计数（N=1024 与 10N=10240 一致按 op 计）：`gate_only/gate_type/gate_auth/gate_type_auth/auth_missing/strict_hot_slow` 全部 **lock/op=0、alloc/op=0、clock/op=1、meta/op=0、task_record/op=0**；`slow` 为 alloc/op=1、clock/op=3（gate 1 + slow hook 计时 2）、lock/op=0；`change_rebind` 为 lock/op=2（auth bind 控制路径，非 gate.invoke）、clock/op=0。
- strace 单实例 N/10N：gate_only 88/88、gate_auth 96/96（errors=2 固定；新增 9216 op 的 syscall 增量 0），即使 clock_gettime 符号调用 1/op，仍走 vDSO 无系统调用。
- 静态可达（`static-reach.json`）：`lvmps_gate_invoke/admit/finish` 根无 lock、无 blocking 符号；可达 `clock_gettime`（lvmps_clock_mono）与 `lvmps_fault_emit`（拒绝/UNKNOWN 分支）及 2/1/0 个静态不可解析间接调用点（target/hook）。`ts_type_check_evaluate` 根无直接禁入符号。auth 两个根仍含 lock/clock/fault 可达（见 §7）。
- 延迟（本 run，ns，含每样本 2 次计时调用；同一 WSL 主机当时有其他 M10 lane 并行构建/测试，timer_overhead p50=32ns，约为此前 m8 报告的 2 倍，绝对分位仅作本 run 观测，不与 m8 idle 基线直接比较）：gate_only p50=641/p95=740/p99=842/p99.9=12666（n=16384）；gate_type p50=1682；gate_auth p50=803；gate_type_auth p50=1913/p95=2198/p99=7489/p99.9=87860（n=8192）；auth_missing p50=744；strict_hot_slow p50=375；slow p50=196443。所有 ok_ops==ops、failed_ops=0。

## 5 回归证据

- `make -j8 BUILD=/var/tmp/lv-mps-m10-hotpath v111-check`：通过（当前 contract 179 checks / 53 公共头独立编译；该数字随其他 lane 的 M10 契约头更新变化）。
- `scripts/check-ascii.sh`：通过（192 files）。本工作 8 个源码/测试文件 `git diff --check` 无输出。
- 完整 `make -j8 BUILD=/var/tmp/lv-mps-m10-hotpath v111-test` 在 2026-12-20 08:2x 快照（`/var/tmp/m10-test6.log`）：suites=unit:118/124, negative:202/209, adversarial:58/61；total=394，passed=378，failed=16，其中 **15 项+若干缺失二进制来自其他 lane 正在落盘的 M10 新测试**（m10_a1_real/retain/unknown、neg_m10_a1_budget/isolation/legacy、m10_ownership_persist/type/dual_owner、m10_task_roles_test 缺失等），1 项为 §6 的时序敏感用例 `adv_m1_constraint_concurrent_reinstall`。我的写区相关测试全部 PASS，包括：
  - `unit/m8_hotpath_lockfree_test`（新增，83 checks）、`unit/m8_hotpath_stress_test`（新增，74 checks）；
  - `unit/cell_core_test`、`unit/fault_log_test`、`unit/fp_handle_test`、`unit/gate_admit_test`、`unit/gate_concurrency_test`、`unit/gate_finish_test`；
  - `unit/m1_auth_*`（3 个）、`unit/m1_constraint_*`（3 个）、`unit/m1_type_*`（4 个）、`unit/m2_type_*`（3 个）、`unit/m4_auth_*`（4 个）、`unit/m4_modes_*`（4 个）；
  - `negative/neg_gate_*`（4 个）、`negative/neg_cell_mode_escalation`；
  - `adversarial/adv_cell_destroy_race`、`adv_fault_concurrent_overflow`、`adv_gate_commit_revalidation`、`adv_m1_auth_concurrent_rebind`、`adv_m1_auth_forged_versions`、`adv_m1_constraint_capacity`、`adv_m1_constraint_view_immutability`、`adv_m4_auth_*`、`adv_m4_modes_*`。
- 说明：上述完整 run 失败时其他 lane 仍在修改公共头/新测试；本报告不把该快照称为“全绿”，最终全量通过需等所有 lane 停写后由 lead/独立验证复跑。08:3x 再跑 `v111-test` 时 `.buildlock` 被其他 lane 的 `_v111_negative` 持有并等待 180s 超时，未产生新的测试结果；属于并行 lane 争用而非测试失败。

## 6 时序敏感用例的诚实记录（非语义失败）

`tests/v111/adversarial/adv_m1_constraint_concurrent_reinstall`：4 个 worker 以 `get_binding` 快照 + invoke 与一个反复 install(allow/deny)+set_versions 的 writer 竞争，断言同一 run 内必须同时出现至少一次 allow（LV_OK）与至少一次 deny（E_OUT_OF_SCOPE）。该用例在**未修改的基线**上也不稳定：
- 基线（`/var/tmp/lv-mps-base-build` 从 git HEAD 重建，同一 WSL 主机）：同一时段 30 次中 fail 3 次；更早负载下 60 次中 fail 15 次。
- 本实现：同一时段 30 次中约 15 次；失败输出固定为 `ok>0 denied=0 stale≈550–590`，且 `no_bad_outcomes`、`all_attempts_classified`、`stats_reconcile`、`fault_facts_reconcile`、`stop_clean` 全部 PASS，无错误判决/统计或事实不一致。
- 原因：writer 的 allow/deny 切换窗口极短（本机实测 set_versions 后到下一 install 生效约 0.1us 量级），worker 的请求延迟与之同量级；无锁化使 worker 与 writer 都更快、run 时间缩短到调度时间片内，同一 run 更容易只观测到一种视图。我们未通过故意加锁/睡眠“修复”该测试。建议由测试 owner 评估：延长迭代/增加 writer 让出或仅断言合法结果集合 + 至少一种结果（或独立脚本改为多次运行汇总），而不是要求单次 run 同时命中两个亚微秒竞态窗口。
- `adv_m1_auth_concurrent_rebind` 有同类概率性问题（基线 3/30、本实现 3/30 失败，失败时全部 stale 但分类/统计一致）。

## 7 残余、边界与未覆盖（不得隐去）

1. **时钟**：`gate.invoke` 仍每个 admission 调用 1 次 `lvmps_clock_mono()`（commit 真实时间）。这是 lead 批准的“每 admission 一次 + pre-hook 安全下界早拒”口径；未提供 caller-time ABI（公共头冻结）。旧 P03.T10 的零 clock 断言、以及旧 perf 报告 B0 零 clock 位不再适用，需 m8-verifier 按“无 mutex / 无 alloc / 无 syscall（vDSO clock 说明）”复核。
2. **预检查语义细化**：deadline 已在缓存下界或之前 / boot generation 不符 / 零 deadline 会在 hook 前拒绝；在下界之后但在当前时刻之前到期的请求会先经过 hook，再在 commit 用真实时钟拒绝（不产生票据、不调用 target、不预留配额）。`gate_admit_test.test_deadline`（包括 FAST 分类 hook 睡眠 30ms 的“hook 期间过期”）通过。
3. **未用/控制面锁**：`gate.c` 的 `add_hook/set_versions/get_versions`、`cell_core.c` 的 `add/transition/children`、`handle.c` 的 `issue/derive/resolve/retire` 仍由 `atomic_flag` 自旋锁串行化（非 pthread、不在稳态 invoke 路径上）。自旋等待无超时（`pause`）；它们只保护很短的元数据段，未被持有时不阻塞、不睡眠、不系统调用。
4. **Auth M4 完整 B 路径**：`lvmps_auth_model_has_b` 只在 `b_ever_used==0` 时无锁；任何 B 安装后回到模型 mutex；`lvmps_auth_model_hook_eval_locked`、provider 调用、auth 控制面仍有锁与时钟，并在静态图中经 `auth_hook_evaluate` / `lvmps_auth_model_hook_eval_locked` 根可达。因此本次只声明 **M1 兼容授权门快路径（真实 type/auth 夹具所用路径）** 动态 0 mutex；不声明完整 M4 B/用户 provider 路径严格热路径。
5. **静态判据**：`m8_static_reach.py` 的旧判据 AGGREGATE 仍为 `NOT strict-hot`（clock_gettime、auth 根 lock、间接调用点 10 个不可静态解析）。其中 gate 三根已无 lock/blocking，只剩 clock 与失败分支 `lvmps_fault_emit`；`lvmps_fault_emit` 本身已无锁但会取时用于 `occurred_at`。该脚本/oracle 需要 m8-verifier 按新口径更新；本报告不声称静态零违例。
6. **ticket 容量**：`max_tickets` 仍是实例生命周期总准入上限（墓碑保留）。没有回收/租约/无限稳态；`ticket_seq` 以 uint64 递增，`max_tickets` 为 uint32，满后直接 E_POOL_FULL，不存在 id 回绕/槽别名。
7. **性能**：U9 预算/目标硬件仍未声明；本 run 与其他 M10 lane 并行，timer_overhead p50=32ns（约 2×idle），延迟只能作本 run 观测。`gate_type_auth` 的 p50（1913ns）高于 m8 idle 报告的 623ns；除负载外还包含无锁 CellCore 快照扫描/版本 seqlock/句柄快照扫描开销。未做 1/2/4/8 线程延迟、NUMA、长稳尾延迟或 peak RSS 的系统测量；未做 TSan。
8. **无锁读快照的正确性边界**：`handle.c` 的 `lvmps_handle_require` 线性扫描 `capacity` 项（m1ty 基准 capacity=512，实际只发布 1 个 handle，命中首项）；若部署有大量 handle 且目标槽靠后，查找成本为 O(capacity)。`cell_core` 的查找在 `id_instance` 过滤后做 seqlock 快照；极端高频复用下 256/1024 次重试耗尽会失败关闭（E_STALE_HANDLE / E_INTERNAL），不会返回错误放行。未针对重试耗尽路径做概率覆盖测试。
9. **其他 lane 并行修改**：本次工作期间公共头（gate.h/fault.h/auth.h/type.h/update.h/assembly.h/unit.h 等）被 M10 契约/其他 lane 修改，`gate.h` 追加了 `fault_observer` 等 C1 字段（本实现按当前头编译通过，但未实现 observer 行为——属 WP-06，不在 task-73）。完整构建/测试最终状态需在 lead 冻结后复跑。

## 8 交付物与复跑入口

- 修改实现：`src/v111/kernel/cell/gate.c`、`src/v111/kernel/cell/cell_core.c`、`src/v111/kernel/cell/fault_log.c`、`src/v111/fp/handle.c`、`src/v111/kernel/auth/auth_model_bind.c`、`src/v111/internal/auth/auth_model_internal.h`。
- 新测试：`tests/v111/unit/m8_hotpath_lockfree_test.c`、`tests/v111/unit/m8_hotpath_stress_test.c`。
- 新性能/静态证据：`tests/v111/perf/results/20261220-m10-hotpath-01/`（summary.json、raw.jsonl、commands.json、static-reach.json、4 个 strace 文件）。
- 复跑：
  ```sh
  make -j8 BUILD=/var/tmp/lv-mps-m10-hotpath v111-plugins v111
  make -j8 BUILD=/var/tmp/lv-mps-m10-hotpath v111-test
  bash tests/v111/independent/m8/scripts/build_probe.sh /var/tmp/lv-mps-m10-hotpath /var/tmp/lv-mps-m10-probes m8v_p03_hotpath
  LVMPS_V111_KPLUG_DIR=/var/tmp/lv-mps-m10-hotpath/v111/kplug /var/tmp/lv-mps-m10-probes/m8v_p03_hotpath
  bash tests/v111/perf/build_perf.sh /var/tmp/lv-mps-m10-hotpath
  python3 tests/v111/perf/run_perf.py --build /var/tmp/lv-mps-m10-hotpath --run-id <new-id>
  ```
- 关键源码 SHA-256（2026-12-20 08:2x 快照；后续其他 lane 改动不影响本表文件）：
  - gate.c `da2a30a83e2fb571b598550e7d417e9799fac911f024926fd762a6c47f12fca2`
  - cell_core.c `f5e88f5f572b951d66bcb948192991985b735cdf6440aa2d0070d1136b3c43c7`
  - fault_log.c `bcfe3329685fed36d3228e4d59aa65006274672cf1538ad661ebbb59232a9b31`
  - handle.c `a1d1b88898b2529deb659967978f2da54414d289ee9c04936cf66a0e46258aec`
  - auth_model_bind.c `a1d7ae1971ec1b647c1793a49a6565fdbb7c2d740a2cc8b4e9dc9737ceecb986`
  - auth_model_internal.h `9927ca22eed5d598f1b91a71e2269c186fa9a9fa5871d28a064f9f79e59a9205`
  - m8_hotpath_lockfree_test.c `ef4d38aa4adf180ba811de456b8b65a832d69f5b2e80fb5fcc6c2d5821cf2422`
  - m8_hotpath_stress_test.c `f99bc1dab56421dfbdfaea5ba784f655930098c1c647bd91906effebaa115460`
  - 本 BUILD 的 `liblvmps_v111.a` 在 08:2x 快照为 `4127323b01f7b5429bbcd97859b16b59f316fd254df317ae3eef26c5fba1cbff`（其他 lane 继续修改会变化，以 lead 冻结复跑为准）。
- 声明：未提交、未 push；未改公共头/Makefile/scripts/harness/旧树/external/D13；等待 lead/m8-verifier 复验与冻结。

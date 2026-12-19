# M8 出口评审（真实隔离/性能/可观测性/多进程切片，D13 v1.11 / P-013）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 范围 | M8：真实 OS 隔离与信任部署（uid/gid/no_new_privs/caps/seccomp/ns/RO root/cgroup/RLIMIT）、宿主独立 /proc 观测与 ADMIT/REFUSE、真实多进程控制/隔离 worker/rebuild fence、热路径预算/观测/N-10N/可观测性 |
| 结论 | **M8 切片部分通过（条件性）；严格热路径不成立（V-M8-01）；MPS-17 不通过、MPS-48 blocked；不关闭任何 MPS 整项或 G 门，不宣称生产可用** |
| 设计权威 | D13 v1.11 + P-013 + 既有冻结契约；无用户提供的性能预算/目标硬件（U9） |
| 证据边界 | 旧 309 不计；无统一性能预算/目标硬件；无真实断电/GitHub Releases/验签；M6c P06 未实现；未做多线程/Tsan 全量 |

## 1 交付物

- 隔离实现：`src/v111/kernel/host/host.c`（OS 控制后在 exec 前阻塞；父读 `/proc` 独立构造 `lv_isolation_applied`；ADMIT 才放行，REFUSE SIGKILL+waitpid 且无 RUNNING）；seccomp/ns/cgroup/RO root/user+pid ns 真正施加与 /proc 证据。
- 性能/可观测性：`src/v111/kernel/diag/perf_diag.c`、`internal/diag/perf_internal.h`（默认关闭、lock-free 计数、64 槽 trace、预算位图、慢路径/meta/分配/锁/时钟计数；不改判决）；`tests/v111/perf/**`（bench/obs/静态可达/run_perf/summary）与独立 invariant check。
- 报告：`audit/implementation/v111-m8-{isolation,perf}-report.md`；独立验证 `audit/verification/v111/M8/**`；本文件。

## 2 Lead 最终冻结（final4）

- `/var/tmp/lead-final4.log`：`v111-test` **365/365**（unit 109、neg 198、adv 58）、harness 31/31、check 172/52、plugins 13 kplug+8 examples、ascii 184、doc、lock；legacy 首次 1 负载瞬时失败（test_integration_handover:712），同 BUILD 重跑 RC=0 failures=0（`/var/tmp/lead-final4-legacy.log`）。
- 产物 SHA：`liblvmps_v111.a=280ec15c…2b1f`、`libcic.a=360eb27c…aa83`、13 kplug 未变（`boot_update 427abb3f…`、`control 99bb44c8…` 等）。

## 3 独立验证 signoff（m8-verifier）

- **Signoff run**：`audit/verification/v111/M8/runs/20261219-m8v-vm1-signoff-02/`（全新 BUILD `/var/tmp/lv-mps-m8v-signoff`；tree_hash bcb3b96f20d716dc；HEAD e1f1a39 dirty；15/15 冻结产物 SHA 逐项一致，all_match=true）。
- **113 checks / 110 pass / 3 fail / 0 blocked**；`all_executed=true`；`all_pass=false`（真实发现）。
- 探针：P01 21/21、P02 24/24、P03 **17/19**（fail 2）、P04 14/14、P05 11/11、P06 **9/10**（fail 1）、P07 14/14。
- **V-M8-01（真实发现）**：稳态 gate.invoke 逐 op `pthread_mutex_lock/unlock`（bounded-ticket 10/op，真实 type/auth 夹具 14/op）+ `clock_gettime` 2/op；静态可达 `clock_gettime@clock.o`、pthread_mutex@cell_core.o/fault_log.o → 按 D13 §14 严格热路径不成立；与 m8-perf 自报独立一致。strace 0/2000/20000 ops 总 syscall 238/238/238（增量 0，clock 经 vDSO）。
- 正面独立证据：fast path 堆分配 0、socket/connect 0；真实 type/auth latency n=60 p50 1207.5ns/p95 1532.4ns；gate+FAST hook 有界 64 票 n=10000 p50 411.9/p99 736.4/p99.9 11523.2 ns；无拦截器 n=10000 p50 350.2ns；慢 hook p50 184287ns；STRICT_HOT+SLOW 拒绝且 hook 零调用；SLOW checker 注册拒；N/10N admits 2500/25000、meta/task 0/0；控制 note_meta/task/slow 非零。
- 真实 OS 隔离：UNTRUSTED ISOLATED RUNNING、flags 0x17/ns 0x3c/res 4/ADMIT；/proc 核对 NoNewPrivs=1、Seccomp=2、Cap*=0、Uid/Gid=65534、4 ns inode 不同、RLIMIT、cgroup 成员/写入；helper socket=-1/EPERM、setuid(0)=-1、open(/etc/shadow)=-1/EACCES；RO root 真实施加 open(/tmp,w)=-1/EROFS；USER/PID ns 真实施加；未知 seccomp→REFUSE；缺 cgroup/OTHER/observed_only/缺资源/缺 OS perms/信任模式混淆矩阵通过。
- 多进程切片：真实控制进程与隔离 worker 分离；SIGKILL 控制后 worker 存活/RUNNING、control_running=0；restart_control 新 pid+gen>旧、worker pid 不变、old_control_isolated=1、kernel_bindings_changed=0。
- 可观测性（内部诊断面，非公共 ABI）：默认零 malloc/free/lock/clock；开启计数精确、trace 100→64/dropped≥36、500 snapshot 零分配、budget 位图正确、关闭后不计数；诊断开关不改 gate 判决（100/100 vs 100/100）。
- **EU**：EU1/2/4/5/6/8/9 pass；**EU3/EU7 fail**（因 V-M8-01）。
- **MPS 切片**：MPS-02 slice pass；MPS-07 slice pass（隔离栅栏）；MPS-12 slice pass；**MPS-17 不通过**（U9 budget 未声明 + strict-hot 不成立，仅观测）；**MPS-48 not_executed/blocked**（M6c P06/U-REBUILD-FULL）；MPS-51 slice pass。不关闭任何 MPS 整项/G 门。

## 4 已知限制与未覆盖（M8）

- 严格热路径未通过（V-M8-01）：逐 op lock/unlock+clock；零目标 B0 下违例位 24（LOCKS+CLOCKS）；仅分配/syscall/meta 为 0 的项成立。
- 无 U9 性能预算/目标硬件/负载模型：MPS-17 不判通过；应把观测值交用户后再定阈值。
- gate ticket 墓碑不回收：`max_tickets` 是单实例生命周期总准入上限，扫描随已用槽位线性增长（m8-perf 发现，设计评估项）。
- 未做多线程/暂停元域消费者/期限过期、M4 完整 B 路径动态测、type 单实例 strace；真实隔离仅 WSL2 root 环境；CGROUP_CPU 未启用、CGROUP_IO 不支持、seccomp 仅网络拒过滤器；非 root USER ns 未验证；PID1 SIGTERM 不响应（SIGKILL 可停）；并发 host 调用/性能/Tsan 未全做。
- MPS-12/48 仍受 M6c P06 阻塞；不关闭 G 门；不宣称生产可用。

## 5 结论与下一步

- **M8 出口：真实隔离/多进程/可观测性切片通过，条件通过；严格热路径失败、MPS-17/MPS-48 未通过，不能称为 M8 全通过。**
- 下一步：M9 在 final4 树统一复跑 M0–M7 可执行套件并升 REV1.0；在最终验收报告中把 V-M8-01、U9、P06、U-A1、U-UNKNOWN、G1–G7 未关闭与 U1–U10 外部证据列为未关闭项。
- 本文件与全部 M8 证据未提交；最终统一审核/重构与批准后提交。

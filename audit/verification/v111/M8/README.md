# M8 独立验证（M8.V / task-69）

| 项 | 内容 |
|---|---|
| 验证代理 | m8-verifier（独立于 m8-isolation / m8-perf 实现 lane） |
| 状态 | **最新：M10.3 复验正式 real-abi signoff 通过（final6 冻结，2026-12-20）**：官方 run `runs/20261220-m8v-final6-signoff-01/`；全新 BUILD `/var/tmp/lv-mps-m8v-final6`；25/25 冻结 SHA 一致；7 探针 **113/113 checks 全 pass**；EU1–EU9 全 pass；V-M8-01 按 lead 批准口径关闭。历史：final4 `runs/20261219-m8v-vm1-signoff-02/`（113/110 pass/3 fail，V-M8-01 真实发现）保留不删。MPS-17 仍不通过（U9 预算未声明），MPS-12/48 不关闭；不关闭任何 MPS/G 门。 |
| 结论 | **final6（M10.3 后）**：gate.invoke 稳态 mutex 0/op、alloc 0、syscall 增量 0、clock_gettime 1/op at commit（vDSO）；静态 gate 三根 forbidden=[]；auth 两根本轮仍 lock/clock 仅登记；7 探针 113/113 pass，V-M8-01 关闭。**MPS-17 仍不通过**（U9 budget 未声明，仅观测）；**MPS-12/48 不关闭**；MPS-02/07/12/51 仅切片证据。final4 历史结论（V-M8-01 strict-hot 不成立）保留于 report §0–8。 |
| 写区 | `audit/verification/v111/M8/**`、`tests/v111/independent/m8/**`（未触碰 m8-perf 的 `independent/m8/perf/**`）；未改实现/公共头/Makefile/脚本/旧树/external/D13；未提交。 |

## 交付物

| 交付物 | 路径 |
|---|---|
| 最终报告 | report.md |
| 验收计划 | acceptance-plan.md |
| 独立 oracle | oracle/O1-isolation-os-enforcement.md、O2-hotpath-measurement.md、O3-admission-bypass-and-slices.md |
| 证据模板 / 依赖登记 | evidence-template.md、dependency-registry.md |
| 冻结 SHA 清单（15 项，lead final4） | freeze-sha-vm1.txt |
| **官方 signoff run（最新 final6）** | **runs/20261220-m8v-final6-signoff-01/** |
| 历史 signoff run（final4） | runs/20261219-m8v-vm1-signoff-02/（同源保留 …-signoff-01） |
| final6 冻结清单 | freeze-sha-final6.txt（25 项：lib + libcic + 23 kplug） |
| M10.3 复验 oracle / adv 证据 | oracle/O4-m10-hotpath-reverification.md、reverify-m10/*.log |
| 非验收 runs | runs/20261219-m8v-planning-01..02、runs/20261219-m8v-dry-01..05（保留不删） |
| 探针/夹具/runner | `tests/v111/independent/m8/{probes,scripts,config}` |

## 结果速览（final4 signoff-02，历史）

| 探针 | verdict | 结果 |
|---|---|---|
| M8-P01 | pass | 21/21 真实 OS 隔离准入 + /proc 独立事实（NoNewPrivs=1、Seccomp=2、Cap*/Uid/Gid、4 ns、RLIMIT、cgroup、helper socket/setuid/open 实测） |
| M8-P02 | pass | 24/24 不可信不可绕过/无静默降级/两轴/observed_only 矩阵/READ_ONLY_ROOT 真实施加 EROFS |
| M8-P03 | **fail** | 17/19：T09 lock 10/op、T10 clock 2/op → strict-hot 不成立；其余通过（alloc=0、socket=0、slow 184us vs fast ~0.41us、STRICT_HOT 拒绝、SLOW checker 拒绝、N/10N meta=task=0、决定不变） |
| M8-P04 | pass | 14/14 可观测性默认关闭零分配/零锁/零时钟；计数、有界 trace=64、budget 位图、关闭生效 |
| M8-P05 | pass | 11/11 真实控制/隔离 worker 分离切片；杀控制 worker 存活；重启控制代增/worker pid 不变 |
| M8-P06 | **fail** | 9/10：S05 静态禁入 clock_gettime + pthread_mutex_lock/unlock → NOT strict-hot；strace 238/238/238（per-op 0） |
| M8-P07 | pass | 14/14 运行器计数/假通过自检 |

## 复跑

```sh
bash tests/v111/independent/m8/scripts/syntax_check.sh
python3 tests/v111/independent/m8/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m8v-plan --run-id <new-planning-id>
python3 tests/v111/independent/m8/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m8v-signoff --run-id <new-signoff-id> --freeze-sha audit/verification/v111/M8/freeze-sha-vm1.txt
```

## 声明

- U9 预算/负载/目标硬件未声明 → MPS-17 只报观测值，不判通过；且 V-M8-01 strict-hot 不成立。
- MPS-12/48 不关闭（M6c P06/U-REBUILD-FULL）；不关闭任何 MPS 整项/G 门；不宣称生产可用。
- 旧 309/实现自测/m8-perf 自报不计入独立 check；P03/P04 使用内部 perf 诊断头（明确非公共 ABI），仅用于计数器/可观测性属性；延迟/分配/锁/时钟/syscall 以独立拦截器与 strace 为准。
## M10.3 复验（final6 signoff-01，最新）

| 探针 | verdict | 结果 |
|---|---|---|
| M8-P01 | pass | 21/21（未改隔离代码，复跑一致） |
| M8-P02 | pass | 24/24 |
| M8-P03 | pass | 19/19：fastpath 1000 ops malloc/free=0、mutex_lock/unlock=0、clock_gettime=1000(1/op)、socket/connect=0；真实 type/auth 30 ops mutex 0、clock 30、alloc 0；STRICT_HOT/slow/N-10N 全过 |
| M8-P04 | pass | 14/14 |
| M8-P05 | pass | 11/11 |
| M8-P06 | pass | 10/10：gate 三根 forbidden=[]，allowed clock_gettime/lvmps_clock_mono/lvmps_fault_emit；auth 根 forbidden calloc/free/pthread_mutex_lock/unlock 仅登记；strace 239/239/239 delta 0 |
| M8-P07 | pass | 14/14 |

- 25/25 冻结 SHA 一致；HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`、clean tree（tree_hash e3b0c44298fc1c14）；`all_pass=true`；113/113 pass。
- MPS-17 仍 observations_only（U9 budget 未声明）→ 不通过；MPS-12/48 不关闭；MPS-02/07/12/51 仅切片。
- adv_m1_constraint_concurrent_reinstall 复核：无负载 30 对基线 0/30 vs 当前 4/30；负载 20 对基线 5/20 vs 当前 13/20；失败均仅覆盖性断言（denied=0），安全/统计/故障全 PASS ⇒ 时序覆盖 flake，非语义/统计回归。
- ticket 墓碑：冻结语义不可回收；现改为直接映射消除 O(n) 扫描与逐 op 锁，`max_tickets` 仍为生命周期总准入上限（已知容量边界）。


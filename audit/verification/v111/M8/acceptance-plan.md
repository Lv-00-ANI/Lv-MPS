# M8 独立验证验收计划（M8.V / task-69）

| 项 | 内容 |
|---|---|
| 验证代理 | m8-verifier（独立于 m8-isolation / m8-perf 实现 lane） |
| 日期 | 2026-12-19 |
| 论域 | M8 切片：真实 OS 隔离与信任/部署准入（不可信缺隔离 REFUSE、不可绕过、实际强制可观察）；热路径预算观测（分配/系统调用/阻塞/时钟、gate/type/auth 延迟、strict-hot、慢路径成本）；N/10N 元域增量与边界变更对照；可观测性零分配/可关闭/有界；技术适用性诚实边界。MPS-02/07/12/17/48/51 的 M8 切片，不关闭整项或 G 门。 |
| 状态 | **最新：M10.3 复验正式 signoff 通过（lead final6 冻结，2026-12-20）**：run `20261220-m8v-final6-signoff-01`；25/25 冻结 SHA 一致；7 探针 113/113 checks pass；V-M8-01 按 lead 批准的新口径关闭（动态 mutex 0、alloc 0、syscall 增量 0、clock_gettime ≤1/admission vDSO；静态 gate 三根 forbidden=[]；auth 两根仅登记）。MPS-17 仍不通过（U9 预算未声明，仅观测）；MPS-12/48 不关闭。历史 final4 run `20261219-m8v-vm1-signoff-02` 保留（V-M8-01 真实发现）。详见 report.md §9 与 O4。 |
| 权威 | D13 v1.11 §11.2–11.3/§13/§14/§18/附录 C；P-010；P-013 D3/D4/D6；T5（MPS-02/07/12/17/48/51、U9）；M6c 出口评审；lead 2026-12-19 裁定（无 lead/用户性能预算；M8 不关闭 MPS-12/48；冻结与 SHA 口径）。 |
| 写区 | `audit/verification/v111/M8/**`、`tests/v111/independent/m8/**`（避开 m8-perf 自用 `tests/v111/independent/m8/perf/**`）。不改实现/公共头/Makefile/scripts/旧树/external/D13；不提交。 |
| 独立性 | C 探针只 include `include/lvmps/**` 公共头、探针本地头与 m1 独立夹具头（P03）；例外是 M8-P03/P04 包含 m8-perf 的内部诊断头 `internal/diag/perf_internal.h`（明确标注“内部诊断面、非公共 ABI”，仅用于计数器/可观测性属性，不用于公共契约结论）。断言来自 D13/T5/oracle；不复用实现方 expected 表/旧 309；不使用 m8-perf harness 的断言与计数作为独立证据。 |

## 0 前置事实与裁定

- **U9 性能预算未声明**：lead 2026-12-19 裁定无 lead/用户声明的性能预算/负载模型/目标硬件，不自行发明阈值。MPS-17 只报可复现观测值，`budget=未声明` → 不判通过。
- **MPS-12/48 不关闭**：M6c P06 / U-REBUILD-FULL（recovery 集成 rebuild publish 门）未实现；M8 只补真实多进程/隔离/性能切片，M9 矩阵记 partial/blocked。
- **冻结流程**：m8-isolation（task-67）/ m8-perf（task-68）停写后由 lead 复跑并通知；届时给 lib/libcic/13 kplug SHA 与报告/测试摘要，按既有 15 项产物 SHA 逐项匹配 + tree_hash 口径。
- **M8.A 边界（m8-isolation 告知）**：不改公共头（host.h/trust.h/process.h 冻结），无新公共符号；可观察入口仍为 `lv_process_record`（applied_os_flags/applied_namespace_mask/applied_resource_entries/observed_only/admission/evidence）与真实 `/proc/<pid>` 事实。
- **M8.B 边界（m8-perf 告知）**：不改公共头；新增内部 `src/v111/internal/diag/perf_internal.h` 与 `src/v111/kernel/diag/perf_diag.c`（`lvmps_perf_*`，默认关闭，不改变判决）；其 harness 位于 `tests/v111/perf/**` 与 `tests/v111/independent/m8/perf/**`，不属本验证写区。

## 1 判定语汇

- **正例通过**：返回 `LV_OK` 且公共可观察记录/OS 事实/测量事实满足 oracle。
- **负例通过**：(a) 返回非 OK 且 status/reason 与 oracle 一致；(b) diag.detail 精确匹配期望 token（或按 oracle 明列的可接受集合）；(c) 无 RUNNING 记录/无存活子进程/无副作用；(d) 非超时/信号/启动失败。
- **blocked**：环境能力缺失（如 namespace/cgroup 不可用）、依赖符号缺失、实现尚未落盘。永不计 pass。
- **失败**：oracle 不符、计数公式不平、expected>0 而 checked=0、把观测当预算通过、用自报代替独立观察。
- **运行器后置校验**：`expected>0`、`checked>0`、`checked==passes+failures`、`expected==checked+blocked`、无超时/信号/启动错误；pass 时 rc=0。
- **计分**：一条具名 oracle 断言=1 个 check；仅在真实 ABI 执行后计数；实现自测、旧 309、planning 运行不计。

## 2 验收单元（EU）与探针

| EU | 内容 | 探针 |
|---|---|---|
| EU1 真实 OS 隔离实际强制（O1） | 不可信 ISOLATED worker 经 host 真实 spawn：helper 为独立二进制；父进程 /proc/<pid> 读取 NoNewPrivs/Seccomp/Cap*/Uid/Gid/ns inode/limits/cgroup；与 record 字段逐项一致；helper 实际 socket/setuid/open 被阻断；cgroup 限额由探针创建并核对 | M8-P01 |
| EU2 不可信不可绕过与无静默降级（O1/O3） | UNTRUSTED SAME/MANAGED 拒绝；UNRESTRICTED 不能顶替隔离（mode_trust_conflation）；READ_ONLY_ROOT/USER/PID ns/未知 seccomp/不存在 cgroup/kind=OTHER 必要求资源入口等无法实际强制项 → REFUSE 且无 RUNNING、子进程死亡；可信对照路径仍可运行 | M8-P02 |
| EU3 热路径逐操作成本观测（O2） | gate fast 路径（真实 gate + 真实 type/checker + 内核默认 auth，若构造不可用则登记 blocked）逐操作 malloc/free 计数、pthread_mutex_lock 计数、clock_gettime 调用、syscall 增量（strace 差值）、延迟分位（p50/p95/p99/p99.9/max）、峰值内存（VmHWM/VmRSS 或 getrusage）；空回调 vs 逐项开启；slow hook 对照；strict-hot 拒绝；返回码/计数一致性 | M8-P03、M8-P04、M8-P06 |
| EU4 N/10N 元域增量与边界变更对照（O2.4） | 固定拓扑/V，N 与 10N 的元域计数增量=0（独立拦截 socket/connect/send/recv 等 + 内部 meta 计数）；V+1（auth rebind / 版本切换）或显式慢 hook 控制产生非零增量；计数为空判失败 | M8-P03、M8-P04 |
| EU5 strict-hot / 慢路径成本 / 类型与 auth 拒绝路径（O2.6） | STRICT_HOT + 已注册 SLOW hook → LV_E_NOT_READY/SLOW_PATH_DISALLOWED，hook 零调用、slow_hook_calls 不增；非 strict 下 slow hook 被计入 slow_hook_calls 且成本与 fast 分开报告；类型服务拒绝 SLOW checker；拒绝路径延迟与计数分别报告 | M8-P03、M8-P04 |
| EU11 真实夹具容量口径 | m1 夹具 gate max_tickets=128：真实 type/auth 仅小样本（warmup30+latency60+counts30）；ticket 只增不复用；大样本用同一真实 CellCore 上另建 400000 票 gate + 显式 FAST hook（不冒充真实 type/auth/M4 路径） | M8-P03、M8-P06 |
| EU6 可观测性零分配/可关闭/有界/不改判决（O2.5） | 内部 perf diag：默认 flags=0 时热路径内无 malloc/无 syscall/无锁/无 clock_gettime；开启后 note 计数增加、trace ≤64 且有 dropped、snapshot 不分配、budget_check 返回 violation 位图；关闭后计数不再增长；开关前后 gate 返回码与成功/拒绝计数一致 | M8-P04 |
| EU7 静态可达与适用性诚实边界（O2.3/O2.7） | 从 gate 入口的 relocation 可达图列出禁入符号（malloc/mutex/syscall/clock_gettime 等）与未知间接调用；m8-perf 自报 vs 独立复算一致性；无预算→不判通过；WSL 虚拟化/非目标硬件/单核亲和说明；公开面与独立性审计 | M8-P06 |
| EU8 多进程分离切片（O3.2） | 真实控制进程与隔离 worker：独立 pid/identity；终止控制进程后 worker 仍存活、无重复；重启后新控制 pid/代、worker pid 不变；不改内核绑定；不宣称 rebuild 完整恢复（P06 blocked） | M8-P05 |
| EU9 证据、依赖、运行器自检（MPS-18 切片） | run 环境/HEAD/tree/产物 SHA/命令/退出码；外部依赖登记；前提移除使结论失效；runner 计数公式/假通过自检；MPS/EU 映射诚实（不关闭整项/G 门） | M8-P06、M8-P07 |

MPS 切片映射（全部为 M8 切片，不关闭整项或 G 门）：

| MPS | M8 切片 | 探针 | 结论口径 |
|---|---|---|---|
| MPS-02 | 固定拓扑/V 下 N→10N 元域增量零；边界变更对照非零；热路径无跨进程/元域请求 | P03、P04 | budget 未声明不判整项；不宣称 MPS-02 全量（无 pause/租约到期完整场景） |
| MPS-07 | 关联仅在“隔离为强撤权前提”的语义：本 M8 验证实际 OS 强制可观察，作为资源入口栅栏证据；撤权/到期语义由 M4/M6a/M9 证据承担 | P01、P02 | 不单独判定 MPS-07 |
| MPS-12 | 控制进程与隔离 worker 真实分离、杀控制不杀存活 worker、新控制不复用旧代/不重跑 worker | P05 | partial；完整 rebuild recovery 集成 blocked（P06 未实现） |
| MPS-17 | 独立观测的分配/系统调用/锁/时钟/延迟/慢路径/N-10N/静态可达；无预算只报观测 | P03、P04、P06 | 不通过（U9 budget 未声明），除非用户/lead 后续声明预算并重跑 |
| MPS-48 | 不新增；沿用 M6c P05 结构切片与 P06 blocked | — | partial/blocked，不通过 |
| MPS-51 | 信任/隔离/模式两轴独立；不可信无隔离 REFUSE；不可绕过；真实隔离 | P01、P02 | 切片通过不关闭整项（M4 模式/授予全量证据另计） |

## 3 探针清单（拟）

| 探针 | 源 | oracle | 说明 |
|---|---|---|---|
| M8-P01 | probes/m8v_p01_isolation.c + m8v_child.c | O1.2 | 真实 OS 隔离正例：host + 自编译 helper + /proc 事实 + cgroup/rlimit/ns/caps/seccomp |
| M8-P02 | probes/m8v_p02_admission.c | O1.3/O3.1 | 不可信不可绕过矩阵：各类无法强制/不满足声明 → REFUSE 无 RUNNING，子进程死亡；可信对照 |
| M8-P03 | probes/m8v_p03_hotpath.c + m8v_introspect.c/.h | O2 | 真实 type/auth 夹具小样本（n=60 延迟/30 counts）+ 同 CellCore 大票表 FAST-hook gate 的 20000 延迟/2000 counts/N-10N；slow hook、STRICT_HOT、SLOW checker 拒绝；独立拦截器计数 |
| M8-P04 | probes/m8v_p04_obs.c | O2.4/O2.5 | 内部诊断面（非公共 ABI）：默认关闭零分配/syscall/锁；开启计数、trace 上限、budget、关闭；N/10N meta 增量；不改判决 |
| M8-P05 | probes/m8v_p05_multiproc.c | O3.2 | 控制进程 + 隔离 worker 的真实多进程分离切片 |
| M8-P06 | scripts/static_surface_probe.py | O2.3/O2.7 | 静态可达/禁入符号、独立性/范围/预算诚实、依赖登记 |
| M8-P07 | scripts/runner_selftest.py | O2/O3 | 运行器计数/判定/假通过自检 |

夹具：`probes/m8v_common.h`（JSONL 用例/摘要/计数公式）、`probes/m8v_model.[ch]`（独立 SHA-256/自检）、`probes/m8v_fixture.[ch]`（公共 ABI-only host/store/control/trust 夹具与 /proc 读取）、`probes/m8v_introspect.c`（LD_PRELOAD 拦截器）。

## 4 运行与证据

```sh
# 语法与规划（非验收）
bash tests/v111/independent/m8/scripts/syntax_check.sh
python3 tests/v111/independent/m8/scripts/run_all.py --backend planning --build-root /var/tmp/lv-mps-m8v-plan
# 真实 ABI（仅两 lane 停写 + lead 冻结通知后；新 run-id，append-only）
python3 tests/v111/independent/m8/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m8v --freeze-sha audit/verification/v111/M8/freeze-sha-vm1.txt
```

证据目录 `audit/verification/v111/M8/runs/<timestamp>-<head>-<dirtyhash>-<backend>-<NN>/`：`env.md`、`result.json`、`summary.md`、`raw/*.log`（含 strace 计数、编译器命令、/proc 快照）。只增不改；planning/dry 明确标非验收。

## 5 未覆盖与显式限制（不冒充完成）

- **U9 预算**：无目标吞吐/尾延迟/并发/内存预算 → MPS-17 只报观测、不判通过。
- **U-REBUILD-FULL**：M6c P06 recovery 集成 rebuild publish 门未实现；MPS-12/48 不通过。
- **U-META-FULL**：无元进程暂停/租约到期/恢复后重验的完整 MPS-02 场景；M8 仅 N/10N 增量与边界变更/热路径无元域请求；不宣称 MPS-02 全量。
- **U-REVOKE**：MPS-07 三类生效点/撤权语义不在 M8；仅隔离实际强制作为资源入口栅栏的支撑证据。
- **U-OS-GENERAL**：隔离事实仅本机 WSL2 内核/root 能力；不证明任意内核、容器、非 root 部署；未做 user namespace 映射/PID ns 实际强制（实现应 REFUSE）。
- **U-TARGET-HW**：WSL2 虚拟化/共享 CPU 的延迟仅本机观测，不代表目标硬件/生产 SLO。
- **U-SIGNATURE**：签名/信任锚/发布不在 M8 新范围（沿用 M6c 不验签语义）。
- **U-ABS-ISOLATION**：内核 0day、侧信道、共享内核攻击面不在验证范围。
- **U-OLD**：旧 309、实现自测、m8-perf 自报均不计入独立 check。

## 6 歧义与待对接

| 编号 | 问题 | 暂定 oracle | 状态 |
|---|---|---|---|
| Q-M8-01 | perf_internal.h 最终符号/结构布局 | 计划用内部诊断面探针（P04）直接 include 该头并标注非公共 ABI；最终以落盘头为准，若变更则适配重编译 | 待实现落盘 |
| Q-M8-02 | READ_ONLY_ROOT 的实现策略 | 冻结实现通过 mount ns/remount 真实施加；P02 以 helper 写 `/tmp` 失败 EROFS + /proc ns/mnt 不同 + record READ_ONLY_ROOT 位为准；未强制则必须 REFUSE | 已对接（dry-04 P02 24/24 通过） |
| Q-M8-03 | seccomp profile 语义 | 探针仅要求 Seccomp==2 且 socket 被拒；不把 profile 名当实现内部语义；未知 profile 无真实 Seccomp 则 REFUSE | 待 real-abi |
| Q-M8-04 | cgroup 资源入口 | 探针以 root 在 /sys/fs/cgroup 创建临时 cgroup 并写入 memory.max/pids.max，声明 entry_ref=该目录；不依赖实现写限额，只核对成员与 actual joined | 本机可写已验证 |
| Q-M8-05 | M8-B 的 meta 事件定义 | 内部 `lvmps_perf_note_meta` 计数（admit 由探针按真实 gate 结果喂入）+ 探针独立 syscall/socket 拦截/strace；N/10N 增量零，显式边界对照非零 | 已对接（m8-perf 冻结） |
| Q-M8-07 | 夹具票表上限 | m1 gate max_tickets=128 且墓碑不复用 → 真实 type/auth 小样本；大样本在第二 gate（同 CellCore，显式 FAST hook，独立 160MiB arena）上测量；分口径报告 | 已对接（dry 观测） |
| Q-M8-06 | 是否需要独立重测 m8-perf 的 harness | 不复用其预期；P03 独立构造并测量；P06 可静态对照其报告数字/符号是否存在 | 待冻结 |

## 7 signoff 条件

1. m8-isolation/m8-perf 停写并由 lead 明示冻结快照；此前只做 planning/语法/独立编译自检。
2. 私有 BUILD `make v111-build v111-cic v111-plugins` 成功；lib/libcic/13 kplug 与 lead 冻结清单逐项 SHA 一致，写入 env.md；tree_hash 记录。
3. P01–P07 按实际执行判定；无 fail/error/timeout/signal；blocked 项在 report 登记。EU 逐项映射。
4. report.md 回填结论、证据路径、缺陷（V-M8-xx）、未覆盖、残余风险、复跑命令；不改写旧 run。
5. MPS-17 不判通过（U9）；MPS-12/48 不关闭；不关闭任何 MPS 整项/G 门；不宣称生产可用；不提交。

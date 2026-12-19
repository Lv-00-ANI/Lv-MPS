# lv-MPS M8.A 真实 OS 隔离/信任部署实现报告（task-67）

| 项 | 内容 |
|---|---|
| 任务 | task-67：M8.A 真实 OS 隔离/信任部署实现 |
| 执行者 | m8-isolation（lead 委派） |
| 日期 | 2026-12-19 |
| 状态 | 实现 + 实现侧真实子进程测试完成；未提交、未推送；不关闭任何 MPS 整项/G 门，不替代独立验证 |
| 设计依据 | D13 v1.11 §10.4/§10.6/§11.2–11.3/§13/§14/附录 C（MPS-12/17/48/49/51）；P-013 D4/D6；M6c 出口评审与冻结头 host.h/trust.h/process.h；架构报告 §13 |
| 写区 | `src/v111/kernel/host/host.c`（宿主/进程实现所在文件）、`tests/v111/unit/m8_isolation_host_test.c`、`audit/implementation/v111-m8-isolation-report.md`、`audit/implementation/v111-m8-isolation-test.log` |
| 未改动 | 公共头 `include/lvmps/**`；Makefile/scripts/harness；旧树；`external/`；D13/提案；未新增/修改其他头；未 commit/push/reset/checkout |
| 环境 | WSL2 Ubuntu 22.04，内核 6.18.33.2-microsoft-standard-WSL2，root（CapEff 全量、Seccomp=0），gcc 11.4.0，CPython 3.10.12，cgroup v2（`/sys/fs/cgroup`，root subtree_control=`memory pids`）；独立 `BUILD=/var/tmp/lv-mps-m8-host` |

## 1. 结论摘要

- 在**不改冻结公共头**的前提下，把 M6c 的"子进程自报 + 父进程采信"升级为**双向屏障 + 父进程独立 /proc 观测核验**：子进程在应用全部 OS 控制后、exec 前阻塞在 socketpair 上；父进程自行读取 `/proc/<pid>/status`、`/proc/<pid>/ns/*`、`/proc/<pid>/limits`、`/proc/<pid>/mountinfo`、cgroup 文件构造 `lv_isolation_applied` 并调用 `lvmps_deployment_check`，只有 ADMIT 才发 'G' 放行 exec。子进程原始自报只作为"声明已尝试"，未通过 /proc 核验的位一律清零；不一致时 VERIFIED 位不置。
- 真实实现并验证了：uid/gid（含非 root 65534）、no_new_privs、drop capabilities（Eff/Prm/Bnd/Amb 全清）、seccomp filter（Seccomp=2 且被测子进程 socket() 得到 EPERM）、RLIMIT、cgroup v2 限额（memory.max/pids.max 写入+回读+成员关系）、**READ_ONLY_ROOT**（挂载命名空间内重挂只读，父进程读 mountinfo 确认 "/" 为 ro）、**USER 命名空间**（父进程写 id map 的 clone(CLONE_NEWUSER)）、**PID 命名空间**（clone(CLONE_NEWPID)，NSpid 双项且内层 pid=1，ns inode 不同）、NET/IPC/UTS/MOUNT 命名空间（ns inode 不同）。
- 诚实失败路径：未知 seccomp profile、缺失/不可写 cgroup 路径、无权限调用者请求 PID ns（clone EPERM → `host.isolation_unavailable`）或 READ_ONLY_ROOT（无法施加 → `deploy.os_permissions`）、以及**声明了但未被实际核验的控制**（含独立进程声明 SECCOMP/命名空间等）均为 REFUSE，记录 `LV_PROCESS_REFUSED`，不返回 RUNNING，无静默降级。
- 未改 trust.c：两轴独立、不验签（lower_layer_signature_verified 恒 0）、信任锚/候选不自证、单元/签署责任等由 M6c 已实现的 trust.c 承担；本切片只把**真实 OS 实际值与证据**喂给它，并在测试中重验 ADMIT 决策恒 0 字段。
- 真实子进程测试：`m8_isolation_host_test` **53 项 PASS / failed=0**；M6c host/trust 回归仍全通过；`v111-build`、`v111-check`（172 checks、52 头）、`check-ascii`（185 files）通过。

## 2. 交付物

| 文件 | 内容 |
|---|---|
| `src/v111/kernel/host/host.c` | 重写子进程侧 OS 控制应用（原 host_child_report_fill/child_exec 区块）并新增父进程观测/核验层与 spawn 握手；修改 `host_proc`（+clone_stack）、`host_finalize_exit/host_try_reap`（释放 clone 栈）。 |
| `tests/v111/unit/m8_isolation_host_test.c` | 53 个 CHECK 的真实子进程测试（见 §4）。 |
| `audit/implementation/v111-m8-isolation-test.log` | 最终一次 `m8_isolation_host_test` 的完整 stdout（53 PASS）。 |
| 本报告 | 设计、证据、限制、冻结 SHA。 |

> 说明：M6c 报告的 host 实现路径记为 `src/v111/host/host.c`，但仓库中该文件并不存在；实际实现位于 `src/v111/kernel/host/host.c`（`src/v111/host/` 仅 trust.c + README）。本任务按实际路径修改 `src/v111/kernel/host/host.c`，未改 `src/v111/host/trust.c`。

## 3. 实现要点

### 3.1 父进程独立观测 + 执行前屏障（host.c）

1. spawn 使用 `socketpair(AF_UNIX, SOCK_STREAM|SOCK_CLOEXEC)` 作为控制通道（替代原单向 pipe；避免向已死子进程写导致 SIGPIPE）。
2. 子进程 `host_child_exec`：
   - 若声明 USER ns：先读 1 字节等待父进程写 id map 完成（'M'），否则 `_exit(126)`；
   - chdir、stdio dup、rlimits/cgroup、命名空间、READ_ONLY_ROOT、凭据、cap、no_new_privs、seccomp 按固定顺序施加（见 3.2）；
   - 写 `host_child_report`（含自身观测的 uid/euid/gid/egid、inner_pid、ro 统计、各 applied 位与 seccomp ref/digest）后**阻塞读 1 字节**；仅收到 'G' 才 `execve`，'N'/EOF 或其它 → `_exit(126)`。exec 失败 `_exit(127)`（与原行为一致，由 wait 观察 127）。
3. 父进程：
   - 收到报告后、发送任何放行字节前，调用 `host_observe_proc(pid, &obs)` 读 `/proc/<pid>/status`（Uid/Gid 全 4 项、NoNewPrivs、Seccomp、CapInh/Prm/Eff/Bnd/Amb、NSpid）、6 个 `/proc/<pid>/ns/*` inode、`/proc/<pid>/mountinfo`（root "/" 是否 ro、ro 挂载计数）；
   - `host_verify_resources` 逐条核验声明资源入口：`/proc/<pid>/limits` 中对应行的 soft 值等于 `limit_value`；cgroup 读回 `cpu.max`（quota==limit_value 且 period>0）/ `memory.max` / `pids.max` 且 `cgroup.procs` 含该 pid；`OTHER`、`CGROUP_IO` 无宿主侧可核验语义 → 不计入；
   - `host_verify_observed` 将子进程声明的每个位与 OS 事实比对后生成 `lv_isolation_applied`：
     - NO_NEW_PRIVS ⇔ NoNewPrivs==1 且子进程自报一致；
     - DROP_CAPS ⇔ (CapEff|CapPrm|CapAmb|CapBnd) ⊆ declared keep mask；
     - SECCOMP ⇔ Seccomp==2 且 seccomp_enforced 一致；NO_NETWORK ⇔ Seccomp==2；
     - READ_ONLY_ROOT ⇔ 父观测 root "/" 为 ro 且子报告 ro_readonly≥1；
     - 命名空间位 ⇔ 对应 ns inode 与宿主不同；PID 还要求 NSpid 项数≥2；
     - 凭据一致性：子进程自报 uid/gid 必须与父观测一致，且父观测等于部署声明（uid/euid/gid/egid）；
     - `flags` 仅当 obs.ok 且全部一致时置 `VERIFIED|OS_ATTESTED`，否则最多 `OS_ATTESTED`；
     - `applied_resource_entries` 为父核验通过数；REQUIRED 资源失败或 untrusted 任一资源失败 → `observed_only=1`；`capability_mask` 取观测 CapEff。
   - `lvmps_deployment_check` 判定；ADMIT 后再做**声明完备性后检** `host_postcheck_declared`：对 untrusted 或 INDEPENDENT/ISOLATED 形态，声明里所有 OS 位/命名空间位都必须已实际生效（否则 `deploy.os_permissions`），untrusted 要求全部资源入口生效、其它要求所有 REQUIRED 入口生效（否则 `deploy.resource_not_enforced`），未 VERIFIED → `deploy.observation_not_enforcement`。后检只把 ADMIT 收紧为 REFUSE，不改写判定。
   - REFUSE → 向子进程发终止（SIGKILL）+ waitpid，记录 `LV_PROCESS_REFUSED`（含 admission、applied 实际值、evidence），返回对应 `lv_err/lv_reason/detail`；无 RUNNING 记录。
   - ADMIT → 发送 'G'，关闭通道；记录 `LV_PROCESS_RUNNING`，`record.evidence` / `identity.evidence` 指向槽内证据。
4. `record.evidence`：`kind=LV_EVIDENCE_VERDICT`、`version=0x4d384131`、`data` 指向槽内 200 字节 `host_iso_evidence`（字段：version/consistent/form/trust_class/applied_os_flags/applied_namespace_mask/applied_resource_entries/observed_only/no_new_privs/seccomp/root_ro/ro_total/ro_readonly/nspid_count/pid/uid/euid/gid/egid/inner_pid/cap_inh|prm|eff|bnd|amb/ns_inode[6]），`digest=lvmps_fnv1a64(data,len)`；存储于 host_proc 槽，随 host 生命周期有效。原来仅在 `spec->evidence` 非空时写 evidence 的行为被替换为宿主真实观测证据（`spec->evidence` 字段与签名未变）。
5. 线程/栈：clone(CLONE_NEW*) 使用 256 KiB 堆栈，`host_proc.clone_stack` 在 `host_finalize_exit`/ECHILD 回收路径释放；REFUSE/失败分支在 waitpid 后释放。fds 与内存释放已走查（socketpair 两端、clone_stack 在每条早退路径）。

### 3.2 子进程侧施加顺序与实现

1. chdir(cwd)、stdio（/dev/null 或显式 fd）。
2. 资源：rlimit/FD_TABLE（RLIMIT_NOFILE 等 8 种）；cgroup：对 `entry_ref` 目录写 `cpu.max="<limit> 100000"` / `memory.max` / `pids.max` 并写 `cgroup.procs`（在降权之前）。
3. USER ns：由 **父进程** `clone(CLONE_NEWUSER|SIGCHLD)` 创建；父进程（原 uid==0 时）写 `/proc/<pid>/setgroups="deny"`、`gid_map="0 0 65536"`、`uid_map="0 0 65536"`（覆盖 0..65534 的恒等映射，子进程随后 setresgid/setresuid 到声明 uid/gid，父/子两侧 /proc 观测一致）；非 root 父进程仅允许声明 uid/gid==自身 uid/gid，并尝试写 "<id> <id> 1"；若内核不允许非特权父进程写 map 则写 map 失败 → 杀子，返回 `host.isolation_unavailable`（fail closed；本轮未对非 root 的 USER ns 成功路径做断言）。声明 euid/egid 与 uid/gid 不同则宿主以 args 错误拒绝（单映射无法覆盖）。
4. NET/IPC/UTS/MOUNT：子进程 `unshare(CLONE_NEWNET|NEWIPC|NEWUTS|NEWNS)`（在 USER ns 内按该 userns 的 CAP_SYS_ADMIN 允许时成功）；READ_ONLY_ROOT 若未声明 MOUNT 则内部额外 unshare(CLONE_NEWNS)（不计入 applied_namespace_mask，只计 READ_ONLY_ROOT）。
5. READ_ONLY_ROOT：`mount(NULL,"/",NULL,MS_REC|MS_PRIVATE)` → 读 /proc/self/mountinfo 收集挂载点 → 对每个挂载点 `mount(mp,mp,MS_BIND|MS_REC)` + `mount(mp,mp,MS_REMOUNT|MS_BIND|MS_RDONLY)` → 重新读 mountinfo 统计 ro 挂载与 "/" 是否 ro；仅当 "/" 为 ro 才置位。实测 userns 下 bind 会 EPERM，但 remount-bind-ro 仍成功（与 util-linux `unshare -U -r -m` + `mount -o remount,bind,ro /` 一致）；失败则位不置 → admission 拒绝。
6. 凭据：非 USER ns 且 euid==0 时 `setgroups(0,NULL)`；`setresgid/setresuid` 到声明值并回读校验（不符 → 子失败，stage!=0）。
7. DROP_CAPS：**先** `PR_SET_KEEPCAPS=0` + 逐 cap `PR_CAPBSET_DROP` 并 `PR_CAPBSET_READ` 复核（需在 setuid 前持 CAP_SETPCAP），**后** setuid 之后 `capset` 仅保留 capability_mask 的 effective/permitted、inheritable=0，并回读确认；两者都成功才置 DROP_CAPS。Bnd 是否已清由父进程从 /proc CapBnd 复核。
8. NEW_PRIVS：`prctl(PR_SET_NO_NEW_PRIVS,1)` + `PR_GET`==1 → 置位；seccomp filter 安装本身需要 NNP，子进程若因 filter 安装了 NNP 会同时如实置 NO_NEW_PRIVS 位。
9. seccomp：已知 profile 名 `"no-network"/"deny-net"/"net-deny"` 安装 BPF（仅拦截 `socket` 系统调用，返回 EPERM；`PR_GET_SECCOMP>0` 才算成功）；未知 profile 名不安装、不置位（不谎报）；NO_NETWORK 位使用同一 filter，成功置位并记录 Seccomp=2。未做其他 profile 语义。
10. PID ns：由父进程 `clone(CLONE_NEWPID|SIGCHLD)`；子进程读 /proc/self/status 的 NSpid 项数≥2 才置 PID 位；父进程再独立以 ns inode + NSpid 复核。

### 3.3 错误/边界语义

- 参数/部署声明错误仍走原 `host_args` / `lvmps_deployment_validate`。
- clone/fork 失败：若 errno 为 EPERM/EINVAL/ENOSYS → `LV_E_OUT_OF_SCOPE / LV_REASON_OUT_OF_SCOPE / host.isolation_unavailable`（并保持 out.state=REFUSED）；否则 `host.spawn_failed`。
- 子进程报告 stage!=0（控制施加中失败，如 setresuid 失败）→ 杀子并返回 `LV_E_OUT_OF_SCOPE / LV_REASON_MODE_VIOLATION / host.isolation_not_applied`（不返回 RUNNING）。
- PID 命名空间的 init（内层 pid=1）对未安装 handler 的 SIGTERM 不响应；`host_terminate(SIGTERM)` 可能超时（如常保留责任），SIGKILL 可终止（测试以此验证）。这是 PID ns 语义，不是静默降级。
- 无特权宿主（测试内 fork 后 setuid(65534) 并 PR_SET_DUMPABLE=1）：PID ns clone 因缺 CAP_SYS_ADMIN 失败 → `host.isolation_unavailable` + REFUSED；READ_ONLY_ROOT 的 unshare(CLONE_NEWNS) 失败且 DROP_CAPS 的 bounding drop 失败 → 未被核验的声明位使 trust 判定 `deploy.os_permissions` + REFUSED。
- cgroup 语义：`entry_ref` 为部署所有者预先准备、宿主可写且已启用对应 controller 的 cgroup v2 目录；一个子进程只能属于同一层级的一个 cgroup，因此需要 memory+pids 等多项限额时应让多条声明指向**同一** `entry_ref`；不同目录会造成成员关系在核验时无法同时成立，从而按"未实际强制"REFUSE（本测试据此使用同一目录）。CGROUP_CPU 需父层 `subtree_control` 已启用 cpu（本机默认未启用，未做端到端 cpu.max 断言）；CGROUP_IO 无设备标识表达，返回未施加；`OTHER` 无宿主核验语义。

## 4. 验证证据

### 4.1 命令（WSL Ubuntu，仓库 `/mnt/c/Users/xingg/Desktop/lv-MPS`）

```
make BUILD=/var/tmp/lv-mps-m8-host v111-build
make BUILD=/var/tmp/lv-mps-m8-host v111-check
make BUILD=/var/tmp/lv-mps-m8-host LV_MPS_INTERNAL=1 /var/tmp/lv-mps-m8-host/v111/tests/unit/m8_isolation_host_test
timeout 90 /var/tmp/lv-mps-m8-host/v111/tests/unit/m8_isolation_host_test
# 回归（重新链接后逐个运行）：
timeout 120 .../tests/unit/m6c_host_spawn_test        # failed=0
timeout 120 .../tests/unit/m6c_host_control_test      # failed=0
timeout 60  .../tests/unit/m6c_trust_test             # failed=0
timeout 60  .../tests/adversarial/adv_m6c_trust_no_inference  # failed=0
.../tests/negative/neg_m6c_host_bad_anchor                 # exit=20 AUTH_MISSING side_effect=0
.../tests/negative/neg_m6c_trust_untrusted_same_process   # exit=20 MODE_VIOLATION side_effect=0
bash scripts/check-ascii.sh                           # OK ascii: 185 files
```

### 4.2 结果

- `m8_isolation_host_test`：**53 PASS / failed=0 / exit 0**（完整输出：`audit/implementation/v111-m8-isolation-test.log`）。
- `v111-check`：contract check PASS 172；52 个公共头 standalone PASS。
- `check-ascii.sh`：OK ascii: 185 files。
- M6c host/trust 回归：上述 4 个 executable `failed=0`；2 个 negative 精确退出码/唯一结果行（20/20）。
- 未跑全量 `v111-test`：本轮只对本 lane 的测试与受影响 M6c 回归负责；全量由 lead/独立验证复跑。构建目录为独立 `/var/tmp/lv-mps-m8-host`。

### 4.3 测试覆盖（m8_isolation_host_test 的 53 项 CHECK）

1. 未知 seccomp profile（untested profile-not-installed-here）：REFUSED、`deploy.os_permissions`、无 RUNNING、running_children 不变。
2. INDEPENDENT untrusted 声明 SECCOMP 但未生效：哪怕 trust.c 最低要求已满足，后检仍 REFUSE `deploy.os_permissions`（防静默降级）。
3. 不存在的 cgroup 路径：REFUSED `deploy.observation_not_enforcement`，applied_resource_entries=0。
4. 无特权调用者（fork+setuid 65534）：PID ns → `host.isolation_unavailable` + REFUSED；READ_ONLY_ROOT（同时 DROP_CAPS 无法施加）→ `deploy.os_permissions` + REFUSED；无 RUNNING。
5. INDEPENDENT untrusted（NNP|DROP_CAPS, uid/gid 65534, RLIMIT_NOFILE 256, /bin/sleep）：RUNNING；/proc Uid/Gid 4 项=65534；NoNewPrivs=1、Seccomp=0；CapEff/Prm/Bnd/Amb=0；limits soft=256；6 个 ns inode 全与宿主相同；evidence 与 FNV 摘要一致；SIGTERM 可终止。
6. USER+PID ns（无 RO/seccomp）：RUNNING；user/pid ns inode 不同、net/mnt/ipc/uts 相同；NSpid 外/内两项且末项=1；父/子 Uid/Gid 观测一致为 65534；NoNewPrivs=1、Seccomp=0；SIGKILL 终止 PID1。
7. seccomp no-network + CPython 子进程：Seccomp=2；子进程 `socket.socket()` 输出 `SOCKET_ERR 1`（EPERM）且无 `SOCKET_OK`；正常 exit 0。
8. **全沙箱**（ISOLATED，NNP|DROP_CAPS|SECCOMP|NO_NETWORK|READ_ONLY_ROOT + USER|PID|NET|IPC|UTS|MOUNT，uid/gid 65534，RLIMIT 256，/bin/sleep 4）：RUNNING；/proc Uid/Gid=65534；NoNewPrivs=1；Seccomp=2；能力集全 0；6 个 ns inode 全不同；NSpid 内层=1；root "/" 在 mountinfo 中为 ro（父进程读取）；limits=256；evidence 中 root_ro=1、ro_readonly≥1、nspid_count≥2；仍在运行后 SIGKILL 可终止。**该子进程自身也实际处于只读根**（父用 /proc/<pid>/mountinfo 独立确认；子侧 /tmp 在 remount 后不可写）。
9. cgroup v2：测试创建 `/sys/fs/cgroup/lvmps-m8-<pid>-mem`（同一目录用作 memory+pids 两条声明）：声明 CGROUP_MEMORY 67108864、CGROUP_PIDS 16（REQUIRED|ENFORCED_BY_OWNER）；RUNNING 且 applied_resource_entries=2；父进程回读 memory.max=67108864、pids.max=16，cgroup.procs 含子 pid，/proc/<pid>/cgroup 路径位于该 cgroup；SIGTERM 正常终止。说明 cgroup 限额与成员关系是**实际写入并由父进程独立核验**而非声明计数。
10. host stop/close 清理、list_processes 语义。

### 4.4 阈值/不确定性

- 全沙箱测试中 ro 挂载计数依赖 WSL 当前挂载数量（本次 ro_total=121、ro_readonly=27，只断言 root_ro=1 且 ro_readonly≥1，不硬编码数量）。
- 本机以 root 运行，因此 USER/PID ns、mount ns、RO root 均能实际成功；非 root/其他内核配置下的失败路径由测试 4 以 setuid(65534) 辅助进程覆盖（fail closed）。若未来内核禁止非特权 userns 等，同一路径会按未施加位 REFUSE，不会静默降级。
- 测试中直接读取 /proc/<pid> 事实作为独立 oracle；没有使用实现侧预期表以外的假数据；被测对象是真实 fork/clone/exec 子进程（/bin/sleep、/bin/true、/usr/bin/python3）。
- 证据结构 `host_iso_evidence` 为 host.c 与测试共用的固定布局（两侧各自定义）；公共 ABI 未变，不构成对外接口承诺。

## 5. 未覆盖 / 限制（必须保留）

- **仅本实现侧测试**：独立验证（m8-verifier/task-69）未执行；不关闭 MPS-12/17/48/49/51 或任何 G 门；不宣称生产可用。
- **cgroup CPU/IO**：CGROUP_CPU 写 `cpu.max="<limit> 100000"` 的代码与父读回校验已实现，但本机 root subtree_control 默认未启用 cpu（我未把启用状态留作前提），未做端到端 cpu.max 断言；CGROUP_IO 不支持（不会计数/会拒绝）。cgroup 目录由部署 owner 预建并可写；host 不负责创建/删除 cgroup 或启用 controller。
- **seccomp 仅 no-network 族**：仅 `"no-network"/"deny-net"/"net-deny"` 三个等价名安装"拒绝 socket()"过滤器；其它 profile 名一律不安装并按未施加处理；未实现 allowlist 型严格 profile。filter 的 socket() 阻断已由子进程实测（EPERM），但未对其它系统调用/多线程 TSYNC 做断言。
- **命名空间范围**：USER ns 仅支持声明 uid==euid 且 gid==egid 的映射；root 宿主用 0..65535 恒等范围映射，非 root 宿主只能声明自身 uid/gid。未支持多 id 映射、嵌套 userns 策略、cgroup namespace、时间 namespace。
- **PID ns 进程退出/信号**：init 对未处理 SIGTERM 不响应属内核语义；host 仍按原 stop 超时/保留责任处理。
- **未验证**：并发多 supervisor 线程（host 公共函数无内部加锁，沿用 M6c 的调用方串行假设）；restart_control/rebuild 与本隔离全沙箱的组合（M6c 回归已有真实 /bin/sleep 控制进程）；性能/热路径/N-10N（M8.B 负责）；seccomp/ns 之外的内核 LSM；容器/seccomp 外部策略对本测试的影响。
- **环境副作用**：调试时在 WSL 中创建的 `/tmp/userns_probe*`、`/tmp/m8-*` 为临时文件，不属于交付；`/sys/fs/cgroup/lvmps-m8-*` 由测试清理。未修改项目外持久配置（root subtree_control 已复查为 `memory pids`）。

## 6. 冻结 SHA 清单（本轮实现，供 verifier 对照）

源与构建产物（`sha256sum`，2026-12-19 本轮最终运行）：

```
6cb27d5aa5645500203840667d8e8473a2770262116d7ecefc2763a29583e53b  src/v111/kernel/host/host.c
856c147152784073ecfb52c057d0eeeef73f8b94372b1149a6c1dbbdcf7f2d69  tests/v111/unit/m8_isolation_host_test.c
280ec15c190dbce93801cbc6a3dfa391b5a8c36c434ab20afd53e806632a2b1f  /var/tmp/lv-mps-m8-host/v111/liblvmps_v111.a
5bebd2ce7874277b4ba6c27be0b758a2e71cddfd1b2db9ff81e742c3673aa719  /var/tmp/lv-mps-m8-host/v111/obj/kernel/host/host.o
7a190a3af0dc16a875630fa5ec3f1c937cb9f78bb4a7c848c67c547e2c531d25  /var/tmp/lv-mps-m8-host/v111/tests/unit/m8_isolation_host_test
360eb27c2f93d434a1879c14b5e085f2c88c43057dbb0387ba2a8bb18806aa83  /var/tmp/lv-mps-m8-host/v111/libcic.a
```

说明：`liblvmps_v111.a` 为全树归档，其它 lane 后续改动/重编会改变其 hash；`host.o` 与两份源文件 hash 是本切片的权威冻结口径。测试二进制对应上述 lib（本次链接产物）。未改公共头（52 头未变）。

## 7. 契约解释/待 lead 确认

1. **`record.evidence` 语义**：本实现把 `record.evidence` 用作宿主实际 OS 观测证据（kind=VERDICT、version=0x4d384131、固定 200B 结构、FNV-1a64 digest），不再透传 `spec->evidence`（spawn 请求里仍有该字段、结构未变）。现有 M6c 测试未依赖 `record.evidence` 透传；若 lead 认为需保留透传，请裁定。
2. **cgroup 多入口共用目录**：多个资源入口（memory+pids）应指向同一 cgroup 目录；不同目录无法让同一进程同时属于两者，按未施加拒绝。请确认该语义可作为运维约束写入契约解释。
3. **USER ns 映射**：root 宿主写 `0 0 65536` 恒等范围（子进程可 setresuid 到声明 uid 并在父/子 /proc 中一致显示 65534）；非 root 宿主仅允许声明自身 uid/gid 且 uid==euid、gid==egid，并尝试写单行自身映射；若内核拒绝非特权父进程写 map 则返回 `host.isolation_unavailable`（fail closed，本轮未验证非 root USER ns 成功路径）。声明 euid/egid 不同的 USER ns 组合按 args 错误拒绝。
4. `host_postcheck_declared` 将"声明了但实际未生效"的 OS 位/命名空间位/资源入口在 ADMIT 之后收紧为 REFUSE（`deploy.os_permissions` / `deploy.resource_not_enforced` / `deploy.observation_not_enforcement`），没有修改 trust.c 的公共行为；这是对 host.h "explicitly requested isolation that cannot be achieved is refused" 的实现。若 lead 认为 trust.c 应承担该检查，需要改 trust.c（公共头不改亦可，但属于 trust lane）再统一。

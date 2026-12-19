# M8 外部依赖登记（MPS-18 切片）

| 依赖 | 用途 | 形态/假设 | 失效时行为 | 前提移除验证 |
|---|---|---|---|---|
| Linux `/proc/<pid>/{status,limits,cgroup,ns/*,fd}` | 父进程独立观察实际隔离事实 | WSL2 Linux 6.18；/proc 已挂载 | 缺字段/不可读 → 对应检查 blocked（不计 pass），不得以 record 自报顶替 | 用不存在的 pid/权限拒读观察 fail-closed |
| 非 root uid 65534 (nobody) | uid/gid 降权实际强制 | /etc/passwd 存在；root 可 setresuid | 不可切换 → 子进程报告失败 → host REFUSE | 探针检查 /proc Uid 实际值；不支持则 blocked |
| seccomp filter（prctl SECCOMP_MODE_FILTER） | NO_NETWORK/Seccomp 实际强制 | WSL2 内核支持；root 进程可安装 | prctl 失败 → applied 位不置 → admission REFUSE | 无 seccomp 能力时 P01/P02 对应项 blocked/fail-closed |
| capabilities capset/PR_CAPBSET_DROP | DROP_CAPS 实际强制 | root 进程可调用 | 失败 → 不置位 → REFUSE | /proc CapEff/CapBnd 核对 |
| cgroup v2 控制器（memory/pids） | 资源入口实际强制与限额 | `/sys/fs/cgroup` 可写，`cgroup.subtree_control` 含 memory pids（2026-12-19 实测） | mkdir/写限额/join 失败 → 资源入口未强制 → REFUSE 或该项 blocked | 删除临时 cgroup；`/proc/<pid>/cgroup` 与 memory.max/pids.max 核对 |
| RLIMIT_AS/RLIMIT_NOFILE | 资源入口实际强制 | 子进程 setrlimit 可设 | 设失败 → observed_only=1 → REFUSE | /proc/<pid>/limits 核对 |
| namespaces unshare(CLONE_NEWNET/NEWIPC/NEWUTS/NEWNS) | 命名空间隔离实际强制 | WSL2 root 可 unshare（-n/-Ur 实测可用） | unshare 失败 → applied 补集 → REFUSE（若必需） | /proc/<pid>/ns/* inode 与父不同核对 |
| CLONE_NEWUSER/CLONE_NEWPID | 声明 USER/PID ns 的负例 | 实现未直接施加（需映射/二次 fork） | 未实际 → REFUSE，不宣称 | 预期 REFUSE；若 RUNNING 则必须 /proc ns 不同 |
| `rwlock/mutex/clock_gettime` libc 动态符号 | 热路径拦截计数 | glibc 动态链接；LD_PRELOAD/--wrap 可截获 | 拦截器失效（计数为 0 而对照未上升）→ 判 fail（插桩无效） | 变异对照：探针内显式 malloc/clock_gettime 必须被计数 |
| `strace`（/usr/bin/strace） | 独立系统调用增量复核 | 已安装；ptrace 可用（实测存在） | 不可用 → syscall 复核项 blocked；仅保留拦截器计数并注明范围 | `strace -c true` 自检 |
| `objdump/readelf/nm` (binutils) | 静态可达/禁入符号分析 | 已安装 | 缺失 → EU7 blocked | 工具自检 |
| RDPMC/RDTSC 与 TSC 校准 | 逐操作延迟采样 | x86_64 WSL2；rdtsc/rdtscp 可用 | 不可用 → 用 clock_gettime(CLOCK_MONOTONIC_RAW) 批量计时并注明精度限制 | 与 wall-clock 1s 校准比较 |
| taskset CPU 亲和 | 降低迁移噪声 | 12 vCPU WSL2 | 失败 → 记录未固定并注明噪声 | 读 sched_getaffinity |
| `sys/fs/cgroup` 临时目录 `/sys/fs/cgroup/lvmps-m8v-*` | cgroup 限额夹具 | root 可创建/销毁 | 遗留清理：探针/运行器 end 清理；不触碰他人 cgroup | 运行前后 ls 对照 |
| m8-perf 内部诊断头 `src/v111/internal/diag/perf_internal.h` | 仅可观测性属性探针 P04 | 内部非公共 ABI；可能变更 | 缺失/不匹配 → P04 blocked，不计 pass | 不用于公共契约外推 |
| CPython3 / gcc 11.4 | 运行器/探针编译 | WSL Ubuntu 22.04 | 编译失败 → fail（非 blocked） | 环境记录 |
| 真实 GitHub Releases/签名/断电/目标硬件 SLO | **不在 M8 范围/未覆盖** | U2/U3/U4/U9 | 不适用 | 不登记为已实现 |
| 真实目标硬件/隔离独占核 | **未覆盖** | WSL2 虚拟化共享 CPU | 只报本机观测 | 不宣称目标 SLO |

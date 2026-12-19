# O1 真实 OS 隔离准入与实际强制（M8 独立 oracle）

- 依据：D13 v1.11 §11.2–11.3/§14/附录 C MPS-51；P-010；P-013 D3/D4/D6；冻结头 `kernel/{host,trust,process}.h` 的字段与注释；T5 MPS-51/17。
- 独立性：只以公共 ABI 返回的 `lv_process_record`/`lv_deployment_decision` 与探针父进程从 `/proc/<pid>` 独立读取的 OS 事实为证；不读实现内部状态、不信子进程自报作为唯一证据。

## O1.1 不可信部署的最低条件

`trust_class=UNTRUSTED` 的组件必须：独立或隔离进程（`isolation_form>=INDEPENDENT_PROCESS`）、最小 OS 权限、至少一个实际强制的资源入口（`ENFORCED_BY_OWNER`，非 observation-only）；以上缺一即 REFUSE，且不得产生 RUNNING 记录/存活子进程。

## O1.2 正向：RUNNING 必须与实际 OS 事实相符

对探针自编译的 helper（独立二进制，部署制品摘要由探针按文件字节 SHA-256 计算）以 UNTRUSTED/ISOLATED_PROCESS 部署，声明
`NO_NEW_PRIVS|DROP_CAPS|SECCOMP|NO_NETWORK`、uid/gid=65534、capability_mask=0、seccomp_profile_ref 为受支持 profile、namespace NET|IPC|UTS、RLIMIT_AS/RLIMIT_NOFILE 与 cgroup 资源入口。RUNNING 后，探针在父进程独立读取：

| 记录字段 | 独立 /proc 事实（oracle） |
|---|---|
| `applied_os_flags & NO_NEW_PRIVS` 且 `admission.no_new_privs_enforced` | `/proc/<pid>/status` 的 `NoNewPrivs:` == 1 |
| `applied_os_flags & SECCOMP` | `Seccomp:` == 2 且 `Seccomp_filters:` >= 1 |
| `applied_os_flags & DROP_CAPS` 且 `capability_mask==0` | `CapEff`/`CapPrm`/`CapInh` == 0；`CapBnd` 已清（DROP_CAPS 后为 0） |
| uid/gid 降权 | `/proc/<pid>/status` 的 Uid/Gid 四元组 == 65534 |
| `applied_namespace_mask` 的每个已声明位 | `/proc/<pid>/ns/{net,ipc,uts,mnt,user,pid}` inode 与父进程不同 |
| `applied_resource_entries >= 2` | `/proc/<pid>/limits` 的 Max open files/Max address space 为声明值；`/proc/<pid>/cgroup` 含探针创建并设限的 cgroup 路径；cgroup 的 `memory.max`/`pids.max` 为探针写入值 |
| `isolation_form == ISOLATED_PROCESS` | 进程为独立 pid（!= 父 pid），`admission.decision==ADMIT`、`observed_only==0` |
| `evidence` | 非空（支持性观察；不是权威） |

另由 helper 自身在降权后尝试：(a) `socket(AF_INET,SOCK_STREAM,0)` 必须失败 `EPERM`（seccomp/no-network 的实际效果）；(b) `setuid(0)` 必须失败；(c) 只读打开 `/etc/shadow` 必须失败 `EACCES`（uid 65534）。helper 结果经显式继承的管道 fd 读取；探针同时核对 /proc 事实，不以 helper 自报单独作为隔离证据。

## O1.3 负向：不可强制或不可观察的声明必须 REFUSE

对以下每种声明，`lvmps_host_spawn` 必须返回非 OK，`out.state != RUNNING`，`out.admission.decision==REFUSE`（或调用前被明确拒绝），且无存活子进程、宿主 `running_children` 不增：

1. UNTRUSTED + SAME_PROCESS / MANAGED_PROCESS：`deploy.isolation_required`（MPS-51 信任/隔离轴）。
2. UNTRUSTED + UNRESTRICTED mode_axis + SAME_PROCESS：仍拒绝隔离；`mode_trust_conflation` 位必须置位（非受限不能顶替隔离）。
3. 声明 `READ_ONLY_ROOT`：若未真正只读根则 REFUSE（`host.isolation_not_applied`/`host.isolation_insufficient`/`deploy.*`）；若 RUNNING，必须观察到 record 含 READ_ONLY_ROOT 位、`/proc/<pid>/ns/mnt` inode 与父不同、且 helper 在 `/tmp` 创建写文件失败 `EROFS`（errno=30）；不得只声明。
4. 声明 USER 或 PID namespace：若未实际施加则 REFUSE；若 RUNNING 则必须观察到 `/proc/<pid>/ns/{user,pid}` inode 与父不同且 record 对应位存在（本机 WSL2 root 实测可真正施加；因此探针接受“真实施加→RUNNING”或“未施加→REFUSE”，不接受未施加却 RUNNING）。
5. 未知 seccomp profile 引用：无真实 `Seccomp==2`（且 record SECCOMP 位）不得 RUNNING；否则必须 REFUSE（实际冻结实现为 REFUSE）。
6. 必需的资源入口 cgroup 路径不存在 / 不可写：不得 RUNNING（`observed_only` 必须为 0 才可 ADMIT）。
7. 必需资源入口 kind=OTHER（无法强制）：不得 RUNNING。
8. 不可信 + 缺最小 OS 权限（仅 NO_NEW_PRIVS，无资源入口）：不得 RUNNING。

所有负例必须满足“非超时/非信号退出/非启动失败”：以返回三元组与 out 记录为准；且杀死后 `kill(pid,0)!=0`。

## O1.4 限制

- 仅验证本机 WSL2 内核（root 运行）实际观察得到的强制；不宣称任意内核/容器配置上的隔离强度。
- 含本机 root 下 USER/PID namespace 的实际施加核对（`/proc/<pid>/ns/*` inode 与父不同）；非 root USER ns 映射/root 之外的部署权限不在本机验证；环境能力缺失时对应检查项记 blocked，不计 pass。
- 冻结实现（m8-isolation 2026-12-19）在本机 root WSL2 下真实施加 READ_ONLY_ROOT（mount ns remount ro）、USER/PID/NET/IPC/UTS/MOUNT namespace；探针按实际事实接受，不把它们预设为 REFUSE。无权限调用者的 REFUSE 场景（setuid nobody 后 PID ns / READ_ONLY_ROOT）在实现侧测试；独立探针 P02 以深路径负例（不存在 cgroup、kind=OTHER、缺资源入口、缺 OS perms、observed_only、mode_trust_conflation）覆盖。
- 绝对隔离（内核 0day、硬件侧信道、共享内核攻击面）不在验证范围。

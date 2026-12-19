# M6c 外部依赖登记（MPS-18 切片）

| 依赖 | 用途 | 形态/假设 | 失效时行为 | 前提移除验证 |
|---|---|---|---|---|
| 系统 `git` CLI | update 的 kernel repo 提交/CAS/历史；M6b git 已验 | Linux 可执行、标准仓库 | git 操作失败/未知→update 显式拒绝或 commit_unknown；不报成功 | 可在 real-abi 环境以 PATH 移除 git 观察（若实现依赖 PATH；否则记录为静态依赖） |
| POSIX 文件系统（/var/tmp, fsync/rename） | store/artifact/staging/git 落盘 | WSL2 ext4；断电耐久 U3 未覆盖 | 写失败/同步失败不报完成 | 只读目录/空间故障（若公共 ABI 可注入） |
| POSIX Unix 域套接字 `SOCK_SEQPACKET` | xproc/control 通道 | Linux 同机；runtime 目录不被无关主体可写（部署前提，host 报告 §2.3/§5 未做权限校验） | 连接/发送失败显式 NOT_READY/xproc.* | 无监听 socket→NOT_READY（实现负例已有；探针复验） |
| `SCM_RIGHTS` + pipe/memfd | fd 传递；shm 区域 | Linux；`memfd_create` | 接收容量不足关闭 fd；attach 拒 | 无（本机可用） |
| `SO_PEERCRED` + `/proc/<pid>/stat` starttime | 传输层身份推导与 PID 复用防护 | Linux /proc；对端进程存活 | 无法推导→xproc.peer / host.process_unknown | /proc 非 Linux 则不可运行（探针在 WSL Linux 运行；Windows 结果不算） |
| `/bin/sleep`、`/bin/true` | host 控制/worker 真实子进程与摘要校验 | coreutils 存在 | 缺失→探针记 blocked（不记 pass） | 登记；real-abi 前检查存在性 |
| `fork/execve/waitpid/kill` + `setresuid/gid`、`prctl`、`seccomp` BPF、`unshare`、cgroup.procs、`setrlimit` | host 施加隔离/权限/资源入口并回报实际值 | 非 root/受限容器下部分能力不可用 | 不可用→admission REFUSE、无 RUNNING 记录（fail closed）；**不**声称已强制 | P04 只以实际观察到的 RUNNING/REFUSED 为证据；未强制项不宣称 |
| CPython3 / gcc 11.4 | 运行器/探针编译 | WSL Ubuntu 22.04 | 编译失败→fail（非 blocked） | 环境记录 |
| M6b 存储/制品/git/recovery 公共入口 | update 的 store/git/artifact/retire；rebuild 的 recovery | 已由 M6b real-abi 验证（其 signoff run） | 缺失→探针 blocked/fail | 不在 M6c 重证 |
| 真实 GitHub Releases / 签名密钥 / 验签 | **未使用**（U2/U4 外部未覆盖） | 设计：底层不验签 | 不适用 | 不登记为已实现 |
| 断电/介质耐久 | **未覆盖**（U3） | WSL 不保证 | 不适用 | 不登记为已完成 |
| 真实多机/网络分布式 | **不支持**（D13 §11.2） | 不承诺 | 不适用 | — |

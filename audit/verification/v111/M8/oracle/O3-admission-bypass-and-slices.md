# O3 不可信不可绕过与多进程切片（MPS-12/48/51 的 M8 切片）

- 依据：D13 §10.4/§11.2–11.3/§14/附录 C；P-010；P-013 D4/D6；M6c 出口评审（P06/U-REBUILD-FULL 未关闭）。

## O3.1 信任/隔离两轴与不可信不可绕过（MPS-51 切片）

1. `trust_class`、`isolation_form`、`mode_axis` 相互独立：`mode_axis=UNRESTRICTED` 不能把 UNTRUSTED 改成可信或免隔离；`mode_axis=RESTRICTED` 也不自动隔离。
2. UNTRUSTED 声明 SAME_PROCESS/MANAGED_PROCESS → REFUSE；`deploy.mode_trust_conflation` 只在 mode 被用作隔离替代时置位。
3. 实际强制不足（observed_only、缺资源入口、缺 OS 标志）→ REFUSE；无 RUNNING 记录；无静默降级到同进程/托管进程。
4. 被 spawn 的隔离 helper 不能通过自身代码绕过：其 socket/setuid/敏感文件访问被 OS 控制阻断（P01）；它无法取得 host 内存/指针/父进程 fd（继承 fd 仅显式 stdio；control_fd=-1，/proc/self/fd 核对）。
5. 可信组件（TRUSTED_HOST + SAME_PROCESS）的托管路径仍可在 host 进程以受控方式运行（M8 不把隔离要求强加给已信任插件）；但同进程不宣称不可信隔离。

## O3.2 真实多进程分离（MPS-12 切片）

1. 控制进程与隔离工作进程是不同 pid；各自有独立 identity；工作进程在地址空间/权限上独立于控制进程。
2. 杀死/终止控制进程后，隔离工作进程仍存活并继续运行（不由控制进程代持其生命周期），`lvmps_host_status.control_running=0` 而 worker 仍 RUNNING；不存在自动重复启动/重复执行。
3. 重启控制进程后新控制 pid 与代 > 旧代；旧 pid 不再存活；worker pid 不变（存活者不重跑）。该切片不验证完整 rebuild 的恢复绑定/对账（属 M6c P06/U-REBUILD-FULL，仍未实现）。
4. 非可信 worker 不在 host 进程内运行：其 pid != host 进程 pid，且 `/proc/<pid>/status` 的 Uid/Seccomp 等与 host 不同。

## O3.3 MPS-48 边界

M8 不实现/不验证 recovery-integrated rebuild publish 门（P06 blocked，U-REBUILD-FULL）；不关闭 MPS-12/48 整项。任何 M8 结果只作切片证据。

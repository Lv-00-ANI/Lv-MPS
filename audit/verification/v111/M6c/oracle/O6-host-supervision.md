# O6 Stage-0 监督 / spawn oracle

依据：D13 §10.6、§11.2–11.3；P-013 D6；T5 MPS-12/29/48/49；冻结 `host.h` L15–L126、L347–L432。

## 1 host 生命周期

- `lvmps_host_create`：要求 arena/非零 realm/boot generation/runtime_dir/store/operator_anchor/deployment（host 自身为可信）/control ops+handle/clock、max_children∈[1,128]、max_restarts∈[0,8]；非法/缺字段→LV_E_INTERNAL（host.args）等；成功不 spawn 任何进程。
- `lvmps_host_close`：不静默杀死运行中子进程，不把未决工作报完成；应先 `stop`。stop 后 state=STOPPED、control_running=0。
- 参数越界/未授权 anchor/部署不合格→拒绝（host.operator_anchor / host.deployment_refused / host.args）。

## 2 控制代唯一与重启 fence

- `lvmps_host_allocate_control_generation` 经 kplug.control 持久分配；连续调用严格递增（g2>g1）且不复用；失败不返回代。
- `lvmps_host_start_control`：仅 CONTROL_INITIAL；spec.control.generation 必须为已分配的代；已有 live control→`LV_E_NOT_READY` + `host.control_running`；成功→record.state=RUNNING、role=CONTROL、control.generation=分配值、identity.control_generation 一致、identity.pid>0、artifact_verified=1；host status: control_running=1、control_restarts=0。
- `lvmps_host_restart_control`：先 fence/终止旧控制并确认（旧进程不再存在 / 不能再发命令）；确认失败→`host.old_control_unconfirmed` 且**不** spawn 新控制。成功场景：旧控制进程被终止（kill(oldpid,0)!=0，或 /proc/<oldpid> 不存在；探针在重启返回后独立核对），新控制 pid≠旧 pid、新代 > 旧代且 != 旧代、state=RUNNING、host.control_restarts 递增、old_control_isolated=1。
- 重启时 spec.control.generation=0（由 host 分配）或新鲜分配值；传入陈旧/重复代→`LV_E_NOT_READY` + `host.control_gen`，且**不得**误杀/终止当前运行控制（旧控制仍 RUNNING）。
- 控制进程自然退出（未 restart）后：status 观察 control_running=0；再次 start/restart 得到更大新代；旧代永不复用。
- 任一时刻不能存在两个被 host 报告为 RUNNING 的有效控制进程（以 host 列表/status 与真实 pid 存活双核对）。

## 3 spawn（worker / isolated / candidate）

- `lvmps_host_spawn` 处理 WORKER/ISOLATED_WORKER/CONTROL_CANDIDATE；CONTROL_INITIAL/RESTART 必须用 start_control/restart_control（否则拒绝）；STAGE0 不能被 spawn（拒）。
- 显式 argv/envp/cwd（无 shell、无隐式环境继承）；argv[0]/argc 合法；artifact_path 必须存在且摘要与 artifact_digest 一致（摘要不符→拒绝 host.artifact，不产生 RUNNING 记录）；未提供摘要且部署/角色要求验证→拒（以头为准）。
- 部署准入：部署记录经 operator anchor + trust 规则检查；被拒（REFUSE）→终止子进程并返回非 LV_OK（host.deployment_refused / deploy.*），**不返回 RUNNING 记录**。
- ISOLATED_WORKER 或 UNTRUSTED 部署：必须独立/隔离进程形态 + 最小 OS 权限 + 实际强制资源入口；若当前环境无法达到（声明/实际不满足）→必须拒绝（host.isolation_required / host.isolation_insufficient / host.isolation_not_applied / host.isolation_unavailable），不得静默降级为同进程或较弱隔离、不得创建 RUNNING 记录；探针对应核对：out record 非 RUNNING、host list 中无该 pid RUNNING、子进程若已 fork 则已被终止。
- 可信 WORKER 正例：/bin/sleep 作为 worker 经真实摘要校验与部署 ADMIT，record.state=RUNNING、artifact_verified=1、identity pid>0/start_time>0；host list/status 计数一致；wait/terminate 后退出状态/记录正确（terminate SIGKILL→进程不再存在；wait 返回 EXITED 或 FAILED 之一并带退出码/信号）；对 pid 复用/身份不符的 terminate/get_process 拒绝（STALE_HANDLE host.process_unknown / host.pid_reuse）。
- 失败/拒绝的 spawn 不得留下 RUNNING 记录；max_children 上限→ARENA_FULL/POOL_FULL + host.capacity。
- 受控退出后不得盲目以原权利重启 worker（host 不做隐式重启；探针只验无自动新 RUNNING）。

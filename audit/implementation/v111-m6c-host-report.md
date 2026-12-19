# lv-MPS M6c.B 宿主/进程/通道/重建/信任隔离实现报告（task-62）

| 项 | 内容 |
|---|---|
| 任务 | task-62：M6c.B 宿主/进程/通道/重建/信任隔离实现 |
| 执行者 | m6c-host（lead 委派） |
| 日期 | 2026-12-19 |
| 状态 | 实现 + 实现侧测试完成；未提交、未推送；不关闭任何 MPS 整项/G 门 |
| 设计依据 | D13 v1.11 §9.5/§10.4/§10.6/§11.2–11.3/§12/§18；P-013 D6/D7/D10；M6c 冻结头 host.h/process.h/trust.h/update.h；M6c 契约评审（D-7/D-8/D-9/D-10/D-12/D-13）；架构报告 §13/§18 |
| 写区 | src/v111/host/**、src/v111/kernel/process/**、src/v111/internal/{host,process}/**、src/v111/plugins/initial/kplug_control.c、tests *m6c_host*/*m6c_process*/*m6c_trust*、本报告 |
| 未改动 | 公共头 include/lvmps/**；Makefile/scripts/harness；旧 src/tests/examples；external/；D13/提案；未 commit/push/reset/checkout |
| 构建 | WSL Ubuntu 22.04，gcc 11.4.0；独立 BUILD=/var/tmp/lv-mps-m6c-host；`make v111-build` 产出 liblvmps_v111.a，13 个 kplug .so（含 kplug_control.so） |

## 1. 交付物

| 文件 | 内容 |
|---|---|
| src/v111/host/trust.c | `lvmps_trust_anchor_validate`、`lvmps_deployment_validate`、`lvmps_deployment_requirements`、`lvmps_deployment_check`（锚/两轴独立/实际强制/拒绝位/恒 0 字段） |
| src/v111/host/host.c | `lvmps_host_*`（13 函数）：真实 fork/exec、artifacts SHA-256、OS 控制施加与**实际值回报**、admission 后拒绝即杀、控制代唯一/start/restart 先 fence、wait/terminate/get/list/status/stop/close/admit |
| src/v111/kernel/process/xproc.c | `lvmps_xproc_*`：Unix SOCK_SEQPACKET 域套接字、LVMPS-XF 显式小端线编码（8B magic+版本+codec+字段+FNV 校验）、SCM_RIGHTS fd grant 元数据、SO_PEERCRED+/proc starttime+本地登记推导 sender、deadline/sender/容量拒绝 |
| src/v111/kernel/process/control_core.c | kplug.control 核心：open/close、持久单调控制代（store journal，AT2）、初始发布、控制记录观察、authorize_command、统计；持久 publish 记录与重开恢复 |
| src/v111/kernel/process/control_steps.c | 控制端点交接 6 步（prepare→inner_stable→transfer→switch→release，abort 仅 switch 前）与元进程重建 6 步（begin 先 fence→classify→recover→publish→finish，abort 仅 publish 前且旧代保持 fenced）；takeover list 规范 digest；真实调用 recovery.h |
| src/v111/kernel/process/control_remote.c | 远程面孔、最小授权证明（holder-bound/单操作/期限/不替代本地 gate）、四态结果 ACCEPTED/EXECUTED/UNKNOWN + 重复 op 拒绝 + query_call、共享内存 grant/attach/revoke/close（memfd、inode 校验、权限/所有者/世代/撤销） |
| src/v111/kernel/process/control_ops.c | `lvmps_control_ops_v1` 33 操作表（open 带 void*ctx，其余按冻结头签名） |
| src/v111/plugins/initial/kplug_control.c | kplug.control 内核 C 插件包装（plugin id hash 0x9f8009b32683fc31） |
| src/v111/internal/process/{process_internal.h,control_internal.h} | 内部契约：call body 编码、local identity 访问、takeover digest、control 服务内部结构 |
| tests/v111/unit/m6c_trust_test.c | 信任锚/部署校验/需求/ADMIT-REFUSE/恒 0/签名证据/两轴/资源入口 30+ 断言 |
| tests/v111/unit/m6c_process_xproc_test.c | 真实 socketpair 域套接字、SCM_RIGHTS、sender 推导、deadline/容量/sender 拒绝、fork 子进程真实对端 |
| tests/v111/unit/m6c_process_control_test.c | 真实 store + control ops：代分配/交接 6 步/abort/重建 fence-classify-abort/命令准入/面孔/证明/四态/重复 op/shm/统计（约 70 PASS） |
| tests/v111/unit/m6c_process_rebuild_test.c | 真实 kplug.control + 真实 recovery.h + 真实 store/git：begin→classify(ALIVE)→recover(COMPLETE)→publish→finish；旧代命令拒绝、新代接受、存活不重授、`old_released` |
| tests/v111/unit/m6c_host_spawn_test.c | 真实 /bin/sleep、/bin/true：artifact digest、apply/回报实际隔离、admission、REFUSED 不产生 RUNNING、wait/terminate/pid-reuse/stop/close |
| tests/v111/unit/m6c_host_control_test.c | 真实 control ops + /bin/sleep 控制进程：allocate→start_control、重复 start 拒绝、杀掉后 restart 新代、活旧控制先 fence 再新代、陈旧显式代先拒绝不 fence |
| tests/v111/negative/neg_m6c_trust_untrusted_same_process.c | 负例：untrusted + same-process + UNRESTRICTED → REFUSE（MODE_VIOLATION，exit 20） |
| tests/v111/negative/neg_m6c_host_bad_anchor.c | 负例：坏 operator anchor → host_create 拒绝（AUTH_MISSING，exit 20） |
| tests/v111/negative/neg_m6c_process_connect_closed.c | 负例：无监听 socket 连接 → NOT_READY（exit 30） |
| tests/v111/adversarial/adv_m6c_trust_no_inference.c | 对抗：模式/签名/锚存在/语言/来源不能制造信任；lower 恒不验签 |

## 2. 实现要点与不变量

### 2.1 信任/隔离（trust.c）
- 两轴独立：`mode_axis` 与 `trust_class/isolation_form` 分开；untrusted 永远至少要求 INDEPENDENT_PROCESS，managed/same-process 一律 REFUSE（`deploy.isolation_required`），unrestricted 叠加 `mode_trust_conflation`；受限也不被当作隔离。
- 锚/声明：`lvmps_trust_anchor_validate` 只做形状/一致性/过期（wall clock 仅用于部署过期）；`lvmps_deployment_check` 要求 operator_anchor 与声明 `trust_anchor_ref`/`operator_id`/可选 fingerprint 相符，否则 REFUSE（`deploy.trust_anchor_mismatch`）；候选自带 anchor/record 从不作为权威。
- 实际强制：`lv_isolation_applied` 的 `observed_only`、缺 `VERIFIED`、`no_new_privs_enforced/seccomp_enforced` 与 applied bits 不一致、资源入口数不足均 REFUSE（`deploy.observation_not_enforcement`/`deploy.resource_not_enforced`/`deploy.os_permissions`）。
- 恒 0：`lower_layer_signature_verified` 与 `trust_inferred_from_mode/signature/language/origin` 恒 0；REFUSE 也置 `SIGNATURE_UNVERIFIED_BY_LOWER`。
- 签名：release 必须有 manifest root+signature_ref+非 NONE policy；policy 非 NONE 且 `verification_evidence` 为空 → REFUSE `deploy.signature_not_verified`（LV_E_NOT_READY/AUTH_MISSING）；有证据也只是 policy owner 的声明，底层仍报 0。

### 2.2 宿主/进程（host.c）
- 真实 fork+execve（无 shell）：显式 argv/envp/cwd，exec 的是 `artifact_path`；`artifact_path` 必须是常规文件，其 SHA-256 必须同时等于 deployment 中同名 `lv_artifact` 摘要和请求 digest（untrusted/independent/isolated 强制请求带 digest）；image_commit 必须等于 deployment。
- 子进程在 exec 前施加声明的 OS 控制并把**实际值**写回父进程（pipe, CLOEXEC 后 EOF 表示 exec 成功）：rlimits（RLIMIT_*/FD_TABLE）、cgroup.procs 加入（CGROUP_*）、uid/gid/euid/egid（setresuid/gid 后回读验证）、DROP_CAPS（capset+回读验证）、NO_NEW_PRIVS（PR_GET 验证）、NO_NETWORK/seccomp no-network profile（真实 BPF：仅拒绝 socket 系统调用；PR_GET_SECCOMP 验证）、NET/IPC/UTS/MOUNT 命名空间 unshare（成功才计）。READ_ONLY_ROOT、USER/PID namespace 与未知 seccomp profile **不声称**已施加。
- 父进程据实际值构造 `lv_isolation_applied`（flags=VERIFIED）并调用 `lvmps_deployment_check`；REFUSE → 立即 SIGKILL+waitpid，记录 state=REFUSED（不返回 RUNNING、不降级）。`out` 在提前拒绝时也填 REFUSED（实测断言）。
- 控制代唯一性：`allocate_control_generation` 委托 kplug.control 的持久分配器并校验单调；`start_control` 仅 INITIAL、仅当无已启动/存活控制；`restart_control` 先 fence（SIGTERM→等待→SIGKILL→waitpid/start_time 校验确认），无法确认返回 `host.old_control_unconfirmed` 且**不**分配/不生成新控制；确认后才分配新代（`spec.control.generation==0` 时由 host 分配；显式 stale gen 在 fence 前即拒绝）；旧临时授权不恢复；存活任务不重启。
- 进程身份 = role+issuance_domain(host realm)+boot_generation+pid+start_time+control_generation+instance_generation；wait/terminate/get/close 校验完整身份；`terminate` 以 /proc starttime 防 PID 复用；超时保留责任并返回 `host.stop_timeout`。
- `stop` 有界 SIGTERM→SIGKILL→waitpid；超时保留 cleanup 责任返回 NOT_READY；`close` 在仍有运行子进程时拒绝（不静默杀）；Stage-0 自身重启后的旧代由 control 持久记录+fence 处理，host 从不恢复旧写权。

### 2.3 跨进程通道（xproc.c）
- Unix `SOCK_SEQPACKET`；线格式 LVMPS-XF：8B magic “LVMPS-XF”、u32 wire version、u32 codec、kind/flags、message_id/reply_to、op、target、target_generation、auth_ref、deadline(ns+boot)、sender 域/启动代（**由本机身份填**，不采信 payload 声明）、payload_kind/fd_count/payload_len、FNV-1a64 校验、每 fd 的 kind/flags/expected_id/expected_generation/digest 元数据、payload。C 结构布局从不作为线格式。
- `SCM_RIGHTS` 与帧原子发送；接收端 fd 数量与元数据/头部 fd_count 不一致 → 关闭全部 fd 并拒绝；`fd_cap` 不足 → `xproc.fd_capacity`，关闭所有已收 fd 并把 out fd 置 -1（绝不静默截断）。
- 对端身份：`SO_PEERCRED`(pid)+`/proc/<pid>/stat` starttime+运行时目录内 peer 登记文件（`<socket>.peer.<pid>.<starttime>`，0600）还原 `lv_process_identity`；未登记/不可验证 → `xproc.peer`；接收帧 sender 域/启动代 ≠ 传输对端 → `xproc.sender_mismatch`。
- deadline 校验在 send 与 receive 两侧；空队列返回 NOT_READY；send 的 LV_OK 只表示传输接受。`pending` 返回 0/1（poll 可读，受限于 SEQPACKET 不消费不能精确计数；文档与报告明示）。
- 已知边界：本地登记文件位于 runtime 目录，安全前提是该目录不被无关主体可写（算子提供）；同进程多身份时连接端先解析对端再登记自身（避免同 pid 覆盖）。

### 2.4 控制服务（control_*.c）
- 持久控制代：`allocate_generation` 向 store 追加 append-only journal 记录（writer_id 由 realm/boot 派生，kind CUSTOM，required_durability），仅当 outcome=COMPLETED/persisted/achieved≥required/sequence≠0 才生成并返回；未知结果时本地推进 `last_gen` 避免重用但不返回代。open 时扫描并校验日志、恢复 last_gen 与最近 published 记录；torn tail/坏记录 → fail closed。
- **初始发布解释**（契约无单独 initial-publish 操作）：当且仅当尚无 published 控制代时，第一次 allocate 把该代作为唯一初始 published 代（记录无 holder/endpoint，authorize_command 对未绑定 holder 按 control gen 校验）；此后 allocate 不发布，只有 handover_switch / rebuild_publish 是发布点。该解释已记录供 lead/契约评审确认。
- 交接：严格 phase 顺序；prepare 要求已发布且 old==当前、new==最近 allocate、takeover list digest 匹配规范 FNV 摘要；inner_stable/transfer/switch 缺确认证据 → `control.handover_unconfirmed` 且 phase 不变；switch 单点发布并写持久记录，旧代命令 `control.old_generation` 拒绝、端点/身份不符分别 `control.endpoint_mismatch`/`control.identity_mismatch`；release 需新代已发布且证据非空（独立服务+责任完整）才记 old_released；abort 仅 switch 前。
- 重建：`rebuild_begin` 首先要求隔离证据（`rebuild.old_not_isolated`）、takeover list 完整（`rebuild.registration_list_missing`）、new==最近 allocate；fence 在内存+持久记录置 old_isolated 并使旧代命令全部拒绝（无新代则 `control.not_published`）；`rebuild_classify` 校验清单一致/重复任务/映像不符，仅 ALIVE 需有效 process/endpoint，计数 ALIVE/LOST/UNVERIFIABLE；`rebuild_recover` 构造 `lv_recovery_request`（mode CRASH_REBUILD，含 isolation/anchor/instances/pending/probes）调用真实 recovery；report ISOLATED → 拒绝发布；INCOMPLETE/BLOCKED 只有 publish 带 `ALLOW_BLOCKED_AFFECTED` 才发布且记 `BLOCKED_AFFECTED`/blocked 计数（blocked≠成功，pending 保留）；`rebuild_publish` 持久发布唯一新代（旧代保持 old_isolated 未释放）并让旧代命令继续拒绝；finish 仅在新代发布+证据后 old_released；abort 仅 publish 前，旧代保持 fenced、不复活。内核绑定改变字段恒 0；control 从不签发任务授权，`reauthorized_lost` 不虚报。
- 证明/面孔：proof holder-bound（subject_process==传输 sender）、绑定 op/target/generation/期限/策略与绑定代；`verify_proof` 输出 `must_revalidate_gate=1`（恒置）、valid/replay/status/reason/detail，返回 LV_OK 且由 result 表达合法性；已结算（EXECUTED/UNKNOWN）op 的 proof 再验 → replay=1；in-flight ACCEPTED 不算 replay；`face_call` 本地校验/proof 失败返回非 OK+NOT_DELIVERED，传输接受后返回 ACCEPTED（effect_state=2 未知）并登记 receipt；重复 op 返回既有结果+`REPLAY_REJECTED`（绝不二次执行）；`face_receive` 作 accept 决策（accepted=0 不执行），same message 重投只回既有 receipt；`face_reply` 仅 EXECUTED（需 receipt、effect_state≠2）或 UNKNOWN（effect_state=2、保留责任）；`query_call` 仅在结算后观察 EXECUTED/UNKNOWN。UNKNOWN 永不当作零效果。
- 共享内存：memfd_create+ftruncate；grant 校验权限（仅 READ/WRITE，WRITE 需 READ，从不 EXEC）、revoke_on 位、owner/target/descriptor_owner/target_process、期限、auth_ref；attach 对 `fstat`(fd) 与创建 fd 的 dev/ino 做同区校验并校验 size；revoke 置 REVOKED 并 bump generation（旧代 attach/再 revoke → `shm.generation`/`shm.revoked`）；不收回已读字节（契约明示）。
- 观测：get_control/get_txn/list_instances（取最近 txn 的 takeover list）/stats；get_txn/txn 输出字段指向 txn 自有拷贝；list 容量不足返回 ARENA_FULL 并填 cap 条。

## 3. 验证证据

环境：WSL Ubuntu 22.04 / gcc 11.4.0 / 独立 BUILD=/var/tmp/lv-mps-m6c-host（不污染团队 BUILD）。

命令（均在 /mnt/c/Users/xingg/Desktop/lv-MPS 下）：
```
make -j8 BUILD=/var/tmp/lv-mps-m6c-host v111-build        # RC=0，liblvmps_v111.a
make -j8 BUILD=/var/tmp/lv-mps-m6c-host LV_MPS_INTERNAL=1 _v111_plugins  # RC=0，13 个 kplug（含 kplug_control.so）
bash scripts/check-ascii.sh                              # OK ascii: 184 files
# 逐个运行 M6c 测试二进制（timeout 60）：
# unit: m6c_trust_test, m6c_process_xproc_test, m6c_process_control_test,
#       m6c_process_rebuild_test, m6c_host_spawn_test, m6c_host_control_test
# negative: neg_m6c_trust_untrusted_same_process (exit 20 MODE_VIOLATION),
#           neg_m6c_host_bad_anchor (exit 20 AUTH_MISSING),
#           neg_m6c_process_connect_closed (exit 30 NOT_READY)
# adversarial: adv_m6c_trust_no_inference
```

实跑结果（2026-12-19，本次工作树）：
- 6 个 unit 测试全部 `failed=0` 且 exit 0（m6c_trust / xproc / control / rebuild / host_spawn / host_control）；控制测试 70+ 条 PASS；host_spawn 30+ 条 PASS。
- 3 个 negative 均只输出唯一 `LVMPS-NEG-RESULT` 行，退出码分别为 20/20/30（用 pwsh 捕获 WSL 退出码复核），side_effect=0。
- 1 个 adversarial `failed=0`。
- 真实进程证据：xproc fork 子进程对端身份（pid/issuance）由 SO_PEERCRED 推导一致；host 真实 /bin/sleep、/bin/true 子进程 exit/signal 记录；host_control 真实 /bin/sleep 控制进程被 SIGKILL 后重启分配新代、活旧控制被 fence（kill(pid,0) 确认消失）；rebuild 测试使用真实 store+git+recovery 得到 COMPLETE 并发布 gen2。

未执行/不声称：
- 未运行全量 `v111-test`（含其他 lane 的测试）——本报告只对上述 M6c 测试与构建负责；全量由 lead/verifier 复跑。
- 未做 release 签名验证（设计上底层永不验签）；未做 USER/PID namespace、READ_ONLY_ROOT、任意 seccomp profile 的实际强制（相应声明若要求这些控制会被 admission REFUSE，host 不谎报）。cgroup 仅做 `cgroup.procs` 加入，自身不做限额配置（由部署 owner 配置）。
- `xproc_pending` 不能精确计数，只返回可读 0/1；`face_call`/`face_receive` 在同一控制服务内共用 call 表（同 message_id 重投只回同一 receipt）；真实多进程控制面由独立 control 句柄在各自进程部署，本轮用 host_control 验证进程监督、用 rebuild 测试验证真实 recovery 集成，未做“独立 control 进程内完整 rebuild 驱动”的联合测试（后续独立验证可补）。
- MPS-12/29/48/49/51 仅覆盖 M6c 本实现切片；不关闭整项，不替代独立验证。

## 4. 契约解释/待确认项
1. 初始控制代发布：无 published 记录时首次 `allocate_generation` 作唯一初始发布（holder/endpoint 未绑定）；其后仅 switch/publish 发布。需要 lead 确认或由契约 owner 增补显式 initial publish 语义。
2. `verify_proof` / `authorize_command` 对结构合法输入返回 LV_OK 并在结果结构中给出 valid/accepted + status/reason/detail（非 OK 仅用于参数/内部错误）；`face_call` 对本地校验失败按头注释返回非 OK。
3. `takeover_list_digest` 采用 update.h 规范输入的实现：FNV1a64(u32 count || sorted entries: u64 realm/instance/generation/instance_generation/execution_generation || str image_commit || i64 pid || u64 start_time || u64 boot_generation)；由 `lvmps_control_takeover_digest` 计算并与 step 值比对，不匹配即拒绝。
4. proof 的“当前 policy/binding generation”取最近一次 issue_proof 的 policy_version/binding_generation（本服务无外部策略输入）；新 proof 以新版本签发后旧 proof 验为 stale。
5. 控制服务内部 mutex 为递归锁（face_call/face_receive 在持锁下调用 verify_proof）。

## 5. 风险/未决
- 多线程并发：control 操作有单锁；host 的 proc 表由调用方串行（单 supervisor 线程）；未做并发压力测试。
- xproc peer 登记文件的可信度依赖 runtime 目录权限（部署前提）；未做目录所有权/权限检查。
- host 对 cgroup/namespace 部分能力为 best-effort 且只报实际值；在非 root/受限 WSL 下 untrusted 声明可能因无法施加而 REFUSE（fail closed），符合设计。

## 6. 复审修复记录（V-M6c-01，2026-12-19 复审后）

- 问题：connect() 返回到连接端写入 `<socket>.peer.<pid>.<starttime>` 之间，accept() 可能已取到连接并立即读注册文件，导致真实对端被误判 `xproc.peer`（连接端随后 send 得到 EPIPE/`xproc.closed`）。
- 修复（src/v111/kernel/process/xproc.c）：
  1. 对端登记原子发布：写 `<record>.tmp.<pid>.<seq>`（O_EXCL）后 `rename` 到最终路径；accept 不会读到半写记录。
  2. `accept()` 对 SO_PEERCRED 的真实 pid：读取 /proc starttime 后在 2000ms 有界窗口内每 2ms 重试查找登记记录；窗口结束仍无登记才返回 `xproc.peer`（真正未登记的对端仍被拒绝，fail closed）。
  3. 若对端 connect 后已退出（/proc 已消失）：fallback 按 pid 扫描唯一且能通过校验的登记记录（多个/陈旧候选视为歧义拒绝）。
  4. 新增内部 helper `lvmps_xproc_register_identity`（internal/process/process_internal.h）供确定性竞态测试在 connect 之后延迟登记。
- 新增确定性回归（tests/v111/unit/m6c_process_xproc_test.c）：真实 fork 子进程 raw AF_UNIX connect，150ms 后才登记 peer；accept 必须等待并解析出正确 pid/issuance（修复前该路径会直接 xproc.peer）。另加 8 次 fork→xproc_connect→xproc_accept 压力循环（子进程以 pipe 保持存活直到 accept 返回，不依赖 signal 排序）。
- 复审其他裁定登记：O-M6c-02（restart_control 要求调用方给 control_endpoint_id 非零/可直接给新代）按 fail-closed 接受；O-M6c-03（release_old 缺 evidence 时 update 侧返回 E_INTERNAL/update.args）按 fail-closed 接受，不在本 lane 修改。
- 复审修复后复跑（2026-12-19，BUILD=/var/tmp/lv-mps-m6c-host，HEAD e1f1a39 工作树 + 本修复）：
  - 本 lane 6 个 unit 全部 `failed=0`（m6c_trust / m6c_process_xproc（含 V-M6c-01 回归与 8×stress）/ m6c_process_control / m6c_process_rebuild / m6c_host_spawn / m6c_host_control）；3 个 negative 精确退出码/唯一结果行（20/20/30）；1 个 adversarial `failed=0`。
  - 官方 `make -j8 BUILD=/var/tmp/lv-mps-m6c-host v111-test`：`[run-v111-tests.py] summary suites=unit:108/108,negative:198/198,adversarial:58/58 total=364 passed=364 failed=0`，`OFFICIAL_RC=0`，含 check-headers 与 contract_check 全 PASS。
  - 备注：首次官方运行曾被工具 120s 超时中断（Hangup，未完成，不计结果；其中一次无关 m1 并发用例偶发 FAIL 属中断/负载噪声）；随后以后台方式完整重跑得到上面的 364/364 通过结果。
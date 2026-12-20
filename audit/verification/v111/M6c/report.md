# M6c 独立验证报告（M6c.V / task-65）

> **M10 P06 重开（2026-12-20）**：新增独立探针 `tests/v111/independent/m6c/probes/m6cv_p06_rebuild.c`（＋ `m6cv_bootfx.[ch]`、`m6cv_bind.[ch]`），以公共 ABI 的真实 Stage-0 boot 夹具取得真实 `lv_type_system_ops`，真实 store 写 type snapshot/bindings/实例登记，真实 `lvmps_recovery_ops_v1` 接 control `cfg.recovery`，覆盖 rebuild begin(fence)→classify→recover→publish→finish、COMPLETE/BLOCKED/INCOMPLETE 发布门与 ALLOW_BLOCKED_AFFECTED、pending 只读不重放、finish 释放旧引用、拒绝路径（23 checks）。**ISOLATED 发布门**：经 control 的真实 recovery 不可达（rebuild_recover 只传 anchor/recovery_instances/pending/probes），用公共 `lv_recovery_ops` 表做依赖注入返回真实形状 report.state=ISOLATED 专门验证 control 门“即使带 ALLOW_BLOCKED_AFFECTED 也拒绝、不发布”（case 描述明确标注 injected，不冒称真实 recovery 输出）；真实 recovery 的 ISOLATED 经 control 路径登记为 U-REBUILD-ISOLATED。**dry run 结果见 §7（`20261220-m6cv-p06-dry-03`：8/8 探针 pass、214/214 checked pass）；正式 re-signoff 待 lead 冻结通知。** 以下 §1–§6 为 VM1 冻结时的 signoff 记录（历史，仍有效但 P06 当时 blocked）。

| 项 | 内容 |
|---|---|
| 状态 | **正式 real-abi signoff 通过（M6c 切片，M10 final6 冻结，2026-12-20）**：run `20261220-m6cv-final6-signoff-01`；全新 BUILD `/var/tmp/lv-mps-m6cv-p06-signoff`；P01–P08 全 pass（219/219，P03 v2 56、P06 23）、EU1–EU10 全 pass、MPS-12/19/31/48/49/51 的 M6c 切片全 pass；25/25 产物 SHA 与 lead final6 冻结一致；HEAD `4963737ba9fff1c252fcb73857815bbb903683f6` clean（tree_hash `e3b0c44298fc1c14`）。不关闭任何 MPS 整项或 G 门；不宣称生产可用/全量完成。下方 §1–§8 保留 VM1 冻结与 M10 重开/dry-run 历史记录。 |
| 验证代理 | m6c-verifier（独立于 m6c-contract / m6c-update / m6c-host） |
| 日期 | 2026-12-19 |
| 写区 | `audit/verification/v111/M6c/**`、`tests/v111/independent/m6c/**`；未改实现/公共头/Makefile/旧树/external/D13；未提交。 |
| 权威 | D13 v1.11 §5.3/§10.4/§10.6/§11.2–11.3/§13/§18.2、附录 C MPS-12/19/31/48/49/51；P-013 D4/D5/D6；T5；lead M6c 契约冻结裁定 D-1..D-13；冻结 4 头 update/process/host/trust.h；lead 正式冻结通知 VM1（lead-final3，2026-12-19）。 |

## 1 正式 signoff 证据

- run 目录：`runs/20261219-m6cv-vm1-signoff-02/`（官方；`runs/20261219-m6cv-vm1-signoff-01/` 为同产物、同判定、同 15/15 SHA 一致的先前 signoff 运行，保留）（`env.md`、`result.json`、`summary.md`、`raw/*.log`：build-v111.log + 每探针 compile/run 日志）。
- 构建：`make -s -j8 BUILD=/var/tmp/lv-mps-m6cv-vm2/lib v111-build v111-cic v111-plugins`，build_rc=0（全新 BUILD；与 lead `/var/tmp/lv-mps-lead-final3` 并行独立；15 项产物 SHA 与 VM1 冻结一致；signoff-01 用 `/var/tmp/lv-mps-m6cv-vm1` 同样一致）。
- 环境：WSL2 Ubuntu 22.04，`Linux 6.18.33.2-microsoft-standard-WSL2`，gcc 11.4.0，CPython 3.10.12；HEAD `e1f1a39dc7b5057e27a200eda804ed88c39ea408`，dirty；tree_hash `96947486546522e5`（sha256(git status --porcelain || git diff --binary)[:16]，与 M6b run 同口径）。
- 冻结 SHA 比对：`freeze-sha` 清单 `audit/verification/v111/M6c/freeze-sha-vm1.txt`（15 项：liblvmps_v111.a、libcic.a、13 个 kplug .so）；`checked=15 all_match=True mismatches=0`。

| 探针 | 结果 | 说明 |
|---|---|---|
| M6c-P01 | **22/22 pass** | trust/isolation 两轴独立、anchor/过期/指纹、UNRESTRICTED 不顶替隔离（mode_trust_conflation）、不验签（lower_layer_signature_verified 恒 0、inferred_from_* 恒 0）、observed_only/未实际强制→REFUSE、需验签缺证据→REFUSE、语言不决定信任 |
| M6c-P02 | **27/27 pass** | 真实 Unix socket、帧往返、SCM_RIGHTS fd 可读+inode、sender 声明/过期 deadline/超大负载拒绝且零入队、fd_cap 不足关闭全部 fd、fork 真实对端**无外部排序**并行 accept（V-M6c-01 回归） |
| M6c-P03 | **51/51 pass** | 独立模型复算 contract_hash/artifact_set_digest；stage 捕获旧规则/旧 auth、candidate_rules_active=0；自证（rule_generation≤当前 / 篡改 hash / 候选自造更宽松契约）→update.self_approval；乱序 check_order；A0（真实制品校验）；A1 预算；A2 逐项；A3 正例 SUBSTANTIVE、IDENTICAL→a3_copy、VERSION_ONLY→a3_version_only、缺摘要→a3_undecidable、old_product_verified=0 拒绝、basis 旧 commit 不符→a3_mismatch、未声明观察面不建立差异；compat 跳版本 COMPATIBLE、机制/ABI/codec/能力缺失→INCOMPATIBLE 及 detail、迁移计划→MIGRATION_REQUIRED；commit CAS 三类错误+状态不变；commit 成功/生效/旧代保留；abort-after-commit 拒绝；重开恢复；rollback 新代+新 commit+history_rewritten=0+祖先关系；release 缺证据拒绝、live retire hold→old_refs_live、解除后 RETIRED+历史保留、重复释放拒绝、rollback 至 RETIRED 拒绝、再次重开一致 |
| M6c-P04 | **22/22 pass** | 真实 kplug.control+store；控制代单调、首次 allocate 唯一初始发布；start_control 真实 /bin/sleep 控制进程；重复 start→host.control_running；kill 后 restart 分配新代+新 pid、old_isolated=1、restarts 递增；存活旧控制 restart 先 fence（旧 pid 消失）再新代；陈旧显式代在 fence 前拒绝且当前控制不受影响；进程表至多 1 个 RUNNING control；worker 真实 spawn/制品摘要不符拒绝无 RUNNING；untrusted same-process REFUSE 无 RUNNING；untrusted ISOLATED_WORKER 按实际强制结果 ADMIT（observed_only=0、资源入口≥1）或 REFUSE 无 RUNNING（本次环境实际结果见 raw/m6c-p04.log）；wait_timeout/terminate/wait 信号 9/身份错误 STALE/stop STOPPED/close |
| M6c-P05 | **49/49 pass** | 代分配单调/单发布；takeover 独立摘要；handover_prepare 缺 takeover 引用拒绝、prepare→inner_stable→transfer→switch→release 严格顺序与未确认不推进；switch 单发布点、旧代命令 OLD_GENERATION 拒绝、新代接受、错误 endpoint/holder 拒绝；release 后 old_released；二次交接 abort 保留当前代；远程 face slow-path/REQUIRE_PROOF（fast 拒绝）、holder-bound 证明（换 sender/换 target 代拒绝）、ACCEPTED≠EXECUTED、settled 后 EXECUTED+receipt、重复 op 不重执行、proof replay 检测、UNKNOWN 保持 effect_state=2+责任保留、非法 op_kind/伪造 proof 本地 NOT_DELIVERED、unregister；shm 创建/attach/世代不符拒绝/EXEC 位拒绝/revoke 后拒绝+统计；rebuild_begin 无隔离证明拒绝、有证据后 fence（旧代拒绝、新代 not_published）、classify ALIVE=1/LOST=1/UNVERIFIABLE=1、list_instances 完整 3 项、recover 无 recovery 服务控制拒绝、publish 前置未满足拒绝且不发布、abort 后旧代仍 fenced 不复活；stats |
| M6c-P06 | **blocked**（1 expected, 0 checked） | recovery 集成 rebuild_publish 门（ISOLATED/INCOMPLETE/BLOCKED、ALLOW_BLOCKED_AFFECTED、pending 不重放、finish 释放旧引用）未实现独立探针（需在独立 ABI 夹具中构造完整 lv_recovery_ops/锚点/快照/绑定/待定/探测）。按契约显式 blocked，**不计通过**；U-REBUILD-FULL 登记。host 侧自测有真实 recovery 联调，但不计入本独立计数。 |
| M6c-P07 | **10/10 pass** | 静态面：oracle O1–O7/audit 文档存在、探针 include 白名单（公共头+本地头+std+C/POSIX）、无内部头/实现测试/旧 expected/旧 309/内部 helper、documented host-supply 入口仅探针自行声明、registry 与 P06 缺源一致、report 诚实（signoff 前）、oracle 引用 D13/T5/头、依赖登记覆盖、探针仅 /var/tmp scratch |
| M6c-P08 | **10/10 pass** | 运行器判定：pass、fail 强制、blocked 不计 pass、计数公式不平 fail、零判据 fail、timeout/非零退出/信号/空输出 fail、blocked 公式不平 fail |

合计：**191/191 checked pass**；P06 1 项 blocked；无 fail/error/timeout/signal；`legacy_309_counted=false`。

EU 映射结果：EU1 pass、EU2 pass、EU3 pass、EU4 **blocked**（含 P06）、EU5 pass、EU6 pass、EU7 pass、EU8 pass、EU9 pass、EU10 pass。
MPS 切片（仅 M6c，不关闭整项/G 门）：MPS-19 pass、MPS-31 pass、MPS-49 pass、MPS-51 pass；MPS-12 与 MPS-48 记 **blocked**（其 M6c 切片含 P06 的 recovery 集成重建发布门，未全部独立执行；已执行部分见 P04/P05）。

## 2 缺陷/观察登记

### V-M6c-01（已修复并复验关闭）：xproc connect 与 accept 的 peer 登记竞态
- 发现：fork 真实对端无额外排序时，`accept()` 可能在连接端写 `<socket>.peer.<pid>.<starttime>` 之前解析失败返回 `E_OUT_OF_SCOPE/xproc.peer`，子进程 `send` 得 `E_NOT_READY/xproc.closed`(EPIPE)。
- 修复（m6c-host，task-62 重新 claim→complete）：登记记录 tmp+O_EXCL+rename 原子发布；`accept()` 取 SO_PEERCRED 后在 2000ms/2ms 有界窗口重试读登记，窗口结束仍无登记才返回 xproc.peer；connect 后立即退出导致 /proc 消失时按 pid 扫描唯一且校验通过的登记（多候选/陈旧按歧义拒绝）。
- 复验：本代理重编私有 BUILD 后，P02 删除原“子进程 connect 返回后 signal 再 accept”的外部排序，fork 后父进程立即并发 accept；**P02 27/27 通过**（dry-04、dry-05、正式 run vm1-signoff-01/02；另 dry 阶段连续 3 次单跑通过）。关闭。

### O-M6c-02（接口观察，已接受登记）：host 对 CONTROL 的强制参数
- `start_control`/`restart_control` 的 CONTROL spawn 要求 `control_fd >= 0` 且 `control_endpoint_id != 0`；`restart_control` 在 `spec.control.generation=0`（host 分配新代）时仍需非零 endpoint_id；否则 `host.control_gen`。头注释 “(-1 if none)” 易误读。m6c-host 回复按 fail-closed 接受登记；探针按真实要求提供 pipe fd 与非零 endpoint 后通过（P04.T04–T10）。建议后续契约澄清措辞/错误码。

### O-M6c-03（接口形状，已接受登记）：release_old 缺证据的拒绝分类
- 缺 `serves_independently_evidence`/`responsibilities_complete_evidence` 时实现返回 `LV_E_INTERNAL`+`update.args`（参数不完整），而非 `LV_E_NOT_READY`+`update.old_release_blocked`；两者均 fail-closed、released=0。P03.A30 接受二者，m6c-host 回复按 fail-closed 接受登记。Q-M6c-04 的“独立服务/责任完整证明仅由请求 evidence 字段表达、无两阶段先置位 API”继续登记为接口限制。

### 观察（非缺陷）
- P02.C01：fork 子进程 start_time 与父相同（Linux fork 继承 starttime），身份由 (pid,start_time,issuance_domain,role,boot_generation) 共同确定；不构成缺陷。
- P04.T15：untrusted ISOLATED_WORKER 在本 WSL 环境按实际强制结果给出 ADMIT 或 REFUSE；条件同时要求 ADMIT 路径 observed_only=0、applied_resource_entries≥1、实际 form≥INDEPENDENT、admission ADMIT、lower_sig=0，REFUSE 路径 out 非 RUNNING 且 running_children 不变。实际分支见 raw/m6c-p04.log。

## 3 未覆盖与残余（不冒充完成）

- **U-A1 候选真实执行**：冻结 update.h 的 A1 请求只含 attempt/预算/staging_path，无 loader/CellCore/隔离执行器参数；实现自报 A1 为有界 staged 结构/预算自检。本验证覆盖 A1 契约（预算非零/超界拒绝、顺序、无部分通过、无候选规则生效、usage 记录）；“在隔离暂存中启动候选真实代码/插件装载”未覆盖，不计 MPS-19 A1 全量满足。
- **U-REBUILD-FULL**：P06 未实现 → rebuild_recover→publish 的 recovery 报告门（ISOLATED 拒绝发布、INCOMPLETE/BLOCKED 仅 ALLOW_BLOCKED_AFFECTED、pending 只读不重放、finish 释放旧引用、LOST 才可 reauth 且不复活旧任务授权）未由独立探针执行；P05 覆盖 begin/fence/classify/recover-缺服务拒绝/publish-前置拒绝/abort。EU4、MPS-12/MPS-48 切片因此记 blocked。
- **U-UNKNOWN**：commit 结果未知（store sync 失败/git I/O 中途失败）未做故障注入实跑；未观察到不计通过。探针验证的是正常路径 commit 与 CAS/拒绝路径。
- **U-ISOLATION-OS**：P04 验证实现实际强制/拒绝的公开可观察结果与“无静默降级”，不证明任意内核上 seccomp/cgroup/namespace/uid 降权的全强度；READ_ONLY_ROOT、USER/PID namespace、未知 seccomp profile 实现自报不声称强制（要求时 admission REFUSE）。
- **U-SIGNATURE**：底层不验签；真实 GitHub Releases/独立制品区/密钥/真实验签不在本地范围（U2/U4）；仅验证签名引用存在≠已验、lower=0、验签责任显式、需验签缺证据拒绝。
- **U-POWER/PERF**：断电耐久（U3）、并发压力/TSan/热路径性能（M8）不在 M6c。
- **U-OTHER-GATES**：M2 类型语义/CIC、M3 生命周期、M4 授权、M5 依赖视图、M6a 效果/outbox/故障、M6b 存储/恢复自身正确性不重新证明；M6c 只验交叉界面。
- 旧 309、旧 expected.json、实现自测（含 m6c-host 364/364 全量）均不计入本报告计数与通过。
- 不承诺跨机/网络分布式（D13 §11.2）；不宣称生产可用/全量完成。

## 4 非验收 run（append-only，保留）

- `runs/20261219-035555-e1f1a39-b510cf17-planning-01/`：planning 自检（P07 当时 3 项静态检查失败，已修；P08 pass）；非验收。
- `runs/20261219-m6cv-dry-01/`：首次 real-abi 干跑（P06 当时因缺源被记 fail 而非 blocked；其余 191/191）；非验收。
- `runs/20261219-m6cv-dry-02/`：团队 BUILD 锁被 `_v111_test` 占用 180s 超时 → 全 fail；非验收。
- `runs/20261219-m6cv-dry-03/`：V-M6c-01 修复前，P02 带外部排序通过（191/191）；非验收。
- `runs/20261219-m6cv-dry-04/`：V-M6c-01 修复后 P02 无排序通过；P07.S07 pending 文案匹配过窄 → P07 9/10；非验收。
- `runs/20261219-m6cv-dry-05/`：修正 S07 后 all_pass=true（191/191，P06 blocked）；非验收。
- **正式 signoff（官方）：`runs/20261219-m6cv-vm1-signoff-02/`**；`runs/20261219-m6cv-vm1-signoff-01/` 为同 SHA/同判定的先前 signoff（保留）。

## 5 复跑

```sh
# 语法/静态自检（不验收）
bash tests/v111/independent/m6c/scripts/syntax_check.sh
# 正式 signoff 复跑（新 BUILD、新 run-id；freeze 清单见 audit/verification/v111/M6c/freeze-sha-vm1.txt）
make -s -j8 BUILD=/var/tmp/lv-mps-m6cv-vm2/lib v111-build v111-cic v111-plugins
python3 tests/v111/independent/m6c/scripts/run_all.py --backend real-abi \
  --build-root /var/tmp/lv-mps-m6cv-vm2 \
  --freeze-sha audit/verification/v111/M6c/freeze-sha-vm1.txt
```

## 6 结论口径

- 本报告只对 M6c 切片给出独立证据；不关闭 MPS-12/19/31/48/49/51 整项或 G 门。
- P06 blocked（U-REBUILD-FULL）、U-A1、U-UNKNOWN 等未覆盖项已在 §3 明列；EU4/MPS-12/MPS-48 切片按 blocked 记录，不冒充通过。
- 独立工具与临时产物在 `/var/tmp/lv-mps-m6cv-vm2`（及 signoff-01 的 `vm1`）；仓库仅新增本任务写区文件；未提交/未推送。

## 7 M10 P06 重开：探针与 dry run 证据（2026-12-20，非 signoff）

- 新增文件（tests 写区）：
  - `tests/v111/independent/m6c/probes/m6cv_p06_rebuild.c`：**M6c-P06** 独立探针（23 checks）。
  - `m6cv_bootfx.[ch]`：公共 ABI 的 Stage-0 boot 夹具（真实 kplug 初材 → 真实 `lv_type_system_ops`；适配自 M6b 独立验证夹具，不含实现内部状态）。
  - `m6cv_bind.[ch]`：structure-plane 输入构造（Auth/Disposal/Mode/TypeBinding；documented D-3 登记编码 helper 本地声明，非 oracle）。
  - `config/probes.conf` P06 已启用；`scripts/build_probe.sh`/`run_all.py` 编译加 bootfx/bind；`static_surface_probe.py` S06/S10 更新（P06 源存在；只读/夹具 helper 的 /var/tmp 判定）。
- 覆盖（P06，23/23 pass）：
  - A（真实 recovery COMPLETE）：rebuild_begin fence（OLD_ISOLATED + 旧代命令拒绝/未发布新代拒绝）→ classify（ALIVE=1/LOST=0/UNVERIFIABLE=0）→ recover（真实 `lvmps_recovery_ops_v1` → report.state=COMPLETE、NO_TASK_AUTH_GRANTED、alive=1/blocked=0）→ publish（gen2 唯一发布、previous=gen1、old_isolated=1/old_released=0、holder pid/endpoint 切换、alive=1、kernel_bindings_changed=0）→ 命令准入（旧代 OLD_GENERATION 拒绝、新代 accepted=1）→ finish（FINISHED；OLD_RELEASED/SURVIVORS_KEPT/KERNEL_BINDINGS_UNCHANGED；record old_released=1；kernel_bindings_changed=0）。
  - B（真实 recovery BLOCKED，缺 AUTH binding）：report.state=BLOCKED、binding_auth_state=ABSENT、control 返回 NOT_READY/rebuild.recovery_blocked、get_txn phase=RECOVERED binding_missing=1；publish 无 ALLOW → 拒绝且仍 gen1；带 ALLOW_BLOCKED_AFFECTED → 发布 gen2、BLOCKED_AFFECTED flag、blocked_instances==report.blocked_instances、kernel bindings 不变（blocked≠成功）。
  - C（真实 recovery INCOMPLETE，未决 pending，无 probe provider）：report INCOMPLETE、pending=1/skipped=1（skipped≤pending）、SKIPPED_NOT_DONE；control 返回 NOT_READY/rebuild.recovery_incomplete；get_txn.pending_items==report.pending（不再把 skipped 重复计入）；recovery `list_pending` 仍为 1 项、resolution UNKNOWN、action 非 CONFIRMED/NOT_PERFORMED（只读、不重放、不报零效果/完成）；publish 无 ALLOW 拒绝；带 ALLOW 发布 gen2、BLOCKED_AFFECTED、txn.pending_items≥1、pending ledger 仍 1 未决。
  - D（**注入** recovery 依赖报告 state=ISOLATED；用公共 lv_recovery_ops 表包装，仅 run 被替换；case 描述明确标注 injected）：rebuild_recover → NOT_READY/rebuild.recovery_isolated、phase RECOVERED 不发布；publish 无 ALLOW → 拒绝/仍 gen1；publish 带 ALLOW_BLOCKED_AFFECTED → 仍拒绝 rebuild.recovery_isolated、仍 gen1（ISOLATED 不得被 ALLOW 覆盖、不得默认放行）。**不冒称真实 recovery 产生的 ISOLATED**。
  - E（拒绝路径）：publish 在 recover 前 → NOT_READY/rebuild.phase；publish 无 evidence → 非 OK（rebuild.evidence/args）；new_holder=old_holder → 非 OK；finish 在 publish 前 → NOT_READY/rebuild.phase；finish flags 非零 → 非 OK。
- dry run：**`runs/20261220-m6cv-p06-dry-03/`**（`backend=real-abi`, `dry=true`, `acceptance=false`, build_ok=true, all_pass=true）：P01 22、P02 27、P03 51、P04 22、P05 49、**P06 23**、P07 10、P08 10 = **214/214 checked pass**；P06 无 blocked、无 fail/timeout/signal。私有 BUILD `/var/tmp/lv-mps-m6cv/lib`（当前工作树；m6c-p06-fix 已停写）。
- 过程 run（保留，append-only，非验收）：`20261220-m6cv-p06-dry-01`（P06 23/23 pass；P07.S10 对 helper 源码判定过窄 9/10，已修）；`-dry-02`（build_ok=false：并发 m8-hotpath-fix 正在改 `src/v111/kernel/cell/gate.c` 导致 -Werror 编译失败，全部 fail；已由 m6c-p06-fix/lead 处理，dry-03 build 恢复）。
- 仍未覆盖/接口限制：**U-REBUILD-ISOLATED** —— 经 lv_control_step→rebuild_recover 的真实 recovery 不能产生 report.state=ISOLATED（控制步骤不传 materials/txns，快照重导出 mismatch 不能仅由公共 ABI 构造；M6b 已登记）；control 发布门对 ISOLATED 的处理已用注入报告验证，真实 recovery 的 ISOLATED 语义沿用 M6b 证据。**U-UNKNOWN**（commit unknown 故障注入）仍属 M6c update 部分未覆盖。A/C 场景为 ALIVE 实例；LOST/UNVERIFIABLE 的真实 recovery 分支仍由 M6b P06（直连 recovery）覆盖，P06 未在 control 路径重复构造 LOST/UNVERIFIABLE（classify 仅覆盖 ALIVE=1；UNVERIFIABLE/LOST 的 control 计数由 P05 的 classify 快照验证）。
- 正式 re-signoff：**lead 2026-12-20 回复当前不能冻结**（m8-hotpath-fix 等 M10 lane 仍在改 src，gate.c 在途编译错误；当前树非冻结），要求保持 dry 状态。待这些实现 lane 停写、lead 全量复跑并给出新冻结 tree/15 项 SHA 后，用**全新 BUILD=/var/tmp/lv-mps-m6cv-p06-signoff** + 新 run-id 运行 `run_all.py --backend real-abi --freeze-sha <新清单>`；届时更新本报告/README/plan。P06 探针/脚本停写，仅等待冻结。

## 8 M10 P03 适配：update API v2 / A1 真实执行上下文（2026-12-20，待 WP-15 落盘后 dry run）

依据 lead “仅在你的独立写区更新 P03” 指示与 M10 冻结头 `update.h`（API version 2，C4/D-7）。已更新（只改独立验证写区）：
- `tests/v111/independent/m6c/probes/m6cv_p03_update.c`：
  - **A00（新）**：公共 ABI Stage-0 boot 夹具（`m6cv_bootfx`）启动真实初材，取得真实 `lv_plugin_loader/CellCore/handle table/gate/fault log`；探针实现 host 隔离执行器适配器（`launch` 在真实 CellCore 创建候选 Cell 并驱动至 RUNNING、报告实际隔离形态/used 预算/launch_id；`stop` 清理并报告 STOPPED）。
  - **A02**：ops 表期望更新为 `api_version == LVMPS_UPDATE_API_VERSION == 2`（`_V1 == 1` 保留）、`struct_size == sizeof(lv_update_ops)`、16 操作完整。
  - **do_a1 / A11**：合法 A1 请求带完整 `lv_update_a1_exec_context`（真实服务、exec ops api=1、真实 staging 隔离、真实暂存候选入口插件）；保留全部旧断言（err=OK、passed=1、A0|A1 bits、budget_used_steps/bytes>0）并新增 a1_started=1、a1_state=PASSED、a1_cleanup_done=1、a1_launch_id≠0、a1_cell 有效、a1_budget_used_depth>0、a1_isolation_form=实际 SAME_PROCESS、candidate_rules_active=0、validated refs 为旧/当前值、executor launch/stop 已被调用。
  - **N16–N19（新 legacy 负例）**：旧 struct_size(旧 56B 布局，即便尾后放了 exec 指针也不采信) → NOT_READY + detail `update.a1` + a1_state=NOT_STARTED + passed=0 + 无 launch + 无新代；exec==NULL → 同；exec context legacy struct_size → fail-closed；exec ops api_version 错误/旧 → fail-closed。全部断言无 launch/stop、candidate_rules_active=0、无发布（初始根场景 get_active_generation STALE）。
  - **候选入口插件**：新增 `probes/m6cv_candidate_plugin.c`（最小通用内核 C 插件，由 build_probe.sh/run_all.py 编译为私有 BUILD bin 下 `m6cv_candidate_entry.so`）；`m6cv_fixture` 候选制品集增至 9 项，第 9 项为真实 .so 字节并复制到 staging 作为 candidate_entry_path；`run_all.py` 设置 `LVMPS_M6CV_CANDIDATE_PLUGIN`。
- oracle 更新：`oracle/O2-update.md` §5（API v2/A1 真实执行/legacy fail-closed/C-1 契约不一致）。
- **契约不一致 C-1（lead 裁定 L0-M10-01，已收敛）**：legacy A1（exec==NULL/旧 struct_size）正式口径为 `LV_E_NOT_READY / LV_REASON_NOT_READY / update.a1`（lead 修正 update.h 注释；m10-a1 实现/测试同步）。P03.N16/N17 已收紧为仅接受 `LV_REASON_NOT_READY`（不再接受 UNDECIDABLE，无双口径）。
- **实现落盘与 dry run（2026-12-20）**：m10-a1/task-84 已实现并稳定；探针对齐后：候选入口插件 plugin_id_hash 修正为 FNV-1a(m6cv.candidate.entry)=0x8b6628323d9b0b8e（真实 loader 校验）；探针 executor 改为真实实现——创建 staging Cell(ADD→LOADING→READY)、lvmps_plugin_loader_load 以 staging Cell 为 parent 加载真实候选入口 .so、校验 loader 记录 ACTIVE 且 plugin Cell parent 为 staging、staging→RUNNING，记录 launch_id/load_id/plugins_loaded=1/depth=2；stop 真实 unload 候选入口并 DRAIN/DESTROY staging Cell 后报告 STOPPED（同 launch_id/cell）。
  - **dry run `runs/20261220-m6cv-m10-dry-01/`**（backend=real-abi, dry=true, acceptance=false, build_ok=true, all_pass=true）：P01 22、P02 27、**P03 56/56**、P04 22、P05 49、**P06 23/23**、P07 10、P08 10 = **219/219 checked pass**，无 blocked/fail/timeout/signal。P03 含合法 A1 真实执行（A11：a1_started=1/PASSED/cleanup=1/launch_id/cell/隔离/used 预算/旧 validated refs/launch+stop 调用）与 legacy A1 N16–N19 fail-closed（旧 struct_size、exec==NULL、legacy exec context size、exec ops 旧 api_version）。私有 BUILD `/var/tmp/lv-mps-m6cv/lib`（当前树，m10-a1 落盘后）。
  - **正式 signoff 仍待 lead 新冻结（P03 v2 + P06 一并）**。

## 9 M10 final6 正式 signoff（2026-12-20，M6c 切片，官方）

| 项 | 内容 |
|---|---|
| run | `runs/20261220-m6cv-final6-signoff-01/`（`env.md` / `result.json` / `summary.md` / `raw/*.log`） |
| 冻结 | lead M10 final6（`audit/verification/v111/M10/freeze-sha-final6.txt`，25 项：liblvmps_v111.a + libcic.a + 23 kplug）；本代理冻结清单 `freeze-sha-final6.txt`（路径相对新 BUILD 根） |
| 全新 BUILD | `/var/tmp/lv-mps-m6cv-p06-signoff`（`make BUILD=/var/tmp/lv-mps-m6cv-p06-signoff/lib v111-build v111-cic v111-plugins`，build_rc=0；与 lead `/var/tmp/lv-mps-lead-final6/v111` 独立并行） |
| 树 | HEAD `4963737ba9fff1c252fcb73857815bbb903683f6`；`dirty=false`（clean），tree_hash `e3b0c44298fc1c14`（sha256(status‖diff)[:16]，clean 树为空串摘要） |
| SHA 核对 | `freeze={provided:true, all_match:true, checked:25, mismatches:[]}`：liblvmps_v111.a `85f461b0…ed18a3`、libcic.a `360eb27c…06aa83`、23 个 kplug（boot_update `de0ef508…378eb`、control `8940828c…67b9` 等）全部与 lead final6 逐项一致 |
| 探针 | **P01 22/22、P02 27/27、P03 56/56（API v2 真实 A1 执行 + legacy A1 fail-closed）、P04 22/22、P05 49/49、P06 23/23（真实 recovery rebuild 全链路/发布门/拒绝路径）、P07 10/10、P08 10/10 = 219/219 checked pass**；无 fail/error/blocked/timeout/signal；`legacy_309_counted=false` |
| EU | EU1–EU10 全 pass（EU4 原 blocked 已由 P06 关闭） |
| MPS 切片（仅 M6c；不关闭整项/G 门） | MPS-12、MPS-19、MPS-31、MPS-48、MPS-49、MPS-51 的 M6c 切片全 pass；不关闭任何 MPS 整项或 G 门；不宣称生产可用/全量完成 |
| 口径 | `dry=false`、`acceptance=true`、`all_pass=true`、`build_ok=true`；取代此前 VM1 signoff（2026-12-19，191/191，P06 当时 blocked）作为 M6c 切片官方 signoff；VM1 与各 dry run 均 append-only 保留 |

残余：U-REBUILD-ISOLATED（经 control 的真实 recovery 不可达 ISOLATED；发布门以注入依赖报告验证并明确标注，真实 recovery ISOLATED 归 M6b）、U-A1 不可信/进程隔离 host 执行器（本 WP 只提供 host-trusted SAME_PROCESS 真实执行器；进程隔离执行器属 M8/WP-16）、U-UNKNOWN（commit 未知故障注入仍属 update 侧未覆盖，本次 P03 未包含）、U-ISOLATION-OS、U-SIGNATURE、U-POWER/PERF 等见 §3/§7/§8；不改变“不关闭整项/G 门”口径。

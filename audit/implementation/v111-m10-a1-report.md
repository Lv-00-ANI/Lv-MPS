# lv-MPS M10 WP-15 实现报告：A1 真实候选执行上下文/执行器与 U-UNKNOWN

日期：2026-12-20；任务：task-84（WP-15）；写区：`src/v111/kernel/update/**`、`src/v111/internal/update/**`、`tests/v111/{unit,negative,adversarial}/*m10_a1*`（另经 lead 明确授权适配旧 `m6c_update` 实现侧用例）；不提交。

## 1 依据与范围

- 生效契约：`include/lvmps/kernel/update.h`（`LVMPS_UPDATE_API_VERSION=2`，`LVMPS_UPDATE_A1_EXEC_API_VERSION=1`；M10 C4，D-7），`P-013`，`audit/implementation/v111-m10-contract-report.md` §2.4，`v111-m10-gap-plan.md` WP-15。
- 目标：A1 不再以 staged 结构自检/预算估算冒充候选执行；必须在受控 staging 中真实创建候选执行域、经真实内核插件装载器加载候选入口、在旧/当前规则与旧/当前内核授权下计量真实预算与结果、失败/拒绝/未知/预算耗尽/清理失败均保留旧代且 `candidate_rules_active=0`；commit 未知故障注入与双写者并发可复跑；旧测试按新语义适配并以真实 loader/CellCore 接线。
- 未改公共头、Makefile、scripts、harness、旧树、external、D13；未提交。

## 2 实现

### 2.1 A1 检查 `src/v111/kernel/update/update_a1.c`（`upd_check_a1_impl`）

- **legacy fail closed**：`struct_size` 等于 `offsetof(lv_update_a1_request, exec)`（旧 ABI）或 `exec==NULL` 时不构成 A1 证据：`LV_E_NOT_READY`、diag detail `update.a1`、`a1_state=LV_UPDATE_A1_EXEC_NOT_STARTED`、`a1_started=0`、attempt `REJECTED`、A1 失败位记录，零 launch/load/新代。
- **执行上下文校验**：要求完整 `lv_update_a1_exec_context`（struct_size/flags/reserved）、`exec` ops api_version/struct_size/launch/stop、真实非空 loader/cells/handles/gate/faults、staging_isolation 结构合法、candidate_entry_artifact/path 非空有界、`max_candidate_plugins∈[1,64]`、evidence 形状合法；缺失/不完整失败关闭。
- **真实 staging 绑定**：staging 路径必须等于 stage 捕获值且非 kernel/structure 仓库；候选入口必须在 staging 目录下（拒绝 `..`）；入口文件必须存在、为普通文件、≤128MiB，且其 SHA-256 等于候选镜像中 `candidate_entry_artifact` 的制品摘要（A1 绑定实际被加载文件与候选镜像，不信任声明路径）。
- **旧/当前规则检验**：launch 之前调用 `upd_validate_active_authority`（active generation/规则内容哈希/kernel-auth 绑定与 store 当前绑定）；launch 之后再检验一次，候选执行期间篡改旧规则即失败并停止清理。
- **部署/隔离准入**：launch 之前对候选部署记录重新 `lvmps_deployment_validate` + `lvmps_deployment_check`（操作者锚 + `exec->staging_isolation`），仅 ADMIT 且非 observation-only、VERIFIED 才启动；REFUSE→`LV_E_OUT_OF_SCOPE`/`LV_REASON_MODE_VIOLATION`（或决策原因）、diag detail `update.deployment_refused`、`a1_state=REFUSED`、零 launch。
- **预算**：`budget_steps/bytes/depth` 必须非零且有界（1Mi/1GiB/64）；不合法者不启动、`update.a1_budget`、`BUDGET_EXHAUSTED`。有效预算内真实 launch 后按执行记录实际 `steps/bytes/depth` 计量；超预算→尝试 stop/清理、`a1_state=BUDGET_EXHAUSTED`、`LV_E_NOT_READY/LV_REASON_BUDGET_EXHAUSTED/update.a1_budget`，结果保留实际用量。
- **观察一致性**：PASSED 仅在 launch 返回 `LV_OK` 且记录 `struct_size` 正确、`started=1`、合法 launcher id、合法 Cell 且 Cell 在真实 CellCore 中为 RUNNING、加载记录为 ACTIVE 且其插件 Cell 的 parent 为该 staging Cell、`plugins_loaded∈[1,max_candidate_plugins]`、实际 isolation form 等于 host 报告值、非 observation-only、实际 steps/bytes/depth/elapsed 均非零时成立；任何声称通过但未真实启动/伪造观察的结果失败关闭（`a1_state` 退化为 UNKNOWN/REFUSED/FAILED，绝不 PASSED）。
- **stop/清理**：每次 `started=1` 的 launch（无论 launch 返回成功或失败、预算耗尽、旧规则检验失败）都调用 `exec->stop`；仅当 stop 返回 `LV_OK`、记录 `STOPPED/started=1/同 launch_id/同 cell`、CellCore 中该 Cell 为 DESTROYED（或已不存在）、loader 记录为 UNLOADED（或 FAILED 且无 FINI_FAILED 残留）才 `a1_cleanup_done=1`；否则 `a1_cleanup_done=0`、`a1_state=UNKNOWN`、`LV_E_NOT_READY/LV_REASON_UNKNOWN_OUTCOME`、追加 `fault_log` CRITICAL 事实并保留残余责任，不报通过。
- **结果字段**：所有 `a1_*` 字段（started/state/isolation_form/cleanup_done/launch_id/load_id/cell/budget_used_depth/elapsed_ns/plugins_loaded）与 `budget_used_steps/bytes` 均来自实际执行观察；`candidate_rules_active` 始终 0；通过/失败都由 `upd_check_record_pass/failure` 持久化 attempt（失败→REJECTED、旧代不变）。
- **错误 detail**：一般 A1 失败 `update.a1`；预算 `update.a1_budget`；部署/隔离拒绝 `update.deployment_refused`；成功/失败原因码/槽位/evidence 按 `update.h` 闭集。**L0-M10-01 对齐**：legacy 无 context / 旧 `struct_size` 的 fail-closed 统一为 `LV_E_NOT_READY + LV_REASON_NOT_READY + update.a1`（lead 已修 `update.h` 注释；实现与测试同步为 NOT_READY，无双口径）。

### 2.2 真实 staging 执行器 `src/v111/kernel/update/update_a1_exec.c` + `src/v111/internal/update/update_a1_exec.h`

- 提供 `lvmps_update_a1_inproc_exec_*` 适配器（非公共 ABI），实现 `lv_update_a1_exec_ops`；仅接受 host-trusted `SAME_PROCESS` 且 VERIFIED、非 observation-only 的 staging（拒绝其他/不可信/仅观察隔离，拒绝非默认入口符号，因为真实内核插件装载器只解析 `lvmps_kernel_plugin_v1`）。
- **launch**：真实 `lvmps_cell_core_add` 创建 staging Cell（CREATED→LOADING→READY），真实 `lvmps_plugin_loader_load` 以该 Cell 为 parent 加载 `candidate_entry_path` 的真实 `.so`（运行候选 init/自检，装载器创建候选插件子 Cell）；成功后校验加载记录/子 Cell 归属，staging→RUNNING，返回真实 cell/launch_id/load_id/plugins_loaded、实际 isolation、时钟计的 elapsed_ns、实际计量的 steps（内核侧 launch 操作计数）/bytes（路径/记录/插件标识实际检查字节）/depth（staging+插件 Cell=2）。init 失败但已创建候选 Cell 时 `started=1/state=FAILED` 并保留 staging Cell 供 stop；dlopen/ABI 等失败零 Cell 时清理 staging 并 `state=REFUSED/started=0`。
- **stop**：对活动 launch 卸载候选入口（若 loader 记录仍需卸载）、优雅 DRAINING→DRAINED→DESTROYED 或强制 FAILED→DESTROYED 销毁 staging Cell、核对 loader 记录已清理；成功释放活动槽并返回 STOPPED；失败保留槽（可重试，residual）并写 fault 事实。`destroy` 在仍有活动槽时拒绝（`LV_E_NOT_READY`）。
- 只做真实同进程受控 staging（host-trusted）；不可信/进程隔离由 host 通过同一 `exec` ops 提供独立执行器（本 WP 未实现 host 进程执行器，见 §5）。

### 2.3 既有 A0 参数校验修复（`src/v111/kernel/update/update_checks.c`）

- A0 对 `staging_isolation->flags` 误用 `flags & ~LV_ISOLATION_APPLIED_FLAG_RESERVED_MASK`，使任何合法 `flags=VERIFIED(1)` 被当成 `update.args`；改为 `flags & LV_ISOLATION_APPLIED_FLAG_RESERVED_MASK`（拒绝保留位）。该路径仅在 `staging_isolation!=NULL` 时触发，旧 NULL 用例不受影响；修复后真实 A0 可接收 host 报告的实际隔离（也是 WP-15 真实 staging 接线前提）。

### 2.4 旧实现侧用例适配（经 lead 明确授权）

- `tests/v111/unit/m6c_update_test_util.h`：增加真实 A1 环境（fault log/handles/gate/loader/inproc executor）与 `m6cu_a1_prepare/fill_request`；`m6cu_flow_init` 与各 A1 调用改用真实 exec context；staging 目录放入真实 `loader_ok.so` 字节并登记匹配 artifact 摘要。
- `tests/v111/unit/m6c_update_test.c`、`tests/v111/negative/neg_m6c_update_a1_budget.c`、`neg_m6c_update_a2_contract.c`：改用真实 A1 请求；保留并加强原断言（CAS/旧 auth/自批/预算均未弱化），A1 断言增加 started/PASSED/cleanup/candidate inactive。
- 未改独立验证探针 `tests/v111/independent/m6c/**`（由 m6c-verifier 适配）。

## 3 新增测试

- `tests/v111/unit/m10_a1_real_test.c`：legacy exec==NULL 与旧 struct_size fail closed；真实 pass（loader_ok.so：真实启动/加载/卸载/销毁、a1_* 实际值、旧 gate 未调用）；init 失败（loader_init_fail.so：started=1/FAILED/cleanup=1/具名失败/fault）；tiny byte budget（真实 launch→BUDGET_EXHAUSTED→清理→actual usage>1）；zero budget 不启动；observation-only/unverified isolation 拒绝；stop 失败→cleanup_done=0/UNKNOWN/残余 Cell 与插件保留/fault/后续真实 stop 重试清理；旧规则篡改不启动。
- `tests/v111/unit/m10_a1_retain_test.c`：先真实提交 gen1；重开以 gen1 规则为旧规则；真实候选 A1 预算失败后 gen1 仍 ACTIVE（旧规则/镜像不变）、旧代 retained=1、candidate_rules_active=0、无新代、git tip 未移动。
- `tests/v111/unit/m10_a1_unknown_test.c`：经包装真实 store 在 git commit 之后注入 publish_object 失败（先 `attempts/` 后 `generations/`）：commit 返回 `LV_E_NOT_READY/UNKNOWN_OUTCOME/update.commit_unknown`、flags COMMIT_UNKNOWN、state COMMITTING、candidate_rules_active=0；之后 status 从 git 权威状态 finalize 为 COMMITTED（gen1 active/rules active）；双 update 句柄（attempt 1 与 2）屏障并发 commit：恰一成功（gen1）、另一具名失败且 status 非 COMMITTED/未激活、最终仅一条 generation 记录。
- `tests/v111/adversarial/adv_m10_a1_fake_pass.c`：六种伪造/不一致执行记录（未启动声称通过、零 launch_id、零/伪造 load_id、伪造 start 但 launch 报错、零计量）均不得通过/不得激活；launch 后篡改旧规则→post 检验失败→调用 stop 清理→REJECTED。
- `tests/v111/negative/neg_m10_a1_legacy.c`（NOT_READY）：legacy 无 context fail closed 且零 launch/零新代；`neg_m10_a1_isolation.c`（MODE_VIOLATION）：observation-only 隔离拒绝、update.deployment_refused、零 launch；`neg_m10_a1_budget.c`（BUDGET_EXHAUSTED）：tiny byte budget 真实启动→清理→update.a1_budget→REJECTED。

## 4 验证记录（WSL Ubuntu，GCC 11.4；BUILD=/var/tmp/lv-mps-a1）

- 构建：`wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make BUILD=/var/tmp/lv-mps-a1 v111-build'` → RC=0；新增/修改源在 `-std=c17 -O2 -Wall -Wextra -Werror ...` 下通过编译（含 `update_a1.c`、`update_a1_exec.c`、`update_checks.c`）。
- 实现侧套件（L0-M10-01 NOT_READY 对齐后，当前树顺序执行 `make BUILD=/var/tmp/lv-mps-a1 v111-build`、`v111-unit`、`v111-negative`、`v111-adversarial`；日志 `/var/tmp/l0-build.log`、`/var/tmp/l0-unit.log`、`/var/tmp/l0-neg.log`、`/var/tmp/l0-adv.log`）：
  - unit：**131/131 全 PASS**。
  - negative：**224/224 全 PASS**。
  - adversarial：**67/67 全 PASS**（见 `/var/tmp/l0-adv.log`）。
  - 本 lane 直接 PASS 行：`PASS unit/m10_a1_real_test exit=0`、`PASS unit/m10_a1_retain_test exit=0`、`PASS unit/m10_a1_unknown_test exit=0`、`PASS negative/neg_m10_a1_budget exit=1 reason=BUDGET_EXHAUSTED side_effect=0`、`PASS negative/neg_m10_a1_isolation exit=1 reason=MODE_VIOLATION side_effect=0`、`PASS negative/neg_m10_a1_legacy exit=1 reason=NOT_READY side_effect=0`、`PASS adversarial/adv_m10_a1_fake_pass exit=0`。
  - 适配的旧 m6c update 用例：`PASS unit/m6c_update_test exit=0`、`PASS unit/m6c_update_wrapper_test exit=0`、`PASS negative/neg_m6c_update_a1_budget exit=1 reason=BUDGET_EXHAUSTED side_effect=0`、`PASS negative/neg_m6c_update_a2_contract exit=1 reason=OWNER_MISMATCH side_effect=0`、`PASS negative/neg_m6c_update_a3_copy exit=1 reason=OUT_OF_SCOPE side_effect=0`、`PASS negative/neg_m6c_update_a3_version_only exit=1 reason=OUT_OF_SCOPE side_effect=0`、`PASS negative/neg_m6c_update_old_auth_replaced exit=1 reason=BINDING_STALE side_effect=0`、`PASS negative/neg_m6c_update_self_approval exit=1 reason=OWNER_MISMATCH side_effect=0`。
- `bash scripts/check-ascii.sh`：RC=0，`OK ascii: 205 files ...`。
- 复跑注意：`v111-unit` 必须在当前树至少重编/重链一次（A0 mask 修复与 legacy 用例修正后旧二进制不代表当前源码）。
- **m6c-verifier P03 适配复跑（最终 PASS）**：首轮 09:07 版探针失败定位为 verifier 新加 `m6cv_candidate_plugin.c` 的 `plugin_id_hash` 硬编码错误（真实 loader 校验 FNV-1a(`m6cv.candidate.entry`)=`0x8b6628323d9b0b8e`）并已通知；verifier 修正 hash 并重链（须先重编 lib 再重链探针，避免旧 api=1 静态库）后，用 `build_probe.sh /var/tmp/lv-mps-a1 /var/tmp/a1-p03 m6cv_p03_update` 重编并实跑：**verdict=pass，expected=56 checked=56 passes=56 failures=0 blocked=0**（P03.A11 真实 A1：a1_started=1/a1_state=PASSED/a1_cleanup_done=1/a1_launch_id!=0/a1_cell 有效/a1_isolation_form=SAME_PROCESS/a1_budget_used_depth>0/launch+stop 参与；P03.N16 旧 struct_size 与 N17 exec NULL → E_NOT_READY/NOT_READY/update.a1，N18/N19 fail-closed）。m6c-verifier 同步报告全量 dry run 8 探针 219/219 pass（P03 56、P06 23）。

- 关键反例/故障注入覆盖证据（均由上述测试实跑）：
  - legacy（exec==NULL / 旧 struct_size）→ `E_NOT_READY/NOT_READY/update.a1`（L0-M10-01）、`a1_started=0`、`a1_state=NOT_STARTED`、无 loader 记录、attempt REJECTED、零新代（`m10_a1_real_test.legacy_*`、`neg_m10_a1_legacy`）。
  - 真实候选 pass → loader 记录 ACTIVE→UNLOADED、staging Cell DESTROYED、`a1_load_id/launch_id/cell/plugins_loaded=1/depth=2/elapsed>0/steps>0/bytes>0`、旧 gate 未准入、attempt CHECKING、`candidate_rules_active=0`（`m10_a1_real_test.real_pass`）。
  - init 失败 → started=1/FAILED/cleanup=1、loader FAILED 记录、fault 事实、attempt REJECTED、零新代（`real_init_failure`）；tiny bytes budget → 实际启动后 BUDGET_EXHAUSTED/cleanup=1/used>budget（`budget_exhausted`、`neg_m10_a1_budget`）；zero budget → 零 launch；observation-only/unverified isolation → REFUSED/零 launch（`isolation_refusals`、`neg_m10_a1_isolation`）。
  - stop 失败注入 → `a1_cleanup_done=0`、`a1_state=UNKNOWN`、staging Cell 仍存在、loader 仍 ACTIVE、fault 记录、adapter destroy 拒绝；随后真实 stop 重试成功销毁/卸载（`cleanup_residual_and_retry`）。
  - 旧代保留：先提交 gen1，再在重开服务上 A1 预算失败 → gen1 仍 ACTIVE、规则/镜像不变、`old_generation_retained=1`、`candidate_rules_active=0`、无新代、`git main` tip 未移动（`m10_a1_retain_test`）。
  - U-UNKNOWN：在 git commit 已存在后注入 store `publish_object` 失败（`attempts/` 与 `generations/` 两种）→ commit 返回 `E_NOT_READY/UNKNOWN_OUTCOME/update.commit_unknown`、flags `COMMIT_UNKNOWN`、state COMMITTING、candidate_rules_active=0；随后 `status` 由 git 权威状态 finalize 为 COMMITTED（gen1 ACTIVE、rules active）；双写者（attempt 1/2、屏障并发）恰一成功，败者具名失败/未激活/status 非 COMMITTED、最终仅 1 条 generation（`m10_a1_unknown_test`）。
  - 对抗：六类伪造执行记录均不通过；launch 后篡改旧规则被 post 检验捕获→stop 清理→REJECTED（`adv_m10_a1_fake_pass`）。

## 5 残余/未覆盖

- 独立验证（`audit/verification/v111/M10` WP-15 探针、m6c P03 探针适配）由 verifier 负责；本报告只声明实现侧 unit/negative/adversarial 自测结果，不声称 MPS-19/MPS-31 整项通过，不把实现测试当独立证据。
- 本 WP 提供真实 host-trusted 同进程受控 staging 执行器；不可信代码的独立/隔离进程候选执行器需 host 通过 `lv_update_a1_exec_ops` 提供（本 WP 未实现 host 进程适配器；context 未含 host 指针）。该残余登记为后续联调/隔离工作（M8/WP-16），不改变 A1 对真实启动/旧规则/清理的失败关闭语义。
- 多版本真实制品/历史发布版、信任锚/签名（U2/U4/U5）仍为外部；A0–A3 与初始根/部署记录独立验收未在本 WP 完成。
- `tests/v111/independent/m6c/probes/m6cv_p03_update.c` 已由 m6c-verifier 适配为真实 exec context，并在本实现上实跑 P03 56/56 pass（含 legacy NOT_READY N16/N17 与真实 A1 A11）；完整独立验收/门结论仍归 verifier/lead，本报告不替代之。
- L0-M10-01：lead 已把 `update.h` legacy A1 注释统一为 `LV_E_NOT_READY / LV_REASON_NOT_READY / update.a1`；本实现/测试/报告已同步为 NOT_READY，无残留双口径。

## 6 并发 flake 定位与修复（task-98 / FLAKE-3：m10_a1_unknown_test signal 6）

- **复现（修复前，/var/tmp/lv-mps-a1）**：直接串行循环 30 次 `m10_a1_unknown_test` 在第 4 次 Segfault（exit 139）；`MALLOC_CHECK_=3 MALLOC_PERTURB_=165` 下第 1 次 Aborted（exit 134），glibc 诊断 `malloc(): unaligned tcache chunk detected`（堆元数据破坏）。拆测：注入分支（`unknown_injection` only）30/30 无崩溃；并发双写者分支（`dual_writer` only）第 4 次 Segfault，确认竞态在并发 commit 路径而非注入路径。
- **定位（ThreadSanitizer）**：单独 TSan 构建 `/var/tmp/lv-mps-a1-tsan`（`V111_CFLAGS` 加 `-O1 -g -fsanitize=thread -fno-omit-frame-pointer`，测试同 flags 链接；`setarch x86_64 -R` 规避 WSL ASLR 映射）。TSan 报 5 条 data race，全部位于 `src/v111/kernel/store/store_bindings.c:216/217 binding_bufs_clear`：`lvmps_store_get_binding` 读写/释放 `store->binding_bufs` 未加 store 锁；两个 update 句柄共享同一真实 `lv_store` 句柄并发 commit 时，都经 `upd_check_kernel_auth_current` → `lvmps_store_get_binding` 并发 clear/add 同一每句柄借用缓冲 → 堆破坏（double free/realloc 竞争）。`upd_check_kernel_auth_current` 只读取 `st/content_hash/record_generation`。
- **修复（update 写区）**：`src/v111/kernel/update/update_service.c` 增加 `static pthread_mutex_t upd_binding_read_lock`，仅在 `upd_check_kernel_auth_current` 调用 `store->get_binding` 及快照上述标量字段期间持有（冷控制路径，不在门热路径）；git commit CAS/提交状态机仍真正并发。未修改 store 源（非本 WP 写区），未弱化 `m10_a1_unknown_test` 的 fail-closed/UNKNOWN/旧代/恰一成功等任何断言；`m10_a1_unknown_test.c` 仅补注释说明共享 store 句柄的双写者语义。
- **修复后验证**：
  - TSan：同一 TSan 配置重编 lib+测试实跑 → `0` 条 `WARNING: ThreadSanitizer`，`m10_a1_unknown_test: PASS`。
  - 压力：`MALLOC_CHECK_=3 MALLOC_PERTURB_=165` 下 4 路并发 × 15 轮 = **60/60 rc=0**（日志 `/var/tmp/a1-stress-parallel.log`，`grep -c rc=0`=60，无 rc≠0）；串行 `m10_a1_unknown_test` 连续复跑 **37/37 rc=0**（达到 ≥30 要求后停止，日志 `/var/tmp/a1-stress-serial-fixed.log`）。
  - 全量：修复后重新 `make BUILD=/var/tmp/lv-mps-a1 v111-test` → **423/423 全 PASS**（`unit:132/132,negative:224/224,adversarial:67/67 total=423 passed=423 failed=0`，日志 `/var/tmp/a1-fix-v111-test.log`），无 signal 6/abort；同时复跑前全量修复证据与 TSan 0 warning 记录。
- **残余/建议**：`lvmps_store_get_binding`/`binding_bufs_clear` 本身对所有共享同一 `lv_store` 句柄的并发调用者仍不线程安全（本 WP 不能改 store 写区）；建议 store owner 在 `get_binding` 路径取 store→lock 或去掉每句柄借用缓冲，从根上支持多 update 实例共享 store 句柄。update 层修复已使该双写者/同库复跑稳定。

# lv-MPS M10.2 报告：M6c P06 修复（recovery 集成 rebuild→publish 门，U-REBUILD-FULL）

| 项 | 内容 |
|---|---|
| 任务 | task-72（M10.2）：M6c P06 修复：recovery 集成 rebuild→publish 门 |
| 执行者 | m6c-p06-fix（lead 委派） |
| 日期 | 2026-12-20 |
| 状态 | **实现侧完成并自测通过；独立 P06 由 m6c-verifier 在其写区落盘并重跑（本报告不计独立验收）**；未提交、未推送 |
| 设计依据 | D13 v1.11 §10.4/§10.6/§12/§18；P-013 D6/D7；冻结头 include/lvmps/kernel/{process,recovery,host,store,binding,artifact,retire}.h；M6c 契约评审 D-8/D-9；M6c 验证报告与 acceptance-plan（U-REBUILD-FULL）；M6b recovery/store 实现与测试夹具 |
| 写区 | src/v111/kernel/process/control_steps.c、tests/v111/unit/m6c_process_rebuild_gate_test.c、本报告；未改公共头、其他 lane、Makefile/scripts/harness、旧树、external、D13；未提交 |

## 1 背景与直接原因

- M6c 独立验证报告（audit/verification/v111/M6c/report.md）：P06 记 **blocked**（1 expected, 0 checked），U-REBUILD-FULL 未覆盖；EU4 与 MPS-12/MPS-48 切片因此记 blocked（**不关闭任何 MPS 整项/G 门**，不宣称生产可用）。
- 直接原因在验证侧：独立探针目录只有 P01–P05，\`tests/v111/independent/m6c/probes/m6cv_p06_rebuild.c\` 不存在，probes.conf 将 P06 登记为 "not implemented; blocked"；并非 \`rebuild_recover -> publish\` 完全没有实现（m6c_host 报告与 control_steps.c 已有真实 recovery.run 接线，但只有 COMPLETE 路径的单元测试）。
- lead 确认：独立 P06 探针属 m6c-verifier 写区，本任务不改 tests/v111/independent/m6c/**；本任务负责实现侧逐条补齐并新增单元测试，完成后通知 verifier 正式启用 P06。

## 2 实现侧逐条核对与修复（src/v111/kernel/process/control_steps.c）

对照 process.h 第 7 节、D-8/D-9 与 M6c 验收计划 EU4/MPS-48，修复以下可观察缺陷：

| # | 位置（修复后行号） | 原问题 | 修复 |
|---:|---|---|---|
| 1 | 1009-1018 | recovery 报告声称 COMPLETE 但 pending/skipped/residual/blocked_instances/reconcile_open 非零时仍按成功处理 | **fail-closed 归一化**：这种报告归为 BLOCKED（有 blocked_instances）或 INCOMPLETE；同时把归一化后的 state 写回 out_report，调用方与 txn 观察一致 |
| 2 | 1028 | txn.pending_items = rep.pending + rep.skipped，而 recovery 合约中 skipped 已计入 pending（skipped <= pending），重复计数 | pending_items = rep.pending（skipped 仍保留在 pending 内） |
| 3 | 1031-1041 | txn.binding_missing 只认 AUTH/TYPE 的 ABSENT/CORRUPT；EXPIRED/REVOKED 缺失绑定未计入 | 任何非 ACTIVE（0 表示未检查）的 AUTH/TYPE binding 状态都计入 binding_missing，仍按 recovery 状态走 BLOCKED/INCOMPLETE，绝不回退默认放行 |
| 4 | 1146-1163 | publish 对任意 "非 COMPLETE 且非 ISOLATED" 状态都可在 ALLOW_BLOCKED_AFFECTED 下发布（包括未知/空 state） | 仅 BLOCKED/INCOMPLETE 可带 ALLOW_BLOCKED_AFFECTED；其它非 COMPLETE 状态（含 state=0）一律拒绝（rebuild.recovery_incomplete），不默认放行 |
| 5 | 1164-1172 | publish 里 residual_items += pending_items 非幂等；publish 失败后重试会重复累加 | 每次 publish 尝试都从 report 派生：pending_items=report_pending；residual_items=report_residual + pending（幂等）；pending 保留为未结工作，blocked != success |
| 6 | 1120-1129 | publish 的无效 new_holder/new_endpoint 返回 LV_E_NOT_READY/rebuild.args（与头错误表“bad args -> LV_E_INTERNAL/rebuild.args”不符）；evidence.data==NULL 未校验 | 无效 new_holder/new_endpoint -> LV_E_INTERNAL/INTERNAL/rebuild.args；缺 evidence（len==0 或 data==NULL）-> LV_E_NOT_READY/rebuild.evidence |
| 7 | 1236-1244 | rebuild_finish 对非法 flags 与缺 evidence 一律返回 rebuild.release_blocked | flags 非 0 -> LV_E_INTERNAL/rebuild.args；缺 evidence 保持 LV_E_NOT_READY/rebuild.release_blocked；旧引用仍只在成功 finish 后 old_released=1 |

未改变的可观察语义（对 verifier 的确认）：rebuild.recovery_isolated / rebuild.recovery_blocked / rebuild.recovery_incomplete / rebuild.phase / control.not_published / rebuild.old_not_isolated / rebuild.registration_list_missing / rebuild.duplicate_task / rebuild.instance_mismatch / rebuild.artifact_mismatch / rebuild.old_alive / control.endpoint_mismatch / rebuild.release_blocked / rebuild.evidence 等既有 detail token 与状态映射保持不变。

仍然成立的关键门（核对通过）：rebuild_begin 先 fence 旧代（无隔离证据/无 takeover list/摘要不符/重复任务拒绝）、classify 计数 ALIVE/LOST/UNVERIFIABLE、recover 调真实 recovery.run（CRASH_REBUILD，传递 isolation/anchor/recovery_instances/pending/probes/durability）、ISOLATED 不论是否带 ALLOW 都拒绝发布且旧代保持 fenced/未释放、INCOMPLETE/BLOCKED 默认拒绝且带 ALLOW_BLOCKED_AFFECTED 才发布并置 BLOCKED_AFFECTED 观察与记录标志、pending 不重放且发布/释放后仍保留、kernel_bindings_changed 恒 0、finish 仅在新代已发布+证据后 old_released=1。

## 3 新增实现侧测试

**tests/v111/unit/m6c_process_rebuild_gate_test.c**（新增，84 条断言，全部通过）使用真实 store/git/type-system/recovery（m6brec 夹具）并通过公开 control ops（lvmps_control_ops_v1）驱动：

- **ISOLATED 发布门**：用公共 lv_recovery_ops 表的依赖包装器（默认委托真实 recovery.run，仅本场景把真实形状报告置为 state=ISOLATED/first_diff_kind=SNAPSHOT）验证：recover 返回 rebuild.recovery_isolated；publish 不带/带 ALLOW_BLOCKED_AFFECTED 都拒绝；不发布新代；旧代保持 fenced/未释放；旧命令继续 OLD_GENERATION；txn 保持 RECOVERED 且无 BLOCKED_AFFECTED；abort 后旧代仍 fenced、不复活。**注：这是 control 发布门对依赖报告的处理，不是真实 recovery 产生的 ISOLATED（见 §5 接口不可达说明）。**
- **INCOMPLETE（真实 recovery + 未决 pending）**：注册 pending item 与只读 probe 返回 INDETERMINATE；report INCOMPLETE/pending>=1/confirmed=0；probe 仅调用 1 次；pending ledger 中 resolution=UNKNOWN、action 非 CONFIRMED/NOT_PERFORMED；publish 无 ALLOW 拒绝（rebuild.recovery_incomplete），带 ALLOW 发布成功且 txn.pending_items==report.pending、residual_items==report.residual+report.pending（无重复计数）、BLOCKED_AFFECTED 观察；发布后 pending 仍在、probe 调用数仍为 1（不重放）；finish 缺证据拒绝、非法 flags 拒绝、有证据成功并 old_released=1；旧命令拒绝/新命令接受；abort-after-publish 拒绝。
- **BLOCKED（真实 recovery，UNVERIFIABLE 实例）**：classify unverifiable=1、alive=0；report BLOCKED/blocked_instances=1；publish 无 ALLOW 拒绝（rebuild.recovery_blocked）、带 ALLOW 发布后 txn/record blocked_instances=1、BLOCKED_AFFECTED flag、old_released=0、kernel_bindings_changed=0；finish 释放旧引用并保留 blocked flag。
- **BLOCKED（真实 recovery，缺 AUTH binding）**：report BLOCKED、binding_auth_state 非 ACTIVE；publish 无 ALLOW 拒绝；带 ALLOW 后 txn.binding_missing>=1、BLOCKED_AFFECTED；old_released=0；finish 释放旧引用。
- **BLOCKED（真实 recovery，过期 AUTH binding）**：注册短有效期（500ms）AUTH binding（issued_at 由 store 重写、content_hash 重算）并等待过期后 recover；binding_auth_state=EXPIRED，report BLOCKED，带 ALLOW 发布后 txn.binding_missing>=1，验证非 ACTIVE 状态映射。
- **拒绝/阶段顺序**：begin 无隔离证据 old_not_isolated、缺 takeover ref/摘要篡改 registration_list_missing、重复任务 duplicate_task、old/new holder 相同 old_alive、失败 begin 不改旧记录；recover-before-classify / publish-before-recover / finish-before-publish -> rebuild.phase；classify 缺少清单 instance_mismatch、缺证据 rebuild.evidence、image commit 改变 artifact_mismatch、ALIVE 缺 process/endpoint rebuild.evidence；recover 带 ALLOW flag 拒绝 rebuild.args；publish 无效 holder/endpoint -> rebuild.args、缺 evidence -> rebuild.evidence、new_holder=old_holder -> old_alive、endpoint 不符 -> control.endpoint_mismatch；COMPLETE 时带 ALLOW flag 不被标 blocked；发布后旧代命令拒绝/新代接受；finish 释放旧引用。

## 4 验证证据（WSL，本工作树）

环境：WSL2 Ubuntu 22.04，gcc 11.4.0；仓库 /mnt/c/Users/xingg/Desktop/lv-MPS；私有 BUILD=/var/tmp/lv-mps-m10-p06（不占团队 BUILD）。

| 检查 | 命令（WSL 内） | 结果 |
|---|---|---|
| 语法/构建 + 新测试 | \`make -s -j8 LV_MPS_INTERNAL=1 BUILD=/var/tmp/lv-mps-m10-p06 /var/tmp/lv-mps-m10-p06/v111/tests/unit/m6c_process_rebuild_gate_test\`（C17 -Werror） | MAKE_RC=0 |
| 新门测试运行 | \`timeout 180 .../m6c_process_rebuild_gate_test\` | exit 0，\`[m6c_rebuild_gate] passed=84 failed=0\` |
| 既有重建测试回归 | \`timeout 180 .../m6c_process_rebuild_test\` | exit 0，\`[m6c_rebuild] failed=0\` |
| 既有 control 测试回归 | \`timeout 180 .../m6c_process_control_test\` | exit 0，\`[m6c_control] failed=0\` |
| 既有 host/control 测试回归 | \`timeout 120 .../m6c_host_control_test\` | exit 0，\`[m6c_host_control] failed=0\`（最终小补丁前运行） |
| ASCII 检查 | \`bash scripts/check-ascii.sh\` | \`OK ascii: 185 files\` |
| 头/契约检查 | \`make -s -j8 BUILD=/var/tmp/lv-mps-m10-p06 v111-check\` | 复跑时**未完成**：并发 lane（m8-hotpath-fix）正在改 \`src/v111/kernel/cell/gate.c:909\`，编译报 atomic_store_explicit 指针类型不兼容（-Werror）；该文件不在本任务写区，非本改动引入。本任务测试二进制（含 liblvmps_v111.a）在同一 BUILD 于该编辑前已成功构建并通过。待该 lane 稳定后由 lead/verifier 复跑 v111-check/v111-test。 |

## 5 未覆盖、接口限制与残余

1. **独立 P06 未由本任务执行/计数**：按 lead 确认，tests/v111/independent/m6c/** 是 m6c-verifier 写区；本任务不修改、不把实现侧 84 断言计入独立验收。verifier 已告知其 P06 方案（真实 recovery 覆盖 COMPLETE/INCOMPLETE/BLOCKED；ISOLATED 用公共 ops 依赖注入；finish 释放旧引用；拒绝路径），待其落盘、dry run 与 lead 冻结后正式 signoff。
2. **经 lv_control_step 用真实 recovery 触发 ISOLATED 的公共输入不可达**：lv_control_step 不含 recovery 请求的 materials / txns 字段，control 只传 anchor/recovery_instances/pending/probes；真实 recovery 的 ISOLATED 来自 snapshot re-export mismatch、material/cache mismatch、reconcile digest mismatch。未改公共头（lead 要求，必要时先报）。该门用依赖注入的报告验证，并在测试/报告/探针中显式标注；不声称真实 recovery 经 control 可达 ISOLATED。
3. **绑定状态覆盖**：AUTH 缺失与过期已由真实 recovery 走到 BLOCKED；REVOKED/CORRUPT 的 binding_missing 计数按同一非 ACTIVE 分支实现，但未逐一构造正例；TYPE binding 缺失未单独设场景（同一分支）。
4. **v111-check/v111-test 全量**：本任务只跑定向构建/测试；因并发 lane 修改 gate.c 的瞬时编译失败，全量复跑留给 lead/verifier。
5. **独立验收口径**：本报告不关闭 MPS-12/MPS-48/MPS-19 等整项或 G 门，不宣称生产可用；U-REBUILD-FULL 的关闭以 verifier 的独立 P06 正式 run 为准。

## 6 协调记录

- lead：task-72 已 claim（owner m6c-p06-fix）；确认独立 P06 写区归 m6c-verifier；中途按 lead 要求暂停写入、lead 发“继续”后恢复。
- m6c-verifier：已对接其 P06 构造方案；已告知本任务修复点、detail token 保持项、ISOLATED 接口不可达与注入建议；实现完成后通知其 dry run / 等 lead 冻结正式 signoff。
- 其他 lane：未修改其写区；观察到 m8-hotpath-fix 的 gate.c 并发编辑导致的瞬时 v111-check 失败，仅记录不代为修复。

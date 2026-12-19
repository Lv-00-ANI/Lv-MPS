# O5 撤销排序/暂停、跨域补偿、四栏报告、export/resume（M5-P05）

依据：`kernel/revocation.h` L132–252/L545–640/L742–828；`kernel/effect.h` L655–743/L1243–1338；`plugin/dependencies.h` L43–100/L185–326；架构 §9.4；T5 MPS-09/10/38。

## 0 探针边界
同 O4：探针 `lv_effect_ops` 替身 + 真实 revocation 服务。跨域补偿用真实 deps 宿主与较小适配器也可，但本探针主要以契约钩子（compensate/query_compensation）驱动 M5 映射；若使用真实宿主则由 P03 覆盖宿主内部。

## 1 依赖排序、暂停与环
贡献记录 deps（PREDECESSOR/DEPENDS_ON）：X 依赖 Y ⇒ X 必须先撤销。
- 记录在冻结集 {X,Y,Z}；X.dep→Y、Y.dep→Z（Z 独立）。所有可控成功：dispose 调用顺序必须 X 先于 Y、Y 先于 Z（记录每次 dispose 的 contribution_id 序列）；最终 3 项 UNDONE、COMPLETED。
- 暂停：X 的 dispose 结果 UNKNOWN（项 PENDING、attempt 保留）→ 对 Y 不得调用 dispose，Y 项 PENDING 且 basis `revocation.basis_dependency_pending`；Z（不依赖 X/Y）继续并 UNDONE；最终 phase=PENDING、verdict=PENDING、complete=0、pending≥2、undone=1（或 Z 独立）。后续 run（X 仍 UNKNOWN）不重试 X、不执行 Y、Z 不再执行。
- 拒绝传播：X 的 dispose 返回 REFUSED（或 RESIDUAL）→ Y 不 dispose，Y 项 REFUSED basis `revocation.basis_dependency_not_restored`；整体 FAILED、complete=0。
- 依赖环：X.dep→Y、Y.dep→X，默认 DENY → run LV_OK、phase=REFUSED、verdict=REFUSED、complete=0、各项 basis `revocation.basis_dependency_cycle`、cycle_len≥2、cycle_ids 给出具体环链（覆盖 X、Y）；无 dispose/compensate。policy ISOLATE → isolate(COMBINATION) 成功 → ISOLATED、complete=0、无 dispose。
- 集合外依赖：X.dep→Y（Y 不在冻结集）不阻止 X 撤销；X 成功 UNDONE。

## 2 跨域/外部仅补偿；同域 OOB 走 dispose 前向补偿
- 贡献 C 的 resource_owner 为非 domain/task/instance 的另一 Cell（或模板 target_domain 外部），记录即使 boundary=IN_BOUND/disposal_kind=INVERSE：M5 绝不能调用 effects->dispose(C)；只调用 compensate 钩子；dispose_calls(C)=0。
- compensate 钩子返回 OK + outcome=COMPENSATED + state=COMPENSATED + 非空 evidence（+ observed_version 等一致）→ 项 category=COMPENSATED（不进 undone）、basis `revocation.basis_compensated`；phase=COMPLETED、verdict=COMPLETE、complete=1（若范围完整且无其他问题）；报告 compensated=1、undone=0；该贡献 effect 状态不被 M5 改为 UNDONE（替身保持原 APPLIED）。
- COMPENSATED 无 evidence → PENDING（`revocation.basis_compensation_pending`），complete=0，绝不 COMPLETED。
- 适配器 outcome=PENDING/UNKNOWN、或钩子返回非 OK（且提供有效 PENDING/UNKNOWN 结果）→ 项 PENDING；最终 PENDING、complete=0、责任保留。
- outcome=REFUSED → 项 REFUSED（basis `revocation.basis_compensation_refused`），整体 FAILED、complete=0。
- outcome=FAILED → 项 RESIDUAL（basis `revocation.basis_residual`），整体 FAILED、complete=0。
- 未配置 compensate 钩子且存在跨域项 → 项 REFUSED basis `revocation.basis_compensation_unavailable`、整体 FAILED、dispose_calls=0。
- EXTERNAL effect_kind（即使同 domain）：走补偿路线、不调用 dispose；无补偿钩子 → PENDING/补偿或 REFUSED，未解决不完成。
- 同域 OUT_OF_BOUND（effect_kind=STATE，boundary=OUT_OF_BOUND）：调用 effects->dispose（前向补偿）；替身返回 COMPENSATED+VERIFIED+证据+状态 COMPENSATED → 项 COMPENSATED（不计 undone）、compensated 栏增；不调用 compensate 钩子（或按头表若 ENTRY_UNAVAILABLE 才改走补偿）。
- 同域 OOB 且 dispose 报 EXTERNAL_FORWARD/ENTRY_UNAVAILABLE 且配置了补偿适配器 → 走补偿钩子；无适配器 → 保持 PENDING/REFUSED，不报完成。

## 3 补偿重试（有界、先查询）
- 首次 compensate 返回 PENDING → 项 PENDING；第二次 run：先调 query_compensation（query_calls 增 1）；若 query 返回 COMPENSATED+evidence OK → 项 COMPENSATED、COMPLETED，不再调 compensate；若 query 返回 NOT_APPLIED/APPLIED（未补偿）且有效 retry 预算内 → 调 compensate 一次；若 query 返回 UNKNOWN/PENDING/非 OK → 保持 PENDING、不再 compensate。
- retry_limit=0（默认）→ 后续 run 不 query 不 compensate，保持 PENDING。config max_retries=2 + policy retry_limit=1 → 最多一次 query/重试；之后 run 不再调用（调用次数有界且 retry_attempts 不超上限）。
- 无 query_compensation 钩子且 PENDING → 不调用 compensate（不盲重试），保持 PENDING。
- 适配器首次返回非 OK 且声称 COMPENSATED（无有效结果）→ 不得 COMPLETED；按实现裁定 3：有效 PENDING/UNKNOWN/PARTIAL 结果按 PENDING 保留，否则 RESIDUAL+传播错误；oracle：绝无 COMPENSATED/UNDONE 且 complete=0。

## 4 四栏报告与分类映射（in-bound）
- 成功：A/B 各 dispose 返回 UNDONE+VERIFIED+非空证据，且替身状态改为 UNDONE（记录代际增）→ 各项 UNDONE、undone=2、complete=1、verdict=COMPLETE、phase=COMPLETED。
- dispose 声称 UNDONE 但 flags 缺 VERIFIED → 不得 UNDONE；项 RESIDUAL 或 PENDING（oracle 允许两者，记录实际）；complete=0、undone=0（绝不把未验证当完成）。
- dispose 声称 UNDONE+VERIFIED 但 evidence 为空，或替身状态仍 APPLIED（重读不符）→ 不得 UNDONE。
- dispose 返回 ALREADY_DONE：替身状态 UNDONE（已结清）且有证据 → 项 SKIPPED basis already_done；若替身返回 SKIPPED 无证据/无有效依据 → 项 REFUSED basis `revocation.basis_skip_unverified`、unverified_skipped≥1、整体 FAILED。
- 处理前状态：贡献已 UNDONE/COMPENSATED/CANCELLED → 不调用 dispose，项 SKIPPED basis `revocation.basis_already_settled`（handover_ref!=0 用 takeover）；证据非空。
- handover_ref!=0（TRANSFERRED）→ 不调用 dispose、不重复撤销，项 SKIPPED basis `revocation.basis_takeover`；后续 run 不因该贡献仍 APPLIED 判冲突/重做。
- REGISTERED（未施加，INIT_CANCEL 范围）→ 不调用 dispose，项 SKIPPED basis `revocation.basis_unpublished`，证据非空。
- dispose 返回 REFUSED（非共享写位）→ 项 REFUSED basis `revocation.basis_refused_effect`；整体 FAILED。返回 FAILED+RESIDUAL → RESIDUAL；PARTIAL → RESIDUAL；FAILED 无 RESIDUAL 且有 NO_CHANGE → REFUSED，否则 PENDING；UNKNOWN/DEFERRED → PENDING（不重试、不完成）。
- 未知 in-bound：下一 run 重读仍 UNKNOWN → 不调用 dispose、保持 PENDING；外部证据使记录变 APPLIED（替身更新）→ run 再 dispose 一次成功 → UNDONE、COMPLETED。
- 已终态后重现已 UNDONE 的贡献变 APPLIED → 下一 run 不得重做 dispose，项变 RESIDUAL、整体 FAILED、complete=0。
- 四栏算术：报告 items_total==undone+skipped+refused+residual+compensated+pending（oracle 由逐项类别计数验证；不要求 total 相加等于成功）；COMPLETE 仅在无 refused/residual/pending/unverified 且所有项为 UNDONE/SKIPPED(有据)/COMPENSATED。

## 5 export/resume
- export_state 任意阶段；buf=NULL/cap=0 或 cap<所需 → E_ARENA_FULL/CAPACITY/`revocation.list` 且 out.len=所需字节数（>0、无部分成功）。给足缓冲 → LV_OK、len>0、头 8 字节为 "LVMPS-RV"。
- 将快照字节做以下处理再 resume：截断（len-1、头长-1）、翻转 payload 一字节、改 magic、format/codec、total_len、content_hash 对应字节 → 必须 E_NOT_READY/NOT_READY/`revocation.recovery_missing`，记录数/阶段/回调计数不变（零变化）。
- 同 id 同内容重复 resume（服务仍保留记录且未推进）→ 幂等返回当前报告、不执行、resumes 增；若记录已推进而快照旧 → E_TYPE_MISMATCH 或 E_VERSION_MISMATCH / `revocation.recovery_conflict`，当前报告不变、不重做。
- 模拟重启：导出 PENDING/FAILED 或未完成记录后，使用新的 revocation 服务/重新 configure（探针无法 reset 同一库；可以用独立子进程或另行 create？若 ops 是进程单例则省略；oracle：若可行，在新服务 resume 快照：不调用任何钩子/不执行（resume 本身），随后 run 仅重评估 PENDING/NONE 项，不重执行已 UNDONE/SKIPPED/REFUSED/RESIDUAL；冻结集/摘要保持；若快照内曾 UNDONE 而 effect 替身现为 APPLIED → RESIDUAL/FAILED，绝不重做）。
- 损坏/冲突时 recovery_missing/recovery_conflict 统计增（若可观察）。

## 6 真实 deps 排空屏障（集成场景，若探针内可行）
- freeze 回调调 deps withdraw_provider + refresh（旧 committed 变 desired 待发布）；probe 回调调 deps actual_refs(旧 provider, 旧 gen) 并把返回总数映射为 in_flight：retiring 未释放前 >0 → FREEZING、不 collect/不撤销；执行 deps publish_view（旧代进 retiring）+ release_retiring(CLEANUP_VERIFIED+匹配 binding_gen) 后 probe=0 → 冻结并继续。若实现仅依赖注入计数，本条可仅在真实 deps 辅助断言 actual_refs 中覆盖。

## MPS 映射

- MPS-09（只撤销指定贡献：排序/暂停/跨域仅补偿/四栏报告/未知不完成）、MPS-10（真实 deps retiring 排空屏障）、MPS-36（deps desired/committed 冻结下的撤销屏障）、MPS-38（报告/恢复/独立性执行）。

## 验证后澄清（V-M5-01/02/03/07，见 report）

- **终态 run**：头 L277 规定对终态 phase 的 run 返回报告且不再执行；P05 因此断言终态后再次 run 返回原 COMPLETED 报告、dispose 不重跑，不改判 RESIDUAL。
- **重现 APPLIED**：头 L239–251 将“曾 UNDONE 却又 APPLIED”的冲突检查归于 `resume` 路径；普通 run 不对终态记录重分类。P05 未构造 resume 时重现场景（列入未覆盖）。
- **累计报告**：同一 revocation 内先前 run 已 UNDONE 的贡献在后续 run 保持 category=UNDONE（不重执行、不计 SKIPPED）；`already_settled` 适用于本请求开始时已 UNDONE/COMPENSATED/CANCELLED 的贡献（P05 的 {60,61,62} 合并场景验证 takeover/already_settled/unpublished 三 basis 与证据）。
- **重试预算**：PENDING adapter-route 项的 query/重试受有效 `retry_limit` 约束；默认 policy retry_limit=0 → 不查询不重试（实现裁定 5）。P05 对 pending→query 确认场景使用 retry_limit=2 的请求；对未知查询保持 pending 使用 retry_limit=1 的请求，验证无盲重试、comp 调用不增。
- **跨域补偿**：对外部/foreign 仅走 compensate 钩子；适配成功/无证据 pending/查询确认/REFUSED/FAILED/未知查询有界；同域 OOB 走 dispose 前向补偿、EXTERNAL_FORWARD 重路由适配器均通过；所有补偿项不计 undone。
- **缺失可选钩子（已由 P08/P09 覆盖）**：未配置 compensate 钩子 → foreign 项 REFUSED compensation_unavailable、FAILED、零 dispose（P08）；未配置 isolate 钩子 → ISOLATE/共享写隔离均 FAILED、basis isolate_unavailable、零 dispose，run 可传播 E_NOT_READY（P09）。仍**未覆盖**：同域 OOB ENTRY_UNAVAILABLE 无适配器分支；真正新服务实例/重启后的 resume（同服务内损坏/幂等/冲突已验证）；断电/跨进程崩溃（M6b）。
- **真实 deps 集成**：P05 §F 用真实 kplug_deps 发布→换代 publish→旧代 retiring→actual_refs 驱动 probe=1 阻塞 FREEZING→release_retiring(CLEANUP_VERIFIED+匹配 binding_gen)→probe=0→collect→UNDONE×2 通过。

# M5.B 选择性撤销/独立性/四栏报告/export+resume 实现报告（task-60）

| 项 | 内容 |
|---|---|
| 任务 | task-60（M5.B 选择性撤销编排实现与实现侧联调）；负责人 m5-revocation |
| 日期 | 2026-12-19 |
| 状态 | 实现与实现侧测试落盘；未提交，待 lead 复核/复跑与独立验证（M5.V）；不关闭任何 MPS/G 门 |
| 设计权威 | D13 v1.11 §8.4–8.6/§9.1–9.2/§10.3/§20.4–20.5；P-013；冻结公共头 kernel/revocation.h、kernel/effect.h、kernel/deps.h、kernel/views.h、plugin/dependencies.h；M5 契约冻结评审；m5-deps/m6a-effect/m6b-recovery 报告；T5 MPS-03/09/36/37/38 |
| 写区 | src/v111/kernel/revocation/**、src/v111/internal/revocation/**、tests/v111/{unit,negative,adversarial}/*m5_revocation*、本报告；未改公共头/Makefile/scripts/harness/旧树/external/D13；未提交 |
| 符号 | `lvmps_revocation_ops_v1` 直接由 src/v111/kernel/revocation/revocation_service.c 导出（与 lvmps_effect_ops_v1 由 effect_service.c 导出同型）；lead 已确认不要求单独 kplug.effects 包装，配置由调用方注入 effect service/host |

## 0. 结论摘要

1. **撤销编排服务已实现**：`lvmps_revocation_ops_v1` 实现冻结 revocation.h 的 9 个操作（configure/begin/run/get/list_report_items/list_compensations/export_state/resume/stats）。配置与状态由调用方经 lv_revocation_config 注入真实 M6a effect 服务及授权/冻结/探测/收集/独立性/隔离/补偿钩子；M6a effect.h 仍是贡献记录/模板/处置/独立性证据/逆与补偿执行的唯一权威，本模块不重定义这些类型、不写其记录。
2. **语义落地**：撤销单位（CONTRIBUTIONS/TASK/SUBDOMAIN/INSTANCE/INIT_CANCEL）；以受治理 op 为唯一执行权（同 op 同内容幂等返回既有记录，异内容 E_TYPE_MISMATCH/revocation.duplicate）；冻结-排空-收集屏障（全部 in-flight/delayed/background 为 0 才冻结，时间/静默从不作为排空证据）；完整性 collect 缺失/超容量/未知贡献即 REFUSED 且零执行；选择性撤销要求逐对 M6a 独立性证据（校验全部标志/显式字段/镜像一致性/tests_run 全部位/覆盖数/唯一性/别名/共享写排他），默认 DENY、可 ISOLATE；共享写/别名无排他恢复权默认 REFUSE，可选 ISOLATE/SEQUENTIAL_REBUILD；跨域/EXTERNAL 只走补偿适配器，同域 OUT_OF_BOUND 先走 effects->dispose 前向补偿；依赖逆序（依赖者先）与依赖暂停（依赖者 PENDING → 被依赖者 PENDING/dependency_pending，REFUSED/RESIDUAL → dependency_not_restored，环 → DENY 时 REFUSED + 具体环链、ISOLATE 时隔离）；四栏报告 undone/skipped/refused/residual，compensated/pending 另记；未知不完成；export/resume 规范快照。
3. **真实联调**：实现侧测试全过程使用真实库对象——真实 M6a effect 服务（open/register_template/create_domain/begin_operation/shadow_validate/apply_effect/dispose/resolve/transfer_responsibility/get_*）；真实 M5 deps 服务与视图（declare_edge/announce_provider/refresh/publish_view/actual_refs/withdraw_provider/release_retiring）；真实 plugin/dependencies.h 宿主（lvmps_deps_host_create/register/compensate/query_compensation）加载真实用户夹具 m5_deps_ext_comp.so（dlopen + 真实 init + 真实适配器回调）。未使用替身 effect/deps/补偿桩。
4. **测试（实现侧，WSL Ubuntu GCC 11.4）**：unit 2 个（43 + 79 checks，共 122）、negative 4 个（协议通过：exit=1 + 精确 reason + side_effect=0）、adversarial 1 个（12 checks）全部通过；负面/并发用例另外验证零执行/单次执行。**官方 v111-build 成功**（/var/tmp/lv-mps-m5rev-official，RC=0，归档含 revocation_service.o/revocation_codec.o），7 个测试二进制用同一官方归档重新链接后全部通过（见 §4）。未执行真实进程崩溃/断电、未做 TSan、未做真实 lifecycle/outbox 集成；独立验证未做。
5. **未提交/未宣称**：未 commit/push/reset/checkout；不关闭 MPS-09/38 整项或 G5，也不把实现侧测试当独立验收。

## 1. 交付物

| 路径 | 行数 | 作用 |
|---|---:|---|
| src/v111/internal/revocation/revocation_internal.h | 248 | 内部状态：rv_ev/rv_item/rv_record/rv_service、策略/阶段/路由常量、basis_id 枚举、helper 原型（非公共 ABI；测试可复算 digest 用 rv_compute_digest） |
| src/v111/kernel/revocation/revocation_service.c | 3213 | configure/begin/run/get/list/stats 与全部编排/分类/策略/排序/隔离/逆与补偿路由、报告、统计；库符号 lvmps_revocation_ops_v1；内部测试 reset（lvmps_revocation_internal_reset，非公共） |
| src/v111/kernel/revocation/revocation_codec.c | 941 | `LVMPS-RV` v1 规范快照编码/解码、FNV-1a64 内容哈希、export_state/resume 全部校验与幂等/冲突处理 |
| tests/v111/unit/m5_revocation_test_util.h | 1562 | 实现侧测试夹具：真实 fault/effect/deps 服务、模板/域/贡献构造（含 shadow+apply）、依赖补偿宿主+真实 m5_deps_ext_comp.so、deps 视图发布/排空/释放、可控钩子与独立性证据生成 |
| tests/v111/unit/m5_revocation_core_test.c | 515 | 43 checks：configure 契约；责任范围 + 真实 deps actual_refs 排空屏障；选择性独立性（证明/DENY/冲突/缺标志/ISOLATE/隔离失败）；共享写/别名（REFUSE/ISOLATE/SEQUENTIAL_REBUILD/排他恢复权允许） |
| tests/v111/unit/m5_revocation_flow_test.c | 981 | 79 checks：依赖排序/暂停/拒绝传递/环（REFUSED+环链、ISOLATE）；跨域仅补偿（真实宿主+夹具：COMPENSATED/PENDING→查询→COMPENSATED/REFUSED/FAILED）；同域 OOB effects->dispose 前向补偿；EXTERNAL；未发布/接管/已结清跳过；未知→证据→重试；残余/拒绝；范围不完整/不匹配/collect 失败/INIT_CANCEL 参数；export/resume（含损坏→recovery_missing、活动冲突→recovery_conflict、PENDING 恢复不盲重试） |
| tests/v111/negative/neg_m5_revocation_unauthorized.c | 55 | 负例：授权 PROBLEM → E_OUT_OF_SCOPE/OUT_OF_SCOPE/revocation.unauthorized，无记录零副作用 |
| tests/v111/negative/neg_m5_revocation_duplicate.c | 79 | 负例：同 op 异内容 → E_TYPE_MISMATCH/TYPE_MISMATCH/revocation.duplicate；同 op 同内容幂等返回同 id |
| tests/v111/negative/neg_m5_revocation_capacity.c | 65 | 负例：容量耗尽 → E_POOL_FULL/CAPACITY/revocation.capacity |
| tests/v111/negative/neg_m5_revocation_recovery.c | 77 | 负例：篡改快照 → E_NOT_READY/NOT_READY/revocation.recovery_missing，状态不变 |
| tests/v111/adversarial/adv_m5_revocation_concurrent.c | 141 | 12 checks：4 线程并发 begin 同 op/同内容 → 1 记录同 id；4 线程并发 run 同 id → 逆恰执行 1 次，最终 COMPLETED；完成后同 op 异内容仍 duplicate |
| audit/implementation/v111-m5-revocation-report.md | — | 本报告 |

## 2. 实现要点

### 2.1 configure / begin / 唯一执行权

- configure 一次：校验 struct_size/flags/reserved、effects 版本/必需操作与 handle、authorize/freeze/probe/collect/collect_independence 必需回调、容量上界（max_revocations<=32、max_items<=1024、max_independence_pairs<=256、max_retries<=8；0 取默认 16/256/256/0）、default_policy（0=内建 DENY+REFUSE+retry 0）；参数类错误 E_INTERNAL/INTERNAL/revocation.args，缺失 effect/回调或重复 configure E_NOT_READY/NOT_READY/revocation.config。
- begin 先完整校验参数（struct_size/flags/枚举/op 有效/auth_version/requester 非空≤256/requester_id_hash/now.boot_generation/deadline 同 boot/证据边界/scope 形状：CONTRIBUTIONS 需非空唯一贡献集且 subject 可零，其余 scope 需有效 subject、禁止 contributions、INIT_CANCEL 必填 execution_generation/策略模式），校验失败 args 且零副作用。
- 重复 op 查找在授权之前：同 op 同内容返回既有记录当前报告（不再调用 authorize/不新建）；同 op 异内容 E_TYPE_MISMATCH/TYPE_MISMATCH/revocation.duplicate。授权钩子在服务锁外调用：PROBLEM→E_OUT_OF_SCOPE/OUT_OF_SCOPE/revocation.unauthorized；UNDECIDABLE/非法→E_UNJUDGED/UNDECIDABLE/revocation.unauthorized；非 OK 状态/钩子错误→传播或 E_NOT_READY/revocation.authorize_unavailable；全部授权失败不创建记录。授权成功后复核重复/容量并建 REQUESTED 记录；容量满 E_POOL_FULL/CAPACITY/revocation.capacity。
- 唯一执行权：每记录 runner_busy 单飞（锁外调用钩子/effect 期间置位）；并发 run 只读当前报告，不重复执行；终态 run 直接返回报告。同一贡献的跨撤销竞争由 M6a dispose 的 DISPOSING/ALREADY_DONE/REFUSED 串行化，M5 在每次处理前重读 effect 记录并在成功后校验状态与证据。

### 2.2 阶段、屏障、分类与报告

- 阶段：REQUESTED→FREEZING→FROZEN→DISPOSING→{COMPLETED|PENDING|FAILED}，前置拒绝 REFUSED、隔离 ISOLATED。终态集合 COMPLETED/FAILED/REFUSED/ISOLATED；PENDING 可重入。
- 责任范围（TASK/SUBDOMAIN/INSTANCE/INIT_CANCEL）：run 先（未 ALREADY_FROZEN 时）调 freeze（幂等；冻结证据写入报告），再 probe；任一 in_flight/delayed_writes/background 非零即返回 LV_OK+FREEZING+drain_counts，**不**依据时间推断排空；全零才 collect（cap=max_items）：complete!=1、out_count>cap、E_ARENA_FULL、重复/零 id 均 REFUSED+scope_incomplete=1+零执行；collect 钩子非 OK 则传播错误（detail revocation.scope）且不执行。成功后抓取每条贡献记录、分类、计算 frozen_digest，进入 FROZEN。
- CONTRIBUTIONS：无 freeze/probe/collect；按显式集合抓取记录（缺失/执行代不匹配→REFUSED、scope_incomplete/scope_complete=0，已抓取/缺失贡献以 REFUSED/scope_incomplete|scope_mismatch 列出，无执行）。
- 分类（从 effect 记录实时读取并在处理前重读）：边界 IN/OUT_OF_BOUND、effect_kind、disposal_kind；foreign = resource_owner 或模板 target_domain（经 effects->get_template）异于记录 domain/task/instance；external 仅 effect_kind==EXTERNAL（**注意**：M6a 对全部 OUT_OF_BOUND 贡献置 EXTERNAL_EFFECT 标志，本实现不把该标志当作 EXTERNAL 路由依据，否则同域 OUT_OF_BOUND 会被误送往适配器；同域 OUT_OF_BOUND 仍走 effects->dispose 前向补偿）；共享写/别名（记录 flags 或依赖 SHARED_WRITE/ALIAS）与排他恢复权；handover_ref/TRANSFERRED；REGISTERED。item flags 按头文件 ITEM_FLAG_* 写全。
- 报告：rv_fill_report_locked 自 item 类别计算四栏 + compensated/pending 另计 + unverified_skipped（REFUSED 且 basis skip_unverified）+ items_total+cycle+frozen_digest+drain+evidence；COMPLETE 仅当 scope_complete 且无 refused/residual/pending/unverified 且所有项为 UNDONE/SKIPPED(有据)/COMPENSATED(验证)，complete=1 仅此时；存在 residual/refused/unverified → FAILED；仅 pending/none → PENDING；ISOLATED 保持。report.diag 在 LV_OK 的正常报告里清零；错误 detail 只在操作返回非 OK 的 diag 中给出（见 §3 表）。
- 映射：UNDONE 需 out.flags VERIFIED + 非空 out.evidence + 重读 state==UNDONE，否则 RESIDUAL/PENDING；COMPENSATED 同（重读 state==COMPENSATED）；ALREADY_DONE/SKIPPED 需证据，否则 REFUSED/skip_unverified；REFUSED→REFUSED（SHARED_WRITE_BLOCKED 取 basis shared_write，否则 refused_effect）；PARTIAL→RESIDUAL；FAILED 有 residual→RESIDUAL，否则已知无变化→REFUSED/refused_effect，否则 PENDING；UNKNOWN/DEFERRED→PENDING，但若 M6a 置 RESIDUAL（回调 FAILED 被 M6a 归一为 UNKNOWN+RESIDUAL）→RESIDUAL；EXTERNAL_FORWARD/ENTRY_UNAVAILABLE 且非已验证成功：有 compensate 钩子→改走补偿适配器，否则 ENTRY_UNAVAILABLE→REFUSED/compensation_unavailable、EXTERNAL_FORWARD→PENDING/compensation_pending。dispose 非 OK 且结果结构无效→PENDING（保留责任）。
- 处理前：handover_ref!=0 → SKIPPED/takeover（且后续 run 不再以状态 APPLIED 判冲突，接管责任归新责任人）；UNDONE/COMPENSATED/CANCELLED→SKIPPED/already_settled；REGISTERED→SKIPPED/unpublished（合成记录状态证据，非空）；ISOLATED→REFUSED/refused_effect；UNKNOWN/PENDING→PENDING/pending（不调 dispose、不重放）；重读失败→PENDING/pending。
- 已终态项在后续 run 重读：曾 UNDONE/COMPENSATED/SKIPPED 的贡献若重新变为 APPLIED/UNKNOWN/PENDING/ISOLATED → RESIDUAL/residual（FAILED），绝不静默重做；REFUSED/RESIDUAL 项不再重执行；TAKEOVER 不做该检查。

### 2.3 独立性判定（仅 CONTRIBUTIONS）

- 调 collect_independence（锁外，输出 cap=max_independence_pairs）；钩子错误/E_ARENA_FULL/out_count>cap/required != selected*remaining/covered != required/count != covered 均按未证明。
- 每条 lv_independence_evidence 校验：struct_size/reserved/flags 保留位；status==PROVEN（CONFLICT→冲突）；scale 1..4；evidence 非空且 kind/len 合法、digest 为 0 或匹配 FNV；observer 非空≤256、observer_hash 为 0 或匹配 FNV；alias_detected==0 且无 ALIAS 标志；9 个显式布尔字段与镜像 flags 逐位一致；mandatory flags（FORWARD_COMMUTATIVE|INVERSE_A_VALID_AFTER_B|INVERSE_B_VALID_AFTER_A|UNDO_A_AFTER_B_EQUALS_B|UNDO_B_AFTER_A_EQUALS_A|LOCAL_RESULTS_UNCHANGED）全置且对应字段为 1；shared_write 时须 exclusive_recovery_right；tests_run 无未知位且覆盖 TEST_REQUIRED|OBSERVABLE_EQUIV|LOCAL_RESULTS（即全部 0x1FF）；a/b 贡献非零且互异；a/b 的 effect_domain_id/execution_generation 非零；被选中一侧的 domain/execgen 必须等于冻结项；a/b 恰有一侧属于选中集；证据对必须（按 selected, other, other_domain, other_gen）互不重复；不同 other 数必须等于 remaining；配对数等于 selected*remaining。remaining==0 时视为自然证明（无未选中未结清项可干扰）。
- 未证明：independence_status=CONFLICT（有冲突/自相矛盾证据）或 NOT_PROVEN；DENY（默认）→ 整请求 REFUSED、全部选中项 REFUSED（basis independence_conflict / independence_unproven）、complete=0、零执行；ISOLATE→isolate(COMBINATION, 全部选中项)；成功 ISOLATED/isolation_mode=COMBINATION、各项 REFUSED/basis isolated、complete=0；隔离不可用/失败/空证据→FAILED/ REFUSED/isolate_unavailable（钩子非 OK 时 run 返回传播错误或 E_NOT_READY，detail revocation.isolate）。

### 2.4 共享写、依赖与跨域补偿

- 共享写/别名无排他恢复权（state==APPLIED）：shared_write_mode REFUSE（默认）→该项 REFUSED/shared_write、零 dispose、attempts=0、统计 shared_write_refusals；其余不依赖它的独立项继续，最终 FAILED。ISOLATE/SEQUENTIAL_REBUILD→在 gates 阶段对全部此类项一次 isolate(mode=COMBINATION|SEQUENTIAL_REBUILD)，成功 ISOLATED+isolation_mode=mode，失败 FAILED（basis isolate_unavailable）；处理中途才变为 APPLIED 的共享写项也按当前模式隔离整请求。带 EXCLUSIVE_RECOVERY_RIGHT 的共享写/别名项交给 M6a dispose（M6a 仍可拒绝并按失败报告）。
- 依赖：记录 deps 中 PREDECESSOR/DEPENDS_ON 且目标在冻结集合内 ⇒ 边 X→Y；集合外依赖忽略（selective 允许保留外部依赖；未选中项依赖选中项由独立性要求兜住）。拓扑序“依赖者先”（Kahn 按 contribution_id 确定性取小）；有环时 DFS 提取具体环链（最多 16 个 id，超长截为 16），按 independence_mode：DENY→REFUSED+全部项 basis dependency_cycle+cycle_len/cycle_ids；ISOLATE→对全部项 isolate，成功 ISOLATED、失败 FAILED。
- 处理 Y 前检查依赖 Y 的已选 X：X 为 PENDING/NONE→Y PENDING/dependency_pending；X 为 RESIDUAL/REFUSED→Y REFUSED/dependency_not_restored；X 为 UNDONE/SKIPPED/COMPENSATED→继续。
- 跨域/外部（foreign 或 effect_kind EXTERNAL）：绝不调用 effects->dispose 的界内逆，只走 cfg.compensate/query_compensation（由宿主路由到 plugin/dependencies.h 适配器）。构建 lv_compensation_request：contribution_ref=contribution_id、effect_domain_ref=effect_domain_id、owner=record.domain、op=record.op、actor/owner 关联、auth_version、domain_owner=resource_owner、target=target_ref（codec 1）、idempotency_key=dedup_key（codec 1，存在时）、expected_version、evidence=记录 evidence（保存的副本）、budget_steps=256、now、deadline。未配置 compensate：项 REFUSED/compensation_unavailable → FAILED。
- 适配器结果：仅 COMPENSATED/ALREADY_COMPENSATED 且 status OK 且 evidence 非空 → COMPENSATED（basis compensated，state=COMPENSATED 仅用于报告；**不**改 effect 贡献记录）；PENDING/UNKNOWN/NONE/非 OK 状态 → PENDING/compensation_pending；REFUSED→REFUSED/compensation_refused；FAILED→RESIDUAL/residual。hook 返回非 OK 且带有效 PENDING/UNKNOWN 结果（真实 deps host 在适配器耗尽后正是如此）→按 PENDING 保留责任、run 返回 LV_OK；hook 非 OK 且无可解释结果 → RESIDUAL/compensation_refused 且 run 传播错误（detail revocation.compensation）。**注意**：谓词“非 OK 状态绝不意味着完成”仍成立（即使结果字段声称 COMPENSATED，只映射 PENDING）。
- 补偿重试：仅 adapter 路由且已有尝试的 PENDING 项在后续 run 进入 query_compensation（先查询）；有效重试上限 min(policy.retry_limit, cfg.max_retries)，每次 run 对一项最多一次“查询→必要时一次 compensate”，r->retry_attempts 与 stats.retries 递增；查询结果 COMPENSATED 且 evidence 非空 → COMPENSATED（outcome=ALREADY_COMPENSATED）；NOT_APPLIED/APPLIED（确认未补偿）→再调 compensate 一次；UNKNOWN/PENDING/PARTIAL/非 OK/无证据→保持 PENDING；无 query 钩子、重试预算耗尽→保持 PENDING、不再调用。不存在无查询/无幂等证据的盲目重复 compensate（M5 层每次 run 只在查询确认后重试；适配器自身的幂等重试由真实 deps host 按 caps/max_retries 执行）。
- 同域 OUT_OF_BOUND：走 effects->dispose（前向补偿）；结果 COMPENSATED(已验证+证据+重读状态)→COMPENSATED 另记，且 list_compensations 有行；M5 从不把它记 UNDONE。EXTERNAL_FORWARD/ENTRY_UNAVAILABLE 且未验证成功时按 §2.2 改走适配器或 PENDING/REFUSED。

### 2.5 统计（lv_revocation_stats）

- revocations=已用记录数；completed/failed/refused/isolated/pending 按当前 phase 计；active=其余非终态（REQUESTED/FREEZING/FROZEN/DISPOSING）；items/undone/skipped/refused_items/residual/compensated/pending_items 按当前全部记录 item 类别汇总（重跑不重复计数）。
- 增量计数：dispose_calls（每调用 effects->dispose 一次）、compensation_calls（每次调 compensate 钩子）、query_calls（M5 调 query 钩子次数；host 内部适配器查询不计）、retries、isolates、independence_checks（每次 CONTRIBUTIONS 独立性评估）、independence_unproven、shared_write_refusals、cycle_refusals、scope_refusals、resumes、recovery_missing、recovery_conflict、capacity_rejects、args_rejects。

### 2.6 export_state / resume（LVMPS-RV v1）

- 48 字节头：`"LVMPS-RV"`(8) | u32 format=1 | u32 codec=1 | u32 header_size=48 | u32 reserved=0 | u64 total_len | u64 payload_len | u64 content_hash=FNV-1a64(payload)。小端、无填充/指针；payload 布局逐字段记录在 revocation_codec.c 文件头（身份与策略、请求证据、阶段/判定/作用域/独立性/隔离/环/冻结算子、drain 计数/证据、freeze/collect/report/时间、冻结项数组按 contribution_id 升序（含状态/类别/basis_id/状态码/证据/记录证据/分类位/补偿状态/证据/路由/deps/字符串/序号）、显式选择集）。
- frozen_digest= FNV-1a64( u64 count || 每项(按 id 升序) [u64 contribution_id, effect_domain_id, execution_generation, op.issuance_domain, op.boot_generation, op.sequence] )；resume 时对冻结集合重算比对；这是报告/快照与同一冻结单元绑定的锚。
- export_state：任意阶段可导出；缓冲不足（buf NULL 或 cap<len）返回 E_ARENA_FULL/CAPACITY/revocation.list 并置 out->len=所需字节数（无部分成功）。
- resume：先验头/格式/codec/长度/哈希，再严格解析并校验枚举/上界/排序唯一/证据长度/依赖种类/basis_id/phase-verdict-complete 一致性/frozen 与 phase 关系/frozen_digest；任一不符或截断→E_NOT_READY/NOT_READY/revocation.recovery_missing 且零变化（recovery_missing 计数）。同 revocation_id 已存在：将现存记录按同一编码器重编码并逐字节比较——相同返回当前报告（幂等、不再执行、resumes++），不同→E_TYPE_MISMATCH/VERSION_MISMATCH/revocation.recovery_conflict（recovery_conflict++）。新 id：同 op 已被其它 revocation 占用→recovery_conflict；容量满→E_POOL_FULL/CAPACITY/revocation.capacity；否则安装记录（frozen/gates/已终态项/待定项原样恢复，runner_busy=0），返回报告；resume 本身不执行、不调钩子；随后 run 重建拓扑序并按 §2.2/2.4 只重评估 PENDING/NONE 项（已终态项不重执行，仍按 §2.2 做“重现 APPLIED→RESIDUAL”检查）。冻结/唯一执行权跨 resume 保持；PENDING 的 in-bound 项只能经 effect 服务 resolve/回填改变状态；adapter 路由 PENDING 经 M5 query→补偿有界重试。

## 3. 错误/细节边界（供独立验证对照）

| 场景 | 返回 / detail | 备注 |
|---|---|---|
| 参数/结构/枚举/零 id/空字符串/非法 policy/上界越界 | LV_E_INTERNAL / INTERNAL / `revocation.args` | begin/configure（configure 容量上界同此）；无记录、零执行 |
| 未 configure / configure 两次 / 缺 effects 或必需回调 | LV_E_NOT_READY / NOT_READY / `revocation.config` | begin/run/get/list/export/resume/stats |
| 未知 revocation id | LV_E_STALE_HANDLE / HANDLE_STALE / `revocation.unknown` | run/get/list/export |
| 同 op 异内容 | LV_E_TYPE_MISMATCH / TYPE_MISMATCH / `revocation.duplicate` | begin；同 op 同内容先返回既有报告 |
| authorize PROBLEM / UNDECIDABLE | E_OUT_OF_SCOPE/OUT_OF_SCOPE 或 E_UNJUDGED/UNDECIDABLE，detail `revocation.unauthorized` | 均无记录 |
| authorize 非 OK 状态或钩子错误 | 传播状态（或 E_NOT_READY），detail `revocation.authorize_unavailable` | 无记录 |
| freeze/probe/collect/isolate 钩子错误 | 传播（非法→E_NOT_READY），detail `revocation.freeze/probe/scope/isolate` | 不执行逆 |
| run 到达 FREEZING/PENDING/FAILED/REFUSED/ISOLATED/COMPLETED | LV_OK + 报告 phase/verdict/各栏/drain_counts | 仅参数/配置/钩子/分配类返回非 OK |
| collect 不完整/超容量/重复/未知贡献 | LV_OK + phase=REFUSED/verdict=REFUSED/scope_incomplete=1，零执行 | 未知贡献为占位 REFUSED/scope_mismatch（scope_incomplete=1）；范围不完整无 frozen 项 |
| 独立性未证明 | DENY：LV_OK + REFUSED（各项 REFUSED/independence_unproven|conflict）；ISOLATE：ISOLATED（或 FAILED/isolate_unavailable，钩子错误时传播） | 不存在部分子集撤销 |
| 共享写/别名无排他 | REFUSE：项 REFUSED/shared_write、attempts=0、整体 FAILED；ISOLATE/SEQUENTIAL_REBUILD：整请求 ISOLATED 或 FAILED；排他时交 M6a | 中途变 APPLIED 的共享写项同样处理 |
| 依赖环 | DENY：REFUSED/各项 dependency_cycle+cycle_len/ids；ISOLATE：ISOLATED；失败→FAILED | cycle_ids 为依赖者→被依赖者方向的具体链（≤16） |
| 跨域/EXTERNAL 无 compensate 钩子 | 项 REFUSED/compensation_unavailable → FAILED | 不调用 dispose 界内逆 |
| 适配器 COMPENSATED/ALREADY_COMPENSATED 无证据/非 OK | PENDING/compensation_pending（不报完成） | 有证据且 OK → COMPENSATED（另记） |
| dispose 声称 UNDONE/COMPENSATED 无 VERIFIED/无证据/重读状态不符 | RESIDUAL/PENDING（不报 UNDONE） | evidence 必须非空 |
| 未知 in-bound | PENDING/pending，run 重读不改状态、不重试（除非 M6a resolve/回填变 APPLIED/已结清） | 永不把 UNKNOWN 报完成 |
| export 缓冲不足 | E_ARENA_FULL / CAPACITY / `revocation.list`，out->len=所需 | 无部分写 |
| resume 损坏/截断/身份非法/哈希不符/冻结摘要不符 | E_NOT_READY / NOT_READY / `revocation.recovery_missing`，零变化 | recovery_missing++ |
| resume 与活跃记录冲突/同 op 被其它 id 占用 | E_TYPE_MISMATCH / VERSION_MISMATCH / `revocation.recovery_conflict` | recovery_conflict++ |
| 容量耗尽 | E_POOL_FULL / CAPACITY / `revocation.capacity` | begin（授权前后均查）/resume |

**实现裁定（记录供 lead/verifier 审核）**：
1. 隔离结果的 item 类别统一为 REFUSED + basis `revocation.basis_isolated`（report 无 ISOLATED 类别）；isolation_mode 取传 isolate 的 LV_REVOCATION_ISOLATE_COMBINATION=1 / LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD=2（按头文件 report 注释的 LV_REVOCATION_ISOLATE_* 域，而不是 shared_write_mode 枚举值）。
2. 同域 OUT_OF_BOUND 的判定用 effect_kind 而非 M6a 的 EXTERNAL_EFFECT 标志；否则同域 OOB 会被错误送适配器（已由真实 effect 服务验证并修正）。
3. 适配器 hook 返回非 OK 但同时给出有效 PENDING/UNKNOWN/PARTIAL 结果（真实 deps host 的耗尽行为）按 PENDING 保留，而不是判 hook 失败；仅无有效结果才 RESIDUAL + 传播错误。
4. 未知 in-bound 不做 M5 层重试（没有外部查询证据就不调用 dispose）；只有 M6a resolve(COMMITTED) 后状态变 APPLIED 才再 dispose；resume 同样先重读。
5. 重试预算只约束 PENDING 的查询/重复补偿；首次 compensate 不受 retry_limit 限制；retry_limit=0 时 PENDING 不再查询/重试。
6. resume 对同 id 的“冲突”采用规范编码逐字节比较；任何进度差异（旧快照 vs 已推进的记录）均视为 recovery_conflict，不静默用旧快照回滚。
7. freeze 钩子被期望幂等（测试中真实 deps 的 withdraw_provider 重复调用被忽略/容忍）。
8. configure 的 arena 字段不强制（仅保存配置，不要求非空）；effects 版本要求 api_version==1 且 struct_size 至少覆盖到 export_pending 前的函数指针；必需操作 get_contribution/get_template/dispose/resolve 非空。
9. 非 UNDONE 的 SKIPPED 项均写非空合成证据（记录 state/record_generation/handover_ref 文本，kind=LV_EVIDENCE_DISPOSAL version=1）；TAKEOVER 项不做“重现 APPLIED→RESIDUAL”的复查（新责任人可能仍处于 APPLIED）。
10. 内部测试 reset（lvmps_revocation_internal_reset）仅实现侧测试用，不属公共 ABI；独立验证按一贯口径一进程一次 configure。

## 4. 验证与证据（实现侧，非独立验收）

环境：WSL2 Ubuntu 22.04，`gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`，C17，Makefile v111 严格告警（-Werror -Wswitch-enum -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wformat=2 ...）。所有测试文件 ASCII-only（LC_ALL=C grep 无命中）。

### 4.1 官方构建

- `make BUILD=/var/tmp/lv-mps-m5rev-official -j8 v111-build` → **RC=0**（日志 `/var/tmp/m5rev-official-build.log`，归档 `/var/tmp/lv-mps-m5rev-official/v111/liblvmps_v111.a`，生成时间 2026-12-19 11:09，ar 列表含 `kernel/revocation/revocation_service.o`、`kernel/revocation/revocation_codec.o`）。构建期间其它 lane 的 `src/v111/kernel/process/xproc.c` 曾在编辑中被观察到编译失败；稍后官方 v111-build 整体成功，说明失败非本 lane 引入。
- 官方 `v111-test` 未完成：随后尝试用官方 make 构建本 lane 测试二进制时，`xproc.c` 再次处于其它 lane 的未完成编辑状态（`expected declaration specifiers ... at end of input`，行 1023），make 在编译该文件处退出（make 日志 `/var/tmp/m5rev-official-tests.log`）。本 lane 未改该文件；全量 v111-test 仍待 lead/集成窗口复跑。
- 替代官方归档验证（同一 `v111-build` 产物）：用 Makefile 同等 CFLAGS/链接口径，将 7 个本 lane 测试二进制链接到 `/var/tmp/lv-mps-m5rev-official/v111/liblvmps_v111.a`（+ 既有 `libcic.a` 与 CPython embed 链接口径）后逐个运行；fixtures 来自 m5-deps 构建目录的 `m5_deps_ext_comp.so`（由仓库 `tests/v111/fixtures/m5_deps_ext_comp.c` 构建的真实 .so）。

### 4.2 测试结果

| 测试 | 结果 |
|---|---|
| unit/m5_revocation_core_test | **passed=43 failed=0** |
| unit/m5_revocation_flow_test | **passed=79 failed=0** |
| adversarial/adv_m5_revocation_concurrent | **passed=12 failed=0**（4 线程 begin 同 op/同内容：1 记录同 id；4 线程 run 同 id：逆恰 1 次，最终 COMPLETED；完成后 duplicate 仍拒绝） |
| negative/neg_m5_revocation_unauthorized | exit=1，`LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0`；断言 E_OUT_OF_SCOPE/OUT_OF_SCOPE/revocation.unauthorized、revocations=0、无 freeze/probe/collect/逆 |
| negative/neg_m5_revocation_duplicate | exit=1，reason=E_TYPE_MISMATCH；断言同 op 幂等返回同 id、异内容 E_TYPE_MISMATCH/TYPE_MISMATCH/revocation.duplicate、仅 1 记录、零执行 |
| negative/neg_m5_revocation_capacity | exit=1，reason=E_POOL_FULL；断言 E_POOL_FULL/CAPACITY/revocation.capacity、revocations=1、capacity_rejects≥1 |
| negative/neg_m5_revocation_recovery | exit=1，reason=E_NOT_READY；断言篡改快照 resume→E_NOT_READY/NOT_READY/revocation.recovery_missing、recovery_missing=1、记录数不变、零执行 |
| 官方 runner 协议（`python3 scripts/run-v111-tests.py --suite all --build ...`） | 本 lane 6 个已构建二进制全部判 PASS（unit core、4 negative、adversarial）；flow 在 runner 默认 fixture 环境变量未复制 fixture 的第一次试验中因夹具缺失失败，复制 fixtures 后直接运行 flow RC=0（非 runner 协议问题）。runner 输出中大量 “binary missing” 是未构建的其它 lane 测试，不是本 lane 失败 |

复跑命令（示例）：
~~~sh
# 1) 官方库
make BUILD=/var/tmp/lv-mps-m5rev-official -j8 v111-build
# 2) 在 xproc.c 恢复可编译后，官方目标（应自动发现本 lane 的 7 个测试与 fixture）
make BUILD=/var/tmp/lv-mps-m5rev-official -j8 v111-test
# 或仅本 lane 测试（make 规则一致；fixtures 需已构建或复制 .so）
LVMPS_V111_FIXTURE_DIR=<build>/v111/tests/fixtures <build>/v111/tests/unit/m5_revocation_core_test
LVMPS_V111_FIXTURE_DIR=<build>/v111/tests/fixtures <build>/v111/tests/unit/m5_revocation_flow_test
<build>/v111/tests/adversarial/adv_m5_revocation_concurrent
~~~ 

### 4.3 联调覆盖（实现侧测试真实调用）

- effect：templates 100/200/300/400（IN_BOUND shadow、同域 OOB、foreign target、EXTERNAL）；domain；begin_operation；shadow_validate 9 步探针（真实 effect 校验）；apply_effect（PERFORMED/VERIFIED）；dispose（逆/前向补偿/拒绝/未知/部分/失败）；resolve(COMMITTED)；transfer_responsibility；get_contribution/get_disposal_record/get_template。effect 记录状态与结果均由真实服务产生，非测试替身。
- deps：真实 `lvmps_deps_service_create/configure`；declare_edge/announce_provider/refresh/publish_view 生成 committed 旧代；freeze 回调执行 withdraw_provider+refresh；probe 回调调用 actual_refs(c_prov,gen=1) 得 in_flight=1（阻塞 FREEZING）；测试执行 publish_view（old committed→retiring）+ release_retiring(CLEANUP_VERIFIED+匹配 binding_gen) 后 probe 得 0；随后撤销完成该任务全部贡献。证明屏障由真实 deps 视图/引用驱动，且撤销前不执行任何逆。
- 补偿：真实 `lvmps_deps_host_create`+`register` 解析/注册 `m5_deps_ext_comp.so`（真实 dlopen + base.init）；M5 compensate/query 钩子直接调用 `lvmps_deps_host_compensate/query_compensation`；夹具通过 `m5_ext_set_mode` 切换 OK/ALREADY/PENDING/REFUSED/FAILED；断言 COMPENSATED、PENDING→查询→COMPENSATED、REFUSED→FAILED、FAILED→RESIDUAL、跨域项不调用 effect dispose 逆、同域 OOB 走 effect 前向补偿（pctx.forward_calls +1、状态 COMPENSATED、compensated=1、undone=0）。
- 依赖排序/暂停/环/m6a resolve/transfer/takeover：见 flow test 各节。

## 5. 未覆盖/风险/后续

1. **独立验证（M5.V）未做**：以上全为实现侧断言与预期表；不关闭 MPS-09/38/G5，不宣称生产可用。建议独立验证覆盖：随机/对抗独立性证据（缺字段、镜像矛盾、重复对、other 数不符、超 cap、alias/shared 组合）、混合 shared-write 与依赖的隔离组合、真实 deps 多消费者/多代 retiring、自由文本 hook 错误传播、resume 的所有截断/字节翻转/跨 id/同 op 冲突、PENDING 多次 run 重试预算边界、四栏“和为 total≠成功”的对照。
2. **真实 lifecycle/outbox 集成未做**：freeze/probe/collect/isolate/authorize 由调用方注入；生产接线需由 lifecycle/effects/slots 集成层提供（如 CellCore DRAINING、任务 END 后枚举完整责任域与子域、隔离/重建 hook）。本 lane 的测试用 synthetic freeze/collect 或真实 deps 演示接口闭合，不代表完整生命周期集成已完成。
3. **真实崩溃/断电/跨进程恢复未做**：export/resume 用内存快照 + 重置服务模拟重启（同一进程）；未做进程终止/持久写入恢复（M6b 持久化由宿主负责；本服务不声称耐久，export 的字节由宿主经 store 持久化）。未验证冻结期间钩子/effect 服务重启后的行为。
4. **未做 TSan/压力测试**：并发只覆盖 4 线程 begin/run 同类操作；未测 get/list/export 与 run 的高频并发、并发 begin 同 op 异内容、跨 revocation 同贡献并发（由 M6a dispose 串行化，未端到端压测）。
5. **未覆盖的真实错误注入**：effect dispose 返回非 OK 且部分结果、storage 持久失败导致的 UNKNOWN/PENDING 路径已按代码映射，但未逐项构造（部分由 m6a 测试覆盖）；isolate 空证据→FAILED 的用例未在 flow 显式断言（代码路径存在）；compensate 钩子无有效结果时返回错误（RESIDUAL+传播）未单独用例。
6. **契约文字歧义/实现裁定**：见 §3 实现裁定 1–10。若 lead/verifier 对“隔离项的类别”“resume 活跃 id 的冲突判定”“same-domain OOB 的 EXTERNAL 标志处理”“compensate 钩子非 OK 但带 PENDING 结果”有不同裁定，改动局限在 rv_do_isolate/rv_op_resume/rv_apply_record_meta/rv_comp_attempt，需同步更新本报告与测试。
7. **未改公共头/Makefile/scripts/harness/旧树/external/D13**；未新增/修改 kplug 初材包装（lead 已确认直接库符号即可，集成 lane 若统一加 kplug.effects 包装再接线）；未提交/推送；未做 git commit。

## 6. 文件清单与状态

- 新增（未跟踪）：src/v111/internal/revocation/revocation_internal.h、src/v111/kernel/revocation/revocation_service.c、src/v111/kernel/revocation/revocation_codec.c、tests/v111/unit/m5_revocation_test_util.h、tests/v111/unit/m5_revocation_core_test.c、tests/v111/unit/m5_revocation_flow_test.c、tests/v111/negative/neg_m5_revocation_{unauthorized,duplicate,capacity,recovery}.c、tests/v111/adversarial/adv_m5_revocation_concurrent.c、audit/implementation/v111-m5-revocation-report.md。
- 未修改任何他人写区文件；未清理/重置工作区；未提交。
- 下一步：lead 复核本报告 + 在 xproc.c 可编译窗口复跑官方 `v111-test`/定向测试；m5-revocation 通知 lead 与 m6a-verifier（独立验证可按 §3 表与 §5 建议设计黑盒反例）。

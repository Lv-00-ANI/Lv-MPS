# report-B7b · 日志 + 恢复编排 + 待定清单

> 本版为**裁定后最终版**：已落地 D-018（HALF 记 failures）、D-019（错误返回不得留 LEGAL 报告）、D-020（恢复结束校验日志未被改）、D-022（seed 对 END 日志短路）；并按协调者授权同步了 4 个证伪用例的**期望值**（不动攻击构造）。最终全量：**FINAL_EXIT=0**（2026-12-09 06:54:16~06:56:25），16 unit / 144 negative / 30 adversarial 全绿。变更与裁定记录见文末。

| 字段 | 值 |
|---|---|
| package | B7-b 日志与恢复编排：实现 src/kernel/recovery.h 中「日志 + 恢复 + 待定清单」部分（规格 §9.1 / §9.2 / §9.5 / §9.6 / §9.7 / §10.4 / §13.0 / §13.1 / §13.10 / §14.6）。效果声明六元组 / 2x2 决策表 / 四栏撤销报告属 B7-a（src/kernel/effect.c），本包未实现其实现部分；D-021（四栏饱和）属 B7-a。 |
| 论域版本 | DOMAIN-1（audit/domain-registry.md；规格 LV-MPS-ENG-SPEC-001@v1.2） |
| 可写文件 | 实际改动 20 个文件，逐个列出。其中 tests/adversarial/ 的 4 个文件为**协调者授权**的「只改期望值/注释、不动攻击构造」同步（3 个为 D-019/D-020 授权，adv_journal_unresolved_source.c 为 D-022 时间差后经裁定 (a) 保留本包版本）：<br>src/kernel/journal.c<br>tests/unit/test_journal.c<br>tests/negative/neg_journal_no_probe.c<br>tests/negative/neg_journal_unknown_downgrade.c<br>tests/negative/neg_journal_pending_no_impact.c<br>tests/negative/neg_journal_readonly.c<br>tests/negative/neg_journal_checked_mismatch.c<br>tests/negative/neg_journal_log_as_fact.c<br>tests/negative/neg_journal_end_ignored.c<br>tests/negative/neg_journal_append_after_end.c<br>tests/negative/neg_journal_seed_source.c<br>tests/negative/neg_journal_half_false_green.c<br>tests/negative/neg_journal_error_legal.c<br>tests/negative/neg_journal_probe_mutation.c<br>tests/negative/neg_journal_seed_end.c<br>tests/adversarial/adv_journal_fuzz.c（仅 model_recover 的 probe_null 期望）<br>tests/adversarial/adv_journal_probe_mandatory.c（仅 L149 期望）<br>tests/adversarial/adv_journal_checked_expected.c（仅损坏 A/B/C 的 expected/checked 数字）<br>tests/adversarial/adv_journal_unresolved_source.c（仅第 6 节期望/NOTE/小节注释）<br>audit/report-B7b.md<br>（src/kernel/recovery.h 为协调者改动，本包未改；B7-a 的 effect.c / test_effect.c / neg_effect_* / adv_effect_counter_wrap.c 未改） |
| 命令 | 1) 全量验收：mingw32-make clean test（工作目录 C:/Users/xingg/Desktop/lv-MPS；窗口 2026-12-09 06:54:16~06:56:25，FINAL_EXIT=0；构建锁已修（Makefile $$$$ + 空/非数字 owner 判陈旧），日志中 [lock] 等待行 = 0）。<br>2) 变异测试（临时目录 build/b7b-mut 与 %TEMP%/b7b-mut，不入仓）：对 src/kernel/journal.c 副本施加单点变异 -> cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc -c mutN_journal.c -o mutN.o -> cc 同 flags tests/unit/test_journal.c mutN.o build/liblvmps.a -o mutN_test_journal.exe（配对负例/对照负例同法链接）-> 运行取 exit 与 FAIL 数。共 13 组。<br>3) 隔离开发期编译：cc 同 flags 逐个编译 test_journal.c / 13 个 neg_journal_*.c / 4 个同步后的证伪用例并运行取 exit。 |
| 退出码 | 0（最后一条命令 mingw32-make clean test；证据 FINAL_EXIT=0 与日志末行 [all tests passed]） |
| 产物证据 | 日志：%TEMP%/b7b-final-6.log（最后写入 2026-12-09 06:56:25）。关键尾行（<=10 行）：<br>[unit] tests/unit/test_journal.c<br>test_journal: 848 checks, 0 failed<br>unit test_effect: 967 checks, 0 failed<br>[all tests passed]<br>FINAL_EXIT=0<br>RUN_START=2026-12-09 06:54:16<br>RUN_END=2026-12-09 06:56:25<br>全量计数：unit 16 个全绿（test_journal 848 checks / 0 failed；test_effect 967 checks / 0 failed；test_headers 0 failures；其余 13 个均 0 failed）；negative **144 个全部 OK: failed as expected**（其中 13 个是 neg_journal_*）；adversarial **30 个全部 ADV PASS**（ADV FAIL = 0，BUG FOUND = 0）；非零 failed 摘要行 = 0。<br>文件时间戳与 sha256（2026-12-09 06:56 采集）：<br>src/kernel/journal.c | 26631 B | 06:46:25 | 3D6DCEE3A68449499DCD09DDFB153103A24B75EE543E4E11B9B7A5B0D7F6D484<br>tests/unit/test_journal.c | 43137 B | 06:46:43 | 8CDCA493C2357BA769B2241BB2CF68C43157887BA8FCCA0B7E702B8D393EBD18<br>build/liblvmps.a | 642878 B | 06:54:23 | D95012D0DDF24BD5BED8A299A31739D14CD21412BC5A724BF8B13EF003276661<br>build/test_journal.exe | 456901 B | 06:54:39 | C5900BBAADB7E25FE9B11C7D338D98E23161F1AA0A63201A3F6BF2E0FBC51BCE<br>4 个同步后的证伪用例 sha256：fuzz ABF92C23…B59E756D（18435 B）；probe_mandatory 59ADA6D9…BA2E605（8957 B）；checked_expected D333D160…C1E37（12290 B）；unresolved_source 041E8D76…EB9406（16147 B）；13 个 neg_journal_*.c 的逐一 sha256 见「负例哈希清单」<br>集成基线：src/kernel/recovery.h | 9299 B | 05:52:40 | B3A97E086118F5DEB7411E99827948124385194F5BF2E81A89FF1E6B1B30689C（含 D-018 四态->三栏注释）；src/kernel/effect.c | 11111 B | 06:35:27 | A871FBA920691D2F882E9A72827A22FBB4C07E0250008D4F32FF3DFB76302A8D（D-021 饱和）；Makefile | 4511 B | 05:50:46 | 1E70556F765184379931755805ED79C41DA264C9E1DC4B0FD01D45BEDEC41AF1；scripts/build-lock.sh | 2116 B | 05:52:40 | 1695A468DF4B75BC35386CB5C920AB75420B0D8966F1631FAB7E32611391C3BC<br>零分配证据（nm -u build/kernel/journal.o）：lv_arena_alloc / lv_effect_policy / lv_effect_validate / lv_report_fail / lv_report_init / lv_report_pass / lv_report_unknown / lv_report_warn / memcpy / strcmp / strlen —— 无 malloc/free/calloc/realloc。 |
| 不变量覆盖 | **§9.1「日志是索引，不是事实」三条结构要求**：① 日志不能判事实 —— lv_recover 的 probe 必填（NULL -> E_INTERNAL，且报告不得留 LEGAL 读数，D-019）；② 日志只缩小范围 —— 逐条探测，probe 调用数==条目数==expected==checked 且顺序与 op_id 一一对应；③ **恢复是只读（承诺 + 校验）** —— 恢复前后 count/END/op_id/effect/arena 用量不变，且恢复结束重读 lv_journal_count 必须等于开始时的工作集基数 expected，否则 E_INTERNAL（D-020；用 expected 而非当前 count，否则「probe 里 append」两边同增会互相抵消）。负例：no_probe / log_as_fact / readonly / probe_mutation；变异 M1/M4/M6/M12。<br>**§9.2 四态分派 + D-018**：DONE/NOT_STARTED -> passes；HALF -> failures（还有收尾工作没做，不是通过）；UNKNOWN -> unknowns；闭集外 -> unknowns + E_INTERNAL。单测 four_state_dispatch / half_is_failure / illegal_probe_state；负例 unknown_downgrade / half_false_green；变异 M2/M5/M10。<br>**§13.10 第 2 类假绿 + §13.0 三态不降格 / D-15**：5 HALF + 0 unknown 必须 PROBLEM（不得 LEGAL）；UNKNOWN 不得降格为失败；全 DONE 必须 LEGAL。负例 half_false_green / unknown_downgrade。<br>**§13.1 / I-R1 / I-R3 + D-019**：expected=索引数；每条恰记一次；checked==expected==passes+failures+unknowns；**任何 return E_* 的分支都不得让报告投影 LEGAL**（错误码与报告是两条信息通路）：参数错且日志非空 -> expected=count/checked=0 -> PROBLEM；参数错且日志为空/不可用 -> 记 1 条 unknown（输入缺失）-> UNDECIDABLE；漂移 -> 记 failures -> PROBLEM。负例 error_legal / checked_mismatch；变异 M1/M5/M11。<br>**§9.5 决策表唯一来源 / §9.1 待定清单从日志重建 + D-022**：seed 只注入 policy==REC_PENDING，按 effect.impact 记；END 日志 seed 与 recover 给出同一事实（不恢复、不注入，LV_OK）；缺 impact 一律 E_OUT_OF_SCOPE 且不静默跳过。单测 pending_only_from_recovery_pending / seed_end_short_circuit；负例 seed_source / seed_end / pending_no_impact；变异 M3/M9/M13。<br>**§9.6 内核职责边界**：seed/add 只记账、不决策、不阻塞。<br>**§9.7 待定结构**：impact 必填（0=未声明拒绝）；resolution 三值闭集；回填未知 op_id -> E_STALE_HANDLE（G55）；查询未知 -> RES__COUNT 哨兵；允许重填、后写为准。<br>**§10.4 END 定位 / D-016**：recover 对 has_end 日志 LV_OK、expected=0、不调 probe；负例 end_ignored；变异 M7。<br>**§14.6 I-S2 日志只追加**：append-only 块链；END 是标记不产生条目；END 后 append 拒绝 E_NOT_READY（G56）；负例 append_after_end；变异 M8。<br>**I0 / §9.4 R1-R3 注册门**：append 调 B7-a 的 lv_effect_validate（界内=undo 且禁 comp；界外=comp 且禁 undo；参数错 E_INTERNAL）；单测 append_registration_gate。<br>**§7.7 热路径零 malloc**：唯一分配来源是调用方... (line truncated to 2000 chars)
| 违规样例 | 13 个必须失败样例（mingw32-make test 全部报 OK: failed as expected），逐条对应：<br>neg_journal_no_probe.c — §9.1：无 probe 回调却返回成功/投影 LEGAL/声称检查过条目；日志不可用时也声明成功<br>neg_journal_unknown_downgrade.c — §13.0：OP_UNKNOWN 记成 failure 或记成通过/unknowns 不符/checked 漂移；对照组全 DONE 必须 LEGAL<br>neg_journal_pending_no_impact.c — §9.7：add(impact=0) 被接受/seed 遇 impact=0 返回 LV_OK 或静默跳过继续注入<br>neg_journal_readonly.c — §9.1/I-S2：恢复后 count/END/op_id/effect/arena 用量任一变化；两次恢复读数不同<br>neg_journal_checked_mismatch.c — §13.1/I-R1/I-R3：expected/checked 漂移、probe 调用数不符、LEGAL 与漂移并存<br>neg_journal_log_as_fact.c — §9.1（本包最重要负例）：「日志有记录=操作已完成」的假恢复必须被判违规；生产实现须逐条探测、UNKNOWN 记 unknown、投影 UNDECIDABLE<br>neg_journal_half_false_green.c — D-018/§13.10：5 HALF + 0 unknown 记 passes 会投影 LEGAL；必须 failures==5、passes==0、PROBLEM<br>neg_journal_end_ignored.c — §10.4/D-016：有 END 的任务仍被探测/工作集非空/投影非 LEGAL/返回非 LV_OK<br>neg_journal_append_after_end.c — I-S2/G56：END 之后 append 被接受/条目数增加/新条目可见/END 标记丢失<br>neg_journal_seed_source.c — §9.5：非 REC_PENDING 条目混入待定清单/条数不符/impact 未透传<br>**neg_journal_error_legal.c — D-019**：任一 E_INTERNAL 场景下报告投影 LEGAL（U-2 空日志+probe NULL、非空日志+probe NULL、journal NULL、闭集外 probe）必须被判违规；对照组「空日志+合法 probe -> LEGAL」保留<br>**neg_journal_probe_mutation.c — D-020**：probe 里 append 后仍 LV_OK / 报告 LEGAL / checked 漂移被隐藏，必须被判违规；对照组非篡改 probe -> LV_OK+LEGAL<br>**neg_journal_seed_end.c — D-022**：END 日志经 seed 后清单非空（recover 说工作集为空而 seed 注入）必须被判违规；对照组非 END 日志正常注入 |
| 未完成 | 1) **持久化日志层不在本接口内**：recovery.h 是纯内存日志，没有磁盘写入、截断条目读取、段锚点（I-S3）、多写入者子文件与合并（§10.5）、时间戳/序号/长度自描述（§10.7）。G42 / G-B7B-2 已登记并接受为条目债。<br>2) **append 不校验 impact**：与 B7-a 定案分工（validate 管边界规范 R1-R3，impact 完整性在待定清单消费点判）；协调者已确认。<br>3) **无白盒损坏用例**：本包写区只给 test_journal.c 一个单测文件；magic/块链一致性自检是防御路径（仅内存损坏可达），未做白盒注入（协调者已接受登记为条目债）。<br>4) **resolution 回填后条目不出列、允许重填（后写为准）**：§9.7 未定义生命周期/冲突语义，G-B7B-3。<br>5) **单线程假设**：journal / unresolved 均无锁（线程模型未定）。<br>6) **lv_unresolved_result 无错误通道**：未知 op_id 返回 RES__COUNT 哨兵（G-B7B-5；协调者确认 G55）。<br>7) **lv_recover 的 arena 参数未使用**：本层零分配；参数留给收尾层，NULL 仍按非法入参 E_INTERNAL。<br>8) **未写共享审计文件**（spec-gaps/debt/error-code-registry/collab-ledger 属协调者写区）：本报告的缺口建议与发射点表供协调者登记。<br>9) **未做跨进程/磁盘崩溃恢复端到端验证**：需持久层就位后由集成层验证（协调者已接受登记为条目债）。<br>10) **U-5/U-6/U-7**：重复 op_id 使 seed E_INTERNAL（G59）、add 可绕过 seed（G61，调用方义务）登记不改；U-6（END 口径不一致）已由 D-022 关闭。 |
| 降级说明 | 1) **OP_HALF 记 failures（D-018）**：初版按「状态已查明」记 passes，被协调者推翻（5 HALF+0 unknown 会投影 LEGAL = §13.10 第 2 类假绿）。现按 D-018：DONE/NOT_STARTED -> passes，HALF -> failures；收尾动作仍属收尾层。<br>2) **错误返回路径的记账（D-019）**：参数错时日志为空/不可用记 1 条 unknown（输入缺失=无法判定），日志非空则 expected=count/checked=0（PROBLEM）；漂移记 failures。代价：该错误路径的 checked 比条目数多 1（unknown 或 failure 是「检查本身」），已由 v-b7 用例同步期望（授权只改期望）。<br>3) **END 短路 expected=0（D-016）**：END 决定工作集为空，不判每条状态。<br>4) **END 后 append 拒绝 E_NOT_READY、重复 END 幂等 LV_OK（G56 确认）**：接口原未规定，按「防静默逃过恢复」与「armed 清理」选择。<br>5) **impact==0 的拒绝点在消费点（D-017 确认）**：append 不校验 impact，add/seed 拒绝 E_OUT_OF_SCOPE。<br>6) **REC_PENDING 条目在恢复报告里记 warning**：本包自加的可观测面；probe 仍照常调用。<br>7) **错误码语义**：参数错 E_INTERNAL / 明确越界 E_OUT_OF_SCOPE；arena 额度耗尽 E_ARENA_FULL；回填未知 op_id E_STALE_HANDLE（G55）。<br>8) **seed 失败时已注入条目保留**：arena 不可回滚；fail-fast、不静默跳过。<br>9) **op_at 为 O(块数)**；recover 自己顺链 O(n)。<br>10) **待定清单容量上限 0xFFFFF**（G27 口径）。<br>11) **等价尺度（§9.11）**：「恢复是只读」用「导出面规范内容等价 + arena 用量不变」判定（count/has_end/op_at 指针与内容/effect 逐字段快照/arena_used），不比较控制块填充字节。<br>12) **D-022 的 END 一致性**：seed 对 END 日志短路（LV_OK、不注入），与 recover 同一事实；代价是「已 END 的日志无法事后补建待定清单」——这正是「不需要恢复」的直接推论。 |

## A. 接口注释 ↔ 规格原文逐条核对（派单硬要求）

> 结论：4 处接口未规定/空白已由裁定关闭或登记（D-018/D-019/D-020/D-022、G41/G42/G45/G55/G56/G59–G61）；其余逐条一致。

| # | 接口注释 / 派单口径 | 规格原文位置与内容 | 结论 / 处置 |
|---:|---|---|---|
| 1 | recovery.h 头：「日志是索引，不是事实。日志只能缩小检查范围，不能作为判定依据。」 | §9.1 逐字 | 一致；落成 probe 必填 + 逐条探测 + 只读（承诺+校验）三段结构 |
| 2 | 「lv_recover 必须调用方提供探测函数；本层只做编排」 | §9.2 第 2 步「第 2 步是业务，必须抽成原子…恢复流程只负责编排」 | 一致 |
| 3 | 「恢复是只读 + 记账；不移动、不删除日志条目」 | §9.1 日志只追加可靠；§14.6 I-S2 | **原为承诺；D-020 升级为校验**：恢复结束重读 count 与 expected 比对，不一致 E_INTERNAL |
| 4 | 四态分派表（DONE/NOT_STARTED/HALF/UNKNOWN） | §9.2 第 3 步四种处置 + §13.10 第 2 类假绿 | **原未规定四态→三栏映射；D-018 已裁定**：DONE/NOT_STARTED→passes，HALF→failures，UNKNOWN→unknowns |
| 5 | 「lv_report 三态」+ 派单「checked==expected 必须成立」 | §13.0 投影规则 + §13.1 空结果 + §14.5 I-R1/I-R2 | 一致；D-019 进一步要求错误返回不得留 LEGAL 读数（见 #21） |
| 6 | 「追加 END 标记：有 END 的任务不需要恢复」+ D-016 | §10.4「恢复定位精准 = 找没有 END 标记的任务」 | 一致（D-016）；END 判工作集边界，不判每条状态 |
| 7 | 「待定清单（唯一来源：不可查且非幂等）」+ seed 注释「只注入 REC_PENDING」 | §9.5 决策表右下角；§9.6 内核职责=标记+移交 | 一致；seed 过滤 = 结构载体（负例 seed_source、变异 M9） |
| 8 | 「每条必须有 impact」+ impact 0=未声明 | §9.7「每个操作在执行前就要声明影响范围」 | 一致；D-017 裁定，消费点拒绝（confirm） |
| 9 | resolution 三值枚举 | §9.7 struct「rolled_back / committed / unknown」 | 一致；回填后生命周期未定义（G-B7B-3） |
| 10 | 「回填未知 op_id -> E_STALE_HANDLE」（派单口径） | §9.7 未规定错误码；I2 精神 | **接口未规定**：本包取 E_STALE_HANDLE；result 无错误通道，未知 -> RES__COUNT 哨兵（G55 确认） |
| 11 | lv_unresolved_add(u, op_id, impact) | §9.7 五字段 | status 恒 pending、reason 由 policy 派生（G41 已登记） |
| 12 | 「日志条目携带 effect 声明」+ append 收 const lv_effect* | §9.4「未登记即视为不可逆，注册拒绝」/ I0 | 接口未写明拷贝/校验：实现为「整体快照 + lv_effect_validate 注册门」，语义唯一不重写 |
| 13 | 「违规样例必须能真的失败」 | §0.2 判据纪律 | 一致；13 个负例全部 exit 1，变异再验 |
| 14 | 「恢复一次：对每条索引条目调 probe，不跳过、不假设」 | §9.1 / §9.2 第 2 步 | 一致；判据 probe 调用数==条目数（负例 log_as_fact） |
| 15 | 「reversible 不能声明，只能由试跑证据承载」 | §9.4 | 一致；登记义务无载体（G45 已登记） |
| 16 | 「日志可能不完整（最后一条只写了一半）」 | §9.1 正文 + §10.7 | 纯内存日志无半条记录表示（G42 已登记接受为条目债） |
| 17 | 「每条日志自描述时间、序号、长度」 | §10.7 条目格式 | 空白：无时间/写入者/长度/校验和载体（G-B7B-2 已登记接受为条目债） |
| 18 | lv_journal_open(a, task_id) | §10.4 日志按任务组织 | task_id 无唯一性/格式约束；同一 task 双 journal 无法检测（G-B7B-7，调用方义务） |
| 19 | 「回填未知 op_id -> E_STALE_HANDLE」与 resolve 允许重填 | §9.7 只给三值 | 重复回填/冲突语义未定义（G-B7B-3）；实现取后写为准 |
| 20 | 「六元组」 | §9.4 六项逐字 | 一致（reversible 以两处置槽承载，属 B7-a） |
| 21 | 「错误返回」与报告的关系（派单未写；证伪 U-2/U-3 发现） | §13.0 证据状态 + §13.10 假绿 | **接口未规定；D-019 裁定**：任何 return E_* 的分支都不得让报告投影 LEGAL（错误码与报告是两条信息通路） |
| 22 | 「probe 只能只读吗」（接口未约定；证伪 U-4 发现） | §9.1 恢复只读 | **接口没写全；D-020 裁定**：恢复结束校验 lv_journal_count 与 expected，不一致 E_INTERNAL —— 把只读从承诺变校验 |
| 23 | 「END 日志在 recover 与 seed 两处的口径」（证伪 U-6 发现） | §10.4「找没有 END 的任务」 | **接口未规定；D-022 采纳本包建议**：seed 对 END 短路（LV_OK、不注入），两函数对同一输入给同一事实 |

## B. 规则 → 单测 → 违规样例 → 变异 对照

| 规则（编号） | 规格/契约 | 单测（tests/unit/test_journal.c） | 必须失败样例 | 变异 |
|---|---|---|---|---|
| R1 journal 创建/身份/拷贝 | 接口 + §10.4 | test_journal_open_validation | （边界；单测） | — |
| R2 append 快照/顺序/跨块/非法入参不落 | 接口 + §9.1 | test_append_and_observers / test_append_many_chunks | —（结构性） | M5/M6 |
| R3 append 注册门（boundary x undo x comp 四类唯一违规） | I0 / §9.4 | test_append_registration_gate | B7-a 负例覆盖 validate | — |
| R4 END：标记不产生条目、幂等、END 后 append 拒绝 | §10.4 / I-S2 / G56 | test_end_semantics | neg_journal_append_after_end | M8 |
| R5 arena 耗尽原子性 | §7.7 / A1 口径 | test_arena_exhaustion_atomic | —（单测） | — |
| R6 无 probe 无法恢复；错误路径报告非 LEGAL（D-019） | §9.1 / §13.1 / D-019 | test_recover_requires_probe / test_recover_error_never_legal | neg_journal_no_probe / neg_journal_error_legal | M1 / M11 |
| R7 每条索引恰探一次（顺序/user/条数） | §9.1 / §9.2 / I-R1 | test_recover_four_state_dispatch | neg_journal_log_as_fact / checked_mismatch | M5 / M6 |
| R8 四态分派：DONE/NOT_STARTED->passes；HALF->failures（D-018）；UNKNOWN->unknowns；闭集外->unknowns+E_INTERNAL | §9.2 / §13.0 / §13.10 / D-018 | test_recover_four_state_dispatch / test_recover_half_is_failure / test_recover_illegal_probe_state | neg_journal_unknown_downgrade / half_false_green | M2 / M10 |
| R9 三态投影：UNKNOWN 不降格；全 DONE 必 LEGAL；5 HALF+0 unknown 必 PROBLEM；expected=0 才允许空集 LEGAL | §13.0 / §13.1 / §13.10 / D-15 / D-018 | 同上 + test_recover_zero_entry_and_end | unknown_downgrade / half_false_green / checked_mismatch | M2 / M10 |
| R10 END 短路：LV_OK、expected=0、不调 probe | §10.4 / D-016 | test_recover_zero_entry_and_end | neg_journal_end_ignored | M7 |
| R11 恢复只读 + 日志未被改校验（D-020） | §9.1 / I-S2 / §9.11 / D-020 | test_recover_readonly / test_zero_alloc_observers / test_recover_detects_probe_mutation | neg_journal_readonly / neg_journal_probe_mutation | M4 / M12 |
| R12 REC_PENDING 留痕（warning）且仍探测 | §9.5 | test_recover_pending_warning | — | — |
| R13 待定创建/键唯一/容量 | 接口 + G27 口径 | test_unresolved_create_validation / add_and_observers | —（单测） | — |
| R14 impact 必填（0 -> E_OUT_OF_SCOPE） | §9.7 + D-017 | test_unresolved_add_and_observers / test_pending_rejects_missing_impact | neg_journal_pending_no_impact | M3 |
| R15 待定来源唯一（seed 只注 REC_PENDING，透传 impact，fail-fast） | §9.5 / §9.1 / §9.6 | test_pending_only_from_recovery_pending / test_pending_rejects_missing_impact | neg_journal_seed_source / pending_no_impact | M9 / M3 |
| R16 resolution 三值/未知回填 E_STALE_HANDLE/查询未知哨兵/允许重填 | §9.7 / G55 | test_unresolved_resolve_semantics | —（单测） | — |
| R17 名称表闭集 | §13.0 同精神 | test_op_state_names | —（单测） | — |
| R18 零分配（观测/恢复/回填） | §7.7 | test_zero_alloc_observers | neg_journal_readonly（arena 断言） | —（见注 1） |
| R19 错误返回不得留 LEGAL 报告（D-019） | §13.0 / §13.10 / D-019 | test_recover_error_never_legal | neg_journal_error_legal | M11 |
| R20 恢复结束 count 与 expected 不一致 -> E_INTERNAL（D-020） | §9.1 / D-020 | test_recover_detects_probe_mutation | neg_journal_probe_mutation | M12 |
| R21 seed 对 END 日志短路（LV_OK、不注入）（D-022） | §10.4 / D-022 | test_seed_end_short_circuit | neg_journal_seed_end | M13 |

注 1：R2/R3/R5/R13/R16/R17/R18 属结构性/边界性性质，无法用「删一条检查」表达成有价值的单点变异（删错会让实现崩溃或行为完全失效）；它们由单测性质断言 + 相关负例断言覆盖。13 组变异覆盖 13 条可删除的关键检查。

## C. 变异测试（判别力）

单点变异（临时目录 %TEMP%/b7b-mut 重编；仓库源码未改；journal.c sha256 = 3D6DCEE3A68449499DCD09DDFB153103A24B75EE543E4E11B9B7A5B0D7F6D484）：

| 变异 | 删除/改掉的关键检查 | 单测结果 | 配对负例（0 = 违规被观察到） | 对照负例（必须仍非 0） |
|---|---|---|---|---|
| M1 | 无 probe 时把报告写成 expected=0（假绿读数） | 7 failed / 848 | neg_journal_no_probe exit=0 | neg_journal_unknown_downgrade exit=1 |
| M2 | OP_UNKNOWN 改写为 failure（降格） | 8 failed | neg_journal_unknown_downgrade exit=0 | neg_journal_no_probe exit=1 |
| M3 | 删除 impact==0 的拒绝 | 17 failed | neg_journal_pending_no_impact exit=0 | neg_journal_readonly exit=1 |
| M4 | 恢复时调 lv_journal_end 改写日志（违反只读） | 16 failed | neg_journal_readonly exit=0 | neg_journal_pending_no_impact exit=1 |
| M5 | 漏记 NOT_STARTED 条目（checked 漂移仍可能 LEGAL） | 23 failed | neg_journal_checked_mismatch exit=0 | neg_journal_end_ignored exit=1 |
| M6 | 不调 probe，日志即事实 | 34 failed | neg_journal_log_as_fact exit=0 | neg_journal_append_after_end exit=1 |
| M7 | 删除 END 短路（已完成任务仍被恢复） | 4 failed | neg_journal_end_ignored exit=0 | neg_journal_log_as_fact exit=1 |
| M8 | END 之后仍接受 append | 2 failed | neg_journal_append_after_end exit=0 | neg_journal_end_ignored exit=1 |
| M9 | seed 不按 REC_PENDING 过滤 | 7 failed | neg_journal_seed_source exit=0 | neg_journal_append_after_end exit=1 |
| M10 | HALF 记 passes（D-018 前行为） | 6 failed | neg_journal_half_false_green exit=0 | neg_journal_no_probe exit=1 |
| **M11** | **空日志错误路径留下 LEGAL 读数（D-019 前行为）** | 3 failed | **neg_journal_error_legal exit=0** | neg_journal_probe_mutation exit=1 |
| **M12** | **删除 D-020 漂移校验** | 4 failed | **neg_journal_probe_mutation exit=0** | neg_journal_readonly exit=1 |
| **M13** | **删除 D-022 seed END 短路** | 2 failed | **neg_journal_seed_end exit=0** | neg_journal_seed_source exit=1 |

判读：**13/13 DETECTED** —— 每个变异均「对应单测变红 + 配对负例 exit 0（违规被观察到）」，且对照负例保持 exit 1（失败定向，不是把实现整体搞坏）。原始结果：%TEMP%/b7b-mutation-result-final.txt。
（对照选择纪律：M6 早期试过 neg_journal_checked_mismatch，被同一变异触发（同样检查 probe 调用数），已换成与恢复路径无关的 append_after_end；M10/M11/M12/M13 的对照均选与该检查不共享路径的负例。）

## D. 共享文件缺陷上报（构建锁 —— 已由协调者修复，记录保留作为历史证据）

**这不是本包的实现缺陷，而是 Makefile / scripts/build-lock.sh 的缺陷；B7-b 在并发全量运行相撞时实测到，协调者已按上报修复。**

| # | 缺陷（修复前） | 最小证据 | 后果 |
|---:|---|---|---|
| A | Makefile 入口目标写成 acquire $$：make 把 $$ 展开成字面 $，脚本把 $ 写进 .buildlock/pid | 修复前 mingw32-make -n test 输出 sh scripts/build-lock.sh acquire $; ；.buildlock/pid 内容为单个 $ | owner pid 永远不是活进程；「死则接管」判据无效 |
| B | build-lock.sh 接管判据只处理「非空 owner 且 kill -0 失败」：$ 被当成存活，空 pid 文件则跳过接管 | 隔离探针（%TEMP%/lockprobe）：pid 为 $ 或空均 [lock] waiting 到 timeout，而不是判陈旧接管 | 被中断/被 kill 的构建留下锁会阻塞所有入口 180s 后失败；并发构建不互斥（两个 clean 互删 build/） |
| C | 观察到的并发破坏实例 | B7-a 与 B7-b 各一次全量在 adversarial 阶段报 cannot find build/liblvmps.a（MAKE_EXIT=2） | 全量运行必须独占窗口；D-018 前证据来自独占窗口 |

**修复与验证**：

| 项 | 协调者修复 | 本包复核证据 |
|---|---|---|
| 缺陷 A | commit a3d33be：Makefile 改四个美元（$$$$） | mingw32-make -n test 现输出 acquire $$（shell 展开为真实 PID）；构建期间 .buildlock/pid 为数字 |
| 缺陷 B | commit a9d66ac：build-lock.sh 对空/非数字 owner 直接判陈旧接管 | 脚本已含 case ''|*[!0-9]*) -> rm -rf -> continue 分支 |
| 稳定性 | — | D-018/D-019/D-020/D-022 后连续多次全量（含 B7-a 06:51 与 B7-b 06:54）均 FINAL_EXIT=0；B7-b 最终运行日志 [lock] 等待行 = 0 |

附注（并发事实记录）：D-022 后本包最终运行窗口 06:54:16~06:56:25 内，协调者在 06:56:13 启动了一次 mingw32-make test 复核（非 clean）；该次复核与本包运行尾部重叠但未破坏本包结果（FINAL_EXIT=0、日志完整）。锁修复后的互斥使「排队」成立；建议后续仍按独占窗口执行并记录起止时刻。

## E. 错误码发射点（建议协调者登记进 audit/error-code-registry.md）

本包**不新增错误码**，只新增既有闭集码的发射点：

| 码 | 值 | 发射点（src/kernel/journal.c） | 判据 |
|---|---:|---|---|
| LV_OK | 0 | 全部正常路径；含 END 日志的 recover（D-016）；含 END 日志的 seed（D-022） | — |
| E_INTERNAL | 255 | lv_recover（NULL a/j/probe/rpt；probe 闭集外；块链/count 不一致；**日志在恢复期间被改（D-020）**）；lv_journal_append（NULL/空 op_id、闭集外 kind/boundary 经 validate）；lv_journal_end（NULL）；lv_unresolved_add（NULL/空 op_id、重复 op_id）；lv_unresolved_resolve（NULL/空 op_id、闭集外 resolution）；lv_unresolved_seed（NULL 参数、policy 不可解释） | 非法入参/内部损坏/闭集外造型/日志被改 |
| E_ARENA_FULL | 51 | lv_journal_append（块或串分配失败）；lv_unresolved_add（清单容量满或串分配失败）；create 系列 arena 不足 -> NULL | arena 额度耗尽（A1/A2 同口径） |
| E_NOT_READY | 30 | lv_journal_append（END 之后追加） | 任务已封存（G56） |
| E_OUT_OF_SCOPE | 20 | lv_journal_append（透传 validate 的 R1/R2/R3 越界）；lv_unresolved_add / lv_unresolved_seed（impact==0 未声明） | 明确越界（处置槽与 boundary 不匹配 / 缺 impact） |
| E_STALE_HANDLE | 10 | lv_unresolved_resolve（回填不存在的 op_id） | 句柄失效同族（I2；G55） |

未发射的既有码（E_TYPE_MISMATCH / E_OWNER_MISMATCH / E_UNJUDGED / E_CONSTRAINT_CHANGED / E_LEASE_EXPIRED / E_DRAINING / E_DESTROYED / E_POOL_GONE / E_POOL_EPOCH / E_POOL_FULL / E_NOT_POOLABLE / E_DEPTH_EXCEEDED）：本层语义不使用（§14.7「未发射的码不加」）。

## F. 规格缺口建议（建议协调者登记进 audit/spec-gaps.md）

| 编号（建议） | 位置 | 缺口 | 本实现当前处理 |
|---|---|---|---|
| G-B7B-1 | §9.2 四态 + §13.1 报告三栏 | 四态→报告三栏映射未规定 | **已由 D-018 关闭**：HALF 记 failures |
| G-B7B-2 | §10.5 / §10.7 | 日志条目缺时间戳/写入者序号/长度/校验和；多写入者合并无接口 | 持久层职责；协调者登记为条目债 |
| G-B7B-3 | §9.7 | resolution 回填后生命周期/重填冲突语义未定义 | 保留条目、后写为准 |
| G-B7B-4 | lv_unresolved_seed + §9.6 | seed 失败原子性未定义（arena 不可回滚） | fail-fast，已注入条目保留 |
| G-B7B-5 | lv_unresolved_result | 查询接口无错误通道；未知 op 返回未规定 | RES__COUNT 哨兵（G55 确认） |
| G-B7B-6 | lv_journal_end / append | 重复 END 幂等、END 后 append 是否拒绝未定义 | 幂等 LV_OK；append E_NOT_READY（G56 确认） |
| G-B7B-7 | lv_journal_open | task_id 无唯一性/格式约束 | 调用方义务 |
| G-B7B-8 | lv_unresolved_create | 容量上限无规格依据 | 沿用 0xFFFFF（G27 口径） |
| G-B7B-9 | 错误返回与报告一致性 | 接口原未规定「错误返回时报告必须非 LEGAL」 | **D-019 关闭** |
| G-B7B-10 | probe 副作用 / 恢复只读 | 接口原未约定 probe 不得改日志 | **D-020 关闭**（恢复结束校验 count） |
| G41 | §9.7（协调者已登记） | 五字段 vs 三字段 | status/reason 派生，无独立字段 |
| G42 | §9.1 / §10.7（已登记并接受为条目债） | 纯内存日志无「不完整条目」表示 | 持久层职责 |
| G45 | §9.4（已登记） | validate 无登记表参数，无法校验登记义务 | 只校验结构自洽 |
| G55 | 待定清单错误码（已确认） | resolve 未知 op 的码、result 无错误通道 | E_STALE_HANDLE / RES__COUNT 哨兵 |
| G56 | END 边界（已确认） | 重复 END、END 后 append | 幂等 LV_OK / E_NOT_READY |
| G59 | 日志重复 op_id（U-5，已登记） | append 不去重，seed 遇重复键 E_INTERNAL | 显式报错不静默跳过 |
| G60 | END 在 recover/seed 两处口径（U-6） | 同一 END 日志两函数结论相反 | **已由 D-022 关闭**：seed 短路不注入 |
| G61 | add 可绕过 seed（U-7，已登记） | lv_unresolved_add 无 effect 参数 | 调用方义务；recovery.h 已写明 |

## 裁定记录（协调者裁决后本包的同步）

| 裁决 | 内容 | 本包同步 |
|---|---|---|
| D-018 | OP_HALF 记 failures（原记 passes 被推翻）。理由：HALF=还有收尾工作没做，不是通过；否则 5 HALF+0 unknown 投影 LEGAL 是 §13.10 第 2 类假绿 | journal.c 的 HALF case -> lv_report_fail；单测期望改为 passes=2/failures=1/PROBLEM；新增 test_recover_half_is_failure；新增负例 neg_journal_half_false_green；变异 M10 |
| **D-019** | **错误返回不得伴随合法读数**：任何 return E_* 的分支都不得让报告投影 LEGAL（错误码与报告是两条信息通路） | 参数错且日志非空 -> expected=count/checked=0（PROBLEM）；日志为空/不可用 -> 记 1 条 unknown（UNDECIDABLE）；漂移 -> 记 failures（PROBLEM）。单测 test_recover_error_never_legal；负例 neg_journal_error_legal；变异 M11 |
| **D-020** | **probe 期间日志被改必须被检出**：恢复结束校验 lv_journal_count 与 expected，不一致 E_INTERNAL（把只读从承诺变校验） | recover 末尾三重比对（checked/processed/当前 count vs 开始时 expected）-> 记 failures + E_INTERNAL。单测 test_recover_detects_probe_mutation；负例 neg_journal_probe_mutation；变异 M12 |
| **D-022** | **采纳本包 G60 建议**：seed 对 has_end 日志短路（LV_OK、不注入），与 recover 的空工作集口径统一 | lv_unresolved_seed 增加 END 短路；单测 test_seed_end_short_circuit；负例 neg_journal_seed_end；变异 M13；G60 标记关闭 |
| D-017 / G55 / G56 | impact 只在消费点拒绝；resolve 未知 E_STALE_HANDLE / result 哨兵；END 幂等与 append-after-END | 原实现不变，移入已确认边界 |
| 证伪用例同步授权 | 只改期望值/注释，不动攻击构造 | 同步 4 个文件：fuzz / probe_mandatory / checked_expected（D-019/D-020 授权）+ unresolved_source（D-022；因我申请扩授权的消息未送达、先改后到，经裁定 (a) 保留本包版本并记入过程记录） |
| 构建锁缺陷受理 | Makefile 四美元 + 空/非数字 owner 判陈旧 | 修复后复核见 D 节 |

## G. 本设计会破坏的三种情况

| # | 情况 | 破坏机制 | 本设计的边界 / 为什么 |
|---:|---|---|---|
| 1 | **调用方拿到「有问题」后无条目身份，只能盲续或盲撤** | D-019/D-018 后报告能正确给「恢复未完成」（HALF -> failures -> PROBLEM）；但 lv_report 只有 passes/failures/unknowns 三个**计数**，没有 per-item 输出 —— 调用方不知道哪些 op_id 是半成品。若把「非 LEGAL」按 §9.6 B 的「记录不一致，继续流程」直接套到 HALF 上（B 只适用于待定类 REC_PENDING），后续效果会叠在未收尾的半成品上；若对整栈盲目回滚，又会撤掉 OP_DONE 的效果。 | 界：收尾策略与「半成品定位」属 B7 收尾层（§9.12 finalize）；journal + probe 仍在，收尾层可再扫一遍定位（本层不删除日志正是为此）。接口没有 per-item 输出通道是接口层限制（G-B7B-1 已关闭记账口径，「定位」问题仍在）。 |
| 2 | **END 被提前写/被伪造，或 END 与效果的落盘顺序不一致** | has_end 短路让整条任务跳过恢复（D-016），D-022 又让 seed 也跳过 —— 同一份 END 日志在两处一致地「无事可做」。若上游在效果真正完成前写 END（或持久层把 END 先于效果落盘而效果缓冲丢失），恢复与待定重建都会静默跳过本应处理的操作。 | 界：END 的可靠性由持久层保证（§9.1 日志只追加可靠；§10.4 用 END 定位是规格明文）；本层只能信任 END 标记，无法验证它与效果的真实完成顺序。G42 / G-B7B-2 是这条的补丁位置。一致性本身（D-022）不解决 END 可能为假，但保证两处不会给出相反事实。 |
| 3 | **待定清单的 impact 只是不透明 uint32 id，跨编号方案混用 / arena 生命周期越界** | impact 取值域与编码规格未定义（0 已被裁定为「未声明」哨兵）；不同提供者用不同编号方案时，外部处理者按 impact 补偿会指向错误资源 —— 本层只保证「必填 + 原样透传」，不解释含义。另一面：journal/unresolved 的内部指针指向调用方 arena，若调用方在日志仍被读取时 reset/destroy arena，索引条目立即成为悬垂指针，恢复会读到垃圾（本层无代际/所有权校验）。 | 界：impact 语义属外部（规格未定义编码）；arena 生命周期是 A1 一系的调用方义务，本层无法检测。推荐用法：同一 arena 内先 open+append，再 recover+seed，最后整块释放。 |

## 负例哈希清单（源文件冻结时刻采集，SHA256）

| 文件 | 字节 | 时间戳 | sha256 |
|---|---:|---|---|
| tests/negative/neg_journal_append_after_end.c | 2418 | 05:32:15 | 75E2687F27994532D901E5186808192697BC06FA57C62E5EC93146A6046F42CD |
| tests/negative/neg_journal_checked_mismatch.c | 4853 | 05:32:15 | 86E3C159157C334FBD95C43800447AC9A37DB333242725110D1BE279140EA56E |
| tests/negative/neg_journal_end_ignored.c | 2909 | 05:32:15 | 3E247AF2D1F573CD3B1921DB12035364E2344616C40CB825B530DDEAA60EE487 |
| tests/negative/neg_journal_error_legal.c | 4913 | 06:37:15 | 9AEC541611E82B07DA1F7851C183E9BC883A7FB2466AACA8DC06F120B49D9D13 |
| tests/negative/neg_journal_half_false_green.c | 4446 | 05:55:10 | 9D49EDEFA2F3045430EB65DE2072B200CDAA2E9286B6B35D60DE9EEDBB718FEC |
| tests/negative/neg_journal_log_as_fact.c | 6257 | 05:32:15 | 8D4AEB539CB85C6F77D6FFA6A62A79213A5828B9E3307CE92612B754F15C0C0E |
| tests/negative/neg_journal_no_probe.c | 2744 | 05:32:14 | 91E17DB119441BDA27ED12041D0D757FC9D8D4B82F37B69E41CE70DF0B0044D4 |
| tests/negative/neg_journal_pending_no_impact.c | 4490 | 05:32:15 | 2D520275D45B4B10849A51221F1104851136A93E1D1F1239544E7F6A3D5470E8 |
| tests/negative/neg_journal_probe_mutation.c | 4354 | 06:37:15 | 160AF620213A45F49C4FC4258A02C2C5B9688B5BEA441CE5568A8B219E21028B |
| tests/negative/neg_journal_readonly.c | 5299 | 05:32:15 | BDA5E0BE1F8C748101565A7DE4790AE8F1A0DDBD36F4FA33547040692D4CC183 |
| tests/negative/neg_journal_seed_end.c | 3683 | 06:46:43 | BA27FC88AC3E403A26B271531DD1C7C41F038911FA586BB37EBD58C4E70EA15B |
| tests/negative/neg_journal_seed_source.c | 4466 | 05:32:15 | A8FE34A3F440B6072F96569DB56C31F0DDB6623E9238285B51335252E59F1FA6 |
| tests/negative/neg_journal_unknown_downgrade.c | 3933 | 05:32:14 | 104E1B033B0092DDC92F6189A1E8C9F829B420A1B5B8C69505E720D41A0E6EF0 |

## 接口覆盖（recovery.h 中本包负责的 18 个函数 + 1 个内部符号）

| 函数 | 单测（tests/unit/test_journal.c） | 必须失败样例 |
|---|---|---|
| lv_journal_open | test_journal_open_validation | （NULL/空/arena 边界；单测） |
| lv_journal_append | test_append_and_observers / test_append_registration_gate / test_append_many_chunks / test_arena_exhaustion_atomic | neg_journal_append_after_end / neg_journal_log_as_fact |
| lv_journal_end | test_end_semantics | neg_journal_append_after_end / neg_journal_end_ignored |
| lv_journal_has_end / count / op_at | test_append_and_observers / test_end_semantics / test_recover_readonly | neg_journal_readonly |
| lv_journal_effect_at | test_append_and_observers / test_recover_readonly | neg_journal_log_as_fact |
| lv_recover | test_recover_requires_probe / test_recover_error_never_legal / test_recover_zero_entry_and_end / test_recover_four_state_dispatch / test_recover_half_is_failure / test_recover_detects_probe_mutation / test_recover_illegal_probe_state / test_recover_pending_warning / test_recover_readonly | 13 个负例中 9 个直接钉它（no_probe / unknown_downgrade / readonly / checked_mismatch / log_as_fact / half_false_green / end_ignored / error_legal / probe_mutation） |
| lv_unresolved_create | test_unresolved_create_validation | （边界；单测） |
| lv_unresolved_add | test_unresolved_add_and_observers / test_pending_rejects_missing_impact | neg_journal_pending_no_impact |
| lv_unresolved_seed | test_pending_only_from_recovery_pending / test_pending_rejects_missing_impact / test_seed_end_short_circuit | neg_journal_seed_source / neg_journal_pending_no_impact / neg_journal_seed_end |
| lv_unresolved_count / op_at / impact_at | test_unresolved_add_and_observers / test_zero_alloc_observers | neg_journal_readonly（零分配断言） |
| lv_unresolved_resolve / result | test_unresolved_resolve_semantics | （边界语义；单测） |
| lv_op_state_name | test_op_state_names | （名称闭集性；单测） |
| lv_journal_task_id（内部符号，测试 extern 使用，非 ABI） | test_journal_open_validation / test_recover_readonly / test_zero_alloc_observers | （诊断面） |

单元测试共 **848 条断言**（test_journal: 848 checks, 0 failed）。

## 协作与集成窗口记录

| 项 | 值 |
|---|---|
| 本包源码冻结时刻 | 2026-12-09 06:46（journal.c 06:46:25 / test_journal.c 06:46:43 / neg_journal_seed_end.c 06:46:43）；3 个证伪用例同步于 06:46:17，第 4 个（unresolved_source）06:50:53，之后仅写文档 |
| 证伪用例同步（授权） | D-019/D-020 授权 3 个文件（fuzz / probe_mandatory / checked_expected，只改期望值/注释）；D-022 的 unresolved_source 因「申请扩授权消息未送达、先改后到」产生时间差，经协调者裁定 (a) 以本包版本为准并保留（j-effect 未改该文件，其 06:51 全量即绿，反向证明版本正确） |
| B7-b 最终全量窗口 | **2026-12-09 06:54:16~06:56:25，FINAL_EXIT=0**，末行 [all tests passed]；unit 16 / negative 144 / adversarial 30；[lock] 等待行 = 0。窗口内 06:56:13 协调者另启动一次 mingw32-make test 复核（与本包尾部重叠，未破坏结果；见 D 节附注） |
| 交叉基线（B7-a） | j-effect 窗口 2026-12-09 06:51:17~06:53:13，MAKE_EXIT=0，末行 [all tests passed]；unit 16 / negative 144 / adversarial 30，其中 test_journal 848 checks / 0 failed（与我方自证一致）。D-021 饱和在 effect.c（06:35:27），adv_effect_counter_wrap 期望由其同步 |
| 构建锁 | 已由协调者修复（a3d33be Makefile 四美元；a9d66ac 空/非数字 owner 判陈旧）；本轮多次全量稳定通过，无互删 build/ |
| 证据留存 | %TEMP%/b7b-final-6.log（最终全量日志）、%TEMP%/b7b-final-6.exit（FINAL_EXIT=0）、%TEMP%/b7b-mutation-result-final.txt（13 组变异）、%TEMP%/b7b-mut/（变异副本，不入仓）；历史：b7b-final-3/4/5.log、b7b-mutation-result*.txt、lockprobe/ |

# report-B7b · 日志 + 恢复编排 + 待定清单

> 本版为**裁定后版本**：按协调者 D-018 把 OP_HALF 从 passes 改为 failures；新增负例 neg_journal_half_false_green.c 与变异 M10；全量证据更新为 2026-12-09 05:56:29~05:58:31 的独占运行（构建锁已由协调者修复）。历史证据与变更记录见文末「裁定记录」。

| 字段 | 值 |
|---|---|
| package | B7-b 日志与恢复编排：实现 src/kernel/recovery.h 中「日志 + 恢复 + 待定清单」部分（规格 §9.1 / §9.2 / §9.5 / §9.6 / §9.7 / §10.4 / §13.0 / §13.1 / §13.10 / §14.6）。效果声明六元组 / 2x2 决策表 / 四栏撤销报告属 B7-a（src/kernel/effect.c），本包未实现、未修改。 |
| 论域版本 | DOMAIN-1（audit/domain-registry.md；规格 LV-MPS-ENG-SPEC-001@v1.2） |
| 可写文件 | 实际改动 13 个文件，逐个列出（src/kernel/recovery.h 由协调者改动（13130ee / a9d66ac），本包未改；B7-a 的 effect.c / test_effect.c / neg_effect_* 未改）：<br>src/kernel/journal.c<br>tests/unit/test_journal.c<br>tests/negative/neg_journal_no_probe.c<br>tests/negative/neg_journal_unknown_downgrade.c<br>tests/negative/neg_journal_pending_no_impact.c<br>tests/negative/neg_journal_readonly.c<br>tests/negative/neg_journal_checked_mismatch.c<br>tests/negative/neg_journal_log_as_fact.c<br>tests/negative/neg_journal_end_ignored.c<br>tests/negative/neg_journal_append_after_end.c<br>tests/negative/neg_journal_seed_source.c<br>tests/negative/neg_journal_half_false_green.c<br>audit/report-B7b.md |
| 命令 | 1) 全量验收：mingw32-make clean test（工作目录 C:/Users/xingg/Desktop/lv-MPS；独占窗口 2026-12-09 05:56:29~05:58:31，FINAL_EXIT=0。构建锁缺陷已由协调者修复：a3d33be Makefile 改 $$$$、a9d66ac 空/非数字 owner 判陈旧；本次运行日志中 [lock] 等待行 = 0，结束后 LOCK_FREE）。<br>2) 变异测试（临时目录 build/b7b-mut，不入仓）：把 src/kernel/journal.c 副本施加单点变异 -> cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc -c mutN_journal.c -o mutN.o -> cc 同 flags tests/unit/test_journal.c mutN.o build/liblvmps.a -o mutN_test_journal.exe（配对负例/对照负例同法链接）-> 运行取 exit 与 FAIL 数。共 10 组（含新增 M10 HALF->passes）。仓库源码零改动（journal.c sha256 变异前后一致）。<br>3) 隔离开发期编译：cc 同 flags 逐个编译 test_journal.c / 10 个 neg_journal_*.c 并运行取 exit。 |
| 退出码 | 0（最后一条命令 mingw32-make clean test；证据 FINAL_EXIT=0 与日志末行 [all tests passed]） |
| 产物证据 | 日志：%TEMP%/b7b-final-4.log（485 行；最后写入 2026-12-09 05:58:31）。关键尾行（<=10 行）：<br>[unit] tests/unit/test_journal.c<br>test_journal: 790 checks, 0 failed<br>[negative] tests/negative/neg_journal_half_false_green.c<br>  OK: failed as expected<br>[negative] tests/negative/neg_journal_seed_source.c<br>  OK: failed as expected<br>[all tests passed]<br>FINAL_EXIT=0<br>RUN_START=2026-12-09 05:56:29<br>RUN_END=2026-12-09 05:58:31<br>全量计数：unit 16 个（test_journal 790 checks 0 failed；test_effect 954 checks 0 failed；test_headers 0 failures；其余 13 个均 0 failed）；negative **140 个全部 OK: failed as expected**（其中 10 个是 neg_journal_*）；adversarial 18 个全部 ADV PASS；非零 failed 摘要行 = 0。<br>文件时间戳与 sha256（2026-12-09 05:58 采集）：<br>src/kernel/journal.c | 24347 B | 05:53:39 | 47984F7DAF081690B945B428A3D7F0401D488D7F3E84AB363CA742B2B04780DC<br>tests/unit/test_journal.c | 36858 B | 05:54:59 | 27C9BBFDA09A13BB05340A8A2B523CE30067F0170FAD124459BEA4A6C407F628<br>tests/negative/neg_journal_half_false_green.c | 4446 B | 05:55:10 | 9D49EDEFA2F3045430EB65DE2072B200CDAA2E9286B6B35D60DE9EEDBB718FEC<br>其余 9 个 neg_journal_*.c 的逐一 sha256：见「负例哈希清单」<br>build/liblvmps.a | 641790 B | 05:56:36 | 01DFFAF460EC60EAEBDE8745DFD1B9FF3C9A7740CBF41F6A24F3EF7448939726<br>build/test_journal.exe | 438786 B | 05:56:52 | 22811ECD57A9B674A0D9BFCED7E69D05211707924B080972237D1D235505AA52<br>集成基线：src/kernel/recovery.h | 9299 B | 05:52:40 | B3A97E086118F5DEB7411E99827948124385194F5BF2E81A89FF1E6B1B30689C（含 D-018 注释）；src/kernel/effect.c | 10205 B | 05:29:54 | 476790BA815C92475B7C7AD4597AE7A4222D8159EBD2B17D97CB822667306C75；Makefile | 4511 B | 05:50:46 | 1E70556F765184379931755805ED79C41DA264C9E1DC4B0FD01D45BEDEC41AF1；scripts/build-lock.sh | 2116 B | 05:52:40 | 1695A468DF4B75BC35386CB5C920AB75420B0D8966F1631FAB7E32611391C3BC<br>零分配证据（nm -u build/kernel/journal.o）只有：lv_arena_alloc / lv_effect_policy / lv_effect_validate / lv_report_fail / lv_report_init / lv_report_pass / lv_report_unknown / lv_report_warn / memcpy / strcmp / strlen —— ... (line truncated to 2000 chars)
| 不变量覆盖 | **§9.1「日志是索引，不是事实」三条结构要求**：① 日志不能判事实 —— 载体 lv_recover 的 probe 参数为必填，probe==NULL 一律 E_INTERNAL，且无「不调 probe 也返回 LV_OK」的路径（负例 neg_journal_no_probe；变异 M1）；② 日志只缩小范围 —— 载体 recover 的逐条循环，判法 probe 调用数==条目数==expected==checked 且顺序与 op_id 一一对应（单测 test_recover_four_state_dispatch 的 ctx.seen[i]==lv_journal_op_at(j,i) 指针相等断言；变异 M5/M6）；③ 恢复是只读 —— 判法：恢复前后 count / has_end / op_id 指针与内容 / effect 快照 / arena 用量全不变，且连续两次恢复读数相同（负例 neg_journal_readonly；变异 M4）。<br>**§9.2 四态分派 + 裁定 D-018**：DONE/NOT_STARTED -> passes；**HALF -> failures**（还有收尾工作没做，不是通过）；UNKNOWN -> unknowns；闭集外造型 -> unknowns + E_INTERNAL（不降格）。载体 recover 的 switch；判法见单测 test_recover_four_state_dispatch / test_recover_half_is_failure / test_recover_illegal_probe_state。<br>**§13.10 第 2 类假绿（把非空当空）**：载体 OP_HALF -> lv_report_fail；判法 5 条 HALF + 0 unknown 必须 failures==5、passes==0、投影 PROBLEM（不得 LEGAL）；单测 test_recover_half_is_failure；负例 neg_journal_half_false_green；变异 M10。<br>**§13.0 三态不降格 / D-15 能确定时必须确定**：载体 UNKNOWN 只记 unknown、闭集外不冒名；全 DONE 必须 LEGAL（单测 + 负例 neg_journal_unknown_downgrade 的对照组）；UNKNOWN 全量必须 UNDECIDABLE（变异 M2）；HALF 的确定问题必须 PROBLEM（M10）。<br>**§13.1 空结果带预期基数 / I-R1 / I-R3**：载体 lv_report_init(expected=索引数)+逐条恰记一次；判法 checked==expected==passes+failures+unknowns、expected=0 时 LEGAL 合法、expected>0 且 checked=0 必 PROBLEM（单测 test_recover_requires_probe / test_recover_zero_entry_and_end；负例 neg_journal_checked_mismatch；变异 M5）。<br>**§9.5 决策表唯一来源 / §9.1 待定清单从日志重建**：载体 lv_unresolved_seed（只注入 policy==REC_PENDING，按 effect.impact 记）；判法 2x2 四格各一条驱动，只有右下角进清单（单测 test_pending_only_from_recovery_pending；负例 neg_journal_seed_source；变异 M9）。<br>**§9.6 内核职责边界（标记+移交，不等待）**：载体 seed/add 只记账返回，不做决策、不阻塞；负例 neg_journal_pending_no_impact 的 fail-fast 断言。<br>**§9.7 待定结构**：impact 必填（0=未声明 -> E_OUT_OF_SCOPE，add/seed 都拒且不静默跳过）；resolution 三值闭集；回填未知 op_id -> E_STALE_HANDLE；查询未知 op_id -> RES__COUNT 哨兵（不冒充 RES_UNKNOWN）。载体 add/seed/resolve/result；负例 neg_journal_pending_no_impact；单测 test_unresolved_add_and_observers / test_unresolved_resolve_semantics。<br>**... (line truncated to 2000 chars)
| 违规样例 | 10 个必须失败样例（mingw32-make test 全部报 OK: failed as expected），逐条对应：<br>neg_journal_no_probe.c — §9.1：无 probe 回调却返回成功/投影 LEGAL/声称检查过条目；日志不可用时也声明成功<br>neg_journal_unknown_downgrade.c — §13.0：OP_UNKNOWN 记成 failure（PROBLEM）或记成通过（LEGAL）/unknowns 计数不符/checked 漂移；对照组全 DONE 必须 LEGAL<br>neg_journal_pending_no_impact.c — §9.7：add(impact=0) 被接受/seed 遇 impact=0 返回 LV_OK 或静默跳过继续注入/清单里出现 impact==0 条目<br>neg_journal_readonly.c — §9.1/I-S2：恢复后 count、END、op_id 指针/内容、effect 快照、arena 用量任一变化；连续两次恢复读数不同<br>neg_journal_checked_mismatch.c — §13.1/I-R1/I-R3：expected!=条目数、checked!=expected、checked!=passes+failures+unknowns、probe 调用数!=expected、LEGAL 与 checked 漂移并存<br>neg_journal_log_as_fact.c — §9.1（本包最重要负例）：内建「把日志里有记录直接当成操作已完成」的假恢复实现，判据自检必须判其违规；对生产实现用同一判据（probe 安排 NOT_STARTED/UNKNOWN/NOT_STARTED，必须逐条探测、UNKNOWN 记 unknown、投影 UNDECIDABLE）<br>**neg_journal_half_false_green.c — D-018/§13.10（裁定后新增）**：5 条 HALF、零 unknown 若记 passes 会投影 LEGAL（宣布恢复完成却有 5 个半成品）；必须 failures==5、passes==0、投影 PROBLEM；对照组全 DONE 必须 LEGAL<br>neg_journal_end_ignored.c — §10.4/D-016：有 END 的任务仍被探测/工作集非空/投影非 LEGAL/返回码非 LV_OK<br>neg_journal_append_after_end.c — I-S2/§10.4：END 之后 append 被接受/条目数增加/新条目可见/END 标记丢失<br>neg_journal_seed_source.c — §9.5：非 REC_PENDING（REC_ANY/REC_QUERY_FIX/REC_REPLAY）条目混入待定清单/清单条数与 REC_PENDING 数不符/只有非待定条目的日志产出非空清单/impact 未按 effect 透传 |
| 未完成 | 1) **持久化日志层不在本接口内**：recovery.h 是纯内存日志（append 块链 + END 进程内标记），没有磁盘写入、截断条目读取、段锚点（I-S3）、多写入者子文件与合并（§10.5）、时间戳/序号/长度自描述（§10.7）。§10.7「不完整条目整体丢弃（当作未开始）」与 G42 已由协调者登记；本层不发明磁盘格式（协调者已登记为条目债）。<br>2) **append 不校验 impact**：与 B7-a 定案的分工 —— validate 管边界规范 R1-R3，impact 完整性在待定清单消费点（add/seed）判；协调者已确认（见「裁定记录」）。若将来要求注册门也拒 impact==0，需在 append 加一条（并重写 neg_journal_pending_no_impact 的构造路径，那会使该负例只能白盒构造）。<br>3) **无白盒损坏用例**：本包写区只给 test_journal.c 一个单测文件；magic 校验、块链与 count 一致性自检是防御路径（仅内存损坏时可达），未做白盒注入测试（协调者已接受登记为条目债）。<br>4) **resolution 回填后条目不出列、允许重填（后写为准）**：§9.7 未定义回填后的生命周期与冲突语义，登记 G-B7B-3。<br>5) **单线程假设**：journal / unresolved 均无锁；线程模型未定（台账开放决策 ③），与本仓其余模块一致。<br>6) **lv_unresolved_result 无错误通道**：未知 op_id 返回闭集外哨兵 RES__COUNT 是本包约定（接口未规定），协调者已确认（见「裁定记录」）。<br>7) **lv_recover 的 arena 参数未使用**：本层恢复编排零分配；参数保留给收尾层，NULL 仍按非法入参 E_INTERNAL。<br>8) **未写共享审计文件**（spec-gaps / debt / error-code-registry / collab-ledger 属协调者写区）：本报告的缺口建议与发射点表供协调者登记。<br>9) **未做跨进程/磁盘崩溃恢复的端到端验证**：本包只验进程内编排层；真实「杀进程-重启-读盘-恢复」链路需持久层就位后由集成层验证（协调者已接受登记为条目债）。 |
| 降级说明 | 1) **OP_HALF 记 failures（裁定 D-018，推翻本包初版选择）**：初版按「报告判据 = 每条索引的实际状态是否已查明」把 HALF 记 passes；协调者指出后果不行 —— 5 条 HALF、零 unknown 会投影 LEGAL，而 LEGAL 的含义是「恢复完成」，实际却有 5 个半成品没收尾，正是 §13.10 第 2 类假绿（把非空当空）。现按 D-018：DONE/NOT_STARTED -> passes，HALF -> failures。改动只在 recover 一处 case + 新增负例/单测/变异 M10。收尾动作本身仍属收尾层（§9.12 finalize），本层只记账。<br>2) **END 短路 expected=0**：按裁定 D-016 与 §10.4（恢复定位=找没有 END 的任务）。这不是拿日志判每条操作的状态，而是判工作集为空。负例 neg_journal_end_ignored 钉住。<br>3) **END 之后 append 返回 E_NOT_READY、重复 END 幂等返回 LV_OK**：接口未规定，协调者已确认（G56）。前者防「END 后条目静默逃过恢复」（§10.4 只看没 END 的任务）；后者按 S9.8「清理句柄是 armed 的」同精神，重复收尾不制造假故障。<br>4) **impact==0 的拒绝点**：协调者 D-017 写进 recovery.h 待定清单段（「0 表示未声明，一律拒绝 E_OUT_OF_SCOPE」），本包在 lv_unresolved_add / lv_unresolved_seed 实施；**append 不校验 impact**。理由：① 指定负例「seed 遇 impact==0 必须返回 E_OUT_OF_SCOPE 且不静默跳过」需要「append 收下、消费点拒绝」的真实路径才可构造，否则只能白盒绕 API；② 两层判的是两件事（validate 管可逆性处置边界规范，impact 完整性是 §9.7 消费条件）；③ 已与 B7-a 对齐（effect.c 的 validate 不校验 impact，头注释 L37 已写明消费点拒绝）。协调者已确认该分工。<br>5) **REC_PENDING 条目在恢复报告里记 warning**：本包自加的可观测面，规格未要求。理由：待定类别（不可查且非幂等）在恢复阶段需要留痕，而 lv_report 只有 warning 通道是「不改变三态」的；probe 仍照常调用（不因待定而跳过）。<br>6) **错误码语义**：参数错 E_INTERNAL / 明确越界 E_OUT_OF_SCOPE（沿用 B7-a 分离）；arena 额度耗尽（含待定清单容量满、条目/串分配失败）一律 E_ARENA_FULL（A1/A2 同口径）；回填未知 op_id E_STALE_HANDLE（I2 同族，接口未规定，协调者已确认 G55）。<br>7) **seed 失败时已注入条目保留**：arena 不可回滚，无法原子回退；语义是「fail-fast、不静默跳过」，调用方须整块 reset/destroy（与 constraint.c 的 arena 口径一致）。<br>8) **op_at 为 O(块数)**：块链按 64 条一块；观测路径 op_at 需走链，recover 自己顺链 O(n)。热路径（恢复）不受影响；任务日志通常远小于 10^4 条，未引入索引数组。<br>9) **待定清单容量上限 0xFFFFF**：沿用本仓 arena 表族口径（G27），规格未定义。<br>10) **等价尺度**（§9.11）：本包「恢复是只读」的主张所用尺度是「导出面的规范内容等价 + arena 用量不变」—— 即 lv_journal_count / lv_journal_has_end / lv_journal_op_at 指针与字符串内容 / lv_journal_effect_at 逐字段快照 / lv_arena_used 全部不变；不比较日志对象控制块的填充字节（const 读路径不写任何字节，无法也不必要以填充字节立判据）。 |

## A. 接口注释 ↔ 规格原文逐条核对（派单硬要求）

> 结论：**发现 2 处注释/接口暗示超出可实现面或空白、1 处口径差（已由 D-018 裁定）、2 处接口未规定而本包自定边界（协调者已确认 G55/G56）**；其余逐条一致。另承接协调者已登记的 G41/G42/G45。

| # | 接口注释 / 派单口径 | 规格原文位置与内容 | 结论 / 处置 |
|---:|---|---|---|
| 1 | recovery.h 头：「日志是索引，不是事实。日志只能缩小检查范围，不能作为判定依据。」 | §9.1 逐字（日志=执行摘要；实际状态=必须现场检查） | 一致；本包把它落成 probe 必填 + 逐条探测 + 只读三段结构 |
| 2 | 「lv_recover 必须调用方提供探测函数；为什么必须是回调…本层只做编排」 | §9.2 第 2 步「第 2 步是业务，必须抽成原子…恢复流程只负责编排」 | 一致 |
| 3 | 「恢复是只读 + 记账；不移动、不删除日志条目」 | §9.1 日志只追加可靠；§14.6 I-S2 日志只追加不自动删除 | 一致；判据见 neg_journal_readonly |
| 4 | 四态分派表（DONE/NOT_STARTED/HALF/UNKNOWN） | §9.2 第 3 步四种处置（已完成/未开始/执行一半/状态不明）+ §13.10 第 2 类假绿 | **原接口未规定四态→lv_report 三栏的映射**；已由裁定 D-018 定：DONE/NOT_STARTED→passes，HALF→failures，UNKNOWN→unknowns（本包按此实现，见负例 neg_journal_half_false_green） |
| 5 | 「lv_report 三态」+ 派单「checked==expected 必须成立」 | §13.0 投影规则 + §13.1 空结果 + §14.5 I-R1/I-R2 | 一致；本包使 checked==expected 成为结构性（逐条恰记一次），并显式拒绝 probe==NULL |
| 6 | 「追加 END 标记：有 END 的任务不需要恢复」+ D-016（LV_OK/expected=0/不调 probe） | §10.4「恢复定位精准 = 找没有 END 标记的任务」 | 一致（D-016）；与「日志不能判事实」的表面张力已裁定：END 判工作集边界，不判每条状态 |
| 7 | 「待定清单（唯一来源：不可查且非幂等）」+ lv_unresolved_seed 注释「只注入 policy==REC_PENDING」 | §9.5 决策表右下角是待定清单唯一来源；§9.6 内核职责=标记+移交 | 一致；结构载体 = seed 的 policy 过滤（负例 neg_journal_seed_source、变异 M9） |
| 8 | 「每条必须有 impact（外部处理时要知道影响了什么）」+ impact 0=未声明 | §9.7「impact 是关键…每个操作在执行前就要声明影响范围」 | 一致；0 哨兵为协调者 D-017 裁定，消费点拒绝（协调者已确认） |
| 9 | resolution 三值枚举（RES_UNKNOWN/ROLLED_BACK/COMMITTED） | §9.7 struct「status pending / resolution unknown；外部填写 rolled_back / committed / unknown」 | 一致；回填后条目生命周期未定义（G-B7B-3） |
| 10 | 「回填未知 op_id -> E_STALE_HANDLE」（派单口径；接口注释未写错误码） | §9.7 未规定错误码；§14.2 I2 精神（失效不崩溃） | **接口未规定**：本包取 E_STALE_HANDLE；lv_unresolved_result 无错误通道，未知 op 返回 RES__COUNT 哨兵（G-B7B-5，协调者已确认 G55） |
| 11 | 「lv_unresolved_add(u, op_id, impact)」 | §9.7 五字段（op_id/status/reason/impact/resolution） | **注释/规格字段数差**：status 恒 pending、reason 由 policy 派生，无独立字段 —— 已由协调者登记 G41 |
| 12 | 「日志条目携带 effect 声明」+ append 收 const lv_effect* | §9.4「未登记即视为不可逆，注册拒绝」/ I0「任何效果发生前其处置方式必已在内核登记」 | **接口未写明** append 是否拷贝/是否校验：本包实现为「整体快照 + 调用 lv_effect_validate 作为注册门」；与 B7-a 的 validate 契约（含 13130ee 新增 has_compensation 槽）对接，语义唯一不重写 |
| 13 | 「违规样例必须能真的失败」+ 负例 | §0.2 判据纪律 | 一致；10 个负例全部 exit 1（如期失败），匹配变异后再验 |
| 14 | 「恢复一次：对每条索引条目调 probe，不跳过、不假设」 | §9.1「日志只能缩小检查范围」；§9.2 第 2 步「对每一项 -> 检查实际状态」 | 一致；判据 probe 调用数==条目数（负例 neg_journal_log_as_fact） |
| 15 | 「reversible 不能声明，只能由试跑证据承载」 | §9.4 reversible 来源表 +「证明对象是内核登记表里的处置条目」 | 一致；但登记义务无载体 —— 协调者已登记 G45（接口无登记表参数） |
| 16 | 「日志可能不完整（崩溃时最后一条只写了一半）」 | §9.1 正文 + §10.7「不完整条目整体丢弃（当作未开始）」 | **接口是纯内存日志，无半条记录表示**：持久层职责，G42 已登记并接受为条目债；本层不发明截断语义 |
| 17 | 「每条日志自描述时间、序号、长度」 | §10.7 条目格式 [长度][物理时间][写入者序号][载荷][校验和] | **空白**：接口只有 op_id + effect，无时间/写入者序号/长度/校验和；§10.5 每写入者子文件也无载体 —— G-B7B-2（与 G42 区分：G42 是「半条记录」，本条是「条目元数据与多写入者合并」） |
| 18 | lv_journal_open(a, task_id) 的 task_id | §10.4 日志按任务组织（journal/tasks/task-001/…） | **空白**：task_id 无唯一性/格式约束；同一 task 建两个 journal 对象会双索引且本层无法检测 —— 调用方义务，G-B7B-7 |
| 19 | 「回填未知 op_id -> E_STALE_HANDLE」与 resolve 允许重填 | §9.7 只给 resolution 三值 | **接口未规定**：重复回填/冲突语义本包取「后写为准」（幂等且可修正）—— G-B7B-3 |
| 20 | 「六元组 kind/queryable/idempotent/impact/boundary/reversible」 | §9.4 六项逐字 | 一致（reversible 以 has_undo_proof/has_compensation 两处置槽承载，属 B7-a 契约；本包只快照保存） |

## B. 规则 → 单测 → 违规样例 → 变异 对照

| 规则（编号） | 规格/契约 | 单测（tests/unit/test_journal.c） | 必须失败样例 | 变异 |
|---|---|---|---|---|
| R1 journal 创建/身份/拷贝语义：NULL/空 task_id -> NULL；task_id 是 arena 拷贝 | 接口 + §10.4 | test_journal_open_validation | （入参边界，单测覆盖；无对应「检查」单列负例） | — |
| R2 append 快照与顺序：op_id/effect 拷贝、块链跨 64 条有序、非法入参不落条目 | 接口 + §9.1 | test_append_and_observers / test_append_many_chunks | —（结构性；由变异 M5/M6 覆盖异常方向） | M5/M6 |
| R3 append 注册门：非法效果声明一律不落（参数错 E_INTERNAL；R1/R2/R3 越界 E_OUT_OF_SCOPE，含 boundary x undo x comp 四类唯一违规） | I0 / §9.4 | test_append_registration_gate | 由 B7-a 负例覆盖 validate；本包侧为单测（跨包契约） | — |
| R4 END：标记不产生条目、幂等、END 后 append 拒绝且 count 不变 | §10.4 / I-S2 | test_end_semantics | neg_journal_append_after_end | M8 |
| R5 arena 耗尽原子性：失败不产生可见条目、不静默截断 | §7.7 / A1 口径 | test_arena_exhaustion_atomic | —（单测性质） | — |
| R6 无 probe 无法恢复：NULL probe/journal/rpt/arena 一律 E_INTERNAL，报告不得落 LEGAL | §9.1 / §13.1 | test_recover_requires_probe | neg_journal_no_probe | M1 |
| R7 每条索引恰探一次：调用数==条目数==expected==checked，顺序与 op_id 对应，user 原样传递 | §9.1 / §9.2 / I-R1 | test_recover_four_state_dispatch | neg_journal_log_as_fact / neg_journal_checked_mismatch | M5 / M6 |
| R8 四态分派：DONE/NOT_STARTED -> passes；**HALF -> failures（D-018）**；UNKNOWN -> unknowns；闭集外 -> unknowns + E_INTERNAL | §9.2 / §13.0 / §13.10 / D-018 | test_recover_four_state_dispatch / test_recover_half_is_failure / test_recover_illegal_probe_state | neg_journal_unknown_downgrade / **neg_journal_half_false_green** | M2 / **M10** |
| R9 三态投影：UNKNOWN 不得降格；全 DONE 必须 LEGAL；**5 HALF + 0 unknown 必须 PROBLEM（不得 LEGAL）**；expected=0 才允许空集 LEGAL | §13.0 / §13.1 / §13.10 / D-15 / D-018 | test_recover_four_state_dispatch / test_recover_half_is_failure / test_recover_zero_entry_and_end | neg_journal_unknown_downgrade / **neg_journal_half_false_green** / neg_journal_checked_mismatch | M2 / **M10** |
| R10 END 短路：LV_OK、expected=0、不调 probe | §10.4 / D-016 | test_recover_zero_entry_and_end | neg_journal_end_ignored | M7 |
| R11 恢复只读：count/END/op_id/effect/arena 用量不变，两次恢复读数相同 | §9.1 / I-S2 / §9.11 | test_recover_readonly / test_zero_alloc_observers | neg_journal_readonly | M4 |
| R12 REC_PENDING 留痕（warning）且仍照常探测 | §9.5 | test_recover_pending_warning | —（warning 不改变三态；由 R15 覆盖来源） | — |
| R13 待定创建/键唯一/容量：capacity 0 或 >0xFFFFF -> NULL；重复 op_id 拒绝；满 E_ARENA_FULL | 接口 + G27 口径 | test_unresolved_create_validation / test_unresolved_add_and_observers | —（单测边界） | — |
| R14 待定必填 impact：0=未声明 -> E_OUT_OF_SCOPE（add 与 seed 同码） | §9.7 + D-017 | test_unresolved_add_and_observers / test_pending_rejects_missing_impact | neg_journal_pending_no_impact | M3 |
| R15 待定来源唯一：seed 只注入 REC_PENDING，按 effect.impact 透传，遇错立即返回不静默跳过 | §9.5 / §9.1 / §9.6 | test_pending_only_from_recovery_pending / test_pending_rejects_missing_impact | neg_journal_seed_source / neg_journal_pending_no_impact | M9 / M3 |
| R16 resolution：三值闭集、未知 op_id 回填 E_STALE_HANDLE、查询未知 RES__COUNT 哨兵、允许重填 | §9.7 | test_unresolved_resolve_semantics | —（单测边界） | — |
| R17 名称表闭集：四态名稳定、闭集外/OP_STATE__COUNT -> INVALID_OP_STATE（非 NULL、不冒名） | §13.0 同精神 | test_op_state_names | —（单测闭集性） | — |
| R18 零分配：观测/恢复/回填路径 arena 用量不变 | §7.7 | test_zero_alloc_observers | neg_journal_readonly（arena 用量断言） | —（见注 1） |

注 1：R2/R3/R5/R13/R16/R18 属结构性/边界性性质，无法用「删一条检查」表达成有价值的单点变异（删错会让实现崩溃或行为完全失效）；它们由单测性质断言 + 相关负例断言覆盖。10 组变异覆盖的是 10 条可删除的关键检查。

## C. 变异测试（判别力）

单点变异（临时目录 build/b7b-mut 重编，仓库源码已还原；journal.c sha256 变异前后均为 47984F7DAF081690B945B428A3D7F0401D488D7F3E84AB363CA742B2B04780DC）：

| 变异 | 删除/改掉的关键检查 | 单测结果 | 配对负例（0 = 违规被观察到） | 对照负例（必须仍非 0） |
|---|---|---|---|---|
| M1 | 无 probe 时把报告写成 expected=0（假绿读数） | 4 failed / 790 | neg_journal_no_probe exit=0 | neg_journal_unknown_downgrade exit=1 |
| M2 | OP_UNKNOWN 改写为 lv_report_fail（降格为失败） | 8 failed | neg_journal_unknown_downgrade exit=0 | neg_journal_no_probe exit=1 |
| M3 | 删除 impact==0 的拒绝（缺 impact 被接受） | 17 failed | neg_journal_pending_no_impact exit=0 | neg_journal_readonly exit=1 |
| M4 | 恢复时调 lv_journal_end 改写日志（违反只读） | 11 failed | neg_journal_readonly exit=0 | neg_journal_pending_no_impact exit=1 |
| M5 | 漏记 NOT_STARTED 条目（checked 漂移仍可能 LEGAL） | 15 failed | neg_journal_checked_mismatch exit=0 | neg_journal_end_ignored exit=1 |
| M6 | 不调 probe，日志里有记录即记 DONE（日志即事实） | 26 failed | neg_journal_log_as_fact exit=0 | neg_journal_append_after_end exit=1 |
| M7 | 删除 END 短路（已完成任务仍被恢复） | 4 failed | neg_journal_end_ignored exit=0 | neg_journal_log_as_fact exit=1 |
| M8 | END 之后仍接受 append | 2 failed | neg_journal_append_after_end exit=0 | neg_journal_end_ignored exit=1 |
| M9 | seed 不按 REC_PENDING 过滤（来源不唯一） | 7 failed | neg_journal_seed_source exit=0 | neg_journal_append_after_end exit=1 |
| **M10** | **HALF 改记 passes（D-018 前的行为：5 HALF + 0 unknown 投影 LEGAL）** | **6 failed** | **neg_journal_half_false_green exit=0** | neg_journal_no_probe exit=1 |

判读：10/10 变异均出现「对应单测变红 + 配对负例 exit 0（违规被观察到）」，且每组的对照负例保持 exit 1 —— 失败是定向的，不是把实现整体搞坏。原始结果文件：%TEMP%/b7b-mutation-result2.txt。
（M6 的第一次对照选 neg_journal_checked_mismatch 也被同一变异触发（它同样检查 probe 调用数），已换成与恢复路径无关的 neg_journal_append_after_end；这条记录保留，说明对照必须挑「不共享该检查」的负例。M10 的对照选 neg_journal_no_probe —— 它不涉及 HALF。）

## D. 共享文件缺陷上报（构建锁 —— 已由协调者修复，记录保留作为历史证据）

**这不是本包的实现缺陷，而是 Makefile / scripts/build-lock.sh 的缺陷；B7-b 在两个并发全量运行相撞时实测到。协调者已按上报修复，本节保留缺陷描述与验证证据。**

| # | 缺陷（修复前） | 最小证据 | 后果 |
|---:|---|---|---|
| A | Makefile 入口目标是 $(LOCK_SH) acquire $$：make 把 $$ 展开成字面 $，recipe shell 收到 $，脚本把 $ 写进 .buildlock/pid | 修复前 mingw32-make -n test 输出行为 sh scripts/build-lock.sh acquire $; （仓库根 .buildlock/pid 内容为 $，2 字节：$ + 换行） | owner pid 永远不是活进程；「死则接管」判据无效 |
| B | build-lock.sh 的接管判据只处理「非空 owner 且 kill -0 失败」：$ 在本机 MSYS sh 下 kill -0 返回 0（被当成存活），空 pid 文件则因 [ -n "$owner" ] 为假而直接跳过接管 | 隔离探针（%TEMP%/lockprobe 用脚本副本+伪造 pid，不碰仓库）：pid 内容 $ -> [lock] waiting -> LOCK_SECS=3 后 timeout exit 1；pid 为空 -> 同样 timeout；两者都应「判陈旧并接管」 | 任何被中断/被 kill 的构建留下的锁会阻塞**所有**入口目标 LOCK_SECS（默认 180s）后失败；并发构建不互斥（两个 clean 互删 build/） |
| C | 观察到的并发破坏实例 | B7-a 的日志：两方 clean test 相撞，adversarial 阶段 build/liblvmps.a 被对方 clean 删除 -> MAKE_EXIT=2；B7-b 的第一次全量运行同样在锁等待中被中止 | 全量运行必须在**独占窗口**；本包 D-018 前的证据是独占窗口 05:41:33~05:43:30 得到的 |

**修复与验证（2026-12-09 05:58 复核）**：

| 项 | 协调者修复 | 本包复核证据 |
|---|---|---|
| 缺陷 A | commit a3d33be：Makefile 的 acquire 参数改为 $$$$ | mingw32-make -n test 现输出 sh scripts/build-lock.sh acquire $$;（shell 展开为真实 PID） |
| 缺陷 B | commit a9d66ac：build-lock.sh 对空/非数字 owner 直接判陈旧接管（case ''|*[!0-9]*) -> rm -rf -> continue） | 脚本 L25-33 已含该分支；构建期间 .buildlock/pid 实测为数字（[437]，非 $） |
| 稳定性 | — | D-018 最终运行（05:56:29~05:58:31）485 行日志中 [lock] 等待行 = 0，结束后 LOCK_FREE；FINAL_EXIT=0 |

建议（已采纳）：Makefile 传 $$$$（或脚本用 $PPID）；接管判据把「空/非数字 owner」「kill 判活失败」都归为陈旧；构建被 kill 后能自愈。已同时告知 B7-a，其报告引用本上报。

## E. 错误码发射点（建议协调者登记进 audit/error-code-registry.md）

本包**不新增错误码**，只新增既有闭集码的发射点：

| 码 | 值 | 发射点（src/kernel/journal.c） | 判据 |
|---|---:|---|---|
| LV_OK | 0 | 全部正常路径；含 END 日志的 recover（D-016） | — |
| E_INTERNAL | 255 | lv_recover（NULL a/j/probe/rpt；probe 返回闭集外造型；块链与 count 不一致）；lv_journal_append（NULL/空 op_id、闭集外 kind/boundary 经 validate）；lv_journal_end（NULL）；lv_unresolved_add（NULL/空 op_id、重复 op_id）；lv_unresolved_resolve（NULL/空 op_id、闭集外 resolution）；lv_unresolved_seed（NULL 参数、policy 不可解释） | 非法入参/内部损坏/闭集外造型 |
| E_ARENA_FULL | 51 | lv_journal_append（块或串分配失败）；lv_unresolved_add（清单容量满或串分配失败）；create 系列 arena 不足 -> NULL | arena 额度耗尽（A1/A2 同口径） |
| E_NOT_READY | 30 | lv_journal_append（END 之后追加） | 任务已封存（I-S2/§10.4；G56 已确认） |
| E_OUT_OF_SCOPE | 20 | lv_journal_append（透传 lv_effect_validate 的 R1/R2/R3 越界）；lv_unresolved_add / lv_unresolved_seed（impact==0 未声明） | 明确越界（声明与 boundary 不匹配 / 缺 impact） |
| E_STALE_HANDLE | 10 | lv_unresolved_resolve（回填不存在的 op_id） | 句柄失效同族（I2；G55 已确认） |

未发射的既有码（E_TYPE_MISMATCH / E_OWNER_MISMATCH / E_UNJUDGED / E_CONSTRAINT_CHANGED / E_LEASE_EXPIRED / E_DRAINING / E_DESTROYED / E_POOL_GONE / E_POOL_EPOCH / E_POOL_FULL / E_NOT_POOLABLE / E_DEPTH_EXCEEDED）：本层语义不使用，未发射（符合 §14.7「未发射的码不加」，由协调者按批次核对）。

## F. 规格缺口建议（建议协调者登记进 audit/spec-gaps.md）

| 编号（建议） | 位置 | 缺口 | 本实现当前处理 |
|---|---|---|---|
| G-B7B-1 | §9.2 四态 + §13.1 报告三栏 + lv_recover 注释 | 四态→lv_report（passes/failures/unknowns）的映射未规定 | **已由裁定 D-018 关闭**：HALF 记 failures（理由：HALF=还有收尾工作没做，不是通过；否则 5 HALF+0 unknown 投影 LEGAL 是 §13.10 第 2 类假绿） |
| G-B7B-2 | §10.5 / §10.7 | 日志条目缺时间戳/写入者序号/长度/校验和载体；「每写入者子文件 + 合并」无接口 | 本层纯内存单写入者索引；持久层职责，G42 已登记「半条记录」，本条补「条目元数据/多写入者」（协调者登记为条目债） |
| G-B7B-3 | §9.7 | resolution 回填后条目是否出列、重复回填/冲突语义未定义 | 保留条目、后写为准（幂等可修正） |
| G-B7B-4 | lv_unresolved_seed + §9.6 | seed 失败时的原子性未定义（arena 不可回滚） | fail-fast，已注入条目保留；调用方 reset/destroy |
| G-B7B-5 | lv_unresolved_result | 查询接口无错误通道；未知 op_id 的返回未规定 | 返回闭集外哨兵 RES__COUNT（不冒充 RES_UNKNOWN）；协调者确认 G55 |
| G-B7B-6 | lv_journal_end / lv_journal_append | 重复 END 幂等、END 之后 append 是否拒绝未定义 | 幂等 LV_OK；append 返回 E_NOT_READY（防静默逃过恢复）；协调者确认 G56 |
| G-B7B-7 | lv_journal_open | task_id 无唯一性/格式约束；同一 task 双 journal 无法检测 | 调用方义务；本层不发明格式 |
| G-B7B-8 | lv_unresolved_create | 容量上限无规格依据 | 沿用 0xFFFFF（G27 口径） |
| G41 | §9.7（协调者已登记） | 规格五字段（op_id/status/reason/impact/resolution）vs 接口三字段 | status 恒 pending、reason 由 effect.policy 派生，无独立字段 |
| G42 | §9.1 / §10.7（协调者已登记并接受为条目债） | 纯内存日志无「不完整条目」表示 | 持久层职责，本层不发明 |
| G45 | §9.4 / lv_effect_validate（协调者已登记） | validate 无登记表参数，无法校验「未登记即视为不可逆」义务 | 只校验结构自洽；登记义务由集成层承担 |

## 裁定记录（协调者裁决后本包的同步）

| 裁决 | 内容 | 本包同步 |
|---|---|---|
| **D-018（推翻本包初版选择）** | OP_HALF 记 failures，不记 passes。理由：HALF 表示「还有收尾工作没做」，而「还有工作没做」不是通过；否则 5 条 HALF、零 unknown 会投影 LEGAL —— LEGAL 含义是「恢复完成」，实际却有 5 个半成品，是 §13.10 第 2 类假绿（把非空当空） | journal.c 的 recover switch：OP_HALF 独立 case -> lv_report_fail（含理由注释）；recovery.h 注释同步（协调者写入）；test_recover_four_state_dispatch 期望改为 passes=2/failures=1/unknowns=1/投影 PROBLEM；新增 test_recover_half_is_failure（5 HALF -> failures=5、passes=0、PROBLEM；对照组全 DONE -> LEGAL）；新增负例 neg_journal_half_false_green；新增变异 M10 |
| G56 确认 | END 后 append 拒绝 E_NOT_READY、重复 END 幂等 LV_OK | 原实现不变，从「未完成/待裁决」移入已确认边界（见降级说明 3） |
| D-017 确认 | impact 只在待定清单消费点拒绝，append 不校验（与 B7-a 对齐） | 原实现不变（见降级说明 4） |
| G55 确认 | resolve 未知 op 用 E_STALE_HANDLE、result 未知用 RES__COUNT 哨兵 | 原实现不变（见未完成 6 / 降级说明 6） |
| 锁缺陷受理 | Makefile $$$$ + 空/非数字 owner 判陈旧 | 修复后复核：见 D 节 |

## G. 本设计会破坏的三种情况

| # | 情况 | 破坏机制 | 本设计的边界 / 为什么 |
|---:|---|---|---|
| 1 | **调用方拿到「有问题」后无条目身份，只能盲续或盲撤** | D-018 后 HALF 记 failures，报告能正确给出「恢复未完成」的三态结论；但 lv_report 只有 passes/failures/unknowns 三个**计数**，没有 per-item 输出 —— 调用方不知道哪些 op_id 是半成品。若把「非 LEGAL」按 §9.6 B 的「记录不一致，继续流程」直接套到 HALF 上（B 只适用于待定类 REC_PENDING，不适用于 HALF），后续效果会叠在未收尾的半成品上；若对整栈盲目回滚，又会撤掉 OP_DONE 的效果。 | 界：收尾策略与「半成品定位」属 B7 收尾层（§9.12 finalize）；journal + probe 仍在，收尾层可以再扫一遍定位（本层不删除日志正是为此）。接口没有 per-item 输出通道是接口层限制（G-B7B-1 已由 D-018 关闭记账口径，但「定位」问题仍存在）。 |
| 2 | **END 被提前写/被伪造，或 END 与效果的落盘顺序不一致** | has_end 短路让整条任务跳过恢复（D-016/§10.4）。若上游在效果真正完成前写 END（或持久层把 END 先于效果落盘，而效果缓冲丢失），恢复就会静默跳过本应恢复的操作 —— 日志里明明有「可能未完成」的条目，却因为 END 一条记录不被看。 | 界：END 的可靠性由持久层保证（§9.1 日志只追加可靠；§10.4 用 END 定位是规格明文）；本层只能信任 END 标记，无法验证它与效果的真实完成顺序。G42（持久层半条记录，已登记为条目债）与 G-B7B-2（条目元数据，已登记为条目债）是这条的补丁位置。 |
| 3 | **待定清单的 impact 只是不透明 uint32 id，跨编号方案混用 / arena 生命周期越界** | impact 的取值域与编码规格未定义（0 已被裁定为「未声明」哨兵）；若不同提供者用不同编号方案，外部处理者按 impact 去补偿会指向错误资源 —— 本层只保证「必填 + 原样透传」，不解释含义。另一面：journal/unresolved 的所有内部指针指向调用方 arena，若调用方在日志仍被读取时 reset/destroy arena，索引条目立即成为悬垂指针，恢复会读到垃圾（本层没有代际/所有权校验可用）。 | 界：impact 语义属外部（规格未定义编码，G-B7B-3 附近）；arena 生命周期是 A1 一系的调用方义务，本层无法检测。恢复流程的推荐用法是「同一 arena 内先 open+append，再 recover+seed，最后整块释放」。 |

## 负例哈希清单（源文件冻结时刻采集，SHA256；时间戳逐行给出）

| 文件 | 字节 | 时间戳 | sha256 |
|---|---:|---|---|
| tests/negative/neg_journal_append_after_end.c | 2418 | 05:32:15 | 75E2687F27994532D901E5186808192697BC06FA57C62E5EC93146A6046F42CD |
| tests/negative/neg_journal_checked_mismatch.c | 4853 | 05:32:15 | 86E3C159157C334FBD95C43800447AC9A37DB333242725110D1BE279140EA56E |
| tests/negative/neg_journal_end_ignored.c | 2909 | 05:32:15 | 3E247AF2D1F573CD3B1921DB12035364E2344616C40CB825B530DDEAA60EE487 |
| tests/negative/neg_journal_half_false_green.c | 4446 | 05:55:10 | 9D49EDEFA2F3045430EB65DE2072B200CDAA2E9286B6B35D60DE9EEDBB718FEC |
| tests/negative/neg_journal_log_as_fact.c | 6257 | 05:32:15 | 8D4AEB539CB85C6F77D6FFA6A62A79213A5828B9E3307CE92612B754F15C0C0E |
| tests/negative/neg_journal_no_probe.c | 2744 | 05:32:14 | 91E17DB119441BDA27ED12041D0D757FC9D8D4B82F37B69E41CE70DF0B0044D4 |
| tests/negative/neg_journal_pending_no_impact.c | 4490 | 05:32:15 | 2D520275D45B4B10849A51221F1104851136A93E1D1F1239544E7F6A3D5470E8 |
| tests/negative/neg_journal_readonly.c | 5299 | 05:32:15 | BDA5E0BE1F8C748101565A7DE4790AE8F1A0DDBD36F4FA33547040692D4CC183 |
| tests/negative/neg_journal_seed_source.c | 4466 | 05:32:15 | A8FE34A3F440B6072F96569DB56C31F0DDB6623E9238285B51335252E59F1FA6 |
| tests/negative/neg_journal_unknown_downgrade.c | 3933 | 05:32:14 | 104E1B033B0092DDC92F6189A1E8C9F829B420A1B5B8C69505E720D41A0E6EF0 |

## 接口覆盖（recovery.h 中本包负责的 18 个函数 + 1 个内部符号）

| 函数 | 单测（tests/unit/test_journal.c） | 必须失败样例 |
|---|---|---|
| lv_journal_open | test_journal_open_validation | （NULL/空/arena 边界；单测） |
| lv_journal_append | test_append_and_observers / test_append_registration_gate / test_append_many_chunks / test_arena_exhaustion_atomic | neg_journal_append_after_end / neg_journal_log_as_fact |
| lv_journal_end | test_end_semantics | neg_journal_append_after_end / neg_journal_end_ignored |
| lv_journal_has_end / lv_journal_count / lv_journal_op_at | test_append_and_observers / test_end_semantics / test_recover_readonly | neg_journal_readonly |
| lv_journal_effect_at | test_append_and_observers / test_recover_readonly | neg_journal_log_as_fact |
| lv_recover | test_recover_requires_probe / test_recover_zero_entry_and_end / test_recover_four_state_dispatch / **test_recover_half_is_failure** / test_recover_illegal_probe_state / test_recover_pending_warning / test_recover_readonly | 10 个负例中 7 个直接钉它（no_probe / unknown_downgrade / readonly / checked_mismatch / log_as_fact / half_false_green / end_ignored） |
| lv_unresolved_create | test_unresolved_create_validation | （边界；单测） |
| lv_unresolved_add | test_unresolved_add_and_observers / test_pending_rejects_missing_impact | neg_journal_pending_no_impact |
| lv_unresolved_seed | test_pending_only_from_recovery_pending / test_pending_rejects_missing_impact | neg_journal_seed_source / neg_journal_pending_no_impact |
| lv_unresolved_count / op_at / impact_at | test_unresolved_add_and_observers / test_zero_alloc_observers | neg_journal_readonly（零分配断言） |
| lv_unresolved_resolve / result | test_unresolved_resolve_semantics | （边界语义；单测） |
| lv_op_state_name | test_op_state_names | （名称闭集性；单测） |
| lv_journal_task_id（内部符号，测试 extern 使用，非 ABI） | test_journal_open_validation / test_recover_readonly / test_zero_alloc_observers | （诊断面） |

单元测试共 **790 条断言**（test_journal: 790 checks, 0 failed）。

## 协作与集成窗口记录

| 项 | 值 |
|---|---|
| 本包源码冻结时刻 | **2026-12-09 05:55**（D-018 同步后：journal.c 05:53:39 / test_journal.c 05:54:59 / neg_journal_half_false_green.c 05:55:10；之后只写 audit/report-B7b.md，不触发构建） |
| D-018 同步 | 协调者 commit a9d66ac 改 recovery.h 注释（四态->三栏映射）；本包改 journal.c 的 HALF case（passes -> failures）、单测期望、新增负例与变异 M10；语义与 B7-a 无关 |
| B7-b 最终全量窗口 | 独占 2026-12-09 05:56:29~05:58:31，FINAL_EXIT=0，末行 [all tests passed]；构建锁修复后日志中 [lock] 等待行 = 0，结束后 LOCK_FREE（D-018 前的 05:41 窗口与并发相撞属已修复的锁缺陷，不归因于任何一方的代码） |
| B7-a 交叉基线 | j-effect 的独占窗口 2026-12-09 05:46:10~05:48:05 绿（含 test_journal 772 checks —— 那是 D-018 前版本）。D-018 只改本包文件，B7-a 侧无需重跑；本包 05:56 窗口是最终树的自证基线 |
| 证据留存 | %TEMP%/b7b-final-4.log（485 行全量日志）、%TEMP%/b7b-final-4.exit（FINAL_EXIT=0）、%TEMP%/b7b-mutation-result2.txt（10 组变异结果）、%TEMP%/lockprobe/（锁缺陷隔离探针，修复前）。D-018 前的证据为 b7b-final-3.log / b7b-mutation-result.txt（保留作历史） |

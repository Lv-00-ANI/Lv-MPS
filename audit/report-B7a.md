# report-B7a 效果声明 + 2x2 决策表 + 四栏撤销报告

| 字段 | 值 |
|---|---|
| `package` | **B7-a：效果声明 + 决策表 + 四栏报告**。实现 `src/kernel/recovery.h` 中效果/策略/四栏报告部分共 10 个函数符号：`lv_effect_policy` / `lv_effect_validate` / `lv_rollback_report_init` / `lv_rollback_undone` / `lv_rollback_skipped` / `lv_rollback_refused` / `lv_rollback_residual` / `lv_rollback_verdict` / `lv_eff_kind_name` / `lv_recovery_policy_name`。R1-R3 边界规范（**双处置槽**：界内=必须有 undo 证据且禁补偿；界外=必须有补偿且禁 undo 证据）、2x2 四格穷尽（四策略两两不等、待定唯一来源）、四栏判定按规格 §9.4 / §9.5 / §9.8 落地。日志 / 恢复编排 / 待定清单（B7-b）未实现（非本包写区）。 |
| `论域版本` | `DOMAIN-1`（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；引用 `audit/domain-registry.md` 的四构造二关系与 §14.7 错误码闭集；未新增论域外类型；未改任何共享文件） |
| `可写文件` | 17 个代码/测试文件 + 本报告（共 18 个），逐个（行数 / 字节，2026-12-09 05:46 实测）：<br>1. `src/kernel/effect.c`（新建→按 13130ee 双槽重写，205 行 / 10205 B）<br>2. `tests/unit/test_effect.c`（新建→按 13130ee 重算维度，568 行 / 24062 B，954 checks）<br>3. `tests/negative/neg_effect_r1_out_boundary_undo.c`（38 行 / 1684 B）<br>4. `tests/negative/neg_effect_r2_out_boundary_impact.c`（42 行 / 1832 B）<br>5. `tests/negative/neg_effect_r3_in_boundary_no_proof.c`（38 行 / 1673 B）<br>6. `tests/negative/neg_effect_in_boundary_compensation.c`（新建，40 行 / 1732 B；界内禁补偿）<br>7. `tests/negative/neg_effect_out_boundary_no_compensation.c`（新建，39 行 / 1671 B；R2 正向义务）<br>8. `tests/negative/neg_effect_closed_set_accept.c`（51 行 / 2416 B）<br>9. `tests/negative/neg_effect_invalid_as_scope.c`（43 行 / 1834 B）<br>10. `tests/negative/neg_effect_table_downgrade.c`（48 行 / 2097 B）<br>11. `tests/negative/neg_effect_pending_not_unique.c`（60 行 / 2315 B）<br>12. `tests/negative/neg_effect_policy_null_any.c`（26 行 / 1232 B）<br>13. `tests/negative/neg_effect_rollback_residual_legal.c`（23 行 / 810 B）<br>14. `tests/negative/neg_effect_rollback_skipped_legal.c`（28 行 / 1203 B）<br>15. `tests/negative/neg_effect_rollback_refused_legal.c`（28 行 / 1042 B）<br>16. `tests/negative/neg_effect_rollback_undone_problem.c`（26 行 / 1079 B）<br>17. `tests/negative/neg_effect_rollback_null_downgrade.c`（21 行 / 881 B）<br>另 `audit/report-B7a.md`（新建，本文件）。**未改动**：Makefile、scripts/、src/lv_mps.h、src/manifest.h、src/kernel/internal.h、src/kernel/recovery.h 及全部 `src/**/*.h`（`recovery.h` 的两次修订均由协调者提交，见 13130ee）。 |
| `命令` | 1. `cd C:/Users/xingg/Desktop/lv-MPS`<br>2. **最终判据（独占窗口）**：`RUN_START=2026-12-09 05:46:10` → `mingw32-make clean test` → `RUN_END=2026-12-09 05:48:05`，`MAKE_EXIT=0`<br>3. 隔离单测（不依赖任何其它包的在途文件）：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_effect.c src/kernel/effect.c -o %TEMP%\b7a-v2\test_effect.exe` → exit 0（954 checks, 0 failed）<br>4. 15 个负例逐个隔离编译/运行（同 3 的 CFLAGS）：全部 exit 1<br>5. 变异测试（16 组；变异体全部在 `%TEMP%\b7a-mut2\`，未落仓库）：`cc <同3 CFLAGS> tests/unit/test_effect.c %TEMP%\b7a-mut2\M<k>.c -o ...`（单测必须红）；`cc <同3 CFLAGS> tests/negative/neg_effect_<目标>.c %TEMP%\b7a-mut2\M<k>.c -o ...`（目标负例必须 exit 0 = 检出）；`cc <同3 CFLAGS> tests/negative/neg_effect_<对照>.c ...`（对照负例必须 exit 1 = 仍绿）<br>6. `nm -u build/kernel/effect.o`（0 行 = 零未定义符号）<br>7. `git status --porcelain`（清点改动）<br>**窗口说明（重要）**：Makefile 的构建锁存在共享文件缺陷（`$$ `被展开成字面 `$`，锁文件记录 pid 为 `$`，陈旧检测把活着的持有者当死锁抢占，锁实际不互斥；已由 B7-b 以最小复现上报至 `audit/report-B7b.md`「共享文件缺陷上报」，本包未改 Makefile/scripts）。因此最终全量运行必须在独占窗口执行；本报告记录的 05:46:10–05:48:05 窗口内无其它 make/cc 进程。此前 05:41 的一次并发运行（与被中断的 B7-b 运行重叠）在 adversarial 阶段因对方 `clean` 删除 `build/` 而 exit 2——所有单测当时已全绿（test_effect 954 / test_journal 772），失败纯属锁缺陷的并发破坏，不计入本包判据。 |
| `退出码` | `0`（最终独占窗口的 `mingw32-make clean test`；隔离单测 exit 0；15 个负例全部如期 exit 1；变异套件收尾 16/16 检出） |
| `产物证据` | 最终运行（05:46:10–05:48:05，独占窗口）：16 个 `[unit]` / 139 个 `[negative]` / 18 个 `[adversarial]` 全部执行；`unit test_effect: 954 checks, 0 failed`；139 个负例全部 `OK: failed as expected`（本包 15 个在内）；末行 `[all tests passed]`，`MAKE_EXIT=0`。<br>产物时间戳：`build/kernel/effect.o` 7322 B @ 2026-12-09 05:46:11；`build/liblvmps.a` 641642 B @ 05:46:15；`build/test_effect.exe` 323701 B @ 05:46:22；15 个 `build/neg_effect_*.exe` 同批（最新 05:47:09）。<br>`nm -u build/kernel/effect.o` = **空**（无 malloc / free / memcpy / 任何 libc 依赖；热路径零分配的结构证据）。<br>`nm --defined-only` 恰为本包 10 个函数符号（未定义 `lv_op_state_name` / `lv_journal_*` / `lv_unresolved_*`，与 B7-b 无撞名、无越界定义）。<br>变异测试：**16/16 检出**，对照组负例全部仍 exit 1（明细见下方表）。<br>提交状态：`effect.c`、本包测试与本报告早期版本已随协调者提交 `13130ee`；其后按 13130ee 的双槽接口重写了 `effect.c` / `test_effect.c` / 7 个负例并新增 2 个负例、重修本报告——这些为工作区未提交修改（待协调者提交）。 |
| `不变量覆盖` | **§9.4 R1/R2/R3（双处置槽）**：载体 = `lv_effect_validate`；判法 = 5 kind × 2 boundary × 2 undo × 2 comp × 4 impact = **160 组穷举**（合法 ⇔ 界内 `undo && !comp`，界外 `!undo && comp`），另有 `test_validate_two_new_rules` 具名钉住两条新规则；负例 `neg_effect_r1_out_boundary_undo` / `neg_effect_r2_out_boundary_impact` / `neg_effect_r3_in_boundary_no_proof` / `neg_effect_in_boundary_compensation` / `neg_effect_out_boundary_no_compensation`（每条都构造成「唯一违规」，避免用一个错误码掩盖另一个）。<br>**§9.5 决策表**：载体 = `lv_effect_policy` 的四出口；判法 = 逐格钉死 + 四策略两两不等（`policies_pairwise_distinct`）+ 只依赖 queryable/idempotent 两列（5 × 2 boundary × 2 undo × 2 comp × 4 impact × 2 q × 2 idem = **640 组穷举**）+ 待定唯一来源（pending 计数恒为 1）；负例 `neg_effect_table_downgrade` / `neg_effect_pending_not_unique`。<br>**§9.8 四栏报告**：载体 = 四栏结构体四入口 + `lv_rollback_verdict`；判法 = 四栏独立计数、不设总数（结构体无 total 字段）、判定等价关系 81 组穷举（`LEGAL ⇔ residual==0 且 skipped==0 且 refused==0`，undone 不参与），含「skipped>0 且 residual==0 必须 PROBLEM」「refused>0 且 residual==0 必须 PROBLEM」两条钉住用例；负例 residual / skipped / refused / undone / NULL 共 5 条。<br>**§13.0 三态不降格**：载体 = policy 的闭集外哨兵与 verdict 的 UNDECIDABLE 出口；负例 `neg_effect_policy_null_any` / `neg_effect_rollback_null_downgrade`。<br>**§14.7 码分离**：载体 = `E_INTERNAL`（参数非法）与 `E_OUT_OF_SCOPE`（明确越界）分开发射；判法 = 单测断言两码不等、且「非法枚举 + 越界处置」返回参数码（参数先于语义）；负例 `neg_effect_invalid_as_scope`。<br>**I0（§14.2）部分覆盖**：effect 注册门能校验「界内必须有 undo 证据且禁补偿 / 界外必须有补偿且禁 undo」，但无法校验「处置条目已在内核登记表」与「补偿动作可执行」（接口只有两个自述 bool、无登记表/回调参数，G45）；I-S2（日志只追加）不属本包。 |
| `违规样例` | **15 个必失败样例，全部实测「隔离运行 exit 1 / 全量 `OK: failed as expected`」；且每个都在对应变异体下被检出（exit 0）**：<br>1. `neg_effect_r1_out_boundary_undo.c` 主张「界外 + undo 证据被接受」（R1/R2；补偿已置 true，隔离出 undo 违规）；<br>2. `neg_effect_r2_out_boundary_impact.c` 主张「换一个 impact 后界外 + 证据被接受」（impact 不得影响边界结论）；<br>3. `neg_effect_r3_in_boundary_no_proof.c` 主张「界内无证据被接受」（R3；无补偿，隔离出缺证据）；<br>4. `neg_effect_in_boundary_compensation.c` 主张「界内同时给补偿被接受」（界内不得混用补偿）；<br>5. `neg_effect_out_boundary_no_compensation.c` 主张「界外既无 undo 也无补偿被接受」（R2 正向义务）；<br>6. `neg_effect_closed_set_accept.c` 主张「闭集外 kind/boundary 被接受」；<br>7. `neg_effect_invalid_as_scope.c` 主张「参数非法被报成 E_OUT_OF_SCOPE」（码分离）；<br>8. `neg_effect_table_downgrade.c` 主张「非任意处理的格子被降格成 REC_ANY」（决策表）；<br>9. `neg_effect_pending_not_unique.c` 主张「REC_PENDING 不是右下角唯一」（覆盖四格）；<br>10. `neg_effect_policy_null_any.c` 主张「NULL 效果返回四策略之一」（无法判定不降格）；<br>11. `neg_effect_rollback_residual_legal.c` 主张「residual>0 判 LEGAL」；<br>12. `neg_effect_rollback_skipped_legal.c` 主张「skipped>0 且 residual==0 判 LEGAL」（派单钉住）；<br>13. `neg_effect_rollback_refused_legal.c` 主张「refused>0 且 residual==0 判 LEGAL」；<br>14. `neg_effect_rollback_undone_problem.c` 主张「只有 undone 非零却判 PROBLEM」（过严也是违规：能确定合法时必须确定）；<br>15. `neg_effect_rollback_null_downgrade.c` 主张「NULL 报告判 LEGAL 或 PROBLEM」（§13.0 不降格）。 |
| `未完成` | 1. **B7-b（日志 / 恢复编排 / 待定清单）未实现**：按派单不属于本包写区；`lv_journal_*` / `lv_recover` / `lv_unresolved_*` / `lv_op_state_name` 全部未定义（`nm` 已证）。<br>2. **独立证伪（`tests/adversarial/adv_*`）不在本包写区**（k-verify 职责）：本包只交付单测 + 负例 + 变异证据，供证伪者独立攻击；本报告不声称「主张成立」，只声称「搜索范围内未找到反例」。<br>3. **§9.6 的两种待定处置配置（B 标记跳过 / A 移交外部）在本层无载体**（已由协调者登记 G47）：属待定清单与编排（B7-b），本包只提供 REC_PENDING 这一唯一来源判定。<br>4. **impact==0 的两层口径已与 B7-b 定案**：D-017 的「0 = 未声明」落在待定清单**消费点**（`lv_unresolved_add` / `lv_unresolved_seed`），不在 `lv_effect_validate`（效果**登记点**）。协调者已在 `recovery.h` 的 impact 注释写明「0 = 未声明，消费点拒绝」，与定案一致；validate 因此不校验 impact（见降级 D-6）。<br>5. **四栏计数不做防回绕/饱和**：uint32 自增（与 `report.c` 同口径）；2^32 次调用才回绕，规格未规定，加饱和属于投射增义。<br>6. **判定无「预期基数」入口**：§9.8 明文「不设总数」，故四栏全零无法区分「本就不需要撤」与「撤销路径根本没执行」（§13.10 第 2 类假绿的面；已由协调者登记 G49）；规格显式选择，本层不得自行加总数（见「破坏情况 ③」）。<br>7. **两个处置槽都只是自述布尔**：`has_undo_proof` / `has_compensation` 由调用方填写，validate 无登记表、无补偿回调可验（G45）；「补偿动作可执行」与「逆动作可执行」在本层都没有载体（见「破坏情况 ①」）。<br>8. **构建锁共享文件缺陷（非本包代码，已由 B7-b 上报）**：使全量运行需要独占窗口，见「命令」行；本报告已记录窗口起止，未改 Makefile/scripts。<br>**接口内**：本包 10 个函数全部实现，无占位、无 TODO、无桩；`nm -u` 为空。 |
| `降级说明` | **D-1（policy(NULL) → REC__COUNT 哨兵）**：接口的策略枚举没有 UNDECIDABLE 取值。返回四策略之一会把「判不了」压成确定结论；故返回闭集外哨兵 `REC__COUNT`（与 `handover.c` 非法对象返回 `HO_PHASE__COUNT` 同口径）。调用方 `switch` 时必须显式处理该值，**不得用它索引策略表**。<br>**D-2（界内 = 逆：必须 undo 证据且禁补偿）**：结构体无 reversible 字段，可逆性只能由 boundary + 处置槽承载；`BOUNDARY_IN` 读作「处置方式是逆」，故 R3 落成「界内必须 `has_undo_proof`」，并按「逆与补偿不得混用」禁止界内带 `has_compensation`。代价：无需撤销的界内效果（如 `EFF_MEMORY`）无法登记为界内（见「破坏情况 ②」）。<br>**D-3（双处置槽按 boundary 分区，不是一个布尔）**：R1/R2 的否定面（界外不得带 undo 证据）与 R2 的正向义务（界外必须提供补偿）分别由两个槽承载；若合并成一个布尔，「界外项」将失去补偿载体，只能永远记 skipped（假绿方向）。R1/R2 仍共享同一个 undo 谓词（结构体没有「逆描述」字段），但两栏无法拆成两条独立代码路径；界内带补偿另立一条检查（`neg_effect_in_boundary_compensation` 钉住）。<br>**D-4（R4 不实现，只上报）**：规格 R4「反向提交不是逆：历史增长、引用前移，且可被再次反向」只给语义理由，未给区分机制；本层无载体（已由协调者登记 G46，头注释改为语义提醒）。<br>**D-5（错误码选择）**：规格未给 R1-R4 违反的专属码。按 §14.7 语义选 `E_OUT_OF_SCOPE(20)`（明确越界），参数非法选 `E_INTERNAL(255)`；两者分开且单测断言不等。需在 `audit/error-code-registry.md` 为 `E_OUT_OF_SCOPE` 增记 B7 发射点（该文件非本包写区）。<br>**D-6（impact 不做值域校验）**：§9.4 / §9.7 未定义 impact 编码；协调者已把「0 = 未声明」的拒绝点定在待定清单消费点（recovery.h L37 注释），不在效果登记门；两层不是判据漂移而是两个不同判据（见「未完成 4」）。<br>**D-7（名称表闭集外哨兵）**：`EFF__COUNT` / `REC__COUNT` 与任意闭集外造型返回 `"INVALID_EFF_KIND"` / `"INVALID_RECOVERY_POLICY"`（非 NULL、不冒名合法值），与 `errors.c` / `registry.c` / `constraint.c` 同口径。 |

## 接口注释与规格原文逐条核对（派单硬纪律 5；正文不重写，处置见下一节）

> 方法：逐行读 `src/kernel/recovery.h` 的注释，与 `docs/spec/LV-MPS-ENG-SPEC-001@v1.2` 原文对照；引用给出规格行号。**判定分四类：矛盾 / 无载体 / 无依据 / 已确认一致**。本节保留核对当时（ec8a839 版本头）的原文与判定；协调者在 13130ee 的处置逐条列在下一节。

| # | 接口注释原文（位置） | 规格原文（行号） | 判定 |
|---:|---|---|---|
| C-1 | `效果种类（闭集，与 S3.7.1 的资源种类对齐）`（`recovery.h:15`） | §3.7.1（460–484）：资源种类闭集 **六值** read/write/exec/net/meta/perm，且「资源类型 = 种类 + 受事域」；484 行明确禁止往种类槽塞具体调用。§9.3（1302–1308）才是「操作类型 → 能否查状态」表（原子替换/非原子写入/网络/插件调用/内存），与本枚举五值逐条对应。 | **矛盾（引错节号）**：枚举对齐的是 §9.3，不是 §3.7.1；两套闭集值域 5 vs 6、语义不同。 |
| C-2 | `六元组（规格 S9.4）`（`recovery.h:31`），结构体只有 `kind`（L33） | §9.4（1312–1313）：`kind 效果种类（种类闭集 + 受事域）`；§3.7.1（472）：「资源类型 = 种类 + 受事域」。 | **缺口（无载体）**：六元组首项的「受事域」没有字段；`impact`（L37）是「影响范围 id」（§9.7 1368），不是受事域。 |
| C-3 | `R2 界外不得有 undo 证据`（`recovery.h:54`） | §9.4 R2（1332）：`界外效果不得提供 undo 字段，只能提供 compensation 字段`。 | **压缩 + 丢正向义务**：「undo 字段」被改成「undo 证据」；「只能提供 compensation 字段」无载体（结构体既无 undo 也无 compensation 字段）。 |
| C-4 | `R4 反向提交不算逆 —— 由调用方在 impact 里区分，本层只校验前三条`（`recovery.h:56`） | §9.4 R4（1334）：`反向提交不是逆：历史增长、引用前移，且可被再次反向`。impact 的定义见 §9.4（1316）/ §9.7（1368）：影响范围 id。 | **无依据的机制发明**：规格没有「用 impact 区分」的机制，impact 与「是否反向提交」无关；头注释把不可执行的语义判断改写成调用方约定。 |
| C-5 | `R3 界内标可逆必须有 has_undo_proof`（`recovery.h:55`）+ `has_undo_proof /* 逐字节备份 + 试跑逆成功的证据 */`（L38） | §9.4 R3（1333）：`界内效果要标为可逆，必须有逐字节备份 + 试跑逆成功`（两个独立条件）；§9.4（1318）`reversible 只能由试跑证明，不能声明`；§9.4（1337）`reversible 的证明对象是内核登记表里的处置条目，不是插件自述。未登记即视为不可逆，注册拒绝`。 | **证明义务不可执行**：两条件被压成一个 bool；`lv_effect_validate` 只收 effect、无登记表句柄，无法实现「未登记即拒绝」——只能校验自述的一致性，不能校验登记事实。 |
| C-6 | 结构体无 `reversible` 字段（整节，`recovery.h:31–39`）；R1「界外不得标 reversible」（L53） | §9.4（1318）「reversible 只能由试跑证明，不能声明」+（1337）「证明对象是内核登记表里的处置条目」。项目裁决（`collab-ledger` B7 开工节）：「结构体里没有 reversible 字段，可逆性只能由 has_undo_proof 承载」。 | **歧义 / 表达不完备（派单要求上报）**：「界内不可逆」（如 §9.3 1308 的 `EFF_MEMORY`「内存没了，无所谓」）与「界内标可逆但无证据」不可区分；R1 的「标 reversible」也无字段可标。**派单问「是否应加 explicit reversible 布尔」：不建议**——规格明文 reversible 不能声明；正确的结构修正是给 validate 增加「内核登记表条目」参数。 |
| C-7 | `impact /* 影响范围 id（外部处理时需要） */`（`recovery.h:37`） | §9.7（1365–1374）：`impact resources; /* 影响范围（来自 effect 声明）*/`，且「外部处理时需要知道『这个操作影响了什么』」；§9.4（1316）。 | **缺口（编码 + 解析入口缺失）**：接口只有 uint32 id，没有 id→影响范围的解析入口，分配/复用/失效规则未定义，外部处理者只能依赖自己维护的旁表。 |

**已核对一致（不多报）**：§9.5 四格 → 四策略逐格一致（1341–1346）；§9.5「右下角是待定清单唯一来源」→ L46 注释一致（1348）；§9.8 四栏命名与语义 → L117–122（1383–1388）；§9.8 判据「残留为空等价于 skipped 与 refused 皆为零」→ L130 逐字一致（1392）；§9.4 六元组字段集（reversible→has_undo_proof 的替换）与项目裁决一致；§9.1 日志即索引 → L4–8 / L62 一致；R1-R4 的边界语义（界内=逆、界外=补偿）→ L52–58 与 1321–1335 一致（差异已在 C-3/C-4/C-5 单独列）；错误码选择属「规格未指定」（§14.7 未给 R1-R4 专属码），非矛盾，已登记为 D-5。

## 七处核对的处置结果（协调者 13130ee；追加，不重写正文）

| # | 处置 | 落地 |
|---:|---|---|
| C-1 | **已改头** | `recovery.h:15` 改为「对齐 S9.3 的操作类型表；与 S3.7.1 的 6 值资源种类不是同一套」。登记 **G43（已裁定）**。 |
| C-2 | **登记待补** | **G44（待补）**：kind = 种类闭集 + 受事域，受事域无载体；impact 不是受事域。本层不发明。 |
| C-3 | **已改头（补槽）** | `lv_effect` 新增 `bool has_compensation`（第二个处置槽）；头注释写明「界内 -> 必须给 undo 证据且不得给 compensation；界外 -> 必须给 compensation 且不得给 undo（R2 明文）」。**本包已按此重写 validate、重算穷举维度、新增 2 条负例**（见本报告数据行）。这条是本批核对里最重的：没有 compensation 槽，界外项永远只能记 skipped（假绿方向）。 |
| C-4 | **已删除** | `recovery.h:64` 改为「R4 反向提交不算逆 —— 这是语义提醒，本层无载体可校验」。登记 **G46（已裁定）**。协调者自述：这是注释里发明机制，正是要求 Agent 不要做的事。 |
| C-5 | **已标注已知局限** | `recovery.h:68-70` 新增 G45 说明：本函数只能校验结构自洽，登记义务不可执行。登记 **G45（待补）**。 |
| C-6 | **判定采纳** | 不加 explicit reversible 布尔（加布尔会重新引入「可声明」）；正确修正是给 validate 加登记表参数（G45）。「界内不可逆无法表达」的代价由协调者接受并登记，不掩盖。**残留项**：该具体代价尚无独立 G 号，本包建议并入 G45 描述或随规格补 reversible 派生语义时重审；本包未自行登记（`spec-gaps.md` 非本包写区）。 |
| C-7 | **登记待补** | **G48（待补）**：impact 只有 `uint32_t` id，id→影响范围解析入口缺失。另协调者在 `recovery.h:37` 注明「0 = 未声明，消费点拒绝」，与 B7-a/B7-b 的 impact 分层定案一致。 |

**新发现（因补槽产生，C-8）**：补 `has_compensation` 后 `lv_effect` 共 **7 个字段**（kind / queryable / idempotent / boundary / impact / has_undo_proof / has_compensation），而头注释仍写「六元组（规格 S9.4）」。严格按规格：六元组的第六项是 `reversible`（由 undo 证据承载），`compensation` 是 R2 要求的另一个载体——所以「六元组 + 补偿槽」是合理的，但注释措辞容易被读成「结构体应有 6 个字段」。建议随规格升版把措辞改为「六元组 + R2 补偿槽（7 载体）」；**本包未改共享头**，仅在报告登记。

**处置后的实现影响（已同步，不是未完成）**：`lv_effect_validate` 现为：NULL / 闭集外 kind / 闭集外 boundary → `E_INTERNAL`（参数优先）；界内 → 必须 `has_undo_proof` 且禁 `has_compensation`；界外 → 必须 `has_compensation` 且禁 `has_undo_proof`；其余 `E_OUT_OF_SCOPE`。单元测试穷举维度由 80/320 组按新维度重算为 **160/640 组**，负例 13→15，变异 14→16 组。**没有只加断言**：每条新规则都有「唯一违规」隔离负例与对应变异体（M15/M16），且 M1/M2 的变异体文本按新代码重写。

## 变异测试记录（第二轮：16/16 检出；对照组负例全部仍绿）

> 判据（派单）：删掉一条关键检查 → 对应用例变红，且对照组负例仍绿。每条变异体单独编译，未落仓库（`%TEMP%\b7a-mut2\`）。

| 变异体 | 删/改的关键检查 | 单测结果 | 目标负例（必须 exit 0 = 检出） | 对照负例（必须 exit 1 = 仍绿） |
|---|---|---|---|---|
| M1 | 删界外「不得带 undo 证据」检查（R1/R2） | RED（20 failed） | `neg_effect_r1_out_boundary_undo`、`neg_effect_r2_out_boundary_impact` 均 DETECTED | `neg_effect_r3_in_boundary_no_proof` GREEN |
| M2 | 删界内「必须有 undo 证据」检查（R3） | RED（20 failed） | `neg_effect_r3_in_boundary_no_proof` DETECTED | `neg_effect_r1_out_boundary_undo` GREEN |
| M15 | 删界内「不得带补偿」检查 | RED（21 failed） | `neg_effect_in_boundary_compensation` DETECTED | 同上 GREEN |
| M16 | 删界外「必须有补偿」检查（R2 正向义务） | RED（21 failed） | `neg_effect_out_boundary_no_compensation` DETECTED | 同上 GREEN |
| M3 | 旁路 kind 闭集检查 | RED（4 failed） | `neg_effect_closed_set_accept` DETECTED | 同上 GREEN |
| M4 | 旁路 boundary 闭集检查 | RED（3 failed） | `neg_effect_closed_set_accept` DETECTED | 同上 GREEN |
| M5 | 参数非法码改成 E_OUT_OF_SCOPE（码混用） | RED（8 failed） | `neg_effect_invalid_as_scope` DETECTED | 同上 GREEN |
| M6 | 判定忽略 skipped/refused | RED（28 failed） | `neg_effect_rollback_skipped_legal`、`..._refused_legal` 均 DETECTED | 同上 GREEN |
| M7 | 判定忽略 residual | RED（7 failed） | `neg_effect_rollback_residual_legal` DETECTED | 同上 GREEN |
| M8 | NULL 报告判 LEGAL（降格） | RED（1 failed） | `neg_effect_rollback_null_downgrade` DETECTED | 同上 GREEN |
| M9 | undone 参与判定（过严） | RED（4 failed） | `neg_effect_rollback_undone_problem` DETECTED | 同上 GREEN |
| M10 | (不可查,非幂等) 降格为 REC_ANY | RED（162 failed） | `neg_effect_table_downgrade`、`neg_effect_pending_not_unique` 均 DETECTED | 同上 GREEN |
| M11 | (不可查,幂等) 也标待定（待定不唯一） | RED（163 failed） | `neg_effect_pending_not_unique` DETECTED | 同上 GREEN |
| M12 | NULL 策略冒充 REC_ANY | RED（4 failed） | `neg_effect_policy_null_any` DETECTED | 同上 GREEN |
| M13 | 策略依赖 boundary（超出 2x2 表） | RED（241 failed） | `neg_effect_table_downgrade` DETECTED | 同上 GREEN |
| M14 | `EFF__COUNT` 名称冒名 `EFF_MEMORY`（别名） | RED（1 failed） | （名称表别名缺陷由单测钉住，无专属负例） | 同上 GREEN |

**第一轮变异测试抓到的真缺陷（历史记录，已修）**：首轮 M11 未被 `neg_effect_pending_not_unique` 检出。根因是测试自身：`for (q = false; q == false; q = true)` 的回填只执行一次，`q = true` 后又因条件立即退出，**四格实际只遍历了两格**（同一缺陷也出现在单测的策略独立性穷举里）。已改为 0/1 计数循环；修复后单测 393→553 checks，M11 变为 DETECTED。第二轮（补槽后）按新维度重算为 954 checks、640 组策略穷举。**变异测试的用途是发现测试有洞，而不是验证测试有效。**

## 本设计会破坏的三种情况

> 因 13130ee 补了 compensation 槽，原「①界外补偿无载体」已被修复；本节按新结构修订并如实标注。

**① 两个处置槽都只是「自述布尔」——声明了处置不等于处置可执行。**
触发：调用方把 `has_undo_proof` 或 `has_compensation` 填 true 而实际没有可执行的逆/补偿（validate 只读 bool，无登记表参数、无回调，G45）。
后果：I0「任何效果发生前，其处置方式必已在内核登记且可执行」（§14.2 2067）在 effect 层只能校验「槽位形态合法」，不能校验「动作存在」。假补偿会通过界外注册门，恢复层拿到的是一个 bool 而不是入口，最终四栏报告里该界外项只能由调用方自行记账——调用方若照 bool 记 `undone`，就是假绿。
判据：`lv_effect` 的两个处置槽是 `bool`，结构体无动作/回调/登记表句柄；C-5 与 G45 是同一件事的两种表述。

**② 可逆性仍不可验证，且「界内不可逆」无法表达。**
触发一：`has_undo_proof` 由调用方填写——这与 §9.4 1337「不是插件自述」冲突（G45）。
触发二：一个确实无需撤销的界内效果（`EFF_MEMORY`，§9.3 1308「内存没了，无所谓」）按 D-2 会被 `E_OUT_OF_SCOPE` 拒绝；调用方只能伪造 proof 或错标成 `BOUNDARY_OUT`（后者又必须编造 `has_compensation`）才能注册。
后果：注册门逼调用方在「伪造」与「错标边界」之间二选一；两者都会让后续四栏报告建立在错误分类上。协调者已接受并把该代价登记（C-6 / G45），不掩盖。
判据：`test_validate_disposition_matrix` 中 `(BOUNDARY_IN, undo=false, comp=false)` 与 `(BOUNDARY_IN, undo=true, comp=true)` 两格均 `E_OUT_OF_SCOPE`；结构体无「界内不可逆」的合法形态。

**③ 四栏「不设总数」使全零报告无法区分「无需撤销」与「撤销根本没执行」。**
规格 §9.8（1381）明确「不设总数」，理由是四栏统计口径不同——这是对的，但代价是可观测性：`lv_rollback_verdict` 的 `LEGAL` 只证明「residual/skipped/refused 三栏为零」，不证明「确有 N 项被检查过」（协调者已登记 G49）。
触发：效果栈为空、撤销循环提前 return、调用方忘了填报告——三者都得到四栏全零，都判 LEGAL。
后果：这正是 §13.10（2032–2041）第 2 类假绿「被测的量恒为空」；而 §13.1 的「预期基数」在本层没有入口（S9.8 禁止加总数），所以本层事实上无法自证覆盖面。
判据：`lv_rollback_report` 只有四栏计数、无 expected/checked 字段；本报告的负例 #11–#14 只能钉住「非零栏不被忽略」，钉不住「全零是否真空」。

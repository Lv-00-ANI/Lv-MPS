# report-B7a 效果声明 + 2x2 决策表 + 四栏撤销报告

| 字段 | 值 |
|---|---|
| `package` | **B7-a：效果声明 + 决策表 + 四栏报告**。实现 `src/kernel/recovery.h` 中效果/策略/四栏报告部分共 10 个函数符号：`lv_effect_policy` / `lv_effect_validate` / `lv_rollback_report_init` / `lv_rollback_undone` / `lv_rollback_skipped` / `lv_rollback_refused` / `lv_rollback_residual` / `lv_rollback_verdict` / `lv_eff_kind_name` / `lv_recovery_policy_name`。R1-R3 边界规范、2x2 四格穷尽（四策略两两不等、待定唯一来源）、四栏判定按规格 §9.4 / §9.5 / §9.8 落地。日志 / 恢复编排 / 待定清单（B7-b）未实现（非本包写区）。 |
| `论域版本` | `DOMAIN-1`（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；引用 `audit/domain-registry.md` 的四构造二关系与 §14.7 错误码闭集；未新增论域外类型；未改任何共享文件） |
| `可写文件` | 15 个代码/测试文件 + 本报告（共 16 个），逐个（行数 / 字节，2026-12-09 05:22 实测）：<br>1. `src/kernel/effect.c`（新建，192 行 / 9594 B）<br>2. `tests/unit/test_effect.c`（新建，505 行 / 21021 B，553 checks）<br>3. `tests/negative/neg_effect_r1_out_boundary_undo.c`（新建，35 行 / 1373 B）<br>4. `tests/negative/neg_effect_r2_out_boundary_impact.c`（新建，41 行 / 1757 B）<br>5. `tests/negative/neg_effect_r3_in_boundary_no_proof.c`（新建，35 行 / 1451 B）<br>6. `tests/negative/neg_effect_closed_set_accept.c`（新建，45 行 / 1883 B）<br>7. `tests/negative/neg_effect_invalid_as_scope.c`（新建，41 行 / 1676 B）<br>8. `tests/negative/neg_effect_table_downgrade.c`（新建，45 行 / 1831 B）<br>9. `tests/negative/neg_effect_pending_not_unique.c`（新建，57 行 / 2074 B）<br>10. `tests/negative/neg_effect_policy_null_any.c`（新建，26 行 / 1232 B）<br>11. `tests/negative/neg_effect_rollback_residual_legal.c`（新建，23 行 / 810 B）<br>12. `tests/negative/neg_effect_rollback_skipped_legal.c`（新建，28 行 / 1203 B）<br>13. `tests/negative/neg_effect_rollback_refused_legal.c`（新建，28 行 / 1042 B）<br>14. `tests/negative/neg_effect_rollback_undone_problem.c`（新建，26 行 / 1079 B）<br>15. `tests/negative/neg_effect_rollback_null_downgrade.c`（新建，21 行 / 881 B）<br>另有 `audit/report-B7a.md`（新建，本文件）。**未改动**：Makefile、scripts/、src/lv_mps.h、src/manifest.h、src/kernel/internal.h、src/kernel/recovery.h 及全部 `src/**/*.h`。 |
| `命令` | 1. `cd C:/Users/xingg/Desktop/lv-MPS`<br>2. `mingw32-make clean test`（最终判据；exit 0）<br>3. 隔离单测（不依赖任何其它包的在途文件，只用本包 + 冻结头）：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_effect.c src/kernel/effect.c -o %TEMP%\b7a\test_effect.exe` 后运行 → exit 0<br>4. 13 个负例逐个隔离编译/运行（同 3 的 CFLAGS，只把源换成 `tests/negative/neg_effect_*.c`）：全部 exit 1<br>5. 变异测试（14 组；变异体与中间产物全部在 `%TEMP%\b7a-mut\`，未落仓库）：`cc <同3 CFLAGS> tests/unit/test_effect.c %TEMP%\b7a-mut\M<k>.c -o %TEMP%\b7a-mut\M<k>-unit.exe`（单测必须红）；`cc <同3 CFLAGS> tests/negative/neg_effect_<目标>.c %TEMP%\b7a-mut\M<k>.c -o ...`（目标负例必须 exit 0 = 检出）；`cc <同3 CFLAGS> tests/negative/neg_effect_<对照>.c %TEMP%\b7a-mut\M<k>.c -o ...`（对照负例必须 exit 1 = 仍绿）<br>6. `nm -u build/kernel/effect.o`（零未定义符号）<br>7. `git status --porcelain`（清点改动） |
| `退出码` | `0`（最后一条命令 `mingw32-make clean test`；隔离单测 exit 0；13 个负例全部如期 exit 1；变异套件收尾 exit 0） |
| `产物证据` | `[unit] tests/unit/test_effect.c` → `unit test_effect: 553 checks, 0 failed`<br>13 行 `[negative] tests/negative/neg_effect_*.c` 全部 `OK: failed as expected`<br>`[all tests passed]`（`mingw32-make clean test` exit=0，2026-12-09 05:17 起跑；该次构建树含 B7-b 在途的 `journal.c` / `test_journal.c`，属集成全绿）<br>产物时间戳：`build/kernel/effect.o` 7210 B @ 05:17:22；`build/liblvmps.a` 641502 B @ 05:17:27；`build/test_effect.exe` 321976 B @ 05:17:34；13 个 `build/neg_effect_*.exe` 同批（最新 05:18:14）<br>`nm -u build/kernel/effect.o` = **空**（无 malloc / free / memcpy / 任何 libc 依赖；热路径零分配的结构证据）<br>`nm --defined-only` 恰为本包 10 个函数符号，无越界定义（未定义 `lv_op_state_name`，与 B7-b 无撞名）<br>提交状态：`effect.c` 与本包测试已随协调者提交 `ec8a839` 入库；其后修了测试覆盖缺陷（见变异测试 M11 行），`tests/unit/test_effect.c` 与 `tests/negative/neg_effect_pending_not_unique.c` 为工作区未提交修改（待协调者提交） |
| `不变量覆盖` | **§9.4 R1/R2/R3**：载体 = `lv_effect_validate`；判法 = 2×2×5kind×4impact 共 80 组穷举（`test_validate_boundary_matrix`：合法 ⇔ `(boundary==BOUNDARY_IN) == has_undo_proof`），负例 `neg_effect_r1_out_boundary_undo` / `neg_effect_r2_out_boundary_impact` / `neg_effect_r3_in_boundary_no_proof`。<br>**§9.5 决策表**：载体 = `lv_effect_policy` 的四出口；判法 = 逐格钉死 + 四策略两两不等（`policies_pairwise_distinct`）+ 只依赖 queryable/idempotent 两列（5×2×2×4×2×2 = 320 组穷举）+ 待定唯一来源（pending 计数恒为 1）；负例 `neg_effect_table_downgrade` / `neg_effect_pending_not_unique`。<br>**§9.8 四栏报告**：载体 = 四栏结构体四入口 + `lv_rollback_verdict`；判法 = 四栏独立计数、不设总数（结构体无 total 字段）、判定等价关系 81 组穷举（`LEGAL ⇔ residual==0 且 skipped==0 且 refused==0`，undone 不参与），含「skipped>0 且 residual==0 必须 PROBLEM」「refused>0 且 residual==0 必须 PROBLEM」两条钉住用例；负例 residual / skipped / refused / undone / NULL 共 5 条。<br>**§13.0 三态不降格**：载体 = policy 的闭集外哨兵与 verdict 的 UNDECIDABLE 出口；负例 `neg_effect_policy_null_any` / `neg_effect_rollback_null_downgrade`。<br>**§14.7 码分离**：载体 = `E_INTERNAL`（参数非法）与 `E_OUT_OF_SCOPE`（明确越界）分开发射；判法 = 单测断言两码不等、且「非法枚举 + 界外带证据」返回参数码（参数先于语义）；负例 `neg_effect_invalid_as_scope`。<br>**I0（§14.2）部分覆盖**：effect 注册门只能校验「界内必须带 has_undo_proof / 界外不得带」，无法校验「处置条目已在内核登记表」（接口无登记表参数，见核对 C-5 / C-6）；I-S2（日志只追加）不属本包。 |
| `违规样例` | **13 个必失败样例，全部实测「隔离运行 exit 1 / 全量 `OK: failed as expected`」；且每个都在对应变异体下被检出（exit 0）**：<br>1. `neg_effect_r1_out_boundary_undo.c` 主张「界外 + undo 证据被接受」（R1）；<br>2. `neg_effect_r2_out_boundary_impact.c` 主张「换一个 impact 后界外 + 证据被接受」（R2；impact 不得影响边界结论）；<br>3. `neg_effect_r3_in_boundary_no_proof.c` 主张「界内无证据被接受」（R3）；<br>4. `neg_effect_closed_set_accept.c` 主张「闭集外 kind/boundary 被接受」（闭集检查）；<br>5. `neg_effect_invalid_as_scope.c` 主张「参数非法被报成 E_OUT_OF_SCOPE」（码分离）；<br>6. `neg_effect_table_downgrade.c` 主张「非任意处理的格子被降格成 REC_ANY」（决策表）；<br>7. `neg_effect_pending_not_unique.c` 主张「REC_PENDING 不是右下角唯一」（待定唯一来源，覆盖四格）；<br>8. `neg_effect_policy_null_any.c` 主张「NULL 效果返回四策略之一」（无法判定不降格）；<br>9. `neg_effect_rollback_residual_legal.c` 主张「residual>0 判 LEGAL」；<br>10. `neg_effect_rollback_skipped_legal.c` 主张「skipped>0 且 residual==0 判 LEGAL」（派单钉住）；<br>11. `neg_effect_rollback_refused_legal.c` 主张「refused>0 且 residual==0 判 LEGAL」；<br>12. `neg_effect_rollback_undone_problem.c` 主张「只有 undone 非零却判 PROBLEM」（过严也是违规：能确定合法时必须确定）；<br>13. `neg_effect_rollback_null_downgrade.c` 主张「NULL 报告判 LEGAL 或 PROBLEM」（§13.0 不降格）。 |
| `未完成` | 1. **B7-b（日志 / 恢复编排 / 待定清单）未实现**：按派单不属于本包写区；`lv_journal_*` / `lv_recover` / `lv_unresolved_*` / `lv_op_state_name` 全部未定义（`nm` 已证）。<br>2. **独立证伪（`tests/adversarial/adv_*`）不在本包写区**（k-verify 职责）：本包只交付单测 + 负例 + 变异证据，供证伪者独立攻击；本报告不声称「主张成立」，只声称「搜索范围内未找到反例」。<br>3. **§9.6 的两种待定处置配置（B 标记跳过 / A 移交外部）在本层无载体**：属待定清单与编排（B7-b），本包只提供 REC_PENDING 这一唯一来源判定。<br>4. **impact==0 的两层口径已与 B7-b 对齐（不再等裁定）**：D-017 裁定「impact 0 = 未声明」，其落点按 `recovery.h` 注释是 `lv_unresolved_add` / `lv_unresolved_seed`（待定清单**消费点**），不是 `lv_effect_validate`（效果**登记点**）。已与 j-journal 定案：validate 只判 §9.4 的「可逆性处置边界规范 R1-R3 + 闭集造型」；impact 的「必须声明」是 §9.7 待定清单的消费条件——日志是索引不是事实，append 记录「调用方声明了什么」，不在记录点替待定清单判完整性。这样 B7-b 的指定负例（append 收下 impact==0、seed 在消费点拒绝）才是真实调用路径，而不是白盒绕 API 构造。本包因此**不校验 impact**（见降级 D-6），该分层已由 B7-b 在 `journal.c` 头部与 report-B7b 登记。<br>5. **四栏计数不做防回绕/饱和**：uint32 自增（与 `report.c` 同口径）；2^32 次调用才回绕，规格未规定，加饱和属于投射增义。<br>6. **判定无「预期基数」入口**：§9.8 明文「不设总数」，故四栏全零无法区分「本就不需要撤」与「撤销路径根本没执行」（§13.10 第 2 类假绿的面）；规格显式选择，本层不得自行加总数（见「破坏情况 ③」）。<br>**接口内**：本包 10 个函数全部实现，无占位、无 TODO、无桩；`nm -u` 为空。 |
| `降级说明` | **D-1（policy(NULL) → REC__COUNT 哨兵）**：接口的策略枚举没有 UNDECIDABLE 取值。返回四策略之一会把「判不了」压成确定结论；故返回闭集外哨兵 `REC__COUNT`（与 `handover.c` 非法对象返回 `HO_PHASE__COUNT` 同口径）。调用方 `switch` 时必须显式处理该值，**不得用它索引策略表**。<br>**D-2（boundary==IN 解释为「处置方式是逆」，据此实现 R3）**：结构体无 reversible 字段，R3 的「标为可逆」没有独立载体；本包把 `BOUNDARY_IN` 读作「该效果的处置方式是逆」，故 R3 = 界内必须带 `has_undo_proof`。代价：无需撤销的界内效果（如 `EFF_MEMORY`）无法登记为界内（见破坏情况 ②；已作为接口缺口上报）。<br>**D-3（R1 与 R2 共享同一谓词）**：结构体没有「逆描述」字段，也没有 compensation 字段，可逆候选的唯一载体是 `has_undo_proof`；故 R1/R2 都落成「界外 + has_undo_proof → E_OUT_OF_SCOPE」。两栏仍分别有负例（用不同 impact 区分），但无法拆成两条独立代码路径。<br>**D-4（R4 不实现，只上报）**：规格 R4「反向提交不是逆：历史增长、引用前移，且可被再次反向」给出的是语义理由，未给区分机制；头注释的「由调用方在 impact 里区分」无规格依据且本层无载体（impact 是影响范围 id）。本包只校验前三条，R4 登记为缺口（核对 C-4）。<br>**D-5（错误码选择）**：规格未给 R1-R4 违反的专属码。按 §14.7 语义选 `E_OUT_OF_SCOPE(20)`（明确越界：有规则说不行），参数非法选 `E_INTERNAL(255)`；两者分开且单测断言不等。需在 `audit/error-code-registry.md` 为 `E_OUT_OF_SCOPE` 增记 B7 发射点（该文件非本包写区）。<br>**D-6（impact 不做值域校验；分层已与 B7-b 定案）**：§9.4 / §9.7 未定义 impact 编码（0 与 UINT32_MAX 都可能是合法 id）；加值域约束属于投射增义。D-017 的「0 = 未声明」落点是待定清单消费点（`lv_unresolved_add` / `lv_unresolved_seed`），不在 `lv_effect_validate`：validate 判 §9.4 的边界规范，impact 完整性由 §9.7 的消费点判。两层不是判据漂移，是两个不同判据（见「未完成 4」）。<br>**D-7（名称表闭集外哨兵）**：`EFF__COUNT` / `REC__COUNT` 与任意闭集外造型返回 `"INVALID_EFF_KIND"` / `"INVALID_RECOVERY_POLICY"`（非 NULL、不冒名合法值），与 `errors.c` / `registry.c` / `constraint.c` 同口径。 |

## 接口注释与规格原文逐条核对（派单硬纪律 5）

> 方法：逐行读 `src/kernel/recovery.h` 的注释，与 `docs/spec/LV-MPS-ENG-SPEC-001@v1.2` 原文对照；引用给出规格行号。**判定分四类：矛盾 / 无载体 / 无依据 / 已确认一致**。不自行改接口。

| # | 接口注释原文（位置） | 规格原文（行号） | 判定 |
|---:|---|---|---|
| C-1 | `效果种类（闭集，与 S3.7.1 的资源种类对齐）`（`recovery.h:15`） | §3.7.1（460–484）：资源种类闭集 **六值** read/write/exec/net/meta/perm，且「资源类型 = 种类 + 受事域」；484 行明确禁止往种类槽塞具体调用。§9.3（1302–1308）才是「操作类型 → 能否查状态」表（原子替换/非原子写入/网络/插件调用/内存），与本枚举五值逐条对应。 | **矛盾（引错节号）**：枚举对齐的是 §9.3，不是 §3.7.1；两套闭集值域 5 vs 6、语义不同。 |
| C-2 | `六元组（规格 S9.4）`（`recovery.h:31`），结构体只有 `kind`（L33） | §9.4（1312–1313）：`kind 效果种类（种类闭集 + 受事域）`；§3.7.1（472）：「资源类型 = 种类 + 受事域」。 | **缺口（无载体）**：六元组首项的「受事域」没有字段；`impact`（L37）是「影响范围 id」（§9.7 1368），不是受事域。 |
| C-3 | `R2 界外不得有 undo 证据`（`recovery.h:54`） | §9.4 R2（1332）：`界外效果不得提供 undo 字段，只能提供 compensation 字段`。 | **压缩 + 丢正向义务**：「undo 字段」被改成「undo 证据」；「只能提供 compensation 字段」无载体（结构体既无 undo 也无 compensation 字段）。 |
| C-4 | `R4 反向提交不算逆 —— 由调用方在 impact 里区分，本层只校验前三条`（`recovery.h:56`） | §9.4 R4（1334）：`反向提交不是逆：历史增长、引用前移，且可被再次反向`。impact 的定义见 §9.4（1316）/ §9.7（1368）：影响范围 id。 | **无依据的机制发明**：规格没有「用 impact 区分」的机制，impact 与「是否反向提交」无关；头注释把不可执行的语义判断改写成调用方约定。 |
| C-5 | `R3 界内标可逆必须有 has_undo_proof`（`recovery.h:55`）+ `has_undo_proof /* 逐字节备份 + 试跑逆成功的证据 */`（L38） | §9.4 R3（1333）：`界内效果要标为可逆，必须有逐字节备份 + 试跑逆成功`（两个独立条件）；§9.4（1318）`reversible 只能由试跑证明，不能声明`；§9.4（1337）`reversible 的证明对象是内核登记表里的处置条目，不是插件自述。未登记即视为不可逆，注册拒绝`。 | **证明义务不可执行**：两条件被压成一个 bool；`lv_effect_validate` 只收 effect、无登记表句柄，无法实现「未登记即拒绝」——只能校验自述的一致性，不能校验登记事实。 |
| C-6 | 结构体无 `reversible` 字段（整节，`recovery.h:31–39`）；R1「界外不得标 reversible」（L53） | §9.4（1318）「reversible 只能由试跑证明，不能声明」+（1337）「证明对象是内核登记表里的处置条目」。项目裁决（`collab-ledger` B7 开工节）：「结构体里没有 reversible 字段，可逆性只能由 has_undo_proof 承载」。 | **歧义 / 表达不完备（派单要求上报，见答复）**：「界内不可逆」（如 §9.3 1308 的 `EFF_MEMORY`「内存没了，无所谓」）与「界内标可逆但无证据」不可区分；R1 的「标 reversible」也无字段可标（退化为「带证据」）。**派单问「是否应加 explicit reversible 布尔」：不建议**——规格明文 reversible 不能声明，加布尔会重新引入「可声明」；正确的结构修正是给 validate 增加「内核登记表条目」参数，把证明对象从自述搬回登记表。本包未改接口，按 D-2 语义实现。 |
| C-7 | `impact /* 影响范围 id（外部处理时需要） */`（`recovery.h:37`） | §9.7（1365–1374）：`impact resources; /* 影响范围（来自 effect 声明）*/`，且「外部处理时需要知道『这个操作影响了什么』」；§9.4（1316）。 | **缺口（编码 + 解析入口缺失）**：接口只有 uint32 id，没有 id→影响范围的解析入口，分配/复用/失效规则未定义，外部处理者只能依赖自己维护的旁表。另：协调者 D-017（0 = 未声明）落在待定清单消费点，不影响本条「编码/解析入口缺失」的判定；两层口径已与 B7-b 对齐（见「未完成 4」）。 |

**已核对一致（不多报）**：§9.5 四格 → 四策略逐格一致（1341–1346）；§9.5「右下角是待定清单唯一来源」→ L46 注释一致（1348）；§9.8 四栏命名与语义 → L117–122（1383–1388）；§9.8 判据「残留为空等价于 skipped 与 refused 皆为零」→ L130 逐字一致（1392）；§9.4 六元组字段集（reversible→has_undo_proof 的替换）与项目裁决一致；§9.1 日志即索引 → L4–8 / L62 一致；R1-R4 的边界语义（界内=逆、界外=补偿）→ L52–58 与 1321–1335 一致（差异已在 C-3/C-4/C-5 单独列）；错误码选择属「规格未指定」（§14.7 未给 R1-R4 专属码），非矛盾，已登记为 D-5。

**给协调者的缺口编号建议（`audit/spec-gaps.md` 非本包写区，未自行登记）**：G43 = C-1 引错节号；G44 = C-2 受事域无载体；G45 = C-3 R2 正向义务（compensation）无载体；G46 = C-4 R4「impact 里区分」无依据；G47 = C-5 R3 证明对象不可验；G48 = C-6 无 reversible 字段导致界内不可逆不可表达；G49 = C-7 impact 编码/解析缺口（D-017 落点已由 B7-b 分层，不在此列）。

## 变异测试记录（14/14 检出；对照组负例全部仍绿）

> 判据（派单）：删掉一条关键检查 → 对应用例变红，且对照组负例仍绿。每条变异体单独编译，未落仓库。

| 变异体 | 删/改的关键检查 | 单测结果 | 目标负例（必须 exit 0 = 检出） | 对照负例（必须 exit 1 = 仍绿） |
|---|---|---|---|---|
| M1 | 删 R1/R2（界外 + undo 证据）检查 | RED（23 failed） | `neg_effect_r1_out_boundary_undo`、`neg_effect_r2_out_boundary_impact` 均 DETECTED | `neg_effect_r3_in_boundary_no_proof` GREEN |
| M2 | 删 R3（界内必须带证据）检查 | RED（20 failed） | `neg_effect_r3_in_boundary_no_proof` DETECTED | `neg_effect_r1_out_boundary_undo` GREEN |
| M3 | 旁路 kind 闭集检查 | RED（4 failed） | `neg_effect_closed_set_accept` DETECTED | 同上 GREEN |
| M4 | 旁路 boundary 闭集检查 | RED（3 failed） | `neg_effect_closed_set_accept` DETECTED | 同上 GREEN |
| M5 | 参数非法码改成 E_OUT_OF_SCOPE（码混用） | RED（8 failed） | `neg_effect_invalid_as_scope` DETECTED | 同上 GREEN |
| M6 | 判定忽略 skipped/refused | RED（28 failed） | `neg_effect_rollback_skipped_legal`、`..._refused_legal` 均 DETECTED | 同上 GREEN |
| M7 | 判定忽略 residual | RED（7 failed） | `neg_effect_rollback_residual_legal` DETECTED | 同上 GREEN |
| M8 | NULL 报告判 LEGAL（降格） | RED（1 failed） | `neg_effect_rollback_null_downgrade` DETECTED | 同上 GREEN |
| M9 | undone 参与判定（过严） | RED（4 failed） | `neg_effect_rollback_undone_problem` DETECTED | 同上 GREEN |
| M10 | (不可查,非幂等) 降格为 REC_ANY | RED（82 failed） | `neg_effect_table_downgrade`、`neg_effect_pending_not_unique` 均 DETECTED | 同上 GREEN |
| M11 | (不可查,幂等) 也标待定（待定不唯一） | RED（83 failed） | `neg_effect_pending_not_unique` DETECTED | 同上 GREEN |
| M12 | NULL 策略冒充 REC_ANY | RED（4 failed） | `neg_effect_policy_null_any` DETECTED | 同上 GREEN |
| M13 | 策略依赖 boundary（超出 2x2 表） | RED（121 failed） | `neg_effect_table_downgrade` DETECTED | 同上 GREEN |
| M14 | `EFF__COUNT` 名称冒名 `EFF_MEMORY`（别名） | RED（1 failed） | （名称表的别名缺陷由单测钉住，无专属负例） | 同上 GREEN |

**变异测试抓到的真缺陷（记录在案）**：首轮 M11 未被 `neg_effect_pending_not_unique` 检出。根因是测试自身：`for (q = false; q == false; q = true)` 的回填只执行一次，`q = true` 后又因条件立即退出，**四格实际只遍历了两格**（同一缺陷也出现在单测的策略独立性穷举里）。已改为 0/1 计数循环并加注释；修复后单测从 393 checks 升到 553 checks，M11 由「NOT_DETECTED」变为「DETECTED」。这说明**变异测试必须与负例同跑**：只跑单测会看到假红/假绿，只跑负例会漏掉测试自身的覆盖缺陷。

## 本设计会破坏的三种情况

**① 界外「补偿」在本层没有结构载体 —— 界外效果永远无法被撤销/补偿，只能被记录。**
触发：任何界外效果（网络请求、版本库提交；规格 §9.4 1326 行把版本库/审计仓库/外部路径/网络全划为界外）经 `lv_effect_validate` 登记后，调用方拿到的只有一个「合法」判决。
后果：R2 的正向义务「只能提供 compensation 字段」在结构体中无字段、无回调；R4 的「反向提交不是逆」也没有区分机制（C-3/C-4）。恢复层只知道「这是界外的」，拿不到补偿入口，四栏报告里界外项永远不可能计 `undone`（只能 `skipped` 或 `refused`），而实际补偿可能已发生或本应发生——**报告与事实脱节，且脱节方向是假绿**（skipped 会让非零残留被记成「本来不用撤」）。
判据：`lv_effect` 无 compensation 字段/回调；`lv_effect_validate` 只返回错误码，不返回任何处置入口。

**② 可逆性是「不可验证的自述」，且「界内不可逆」无法表达。**
触发一：调用方把 `has_undo_proof` 填 true 但从未在内核登记逆（validate 没有登记表参数，C-5）——这与 §9.4 1337「不是插件自述」直接冲突。
触发二：一个确实无需撤销的界内效果（`EFF_MEMORY`，§9.3 1308「内存没了，无所谓」）按 D-2 语义会被 `E_OUT_OF_SCOPE` 拒绝；调用方只能伪造 proof 或把它错标成 `BOUNDARY_OUT` 才能注册。
后果：I0「任何效果发生前，其处置方式必已在内核登记且可执行」（§14.2 2067）在 effect 层只剩形式检查；假可逆会进入恢复层，abort 时逆不存在——要么被记成 refused（若恢复层能发现），要么被记成 undone（假绿）。
判据：`lv_effect_validate` 只读一个 bool、无登记表句柄；单测 `test_validate_boundary_matrix` 中 `(BOUNDARY_IN, has_undo_proof=false) → E_OUT_OF_SCOPE` 一格即该代价的结构证据。

**③ 四栏「不设总数」使全零报告无法区分「无需撤销」与「撤销根本没执行」。**
规格 §9.8（1381）明确「不设总数」，理由是四栏统计口径不同——这是对的，但代价是可观测性：`lv_rollback_verdict` 的 `LEGAL` 只证明「residual/skipped/refused 三栏为零」，不证明「确有 N 项被检查过」。
触发：效果栈为空、撤销循环提前 return、调用方忘了填报告——三者都得到四栏全零，都判 LEGAL。
后果：这正是 §13.10（2032–2041）第 2 类假绿「被测的量恒为空」；而 §13.1 的「预期基数」在本层没有入口（S9.8 禁止加总数），所以本层事实上无法自证覆盖面。
判据：`lv_rollback_report` 只有四栏计数、无 expected/checked 字段；本报告的负例 #9–#12 只能钉住「非零栏不被忽略」，钉不住「全零是否真空」。

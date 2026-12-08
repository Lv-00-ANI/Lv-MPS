# report-B7v · 证伪包：B7 效果声明/决策表/四栏报告（effect.c）+ 日志/恢复/待定清单（journal.c）

> 方法论 §16.5 第 2 条：**证明与反例不得同源**。本报告只找反例，不写业务代码、不改实现、不改他人测试。
> 格式依据 `audit/report-schema.md` §3（证伪包：被证伪主张 / 主张者 / 反例 / 搜索范围 / 独立工具）。
> **「未找到反例」不等于「主张成立」** —— 它只说明下文各条「搜索范围」列出的输入/路径内没有反例（§7）。

| 项 | 值 |
|---|---|
| 论域版本 | **DOMAIN-1**（`audit/domain-registry.md`；绑定规格 LV-MPS-ENG-SPEC-001@v1.2） |
| 被证伪包 | **B7-a 效果声明 + 决策表 + 四栏报告**（`src/kernel/effect.c`，主张者 j-effect）<br>**B7-b 日志 + 恢复编排 + 待定清单**（`src/kernel/journal.c`，主张者 j-journal） |
| 证伪者 | **v-b7**（独立证伪子代理；不写业务代码、不改 `src/`、不改任何 `.h`、不改他人测试） |
| 实现冻结证据（哈希在测试窗口前后逐字节一致） | `src/kernel/effect.c` 10205 B，sha256 `476790BA815C92475B7C7AD4597AE7A4222D8159EBD2B17D97CB822667306C75`（= report-B7a 冻结值）<br>`src/kernel/journal.c` 24347 B，sha256 `47984F7DAF081690B945B428A3D7F0401D488D7F3E84AB363CA742B2B04780DC`（= report-B7b 冻结值）<br>`src/kernel/recovery.h` 9299 B，sha256 `B3A97E086118F5DEB7411E99827948124385194F5BF2E81A89FF1E6B1B30689C`<br>`tests/unit/test_effect.c` sha256 `F15D991EF13F338FCE7D881E7B575BD3B3A729B33FA07C14118379FC1AE572A9`；`tests/unit/test_journal.c` sha256 `27C9BBFDA09A13BB05340A8A2B523CE30067F0170FAD124459BEA4A6C407F628`<br>`Makefile` sha256 `1E70556F765184379931755805ED79C41DA264C9E1DC4B0FD01D45BEDEC41AF1`<br>**窗口内无 src/共享文件改动**：`git status --porcelain` 只列出本包新增的 12 个 `tests/adversarial/adv_*.c`（未跟踪），无 `src/`/`.h`/Makefile 改动 |
| 可写文件（实际改动，逐个列出） | 12 个对抗用例 + 本报告（共 13 个）：<br>`tests/adversarial/adv_effect_table_boundary.c`（9874 B，1959 checks）<br>`tests/adversarial/adv_effect_disposition_matrix.c`（10412 B，974 checks）<br>`tests/adversarial/adv_effect_rollback_verdict.c`（9261 B，99 checks）<br>`tests/adversarial/adv_effect_counter_wrap.c`（6425 B，13 checks）<br>`tests/adversarial/adv_effect_fuzz.c`（7532 B，70000 checks）<br>`tests/adversarial/adv_journal_probe_mandatory.c`（8906 B，30 checks）<br>`tests/adversarial/adv_journal_log_vs_fact.c`（16396 B，127 checks）<br>`tests/adversarial/adv_journal_probe_each_entry.c`（10590 B，786 checks）<br>`tests/adversarial/adv_journal_readonly.c`（11507 B，160 checks）<br>`tests/adversarial/adv_journal_unresolved_source.c`（16204 B，74 checks）<br>`tests/adversarial/adv_journal_checked_expected.c`（11987 B，77 checks；白盒 `#include "../../src/kernel/journal.c"`，B5v 先例）<br>`tests/adversarial/adv_journal_fuzz.c`（17921 B，54513 checks）<br>`audit/report-B7v.md`（本文件）<br>合计独立断言 **128 812 条**，全部 ADV PASS。**未改动**：`src/**`、`*.h`、`Makefile`、`scripts/`、`tests/unit/`、`tests/negative/` 及其它包的 `audit/*.md` |
| 命令 | **基线（未加本包用例时）**：`mingw32-make clean test`，日志 `%TEMP%\b7v-baseline.log`（06:12:47→06:14:36，MAKE_EXIT=0）<br>**最终判据（加本包 12 个用例后，独占窗口）**：`mingw32-make clean test`，工作目录 `C:\Users\xingg\Desktop\lv-MPS`，日志 `%TEMP%\b7v-final.log`（519 行，06:26:15→06:28:05）<br>隔离运行：每个 `adv_*.c` 用 Makefile 同款 CFLAGS 单独编译/运行（结果见各条「搜索范围」）<br>变异敏感度：临时目录 `%TEMP%\b7v-mut`（13 个单点变异，逐条编译/运行；源码零改动）<br>**报告写定后的最终对抗复跑**：`mingw32-make adversarial`，MAKE_EXIT=0，日志 `%TEMP%\b7v-adv-final.log`（30 个对抗用例全 ADV PASS，含本包 12 个） |
| 退出码 | **0** —— 最终运行 `[all tests passed]`，`MAKE_EXIT=0`；unit **16** / negative **140** / adversarial **30**（原 18 + 本包 12）全绿；`test_effect: 954 checks, 0 failed`、`test_journal: 790 checks, 0 failed`（与两包主张的数字一致） |
| 产物证据 | 最终日志尾行（≤10 行）：`[adversarial] tests/adversarial/adv_journal_unresolved_source.c` → `ADV PASS: 待定清单唯一来源…（74 checks）`；`adv_journal_checked_expected` → `ADV PASS: checked==expected 在公开路径恒成立；损坏路径显式报错不 LV_OK（77 checks）`；`adv_journal_fuzz` → `ADV PASS: …与独立 oracle 一致（1500 x recover + 1200 x seed/resolve；54513 checks）`；`[all tests passed]`；`MAKE_EXIT=0`<br>产物时间戳：`build/liblvmps.a` 641790 B @ 06:26:20；`build/adv_effect_fuzz.exe` @ 06:27:47；`build/adv_journal_fuzz.exe` @ 06:27:59；`%TEMP%\b7v-final.log` 61766 B @ 06:28:05<br>运行前后 `src/kernel/effect.c` / `journal.c` / `recovery.h` 哈希逐字节不变（见上表）；`sh scripts/build-lock.sh status` 运行前后均为 `[lock] free`，无并发构建破坏迹象 |

---

## 1 结论一览

| # | 主张（出处） | 结论 | 反例 / 证据 |
|---:|---|---|---|
| E-1 | 2x2 决策表四格穷尽且互不相同；策略只依赖 queryable/idempotent 两列；NULL 不冒充四策略（`recovery.h` L50-59；§9.5） | **未找到反例** | `adv_effect_table_boundary.c`（1959 checks） |
| E-2 | R1/R2/R3：界内必须有 undo 证据且禁 compensation；界外必须有 compensation 且禁 undo 证据；参数错与语义越界码分离（`recovery.h` L61-68；§9.4） | **未找到反例** | `adv_effect_disposition_matrix.c`（974 checks） |
| E-3 | 四栏 verdict：「残留为空 <=> skipped 与 refused 皆为零」；skipped>0 且 residual==0、refused>0 且 residual==0 均不得 LEGAL；undone 不参与（`recovery.h` L162-177；§9.8） | **未找到反例** | `adv_effect_rollback_verdict.c`（99 checks） |
| E-4 | 「计数防回绕：非空计数不得因表示回绕而看起来为空」（派单攻击方向；`effect.c` L161-194 `++`） | **找到现象（U-1）**：uint32 计数第 2^32 次自增回绕为 0，非空→LEGAL；**属 B7a 已披露限制，不计新缺陷** | `adv_effect_counter_wrap.c`（13 checks，钉住边界算术） |
| E-5 | `lv_effect_validate` 逐字节不改写入参（`recovery.h` L61-68；`effect.c` L32-33） | **未找到反例** | 974 checks 的逐格 `memcmp` + fuzz 20000 次 `memcmp` |
| J-1 | 日志是索引不是事实：逐条 probe；DONE/NOT_STARTED→passes、HALF→failures（D-018）、UNKNOWN→unknowns、闭集外→unknown+E_INTERNAL（`recovery.h` L114-130；`journal.c` L362-385；§9.1/§9.2） | **未找到反例** | `adv_journal_log_vs_fact.c`（127 checks） |
| J-2 | probe 必填：`probe==NULL` 一律 E_INTERNAL；有条目时报告不得 LEGAL；日志不可用→UNDECIDABLE（`recovery.h` L100-112；`journal.c` L320-334） | **未找到反例**（边界 U-2 见 §4） | `adv_journal_probe_mandatory.c`（30 checks） |
| J-3 | 逐条探测：调用数==条目数==expected==checked；不跳过、不缓存；空/END 日志 0 次（`journal.c` L17-19、L345-396；§14.5 I-R1；D-016） | **未找到反例** | `adv_journal_probe_each_entry.c`（786 checks，150 条跨块） |
| J-4 | 恢复只读：count/END/task_id/op 指针/effect 快照/arena 用量不变；连续两次读数相同（`journal.c` L17-20；§9.1/§14.6 I-S2） | **未找到反例** | `adv_journal_readonly.c`（160 checks） |
| J-5 | **HALF 记 failures**（D-018 回归钉）：5 条 HALF + 0 unknown 必须 failures=5、passes=0、投影 PROBLEM，不得 LEGAL（`recovery.h` L116-124；§13.10 第 2 类假绿） | **未找到反例** | `adv_journal_log_vs_fact.c` 第 1 节；变异 J1 被检出 |
| J-6 | UNKNOWN 不降格：只记 unknowns，不记 failures（`recovery.h` L123；§13.0） | **未找到反例** | `adv_journal_log_vs_fact.c` 第 3 节；变异 J2 被检出 |
| J-7 | 待定清单唯一来源：`seed` 只注入 REC_PENDING、按 effect.impact 透传；impact==0 一律 E_OUT_OF_SCOPE 且不静默跳过（`recovery.h` L132-146；§9.5/§9.6/§9.7；D-015/D-017） | **未找到反例**（add 路径/END/重复键边界 U-5..U-7 见 §4） | `adv_journal_unresolved_source.c`（74 checks） |
| J-8 | `checked == expected` 恒成立（结构性）；损坏路径不以 LV_OK 放行漂移报告（`journal.c` L33-38、L389-395；§13.1/§14.5） | **公开路径未找到反例**；白盒损坏路径与 probe 副作用路径找到边界（U-3/U-4） | `adv_journal_checked_expected.c`（77 checks，含白盒） |
| J-9 | 「有 END 的日志不需要恢复」：expected=0、不调 probe、LV_OK、LEGAL（`recovery.h` L81-87；D-016；§10.4） | **该断言成立**；但它是「日志当事实」的唯一公开入口（U-8，已裁定，不计反例） | `adv_journal_log_vs_fact.c` 第 5 节；`adv_journal_probe_each_entry.c` 第 4 节 |

> 本报告**没有把 B7 已知接口级限制「报告只有三栏计数、没有 per-item 身份」当缺陷**（派单明示）。
> 它带来的假绿场景登记在 U-11，仅作为「即使计数全绿也无法定位半成品」的边界说明。

---

## 2 B7-a 效果声明与决策表（主张者 j-effect）

### E-1 2x2 决策表：四格穷尽且互不相同，只依赖两列

- **被证伪主张**：`src/kernel/recovery.h` L50-59「2x2 决策表（规格 S9.5）」及 `effect.c` L67-91：queryable × idempotent 四格 -> REC_ANY / REC_QUERY_FIX / REC_REPLAY / REC_PENDING；「四格穷尽且四策略互不相同」；「只依赖 queryable / idempotent 两列：kind / boundary / impact / 处置槽不参与」；`lv_effect_policy(NULL)` 返回闭集外哨兵 `REC__COUNT`，不冒充四策略之一。
- **主张者**：j-effect（B7-a 实现包）；规格 §9.5 决策表；`audit/report-B7a.md`。
- **反例**：**未找到**。0 处。
- **搜索范围**：
  1. 8 种 kind（5 闭集内 + `EFF__COUNT` + `-1` + `77`）× 5 种 boundary（2 闭集内 + `BOUNDARY__COUNT` + `-1` + `55`）× 2 undo × 2 comp × 3 impact（0/1/UINT32_MAX）× 4 个 (q,idem) 组合 = **1920 组**；逐组断言策略 == 由 §9.5 表格独立重写的 oracle。
  2. 「非法组合」边界：`queryable`/`idempotent` 是 C `_Bool`，不存在第三个合法取值（0xFF 造型按 C 语言为 UB，不作为判据）；「非法组合」改用其余字段取闭集外造型 + 越界处置槽构造 —— 策略仍须只给出该格策略（不因其它字段改判、也不做校验；参数校验属 `validate`，分工由 `recovery.h` 声明）。
  3. 四格输出两两不同（6 组两两比较全部不等）；四格中 REC_PENDING 恰 1 格且必在 (不可查, 非幂等)；`REC__COUNT == 4` 且四策略取值 ∈ [0,4)、哨兵在四策略之外。
  4. 名称表：四个策略名两两不同；`REC__COUNT` 名为 `INVALID_RECOVERY_POLICY`，不冒名任何策略。
  5. `policy(NULL)` == `REC__COUNT` 且 != 四策略之一（§13.0 无法判定不降格）。
- **独立工具**：本包自写 oracle `oracle_policy(q,idem)`（按 §9.5 表格逐字重写，不复用实现分支）；组合生成器与断言器；未复用 `tests/unit/test_effect.c` 的任何辅助函数（其 helper 为 `expected_policy`/`make_effect`，本包用不同命名与不同维度顺序）。

### E-2 R1/R2/R3 边界规范（双处置槽）

- **被证伪主张**：`recovery.h` L61-68「边界规范校验（R1-R4）」：界内必须给 undo 证据、且不得给 compensation；界外必须给 compensation、且不得给 undo 证据；违反 → `E_OUT_OF_SCOPE`（明确越界）；NULL / 闭集外枚举 → `E_INTERNAL`（参数非法；参数错优先于语义越界）。
- **主张者**：j-effect（B7-a）；规格 §9.4 R1-R3（R4 无载体，G46 已登记）；B7a「降级说明」D-2/D-3。
- **反例**：**未找到**。0 处。
- **搜索范围**：
  1. 全矩阵：8 kind × 5 boundary × 2 undo × 2 comp × 3 impact = **480 格**，逐格比对独立 oracle（参数错优先，再按 boundary 分区判处置槽），并逐字节 `memcmp` 断言 `validate` 不改入参。
  2. 四条规则各自隔离（每条只违反一条判据）：界内 + compensation → `E_OUT_OF_SCOPE`；界外 + undo 证据 → `E_OUT_OF_SCOPE`；界内无 undo 证据 → `E_OUT_OF_SCOPE`；界外无 compensation → `E_OUT_OF_SCOPE`；对照组合法形态 `LV_OK`（防「恒拒绝」）。
  3. 码分离：`E_INTERNAL != E_OUT_OF_SCOPE`；闭集外 kind/boundary + 同时越界处置 → 仍 `E_INTERNAL`（参数先于语义）；`EFF__COUNT`/`BOUNDARY__COUNT`/`-1`/`99` 均判参数错。
  4. impact 边界 0 / UINT32_MAX 不影响登记门判定（D-017：impact 完整性在待定清单消费点判，`recovery.h` L37 声明）；本包不把它当反例，只登记为**分工口径**（NOTE 输出）。
  5. 随机差分：20000 组随机效果声明（含任意 32 位枚举造型）与独立 oracle 逐条比对 `validate` + `policy` + 非变更（`adv_effect_fuzz.c`）。
- **独立工具**：本包自写 `oracle_validate`（按 R1-R3 逐字重写；`kind_in_closed_set` 用白名单而非实现 switch）；逐字节快照比对；xorshift64 随机差分。主张者工具是手写单测 + 16 组「删检查」变异，与本包用例无共享代码。

### E-3 四栏撤销报告判定

- **被证伪主张**：`recovery.h` L162-177 + `effect.c` L147-221：四栏报告不设总数；判定按 §9.8「残留为空等价于 skipped 与 refused 皆为零」——`residual>0` → PROBLEM；`skipped>0 且 residual==0` → PROBLEM；`refused>0 且 residual==0` → PROBLEM；`undone` 不参与判定；NULL → UNDECIDABLE（不降格）。
- **主张者**：j-effect（B7-a）；规格 §9.8（逐字判据）与 §13.0。
- **反例**：**未找到**。0 处。
- **搜索范围**：
  1. 派单钉住的两格：`skipped=1,residual=0` 与 `refused=1,residual=0` 均必须 PROBLEM（「只测 residual 的实现会漏」）；`skipped+refused>0,residual==0` 亦然；`residual>0` 单独 → PROBLEM；四栏全零 → LEGAL；只有 `undone>0` → LEGAL（7 次也不参与）。
  2. 四维网格 `undone/skipped/refused/residual ∈ 0..2` = 81 组，逐组比对独立 oracle；LEGAL 恰 3 组（undone=0/1/2 且余三栏零）。
  3. 四栏独立：一次增量只动一栏；`init` 逐栏清零；NULL 增量空操作不崩溃；`verdict(NULL)` == UNDECIDABLE。
  4. 随机差分：5000 组随机操作序列（含 NULL 增量），与独立计数/判定 oracle 逐字段比对（`adv_effect_fuzz.c`）。
  5. G49（四栏不设总数导致全零不可区分）只作为 NOTE 输出，**不判违规**（`audit/spec-gaps.md` 已登记）。
- **独立工具**：本包自写 `oracle_verdict`（按 §9.8 判据逐字重写），状态只用公开 API 构造（init/四增量），不用 `tests/unit/test_effect.c` 的 `build` helper。

### E-4 计数防回绕 —— **找到现象（U-1，已披露限制，不计新缺陷）**

- **被证伪主张**：派单攻击方向「计数器到 UINT32_MAX 后是否回绕成 0（会让非空看起来是空）」；对应 `effect.c` L161-194 的 `++` 自增与 `recovery.h` L162-168 的 `uint32_t` 四栏。
- **主张者**：j-effect（B7-a）；B7a 报告「未完成 5」已披露「四栏计数不做防回绕/饱和」。
- **反例**：**找到（构造可达）**。按 A5 既有先例（`adv_report_checked_drift.c` §5「直接构造等价终态 + 再调 API」）：
  1. `residual = UINT32_MAX`（等价于已记录 2^32-1 次「撤了但有残留」）→ `lv_rollback_verdict == PROBLEM`；
  2. 再调一次 `lv_rollback_residual` → `residual == 0`（uint32 回绕），`lv_rollback_verdict` 翻为 **LEGAL** —— 「非空」被表示成「空」；
  3. `skipped` / `refused` 同形；`undone` 回绕不影响判定（不参与）。
- **搜索范围**：四栏逐栏取 `UINT32_MAX-1` / `UINT32_MAX` 两个边界 + 一次 API 自增；断言回绕前判定单调（UINT32_MAX-1 → UINT32_MAX 仍 PROBLEM），回绕那一格按 uint32 算术归零。
- **独立工具**：公开结构体终态构造 + API 自增（A5 先例；不需要 4×10^9 次真实循环，也不触碰实现内部）。
- **处置（请求协调者裁定）**：规格未规定饱和；B7a 已把它列为未完成第 5 条（「加饱和属于投射增义」）→ 本包**不判新缺陷**，登记 **U-1（假绿面 + 已披露限制）**。若协调者裁定要修（饱和或「非零粘滞」），本用例需同步改为红；当前用例钉住的是「回绕算术事实」而非「必须饱和」。

### E-5 `validate` 不改写入参

- **被证伪主张**：`effect.c` L32-33「全部函数为纯函数，不写写入参（`lv_effect_validate` 由单测逐字节比对证明）」。
- **主张者**：j-effect（B7-a）。
- **反例**：**未找到**。0 处。
- **搜索范围**：矩阵 480 格每格调用前存快照、调用后 `memcmp` 全结构（含填充，测试内先 `memset(0)` 再显式赋字段，使填充位可判）；随机差分 20000 组同样逐字节比对；覆盖 `LV_OK` / `E_OUT_OF_SCOPE` / `E_INTERNAL` 三条返回路径。
- **独立工具**：逐字节快照比对 + xorshift64 随机输入。

---

## 3 B7-b 日志 / 恢复 / 待定清单（主张者 j-journal）

### J-1 日志是索引不是事实（逐条探测 + 四态分派）

- **被证伪主张**：`journal.c` L11-31 + L362-385：日志不能判事实；`lv_recover` 对每条索引条目调用一次 probe，按 probe 返回分派：DONE/NOT_STARTED → passes、HALF → failures（D-018）、UNKNOWN → unknowns（不降格）、闭集外 → unknowns + `E_INTERNAL`；不存在「日志里有记录就直接当已完成」的路径（`recovery.h` L114-130）。
- **主张者**：j-journal（B7-b）；规格 §9.1/§9.2/§13.0/§13.10；裁定 D-018；`audit/report-B7b.md`。
- **反例**：**未找到**。0 处。
- **搜索范围**：
  1. **5 条记录 / 5 条 HALF**：断言 `passes=0`、`failures=5`、`unknowns=0`、投影 PROBLEM（D-018 回归钉）；同时断言 probe 调用数 == 5 且每条 op_id 恰探一次 —— 一个「把日志当事实」的实现会报 passes=5、calls=0，两处断言都会红。
  2. **8 条混合事实**（DONE/NOT_STARTED/HALF/UNKNOWN 各 2）：passes=4、failures=2、unknowns=2、I-R3 成立、投影 PROBLEM（失败吸收未知只在投影层）。
  3. **全 DONE → LEGAL**（能确定时必须确定，不是无脑 PROBLEM）；**全 UNKNOWN → unknowns=N、failures=0、UNDECIDABLE**（不降格）。
  4. **「日志有记录但实际未开始」**：4 条 NOT_STARTED → passes=4 且 probe 被逐条调用 4 次（不得假设 DONE）；配合 (1)(2) 证明实现没有跳过探测。
  5. **闭集外 probe 返回**（`OP_STATE__COUNT` / 7 / -3）：unknowns=3、failures=0、`E_INTERNAL`、UNDECIDABLE（不冒名确定状态）。
  6. **REC_PENDING 条目照常探测**：pending 条目 + any 条目 → calls=2（不因待定而跳过）、warnings=1、投影仍由 UNKNOWN 支配为 UNDECIDABLE（warning 不改变三态）。
  7. **END 与事实不一致**（3 条 HALF 事实 + END）：按 D-016 断言 0 次探测、expected=0、LEGAL；作为 U-8 已裁定边界输出 NOTE，不计反例。
  8. 随机差分：1500 轮随机日志（0..11 条、四策略格、随机 END、随机事实含闭集外）与独立 oracle 逐字段比对（`adv_journal_fuzz.c`，见 J-3 行）。
- **独立工具**：probe 按 **op_id 查事实表**（不依赖调用顺序）；期望计数由本文件独立计算；`adv_journal_fuzz.c` 用独立 `model_recover`（按 §9.5/§13.0/D-018 重写）随机差分。主张者工具是单测脚本 + 10 组删检查变异，本包未复用其 `probe_ctx`/`eff_in`/`eff_out` 辅助。

### J-2 probe 必填

- **被证伪主张**：`journal.c` L14-16 + L320-334：`probe==NULL` 一律 `E_INTERNAL`；日志可用 → 报告 `expected=条目数 / checked=0` → 投影 PROBLEM；日志不可用 → 记一条 unknown → UNDECIDABLE；「不存在不调 probe 也返回 LV_OK 的路径」（END 豁免见 D-016）。
- **主张者**：j-journal（B7-b）；规格 §9.1 / §13.1（I-R1）；D-016。
- **反例**：**未找到**（针对「probe 必填」与「报告不得落在 LEGAL（有条目时）」）。0 处。边界 U-2 见 §4。
- **搜索范围**：
  1. 3 条条目 + `probe=NULL`：`E_INTERNAL`、`expected=3`、`checked=0`、三栏全零、投影 PROBLEM（报告先被 0xA5 污染，检验错误路径确实重写报告）。
  2. **END 日志 + `probe=NULL`**：仍 `E_INTERNAL`、报告非 LEGAL —— 断言 D-016 的 END 短路不得先于「probe 必填」。
  3. `journal=NULL`：`E_INTERNAL`；报告 expected=0/checked=1/unknowns=1、UNDECIDABLE（不降格为 LEGAL/PROBLEM）。
  4. `rpt=NULL` / `arena=NULL`：`E_INTERNAL`；报告可判（arena 非法但日志可用 → expected=count、checked=0 → PROBLEM）；无崩溃。
  5. **空日志 + `probe=NULL`**：仍 `E_INTERNAL`（「一律」成立）；但报告投影 LEGAL（§13.1 expected=0 例外）→ 输出 **U-2** NOTE，不作为反例（主张原文只要求「一律 E_INTERNAL」，实现满足；「报告不得 LEGAL」只覆盖有条目的情形）。
  6. 所有错误路径后日志 count/END/op 内容不变、arena 用量不变（参数校验先于探测，不分配）。
- **独立工具**：自写参数校验期望矩阵（journal 有效/无效 × 条目数 0/3 × probe 有/无 × rpt 有/无 × arena 有/无）；`size_t` arena 用量快照；未复用单测 helper。

### J-3 逐条探测（调用数 == 条目数，无跳过路径）

- **被证伪主张**：`journal.c` L16-18「对每条索引条目都调用一次 probe，不跳过、不缓存、不假设」；`recovery.h` L114「恢复一次：对每条索引条目调 probe」；`journal.c` L389-392「每条索引恰记一次 -> checked == expected」。
- **主张者**：j-journal（B7-b）；规格 §9.1/§9.2；§14.5 I-R1。
- **反例**：**未找到**。0 处。
- **搜索范围**：
  1. **150 条条目**（跨 `LV_JOURNAL_CHUNK=64` 的块链边界，2 个满块 + 1 个半块）：`probe` 调用数恰 150、每条 op_id（按 multiset 判据，不依赖遍历顺序）恰被探一次、无越界 op_id、user 指针原样传递；`expected=checked=150`。
  2. **全 HALF**：`failures=150` —— 任何跳过都会让 failures < 150，同时让 calls != 150（双判据）。
  3. **连续两次恢复**：第二次重新探测 150 次（不缓存），两次报告六字段完全相同。
  4. **空日志**：0 次 probe、expected=0、checked=0、LEGAL（§13.1 例外）。
  5. **END 日志**：0 次 probe、expected=0、checked=0、LEGAL（D-016）。
  6. **混合事实 150 条**（按 i%3/i%5 优先级生成 done=50/half=80/unknown=20）：三栏计数与独立期望逐一相等、I-R3 成立、每条 op_id 恰探一次。
  7. 随机差分：1500 轮随机日志（0..11 条、随机 END、随机事实含闭集外）与独立 oracle 逐字段比对 expected/checked/passes/failures/unknowns/warnings/投影/返回码/探测计数/每条 seen 次数（`adv_journal_fuzz.c`）。
- **独立工具**：multiset 指纹（对每条日志条目在 probe 记录中做线性匹配计数，不依赖顺序）；独立随机 oracle（`model_recover`）。主张者的判法是单测中按指针顺序逐条断言 + 10 组变异，本包改为「顺序无关的 multiset + 随机差分」，工具不同源。

### J-4 恢复只读

- **被证伪主张**：`journal.c` L17-20 + `recovery.h` L126-130「恢复是只读 + 记账：不移动、不删除、不追加日志条目、不写日志任何字节、不分配（arena 用量不变）；返回后 lv_journal_count 不变」；§14.6 I-S2（日志只追加）。
- **主张者**：j-journal（B7-b）；规格 §9.1/§14.6 I-S2/§9.11（等价尺度）。
- **反例**：**未找到**。0 处。
- **搜索范围**（恢复前后逐项快照比对）：
  1. 4 条条目（含 1 条 REC_PENDING）：`count`、`has_end`、`task_id`、每条的 `op_id` **指针身份 + 字符串内容**、每条的 `lv_effect` 逐字节快照、`lv_arena_used`。
  2. 连续两次恢复：六字段读数完全相同 + 上述快照全不变。
  3. **错误路径**：`probe=NULL`、probe 返回闭集外造型 —— 日志快照与 arena 用量仍不变（「错误也要只读」）。
  4. **probe 在恢复中调用只读观测接口**（`lv_journal_count/has_end/op_at/effect_at/task_id`）—— 合法调用方行为，日志仍不变。
  5. **END 日志**：不探测、不改 END 标记，快照不变。
- **独立工具**：`journal_snap` 规范快照（指针 + 内容 + effect 字节 + arena 用量）；`extern lv_journal_task_id` 观测内部诊断面（B1 先例）；未复用单测的 `test_recover_readonly` helper。

### J-5 HALF 记 failures —— D-018 回归钉

- **被证伪主张**：`recovery.h` L116-124 + `journal.c` L368-373：`OP_HALF` 计入 **failures**，不是 passes；理由：5 条 HALF + 零 unknown 若记 passes 会投影 LEGAL（宣布恢复完成而实际 5 个半成品），是 §13.10 第 2 类假绿。
- **主张者**：j-journal（B7-b）；裁定 **D-018**（协调者 2026-12-09）；`audit/collab-ledger.md`「B7 第 2 轮」。
- **反例**：**未找到**。0 处。
- **搜索范围**：5 条记录 × 5 条 HALF：断言 `passes==0`、`failures==5`、`unknowns==0`、`checked==expected==5`、投影 `TRI_PROBLEM`；对照组全 DONE → 投影 LEGAL（能确定时必须确定，不是无脑 PROBLEM）；混合 8 条中 2 条 HALF → failures=2；150 条 HALF → failures=150。变异 J1（`lv_report_fail`→`lv_report_pass`）被本用例检出（exit 1）。
- **独立工具**：按 op_id 查事实表的 probe（不复用单测 `probe_plan` 的「按调用序取 states」）；独立期望计数。

### J-6 UNKNOWN 不降格

- **被证伪主张**：`recovery.h` L123 + `journal.c` L374-377：`OP_UNKNOWN` 计入 unknowns，**不得**降格为失败（§13.0「无法判定不得因更严重而降格」）；闭集外造型记 unknown + `E_INTERNAL`（也不当确定状态/失败）。
- **主张者**：j-journal（B7-b）；规格 §13.0。
- **反例**：**未找到**。0 处。
- **搜索范围**：全 UNKNOWN（3/4 条）→ `failures=0`、`unknowns=N`、UNDECIDABLE；8 条混合中 2 UNKNOWN → failures=2（只由 HALF 贡献）；`OP_STATE__COUNT`/(7)/(-3) → unknown 且 `E_INTERNAL`、failures=0、UNDECIDABLE；变异 J2（`lv_report_unknown`→`lv_report_fail`）被检出。
- **独立工具**：同上（op_id 事实表 + 独立期望）。

### J-7 待定清单唯一来源（seed 过滤 + impact 必填）

- **被证伪主张**：`recovery.h` L132-146 + `journal.c` L545-579：待定清单唯一来源是 REC_PENDING（2x2 右下角）；`lv_unresolved_seed` 只注入 policy==REC_PENDING 的条目、按其 `effect.impact` 记；`impact==0`（未声明）一律 `E_OUT_OF_SCOPE` 且**不静默跳过**（fail-fast，已注入保留）；resolution 只允许三值；回填未知 op_id → `E_STALE_HANDLE`；查询未知 op_id → `RES__COUNT` 哨兵（不冒充 `RES_UNKNOWN`）。
- **主张者**：j-journal（B7-b）；规格 §9.5/§9.6/§9.7；裁定 D-015/D-017；G55。
- **反例**：**未找到**（seed 路径与消费条件全部成立）。0 处。接口/规格边界见 U-5..U-7。
- **搜索范围**：
  1. 2x2 四格各一条：seed 后 `count==1`、唯一条目是右下角 `op.pend`、impact 24 原样透传、初始 `RES_UNKNOWN`；其余三格查询均 `RES__COUNT`（未进清单）。
  2. 二次 seed：重复键 `E_INTERNAL`、清单不重复计数；NULL 参数 `E_INTERNAL`。
  3. **impact==0**：坏条目在前 → `E_OUT_OF_SCOPE`、清单 0 条（不静默跳过）；好条目在前 → `E_OUT_OF_SCOPE`、清单保留前缀 1 条、坏条目之后的条目未被注入（fail-fast 语义）；`add(impact=0)` 同码。
  4. **容量不足**：3 条待定 / 容量 2 → `E_ARENA_FULL`、保留前 2 条 op/impact 正确。
  5. resolve/result：未知回填 `E_STALE_HANDLE` 且不创建；未知查询 `RES__COUNT`；非法 resolution（`RES__COUNT`/9/-1）→ `E_INTERNAL` 且原值不变；三值逐一可回填、后写为准、条目间不串扰；越界观测面按哨兵返回。
  6. 随机差分：1200 轮随机日志（0..11 条、四策略格、随机 impact 含 0、随机容量 1..8）与独立 seed oracle 比对返回码/清单内容/顺序/impact/初值；再随机 5 次 resolve/result（含非法 resolution、缺失 op）与独立 oracle 比对；重复 seed 依「已注入清单 + add 语义」模型比对返回码与条数（`adv_journal_fuzz.c`）。
  7. 接口边界（NOTE、U 项）：add 路径可注入任意条目（U-7）；END 日志 seed 仍注入（U-6）；日志重复 op_id 使 seed 重复键 `E_INTERNAL`（U-5）。
- **独立工具**：独立 `model_seed`（过滤/缺 impact/重复键/容量顺序按接口契约重写）；前缀/容量断言；probe/oracle 与单测 helper 无共享。变异 J3（seed 去掉 policy 过滤）、J4（add 接受 impact 0）均被本用例检出。

### J-8 `checked == expected` 与损坏路径

- **被证伪主张**：`journal.c` L33-38「expected = 索引条目数；checked = 调过 probe 的条目数；每条索引恰记一次 -> checked == expected 恒成立（结构性，非约定）；只有块链与 count 不一致（内存损坏）才不成立，此时显式报错，绝不把 checked 漂移的报告以 LV_OK 放出去」+ L389-395。
- **主张者**：j-journal（B7-b）；规格 §13.1/§14.5 I-R1/I-R3。
- **反例**：**公开正常路径未找到**；**两条边界反例（U-3、U-4），不判违规（主张未覆盖/接口未约定）**：
  1. **U-3（白盒内部损坏，B5v F1 方法论）**：把 `struct lv_journal` 的 `count` 与块链调成不一致（count=3/链=1；count=0/链=1；head=NULL/count=1）后调用 `lv_recover`：返回 **`E_INTERNAL`**（主张要求的「不以 LV_OK 放出去」**成立**），但报告出现 `checked(1) != expected(3)`，且 `lv_report_project` 对前两种损坏投影 **LEGAL** —— 即「错误返回 + 报告合法读数」的判定面假绿。主张原文只承诺返回码，不承诺报告投影；是否要求错误路径同时污染报告，需协调者裁定（类比 B5v U-12 的处置）。
  2. **U-4（probe 副作用/重入，公开 API）**：probe 在恢复中向同一日志 `append` 一条 → `lv_recover` 返回 **LV_OK** 且 `checked(2) != expected(1)`（恢复范围被 probe 扩张）。接口未约定 probe 必须只读/无重入（`recovery.h` 只声明 probe 是「探测函数」）；正常 probe 无此路径。若要求结构不变量在恶意回调下也成立，需在 `recovery.h` 写调用方义务或在循环前快照 count 并比对。
- **搜索范围**：
  1. 公开路径规模 0/1/5/70/150 条：`checked==expected==count`、I-R3 成立、probe 调用数==count、全 DONE → LEGAL。
  2. 公开错误路径：`probe=NULL`（3 条）→ expected=3/checked=0、`checked != expected` 可观测、投影 PROBLEM（非假绿）。
  3. 白盒损坏 A/B/C（见上）：逐项断言返回码 `!= LV_OK`、checked/expected 漂移可观测、越界观测面不崩溃；并断言「不存在 `(err==LV_OK && checked!=expected)`」。
  4. probe 副作用 A/B：记录观测值并输出 NOTE，不判失败（接口未约定）。
  5. 随机差分：1500 轮随机日志 + 随机事实（含闭集外）与独立 oracle 比对全部报告字段与返回码；独立 oracle 同样要求 checked==expected（正常路径）（`adv_journal_fuzz.c`）。
- **独立工具**：白盒 `#include "../../src/kernel/journal.c"`（B5v 先例：实现字段漂移直接编译失败，而不是静默 SKIP）；公开路径用独立期望；损坏注入逐字段构造；未复用 `tests/unit/test_journal.c` 的 `report_consistent` helper。变异 J8（删除最终一致性检查）被白盒变体用例检出（exit 1）。

### J-9 END 当事实的裁定边界（D-016）

- **被证伪主张**：`recovery.h` L81-87「有 END 的任务不需要恢复：`lv_recover` 返回 LV_OK、expected=0、不调 probe」；理由：END 决定「工作集为空」，不是拿日志判每条操作状态。
- **主张者**：j-journal（B7-b）；裁定 **D-016**（协调者）；规格 §10.4。
- **反例**：**该断言本身成立（0 处）**；但它是「日志当事实」的**唯一公开入口**，构造了日志与事实不一致的输入：3 条记录 + 事实 3 条 HALF + END → `calls==0`、expected=0、checked=0、LEGAL。若 END 被提前写入/伪造，恢复会静默跳过本应恢复的半成品 —— 这正是任务要求的「日志当事实」假绿场景，但 **D-016 已裁定**，因此登记为 **U-8（已裁定边界，不计反例）**，不计缺陷。
- **搜索范围**：3 条 HALF 事实 + 已 END；断言 0 次 probe、expected=0、LEGAL、LV_OK；与 `journal.c` 参数校验次序（probe NULL 时 END 不短路）合并覆盖（J-2 第 2 点）。
- **独立工具**：op_id 事实表 probe（若被调用会返回 HALF）+ 调用计数；同 J-1。

---

## 4 未判定项与不计反例的边界（诚实登记）

| # | 项 | 原因 / 处置 |
|---:|---|---|
| **U-1** | 四栏 `uint32_t` 计数回绕：第 2^32 次自增把非空变 0 → verdict LEGAL | **假绿面 + 已披露限制**。构造可达（A5 先例「等价终态 + API」）；需恰好 2^32 次计数，规格未规定饱和，`report-B7a.md`「未完成 5」已明示不做防回绕。**不计新缺陷**；`adv_effect_counter_wrap.c` 钉住边界算术。若裁定要修（饱和/粘滞），该用例需同步改红。 |
| **U-2** | 空日志 + `probe=NULL`：返回 `E_INTERNAL` 但报告投影 LEGAL（`expected=checked=0`） | **公开 API 可达的「错误返回 + 合法读数」**。§13.1「expected=0 时 LEGAL 合法」使然；主张原文只要求 probe 必填「一律 E_INTERNAL」，实现满足。「反例」不成立，但建议裁定：空工作集可改返 LV_OK（无需 probe），或参数错时报告记一条 unknown（与 `journal.c` L320-334 的「避免假绿」目标一致）。 |
| **U-3** | 白盒内部损坏（count/块链不一致）路径：`lv_recover` 返回 `E_INTERNAL`，但报告 `checked != expected` 且投影 LEGAL | 实现承诺「不以 LV_OK 放出去」**成立**；报告投影未承诺。若项目以「报告投影」为判定面，这是判定面假绿。建议协调者裁定是否要求错误路径污染报告（类比 B5v U-12「先回滚再验证」的收窄处置）。需内存损坏/白盒注入才可达（公开 API 不可达）。 |
| **U-4** | probe 在恢复中 `append`：`lv_recover` 返回 LV_OK 且 `checked(2) != expected(1)`（恢复范围扩张） | 接口未约定 probe 只读/无重入（`recovery.h` 只说「探测函数」）。正常 probe 无此路径。建议在 `recovery.h` 写明调用方义务（probe 必须无副作用），或在循环前快照 count 并在末尾比对 expected==快照值。**未判定**。 |
| **U-5** | 日志允许重复 `op_id`（append 不去重），seed 遇重复 pending → `E_INTERNAL`（首条已注入后失败） | 规格未定义重复条目语义。显式报错、不静默跳过（不是假绿），但「从日志机械重建待定清单」对含重复 op_id 的日志不成立。建议登记缺口（`lv_journal_append` 未声明唯一性）。 |
| **U-6** | 同一 END 日志：`recover` 判工作集为空（expected=0/LEGAL），`seed` 仍注入待定条目 | 接口未定义 seed 是否应看 END。**过度上报方向**（不是假绿）；同一日志两口径不一致，建议登记缺口或明确「END 后 seed 不再注入」。**未判定**。 |
| **U-7** | `lv_unresolved_add` 无 effect 参数 → 绕过 seed 可直接注入非 REC_PENDING 条目 | **接口级限制**（`recovery.h` L50-54 已写明 add 收不到 effect/journal，「唯一来源」由 seed 结构保证；D-015 补 seed 即为补此缺口）。**过度上报方向，不产生假绿**；不计缺陷。 |
| **U-8** | END 被当作事实：有 END 的日志即使事实是 HALF，也不探测、expected=0、LEGAL | **D-016 已裁定**（END 决定工作集边界，不判每条状态）。构造了「日志与事实不一致」输入（3 条 HALF 事实 + END → 0 次探测），但属已裁定边界；若 END 被提前写入即假绿。**不计反例**。 |
| **U-9** | 四栏全零无法区分「本就不需要撤」与「撤销根本没执行」（四栏不设总数） | `audit/spec-gaps.md` **G49 已登记**（待补），§9.8 明文不设总数是规格选择。本包只输出 NOTE，**不重复计缺陷**。 |
| **U-10** | `lv_effect_validate` 无登记表参数，无法校验「未登记即视为不可逆/处置可执行」 | **G45 已登记**（待补）；B7a 的 C-5/C-6 已自述。本包矩阵只判结构自洽，**不重复计缺陷**。 |
| **U-11** | `lv_report` 只有 passes/failures/unknowns 三栏计数、无 per-item 身份：DONE 与 NOT_STARTED 都记 passes，HALF 只给计数不给 op_id；调用方无法定位半成品（只能盲撤或盲续） | **派单明示「不要当成缺陷报」**。本包仅指出假绿场景：D-018 后「5 HALF + 0 unknown」能正确投影 PROBLEM（不会假绿），但调用方拿到非 LEGAL 后没有 per-item 明细定位；可能诱导整栈盲目回滚（撤掉 DONE 的效果）。定位属 B7 收尾层（§9.12 finalize），日志仍在（本层不删除日志正是为此，见 `report-B7b.md` G.1）。**不计缺陷**。 |
| **U-12** | 索引可丢失：recover 只检查日志中存在的条目，缺失条目不可见 → LEGAL | §9.1「索引本身可以丢失，只要事实还在，索引就能重建」未要求本层从事实重建索引；本层无此载体（G42/持久层职责）。**接口边界，未判定**。 |
| **U-13** | 并发/多线程：journal/unresolved 无锁，线程模型未定 | 与全仓其它模块一致（`collab-ledger` 开放决策 ③）；本包全部用例为单线程定序。**未判定**。 |

---

## 5 测试敏感度（变异证据，证明「ADV PASS」不是恒真）

> 判据：删掉一条关键检查 → 对应 `adv_*.c` 必须变红；无关用例保持绿。
> 变异体在 `%TEMP%\b7v-mut\`（临时，不入仓；`make clean` 不影响该目录）；源码零改动（`src/` 哈希变异前后一致）。汇总另存 `%TEMP%\b7v-mutation.txt`。

| 变异 | 删/改的关键检查（单点源码替换） | 目标 `adv_*.c` | 结果 |
|---|---|---|---|
| E1 | `validate` 界内「不得带 compensation」检查删除 | `adv_effect_disposition_matrix` | **DETECTED**（exit 1） |
| E2 | `validate` 界外「不得带 undo 证据」检查删除 | `adv_effect_disposition_matrix` | **DETECTED** |
| E5 | `validate` 界内「必须有 undo 证据」检查删除 | `adv_effect_disposition_matrix` | **DETECTED** |
| E3 | `verdict` 忽略 `refused`（只查 skipped） | `adv_effect_rollback_verdict` | **DETECTED** |
| E4 | 策略表把 REC_REPLAY 降成 REC_QUERY_FIX（四格不互异） | `adv_effect_table_boundary` | **DETECTED** |
| J1 | `OP_HALF` 改记 passes（D-018 前行为） | `adv_journal_log_vs_fact` | **DETECTED** |
| J2 | `OP_UNKNOWN` 改记 failures（降格） | `adv_journal_log_vs_fact` | **DETECTED** |
| J5 | REC_PENDING 条目不探测（跳过） | `adv_journal_log_vs_fact` | **DETECTED** |
| J3 | seed 不按 REC_PENDING 过滤（来源不唯一） | `adv_journal_unresolved_source` | **DETECTED** |
| J4 | `add` 接受 impact==0（静默跳过变体） | `adv_journal_unresolved_source` | **DETECTED** |
| J6 | 删除 END 豁免（已完成任务仍探测） | `adv_journal_probe_each_entry` | **DETECTED** |
| J7 | `probe=NULL` 参数错分支返回 LV_OK | `adv_journal_probe_mandatory` | **DETECTED** |
| J8 | 删除恢复末尾 `checked != count` 一致性检查 | `adv_journal_checked_expected`（白盒变体） | **DETECTED** |

**对照组**（变异体 + 无关用例，应仍绿）：`E1` + `adv_effect_rollback_verdict` exit 0；`J1` + `adv_journal_readonly` exit 0；`J3` + `adv_journal_readonly` exit 0；`J8` + `adv_journal_probe_each_entry` exit 0。
例外 1 条：`J6` + `adv_journal_readonly` exit 1 —— read-only 用例也覆盖 END 日志「不探测」的同一个断言，属**共享判据**而非误导性红；已在表中如实记录。

**说明**：变异测试的用途是发现本包用例的洞，不是把主张者的检查抄一遍。本包变异体由「本包自己写的 `adv_*.c`」判定，与 B7a/B7b 的「单测 + 自己的负例」判定链不同源。

---

## 6 独立性与可复现声明

| 项 | 内容 |
|---|---|
| 反例来源独立 | 本包不写业务代码、不改 `src/` 与任何 `.h`、不改 B7a/B7b 的 `tests/unit/`/`tests/negative/`；12 个 `adv_*.c` 全部新建。 |
| 与主张者的工具差异 | 主张者：手写单测（954 + 790 checks）+ 负例 + 自建「删检查」变异（16 + 10 组）。本包：独立 oracle 函数（按规格/接口契约重写，不复用实现分支）、按 op_id 查事实表的 probe（不依赖调用顺序）、multiset 探测指纹、白盒损坏注入（`#include` 实现源，B5v 先例）、确定性随机差分（1500 + 1200 轮）、本包自建 13 组变异敏感度。 |
| 可复现 | 固定 PRNG 种子：effect `0xB7EFFEC7` / `0xB7C0FFEE`；journal `0xB7B0FEED` / `0xB7C0DEAD`。`mingw32-make clean test` 即可复跑（06:26:15→06:28:05，exit 0）。基线日志 `%TEMP%\b7v-baseline.log`、最终日志 `%TEMP%\b7v-final.log`、变异汇总 `%TEMP%\b7v-mutation.txt`、变异体 `%TEMP%\b7v-mut\`。 |
| 未找到 ≠ 成立 | 每条「未找到反例」只覆盖该条「搜索范围」列出的输入/路径/断言；范围外（尤其 U-1..U-13）未判定。**任何一个「未找到」都不构成本包对主张成立的证明。** |
| 失败用例的处置 | 本包 12 个用例当前**全部 ADV PASS**（实现正确时 exit 0），无红点；U-1/U-3/U-4 的现象以 NOTE 输出（不计缺陷、不改实现）。若协调者把其中任一项裁定为缺陷并要求修复，对应用例需改为断言失败（预计 `adv_effect_counter_wrap` / `adv_journal_checked_expected` 两处）。 |

---

## 7 「未找到反例」的边界

本报告共 **14 条主张/子主张**（E-1..E-5、J-1..J-9）：
- **11 条在搜索范围内完全未找到反例**（E-1/E-2/E-3/E-5、J-1/J-2/J-3/J-4/J-5/J-6/J-7）；
- **1 条找到构造可达现象但归入已披露限制**（E-4 → U-1：计数回绕，规格未规定饱和，B7a 已披露为未完成第 5 条）；
- **2 条「公开路径未找到反例、边界输入域有观察」**：
  - J-8：正常公开路径 `checked==expected` 恒成立；U-3（白盒内部损坏）+ U-4（probe 副作用）找到「报告投影 LEGAL 但 checked != expected」的边界，主张承诺的「不以 LV_OK 放出去」仍成立，未判定是否要求报告同时污染；
  - J-9：END 断言本身成立；U-8（END 被当作事实）是已裁定边界（D-016），构造的 HALF 事实被静默跳过，不计反例。

**没有发现任何「正常公开输入下违反 B7a/B7b 明确承诺」的反例。** 本包的 12 个对抗用例已全部进入 `tests/adversarial/` 基线（`mingw32-make test` 自动覆盖），可作为 B7 的回归钉长期保留。
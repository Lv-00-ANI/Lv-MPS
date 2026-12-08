# report-B5b · 自举（六步 A-F、统一流程、A0-A3 四判据）

| 字段 | 值 |
|---|---|
| `package` | B5-b 自举：实现 `src/meta/boot.h` 全部 14 个函数（规格 §8.9 / §8.10 / §8.11 / §1.4） |
| `论域版本` | `DOMAIN-1`（audit/domain-registry.md；规格 LV-MPS-ENG-SPEC-001@v1.2） |
| `可写文件` | 实际改动 11 个文件（逐个列出；`src/meta/boot.h` **未改**，接口头冻结）：<br>src/meta/boot.c<br>tests/unit/test_boot.c<br>tests/negative/neg_boot_a0_false_green.c<br>tests/negative/neg_boot_a1_false_green.c<br>tests/negative/neg_boot_a2_false_green.c<br>tests/negative/neg_boot_a3_false_green.c<br>tests/negative/neg_boot_abort_after_commit.c<br>tests/negative/neg_boot_abort_residue.c<br>tests/negative/neg_boot_state_ungoverned.c<br>tests/negative/neg_boot_step_skip.c<br>audit/report-B5b.md |
| `命令` | 1) `mingw32-make clean test`（工作目录 `C:\Users\xingg\Desktop\lv-MPS`；构建锁为修复后的 `scripts/build-lock.sh`，owner PID = recipe shell，commit `8258876`）<br>2) 变异测试（临时工作区 `%TEMP%\b5b`，不入仓）：对 `src/meta/boot.c` 的副本施加单点变异 → `cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc -c mut<N>_boot.c -o mut<N>_boot.o` → `cc ... tests/unit/test_boot.c mut<N>_boot.o libbase.a -o mut<N>_test_boot.exe`（配对/对照负例同法链接）→ 运行并记录 exit。`libbase.a` 是仓库构建产物 `build/liblvmps.a` 的副本；仓库源码零改动（变异前后 `src/meta/boot.c` sha256 均为 `26A58F6B…03173576`）。 |
| `退出码` | `0`（最后一条命令 `mingw32-make clean test`；`$LASTEXITCODE = 0`） |
| `产物证据` | 日志尾部关键行（`%TEMP%\b5b\final6.log`，最后写入 2026-12-09 04:00:2x）：<br>`[unit] tests/unit/test_boot.c`<br>`test_boot: 302 checks, 0 failed`<br>`test_boot PASS (302 checks)`<br>`[negative] tests/negative/neg_boot_abort_after_commit.c`<br>`  OK: failed as expected`<br>`[negative] tests/negative/neg_boot_state_ungoverned.c`<br>`  OK: failed as expected`<br>`[negative] tests/negative/neg_boot_step_skip.c`<br>`  OK: failed as expected`<br>`[all tests passed]`<br>全量计数：unit 13 个 / negative 114 个 / adversarial 11 个；8 个 `neg_boot_*` 全部 `OK: failed as expected`；`test_handover: 1011 checks, 0 failures`、`test_headers: 0 failures`（集成树同时绿）。<br>产物时间戳：src/meta/boot.c @ 2026-12-09 03:33:21 size=13397；tests/unit/test_boot.c @ 03:58:30 size=25319；build/liblvmps.a @ 04:00:22 size=608310；build/test_boot.exe @ 04:00:25 size=403907。哈希：boot.c=`26A58F6B065F5C468FB96E51BF203DEC7CCF8C9E1BE9071856C9F3CF03173576`；test_boot.c=`3E97B98FAC6D2B3D22E35A3107040BA211F76297764426560C3DC80DEB164D96`。 |
| `不变量覆盖` | **§8.9 六步顺序推进**（载体 `lv_boot_advance`；判法：只允许 +1，跳步/重复/回退 → `E_NOT_READY`；负例 neg_boot_step_skip；变异 M6）；**§8.9 F 是登记点**（载体 advance 的 committed 门 + `boot_write_gate` + `lv_boot_abort`；判法：提交后拒绝推进/证据写入/abort，证据冻结；负例 neg_boot_abort_after_commit；变异 M8）；**§8.11 细节一**（载体 `lv_boot_note_state` / `lv_boot_state_key` / `lv_boot_check_a3` 的 state_key 门；判法：未记录 key 时 A3 不得 LEGAL；负例 neg_boot_state_ungoverned、neg_boot_a3_false_green；变异 M4）；**§8.11 细节二**（载体 `lv_boot_abort`：`b->cur = b->init` 整份恢复而不是 memset/删除；判法：abort 后 step 回 A 哨兵、四判据回 UNDECIDABLE、state_key NULL、二次 abort 幂等、回滚后重跑干净；负例 neg_boot_abort_residue；变异 M7）；**§1.4 A0-A3 四判据 + 取证纪律**（载体 check_a0..a3；判法：未验一律 UNDECIDABLE、确定的假判 PROBLEM、A2 只读外部 `conforms_old_spec`、A3 用 digest 比对；负例 a0/a1/a2/a3 四件；变异 M1/M2/M3/M5）；**§13.0 三态不降格 + spec-gaps D-15**（A1/A2 的确定假 → PROBLEM；A3 摘要相同优先 PROBLEM 于缺 state_key 的 UNDECIDABLE）；**§7.7 热路径零 malloc**（载体 boot.c 只用调用方 arena；判法：证据写入后 arena_used 在 advance/check/abort/name 路径不增长；单测 test_zero_alloc_hot_path；负例 neg_boot_abort_residue 断言 abort 不分配）；**原子失败**（载体 note_* 先分配成功再改状态；判法：arena 恰好耗尽 → `E_ARENA_FULL` 且 state_key NULL / A2/A3 仍 UNDECIDABLE；单测 test_evidence_atomic_on_arena_full）；**不可变优先**（载体 `boot_strdup`「新串 + 指针替换」，旧串不被改写；判法：note_state 覆盖后旧指针内容不变；单测 test_note_state_and_governed_domain）；**I2 稳健性**（NULL 对象 / 非法枚举 / 空串只返回错误码或 UNDECIDABLE，不崩溃；单测 test_initial_state / test_begin_validation / test_advance_rejects…）。<br>**界**：单线程、单进程内的六步事务记账层；真实 v0/v1 进程、S 的字节面、服务切换的运行时效果不在本层（见「未完成」5）。 |
| `违规样例` | 8 个必须失败样例（逐个列出，`mingw32-make test` 全部报 `OK: failed as expected`），逐条对应：<br>neg_boot_step_skip.c — §8.9：六步跳跃/重复/回退被接受；提交后仍可推进或写证据；回滚后重跑跳过 B<br>neg_boot_a0_false_green.c — A0：未 LOAD（A 起点 / abort 后）判 LEGAL；证据不足被降格成 PROBLEM；LOAD 后不判 LEGAL<br>neg_boot_a1_false_green.c — A1：无自检证据判 LEGAL；自检失败（ok=false）不判 PROBLEM；abort 后证据残留<br>neg_boot_a2_false_green.c — A2：无产物证据判 LEGAL；外部 `conforms_old_spec=false` 仍判 LEGAL/UNDECIDABLE；A2 用 digest 比对冒充（A2/A3 合流，双向）<br>neg_boot_a3_false_green.c — A3：未记录 state_key 仍判 LEGAL；逐字复制（摘要相同）不判 PROBLEM；缺 artifact/old_digest 判 LEGAL；用 conforms 代替 digest；abort 后残留<br>neg_boot_state_ungoverned.c — §8.11 细节一：state_key 未取回/旧 key 冒充新 key/abort 后残留/空 key 与 NULL key 被接受<br>neg_boot_abort_residue.c — §8.11 细节二：abort 后 step 停在 SERVE、证据残留、非幂等、abort 分配内存、回滚后重跑被旧证据污染<br>neg_boot_abort_after_commit.c — §8.9 F 的逆不在上下文内：提交后 abort 成功/被拒却有副作用/提交后仍写证据/提交前 abort 非幂等 |
| `未完成` | 1) **A0 无独立证据通道**：`boot.h` 未提供 `note_load_ok` 之类入口，A0 只能由「LOAD 步是否完成」承载，故本层 **A0 的 PROBLEM 不可达**（spec §1.4 的 A0 失败样例「清单缺字段」属 manifest/schema 层）。要落地 A0 的「形态合法」需扩接口或由流程层组合 schema 结论。<br>2) **`old_ver` / `new_ver` 无观测器、未参与任何判据**：接口注释说「用于 A2：产物必须符合旧版规格」，但 A2 的判定完全由外部 `conforms_old_spec` 承载，版本串只做身份记录（无 getter）。注释与可实现面不符，详见核对表第 10 条。<br>3) **提交门不强制四判据**：`lv_boot_advance(b, COMMIT)` 只检查顺序；「A0-A3 全 LEGAL 才允许提交」规格未写，本层不发明。若要求提交门，需流程层组合或改接口。<br>4) **真实 v0/v1 进程与运行时切换未覆盖**：本层是事务游标/证据记账层；`boot.h` 没有状态字节与服务槽参数，S 的字节面（blocks 的 payload/快照面，B3-b）与「切回原服务者」的执行入口都不在本包，两层未接线（须由集成层把 `note_state` 的 key 与受治理状态域绑定）。<br>5) **单线程假设**：六步游标与证据指针无锁；线程模型未定（台账开放决策 ③）。<br>6) **历史/日志未保留**：证据覆盖即丢旧值（abort 只回到 begin 旧值），不提供「判据被改写过」的审计轨迹；规格未要求。<br>7) **未写 audit/error-code-registry.md / audit/spec-gaps.md / audit/debt.md**（协调者写区）：本包无新错误码；新增发射点与 6 条缺口建议见下两节。<br>8) **未做跨进程/崩溃恢复**（§9）：boot 事务只在进程内内存态，进程死亡即消失。 |
| `降级说明` | 1) **提交后 abort = `E_NOT_READY`**：接口注释「任一步失败可回滚到起始状态」与规格 §8.9 六步表 F 的逆「反向提交（**不在上下文内**）」字面冲突；本实现按规格拒绝（不假装可逆），见核对表第 8 条与缺口 G-BOOT-4。负例 neg_boot_abort_after_commit。<br>2) **A3 额外要求 `state_key`**（派单口径「未记录 state_key 时 A3/接管相关判据必须判 UNDECIDABLE」）：取证纪律表只列 old_digest/artifact；「接管相关判据」的闭集接口未写，本实现取「A3 = 接管产物判据」的最保守读法，A2 不受 state_key 门限（与取证纪律表一致）。优先级按 D-15：**摘要逐字相同（确定的假）→ PROBLEM，先于缺 state_key 的 UNDECIDABLE**；若协调者裁定 A3 不以 state_key 为门，删 `lv_boot_check_a3` 的一处条件即回退（变异 M4 已覆盖该检查）。<br>3) **A0 由 LOAD 步承载**（见「未完成」1）：未 LOAD 判 UNDECIDABLE，LOAD 完成判 LEGAL；PROBLEM 不可达。<br>4) **`state_key` 只是「S 的受治理 key」字符串，不是 S 的字节**：接口无状态字节参数；本层只证明「S 的 key 被登记」，不能证明「S 的字节在快照面里」，后者由 blocks 的快照/payload 面承担（见「会破坏的三种情况」2）。<br>5) **证据可覆盖（提交前最后一次为准）**：接口无 append-only 语义，且 §8.11 细节二要求「逆回到旧值」——覆盖 + abort 整份恢复是同一机制的两面。风险见「会破坏的三种情况」1。<br>6) **六步游标原地推进（不可变优先的显式例外）**：事务游标语义；单线程；除 `state_key()` 返回的只读指针外不暴露内部别名，且该指针指向的串本身写入后不再被改写。其余可变状态（证据指针/标志）只在 API 函数内整份替换，不暴露引用。<br>7) **A 起点的表示（与协调者确认）**：`begin()` 对应 A（v0 在 boot_v0 下运行）；`lv_boot_step_of(begin)` 返回 **`BOOT__COUNT` 哨兵**（不是 `BOOT_STEP_LOAD`），因为 A 不在接口五步内。五个枚举值 = B..F；`step_name(BOOT__COUNT)="A_START"`；NULL 与 A 共用哨兵（该函数无错误通道）。`advance` 从 A 只接受 `BOOT_STEP_LOAD`。<br>8) **非法步形（≥BOOT__COUNT 或负值）→ `E_INTERNAL`**：非法入参，与状态机违规 `E_NOT_READY` 分开（跳步/重复/回退/提交后推进才是 E_NOT_READY）。<br>9) **字符串无任意长度上限**（版本/key/digest 只受 arena 容量限制）：arena 不足时 `begin` → NULL、`note_*` → `E_ARENA_FULL` 且原子零变更；`begin` 失败会留下已分配的 arena 记录（arena 不可回收，与 blocks.c 同）。<br>10) **不校验版本/digest 语义**（不校验 semver、不校验十六进制）：本层不发明语义（A2 定义权在外部）。<br>11) **无新错误码**：只发射既有闭集码 `E_NOT_READY(30)` / `E_INTERNAL(255)` / `E_ARENA_FULL(51)`；新增发射点见下节。 |

## A 起点约定（与协调者确认，防止下一个人误读接口）

| 项 | 约定 | 载体 |
|---|---|---|
| `lv_boot_begin` 对应哪一步 | **A 起点**（v0 在 boot_v0 下运行，不在接口内）—— begin 之后**尚未完成任何一步** | boot.c `lv_boot_begin`：`cur.step = -1` |
| begin 之后 `lv_boot_step_of` 返回什么 | **`BOOT__COUNT` 哨兵**，不是 `BOOT_STEP_LOAD`。五个枚举值 = B/C/D/E/F | `lv_boot_step_of`：`step < 0 → BOOT__COUNT` |
| 哨兵的稳定名称 | `lv_boot_step_name(BOOT__COUNT) = "A_START"`；其余非法造型 → `"UNKNOWN_STEP"`（非 NULL、不冒名五步） | `lv_boot_step_name` |
| begin 之后的第一次 advance | 只接受 `BOOT_STEP_LOAD`（B）；其余一律 `E_NOT_READY` | 单测 test_advance_rejects_skip_repeat_backwards |
| NULL 与 A 的关系 | 共用哨兵（step_of 无错误通道；check_*(NULL) 一律 UNDECIDABLE，不判 LEGAL） | 单测 test_initial_state |

## 接口覆盖（`src/meta/boot.h` 全部 14 个函数）

| 函数 | 单测（tests/unit/test_boot.c） | 必须失败样例 |
|---|---|---|
| `lv_boot_begin` | test_begin_validation / test_initial_state / test_evidence_atomic_on_arena_full | （入参非法/arena 不足为单测边界；无对应「检查」，不单列负例） |
| `lv_boot_advance` | test_advance_sequence / test_advance_rejects_skip_repeat_backwards | neg_boot_step_skip |
| `lv_boot_step_of` | test_initial_state / test_advance_sequence | neg_boot_step_skip（跳步后游标） |
| `lv_boot_note_state` | test_note_state_and_governed_domain / test_evidence_atomic_on_arena_full | neg_boot_state_ungoverned |
| `lv_boot_state_key` | test_note_state_and_governed_domain / test_abort_restores_start_values | neg_boot_state_ungoverned |
| `lv_boot_abort` | test_abort_restores_start_values / test_commit_is_irreversible | neg_boot_abort_residue / neg_boot_abort_after_commit |
| `lv_boot_check_a0` | test_initial_state / test_advance_rejects_skip_repeat_backwards | neg_boot_a0_false_green |
| `lv_boot_check_a1` | test_selfcheck_evidence_and_a1 | neg_boot_a1_false_green |
| `lv_boot_check_a2` | test_artifact_evidence_and_a2 | neg_boot_a2_false_green |
| `lv_boot_check_a3` | test_old_digest_evidence_and_a3 | neg_boot_a3_false_green / neg_boot_state_ungoverned |
| `lv_boot_note_selfcheck_ok` | test_selfcheck_evidence_and_a1 | neg_boot_a1_false_green |
| `lv_boot_note_artifact` | test_artifact_evidence_and_a2 / test_evidence_atomic_on_arena_full | neg_boot_a2_false_green |
| `lv_boot_note_old_digest` | test_old_digest_evidence_and_a3 | neg_boot_a3_false_green |
| `lv_boot_step_name` | test_step_names / test_initial_state | （名称表闭集/单射；非法造型返回哨兵，单测覆盖） |

单元测试共 **302 条断言**（`test_boot: 302 checks, 0 failed`）；四判据每条都有「证据不足必须 UNDECIDABLE / 确定时不得漏判」双方向用例。

## 接口注释 ↔ 规格原文逐条核对（派单硬要求）

> 结论：**发现 1 处接口注释与规格原文冲突、3 处接口注释暗示超出可实现面/空白**。逐条如下（左列 = `src/meta/boot.h` 注释原文要点，中列 = 规格原文位置与内容，右列 = 本实现处置）。

| # | 接口注释 | 规格原文 | 结论 / 处置 |
|---:|---|---|---|
| 1 | 「自举不是另一套机制，是元层的交接（S8.9）」 | §8.9「合并后的统一流程」；附录 A.6-8「自举同一流程，仅第 5 步可立即销毁」 | 一致 |
| 2 | 五步映射「1 新者加载 → 2 旧者序列化 S → 3 新者接管 S → 4 新者开始服务 → 5 旧者排空后销毁」 | §8.9 统一流程 1–5（逐字） | 一致 |
| 3 | 「唯一扩展：自举可立即销毁旧者（元协议无在途业务请求）」 | §8.9 原文（逐字） | 一致 |
| 4 | 「循环被时间顺序打破，不是被更强的逻辑打破」 | §8.10（逐字） | 一致 |
| 5 | 「四判据（S1.4）：A0 新版可被加载 / A1 新版可运行 / A2 产物符合旧版规格 / A3 产出不是逐字复制」 | §1.4 表格（四行逐字对应） | 一致 |
| 6 | 「逐步推进。步与步之间不得跳跃（返回 E_NOT_READY）」 | §8.9 统一流程是顺序 1–5 | 一致（本层实现 +1 顺序；非法步形另判 E_INTERNAL，见降级说明 8） |
| 7 | 「状态 S 的序列化/接管：S 必须进受治理域（否则 I-E 是恒真空断言）」 | §8.11 细节一：S 若游离局部变量则不在快照里，撤销校验假通过 | 一致；但「未记录 state_key 时哪些判据 UNDECIDABLE」规格与注释都未给闭集 → 缺口 G-BOOT-3（本实现取 A3 门限，见降级说明 2） |
| 8 | 「逆：**任一步**失败可回滚到起始状态」 | §8.9 六步表：F（提交）的逆是「**反向提交（不在上下文内）**」 | **不一致（字面冲突）**：F 之后不存在上下文内的逆，故 `abort(committed)` 必须 `E_NOT_READY` 而不是回滚。本实现按规格；缺口 G-BOOT-4；负例 neg_boot_abort_after_commit |
| 9 | 「A2 必须由外部输入承载」（派单口径；头注释只写「产物符合旧版规格」） | §1.4 / §8.10：A2 是防循环论证的关键，新旧规格必须区分 | 一致（本实现 A2 只读 `conforms_old_spec`，不发明「什么算符合」） |
| 10 | 「old_ver / new_ver 是版本标识（**用于 A2**：产物必须符合旧版规格）」 | §1.4 A2 只要求「产物符合旧版规格」，未给版本串参数 | **注释暗示超出可实现面**：A2 判定完全由外部布尔承载，两串无 getter、不参与任何判据；缺口 G-BOOT-2 |
| 11 | 「A0 新版可被加载（形态合法）」+ 四判据取证纪律「A0 未 LOAD → UNDECIDABLE」 | §1.4 A0 失败样例「清单缺字段」（属 manifest/schema 层） | **空白**：接口无 A0 证据录入，本层 A0 只能 UNDECIDABLE/LEGAL，PROBLEM 不可达；缺口 G-BOOT-1 |
| 12 | 「lv_boot_step_of 返回 lv_boot_step」+「A 是起点，不在接口内」 | §8.9「A v0 在 boot_v0 下运行」（起点） | **空白**：A 无合法枚举值表示；本实现返回 `BOOT__COUNT` 哨兵（见「A 起点约定」）；缺口 G-BOOT-5 |

## 规则 → 单测 → 违规样例 对照

| 规则（编号） | 规格/契约 | 单测函数（tests/unit/test_boot.c） | 必须失败样例 | 变异 |
|---|---|---|---|---|
| R1 六步只允许 +1 顺序推进（跳步/重复/回退 → E_NOT_READY） | §8.9 | test_advance_sequence / test_advance_rejects_skip_repeat_backwards | neg_boot_step_skip | M6 |
| R2 F 是登记点：提交后拒绝推进/证据写入/abort，证据冻结 | §8.9 六步表 | test_full_pipeline_and_commit_freeze / test_commit_is_irreversible | neg_boot_abort_after_commit / neg_boot_step_skip | M8 |
| R3 状态 S 进受治理域：note_state 记录 key；未记录时 A3 不得 LEGAL | §8.11 细节一 | test_note_state_and_governed_domain / test_old_digest_evidence_and_a3 | neg_boot_state_ungoverned / neg_boot_a3_false_green | M4 |
| R4 逆回到旧值不是删除；abort 幂等、不分配、回滚后重跑干净 | §8.11 细节二 / A.7-6 | test_abort_restores_start_values / test_zero_alloc_hot_path | neg_boot_abort_residue | M7 |
| R5 A0：未 LOAD → UNDECIDABLE；LOAD 完成 → LEGAL | §1.4 A0 | test_initial_state / test_advance_rejects_skip_repeat_backwards | neg_boot_a0_false_green | M1 |
| R6 A1：无证据 → UNDECIDABLE；自检失败 → PROBLEM；通过 → LEGAL | §1.4 A1 | test_selfcheck_evidence_and_a1 | neg_boot_a1_false_green | M2 |
| R7 A2：完全由外部 `conforms_old_spec` 承载；与 A3 不合流 | §1.4 A2 / §8.10 | test_artifact_evidence_and_a2 | neg_boot_a2_false_green | M3 |
| R8 A3：digest 比对；逐字相同 → PROBLEM；缺证据 → UNDECIDABLE | §1.4 A3 | test_old_digest_evidence_and_a3 | neg_boot_a3_false_green | M5 |
| R9 三态不降格：证据不足 UNDECIDABLE；能确定时必须确定；确定的假支配不确定（D-15） | §13.0 / spec-gaps D-15 | 上述四判据全部用例 + test_note_state_and_governed_domain | neg_boot_a0/a1/a2/a3_false_green | M1–M5 |
| R10 证据写入原子：失败零变更（E_ARENA_FULL/E_INTERNAL） | §14.7 / 接口 | test_evidence_atomic_on_arena_full | neg_boot_state_ungoverned（空 key 被接受） | —（见注 1） |
| R11 热路径零 malloc：advance/check/abort/name 不分配 | §7.7 | test_zero_alloc_hot_path | neg_boot_abort_residue（abort 分配） | —（见注 1） |
| R12 NULL/非法枚举/空串稳健（不崩溃、不判 LEGAL） | §14.2 I2 | test_initial_state / test_begin_validation / test_advance_rejects_skip_repeat_backwards | 全部负例均含 NULL 路径 | — |
| R13 对象独立、证据不可变字符串（覆盖不改旧串） | 不可变优先 / 接口 | test_objects_are_independent / test_note_state_and_governed_domain | —（单测性质，无对应负例类） | — |

注 1：R10/R11 为「结构性性质」，无法用「删一条检查」表达成有价值的单点变异（删 arena 分配检查会让所有测试直接崩溃而不是定向变红）；它们由单测性质断言 + 负例（neg_boot_abort_residue 的 arena 增长断言、neg_boot_state_ungoverned 的空 key 断言）覆盖，按派单「变异测试：删掉一条关键检查后对应用例变红」的要求，M1–M8 覆盖的是 8 条可删的关键检查。

## 变异测试（判别力）

单点变异（临时库重编，仓库源码已还原；`src/meta/boot.c` sha256 变异前后 = `26A58F6B…03173576`）：

| 变异 | 删除/改掉的关键检查 | 单测结果（FAIL / 302） | 配对负例（0 = 违规被观察到） | 对照负例（必须仍非 0） |
|---|---|---|---|---|
| M1 | A0 的 LOAD 步证据门（改成恒 LEGAL） | **6 failed** | neg_boot_a0_false_green **exit 0** | neg_boot_a1_false_green exit 1 |
| M2 | A1 的 selfcheck 证据门（改成恒 LEGAL） | **7 failed** | neg_boot_a1_false_green **exit 0** | neg_boot_a0_false_green exit 1 |
| M3 | A2 的外部输入判据（改成用 digest 比对顶替，A2/A3 合流） | **3 failed** | neg_boot_a2_false_green **exit 0** | neg_boot_a3_false_green exit 1 |
| M4 | A3 的受治理状态门（state_key 未记录也放行） | **2 failed** | neg_boot_a3_false_green **exit 0** | neg_boot_a2_false_green exit 1 |
| M5 | A3 的逐字复制检测（摘要相同不判 PROBLEM） | **3 failed** | neg_boot_a3_false_green **exit 0** | neg_boot_abort_residue exit 1 |
| M6 | 六步顺序检查（跳步/重复/回退被接受） | **11 failed** | neg_boot_step_skip **exit 0** | neg_boot_abort_residue exit 1 |
| M7 | abort 的整份恢复（只回退步游标，证据残留） | **7 failed** | neg_boot_abort_residue **exit 0** | neg_boot_step_skip exit 1 |
| M8 | 提交不可逆检查（F 之后 abort 仍回滚） | **15 failed** | neg_boot_abort_after_commit **exit 0** | neg_boot_abort_residue exit 1 |

判读：每条变异都出现「对应单测变红 + 配对负例 exit 0（违规被观察到）」，而对照负例保持 exit 1（失败是定向的，不是把实现整体搞坏）。M4 只有 2 条断言变红、M5 只有 3 条——说明这两条检查被精确钉住，不是靠其他测试顺带覆盖。

## 错误码发射点（建议协调者登记进 audit/error-code-registry.md）

本包**不新增错误码**，只新增既有闭集码的发射点（核对表按 §14.7「每个码必须有发射点与判据」）：

| 码 | 值 | 发射点（src/meta/boot.c） | 判据 |
|---|---:|---|---|
| `E_NOT_READY` | 30 | `lv_boot_advance`（跳步/重复/回退/提交后再推进）、`lv_boot_abort`（committed 后）、`boot_write_gate`（提交后证据写入） | §8.9 六步顺序 / F 的逆不在上下文内 |
| `E_INTERNAL` | 255 | `lv_boot_advance`（NULL、非法步形）、`lv_boot_abort`（NULL）、`lv_boot_note_*`（NULL/空串） | 非法入参（不是状态机违规） |
| `E_ARENA_FULL` | 51 | `lv_boot_note_state` / `lv_boot_note_artifact` / `lv_boot_note_old_digest`（arena 不足）；`lv_boot_begin` arena 不足 → NULL（无码，接口约定） | §7.7 / 容量不足显式失败 |

## 规格缺口建议（建议协调者登记进 audit/spec-gaps.md）

| 编号（建议） | 位置 | 缺口 | 本实现当前处理 |
|---|---|---|---|
| G-BOOT-1 | §1.4 A0 + boot.h | A0「新版可被加载（形态合法）」在 boot.h 没有证据录入入口；本层无法表达 PROBLEM | 由 LOAD 步承载：未 LOAD → UNDECIDABLE、LOAD 完成 → LEGAL |
| G-BOOT-2 | §1.4 A2 + boot.h begin | `old_ver/new_ver` 注释称「用于 A2」，但 A2 无版本串参数、两串无观测器 | 只做身份记录（NULL/空串拒绝），不参与判据 |
| G-BOOT-3 | §8.11 细节一 + 派单口径 | 「未记录 state_key 时 A3/接管相关判据必须判 UNDECIDABLE」所指的「接管相关判据」未定义闭集 | 取最保守读法：只门限 A3（A2 按取证纪律表不受门限）；D-15 下确定的假优先 |
| G-BOOT-4 | §8.9 六步表 F 的逆 + boot.h abort 注释 | 注释「任一步失败可回滚」与规格「F 的逆 = 反向提交（不在上下文内）」冲突 | 按规格：committed 后 abort = E_NOT_READY |
| G-BOOT-5 | §8.9 + boot.h step_of | A 起点无合法枚举值可返回（接口无 A 值） | 返回 `BOOT__COUNT` 哨兵；`step_name` 命名为 `A_START` |
| G-BOOT-6 | §8.9 统一流程 + boot.h advance | 「提交」是否要求 A0-A3 全 LEGAL 未写（提交门 vs 证据门） | 不发明：advance 只检查顺序；四判据由调用方/流程层组合 |

## 本设计会破坏的三种情况

| # | 情况 | 破坏机制 | 本设计的边界 / 为什么 |
|---:|---|---|---|
| 1 | **提交前「洗证据」**：调用方先 `note_selfcheck_ok(false)` / `note_artifact(…, false)` 观测到失败，再以 true 覆盖；或 `note_state` 写入一个根本不在受治理域里的 key | 证据是外部输入，本层只记账、无 append-only 与签名校验：覆盖即丢失败记录（提交前最后写入者赢）。于是 A1/A2 可被重记成 LEGAL，A3 可凭一个空转的 state_key 判 LEGAL——「未验不得判通过」只在「没记」时成立，防不住「记假」。 | 证据可信度是调用方的信任边界（与 `conforms_old_spec` 是外部输入同一层次）；本层无独立复核通道，规格也未定义证据的不可否认性。若需要，须由流程层引入 append-only/多签证据（规格未给，不在本包写区）。 |
| 2 | **受治理域「名义化」**：`note_state` 记下 S 的 key，但调用方（或集成层）并没有把 S 的字节纳入快照/逆日志；I-E 的撤销校验照样会假通过 | `boot.h` 没有状态字节参数，本层只能证明「S 的 key 被登记」，不能证明「S 的字节在快照面里」。S8.11 细节一的推理对象是「快照覆盖的状态」；key 只是门牌号，不是快照内容。 | 界：S 的字节面属 blocks 的 payload/快照面（B3-b）与快照层，须由集成层把 `note_state` 的 key 与受治理状态域绑定；两层未接线时，A3 的受治理门是**名义门**。本层不复制状态字节（接口无参数），这是接口层缺口而非实现取巧。 |
| 3 | **提交后界外「反向提交」冒充逆**：调用方在 `advance(COMMIT)` 之后自行执行版本库回退/外部补偿，并仍按本层 A0-A3 报告「已回滚」 | 规格 §8.9 F 的逆是「反向提交（不在上下文内）」；§9.4 R1/R2 规定界外效果只能补偿、不得称逆。本层在 committed 后拒绝 abort（E_NOT_READY）只覆盖**界内**；若调用方把界外补偿当逆执行，本层无法观察，报告与事实会不一致。 | 界：本包只覆盖界内六步事务；界外由补偿机制承担。调用方必须遵守「提交不可回滚」的契约（本层用 E_NOT_READY 钉住界内一侧，负例 neg_boot_abort_after_commit）。 |

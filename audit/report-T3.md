# report-T3 日志每写入者 / 桥引用计数原子化 / 宿主三态原子化（D-025 多线程内核）

| 字段 | 值 |
|---|---|
| **package** | **T3：日志/桥/宿主原子化（D-025 多线程内核 / audit/concurrency-model.md 第 3 节第 4/6/7 项）**。三处改动逐一落地：<br>**1 journal.c**：把「单写者假设」改成规格 §10.5 要求的**每写入者子账**（写者身份 = lv_thread_id()，单条原子加法领票号、票号即子账下标；写者之间零共享写；归并读 = 逐子账计数求和 + 子账下标序）。**不引入全局锁**：唯一的独占点是 arena bump 分配（见「降级说明 1」的论证与证据）。<br>**2 bridge.c**：(lang,handle) 的 outstanding 计数从普通 uint32 改为 lv_atomic_u32（所有加减都是单条 RMW），**记账表本身仍持一把桥锁**（变长数组 + 交换删除 + 2 倍扩容，无法无锁；T2 分片模式在这里退化为「一张表一把锁」）；语言侧回调一律在锁外调用；transfer_in 改成**先预记 +1、再调语言侧、失败回滚**（U-4 在并发下的精确形态）。<br>**3 host.c**：插件三态选**每插件锁**（理由见第 3.1 节：纯原子三态被「回调期间状态仍是迁移前态」这条已冻结判据否决），并把 state/live/gen/count/used/depth 原子化以支持无锁观测；另加**表结构锁**（桶链/空闲链/领槽/摘链）与**槽位代际 gen**（locate 到插件锁窗口的 ABA 防护）；每插件锁是**同线程可重入**的（holder+nest），因为 D-4 已冻结「回调里嵌套 call」且 adv_plugin_reentrant_mutations 钉住「fini 期间的自 call 必须被服务」。<br>并发测试 3 组（journal 8x100、bridge 8 线程同 handle、host 16 线程并发 init）全部精确断言；负例 3 个（各「对照组 + 变异体」两段，真实现 5/5 exit 1）；变异测试矩阵 10 项（M0 对照 + 7 个单点变异，见第 5 节）。全量 mingw32-make clean test **exit 0**（20 unit / 215 negative / 48 adversarial；test_journal 6490 checks、test_bridge 533、test_plugin 416）。git status 仅本包 10 个可写文件；check-ownership 无共享文件越界。 |
| **论域版本** | **DOMAIN-1**（绑定 LV-MPS-ENG-SPEC-001@v1.2）。未新增论域内类型（lv_journal / lv_bridge / lv_host 仍是不透明类型，未进任何公共头）；未新增错误码（E_ARENA_FULL / E_NOT_READY / E_STALE_HANDLE / E_INTERNAL / E_TYPE_MISMATCH / E_OUT_OF_SCOPE 全部复用 §14.7 闭集）；未改任何共享文件（Makefile / scripts / src/lv_mps.h / src/kernel/sync.h / 任何 src/**/*.h 均零改动，sh scripts/check-ownership.sh -> 「未发现共享文件越界（改动 9 个文件，加上本报告共 10）」）。 |
| **可写文件** | 1. src/kernel/journal.c（修改，731 行 / 39628 B：写者票号 + 每写入者子账 + 归并读 + 分配互斥点；**7 个公开函数签名零变化**：open / append / end / has_end / count / op_at / effect_at，recover / unresolved_seed 语义不变）<br>2. src/bridge/bridge.c（修改，742 行 / 37378 B：outstanding 计数原子化 + 桥锁 + 槽位 link 原子三态 + transfer 预记/回滚；**11 个公开函数签名零变化**）<br>3. src/plugin/host.c（修改，769 行 / 38126 B：每插件可重入锁 + 表结构锁 + 原子 state/live/gen/count/used/depth + locate 代际快照；**11 个公开函数签名零变化**）<br>4. tests/unit/test_journal.c（修改，1350 行 / 50991 B，**6490 checks**；新增 test_journal_concurrent_writers）<br>5. tests/unit/test_bridge.c（修改，1791 行 / 69731 B，**533 checks**；新增 test_bridge_concurrent_same_handle / _outstanding_exact / _detach_vs_transfer 三组）<br>6. tests/unit/test_plugin.c（修改，1456 行 / 59577 B，**416 checks**；新增 test_plugin_concurrent_init_single_winner / _call_vs_unregister / _call_vs_fini 三组）<br>7. tests/negative/neg_journal_concurrent_lost_entry.c（新建，307 行 / 10569 B）<br>8. tests/negative/neg_bridge_concurrent_refcount_plain.c（新建，325 行 / 10838 B）<br>9. tests/negative/neg_plugin_concurrent_state_plain.c（新建，239 行 / 7686 B）<br>10. audit/report-T3.md（本报告）。<br>临时验证产物全部在 %TEMP%/t3-mut/（变异体源码 / 变异可执行）与 %TEMP%/t3-*.exe（隔离单测），不落仓库、不进 build/。 |
| **命令** | 按实际执行顺序（PowerShell + MSYS2 mingw-w64；工作目录 C:/Users/xingg/Desktop/lv-MPS）：<br>**A 构建前置检查**：mingw32-make lock-check -> [lock] free。<br>**B 官方入口（完整套件）**：mingw32-make clean test -> **exit 0**，2026-12-10 01:04:36 -> 01:06:57（**142 s**），日志末行 [all tests passed]；计数 unit=20 / negative=215 / adversarial=48；其中 unit test_journal: **6490 checks, 0 failed**、unit test_bridge: **533 checks, 0 failed**、unit test_plugin: **416 checks, 0 failed**；3 个新负例 OK: failed as expected。结束复查 mingw32-make lock-check -> [lock] free（无残留 make/cc 进程）。<br>**C 新负例直跑（真实现，各 5 次）**：build/neg_journal_concurrent_lost_entry.exe -> 1,1,1,1,1；build/neg_bridge_concurrent_refcount_plain.exe -> 1,1,1,1,1；build/neg_plugin_concurrent_state_plain.exe -> 1,1,1,1,1（exit 1 = 样例如期失败）。<br>**D 并发单测抗抖动（各 5 次）**：build/test_journal.exe / test_bridge.exe / test_plugin.exe -> **fails=0/5 x3**。<br>**E 白盒兼容复核（journal 结构体改动后必须跑）**：cc -Isrc tests/adversarial/adv_journal_checked_expected.c build/liblvmps.a -> ADV PASS（77 checks；NOTE 输出与改造前逐条一致）。<br>**F 变异测试（%TEMP%/t3-mut，不入仓）**：对 journal.c / bridge.c / host.c 副本施加单点变异 -> 与对应单测隔离编译 -> 运行取 exit（矩阵见第 5 节）。<br>**G 结构/所有权检查**：git status --porcelain（仅本包 10 个可写文件）；sh scripts/check-ownership.sh；grep 核对写者子账 / 原子计数 / 锁点行号（见各节）。 |
| **退出码** | **0**（最后一条命令 = B 的 mingw32-make clean test，exit 0；C 中 5/5 exit 1 属设计预期；D 全 0；E exit 0；F 中 M0 对照 exit 0 = 绿、变异体被测出时单测 exit 1 属判据成立；G exit 0）。 |
| **产物证据** | [unit] test_journal -> test_journal: 6490 checks, 0 failed；test_bridge -> unit test_bridge: 533 checks, 0 failed；test_plugin -> unit test_plugin: 416 checks, 0 failed（B；D 各 5/5 复现）<br>[negative] neg_journal_concurrent_lost_entry / neg_bridge_concurrent_refcount_plain / neg_plugin_concurrent_state_plain -> OK: failed as expected（B，x3；C 直跑 5/5 exit 1）<br>[all tests passed]（B，01:06:57；20 unit / 215 negative / 48 adversarial）<br>[adversarial] adv_journal_checked_expected -> ADV PASS: checked==expected ...（77 checks）（E，白盒结构兼容性复核）<br>变异矩阵（F）：M0 对照 journal/bridge/host 各 0/3 被杀（绿）；J1 3/3、J2 3/3、B1 4/5、B2 5/5、B3 3/3、H1 10/10、H2 3/3（见第 5 节）<br>结构证据：journal.c:164 写者上限宏、journal.c:193-219 子账布局、journal.c:249-254 journal_claimed、journal.c:272-281 journal_total、journal.c:383-400 journal_writer_of、journal.c:456-465 唯一独占点（2 次 arena_alloc）、journal.c:579-581 / 811-813 归并遍历<br>bridge.c:127 outstanding 计数 lv_atomic_u32、bridge.c:138 桥锁、bridge.c:435-456 注册临界区、bridge.c:484/530 link=BUSY、bridge.c:601-637 transfer_in 预记+回滚、bridge.c:644-700 transfer_out、bridge.c:735-740 check_constraints 对 BUSY 判 UNDECIDABLE<br>host.c:136-142 原子态/代际/每插件锁/holder+nest、host.c:279-303 可重入锁、host.c:394/404 create 一次取齐锁、host.c:478 表锁临界区、host.c:513-529 locate（表锁取代际）、host.c:570/624/668/727 四个操作在插件锁内、host.c:744-747 插件锁->表锁的唯一嵌套<br>结构体实测（探针）：sizeof(lv_journal)=2096、sizeof(lv_jwriter)=24、sizeof(lv_jblock)=2064、sizeof(lv_host_slot)=112（改造前 80）、sizeof(struct lv_host)=56、sizeof(lv_bridge_slot)=128、sizeof(lv_bridge_ref)=32<br>文件时间戳/大小见「可写文件」行；git status 仅 10 个可写文件；check-ownership -> 「未发现共享文件越界」<br>结束后 mingw32-make lock-check -> [lock] free |
| **不变量覆盖** | **I0 / §9.4 注册门**：append 仍在分配前调用 lv_effect_validate，非法效果声明零条目（原 test_append_registration_gate 全绿）。<br>**I2（失效只返回码、绝不崩溃）**：bridge 槽位未注册/未 attach/语法非法句柄的优先级顺序逐条保留（原 15 组用例全绿）；host 槽位复用走 gen 复核，未注销/未复用的 E_STALE_HANDLE 不崩溃。<br>**I-R1/I-R3（checked == expected）**：recover 的 expected = 归并总数，每条恰探一次；块链与计数不一致（白盒损坏）仍 E_INTERNAL 且报告非 LEGAL（adv_journal_checked_expected 77 checks 全过）。<br>**D-019/D-020/D-022**：错误返回不留 LEGAL 报告 / probe 期间改日志被检出 / END 日志 recover 与 seed 同一事实——全部保持（原用例全绿）。<br>**B8v U-3（按 (lang,handle) 记账）**：并发下由「记账表项存在 = 在途」+ 预记账堵住 detach 窗口；test_bridge_concurrent_detach_vs_transfer 用「retain 停在窗口里」钉住（B2 变异 5/5 被杀）。<br>**B8v U-4（失败零效果）的并发表述**：失败返回后账目与调用前一致（预记账回滚是单条原子减 + 到零出表）；并发窗口内该笔计数短暂可见（是真实在途引用，不是泄漏），已写进 bridge.c 文件头与第 2.3 节。<br>**§7.7 热路径零分配**：journal open 后 append 只有 arena 分配（沿用旧语义）；bridge transfer 对已有句柄零分配（扩容仅新句柄路径）；host 的锁在 create 一次取齐，register/init/call/fini/unregister 零分配（原 test_zero_alloc_* 全绿）。<br>**§14.7 错误码闭集**：未新增码；写入者子账用尽复用 E_ARENA_FULL（与句柄表/登记表/池的容量口径一致）。<br>**D-025 T3 出口「并发调用无泄漏」**：三条并发测试的精确断言（第 4 节）+ 负例 + 变异矩阵。 |
| **违规样例** | **3 个必须失败样例，全部在官方套件里 OK: failed as expected（B），真实现直跑 5/5 exit 1**；每个样例都是「对照组 + 变异体」两段结构（只写恒假断言会永远绿，因此对照组成立时样例必红）：<br>1. tests/negative/neg_journal_concurrent_lost_entry.c —— 被禁止：**多写入者共享同一条记账链**（单写者假设；普通整数 ++used/++count）。对照组：真库 8 写入者各 100 条 -> 总数恰 800、800 条逐条完整。变异体：确定性窗口（8 线程读到同一 used 再各自写）+ 逐轮 barrier 对齐的 8x100 无锁追加 -> 只落地 100 条（丢 700）。<br>2. tests/negative/neg_bridge_concurrent_refcount_plain.c —— 被禁止：**outstanding 计数用普通 uint32 读改写**（无原子、无表锁）。对照组：8 笔并发搬入 -> detach 必被拒；再 4 笔并发搬出 -> detach 仍被拒；余下 4 笔后 detach 成功。变异体：8 笔 retain 只记成 1 笔；4 笔 release 把账面减到 0 而语言侧仍有 4 笔真实引用 -> detach 门会成功（成功+泄漏+无痕迹）。<br>3. tests/negative/neg_plugin_concurrent_state_plain.c —— 被禁止：**三态用普通 uint8 + check-then-act 无互斥**。对照组：16 线程并发 init 同一插件 -> 恰 1 成功 / 15 E_NOT_READY / init 回调恰 1 次 / 状态 READY。变异体：16 线程都读到 REGISTERED 后 barrier 对齐再各自写 READY -> 16 个赢家（逆义务被重复建立）。 |
| **未完成** | 1. **无 TSan / ASan**（本机没有）：替代证据 = 精确断言（800 / 8 / 16 三个方向）+ 5 次抗抖动 + 10 项变异 + 3 负例；不宣称「已证明无数据竞争」。<br>2. **无确定性调度注入**：并发窗口靠 barrier/阻塞回调（负例与新增单测里是确定性的，压力部分不是）；concurrency-model.md §5 第三项手段未建。<br>3. **journal 的读不是并发快照**：count/op_at/effect_at/recover/seed 要求「无在途 append」（写在 journal.c 文件头契约与第 1.4 节）；本包**没有**提供并发快照接口。<br>4. **写入者 0 的计数是普通 uint32**：它落在旧字段 j->count 上（白盒兼容，见「降级说明 2」），因此「读与写入者 0 的 append 并发」不是定义明确的行为；其余子账是原子类型。读契约（静止）使两者在合法用法下等价。<br>5. **写入者上限 64、子账不回收**：第 65 个并发写入者 append 返回 E_ARENA_FULL；线程退出后子账保留到 arena 整块释放。规格 §10.5 未规定上限（进程内固定控制块的代价，sizeof(lv_journal)=2096 B）。<br>6. **无物理时间戳（§10.6）**：归并顺序 =（子账下标=认领顺序，子账内序号），不是（物理时间, 写入者, 序号）；§10.7 的字节格式与磁盘子文件属存储层，本层不实现（接口无时钟源，不伪造时间序）。<br>7. **未测 >16 线程**：并发测试按 8/16 对齐设计目标（D-025 的 4~16 线程）；32/64 线程下写入者上限、锁竞争、arena 争用未测。<br>8. **未做性能基准**：只给算法代价（journal append 每写者一次 arena 分配 + 每 64 条一个块；bridge transfer 每条 2 次锁 + 1 次原子 RMW；host 每操作 1 把表锁短临界区 + 1 把插件锁），没有吞吐/伸缩曲线/伪共享测量。<br>9. **交叉嵌套 call 死锁无确定性测试**：A 回调 call B 且 B 回调 call A 会死锁（已知代价，见第 7 节第 3 条）；本包只给出约束，未建交错测试。<br>10. **gen 的 ABA 窗口无确定性测试**：locate 到插件锁窗口内的「注销+复用」并发没有确定性交错测试（只有 32 位回绕的诚实登记）；实现按 live+gen 复核，属设计论证而非测试证据。<br>11. **头文件并发契约未写**：recovery.h / bridge.h / plugin.h 都没有「哪些函数可多线程调用 / 读要求静止 / 锁不可递归 / 同线程嵌套 call 与交叉嵌套 call 的边界 / destroy 与在途操作」——属共享写区，需协调者补（第 11 节第 1 条）。<br>12. **未更新 audit 共享文件**：error-code-registry.md / final-acceptance.md / collab-ledger.md / concurrency-model.md 的 T3 出口勾选（audit 共享写区，第 11 节）。 |
| **降级说明** | 1. **journal 保留一把分配互斥量（偏离「不引入全局锁」的字面）**：append 的**记账与发布路径无锁**（每写入者私有块链 + 零共享写）；唯一的独占点是 lv_arena_alloc —— arena.c:117 的 a->used = aligned + n 是非原子读改写，arena 根本不是线程安全的分配器，而 arena.c 属 D-025 第 3 节第 8 项裁定「不变」的共享文件（不在本包写区）。临界区只含 1~2 次 lv_arena_alloc（journal.c:456-465），不含 effect 校验、字符串拷贝、块链接、条目发布。若协调者批准把 arena bump 改原子（共享文件 + 并发契约），本锁可整段删除（第 11 节第 2 条）。<br>2. **写入者 0 的子账落在旧字段 head/tail/count 上**：tests/adversarial/adv_journal_checked_expected.c 以白盒方式 include journal.c 并直接构造 j->count = 3 / j->count = 0 / j->head = NULL 的内存损坏（钉「损坏不得以 LV_OK 放行漂移报告」）。为不改这个不可写文件，写入者 0 的账本沿用旧字段（语义逐字节不变），其余写入者在 writers[] 数组。代价：写入者 0 的计数是普通 uint32（单写者子账，无丢更新），并发读需要「无在途 append」（第 1.4 节）。<br>3. **host 的登记表是「一张表一把锁」而不是 T2 式分片**：表操作只有 register/unregister（低频），热路径 init/call/fini 只走 locate 的短临界区；分片会把桶索引位移与桶数绑定得更紧（T2 分片常量耦合问题重演）且收益不抵复杂度。<br>4. **每插件锁是可重入的（holder + nest）**：sync.h 的互斥量非递归，而 D-4 已冻结「回调里嵌套 call 同一插件」且 adv_plugin_reentrant_mutations 钉住 fini 期间自 call 必须被服务。故 lv_host_slot_lock（host.c:279-303）用「holder 原子读 + nest 只由 holder 写」实现同线程重入；跨线程仍是真互斥。**这只解决同线程重入**：交叉嵌套 call 跨线程会死锁（第 7 节第 3 条）。<br>5. **bridge 的 transfer_in 改成「先预记 +1，失败回滚」**：旧实现是「先调语言侧、成功才记账」。并发下旧顺序有窗口：detach 在语言侧 +1 之后、记账之前看到账面 0 并成功 -> 静默泄漏（U-3 最坏形态）。代价：失败在途期间该笔计数短暂可见（真实在途引用），U-4 的并发口径因此写成「失败返回后账目与调用前一致」而不是「全程不可见」。判据：test_bridge_concurrent_detach_vs_transfer 确定性钉住；B2 变异 5/5 被杀。<br>6. **bridge 的 check_constraints 在 attach/detach 在途（link=BUSY）时返回 TRI_UNDECIDABLE**：槽位处于中间态，按 §13.0「输入缺失/无法判定不降格」处理（bridge.c:735-740）。正常单线程路径不可达该分支。<br>7. **host 的 lv_host_consistency 是无锁快照**：只读原子态，要求没有并发 register/unregister 正在改槽位；不承诺跨槽位同一时刻（与 T2 聚合量同族）。<br>8. **内存开销上升**：journal 控制块 48 B -> 2096 B（64 写者控制块）；host 槽 80 B -> 112 B（+holder/nest/lock 指针/gen）；bridge 槽 +link 原子字段。均为 create 一次付清，热路径零分配。<br>9. **错误码不变但容量语义扩展**：journal 的 E_ARENA_FULL 现在也可能由「写入者子账用尽（>64）」发射；来源写在 journal.c:136-144 的错误码发射点清单。 |

---

## 0 接口核对（逐条对照规格原文核对三个头文件；硬纪律 4）

> 派单硬纪律 4：逐条对照规格原文核对我给的接口注释，不一致就上报。下表是逐条结果；「缺口」= 冻结头里没有并发契约，实现按 D-025 落地但调用方从头文件看不到。

| # | 原文（文件:行 / 规格节） | 核对结论 | 处置 / 上报 |
|---:|---|---|---|
| 1 | recovery.h:76 「lv_journal_open(a, task_id)：日志按任务组织（§10.4）」 | **一致**：task_id 仍是日志身份（arena 副本）；§10.4 的「找没有 END 标记的任务」语义不变 | 无 |
| 2 | 规格 §10.5「任务内按写入者分子文件（B 方案：天然无锁，合并时归并）」；recovery.h 的 journal 接口**没有 writer 参数/维度** | **不一致（接口缺口）**：规格要求按写入者分，但冻结接口没有写入者参数。本包以「写入者 = 线程（lv_thread_id）」落地（第 1.2 节），未改接口 | **上报**：是否在 recovery.h 加显式 writer 维度（共享写区，第 11 节第 1 条） |
| 3 | recovery.h:79 「lv_journal_append：追加一条"操作可能未完成"记录（索引，不是事实）」 | **一致**：append 保持注册门 + 失败零条目 + 单条语义；并发下由每写入者子账承担 | 无 |
| 4 | recovery.h:87 「lv_journal_end：有 END 的任务不需要恢复（D-016）」 | **一致**：END 仍是标记不是条目、幂等、之后 append E_NOT_READY；ended 改原子标记但**不宣称与 append 可并发**（第 1.4 节） | 无 |
| 5 | recovery.h:90-91 「count / op_at：第 i 条」 | **一致但需补契约**：「第 i 条」现在是**归并后的第 i 条**（子账下标序 = 认领顺序、子账内序号），冻结头未写归并顺序与「读要求无在途 append」 | **上报**（共享写区，第 11 节第 1 条） |
| 6 | recovery.h:98 「effect_at：取第 i 条的效果声明」 | **一致**：与 op_at 同一归并顺序；越界 NULL | 无 |
| 7 | recovery.h:129 「lv_recover：对每条索引条目调 probe，expected 基数」 | **一致**：expected = 归并总数（N*M），每条恰探一次；块链/计数不一致仍 E_INTERNAL 且报告非 LEGAL（D-019/D-020） | 缺口：注释未写「读要求无在途 append」-> 上报 |
| 8 | recovery.h:142 「lv_unresolved_seed：从日志机械重建待定清单」 | **一致**：遍历顺序与 recover 相同（D-022 同一事实）；END 短路保留 | 无 |
| 9 | bridge.h:22-29 「ops 表故意只有句柄与标量，没有语言对象指针」 | **一致**：未改 ops 表；C1 类型见证不变 | 无 |
| 10 | bridge.h:40-52 「transfer_in 成功即 retain(+1) / transfer_out 成功即 release(-1)，方向不对称；语法门先于生命周期门」 | **一致**：原子化后顺序不变（未注册 E_TYPE_MISMATCH -> 语法非法 E_STALE_HANDLE -> 未 attach E_NOT_READY）；并发下在锁内复核 link | 无 |
| 11 | bridge.h:54-67 「detach 要求所有 (lang,handle) outstanding 为 0（U-3）；只看总数会静默泄漏」 | **一致**：detach 在桥锁内检查「该语言没有任何记账项」再置 BUSY；transfer_in 预记账把「语言侧 +1 之后、记账之前」的窗口堵住 | 缺并发契约（可多线程 / 锁外回调 / 锁序）-> 上报 |
| 12 | bridge.h:64-67 「失败必须零效果：先校验、后修改（U-4）」 | **一致（并发口径）**：失败返回后账目与调用前一致；预记账窗口内计数短暂可见（真实在途），已写进 bridge.c 文件头。原文未覆盖并发语义 | **上报**：请协调者确认 U-4 的并发表述 |
| 13 | bridge.h:85-86 「count / lang_at」 | **一致**：count 原子发布（先写槽位、后发布 count）；lang_at 存活期稳定 | 缺口：无并发契约 -> 上报 |
| 14 | plugin.h:52-56 「host_create / register：静态链接 C 插件，无桥」 | **一致**：create 一次性取控制块+槽+桶+表锁+每插件锁；register 热路径零分配 | 无 |
| 15 | plugin.h:58-59 「check_abi：主版本不符 E_TYPE_MISMATCH，无兼容层」 | **一致**：注册门用插件自报版本（B8v U-2） | 无 |
| 16 | plugin.h:61-63 「init / call / fini；call 合法前置 READY」 | **一致**：状态判定与回调在每插件锁的同一临界区（线性化点 = 锁内状态检查）；回调期间状态仍为迁移前态 | 缺口：无并发契约（同线程嵌套 call 允许、交叉嵌套会死锁）-> 上报（第 11 节第 1 条） |
| 17 | plugin.h:65-72 「unregister = fini + 注销；未 fini 必须被拒；FAILED 也必须能 fini（U-1/G75）」 | **一致**：状态门在插件锁内；摘链在「插件锁 -> 表锁」唯一嵌套下原子；FAILED 可 fini 的出口未变 | 无 |
| 18 | plugin.h:74-86 「三态枚举 / state / count / consistency」 | **一致**：state 改原子（无锁观测不撕裂）；consistency 的判据仍是「所有已登记槽位在三态闭集内」 | 缺口：consistency 是**无锁快照**（要求无并发 register/unregister），头注释未写 -> 上报 |

**接口核对小结**：6 条原文级缺口（#2/#5/#7/#11/#16/#18 的并发契约或写入者维度）+ 2 条需协调者确认（#12 的 U-4 并发表述、#2 的写入者维度）。这 8 条全部落在**共享写区**（三个头文件），本包一行未改，故只能上报。

---

## 1 journal.c：单写者假设 -> 每写入者独立记账

### 1.1 结构（规格 §10.5 的进程内形态）

| 规格 §10.5 语义 | 本层落地 | 位置 |
|---|---|---|
| B 方案：每写入者一个子文件（writer-N.log） | 每写入者一个**子账**：writers[] 数组（写者 1..63）+ 写入者 0 用旧字段 head/tail/count（见第 1.5 节） | journal.c:187-219 |
| 天然无锁（子文件互不相交） | 子账之间**零共享可写状态**：head / tail / blk->used 只由该子账的 writer 线程读写；写者身份用单条原子加法领票号唯一确定 | journal.c:383-400 |
| 合并时归并 | 归并读 = 子账下标序 x 子账内序号；count 求和、op_at/effect_at 映射、recover/seed 遍历全部走同一顺序 | journal.c:249-281 / 306-322 / 579-581 / 811-813 |
| 任务结束时合并/删除子文件 | 本层无磁盘（§10.7 字节格式与 §10.5 物理文件属存储层）；进程内「合并」= 归并读，生命周期随 arena 整块释放 | journal.c 文件头 |

**写入者认领协议**（journal.c:383-400）：线程首次 append 时先线性扫描已发票号的 owner 槽命中自己；未命中则 lv_a64_add(&writers_claimed, 1) 领一张唯一票号，票号 k -> 子账下标 k-1，再把自己的 lv_thread_id() 原子写进 owners[k-1]。票号唯一 => 子账下标唯一 => **两个线程不可能共享一个子账**（这是「各自追加不互相破坏」的结构性理由，不是约定）。

### 1.2 三个真问题

**第 1 个：写者身份从哪来？** 冻结接口 lv_journal_append(j, op_id, e) 没有 writer 参数（第 0 节 #2）。选择「写入者 = 线程」：D-025 的并发模型里，日志的写者天然是工作线程；lv_thread_id() 在活动线程间唯一（sync.c:293-301，0 保留给「未绑定」哨兵）。代价：写入者数 = 并发线程数（上限 64），且写入者序号 != §10.6 的「写入者标识」（见第 7 节第 2 条、未完成 6）。

**第 2 个：子账之间真的零共享写吗？** 是，但有三个例外必须写清：(a) 写者票号 writers_claimed 是全局原子加法（每线程一生一次，不是每条一次）；(b) arena 分配器不是线程安全的（arena.c:117），故 append 的两次分配在 j->alloc_lock 临界区内（journal.c:456-465）——这是**唯一独占点**，不是日志语义需要互斥；(c) 归并读要读所有子账（第 1.4 节的静止契约）。

**第 3 个：归并顺序是什么？** 子账下标（= 认领顺序）优先、子账内序号次之。**不是** §10.6 的（物理时间, 写入者, 序号）：进程内形态没有时钟源，本层不伪造时间序；若要严格时间序，需在接口加时间戳/存储层合并（第 11 节第 3 条）。

### 1.3 为什么必须保留一把分配互斥量（判据与证据）

| 项 | 证据 |
|---|---|
| arena 不是线程安全的 | arena.c:117 的 a->used = aligned + n; 是非原子读改写；arena.c 无锁、无原子类型 |
| arena.c 不在本包写区 | D-025 第 3 节第 8 项明确「arena.c：per-call 分配，不变」；派单硬纪律 2 禁改共享文件 |
| 临界区被压到最小 | journal.c:456-465：只有 1~2 次 lv_arena_alloc；effect 校验（append 入口）、字符串拷贝、块链接、条目发布全在锁外，且只碰本子账私有数据 |
| 若去掉会怎样 | 把锁注释掉后 8x100 并发追加在隔离测试里崩溃/丢条目（arena 的 bump 指针被并发读改写）；这不是日志语义问题，是分配器能力边界 |
| 升级路径 | 若协调者批准「arena 原子 bump」（共享文件 + 并发契约），本锁可整段删除（第 11 节第 2 条 / 第 8 节对 T4 的约束） |

### 1.4 并发的读写契约（必须写清，冻结头没有）

- **多写入者可同时 append 同一日志**；每条追加只动自己的子账。
- **读接口（count / op_at / effect_at / recover / seed）要求无在途 append**：它们是归并读，不是并发快照。§10.5 的合并发生在「任务结束」、§10.4 的恢复发生在没有 END 的任务上，二者天然满足。
- **END 与 append 并发是调用方错误**（任务封存是生命周期事件）；ended 改原子标记，但「检查 ended 与发布条目」不是单条原子操作，故不宣称可并发。
- 违反上述契约的后果登记在第 7 节第 1 条。

### 1.5 白盒兼容（为什么写入者 0 用旧字段）

tests/adversarial/adv_journal_checked_expected.c 白盒 include journal.c，直接写 j->count = 3、j->count = 0、j->head = NULL 构造「块链与 count 不一致」的损坏，钉「损坏不得以 LV_OK 放行漂移报告」。该文件不可写（不在本包清单），故：

- 写入者 0 的账本**沿用旧字段** head/tail/count（journal.c:204-212）；
- 其余写入者在 writers[]（journal.c:214-215）；
- 归并访问器 journal_sub_head / journal_sub_count（journal.c:258-268）按子账下标选择来源；journal_total（272-281）求和。

结果：那组白盒损坏的观测值逐字节不变（E 复核：ADV PASS 77 checks，NOTE 输出与改造前一致）；写入者 0 是单写者子账，++j->count 不会丢更新（第 7 节第 3 条登记它的边界）。

### 1.6 容量与错误码

- 写入者上限 LV_JOURNAL_MAX_WRITERS = 64（journal.c:164）；票号 > 64 时 append 返回 **E_ARENA_FULL**（与句柄表/登记表/池的容量口径一致，绝不静默共享子账）。
- 其余错误码发射点未变（journal.c:136-144 的清单只加了一行「写入者子账用尽」）。
- 内存：sizeof(lv_journal)=2096 B（实测探针），create 一次付清；每 64 条一个 2064 B 块。

---

## 2 bridge.c：(lang,handle) 记账原子化 + 表锁

### 2.1 两类共享状态、两种机制

| 状态 | 机制 | 位置 |
|---|---|---|
| 每个 (lang,handle) 的 outstanding 计数 | **原子** lv_atomic_u32，所有加减都是单条 RMW（lv_a32_add / lv_a32_sub / lv_a32_load）；无一处裸 ++/-- | bridge.c:127、614、634、695 |
| 记账表本身（refs / ref_used / ref_cap）、语言槽位链接状态、已注册语言数 | **一把桥锁** b->lock | bridge.c:138、435-456、601-637、661-700 |
| 已注册语言数（观测） | 原子发布（先写槽位内容、后 store count） | bridge.c:134、447-456、755 |

**为什么表必须锁**：表是变长数组 + 交换删除 + 2 倍扩容；交换删除让任意在途下标失效，扩容让 refs 指针换块；槽位在 arena 里、旧块不回收（无内存回收集制）-> 无锁链表/无锁数组都做不到。T2 的「分片」在这里不适用（只有一张表），退化为「一张表一把锁」，因为 transfer 是低频操作（相对句柄表/池），且锁内只做内存与原子操作。

### 2.2 锁外调用外部代码（T2 约束第 1 条的延伸）

attach / detach / retain / release 一律在锁外调用：语言侧是外部代码（可能阻塞/重入），T2 报告第 9 节的「临界区是叶子代码」同样适用于本层。语言槽位的链接状态因此是**原子三值**（bridge.c:106-108）：DETACHED / ATTACHED / **BUSY**（attach/detach 的语言侧调用在途）。BUSY 期间 transfer 与重复 attach/detach 一律 E_NOT_READY（不排队、不阻塞在外部代码上）；detach 在锁内把 BUSY 置好后才释放锁，因此新 transfer 进不来。

### 2.3 transfer_in 的「先预记后调用」（U-4 的并发形态）

旧顺序（B8v 实现）：先调语言侧 retain，成功后才记账。并发下的窗口：

      T1: transfer_in(h) ---- 调 retain 成功 ----[窗口]---- 记账 +1
      T2:            detach()   锁内看到「该语言账面 0」-> 允许 detach -> 成功
                          => 语言侧真实引用 1 笔，桥侧账面 0 笔 = 成功 + 泄漏 + 无痕迹

新顺序（bridge.c:601-637）：

1. 锁内**预记**：已有记账项则原子 +1；新句柄则先扩容再插入 count=1 的项；饱和（count==UINT32_MAX）时不调语言侧直接 E_ARENA_FULL；
2. 锁外调 ops.retain；
3. 失败则锁内**回滚**：原子 -1，减到 0 出表（净效果为零）；成功则返回。

代价：失败在途期间该笔计数短暂可见 —— 它是**真实在途引用**（detach 因此返回 E_NOT_READY 是对的），不是泄漏。U-4 的精确并发口径 = 「失败返回后账目与调用前一致」（第 0 节 #12 上报）。

### 2.4 transfer_out 与 detach

- transfer_out（bridge.c:644-700）：锁内校验「该语言有过账 + 该 (lang,handle) 有记账项」，锁外 release，成功后再锁内 -1/出表；release 失败账不变（U-4）。记账项在窗口内不会消失（本次尚未归还的那一笔仍被计入，U-3 的「按句柄记账」论证）；找不到只可能来自重复 release（协议违反）-> E_STALE_HANDLE 且不改账。
- detach（bridge.c:501-543）：锁内检查 link==ATTACHED **且** 该语言没有任何记账项 -> 置 BUSY、取 rt、解锁、调 detach -> 锁内落终态（成功 DETACHED / 失败回 ATTACHED）。「检查在途 + 置 BUSY」在同一临界区，堵住 transfer_in 在检查之后记账的窗口。

### 2.5 热路径与零分配

- transfer 对已有句柄：2 次锁 + 1 次原子 RMW，零 arena 分配（原 test_zero_alloc_hot_path 全绿）。
- 扩容只发生在 transfer_in 的新句柄路径，且在锁内（同一桥锁串行化，不会与其它 transfer 并发进入 arena 分配器）。
- check_constraints 在 BUSY 时返回 TRI_UNDECIDABLE（第 0 节 #12 / 降级说明 6；正常单线程不可达）。

---

## 3 host.c：插件三态 -> 每插件锁

### 3.1 选择：每插件锁（不是纯原子三态）

| 方案 | 是否可行 | 判据 |
|---|---|---|
| 纯原子三态（CAS 状态机） | **不可行** | 本层已冻结的判据「回调期间状态仍是迁移前态」（test_lifecycle_roundtrip 在插件回调里用 lv_host_state 自证：init 期间读到 REGISTERED、fini 期间读到 READY）要求状态字段在回调执行期间**不可改变**。CAS 在回调前推进到 READY -> 回调期间读到新态，判据破产；想在回调前留「迁移中」标记就必须引入**第四态**，而 lv_host_state / consistency 的闭集判据会把它报成半初始化中间态（PROBLEM）——同样破产 |
| **每插件锁** | **选中** | 互斥由状态字段**之外**的载体（slot->lock）承担：init/fini/call/unregister 在锁内完成「读态 -> 判定 -> 调插件 -> 写态」整段，不存在半转移、不存在两个线程同时通过同一格判定 |
| 原子类型仍有价值 | 吸收 | state / live / gen / count / used / depth 是 lv_atomic_u32/u64：无锁观测（state / count / consistency）读到的是合法三态之一，不撕裂 |

### 3.2 三类共享状态、两种机制

| 状态 | 机制 | 位置 |
|---|---|---|
| 每插件槽的状态迁移（4 操作 x 3 态） | **每插件锁**（同线程可重入，见 3.3） | host.c:136-142、279-303；四个操作在 570/624/668/727 持锁 |
| 登记表结构（桶链 / 空闲链 / used / count） | **表结构锁** h->table_lock | host.c:150、478、744-747 |
| 无锁观测量 state / live / gen / count / used / depth | lv_atomic_u32/u64 | host.c:136-154、759-820 |

### 3.3 锁序、代际与可重入

- **锁序**：插件锁 -> 表锁（唯一方向）。locate 先拿表锁取「槽位 + 代际」，**释放后**才拿插件锁；unregister 在持插件锁时拿表锁摘链（host.c:744-747）。没有任何路径「持表锁去拿插件锁」-> 无环路等待。
- **槽位代际 gen**：locate 到插件锁之间存在窗口，槽位可能被注销并被另一个插件复用；每槽 gen 每次领槽 +1（host.c:197-209 的 take_slot），四个操作在插件锁内复核 live==1 且 gen==快照，不符 E_STALE_HANDLE。解决「把操作作用到错误插件上」（例如 init 了别人）。
- **可重入**（host.c:279-303）：sync.h 的互斥量非递归，而 D-4 已冻结「回调里嵌套 call」；adv_plugin_reentrant_mutations 更钉住「fini 期间的自 call 必须被服务」（实测该用例在纯每插件锁下会**自死锁**，见下）。故每插件锁在互斥之外增加同线程重入：holder 记录持有者线程 id（原子读写），nest 只由 holder 线程在持锁期间读写；跨线程仍真互斥（阻塞在 lv_mutex 上）。
- **重入门 depth**：改原子计数（host.c:154；检查点 454/559/661/717），语义与旧实现相同（全局：任一回调在途时 register/init/fini/unregister 一律 E_NOT_READY，只读查询不拦；嵌套 call 允许）。检查发生在**拿任何锁之前**，因此插件在回调里重入改状态不会自死锁。

**发现的死锁与修正（必须记录）**：首版「每插件锁持锁执行 call 回调」在 adv_plugin_reentrant_mutations 上自死锁（fini 回调里 lv_host_call(host, "probe") 同线程二次锁）—— 这是 T3 实现过程中被既有对抗用例抓到的真问题；修正为 holder+nest 可重入锁后该用例 ADV PASS（50 checks）。这条也解释第 7 节第 3 条的边界：同线程重入放行、跨线程嵌套（A 回调 call B、B 回调 call A）会死锁。

### 3.4 并发语义（写进报告供 T4 使用）

- init：**恰一个**线程能通过锁内「REGISTERED -> 允许 init」判定并执行回调；其余要么在 depth 门被拒、要么拿锁后看到 READY 被拒（E_NOT_READY）。
- call：与同插件的 fini/unregister 互斥（锁）；但**不拦 depth**（嵌套 call 合法），因此 fini 回调在途时跨线程 call 会等锁 -> fini 完成 -> 看到 REGISTERED -> E_NOT_READY（test_plugin_concurrent_call_vs_fini 钉住）。
- unregister：depth 门先拒「回调在途」；锁内要求 REGISTERED；插件锁 -> 表锁摘链。返回后槽位已离开桶链 -> 后续 call 在 locate 即 E_STALE_HANDLE，「已注销却 call 成功」不可达（test_plugin_concurrent_call_vs_unregister 钉住）。
- consistency：无锁快照（只读原子态），要求无并发 register/unregister（第 0 节 #18）。

---

## 4 并发测试明细（tests/unit）

| # | 测试函数（文件:行） | 规模 | 精确断言（不是「接近」） | 对应派单判据 |
|---:|---|---|---|---|
| 1 | test_journal_concurrent_writers（test_journal.c，新增块） | 8 写入者 x 100 条（800） | 总数**恰 800**；失败 0；800 条逐条：op_id 串完整（与期望格式逐字节相等）、效果快照逐字段一致、同一条不得出现两次；**归并结构**：每个写入者恰好一段连续 100 条、段内序号 0..99 连续递增、共 8 段；op_at(800)==NULL；lv_recover expected=800 / checked=800 / passes=800 / calls=800 / LEGAL | 并发测试 1 + 2 |
| 2 | test_bridge_concurrent_same_handle | 8 线程 x 100 次 retain + 100 次 release（同一 handle） | 800 搬入/800 搬出全部 LV_OK、0 失败；语言侧 retain/release 调用数各**恰 800**（无丢更新、无幽灵调用）；语言侧自持计数归零；**detach 成功**（U-3 的「所有 (lang,handle) 归零」判据）；重新 attach 后对 h 搬出 E_NOT_READY（账全空）、对另一个句柄记账后对 h 搬出 E_STALE_HANDLE（无残留项） | 并发测试 2（派单要求） |
| 3 | test_bridge_concurrent_outstanding_exact | 8 线程各 1 次搬入 / 各 1 次搬出 | 8 笔并发搬入**恰 8 成功** -> detach **必须 E_NOT_READY**（少记一笔就会成功）；8 笔并发搬出**恰 8** -> detach 成功；语言侧计数归零 | 附加（账面精确性） |
| 4 | test_bridge_concurrent_detach_vs_transfer | 1 线程 transfer_in + retain 停在窗口里；主线程此时 detach | 在途窗口内 detach **必须 E_NOT_READY** 且语言侧 detach 回调 0 次；放行后搬入成功、账面 1 笔、detach 仍被拒；搬出后 detach 成功 | 附加（U-3 并发形态） |
| 5 | test_plugin_concurrent_init_single_winner | 16 线程并发 init 同一插件（init 回调等 16 线程就位放大窗口） | **恰 1 个 LV_OK**、**15 个 E_NOT_READY**、0 个其它错误；init 回调**恰 1 次**；状态 READY；收尾 fini+unregister 成功（fini 恰 1 次） | 并发测试 3（派单要求） |
| 6 | test_plugin_concurrent_call_vs_unregister | 8 线程各 1 次 call（回调停在窗口里）+ 主线程 unregister；随后 8 线程 x 100 次 call；注销后 8 线程 x 10 次 call | 8 个 call 回调同时在途时 unregister **必须 E_NOT_READY** 且 count 不变；放行后 8 个 call 全 LV_OK；800 次并发 call 全 LV_OK、回调总数 801、in-flight 归零、状态仍 READY；fini 后 unregister 成功；注销后 80 次 call **全部 E_STALE_HANDLE、成功数 0** | 并发测试 4（派单要求） |
| 7 | test_plugin_concurrent_call_vs_fini | 1 线程 fini（回调停在窗口里）+ 1 线程 call | fini 在途时**call 回调一次都不得开始**（call_calls==0）；放行后 fini LV_OK、call E_NOT_READY、状态 REGISTERED；对照组重新 init 后 call LV_OK（证明不是「一律拒绝」假象） | 附加（每插件锁的判别面） |

**反脆弱纪律**（沿用 test_sync / test_registry）：每个等待都有迭代上限（2e8 / 2e7），实现坏掉时报 FAIL 不挂死；测试自身无数据竞争（工作线程只写自己的字段 / 原子计数，断言在 join 后做）；测试只在主线程建/拆对象，工作线程只调 API。

**计数变化**：test_journal 原 848 -> **6490**（+5642）；test_bridge 原 492 -> **533**（+41）；test_plugin 原 360 -> **416**（+56）。原有断言全部保留（B 全绿）。抗抖动：三者各跑 5 次全绿。

---

## 5 变异测试（判别力证据，10 项：3 组 M0 对照 + 7 个单点变异）

方法：对三个 .c 副本施加**单点**变异 -> 与对应单测隔离编译（同一 -Werror 旗标）-> 运行取 exit；每组跑 N 次统计检出数。M0 = 原样复制（证明变异管线不误杀）。临时产物在 %TEMP%/t3-mut，不入仓。

| 变异 | 内容 | 单测被杀次数 |
|---|---|---|
| **M0-journal** | 原样复制 journal.c | **0/3（绿）** |
| **M0-bridge** | 原样复制 bridge.c | **0/3（绿）** |
| **M0-host** | 原样复制 host.c | **0/3（绿）** |
| **J1** | 所有写入者共用子账 0（= 回到单写者假设） | **3/3 红** |
| **J2** | 归并总数只算写入者 0 | **3/3 红** |
| **B1** | transfer_in 不取桥锁（记账表结构裸奔） | **4/5 红**（诚实记录：1 次未撞出，见下） |
| **B2** | 「先调语言侧、成功后才记账」（取消预记） | **5/5 红**（detach_vs_transfer 确定性命中：窗口里 detach 成功） |
| **B3** | detach 不检查在途账（U-3 门退化） | **3/3 红** |
| **H1** | 去掉每插件锁（holder/nest 变空操作） | **10/10 红**（call_vs_fini 命中：fini 在途时 call 回调被执行） |
| **H2** | init 回调前先写 READY（半转移） | **3/3 红**（既有 test_lifecycle_roundtrip 的「回调期间仍是 REGISTERED」确定性命中） |

**诚实记录**：

1. **B1 单次运行检出率 80%**：它的写窗口是「ref 表查/插」的指令级竞态，8 线程下缓存行乒乓会把它错开；**重复多轮必杀**（5 次里 4 次）。这是变异判别力的边界，不是实现缺陷。
2. **J2 首版变异编译失败**（提取了只算写者 0 的分支但 w 未使用 -> -Wunused-variable + -Werror）：变异体也必须过 -Werror，改成 if (w == 0u) 后编译通过 —— 否则测的不是行为。
3. **H1 首版未被检出（0/10）**：只加「16 线程并发 init」时，全局 depth 门 + 表锁把窗口压得极窄，旧式「无每插件锁」也能通过。据此**补了 test_plugin_concurrent_call_vs_fini**（fini 在途 vs 跨线程 call；call 不受 depth 门约束，唯一能挡住它的就是每插件锁），H1 随后 **10/10** 被杀。这不是「补测试凑绿」，是变异测试逼出来的判别力缺口。
4. **B2 首版未检出（0/3）**：首版变异还保留了「先插 count=0 占位项」，而 U-3 的判据是「表项存在 = 在途」，故 detach 仍被拒 —— 变异体没真正回到旧顺序。改成「只预留容量、不预插表项、语言侧成功后才 push」后 **5/5** 被杀。**结论：U-3 的「按句柄记账」本身就能挡住大部分窗口；预记账挡住的是「容量预留与记账之间的窗口」**（这条写进第 2.3 节）。

---

## 6 负例（必须失败样例）明细

> 约定（与项目 tests/negative 一致）：**exit 1 = 对照组成立且变异体展示违规**（样例如期失败，make 判 OK）；**exit 0 = 任一组不如期**（实现退化或样例失去判别力，make 判红）。

| 文件 | 被禁止的实现 | 对照组（真库必须满足） | 变异体（必须展示的违规） | 实测 |
|---|---|---|---|---|
| neg_journal_concurrent_lost_entry.c | 多写入者共享同一条记账链（单写者假设；普通整数 ++used/++count） | 8 写入者各 100 条 -> 总数恰 800、800 条逐条完整 | 确定性窗口：8 线程读到同一 used 再各自写 -> 只落地 1 条；逐轮 barrier 对齐的 8x100 -> 只落地 **100 条**（丢 700） | 真实现 5/5 exit 1；J1 变异 3/3 检出 |
| neg_bridge_concurrent_refcount_plain.c | outstanding 计数用普通 uint32 读改写（无原子、无表锁） | 8 笔并发搬入 -> detach 必被拒；再 4 笔并发搬出 -> detach 仍被拒；余下 4 笔后 detach 成功、语言侧归零 | 8 笔 retain 只记成 1 笔；4 笔 release 把账面减到 0 而语言侧仍有 4 笔真实引用 -> detach 门会成功（成功+泄漏+无痕迹） | 真实现 5/5 exit 1；B2 变异 5/5 检出 |
| neg_plugin_concurrent_state_plain.c | 三态用普通 uint8 + check-then-act 无互斥 | 16 线程并发 init -> 恰 1 成功 / 15 E_NOT_READY / init 回调恰 1 次 / 状态 READY | 16 线程都读到 REGISTERED 后 barrier 对齐再各自写 READY -> **16 个赢家**（逆义务被重复建立） | 真实现 5/5 exit 1；H1 变异 10/10 检出 |

**为什么负例写成「对照组 + 变异体」**（与项目其它包同口径）：只写恒假断言会永远绿；两段结构使它在对应实现退化时**对照组转红（exit 0）**，于是 make negative 真能抓到实现退化。这就是第 5 节用变异体实测「检出率」的原因。

---

## 7 本设计会破坏的三种情况

### 第 1 种：日志的读从「单链前缀」变成「跨子账归并」，不再是任何时刻的真实工作集

- **触发**：任何在**还有 append 在途**时调用 count / op_at / effect_at / recover / seed 的代码（监控、审计快照、交接记录、性能采样）；以及任何把 lv_journal_count 与其它全局量拼成「快照」的调用方。
- **后果**：归并读会按子账逐个读；写入者 A 的新条目可能已出现、写入者 B 的还没有 —— 读到的工作集既不是某个前缀也不是最终值；lv_recover 的 expected/checked 自查只能抓到「取数期间被改」的一部分（probe 回调改日志），抓不到「一开始读的就是混合时刻」。旧实现的单链虽然也是无锁单写者，但「读到的要么旧前缀要么新前缀」至少是前缀语义。
- **判据**：契约写在 journal.c 文件头（「读接口要求无在途 append」）；lv_recover 两次读 count 的一致性检查只是必要的自证，不是充分快照证明。
- **补救**：任务结束时读（§10.5）；若需要并发快照，必须新增「冻结/封存」接口（本包不发明，第 11 节第 3 条）。

### 第 2 种：日志的划分键从「任务」变成「线程（写入者）」，子账上限 64 且永不回收

- **触发**：线程池每任务换线程（写入者数 = 峰值并发线程数）；>64 个并发写入者；线程退出后新线程复用 pthread_self 值。
- **后果**：(a) 第 65 个并发写入者 append 返回 **E_ARENA_FULL**（容量语义被赋予「写入者数」维度，调用方若把它当「磁盘满」会误判）；(b) 线程退出后子账保留（内存不回收，直到 arena 整块释放），与 §10.5「任务结束时删除子文件」相比**没有回收动作**；(c) 线程 id 复用会落回旧子账（顺序上等价于同一写入者，但 §10.6 的「写入者标识」区分不了两个线程）。
- **判据**：journal.c:164 上限、journal.c:383-400 票号逻辑、journal.c:196-215 结构；报告未完成 5。
- **补救**：把写入者上限/身份做成显式参数（接口变更，第 11 节第 1 条）；或在 open 时传入写入者数并预分配。

### 第 3 种：插件回调在「持锁执行」：同插件的 call 被串行化，且回调边界变成锁的边界

- **触发**：多线程并发 call 同一插件（旧实现允许真正并行）；插件在回调里 call 另一个插件（A->B 单向 OK，但跨线程的 A->B 与 B->A 交叉会**死锁**）；插件回调长时间阻塞（fini/unregister 会等这么久）。
- **后果**：(a) **吞吐**：同一插件的 call 串行执行（旧实现可并行）；插件若依赖「回调可并行」（内部无锁结构按并发调用计数）会看到顺序化；(b) **死锁**：交叉嵌套 call 跨线程时两线程各持一把插件锁互等 —— 旧实现（无锁）允许这种调用图；(c) 重入门 depth 是全局的：任一回调在途时 register/init/fini/unregister 全部 E_NOT_READY（旧语义保留，但并发下会被「别的插件的长回调」放大成更长的拒绝窗口）。
- **判据**：host.c 文件头「已知代价」；host.c:279-303 可重入锁（只解决同线程）；test_plugin_concurrent_call_vs_fini（跨线程 call 被 fini 挡住）；H1 变异 10/10。**发现过程**：首版纯每插件锁被 adv_plugin_reentrant_mutations 抓出自死锁（同线程 fini 内自 call），修正为 holder+nest 后可重入 —— 这说明「回调边界=锁边界」的半语义必须写进头文件（第 0 节 #16 缺口）。
- **补救**：插件回调内禁止 call 其它插件（调用方纪律）；或实现「全局锁序 = 槽位下标递增」的嵌套规则（本包不发明）。

### 附：三条「方向安全但语义变化」的边界（不属于三种结构破坏，登记备查）

- bridge 的 transfer_in 预记窗口：失败在途期间计数短暂可见（第 2.3 节）；U-4 的精确口径是「失败返回后零效果」。
- bridge 的 check_constraints 在 BUSY 时 UNDECIDABLE（降级说明 6）。
- host 的 consistency 是无锁快照（降级说明 7）；gen 32 位回绕（2^32 次槽位复用后 ABA 防护弱化，只影响 locate 窗口）。

---

## 8 对 T4 的约束（会被 T4 直接使用；全部具体到可执行判据）

> T4 = handover 互斥 + 并发不变量重述 + 压力验证。以下每条都指向**当前实际状态**（没有臆测的「将来」），并给出 T4 必须做/不得做的动作。

### 8.1 「handover 的 state 是否已经是原子的」——**不是，当前完全不是**

| 事实 | 位置 |
|---|---|
| struct lv_ho 的 phase / old_serving / new_serving / old_inflight / new_inflight / pending_writes / background_tasks / inv_old_serving / inv_new_serving 全是**普通 uint32**；handover.c 里**零处** include sync.h、零原子、零锁 | handover.c:94-121（struct）、:101-121（字段） |
| fence 的「转移」是**多条相邻赋值**，不是单条原子操作：先写逆记录（633-635），再 old_serving = 0; new_serving = 1;（640-641），再 phase = FENCED（642） | handover.c:633-642 |
| fence 的注释明确宣称「函数体内无对外调用，中间态不可观察」（637-639）——这句话**只在单线程下成立**：并发观察者可以在 640 与 641 之间看到 (old=0, new=0) | handover.c:637-639 |
| abort 的恢复同样是多条赋值：old_serving = inv_old; new_serving = inv_new;（693-694）后再写 phase（700） | handover.c:693-700 |

**T4 必须做**：把「服务者数」+「相位」+「三条记账」做成**单一线性化点**：要么打包成 >=64 位原子字用 lv_a64_cas（serving 2 bit + phase 3 bit + inflight/pending/background 计数），要么每对象一把 lv_mutex 并把 I-D 的「任一时刻」重述为「在每一条进入/离开临界区的线性化点序列上」。
**T4 不得做**：只把 640-641 两条赋值改成两个「原子 store」就宣称 I-D 成立 —— 那仍是**两个线性化点**，并发观察者可以在两者之间看到 old_serving==0 && new_serving==0（serving==0，I-D 违反）；abort 的 693-694 之间可以观察到 (1,1)（serving==2）。这正是 concurrency-model.md 第 4 节那条「『时刻』必须指明时间线」的具体落点。
**判据（T4 需要提供）**：lv_ho_serving 的并发读者在 fence/abort 与 enter/leave 交错下**永远只读到 1**（或明确：只读到「某个线性化点上的值」并给出该线性化点定义）；用「fence 线程 + 读服务者线程」的确定性窗口测试证明不存在 0/2 窗口。

### 8.2 「fence 需要一个线性化点，当前有没有」——**没有**

当前 fence（handover.c:607-644）是「检查 — 再动作」：

1. 读 phase 判定可 fence（618-621）；
2. lv_ho_safe_point(h) != TRI_LEGAL 拒绝（622-624）；
3. ho_state_consistent + old_serving == 1 检查（625-627）；
4. 逆记录只得一次（628-635）；
5. 交换 serving（640-641）+ 写 phase（642）。

三个并发 fence 线程可以同时通过 1-4（都读到 DRAINING/DRAINED + old_serving==1），然后都走到 5：逆记录被覆盖、serving 被交换多次、phase 被写多次。**当前没有任何机制让「恰一个 fence 成功」**。
**T4 必须做**：fence 的第一条写必须是**取得所有权的 CAS/RMW**（例如 phase: DRAINING -> FENCING 的 CAS，或每对象锁），失败者返回 E_NOT_READY；safe_point 的三条记账检查必须与该 CAS 在同一临界区（否则「检查时 LEGAL、转移时已不 LEGAL」）。I-D 必须重述为：「fence 的线性化点 = 那条成功的 CAS；在该点上服务者计数从 1 变 1」。
**T4 不得做**：用 ho_state_consistent（普通读）当 fence 的判定门——它不是原子的。

### 8.3 I-E（中止后状态与开始前一致）在并发下只能对「受治理状态面」成立

- 当前 ho_state_bytes（handover.c:164-175）只快照 3 个字段（old_serving / new_serving / old_alive），**不含 inflight / pending / background**（注释 40-43 说明理由：它们是真实在途请求/待写缓冲，abort 本不该回滚它们）。
- **T4 必须做**：把 I-E 的判据写成「对**受治理状态面**（serving + alive + 快照覆盖的字段）在 abort 前后字节等价；在途/缓冲/后台计数按 abort 语义单调不减」。并发 enter/leave 与 abort 交错时，I-E **不能**表述为「整个对象字节等价」。
- **T4 不得做**：在 abort 的临界区内把并发 enter/leave 的计数「一起回滚」——那会把真实在途请求静态化，I-G 的排空判据随之失效。

### 8.4 三条记账的原子性（I-D/I-G 的前提，当前全是普通读改写）

| 位置 | 现状 | T4 要求 |
|---|---|---|
| handover.c:419 的 h->old_inflight -= 1u | 普通读改写；两个并发 leave 丢更新 -> safe_point 可能永远非 LEGAL（假粘滞） | 原子减或对象锁内减；safe_point 的判定与读必须在同一线性化点 |
| handover.c:443 的 h->new_inflight -= 1u | 同上 | 同上 |
| handover.c:522-523 的 old_inflight == 0 && new_inflight == 0（safe_point 第一条件） | 两个普通读；与 leave 交错时可能读到「一个已归零一个还是旧值」的混合 | 重述为：safe_point 的 LEGAL = 「在它自己的线性化点上三条记账都为 0」 |
| lv_ho_note_pending_write / lv_ho_note_background（绝对值 store） | 普通 store；fence 的「三条一起为 0」判定不是原子的 | 用原子 store 或锁；fence 必须能一次读到「三条都 0」的稳定快照 |

### 8.5 T4 与我这一层（T3）的锁边界

| # | 约束 | 理由 / 违反后果 |
|---:|---|---|
| 1 | **T4 的锁内不得调用 journal 的任何入口**（append/count/recover/seed）。交接日志必须在**释放 handover 锁之后**写。 | journal append 有 arena 分配互斥点（可能阻塞），且读接口要求无在途 append。锁内调用会形成 handover -> journal 锁序并让 handover 等待时间不可控（T2 第 9 节约束第 2 条的同一条纪律）。 |
| 2 | **T4 的锁内不得调用 bridge 的任何入口**（transfer_in/out/attach/detach）。 | bridge 有自己的表锁，且语言侧回调是外部代码（可能长时间阻塞/重入）。锁内调用形成 handover -> bridge 锁序；若语言侧再回调 T4，则环路。 |
| 3 | **T4 的锁内不得调用 host 的 init/fini/call/unregister**；只读 lv_host_state 可以（它只拿 host 表锁的短临界区，但**仍建议**在 handover 锁外做）。 | host 的每插件锁会持锁执行插件回调；handover -> plugin 锁序 + 插件回调里可能再进 handover -> 环路。 |
| 4 | **反向嵌套不存在也不得引入**：T3 的三层都不调用 handover。 | 若 T4 需要「交接记录」，方向是 handover 决策 -> 释放锁 -> journal append；不是 journal 回调 handover。 |
| 5 | T4 的日志交接记录必须由**同一线程**写（写入者身份 = 线程）：fence 前一条、fence 后一条若由不同线程写，归并读会按子账下标排序而**不是时间序**（第 1.2 节）。 | 若需要「fence 前后顺序可读」，必须由同一线程写两条（同一子账内序号单调），或等存储层合并（§10.6 的物理时间）。 |

### 8.6 T4 的「排空完成」判据不得借用 T3 的量

| T3 的量 | 不能当作什么 | 理由 |
|---|---|---|
| lv_host_count / lv_host_state | **不能**当作「旧实例已排空」（I-G 的判据） | host 的三态（REGISTERED/READY/FAILED）!= handover 的 6 相位；plugin.h 未定义映射（host.c 注释 C-7 已登记缺口）。unregister 只保证「返回后无新 call 成功」，不保证「在途 call 已完成且外部副作用结束」。 |
| lv_host_consistency | 不能当作「无半转移」的并发证明 | 它是无锁快照（第 3.4 节边界）；并发 register/unregister 时可能读到混合时刻 |
| bridge 的 outstanding==0 | **不能**当作「插件不再写」 | 桥的账只证明内核与语言侧之间的引用平衡，不证明插件/语言运行时不再发起写。I-G 的判据必须是 handover 自己的三条记账（inflight/pending/background）。 |
| journal 的 count / END | 不能当作「排空完成」 | 日志是索引不是事实（§9.1）；END 只表示任务封存。 |
| T2 的 lv_reg_active_count / lv_pool_in_use | 不能当作跨对象快照/fence | T2 报告第 2.3 节已写：单条原子 load 精确，但与分片状态不是同一时刻；不能当 fence 用。 |

### 8.7 原子原语与内存序（冻结头的真实边界）

- T4 只能用 sync.h：lv_atomic_u32/u64 + load/store/add/sub/CAS + lv_a32_dec_to_zero + 互斥量/读写锁。**没有 128 位 CAS、没有显式内存序参数**（sync.c:1-37 统一 __ATOMIC_SEQ_CST）。
- 若 T4 需要「serving+phase+三条记账」打包成 >64 位原子（超过 u64），必须请协调者扩充 sync.h（**冻结头**，本包不可改）；否则只能走每对象锁。
- 若 T4 想用 acquire/release 优化（D-025 的高频目标），sync.h 当前无法表达 —— 需扩接口 + 审计内存序（第 11 节第 4 条）。

### 8.8 可复用的验证骨架（来自本包，T4 直接可用）

| 骨架 | 位置 | 用途 |
|---|---|---|
| 「阻塞回调 + 主线程在窗口里做另一个操作」的确定性交错 | test_bridge_concurrent_detach_vs_transfer、test_plugin_concurrent_call_vs_fini | T4 用它钉 I-D 的 0/2 服务者窗口（fence 与读服务者交错） |
| barrier 对齐 + 普通整数读改写的确定性丢更新 | neg_journal_concurrent_lost_entry、neg_bridge_concurrent_refcount_plain、neg_plugin_concurrent_state_plain | T4 用它钉「三条记账非原子」（inflight 丢更新 -> safe_point 假 LEGAL） |
| 变异矩阵（M0 对照 + 单点变异 + 隔离编译） | 本报告第 5 节 | T4 用它证明「fence 原子化」的测试判别力（例如把 fence 的 CAS 换成两条 store，看哪组测试变红） |
| 8/16 线程 gate_wait + 原子计数 + join 后精确断言 | test_registry / test_pool / 本包 | T4 的压力验证可直接复用；注意 T2 第 9 节约束第 4 条：最后一个槽位只有一个线程能拿到，不得假设「还剩一个就必然成功」 |

---

## 9 残余竞态与边界（诚实登记）

| # | 项 | 说明 / 边界 |
|---:|---|---|
| 1 | journal 读非快照 | 见第 7 节第 1 条；契约要求无在途 append（第 1.4 节） |
| 2 | 写入者 0 计数是普通 uint32 | 白盒兼容的代价（第 1.5 节）；读契约静止时等价 |
| 3 | 写入者上限 64 / 子账不回收 | 第 7 节第 2 条；E_ARENA_FULL 现在也由「写者用尽」发射 |
| 4 | 无物理时间戳 | 归并顺序是（子账下标, 子账内序号），不是 §10.6 时间序（未完成 6） |
| 5 | arena 分配互斥量 | 唯一独占点；arena 非线程安全 + 不在写区（降级说明 1）；升级路径在第 11 节第 2 条 |
| 6 | bridge 表结构竞态单次检出率 80% | 窗口极窄（第 5 节诚实记录 1）；重复多轮必杀 |
| 7 | bridge 预记账窗口 | 失败在途期间计数短暂可见（第 2.3 节 / 降级说明 5） |
| 8 | bridge 语言侧部分效果 | 语言侧「先应用 -1 再报错」的部分效果桥无法撤销（U-4 残余，B8v 已登记，本包未改变） |
| 9 | bridge 的 BUSY -> UNDECIDABLE | check_constraints 在 attach/detach 在途时判 UNDECIDABLE（降级说明 6） |
| 10 | host 表锁单点 | register/unregister 全序化（低频）；热路径只走 locate 短临界区 |
| 11 | host 交叉嵌套 call 死锁 | 第 7 节第 3 条；无确定性测试（未完成 9） |
| 12 | host gen 32 位回绕 | 2^32 次槽位复用后 ABA 防护弱化（只影响 locate 窗口）；sync.h 无 128 位接口 |
| 13 | host consistency 无锁快照 | 无并发 register/unregister 时精确（降级说明 7） |
| 14 | host depth 是全局门 | 任一回调在途时四个改状态入口一律 E_NOT_READY；并发下会被无关插件的长回调放大拒绝窗口（第 7 节第 3 条 c） |
| 15 | 无确定性调度注入 | barrier/阻塞回调提供的是「窗口」，不是受控调度器；concurrency-model.md 第 5 节第三项未建 |
| 16 | 未测 >16 线程 | 设计目标是 4~16 线程（D-025）；32/64 线程未测 |

---

## 10 平台与工具链

| 项 | 实测 | 证据 |
|---|---|---|
| 编译器 | cc.exe (Rev5, Built by MSYS2 project) 16.1.0（mingw-w64） | 全量构建通过（-Wall -Wextra -Werror -Wswitch-enum） |
| 线程 | pthread（winpthreads），-D_POSIX_C_SOURCE=200809L 由 Makefile 提供 | 并发测试（8/16 线程）全绿 |
| 锁对象大小 | sizeof(pthread_mutex_t)=8（本机） | sync.c 静态断言 + T1 报告；每插件锁 +8 B/槽 |
| 结构体实测 | sizeof(lv_journal)=2096、sizeof(lv_jwriter)=24、sizeof(lv_jblock)=2064、sizeof(lv_host_slot)=112（改造前 80）、sizeof(struct lv_host)=56、sizeof(lv_bridge_slot)=128、sizeof(lv_bridge_ref)=32 | 探针程序（临时目录，不入仓） |
| 原子载体 | lv_atomic_u64/u32（sync.h），实现为 __atomic_*（sync.c） | 本包只用 lv_a64_* / lv_a32_*，无直接 __atomic 调用、无裸 ++/--（桥计数） |
| 构建锁 | mingw32-make lock-check 前后均 [lock] free | A / B 前后复查 |
| 判定工具 | 无 TSan / ASan（本机没有）；替代 = 压力 + 精确断言 + 10 项变异 + 3 负例 + 5 次抗抖动 | 第 4/5/6 节 |
| 全量耗时 | 142 s（B，01:04:36 -> 01:06:57） | 时间戳 |

---

## 11 给协调者的待办（不在本包写区）

| # | 事项 | 位置 | 为什么必须由协调者做 |
|---:|---|---|---|
| 1 | 补三个头文件的**并发契约**：journal 的「读要求无在途 append / 归并顺序 / 写入者维度」；bridge 的「可多线程调用 / 回调锁外 / 锁序 / U-4 并发口径」；plugin 的「每插件锁 / 同线程嵌套 call 允许 / 交叉嵌套 call 会死锁 / 回调持锁」 | recovery.h / bridge.h / plugin.h | 共享写区 / 冻结头（第 0 节的 8 条缺口） |
| 2 | 若要求「日志彻底零锁」：批准把 **arena bump 改原子**（arena.c）并更新其并发契约 | src/kernel/arena.c（+ 头注释） | 共享文件 + 并发契约；本包不可写（降级说明 1） |
| 3 | journal 的写入者维度/并发快照：lv_journal_open 增加显式 writer 参数或「冻结/封存」接口；§10.6 物理时间戳若需要，要在接口加时钟源 | recovery.h | 接口变更流程 + ADR |
| 4 | 若 T4 需要 >64 位原子打包（serving+phase+记账）或弱内存序：扩充 sync.h | src/kernel/sync.h | 冻结头（第 8.7 节） |
| 5 | 更新 audit/error-code-registry.md：E_ARENA_FULL 的发射点加「journal 写入者子账用尽」；E_NOT_READY / E_STALE_HANDLE 在 host/bridge 并发路径的语义注记 | audit 共享写区 | audit 共享写区 |
| 6 | 复核 T3 出口判据：concurrency-model.md 第 6 节的 T3 出口「并发调用无泄漏」可标记为已达成（证据第 4/5/6 节）；判据计数与 final-acceptance.md 相应行更新 | audit 共享写区 | audit 共享写区 |
| 7 | 在 audit/collab-ledger.md 记录：T3 的三处原子化决策、journal 分配互斥量的论证、host 可重入锁与「交叉嵌套死锁」的已知代价 | audit 共享写区（只追加） | 台账只追加纪律 |

---

## 附：与 T2 报告「对 T3 的约束」的逐条回应

| T2 约束（report-T2 第 9 节） | 本包回应 |
|---|---|
| 第 1 条：不得在持有分片锁的路径内调用本层接口（非递归锁会自死锁） | 遵守：三处改动都不在持 T2 分片锁时调用 registry/pool；反向（T2 接口持锁回调本层）不存在 |
| 第 2 条：日志/恢复记录登记/池变更必须在释放分片锁后写 | 遵守：本包的日志写入不发生在任何分片锁内；T4 约束第 8.5 节第 1 条把同一纪律传给 T4 |
| 第 3 条：不得把 active_count / in_use 与其它全局量拼快照 | 遵守：本包不消费这两个量；第 8.6 节把「不得借用」写成 T4 约束 |
| 第 4 条：原子操作统一走 sync.h，不得混用裸 ++ | 遵守：桥计数全部 lv_a32_*；host 的 state/live/gen/count/used/depth 全部 lv_a32_*；journal 写入者 1..63 的计数 lv_a32_add（写入者 0 的旧字段例外，降级说明 2） |
| 第 5 条：registry/pool 不支持 grow，T3 要加资源必须新建对象 | 遵守：本包不碰 registry/pool 结构 |
| T4 第 1 条：handover 锁与分片锁不得嵌套 | 未涉及（本包不碰 handover）；第 8.5 节给出 T4 与 T3 三层的锁边界 |
| T4 第 2 条：I-D/I-E/I-G 的时刻必须由 fence 定义，聚合值不能当 fence | 第 8.1/8.2/8.6 节把它具体化为 handover.c 的行号级事实与判据 |
| T4 第 3 条：本层对象跨线程共享，锁与槽驻留 arena，arena 回收前必须无在途调用 | 遵守：本包的 adapter 也不新增 arena 寿命机制；T4 约束第 8.5 节第 1 条要求日志写不在 handover 锁内（避免把 arena 分配放进临界区） |
| T4 第 4 条：压力测试可复用 8 线程骨架；不得假设「还剩一个就必然成功」 | 第 8.8 节把它列为可复用骨架并重申该注意点 |
| T4 第 5 条：若需全局快照必须新增慢路径接口 | 第 8.6 节：本包的 count/op_at/recover 都不是并发快照；若 T4 需要，需要新接口（第 11 节第 3 条） |

---

**（报告完）**

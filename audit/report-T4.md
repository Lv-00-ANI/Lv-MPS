# report-T4 交接并发化 + 不变量的并发版本（D-025 多线程内核）

| 字段 | 值 |
|---|---|
| **package** | **T4：handover 并发化 + 不变量重表述（D-025 多线程内核 / audit/concurrency-model.md 第 6 节 T4 行）**。本批改的不是「怎么访问数据」，而是**「不变量说的是什么」**。<br>**1 个线性化点（派单第 1 条）**：把 I-D 的两个服务者标志 old_serving/new_serving 打包为**一个 64 位原子字** serving_word（匿名联合体与字段名保持白盒兼容），fence 的服务者转移是**一条** lv_a64_cas PK(1,0)->PK(0,1)（handover.c:983）；abort 的逆是**一条** lv_a64_cas（handover.c:1081）。合法取值只有两端，中间值 PK(0,0)/PK(1,1) 在实现里没有任何写路径。观察者（lv_ho_serving / 内部诊断 lv_ho_serving_pair）用**一条** 64 位 load 读同一个字（handover.c:293-296/1326），只能读到 CAS 前或 CAS 后的完整值 —— 不是「窗口很窄」，是取值域里不存在中间态。<br>**2 三条记账改原子（派单第 2 条）**：old_inflight/new_inflight/pending_writes/background_tasks 改为 lv_atomic_u32；enter/leave 用 lv_a32_add/sub（handover.c:598/619/668/692）；note 用 lv_a32_store（855/896）；safe_point 的三条判定（809-816）与 DRAINING->DRAINED 推进（432-437）与计数变更在**同一对象锁临界区**内，是稳定快照。D-018（HALF 记 failures）等既有语义不在本层，未受影响。<br>**3 四条不变量的并发版本（派单第 3 条，本批交付物）**：见第 3 节，按「原表述 / 并发下失效的原因 / 新表述（时间线 + 同步保证）/ 判据」逐条给出；文末给可直接进规格修订的规范文本。**I-D 的「任一时刻」已改写为「线性化点两侧各自成立」**。<br>**4 锁边界（派单第 4 条）**：每对象一把 lv_mutex（begin 时从 arena 一次取齐，handover.c:548），锁内只调用 sync.h 原语与 libc 纯函数；**不调用** journal / bridge / host。nm -u build/meta/handover.o 的未定义符号只有 lv_a32_* / lv_a64_* / lv_mutex_* / lv_arena_alloc / strcmp / strlen（无 lv_journal_* / lv_bridge_* / lv_host_*，无 malloc 族）—— 锁内无跨层调用是**可检查的**，不是口头承诺。交接日志的「同一线程写」约束写进第 4.3 节。<br>**并发测试**：新增 10 个并发用例 + 1 个诊断点用例（含 200 轮 fence 原子性压力、200 轮 abort 原子性压力、16 线程 fence 恰一赢家、8 线程 enter/leave 精确计数、200 轮 abort-vs-fence 竞争、I-F 并发 destroy/commit、I-G 并发 old_write、200 轮 DRAINED 推进 与记账 store 的互斥），test_handover 从 1014 checks 增到 **5961-6018 checks（0 failures）**。全套 mingw32-make clean test **exit 0**（20 unit / 219 negative / 48 adversarial，[all tests passed]）。<br>**变异矩阵 6 项**：M0 对照 0/5；M1（fence 两条原子 store）**5/5**；M2（fence 不取锁）4/5；M3（DRAINED 完成条件漏 pending）5/5；M4（leave 不取锁）**0/5（诚实登记为判别力边界）**；M5（abort 两条 store）**5/5**。<br>**负例 4 个**（必须失败样例，全部「对照组 + 变异体」两段结构）：真实现直跑各 5 次全 exit 1；官方套件全部 OK: failed as expected。 |
| **论域版本** | **DOMAIN-1**（绑定 LV-MPS-ENG-SPEC-001@v1.2）。未新增论域内类型：lv_ho 仍是不透明类型（未进公共头）；新增的同步载体 lv_mutex / lv_atomic_u64 / lv_atomic_u32 是 sync.h 已有类型（T1 已进论域）；未新增错误码（复用 §14.7 闭集）；未改任何共享文件（Makefile / scripts / src/lv_mps.h / src/kernel/sync.h / 任何 src/**/*.h 均零改动；sh scripts/check-ownership.sh -> 「未发现共享文件越界（改动 7 个文件）」）。 |
| **可写文件** | 1. src/meta/handover.c（修改，**1348 行 / 52469 B**；原 851 行 / 32243 B；18 个公共函数签名零变化，原 8 个内部诊断签名不变，新增内部诊断 lv_ho_serving_pair（非公共 ABI 面），共 27 个符号）<br>2. tests/unit/test_handover.c（修改，**2698 行 / 84114 B**，原 1633 行 / 52535 B；新增 10 个并发用例 + 1 个诊断点用例，原 1014 检查全部保留）<br>3. tests/negative/neg_handover_concurrent_fence_split.c（新建，**334 行 / 10075 B**）<br>4. tests/negative/neg_handover_concurrent_inflight_lost.c（新建，**263 行 / 8506 B**）<br>5. tests/negative/neg_handover_concurrent_abort_fence.c（新建，**323 行 / 10624 B**）<br>6. tests/negative/neg_handover_concurrent_destroy_write.c（新建，**428 行 / 13142 B**）<br>7. audit/report-T4.md（本报告）。<br>临时验证产物全部在 %TEMP%/t4-iso、%TEMP%/t4-mut/、%TEMP%/t4-full-test*-log，不落仓库、不进 build/。 |
| **命令** | 按实际执行顺序（PowerShell + MSYS2 mingw-w64；工作目录 C:/Users/xingg/Desktop/lv-MPS）：<br>**A 构建前置检查**：mingw32-make lock-check -> [lock] free。<br>**B 官方入口（完整套件）**：mingw32-make clean test -> **exit 0**，2026-12-10 01:59:32 -> 02:02:23（**171 s**），日志 %TEMP%/t4-full-test-final.log，末行 [all tests passed]；计数 unit=20 / negative=219 / adversarial=48；其中 unit test_handover: **5961 checks, 0 failures**、unit test_handover_corrupt: 348 checks, 0 failures；4 个新负例 OK: failed as expected。结束复查 mingw32-make lock-check -> [lock] free。<br>**B2 收尾复验**：报告定稿后再跑 mingw32-make test -> **exit 0**（2026-12-10 02:09:48，[all tests passed]；20 unit / 219 negative / 48 adversarial；源码自 01:59 后未改，仅新增本报告）。<br>**C 抗抖动（官方产物直跑）**：build/test_handover.exe x5 -> 5988 / 5970 / 5970 / 6003 / 5965 checks，**fails=0/5**；新负例隔离编译后各 x5 -> **exit 1,1,1,1,1**（4 个文件全部）。<br>**D 变异测试（%TEMP%/t4-mut，不入仓）**：对 src/meta/handover.c 副本施加单点变异 -> 与 tests/unit/test_handover.c 隔离编译（同一 -Werror 旗标）-> 每个变异体跑 5 次取 exit（矩阵见第 6 节）。<br>**E 判别力探针（%TEMP%，不入仓）**：两条 store 的 fence 变异体在「4 读者 x 单轮 fence」下命中率 11/100 轮（决定压力测试轮数取 200）；leave 不持锁变异体 2000 轮专用探针 0 命中（登记为判别力边界）。<br>**F 结构/所有权检查**：git status --porcelain（仅本包 7 个可写文件）；sh scripts/check-ownership.sh；sh scripts/check-ascii.sh；nm -u build/meta/handover.o；结构体探针（sizeof(lv_ho)=160、arena begin 成本 168 B、热路径 0 B）。 |
| **退出码** | **0**（最后一条命令 = B 的 mingw32-make clean test，exit 0；C 中负例 5/5 exit 1 属设计预期；D 中 M0 对照 exit 0 = 绿、变异体被测出时单测 exit 1 属判据成立；E/F exit 0）。 |
| **产物证据** | **官方全量日志（%TEMP%/t4-full-test-final.log，728 行）**：<br>[unit] tests/unit/test_handover.c -> test_handover: 5961 checks, 0 failures<br>[unit] tests/unit/test_handover_corrupt.c -> test_handover_corrupt: 348 checks, 0 failures<br>[negative] tests/negative/neg_handover_concurrent_fence_split.c -> OK: failed as expected<br>[negative] tests/negative/neg_handover_concurrent_inflight_lost.c -> OK: failed as expected<br>[negative] tests/negative/neg_handover_concurrent_abort_fence.c -> OK: failed as expected<br>[negative] tests/negative/neg_handover_concurrent_destroy_write.c -> OK: failed as expected<br>[adversarial] tests/adversarial/adv_handover_fuzz.c -> ADV PASS: 2500 条随机交错序列（每条约 48 步）未找到 I-D/I-E/I-F/I-G 反例<br>[all tests passed]（02:02:23；20 unit / 219 negative / 48 adversarial）<br>**产物文件时间戳**：build/meta/handover.o 51080 B 01:59:43；build/liblvmps.a 894018 B 01:59:44；build/test_handover.exe 628453 B 01:59:57；build/neg_handover_concurrent_fence_split.exe 342894 B 02:00:59；build/neg_handover_concurrent_inflight_lost.exe 342464 B 02:01:00；build/neg_handover_concurrent_abort_fence.exe 347200 B 02:00:58；build/neg_handover_concurrent_destroy_write.exe 349077 B 02:00:59。<br>**结构/锁边界证据**：nm -u build/meta/handover.o = lv_a32_add/lv_a32_init/lv_a32_load/lv_a32_store/lv_a32_sub/lv_a64_cas/lv_a64_init/lv_a64_load/lv_arena_alloc/lv_mutex_create/lv_mutex_lock/lv_mutex_unlock/strcmp/strlen（**无 journal/bridge/host 符号、无 malloc 族**）。<br>**结构体实测（探针，不入仓）**：sizeof(lv_ho)=160、_Alignof=8；begin 前 arena used=0、begin 后 168 B（对象 160 + 互斥量 8）、之后全部路径 0 增量；offsetof(serving_word)=offsetof(old_serving)=80。<br>**变异矩阵（D）**：M0 0/5、M1 5/5、M2 4/5、M3 5/5、M4 0/5、M5 5/5（第 6 节）。<br>**git status** 仅本包 7 个可写文件；check-ownership -> 「未发现共享文件越界」；check-ascii -> OK；结束后 mingw32-make lock-check -> [lock] free。 |
| **不变量覆盖** | **I-D（并发版）**：载体 = 单字原子 serving_word（old/new 打包，offset 80 重叠，静态断言 handover.c:253-260）；fence/abort 各一条 CAS（983/1081）；观察者一条 64 位 load（293-296）。判据：16 线程 fence 恰 1 成功/15 E_NOT_READY；200 轮 fence 压力 + 200 轮 abort 压力下读者只读到 (1,0)/(0,1)，非法组合恒 0；负例 neg_handover_concurrent_fence_split / neg_handover_concurrent_abort_fence；变异 M1/M5 5/5 检出。<br>**I-E（并发版）**：abort 的逆是单条 CAS；受治理状态面规范字节的读出改为「一次 64 位读 + old_alive」（handover_state_canon -> ho_serving_read，handover.c:345）；abort 仍先执行逆、再从快照验证（绝不回写快照）；并发 enter/leave 的记账不回滚（D-014 / 原语义）。判据：200 轮 abort-vs-fence 竞争最终只能落在 ABORTED + 归 old + 规范字节回 begin；既有 I-E 用例全绿；负例 neg_handover_concurrent_abort_fence。<br>**I-F（并发版）**：destroy_old 的相位判定与 old_alive 写在同一临界区（handover.c:1101-1135）；与 commit 竞争由锁串行化。判据：FENCED 下 8 并发 destroy 全 E_NOT_READY；8 destroy + 1 commit 竞态成功次数至多 1、终态 COMMITTED 且 old 已销毁；二次 destroy E_DESTROYED；负例 neg_handover_concurrent_destroy_write。<br>**I-G（并发版）**：old_write 持锁读相位（742-781），排空完成（DRAINED）的判定与三条计数归零在同一临界区（432-437）。判据：DRAINING 期间写者线程有 LV_OK（在途任务必须能写完）；排空完成后 1000 次 old_write 全 E_DRAINING；负例 neg_handover_concurrent_destroy_write 的 I-G 段。<br>**安全移交点 / 三态纪律**：三条记账的三态判定（809-816）在锁内是稳定快照；PROBLEM 不降格；既有 safe_point 矩阵用例全绿。<br>**D-018 / D-021 等既有语义**：不在本层（effect/report 层），未改动；abort 不清记账、E_DESTROYED 终止态语义、错误码闭集全部保持。<br>**§7.7 热路径零分配**：begin 付清对象 + 互斥量；此后零分配（负例 neg_handover_hot_path_alloc 仍绿；探针 ops delta=0）。<br>**D-025 T4 出口「I-D/I-G 在多线程下成立」**：上述并发判据 + 4 负例 + 6 变异。 |
| **违规样例** | **4 个必须失败样例，全部在官方套件里 OK: failed as expected（B），真实现隔离直跑 5/5 exit 1**；每个都是「对照组 + 变异体」两段结构（只写恒假断言会永远绿；对照组成立时样例必红）：<br>1. tests/negative/neg_handover_concurrent_fence_split.c —— 被禁止：**I-D 转移是两条独立 store（两个时刻）**。对照组：真库 16 线程 fence 恰 1 成功、4 读者只读到 (1,0)/(0,1)。变异体：plain 两字段 + 确定性窗口，展示 fence 两 store 之间 serving=0、abort 两赋值之间 serving=2。<br>2. tests/negative/neg_handover_concurrent_inflight_lost.c —— 被禁止：**inflight 用普通整数读改写**。对照组：真库 8 并发 enter -> 恰 8、8 并发 leave -> 0 并 DRAINED + fence 成功。变异体：8 线程先读同一旧值再写回 -> 只记成 1（丢 7）。<br>3. tests/negative/neg_handover_concurrent_abort_fence.c —— 被禁止：**abort 逆与 fence 转移无检查-动作原子性**。对照组：200 轮 fence vs abort -> abort 恒 LV_OK、fence 仅 LV_OK/E_NOT_READY、终态 ABORTED + 归 old + 规范字节回 begin。变异体：plain 状态 + 确定性交错，展示 serving=0、serving=2、以及两个操作效果并存（pair=(1,1)）。<br>4. tests/negative/neg_handover_concurrent_destroy_write.c —— 被禁止：**I-F 无相位门 / 重复销毁；I-G 无排空触发点**。对照组：FENCED 下 8 并发 destroy 全拒、提交后恰一次成功、8 destroy+commit 竞态至多 1 次成功；DRAINING 期间可写、排空完成后 1000 次全 E_DRAINING。变异体：FENCED 下 destroy 成功、两线程同读 old_alive=1 双双成功、DRAINED 后 old_write 成功。<br>既有 12 个单线程 neg_handover_* 与 4 个 adversarial（serving_corrupt / corrupt_phase / snapshot_tamper / fuzz）全部保持绿。 |
| **未完成** | 1. **无 TSan / ASan**（本机没有）：替代证据 = 精确断言（16 赢家=1、8->0、200 轮非法组合=0）+ 5 次抗抖动 + 6 项变异 + 4 负例 + 2500 条对抗 fuzz；不宣称「已证明无数据竞争」。<br>2. **无确定性调度注入**：并发窗口靠 gate/阻塞读者构造；concurrency-model.md 第 5 节第三项手段未建。压力测试只能统计性检出（M1 单轮命中率 11%，200 轮才接近必然）。<br>3. **M1（fence 两条原子 store）不是被确定性测试钉住的**：它由 200 轮压力测试以统计方式检出（5/5），而不是像负例那样用受控窗口直接证明。诚实记录：不加压力轮数时它 0/5 漏过。<br>4. **M4（leave 不取对象锁）未被单测检出**：其危险交错窗口在 leave 的连续原子 load 之间（ns 级），2000 轮专用探针 0 命中；该处「锁内减」的保证目前靠代码结构（ho_leave_locked 只在持锁的 wrapper 内被调用）与审查，不靠黑盒测试。登记为判别力边界（与 T3 的 B1 80% 同类、更极端）。<br>5. **跨调用拼接观测没有原子快照接口**：公共头没有「一次读回 serving 与 owner」的函数（内部诊断 lv_ho_serving_pair 不在公共头）；phase_of 与 serving 两次调用之间可以跨 fence。只保证逐调用线性化，不承诺两次调用同一时刻（第 1.7 节 / 破坏情况③）。<br>6. **未测 >16 线程**：并发测试按 8/16 对齐 D-025 的 4~16 线程；32/64 线程下锁竞争与调度行为未测。<br>7. **未做性能基准**：只给算法代价（每次状态转移 1 次 pthread mutex + 常数次原子；无锁读者 1 次 64 位 load），没有吞吐/伸缩曲线/伪共享测量（第 8 节破坏情况②给出定性影响）。<br>8. **对象/锁生命周期无接口**：sync.h 无锁销毁；arena reset/destroy 前必须没有线程在对象上或在锁上（写在 handover.c 文件头并发契约，未在公共头）。<br>9. **未更新 audit 共享文件**：error-code-registry.md（E_ARENA_FULL 新发射点）、concurrency-model.md 第 6 节 T4 出口勾选、final-acceptance.md、collab-ledger.md（共享写区，第 9 节）。<br>10. **未做 handover_class 策略动作 / r0-r2 中断级别**（G32/G34 既有缺口，仍不在本层）。 |
| **降级说明** | **T4-1（选每对象互斥量，而不是无锁打包）**：I-D 需要 old+new 两个 32 位标志（白盒兼容字段名，且两标志设计是 I-D 非恒真空的前提），再加 phase 是 96 位，超过 sync.h 的 u64 CAS 上限；128 位 CAS 需要扩冻结头（T3 §8.7，本包不扩）。因此选「每对象一把 lv_mutex（write-side 串行化）+ I-D 两标志单独打包成 64 位原子字（观察者无锁单字读）」的组合。这不是「有锁就行」：锁把检查-动作做成不可分割的临界区，单字 CAS 把 I-D 转移做成一条指令，两者各解决一半问题（第 1 节）。代价：对象内全部修改与多字段观测串行（破坏情况②）。<br>**T4-2（只打包 (old,new)，不打包 phase）**：phase 与 I-D 的跨字段一致性由「相位读点全部持锁」保证；锁外读者只观察 I-D（lv_ho_serving / lv_ho_serving_pair），因此不会把 phase 与 serving 拼成中间态。残余：跨调用拼接（第 1.7 节）。<br>**T4-3（begin 多一次分配）**：互斥量从同一 arena 分配（8 B），begin 总成本 168 B；热路径零分配仍成立（负例 neg_handover_hot_path_alloc 绿；探针 ops delta=0）。若 lv_mutex_create 失败（arena 不足或 pthread_mutex_init 失败），begin 返回 E_ARENA_FULL（闭集里与容量相关的码；对象不发布、*out 保持 NULL）。这是 E_ARENA_FULL 的新发射点（上报第 9 节第 5 条）。<br>**T4-4（全部公开修改入口改为非递归锁 + locked 形态）**：handover 没有回调、没有跨层调用，因此不存在重入场景；非递归 lock 的纪律是「临界区内只调用 ho_*_locked / sync.h / libc」，由前置声明与编码结构保证（handover.c:445-455）。<br>**T4-5（观测语义变化）**：inflight/phase_of/safe_point/state_bytes/snapshot_*/pending/background 由「无锁普通读」改为「持锁快照」；原契约（损坏时如实返回、不夹逼）不变。lv_ho_serving 保持无锁（I-D 的观察点）。<br>**T4-6（白盒兼容）**：匿名联合体保留 old_serving/new_serving 字段名与内存重叠（静态断言 253-260），既有白盒用例（adv_handover_serving_corrupt / corrupt_phase / snapshot_tamper / test_handover_corrupt）无需改写即全绿；生产写路径只有 begin 的整字 store 与 fence/abort 的整字 CAS，白盒直接写字段只用于单线程损坏测试。<br>**T4-7（派单第 3 条判据与规格冲突，按规格修正）**：派单写「并发 abort 与 fence 竞争：结果只能是 fence 成功或 abort 成功，不得两者都成功」。但 §8.9 E 步的逆是「切回原服务者」，冻结状态机与既有用例（test_abort_ie_fenced、neg_handover_abort_restore）要求 **FENCED 相位 abort 必须成功**；因此从 DRAINED 出发，fence 先成功后 abort 再成功是合法的**串行序**，「不成功者被拒」的判据在规格下不可达。本包按 §8.9/§14.3 修正为：**不得两者效果并存**（终态只能是 abort 端点 ABORTED + 归 old，fence 的转移必被撤销；中间观察只允许 (1,0)/(0,1)），并在测试 test_concurrent_abort_fence_race / 负例 neg_handover_concurrent_abort_fence 中钉住。该判据冲突上报协调者（第 9 节第 7 条）。<br>**T4-8（结构体从 152 B 到 160 B）**：+1 个 lv_mutex 指针（8 B）；计数器由 uint32 改成 lv_atomic_u32 不改变大小（本机 _Atomic uint32_t = 4 B）。 |

---

## 0 接口核对（逐条对照规格原文核对 handover.h；硬纪律 4）

> 派单硬纪律 4：逐条对照规格原文核对我给的接口注释，不一致就上报。下表是逐条结果；「缺口」= 冻结头里没有并发契约，实现按 D-025 落地但调用方从头文件看不到。

| # | 原文（文件:行 / 规格节） | 核对结论 | 处置 / 上报 |
|---:|---|---|---|
| 1 | handover.h:6 「I-D 切换前后，任一时刻恰有一个实例服务同一槽位（fence 是唯一转移点）」 vs §14.3 同文 | **字面一致，语义在并发下欠定义**：「任一时刻」在 D-025 下无意义（T3 §8.1-8.2 已指出）；另「同一槽位」跨对象唯一性本层无载体。 | 本包给出 I-D 并发版本（3.1）；头文件措辞不改（冻结），上报第 9 节第 1/2 条。 |
| 2 | handover.h:7 「I-E 中止后任务状态与开始前一致（用规范字节等价；状态须被快照覆盖）」 vs §14.3 + §8.11 | **一致**：规范字节 + 快照覆盖 + 摘要/序列化版本双记录都在实现里；「一致」在并发下只能对受治理状态面成立（在途/缓冲/后台是真实工作，不回滚）。 | 新表述见 3.2；无实现偏离。 |
| 3 | handover.h:8 「I-F 提交前旧实例的状态不可被销毁」 vs §14.3 | **一致**；并发下需补「与 commit 竞争的线性化点」措辞。 | 新表述见 3.3。 |
| 4 | handover.h:9 + 55-59 「I-G 旧实例声明『排空完成』后不得再写；触发点 = DRAINED 起」 vs §14.3 + §8.2 + D-014 | **一致**（D-014 的裁决在头与实现里一致：DRAINING 期间在途任务可写）。 | 新表述见 3.4。 |
| 5 | handover.h:39-41 「同一槽位在任一时刻只能存在一个 handover 对象」 | **接口无法强制**（无槽位表参数）：本层只能保证单对象内 I-D；两个对象同名槽位各自 fence 成功。并发下更不可判（两个对象可同时 fence）。 | 调用方义务 + B8 槽位表；上报第 9 节第 4 条；破坏情况①。 |
| 6 | handover.h:72-74 「safe_point 三态：TRI_PROBLEM 有在途请求或待写缓冲」 | **注释漏列第三条**：规范 §8.5 与实现都含「后台任务」（D-013）；头注释只在上面正文提到三载体，三态映射行漏了后台任务。 | 冻结头不改；上报第 9 节第 3 条。 |
| 7 | handover.h:92-93 「fence：唯一转移点。要求 safe_point == TRI_LEGAL，且此刻恰有一个服务者。完成前后都必须满足 I-D（服务者数恒为 1）」 | **意图一致，并发机制未写**：「此刻」的检查-动作原子性在头里没有载体说明（实现用对象锁 + 单字 CAS）。 | 第 1 节给出线性化点定义；上报第 9 节第 2 条（头缺并发契约）。 |
| 8 | handover.h:105-108 「serving：合法对象恰好为 1；损坏时如实返回、不夹逼」 | **一致**：lv_ho_serving 仍无锁单字读 + 求和；损坏时 0/2/3 如实返回。并发下它有明确的线性化点（单条 64 位 load）。 | 无 |
| 9 | handover.h:122-137 「统一前置约定：闭集头字段损坏 -> 每个修改入口 E_INTERNAL 且对象字节不变；内容损坏 -> 先回滚再验证的固有顺序」 | **一致**：F1 自检改为「先取锁、锁内 ho_internals_ok、失败只解锁返回」；灰盒用例（adv_handover_corrupt_phase / serving_corrupt / snapshot_tamper / test_handover_corrupt 348 checks）全绿。 | 无；新增锁不改变「对象零字节变更」（锁对象在 arena 上，不在 lv_ho 内）。 |
| 10 | handover.h 全文 | **缺并发契约**：没有一行写「哪些入口可多线程调用 / 逐调用线性化 / 锁不可重入 / arena 生命周期 / 跨调用不承诺快照 / lv_ho_serving_pair 是否公共」。 | 实现按 D-025 落地并写进 handover.c 文件头；上报第 9 节第 2 条。 |

**接口核对小结**：6 条注释级缺口/待补（#1 的「任一时刻」、#5 跨对象唯一性、#6 后台任务漏列、#7 线性化机制、#10 并发契约；另 #2/#3/#4/#8/#9 一致）—— 全部落在**冻结头**（handover.h），本包一行未改，只能上报。

---

## 1 问题 1：fence 要有线性化点

### 1.1 现状（T3 报告 §8 的行号级事实，逐条对照）

| T3 §8 判据 | 改造前的事实（handover.c 原行号） | T4 处置 |
|---|---|---|
| §8.1 第 1 行：struct 全是普通 uint32、零原子零锁 | 原 handover.c:94-121 的 phase/old_serving/new_serving/old_inflight/new_inflight/pending_writes/background_tasks/inv_*/snap_* 全是普通字段 | phase/alive/逆记录/快照仍普通字段（但全部在对象锁内读写）；三条记账改为 lv_atomic_u32；两个服务者标志打包为 lv_atomic_u64 |
| §8.1 第 2 行：fence 的转移是多条相邻赋值 | 原 633-635 写逆、640-641 两条赋值、642 写 phase | 新 975-981 写逆（锁内）、**983 一条 CAS**、990 写 phase；I-D 转移只有一条指令 |
| §8.1 第 3 行：注释「中间态不可观察」只在单线程成立 | 原 637-639 的注释 | 删除该论证，改为单字原子 + 锁的定义（handover.c:32-76 的并发模型段） |
| §8.1 第 4 行：abort 恢复是多条赋值 | 原 693-694 两条赋值 | **1081 一条 CAS**（期望 cur、目标逆记录的 PK），再写 phase=ABORTED（1090） |
| §8.2：fence 的三个并发线程可同时通过检查 | 原 618-627 检查 + 640-642 动作，无互斥 | 915-930 公开入口先取对象锁；锁内检查（相位 + safe_point + 逆记录）与转移不可分割；第二/三个 fence 拿到锁后相位已是 FENCED -> E_NOT_READY |
| §8.2：safe_point 的三条记账检查必须与 CAS 同临界区 | 原 522-523 锁外普通读 | 799-820 在锁内对四条计数做原子 load 的稳定快照；fence 在锁内调用 ho_safe_point_locked |
| §8.2：用 ho_state_consistent（普通读）当门不是原子的 | 原 184 两字段求和 | 304-311 改为单次 64 位 load 后求和（ho_serving_read），不再分别读 |
| §8.3-8.4：记账丢更新 / 混合读 / 绝对值 store | 原 419/443 的 -= 1、522-523 的两个 ==0、557/588 的普通 store | 598/619/668/692 的原子 RMW、809-816 的锁内四条 load、855/896 的原子 store |
| §8.5：锁内不得调 journal/bridge/host | 原层没有锁，也没有跨层调用 | 新增的锁内仍只有 sync.h + libc；nm 证据（第 4 节） |
| §8.7：>64 位打包需扩 sync.h | — | 没有扩：只打包 (old,new)=64 位，phase 不进单字（第 1.5 节说明为什么可以） |

### 1.2 设计：I-D 单字原子 + 每对象互斥量

两个同步载体，分工明确（handover.c:32-76 文件头「T4：并发模型」段）：

1. **I-D 单字原子 serving_word**（handover.c:205-218）：匿名联合体把 old_serving（低 32 位）与 new_serving（高 32 位）打包成一个 lv_atomic_u64；
   - 静态断言（253-260）保证 (a) ho_pair 恰好 8 字节、(b) old_serving 与 serving_word 同偏移、(c) new_serving 紧接 old_serving、(d) 结构体对齐在 arena 闭集内。
   - 生产写路径只有三处：begin 的整字 lv_a64_init 写 PK(1,0)（523）；fence 的整字 CAS PK(1,0)->PK(0,1)（983）；abort 的整字 CAS cur->PK(inv)（1081）。
   - 读路径只有一处：ho_serving_load 的一条 lv_a64_load（293-296）；ho_serving_read 把它拆成两字段（298-302）。所有需要「谁是服务者」的内部判定都走这个单次读（ho_state_consistent 304、ho_state_canon 345、drain/fence/commit/abort 的检查）。
2. **每对象互斥量 h->mu**（handover.c:236-248 的字段注释、548 的创建）：串行化 10 个修改入口与全部多字段观测（第 4 节清单）。

### 1.3 线性化点：哪条指令

| 操作 | 线性化点 | 位置 |
|---|---|---|
| **fence 的 I-D 转移（前向，「fence 前」->「fence 后」）** | **成功的那一条 lv_a64_cas(&serving_word, PK(1,0), PK(0,1)) 指令** | handover.c:983 |
| **abort 的 I-D 回滚（逆）** | **成功的那一条 lv_a64_cas(&serving_word, cur, PK(inv_old,inv_new)) 指令** | handover.c:1081 |
| fence 的其余效果（相位 FENCED、逆记录） | 同一对象锁临界区（915-930 的 lock..unlock；逆 975-981、相位 990） | 临界区内 |
| 其它状态转移（drain/commit/相位写/记账） | 各自对象锁临界区 | 各公开入口 |
| I-D 观察（lv_ho_serving / lv_ho_serving_pair） | **一条 64 位原子 load** | 293-296 / 1326 |

**为什么是「一个」线性化点而不是两个**：I-D 的载体是**一个** 64 位字；fence 对该字的写入只有**一次** RMW（CAS），不是两次 store。无论观察者在哪个时刻 load，它读到的要么是该 CAS 之前的值 PK(1,0)，要么是 CAS 之后的值 PK(0,1)；不存在「该字处于 PK(0,0) 或 PK(1,1)」的时刻，因为实现里没有写这两个值的路径。abort 同理（(0,1)->(1,0) 一条 CAS）。

### 1.4 为什么观察者只能看到两端

1. **取值域**：合法对象在任何时刻的 serving_word 取值属于 {PK(1,0), PK(0,1)}；PK(0,0)/PK(1,1) 不是「很少出现」，而是**从未被写入**（生产写入点见 1.2 的三处；静态断言保证字段与字重叠）。
2. **读也是一个原子动作**：lv_ho_serving（1158）与内部诊断 lv_ho_serving_pair（1326）都只做一次 ho_serving_load -> 一条 lv_a64_load，然后求和/拆分。一个 64 位 load 不可能读到「一半旧一半新」；它在全序上取某个单一值。
3. **锁外读者不被阻塞**：I-D 观察不需要对象锁，因此在 fence 临界区执行的任何时刻都可以读；读到的是 CAS 前或 CAS 后的字，二者都是合法端。
4. **锁内读者看到完整临界区**：phase_of/safe_point/inflight/state_bytes 等持锁观测与 fence 的整个临界区互斥，只能看到「整个临界区之前」或「整个临界区之后」的状态（不会看到 phase=FENCED 之前/之后的半套）。
5. **发布次序**：fence 在锁内先写逆记录（975-981）、再 CAS（983）、最后 phase=FENCED（990）；因此锁外读者一旦读到 PK(0,1)，说明 I-D 转移已经发生（相位写在同一临界区内随后完成，而相位读者都持锁，只能在 unlock 后读到完整的 FENCED）。abort 是 CAS（1081）-> phase=ABORTED（1090）-> 快照验证（1095）。

**判据（可执行）**：test_concurrent_fence_single_winner（16 个 fence 线程 gate 同时起跑：恰 1 个 LV_OK、15 个 E_NOT_READY；4 个读者在 fence 前后只读到 (1,0)/(0,1)，且两端都观察到）；test_concurrent_fence_atomicity_stress（200 轮，每轮 4 读者 + 一次 fence，非法组合累计恒 0）；test_concurrent_serving_observation_abort / test_concurrent_abort_atomicity_stress（abort 的逆同理）。

### 1.5 为什么不是「两条原子 store」，为什么不是 >64 位打包

- **两条 store 仍是两个时刻**：如果 fence 写成 lv_a64_store(PK(0,0)) 再 lv_a64_store(PK(0,1))（或先 old=0 再 new=1 的两次单字段原子写），锁外读者可以在两次之间读到 serving=0；abort 写成先 old=1 再 new=0 则中间读到 serving=2。这正是 T3 §8.1 点名的「两个线性化点」，也正是负例 neg_handover_concurrent_fence_split 的变异体在受控窗口里稳定演示的东西（第 7 节）。**T4 的判据是「中间值不存在于写集合」，不是「窗口很窄」。**
- **为什么只打包 (old,new) 而不打包 phase**：phase + old + new = 96 位 > u64；sync.h 只有 u64 CAS、没有 128 位 CAS（冻结头，T3 §8.7 要求「若需要 >64 位打包必须请协调者扩 sync.h」，本包不扩）。I-D 说的是「谁在服务、恰有一个」，只需要 (old,new) 这一对；phase 是编排状态，**全部相位读点都持对象锁**（第 4 节），因此它不进入 I-D 的单字判据。这条边界明确登记在 1.7 与破坏情况③。
- **为什么保留两个显式标志而不是单值 server 字段**：单值字段会让「serving 变 2」在结构上不可能，使 I-D 成为恒真空断言；两个标志让「只取不放」暴露为 serving=2（既有的 adv_handover_serving_corrupt 与 neg_handover_serving_two 仍依赖这一点）。单字原子只是把两标志的更新做成一条指令，没有把它们合成一个值。

### 1.6 并发的第二个 fence 为什么不能「也成功」

公开入口 lv_ho_fence（915-930）先 ho_lock(h)（922），第二/第三个 fence 线程在 mutex 上等待；第一个 fence 完成后相位已是 FENCED，后续拿到锁的线程在 ho_fence_locked 的相位门（952-955）返回 E_NOT_READY。因此「恰一个成功」由锁给出；即使锁被错误移除，CAS 的期望值 PK(1,0) 也使第二个 CAS 失败（但那时失败者的错误码会从 E_NOT_READY 变成 E_INTERNAL —— 变异 M2 的检出面，见第 6 节）。16 线程实测：1 个 LV_OK + 15 个 E_NOT_READY。

### 1.7 发布次序与残余边界（必须写清，不扩大承诺）

- **逐调用线性化**：每个公开入口的一次调用对应一个线性化点；返回值是该点上的合法状态。
- **跨调用拼接不是快照**：先 lv_ho_phase_of 再 lv_ho_serving 的两次调用之间可以跨一次 fence（读到 DRAINED + 新服务者，或 FENCED + 旧服务者的组合在理论上可拼接）；I-D 本身（单次 lv_ho_serving/lv_ho_serving_pair 读）不会被拼坏。公共头没有「一次读回 phase + serving 组合」的观测面（冻结），需要组合的调用方必须自备同步或等协调者补接口（上报第 9 节第 2/8 条）。
- **锁外 I-D 读者看到「已转移、相位未写」**：CAS 在 phase 写之前；由于相位读者全部持锁，这一瞬间只对「不持锁且只读 I-D」的观察者可见，而它们看到的只是两个合法端之一（归 new），不是中间态。

---

## 2 问题 2：三条记账改原子

### 2.1 逐处对照（T3 §8.3-8.4 的行号判据 -> 新实现）

| 项 | 改造前（原行号） | 改造后（新行号 / 机制） | 并发失效原因（T3 判据） | 判据 |
|---|---|---|---|---|
| enter(old) +1 | 原 360（普通 ++） | 598：lv_a32_add(&h->old_inflight, 1u) | 普通读改写丢更新 | test_concurrent_inflight_exact：8 并发 enter -> inflight 恰 8 |
| enter(new) +1 | 原 380 | 619：lv_a32_add(&h->new_inflight, 1u) | 同上 | 同上波 3：8 线程各 50 轮 enter/leave(new) -> 全 OK |
| leave(old) -1 | 原 419：h->old_inflight -= 1u | 668：lv_a32_sub，且「==0 -> E_NOT_READY」在锁内先读（665） | 两个并发 leave 丢更新 -> safe_point 假粘滞；下溢 | 8 并发 leave -> 0 且 DRAINED（若丢更新则卡在 DRAINING，断言失败） |
| leave(new) -1 | 原 443 | 692：lv_a32_sub，下溢检查 689 | 同上 | 同波 3 + 既有 abort 后 leave 用例 |
| safe_point 的三条判定 | 原 522-523 两次普通读（新旧混合） | 809-816：锁内四条 lv_a32_load 的稳定快照（old/new/pending/background） | 混合读把 LEGAL 判早/判晚 | test_safe_point_matrix 全绿；test_concurrent_drain_transition_atomic 200 轮 |
| DRAINED 的进入条件 | 原 249-254（普通读四字段） | 415-421 + 432-437：锁内读四条计数，全部 0 才推进 | 判定与计数变更不同步 -> DRAINED 与 pending 同时非零 | test_concurrent_drain_transition_atomic：终态不允许「DRAINED 且 pending=1」 |
| note_pending_write 绝对值 | 原 557 普通 store | 855：lv_a32_store | 普通 store 与 safe_point 的读无同步；混合读 | 同上 + 既有 note/pending 矩阵用例 |
| note_background 绝对值 | 原 588 普通 store | 896：lv_a32_store | 同上（延迟写入陷阱的第三条） | 同上 + 既有 background 矩阵用例 |

### 2.2 为什么「原子类型 + 锁内 RMW」两层都要

- 对象锁已经保证同一修改入口的临界区互斥，因此严格说「锁内普通 +=」在正确加锁时也不会丢更新；本包仍把计数改成原子类型并走 lv_a32_add/sub/store/load，理由是：(a) T3 §8.4 明确要求「原子减或对象锁内减」，两层都做才与该条判据的字面对齐；(b) 未来若某个入口忘了取锁（并发缺陷的典型形态），原子 RMW 仍保证计数不丢（安全性优先于可观测性）；(c) 观测面（safe_point/inflight/pending/background 的读）在锁内做，但原子类型让「损坏时的如实返回」与「读不撕裂」在语言层有定义。
- **残留边界要诚实**：由于锁内执行，黑盒测试无法区分「原子 RMW」与「锁内普通读改写」（两者在 x86 上都精确）。变异 M4（leave 不取锁）就是用来检验锁的必要性的，但它 0/5 未被检出（第 6 节），所以「锁 + 原子」的判别主要靠结构审查与 T3 的判据，不靠测试。这一点登记在未完成 4。

### 2.3 D-018 等既有语义的保持

- D-018（HALF 记 failures）在 effect/report 层，本层不涉及；handover 的 abort 仍然**不清空**在途/待写/后台记账（清空 = 记账谎报，之后 leave 必然失配），既有 test_abort_ie_keeps_inflight / neg_handover_abort_restore 全绿。
- D-014（I-G 触发点 = 排空完成而不是开始排空）：old_write 在 DRAINING 返回 LV_OK（在途任务必须能写完），DRAINED/FENCED 返回 E_DRAINING，COMMITTED 起 E_DESTROYED，ABORTED 恢复 LV_OK —— 既有 old_write 矩阵全绿。
- E_DESTROYED 的终止态语义、错误码闭集、I-E 的「快照不回写」纪律均未改变。

---

## 3 问题 3：不变量的并发版本（本批交付物）

> 格式（派单固定）：原表述 / 并发下失效的原因 / 新表述（在什么时间线上、用什么同步保证）/ 判据（可测的检查方式）。
> 规格原文取自 LV-MPS-ENG-SPEC-001@v1.2 §14.3（第 2077-2086 行）与 §8.1-8.11。

### 3.1 I-D —— 服务者恰好一个

| 项 | 内容 |
|---|---|
| **原表述** | §14.3：I-D「切换前后，任一时刻恰有一个实例服务同一槽位」。 |
| **并发下失效的原因** | 具体交错 1：改造前 fence 的服务者转移是两条相邻赋值 old_serving=0（原 640）与 new_serving=1（原 641）；读者在两条之间读 old+new 得 serving=0（无人服务）。具体交错 2：abort 的逆是 old_serving=inv_old（原 693）与 new_serving=inv_new（原 694）两条赋值；读者在两条之间读到 (1,1) 得 serving=2（两人同时服务）。具体交错 3：fence 的检查（原 618-627）与转移（原 640-642）分处多个时刻，两个并发 fence 可以都读到 DRAINED+old_serving==1，都进入转移（逆记录被覆盖、服务者被交换多次）。具体交错 4：跨对象同槽位没有任何本层载体（原 39-41），两个 handover 对象可各自 serving==1、各自 fence 成功，局部判据全绿而全局 I-D 被破坏。 |
| **新表述** | 对每个交接对象 H，把 H 上的所有 API 调用按**线性化点**排成一个全序：fence 的 I-D 转移点是 handover.c:983 那条成功的 **64 位 CAS**（把 serving_word 从 PK(1,0) 改成 PK(0,1)）；abort 的 I-D 回滚点是 1081 那条成功的 **64 位 CAS**（cur -> PK(inv_old,inv_new)）；其余转移/观测的点分别是各自对象锁临界区（915-930 / 各公开入口）内的一次原子动作。I-D 的并发版本要求：**对 H 的每一次观察（单次 lv_ho_serving 或单次 lv_ho_serving_pair）所对应的线性化点，serving_word 的取值属于 {PK(1,0), PK(0,1)}**；fence 的线性化点之前「serving=1 且归 old」，之后「serving=1 且归 new」，abort 的逆点之后回到「serving=1 且归 old」。同步保证：I-D 状态是两个 32 位标志打包成的**一个 64 位原子字**，生产写路径只有 begin 的整字 init、fence 的一条 CAS、abort 的一条 CAS；中间值 PK(0,0)/PK(1,1) 不在写集合中。跨对象「同一槽位唯一性」不在 H 的时间线上：本层只保证对象内 I-D，槽位唯一性是调用方义务（B8 槽位表），并发下本层无法观测（见破坏情况①）。 |
| **判据** | (a) test_concurrent_fence_single_winner：16 个 fence 线程 gate 同时起跑 -> 恰 1 个 LV_OK + 15 个 E_NOT_READY；4 个无锁读者只读到 (1,0)/(0,1)。(b) test_concurrent_fence_atomicity_stress：200 轮，每轮 4 读者 + 一次 fence，非法组合累计恒 0（真库）。 (c) test_concurrent_serving_observation_abort / test_concurrent_abort_atomicity_stress：abort 的逆同理，200 轮非法组合恒 0。 (d) 负例 neg_handover_concurrent_fence_split（fence 两条 store -> 展示 serving=0；abort 两条赋值 -> 展示 serving=2）与 neg_handover_concurrent_abort_fence（plain 状态 -> 展示 0/2 与效果并存）。 (e) 变异 M1/M5 在 200 轮压力下 5/5 检出。 |

### 3.2 I-E —— 中止后状态与开始前一致

| 项 | 内容 |
|---|---|
| **原表述** | §14.3：I-E「中止后，任务状态与开始前一致（状态须被快照覆盖；游离的局部变量不计入）（『一致』用规范字节等价；摘要算法与序列化版本必须一同记录）」。 |
| **并发下失效的原因** | 具体交错 1：abort 的逆是两条赋值（原 693-694），与并发 fence/enter/leave 交错时，中间态 (1,1)/(0,0) 可能被「当前字节 vs 快照字节」的比对读到（原 222-238 的 ho_state_canon 分别读 old/new/old_alive，无锁时不是同一时刻的字节）。具体交错 2：abort 与 fence 并发时，两个操作都写逆记录/服务者/相位，可能留下「相位 ABORTED 但新实例在服务」或「FENCED 但旧实例在服务」；快照校验只能看到最终字节，看不到「回滚被另一个前向转移覆盖」的丢失更新。具体交错 3：「一致」若被读成「对象的全部字段回到开始前」，则与真实在途请求/待写缓冲/后台执行体的记账冲突 —— 它们是真实工作，abort 不应也不能抹掉（抹掉 = 记账谎报 + 之后 leave 失配）。 |
| **新表述** | 在对象锁的临界区全序上，abort 的**线性化点**是它的临界区（1051-1099：先一条 CAS 执行逆 1081，再写 phase=ABORTED 1090，再用快照验证 1095）。I-E 的并发版本要求：**在 abort 的线性化点之后，受治理状态面 {old_serving, new_serving, old_alive} 的 12 字节规范小端编码，与 begin 快照逐字节相等，且摘要与序列化/摘要算法版本一致**；该状态面的读出必须来自「一次 64 位 load + old_alive」的同一临界区快照（ho_state_canon 345 使用 ho_serving_read，不再分别读两个标志），不能是跨时刻拼出的字节。**不一致的两类字段被明确排除**：phase（abort 的终态就是 ABORTED，不等于开始前）与 inflight/pending/background（真实工作的记账；abort 按语义保留，不参与回滚）。并发 enter/leave/note 与 abort 交错时，它们的线性化点各自有序，记账只按各自语义单调变化，不受 abort 回滚影响。若 fence 先于 abort 线性化，则 abort 的逆必须把服务者切回旧值（单条 CAS），最终状态面回到 begin；fence 的转移不得残留。同步保证：abort 的逆是一条 CAS、快照验证在同一临界区内完成、快照永不从当前状态回写。 |
| **判据** | (a) 既有 test_abort_ie_init / _draining_drained / _fenced / _keeps_inflight 全绿（规范字节 + 摘要 + 快照不被改写 + 记账不清空）。 (b) test_concurrent_abort_fence_race：200 轮 fence vs abort，abort 恒 LV_OK，终态必为 ABORTED + 归 old + 规范字节回 begin，不存在效果并存。 (c) test_concurrent_serving_observation_abort：abort 前后读者只看到 (0,1)/(1,0)。 (d) 负例 neg_handover_concurrent_abort_fence（plain 状态 -> (0,0)/(1,1)/效果并存）。 (e) 变异 M5（abort 两条 store）5/5 检出。 |

### 3.3 I-F —— 提交前不可销毁

| 项 | 内容 |
|---|---|
| **原表述** | §14.3：I-F「提交前，旧实例的状态不可被销毁」。 |
| **并发下失效的原因** | 具体交错 1：destroy_old 的相位读与 old_alive 写不在同一原子动作里；与 commit 并发时，destroy 可以先读到 FENCED（旧相位）再写 old_alive=0，把「提交前销毁」做成成功，而 commit 随后成功 —— 回滚点已过、旧状态已丢。具体交错 2：两个并发 destroy 都读到 old_alive=1，然后都写 0 并都返回成功（重复销毁；若真实资源释放，第二次是 double free 语义）。 |
| **新表述** | destroy_old 的**线性化点**是它的对象锁临界区（1101-1141：锁内相位判定 + old_alive 写；locked 形态 1116-1141）。I-F 的并发版本要求：若 destroy_old 的线性化点**先于** commit 的线性化点，则它必须返回 E_NOT_READY 且**不改变 old_alive**；若晚于 commit 的线性化点，才允许一次成功（old_alive 1->0）。整个对象生命周期内成功次数**至多一次**；成功之后再销毁返回 E_DESTROYED。同步保证：commit 与 destroy_old 共用同一把对象锁，二者的临界区全序给出「先于/晚于」；old_alive 的检查与写在同一临界区。 |
| **判据** | (a) test_concurrent_commit_destroy_if：FENCED 下 8 并发 destroy 全 E_NOT_READY；提交后第一次 LV_OK、第二次 E_DESTROYED；8 destroy + 1 commit 竞态成功次数至多 1，终态 COMMITTED 且 old 已销毁。 (b) 既有 test_destroy_old_if / neg_handover_destroy_before_commit 全绿。 (c) 负例 neg_handover_concurrent_destroy_write（无相位门 -> FENCED 成功；两线程同读 old_alive=1 -> 双双成功）。 |

### 3.4 I-G —— 排空完成后不得再写

| 项 | 内容 |
|---|---|
| **原表述** | §14.3：I-G「旧实例声明『排空完成』后，不得再发起任何写」。D-014 明确触发点是 HO_PHASE_DRAINED（不是 DRAINING 起点）。 |
| **并发下失效的原因** | 具体交错 1：old_write 的相位读与 DRAINED 的推进（leave/note 把三条计数清零并写相位）之间没有同步；写者可以先读到 DRAINING，再在 DRAINED 之后返回 LV_OK —— 排空完成后仍写。具体交错 2：safe_point 的「三条一起为 0」由多个无锁读拼成；与 leave/note 交错时可读到混合值，把 PROBLEM 判成 LEGAL，从而 fence 越过未完成的排空。具体交错 3：「排空完成」这个时刻本身在并发下没有单点定义（T3 §8.4 第 3 行）。 |
| **新表述** | 「排空完成」（DRAINED）的**线性化点**是对象锁临界区内「四条记账原子 load 全为 0 -> 写 phase=DRAINED」的那一次临界区（415-421 + 432-437）。old_write 的**线性化点**是它自己的对象锁临界区内的相位读（742-781）。I-G 的并发版本要求：若 old_write 的线性化点**晚于** DRAINED 的线性化点，则必须返回 E_DRAINING（COMMITTED 起 E_DESTROYED），**不得返回 LV_OK**；若早于，则按 D-014 允许 LV_OK（在途任务必须能写完，否则排空永远无法完成）。fence 的 safe_point==LEGAL 判定（799-820）必须与「三条一起为 0」的判定在同一临界区，因此不存在「检查时 LEGAL、转移时已不 LEGAL」。同步保证：DRAINED 推进、计数变更、old_write 的相位读共用同一把对象锁；三条/四条计数的读在锁内是稳定快照（稳定快照的判据 = 与所有计数写互斥）。 |
| **判据** | (a) 既有 safe_point / old_write / note 矩阵全绿。 (b) test_concurrent_ig_old_write：DRAINING 期间写者线程有 LV_OK（证明不是一律拒绝的假象）；leave 触发 DRAINED 后，1000 次 old_write 全 E_DRAINING。 (c) test_concurrent_drain_transition_atomic：200 轮 leave vs note_pending_write(1) 竞态，终态不允许「DRAINED 且 pending==1」；若 pending 先线性化，fence 必被拒。 (d) 负例 neg_handover_concurrent_destroy_write（DRAINED 后 old_write 返回 LV_OK 的变异体）。 |

### 3.5 可直接进规格修订的规范文本（建议）

> 以下文本按「可执行、可测」写；建议替换 §14.3 的四条原文或作为其并发附注（需协调者走规格升版流程，本包不改规格文件）。

1. **I-D（并发）**：对每个交接对象 H，存在一个 64 位原子字 s = (old_serving, new_serving)。H 上全部调用的线性化点构成全序：fence 的线性化点是「以 PK(1,0) 为期望值、把 s 改为 PK(0,1) 的单次 CAS」；abort 的线性化点是「把 s 改回逆记录 PK(inv_old,inv_new) 的单次 CAS」；其余转移/观测的线性化点为其对象锁临界区。任一线性化点上 s 属于 {PK(1,0), PK(0,1)}；写集合中不得出现 PK(0,0)/PK(1,1)。同一槽位的跨对象唯一性不由本层保证（调用方义务；B8 槽位表）。
2. **I-E（并发）**：abort 的线性化点之后，受治理状态面 {old_serving, new_serving, old_alive} 的 12 字节规范编码与 begin 快照逐字节 + 摘要 + 序列化/摘要版本一致；该状态面必须从同一临界区的一次原子快照读出。phase 与 inflight/pending/background 不属于该面：前者因 abort 终态即 ABORTED，后者是真实工作记账、按各自线性化点变化且不被 abort 回滚。fence 先于 abort 线性化时，abort 的逆必须使状态面回到 begin，fence 的转移不得残留。
3. **I-F（并发）**：destroy_old 的线性化点先于 commit 的线性化点时，必须返回 E_NOT_READY 且不改变 old_alive；晚于时最多成功一次；成功后再销毁返回 E_DESTROYED。旧实例状态的销毁在对象生命周期内至多一次。
4. **I-G（并发）**：DRAINED 的线性化点是「对象锁临界区内四条记账全为 0 并写 phase=DRAINED」；old_write 的线性化点晚于它时必须返回 E_DRAINING（COMMITTED 起 E_DESTROYED），不得返回 LV_OK；fence 的 safe_point==LEGAL 判定必须与该归零判定同临界区。

### 3.6 四条不变量在并发下的共同时间线

- 每个 handover 对象 H 只有**一把锁**；所有修改入口与多字段观测都在锁的临界区序列上全序化。I-D 的转移额外有一个**单字 CAS** 作为转移点（CAS 在临界区内执行，因此也落在全序上，但它的作用是把「转移」压缩成一条所有读者都能识别的指令）。
- **I-D 的观察是唯一允许锁外的读**（lv_ho_serving / lv_ho_serving_pair），因为它的载体是单字原子，单次 load 本身就是线性化的；其它观测（phase、safe_point、inflight、state bytes 等）必须持锁，否则跨字段组合会在临界区中间被读到。
- 四条不变量的「时刻」现在都有名字：I-D 的 CAS、abort 的临界区、commit 的临界区、DRAINED 的临界区；不再有「任一时刻」这种并发下不可判定的措辞。

---

## 4 问题 4：锁边界

### 4.1 谁持锁、锁内做什么

| 类别 | 入口 | 锁 | 锁内动作（全部只碰本对象与 sync.h/libc） |
|---|---|---|---|
| 修改入口 | lv_ho_enter / leave / drain / note_pending_write / note_background / fence / commit / abort / destroy_old | ho_lock(h) 入口 570/645/715/752/793/839/880/922/1006（fence=922，commit=1006，abort=1038，destroy=1110；其余见 4.2 的 grep） | 闭集自检（ho_internals_ok）-> 相位判定 -> 原子计数/相位/逆记录/单字 CAS -> unlock |
| 只读但需相位/记账判定 | lv_ho_old_write | 锁（742-756） | 闭集自检 + 相位 switch（I-G 判定） |
| 多字段观测 | lv_ho_inflight / phase_of / safe_point / state_bytes / snapshot_bytes / snapshot_digest / snapshot_ser_version / snapshot_digest_version / pending_writes / background_tasks | 锁（1143 / 1175 / 784 / 1225 / 1241 / … / 1298 / 1311） | 读四本账 / 相位 / 规范字节 / 快照头 |
| 单字观测（无锁） | lv_ho_serving（1158）、内部诊断 lv_ho_serving_pair（1326） | 不取锁 | 一条 lv_a64_load + 拆分/求和 |
| 身份观测（无锁，begin 后不变） | lv_ho_class_of（1201）、lv_ho_slot_name（1345）、名称表 | 不取锁 | 读 cls / slot / 常量表 |

### 4.2 锁内调用清单（可检查的「不跨层」证据）

- **锁内允许**：lv_a64_load/init/cas、lv_a32_load/store/add/sub、lv_mutex_unlock（退出）、memcpy/memset/strcmp/strlen（纯函数，不阻塞、不回调、不分配）、本文件 static 纯函数（digest/canon/internals_ok/verify_snapshot/pair 辅助）。
- **锁内禁止且本层没有**：lv_journal_*（append/count/op_at/effect_at/recover/seed）、lv_bridge_*（attach/detach/transfer_in/transfer_out）、lv_host_*（init/fini/call/unregister）、任何 malloc/free、任何用户回调。
- **可检查证据**：nm -u build/meta/handover.o 的未定义符号恰好是 lv_a32_add / lv_a32_init / lv_a32_load / lv_a32_store / lv_a32_sub / lv_a64_cas / lv_a64_init / lv_a64_load / lv_arena_alloc / lv_mutex_create / lv_mutex_lock / lv_mutex_unlock / strcmp / strlen。**没有** lv_journal_*、lv_bridge_*、lv_host_*、malloc/free 家族。若将来有人在锁内加一处 journal append，这个符号表会立刻多出 lv_journal_append —— 这是结构性可检查的。
- **锁序**：handover 锁是**叶锁**（临界区不取其它锁）。T3 的三层（journal/bridge/host）都不调用 handover（T3 §8.5 第 4 条），handover 也不调用它们，因此不存在锁序环。T4 没有引入任何反向嵌套。

### 4.3 日志交接记录的「同一线程写」约束（设计层，本包不实现日志调用）

T3 §8.5 第 5 条：**T4 的日志交接记录必须由同一线程写**，理由与落地形态：

- 本层接口没有 journal 参数（handover.h 冻结），T4 **不新增任何日志调用**；这是设计约束，供上层的交接编排层实现时遵守，不是本文件的代码路径。
- 若上层要写「fence 前一条、fence 后一条」的交接记录：**必须在 lv_ho_fence 返回（锁已释放）之后写**，且两条记录由**同一个线程**写。理由：journal 的归并序是（写入者子账下标 = 认领顺序，子账内序号），不是物理时间序（T3 第 1.2 节）；两个线程各写一条会让归并读按子账下标排序，读不出「前 -> 后」的时间关系。
- 禁止的形态：在持有 handover 锁的路径里调用 journal（会形成 handover -> journal 锁序、且 journal append 有 arena 分配互斥点）；fence 前记录由线程 A 写、fence 后记录由线程 B 写（归并序 ≠ 时间序）。
- 允许的形态（推荐）：同一工作线程：lv_ho_fence 前在锁外写一条「fence-intent」；调用 lv_ho_fence；返回后在锁外写一条「fence-done」（或者由调用方在 fence 返回后一次性写一条包含前后状态的结构化记录，避免两条记录之间的归并歧义）。

### 4.4 非递归、生命周期与调用方义务

- **非递归锁**：sync.h 的 lv_mutex 是 pthread_mutex（非递归）。本文件的纪律是「临界区内只调用 ho_*_locked 形态与 sync.h/libc」；公开入口（会取锁）绝不在另一个临界区内被调用。前置声明集中在 handover.c:445-455，任何新增入口都必须遵守同一形态。
- **锁生命周期**：互斥量从调用方 arena 分配（begin 时），sync.h 没有锁销毁接口。arena reset/destroy 之前必须确保没有任何线程在对象上操作或在锁上等待（写进 handover.c 文件头并发契约；公共头冻结，未写，见上报）。
- **对象生命周期**：lv_ho 本身也在调用方 arena；同上。
- **白盒注入**：既有 adversarial/unit 白盒用例直接写 struct 字段（old_serving/new_serving/phase 等）来构造损坏对象；这些用例是单线程的，锁未持有或已释放。生产代码不对这些字段做锁外普通写。这条兼容性是保留字段名与联合体布局的主要原因（T4-6）。

---

## 5 并发测试明细（tests/unit/test_handover.c）

> 反脆弱纪律（沿用 test_journal / test_sync）：「gate 同时起跑 + 有界自旋等待 + join 后精确断言」；每个等待都有 2e7 迭代上限，实现坏掉时报 FAIL 不挂死；测试主线程建/拆对象，工作线程只调 API；跨线程计数走 lv_atomic_u32，join 后读。新增测试共 11 个函数（10 个并发 + 1 个诊断点语义）。

| # | 测试函数（行号） | 规模 | 精确断言（不是「接近」） | 对应派单判据 |
|---:|---|---|---|---|
| 1 | test_serving_pair_diagnostic（1838） | 1 对象 | INIT/service/fence/abort 四个状态点的 (old,new) 恰为 (1,0)/(0,1)/(1,0)；lv_ho_serving 等于两字段和；NULL 输入输出 0,0 | 诊断点（I-D 单次读的语义） |
| 2 | test_concurrent_inflight_exact（1877） | 8 线程 x 1 enter；8 x 1 leave；8 x 50 轮 enter+leave(new) | enter 后 inflight **恰 8**、bad=0、phase INIT；drain 后 DRAINING + safe PROBLEM + fence 拒；8 并发 leave 后 inflight **恰 0**、DRAINED、safe LEGAL、fence OK；new 侧 800 次调用全 OK、末态 inflight 0 | 并发测试 2（inflight 丢更新会显形） |
| 3 | test_concurrent_fence_single_winner（1981） | 16 个 fence 线程 gate 同时起跑 + 4 个无锁读者 | **恰 1 个 LV_OK、15 个 E_NOT_READY**；读者非法组合 bad=0；seen_old>0 且 seen_new>0（两端都观察到）；终态 FENCED + pair(0,1)；重复 fence 拒 | 并发测试 1（确定性方式） |
| 4 | test_concurrent_serving_observation_abort（2078） | 4 读者 + 一次 abort | abort 前后读者只读到 (0,1)/(1,0)，bad=0；seen_new>0、seen_old>0；终态 ABORTED、serving=1 | 并发测试 1（abort 的逆无 (1,1) 窗口） |
| 5 | test_concurrent_fence_atomicity_stress（2147） | **200 轮**，每轮 4 个无锁读者 + 一次 fence | 200 轮累计非法组合 **恒 0**；累计两端观察都 >0 | 并发测试 1（压力方式；把「两条 store」变异体的检出率从单轮 ~11% 提高到接近必然） |
| 6 | test_concurrent_abort_atomicity_stress（2218） | **200 轮**，每轮 4 读者 + 一次 abort | 同上（abort 的逆） | 并发测试 1（压力方式） |
| 7 | test_concurrent_abort_fence_race（2291） | **200 轮**，每轮 fence 线程 vs abort 线程 gate 同时起跑 | abort 恒 LV_OK；fence 仅 LV_OK 或 E_NOT_READY；终态恒 ABORTED + pair(1,0) + serving=1；规范字节回 begin（I-E）；**不存在效果并存** | 并发测试 3（按 §8.9 修正的判据；见 T4-7/上报第 7 条） |
| 8 | test_concurrent_commit_destroy_if（2359） | FENCED 下 8 并发 destroy；提交后 2 次；8 destroy + 1 commit 竞态 | 提交前 8 个 destroy 全 E_NOT_READY；提交后第一次 LV_OK、第二次 E_DESTROYED；竞态成功次数 **<=1**；终态 COMMITTED 且后续 destroy 的期望值与本次赢家一致 | 并发测试 4（I-F） |
| 9 | test_concurrent_ig_old_write（2458） | 1 写者线程循环 old_write + 主线程 leave 触发 DRAINED | DRAINING 期间写者 **有 LV_OK**（证明不是一律拒绝假象）；结果只允许 LV_OK/E_DRAINING（other=0）；排空完成后 1000 次 old_write **全 E_DRAINING** | 并发测试 4（I-G） |
| 10 | test_concurrent_drain_transition_atomic（2521） | **200 轮**，每轮 leave(old) vs note_pending_write(1) gate 同时起跑 | 终态不允许「DRAINED 且 pending==1」：若 pending==1 则 phase 必 DRAINING、safe PROBLEM、fence 拒；若 pending==0 则 phase DRAINED、safe LEGAL、note 必 E_DRAINING | 并发测试 2/4（三条记账与 DRAINED 推进的互斥） |
| 11 | test_concurrent_serving_word_under_requests（2595） | 8 线程 x 50 轮 enter/leave | 全部 800 次调用 OK；inflight 末态 0；serving **恒 1**（记账路径不改变 I-D 字） | 附加（I-D 与记账分离） |

**反脆弱参数**：T4_THREADS=8、T4_READERS=4、T4_FENCERS=16、T4_RACE_ROUNDS=200、T4_STRESS_ROUNDS=200、T4_LOOP_ITERS=50、自旋上限 2e7。测试总检查数：官方全量运行 **5961 checks / 0 failures**；隔离直跑 5 次为 5988/5970/5970/6003/5965（检查数随竞态命中分支略变，失败数恒 0；条件分支的检查数量差异来自 drain-transition 的两种终态各自断言数不同，不是跳过断言）。

**为什么压力测试必须 200 轮**（判别力依据，诚实记录）：临时探针（%TEMP%，不入仓）对「fence 两条原子 store」的变异体做「4 读者 + 单轮 fence」测量：100 轮命中 11 轮（约 11%）；即单轮足以让任何两条 store 的形态以 11% 概率被读到。200 轮理论命中率 1-(0.89)^200 ≈ 1；实跑 5/5 检出（第 6 节 M1）。这不是「补测试凑绿」，是把 T3 §8.2 的判据变成统计上接近必然的检查。

---

## 6 变异测试（6 项：M0 对照 + 5 个单点变异）

方法：对 src/meta/handover.c 的副本在 %TEMP%/t4-mut 施加**单点**文本替换 -> 与 tests/unit/test_handover.c 隔离编译（同一 -Werror 旗标）-> 运行取 exit；每个变异体跑 5 次统计检出数。M0 = 原样复制（证明变异管线不误杀）。临时产物不入仓。

| 变异 | 内容 | 单测被杀次数 | 备注 |
|---|---|---|---|
| **M0** | 原样复制 handover.c | **0/5（绿）** | 管线对照 |
| **M1** | fence 的 I-D 转移从「一条 CAS」退化为「两条原子 store」：先 PK(0,0) 再 PK(0,1)（两次时刻） | **5/5（红）** | 由 test_concurrent_fence_atomicity_stress 的 200 轮压力检出；不加压力轮数时 0/5（诚实记录） |
| **M2** | lv_ho_fence 不取对象锁（检查-动作不再不可分割） | **4/5（红）** | 检出形态：失败者返回 E_INTERNAL 而断言要求 E_NOT_READY（win+lose 计数不满足） |
| **M3** | ho_drain_complete_locked 漏掉 pending_writes（延迟写入陷阱重现） | **5/5（红）** | 语义变异，既有 note/pending 用例直接命中 |
| **M4** | lv_ho_leave 不取对象锁（DRAINED 推进可与记账 store 交错） | **0/5（未检出）** | 专用探针 2000 轮 0 命中：危险窗口在 leave 的连续原子 load 之间（ns 级）。登记为判别力边界（见未完成 4） |
| **M5** | abort 的逆从「一条 CAS」退化为两条 store（先 (1,1) 再 (1,0)） | **5/5（红）** | 由 abort 原子性压力检出 |

**结论**：5 个有判别力的变异体里 4 个被黑盒单测稳定检出（M1/M3/M5 5/5，M2 4/5），M4 不可被黑盒稳定检出并已诚实登记。M1 是 T4 派单明令禁止的形态；它的检出依赖第 5 节 #5 的 200 轮压力测试（单轮 11% -> 200 轮≈100%）。

---

## 7 负例（必须失败样例）明细

> 约定（与项目 tests/negative 一致）：**exit 1 = 对照组成立且变异体展示违规**（样例如期失败，make 判 OK）；**exit 0 = 任一组不如期**（实现退化或样例失去判别力，make 判红）。四个样例都是「对照组 + 变异体」两段结构。

| 文件 | 被禁止的实现 | 对照组（真库必须满足） | 变异体（必须展示的违规） | 实测 |
|---|---|---|---|---|
| tests/negative/neg_handover_concurrent_fence_split.c | I-D 转移是两条独立 store / 两条赋值（两个时刻） | 16 fence 线程恰 1 成功；4 读者只读到 (1,0)/(0,1) | plain 两字段 + 确定性窗口：fence 两 store 之间 serving=0；abort 两赋值之间 serving=2 | 真实现隔离直跑 **5/5 exit 1**；官方套件 OK: failed as expected |
| tests/negative/neg_handover_concurrent_inflight_lost.c | inflight 用普通整数读改写（丢失更新） | 8 并发 enter -> 恰 8；8 并发 leave -> 0 且 DRAINED + fence OK | 8 线程先读同一旧值再写回 -> 只记成 1（丢 7） | **5/5 exit 1**；官方套件 OK |
| tests/negative/neg_handover_concurrent_abort_fence.c | abort 逆 / fence 转移无 check-then-act 原子性（状态可被交错写坏） | 200 轮 fence vs abort：abort 恒 LV_OK、fence 仅 OK/ENOTREADY、终态 ABORTED + 归 old + 规范字节回 begin | plain 状态 + 确定性交错：serving=0、serving=2、两个操作效果并存（pair=(1,1)） | **5/5 exit 1**；官方套件 OK |
| tests/negative/neg_handover_concurrent_destroy_write.c | I-F 无相位门 / 重复销毁；I-G 无排空触发点 | FENCED 下 8 并发 destroy 全拒；提交后恰一次成功；8 destroy+commit 竞态至多 1 次；DRAINING 期间可写、排空后 1000 次全 E_DRAINING | FENCED 下 destroy 成功；两线程同读 old_alive=1 双双成功；DRAINED 后 old_write 成功 | **5/5 exit 1**；官方套件 OK |

既有负例（12 个单线程 neg_handover_*）与对抗用例（adv_handover_fuzz / serving_corrupt / corrupt_phase / snapshot_tamper）全部保持绿：官方全套 [all tests passed]。

---

## 8 本设计会破坏的三种情况

### ① 跨对象「同一槽位唯一性」：并发下更不可判，本层检测不到

- **触发**：同一槽位先后/并发创建两个 handover 对象（灰度批次重叠、重启时旧对象未结束、调用方误用）。并发下两个对象可以**同时**各自 fence 成功 —— 它们各自的锁只保护自己。
- **后果**：两个对象各自 serving==1、各自 fence 成功，局部判据全绿而全局 I-D 被破坏；任务可能被两个实例同时服务。并发让旧问题从「顺序误用」升级为「并行误用」：本层没有任何跨对象线性化点或槽位表可查（begin 无槽位表参数，G31）。
- **判据**：lv_ho_begin 的参数只有 (arena, slot, cls)；lv_ho_serving 是对象内计数；test_cross_object_scope 把「两个同名槽位对象互不干扰」钉成已知行为；本层无法给出跨对象判据。
- **补救**：B8 槽位表（以槽位名为键的单例登记）在 begin 时强制；在规格修订中把 I-D 的「同一槽位」明确拆成「对象内（本层保证）」与「跨对象（上层保证）」两部分（第 3.5 节 I-D 第 1 条已写）。

### ② 对象内全部修改/多字段观测被一把锁串行：交接对象的请求记账不再是并行的

- **触发**：把 enter/leave 放进每请求热路径（一个 handover 对象承载高频请求）；或 fence/abort 临界区内被调度器抢占/长时间等待（锁无优先级继承）。
- **后果**：(a) 同一 handover 对象的 enter/leave 串行执行 —— 与旧实现（普通计数器，可并行读改写甚至丢更新）相比，正确性换来了对象级 convoy；若上层把一个槽位当作高频协调点，D-025「热路径无争用」的目标在该对象上不成立。(b) fence/abort 的延迟 = 等待所有在途 enter/leave 的临界区排空（每次临界区很短，但排队时间与并发度成正比）。(c) 观测（inflight/phase/safe_point）也会短暂阻塞在锁上，不能当作无锁监控。
- **判据**：handover.c 中 20 处 ho_lock/ho_unlock（grep 见 4.1/4.2）；enter/leave 的临界区各只有常数次原子操作（598/668 等），但仍是同一把互斥量。压力测试（8 线程 800 次调用）只证明正确性，没有吞吐/延迟证据（未完成 7）。
- **补救**：交接是低频对象（concurrency-model.md 第 2 节的定位）；若某槽位确实高频，应把请求记账外移到 owner-thread 的 per-thread 计数（排空判定改为聚合慢路径），或为计数引入「无锁条带 + 慢路径归并」；这需要改接口/扩 sync.h，不在 T4 范围。

### ③ I-E 的并发版本只覆盖受治理状态面：abort 不回收真实工作，且跨调用拼接观测没有原子快照

- **触发**：(a) abort 时仍有 new_inflight/待写缓冲/后台任务（并发 enter/leave/note 继续）；(b) 调用方把 I-E 读成「任务全部回到开始前」；(c) 调用方用两次 API 调用（先 phase_of 再 serving）拼一个「时刻」的快照判据。
- **后果**：(a) abort 成功后 inflight/pending/background 仍可能是非零（真实工作，按设计保留；清空 = 记账谎报 + 之后 leave 失配），ABORTED 之后没有 safe_point 路径再对残留记账报警，只能靠 lv_ho_inflight/诊断 getter 看见（B5a 破坏情况③的并发形态）。(b) 误判：受治理面回 begin 不等于对象所有字段回 begin；phase 终态是 ABORTED、记账保留。(c) 跨 fence 的两次读可以拼出「DRAINED + 新服务者」或「FENCED + 旧服务者」；单次 lv_ho_serving 读永远不会坏，但组合判据不是原子的。公共头也没有「一次读回 serving + owner」的观测面（冻结；内部诊断 lv_ho_serving_pair 不在公共头）。
- **判据**：lv_ho_abort 的实现只改服务者字（1081 CAS）+ phase（1090），不动四条计数；test_abort_ie_keeps_inflight / _draining_drained 钉住记账保留；第 1.7 节写明「逐调用线性化、不承诺跨调用快照」；若要组合观测需要协调者补公共头接口（上报第 2/8 条）。
- **补救**：交接编排层在 abort 后自行结算新实例的记账（B7 收尾策略）；需要组合观测的审计/监控在 handover 外部做同步，或等公共头补「原子快照观测」接口。

**附：方向安全但语义变化的边界（不属于三种结构破坏，登记备查）**：begin 成本 +168 B（对象+锁）；E_ARENA_FULL 新发射点（互斥量分配失败）；观测入口从无锁变为持锁（inflight/phase/safe_point 等）；派单「abort 与 fence 不得都成功」按 §8.9 修正为「不得效果并存」（T4-7）。

---

## 9 上报协调者（共享文件 / 冻结头 / audit 共享写区；本包不可写）

| # | 事项 | 位置 | 为什么必须由协调者做 |
|---:|---|---|---|
| 1 | handover.h:6 的 I-D「任一时刻」与 handover.h:92-93 的「此刻」需改成并发版本（引用第 3.5 节 I-D 第 1 条）；handover.c 文件头已写，但冻结头仍是单线程措辞 | src/meta/handover.h | 冻结头（派单硬纪律 2） |
| 2 | 补 handover.h 的**并发契约**：哪些入口可多线程、逐调用线性化、非递归锁、arena 生命周期、跨调用不承诺快照；以及是否把 lv_ho_serving_pair（I-D 的单次读观察）升为公共观测面 | src/meta/handover.h | 冻结头；调用方目前看不到契约 |
| 3 | handover.h:72-74 的 safe_point 三态说明漏列「后台任务」（实现与 §8.5/D-013 都判三条） | src/meta/handover.h | 冻结头；注释级缺口 |
| 4 | handover.h:39-41 的「同一槽位在任一时刻只能存在一个对象」需并发重述并明确由 B8 槽位表强制（本层无载体） | src/meta/handover.h + B8 | 冻结头 + 跨层；破坏情况① |
| 5 | error-code-registry.md：E_ARENA_FULL 的新发射点加「begin 的 lv_mutex_create 失败」；E_NOT_READY 在并发 fence 失败者上的语义注记 | audit/error-code-registry.md | audit 共享写区 |
| 6 | 更新 concurrency-model.md 第 6 节 T4 出口勾选与 final-acceptance.md；collab-ledger.md 记录 T4 的线性化点决策、单字打包边界、T4-7 判据修正 | audit 共享写区（台账只追加） | audit 共享写区 |
| 7 | **派单判据与规格冲突需要确认**：派单第 3 条「并发 abort 与 fence 竞争：不得两者都成功」在 §8.9 E（abort 可逆、FENCED 可 abort）下不可达；本包按规格修正为「不得效果并存 + 两个串行序」并已测试。请协调者确认该判据改写并写入规格/派单模板 | 规格 §8.9 / §14.3 I-E + 派单 | 规格修订/裁定权 |
| 8 | 若上层需要「serving + owner 的单次原子读」公共观测面，或需要弱内存序/128 位 CAS：需要扩 handover.h / sync.h | 冻结头 | 接口变更流程 + ADR |

---

## 10 回归、抗抖动与证据索引

| 项 | 结果 |
|---|---|
| 官方全量 | mingw32-make clean test **exit 0**（2026-12-10 01:59:32 -> 02:02:23，**171 s**）；[all tests passed]；unit=20 / negative=219 / adversarial=48；test_handover **5961 checks / 0 failures**；test_handover_corrupt 348 checks / 0 failures |
| 收尾复验 | mingw32-make test **exit 0**（2026-12-10 02:09:48）；[all tests passed]；20 unit / 219 negative / 48 adversarial；锁复查 [lock] free |
| 抗抖动 | build/test_handover.exe 直跑 5 次：5988/5970/5970/6003/5965 checks，**0 failures / 5**；4 个新负例隔离直跑各 5 次：**exit 1,1,1,1,1** |
| 既有 handover 用例 | test_handover 原有 1014 checks 全部保留；12 个单线程负例全绿；4 个对抗用例全绿（fuzz 2500 条 x 48 步随机交错无 I-D/I-E/I-F/I-G 反例；serving 不夹逼；闭集外相位一致拒绝；快照篡改检测） |
| 白盒兼容 | adv_handover_serving_corrupt / corrupt_phase / snapshot_tamper / test_handover_corrupt（348 checks）均不改写即全绿：字段名与 union 内存布局保持 |
| 热路径零分配 | neg_handover_hot_path_alloc 绿；探针：begin 后 168 B 一次付清，此后 0 增量 |
| 锁边界 | nm -u build/meta/handover.o 仅 sync.h + arena_alloc + strcmp/strlen；无 journal/bridge/host/malloc 符号 |
| 所有权 | git status --porcelain 仅 7 个可写文件；sh scripts/check-ownership.sh -> 未发现共享文件越界；sh scripts/check-ascii.sh -> OK |
| 构建锁 | 前后 mingw32-make lock-check -> [lock] free（无残留 make/cc 进程） |
| 平台 | cc.exe (Rev5, MSYS2 mingw-w64) 16.1.0；pthread（winpthreads，无需 -pthread）；_Atomic/__atomic 由 sync.c 封装；无 TSan/ASan（未完成 1） |

**关键行索引（handover.c，当前 1348 行版本）**：struct/union 205-218；静态断言 253-260；ho_pair_make/split 269-291；ho_serving_load 293-296；ho_serving_read 298-302；ho_state_consistent 304-311；ho_lock/unlock 314-322；ho_state_canon 345-360（服务者单次读）；ho_internals_ok 364-393；ho_verify_snapshot 396-412；ho_drain_complete_locked 415-421；ho_try_finish_drain_locked 432-437；lock 前置声明 445-455；begin 486-561（I-D init 523、计数器 init 526-529、mutex create 548）；enter 563-636（add 598/619）；leave 638-706（sub 668/692）；drain 708-740；old_write 742-781；safe_point 784-830（锁内四条 load 809-816）；note_pending 832-871（store 855）；note_background 873-913（store 896）；fence 915-997（CAS 983）；commit 999-1029；abort 1031-1099（CAS 1081、phase 1090、verify 1095）；destroy_old 1101-1141；inflight 1143-1156；serving 1158-1172（单条 load）；phase_of 1175-1199；class_of 1201-1211；state_bytes 1225-1239；snapshot_bytes 1241-1253；snapshot_digest/versions 1255-1296；pending 1298-1309；background 1311-1323；serving_pair 1326-1343；slot_name 1345-1348。

**（报告完）**

# report-T1b 句柄表原子化（epoch 原子分配 + 单写者断言）

| 字段 | 值 |
|---|---|
| `package` | **T1-b：句柄表原子化（D-025 多线程内核 / 分片所有权模型）**。把 `lv_ht_create` 的 `static uint64_t lv_ht_next_epoch` 改为 `lv_atomic_u64` + **CAS 循环**发号；到 `UINT64_MAX` 显式拒绝（返回 NULL），绝不回绕；显式 epoch（`lv_ht_create_epoch` / `lv_ht_bump_epoch`）仍推进自动计数器，并发下用 CAS 取 max；句柄表本身按分片所有权改为**单 owner 无锁 + `lv_owner_guard` 拒绝跨线程访问**（`E_OWNER_MISMATCH(12)`，不崩溃）。派单 6 条必做逐条落地（§1）；4 个必须失败样例全部 exit 1；7 组变异（M0 对照 + M1–M6）中 M0 5/5 绿、M1–M6 5/5 被杀（关键 M2 另做 20/20 复现）。全量 `mingw32-make clean test` **exit 0**（19 unit / 203 negative / 48 adversarial；`test_handle: 15563 checks passed`）。**第 5 条假设 = 单 owner 无锁**，理由与对 T2/T4 的影响见 §5。 |
| `论域版本` | `DOMAIN-1`（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；未新增论域外类型；未改任何共享文件；`sh scripts/check-ownership.sh` 输出"未发现共享文件越界（改动 6 个文件）"） |
| `可写文件` | 1. `src/kernel/handle.c`（修改，27264 B / 569 行：epoch 原子发号 + 单写者断言；**五个公开函数签名零变化**）<br>2. `tests/unit/test_handle.c`（修改，50330 B / 1469 行，**15563 checks**；新增 4 组并发/所有权测试；原有 6466 checks 全部保留且全绿）<br>3. `tests/negative/neg_handle_concurrent_plain_epoch.c`（新建，7811 B / 208 行）<br>4. `tests/negative/neg_handle_concurrent_no_cas_retry.c`（新建，7439 B / 212 行）<br>5. `tests/negative/neg_handle_epoch_overflow_wrap.c`（新建，6533 B / 141 行）<br>6. `tests/negative/neg_handle_concurrent_owner_unchecked.c`（新建，6542 B / 164 行）<br>7. `audit/report-T1b.md`（本报告）。<br>临时验证产物全部在 `%TEMP%/t1b-*`（变异体源码 / 变异可执行 / 隔离构建），不落仓库、不进 `build/`。 |
| `命令` | 按实际执行顺序（PowerShell + MSYS2 mingw-w64；工作目录 `C:/Users/xingg/Desktop/lv-MPS`）：<br>**A. 构建设置检查（改造前）**：`mingw32-make lock-check` → `[lock] free`<br>**B. 官方入口（完整套件）**：`mingw32-make clean test` → **exit 0**，165.1 s，日志末行 `[all tests passed]`（2026-12-09 16:17:34）；日志计数 `unit=19 negative=203 adversarial=48`；其中 `[unit] tests/unit/test_handle.c` → `test_handle: 15563 checks passed`，4 个 `[negative] neg_handle_*` 全部 `OK: failed as expected`。结束复查：`mingw32-make lock-check` → `[lock] free`。<br>**注（诚实记录）**：第一次 `mingw32-make clean test` 在 16:00–16:01 被**上层工具调用超时**打断（构建进程被杀，遗留 `.buildlock`，pid 已死）。第二次 acquire 时 `scripts/build-lock.sh` 按"owner pid 不存活即陈旧"规则接管；最终判据只取第二次**完整**运行（即 B）。这不是构建失败，也不是本包缺陷；第一次日志被第二次覆盖。<br>**C. 隔离单测（官方库链接，绕开整套件）**：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_handle.c build/liblvmps.a -o %TEMP%/t1b-iso/test_handle_iso.exe` → exit 0；运行 → exit 0，`test_handle: 15563 checks passed`（96 ms，含进程启动）。<br>**D. 变异测试（7 组，临时目录 `%TEMP%/t1b-mut`，不入仓）**：对 `src/kernel/handle.c` 副本施加单点变异 → `cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_handle.c %TEMP%/t1b-mut/M<k>_handle.c src/kernel/arena.c src/kernel/sync.c -o %TEMP%/t1b-mutbuild/M<k>.exe` → 运行取 exit（M0 与 M1–M6 各 5 次；M0 另 10 次、M2 另 20 次复现）。<br>**E. 负例判别力**：真实现：`cc <同 CFLAGS> tests/negative/neg_handle_<X>.c src/kernel/handle.c src/kernel/arena.c src/kernel/sync.c -o ...` → 4 个负例各跑 5 次，5/5 exit 1；目标变异体：同一命令把 `src/kernel/handle.c` 换成 `%TEMP%/t1b-mut/M<k>_handle.c` → 4 对（neg1×M1、neg2×M2、neg3×M3、neg4×M4）各 10 次，10/10 exit 0（变异被检出）。<br>**F. 结构/所有权检查**：`git status --porcelain`（仅 6 个可写文件）；`sh scripts/check-ownership.sh`；`Select-String` 核对 `static lv_atomic_u64` / `lv_a64_cas` / `E_OWNER_MISMATCH`，并确认无 `lv_ht_next_epoch++` / `+=`。 |
| `退出码` | `0`（最后一条命令 = B 的 `mingw32-make clean test`，exit 0；C 隔离运行 exit 0；D 中 M0 exit 0=绿、M1–M6 exit 1=被杀（判据是"实现坏掉时测试红"）；E 真实现 5/5 exit 1 属设计预期、目标变异体 10/10 exit 0 属判据成立；F 均 exit 0）。 |
| `产物证据` | `[unit] tests/unit/test_handle.c` → `test_handle: 15563 checks passed`（B、C 两次同值）<br>`[negative] neg_handle_concurrent_plain_epoch / no_cas_retry / owner_unchecked / epoch_overflow_wrap` → `OK: failed as expected`（×4，B）<br>`[all tests passed]`（B，16:17:34；19 unit / 203 negative / 48 adversarial）<br>负例直跑：真实现 4/4 exit 1（各 5/5 次）；变异检出：neg1×M1 10/10、neg2×M2 10/10、neg3×M3 10/10、neg4×M4 10/10 均 exit 0<br>变异矩阵：M0 5/5 绿（另 10/10）；M1–M6 各 5/5 红；M2 另 20/20 红（首版 3 轮曾 1/3 存活，见 §3 诚实记录）<br>结构证据：`static lv_atomic_u64 lv_ht_next_epoch = { 1u }`（handle.c:85）、`lv_a64_cas(&lv_ht_next_epoch, ...)`（:171 发号 / :204 显式推进）、`E_OWNER_MISMATCH` 4 处 return（:408/:455/:487/:530）+ epoch 跨线程拒绝返回 0（:352）；无 `lv_ht_next_epoch++` / `+=`<br>文件时间戳：`src/kernel/handle.c` 15:47:21 / 27264 B；`tests/unit/test_handle.c` 16:13:29 / 50330 B；4 个负例 15:55:49–15:58:21；`build/liblvmps.a` 16:14:58 / 715298 B；`build/test_handle.exe` 16:15:09 / 436702 B<br>`git status --porcelain` 仅 6 个可写文件；`sh scripts/check-ownership.sh` → `[ownership] 未发现共享文件越界（改动 6 个文件）`<br>结束后 `mingw32-make lock-check` → `[lock] free`；无残留 make/cc 进程 |
| `不变量覆盖` | **I2（句柄代际 / 失效必须返回 E_STALE_HANDLE，绝不崩溃）**：本包不改三重校验与代际规则；同线程语义由原有 6466 checks 全绿 + 隔离运行 15563 checks 钉住；并发建表后每张表仍做 insert/get/remove 往返，跨表互不接受句柄的语义未变。<br>**D-025 T1 出口「多线程建表 epoch 唯一，无竞争」**：判据 = `test_concurrent_epoch_unique`（8 线程 × 100 张表 × 5 轮 = 4000 个自动 epoch，排序后**严格递增**＝两两不同，精确断言；另有"显式 200 + 自动 200 = 400 个 epoch 两两不同"）。结构性理由：发号线性化点 = 单条 CAS，所有成功发放的 epoch 在 CAS 全序中唯一。<br>**分片所有权模型的单写者纪律（concurrency-model.md §2）**：`lv_owner_guard` 把"一个表只属于一个 owner 线程"从注释变成**可执行拒绝**——非 owner 线程调用 insert/get/remove/bump_epoch → `E_OWNER_MISMATCH`、`lv_ht_epoch` → 0，且拒绝前不读表内非原子字段（不崩溃，与 I2 同一处置哲学）；判据 = `test_owner_guard_cross_thread`（两个方向：主线程建表/worker 访问、worker 建表/主线程访问）+ 负例 4。<br>**I-D/I-E/I-G 的并发重述（concurrency-model.md §4）**：本包不实现它们（T4 范围），但提供其可判定的前置——跨线程访问不再"静默按错误对象写状态"，而是**立即拒绝**。<br>**溢出/配额不变量（I2 的跨池隔离载体）**：计数器到 `UINT64_MAX` 后 `lv_ht_create` 恒返 NULL，绝不回绕；显式 `create_epoch(MAX-1)` 会把自动配额永久耗尽（原契约的自然推论），本包用公共路径把它变成可执行判据（`test_epoch_quota_exhaustion_atomic`：最后 epoch 并发边界恰好 1/7，单线程 + 8 线程 × 100 次并发请求全 NULL）。 |
| `违规样例` | **4 个必须失败样例，全部在官方套件里 `OK: failed as expected`（B），直跑真实现 5/5 exit 1；对目标变异体 10/10 exit 0（检出）**：<br>1. `tests/negative/neg_handle_concurrent_plain_epoch.c` —— 变异 **M1**（裸 ++ 顶替原子计数器）：对照组 8 线程 × 100 张表的 800 个 epoch 必须两两不同（变异体下对照组红 → exit 0）；变异体用 barrier 把"读"对齐后用普通赋值写回，确定性产生 700 对重复 → exit 1。<br>2. `tests/negative/neg_handle_concurrent_no_cas_retry.c` —— 变异 **M2**（CAS 只试一次、失败不重试）：对照组同上；变异体每轮 8 线程读到同一值、只有一个 CAS 成功，其余把被抢走的旧值当发放值 → 700 对重复 → exit 1。<br>3. `tests/negative/neg_handle_epoch_overflow_wrap.c` —— 变异 **M3**（回绕而非拒绝）：对照组要求 `lv_ht_next_epoch_from(MAX)` 返回 TRI_PROBLEM 且不写 *out、`create_epoch(MAX-1)` 后 `lv_ht_create` 必须 NULL（变异体下对照组红 → exit 0）；变异体演示发号序列 MAX-1, MAX, 0，并用真实库构造"显式 0 号池"与"回绕出的 0 号表"互相接受句柄 → 跨池别名 → exit 1。<br>4. `tests/negative/neg_handle_concurrent_owner_unchecked.c` —— 变异 **M4**（删掉 owner 断言）：对照组要求跨线程 4 个写入口全 `E_OWNER_MISMATCH`、epoch=0、表状态不被破坏（变异体下对照组红 → exit 0）；变异体模拟"无断言的表"接受跨线程写并改状态 → exit 1。<br>**为什么负例写成「对照组 + 变异体」**（与项目其它包同口径）：negative 约定要求样例自身 exit 非 0；若只写恒假断言就永远绿。两段结构使它在对应实现退化时**对照组转红（exit 0）**，于是 `make negative` 真能抓到实现退化——这就是本包 4 个样例的判别力证据（实测 10/10）。 |
| `未完成` | 1. **未在 Linux / 其它平台复跑**：本机 MSYS2 mingw-w64 GCC 16.1.0；实现只用 pthread + GCC `__atomic` 内建（sync.c 已有平台决策），跨平台行为未实测。<br>2. **无 TSan / ASan**（本机无）：替代证据 = 压力测试（4000 次并发建表）+ 精确断言 + 7 组变异；测试自身用 per-thread arena 与原子握手，不引入测试侧数据竞争；但没有 race detector 就不宣称"已证明无竞争"。<br>3. **未接 T2/T4 真实调用形态**：注册表/池分片、handover 尚未开工/未接句柄表；"单 owner"假设没有真实下游反压。<br>4. **所有权迁移/交接无接口**：表不能从一个线程交给另一个线程（无 rebind/transfer），T4 若需要必须扩接口（§5）；本包未实现，也不在实现里偷加。<br>5. **“最后一个 epoch”边界已精确覆盖，但“已构造却领号失败（arena 浪费）”的发生次数不可断言**：`test_epoch_quota_exhaustion_atomic` 把计数器推到 MAX-1 后 8 线程各请求 1 张表，断言“恰好 1 个成功（epoch==MAX-1）/ 7 个 NULL”；但“先 peek 到 MAX-1、构造完才发现被抢走”的线程个数取决于调度，无法确定性断言，只登记为“行为正确（返回 NULL、不崩溃）、次数不可断言”（§6.4）。<br>6. **显式 epoch 与并发自动分配的残余窗口未做确定性交错测试**：只有分析与契约边界说明（§6）；没有调度注入就无法构造确定性复现。<br>7. **`E_OWNER_MISMATCH` 的登记状态需协调者更新**：`audit/error-code-registry.md` 仍写"待定：所有权校验 / B4 / 未发射（已排期）"，`audit/final-acceptance.md` §五仍把它列为 0 发射点的"真实缺口"；本包在 handle.c 发射 4 处（:408/:455/:487/:530）。两份文档属共享写区，不在本包可写文件内。<br>8. **`src/lv_mps.h` 未写并发/所有权契约**：冻结头不在写区；"跨线程调用返回 `E_OWNER_MISMATCH`（epoch 查询返回 0）"目前只写在实现注释与本报告里，需协调者补一行接口注释。<br>9. **未实现"每表一把锁"备选方案**：只在 §5 做成本分析与变更点，因为本层判断不需要（见 §5）。<br>10. **未把 `sync.h` 加入 `test_headers.c`**：共享文件不在本包写区；等价覆盖由 `test_handle.c` 直接 include `kernel/sync.h` 提供。 |
| `降级说明` | 1. **新增跨线程错误行为未写进冻结头**：`lv_ht_insert/get/remove/bump_epoch` 在非 owner 线程返回 `E_OWNER_MISMATCH(12)`、`lv_ht_epoch` 返回 0；码取自闭集（不新增码），但 `lv_mps.h` 注释未提。风险：只读头的调用方看不到该契约。**需协调者补一行**（属共享写区）。<br>2. **`lv_ht_create_epoch` 改为"先占号、后构造"**：参数非法（NULL arena / 容量越界）仍不推进计数器（原"失败不推进"保留）；只有构造阶段 arena OOM 会留下一个 epoch 洞（只浪费配额、不产生撞值）。理由：消除"并发的自动分配在计数器推进前领到同一显式值"的窗口（§6）。<br>3. **显式 epoch 的残余竞态（不扩大保证）**：若另一个线程的自动分配在本调用推进计数器**之前**已领到同一 epoch，两张表会同 epoch。这与单线程下"先自动分配、后显式复用同一值"是同一种调用方意图；契约只说"一个 epoch 一个池实例/显式重复由调用方负责"。本包只承诺"本调用返回之后开始的自动分配"不会撞值。<br>4. **`lv_ht_epoch` 跨线程返回 0 与"显式 epoch 0 合法"在返回值上不可区分**：0 本来就是"未初始化/伪造"哨兵（原注释如此），该选择与 `NULL -> 0` 一致；文档写明"0 不承载业务语义"。<br>5. **单 owner 无锁是对 D-025 的细化解释，不是新增锁**：concurrency-model.md 的表把句柄表写成"全局 / 原子操作（代际用 CAS）"；本包把它解释为"**epoch 命名空间全局**，**表对象归 owner 线程**"。若协调者认为表必须跨线程共享，变更点与代价见 §5 末尾；本包不偷偷加锁（那会制造"库已支持共享"的错觉）。<br>6. **并发建表要求 per-thread arena**：`lv_arena_alloc` 是普通 bump 分配器（无原子/无锁），本包不修 arena；共用 arena 并发建表不安全（§8 情况②）。这是模型既有前提（per-call/per-thread arena），不是本包引入。<br>7. **未用 `lv_a64_add` 发号**：`add` 无法表达"到 MAX 拒绝且不递增"（会回绕），也放不进 `lv_ht_next_epoch_from` 的边界判据；CAS 循环是现有接口里唯一能同时满足"精确唯一 + 溢出拒绝"的组合。代价 = 并发建表时 CAS 失败重试（无锁自旋，非阻塞）。<br>8. **静态初始化 `static lv_atomic_u64 lv_ht_next_epoch = { 1u };`**：C17 允许 `_Atomic` 标量成员的静态常量初始化（本机 GCC 16 实测通过）；不依赖运行时 init，因此没有"谁先调用谁初始化"竞态。若换不支持该初始化的编译器，需改一次性初始化（平台适配，不影响语义）。<br>9. **变异体与负例都在 `%TEMP%`，不入仓**（项目惯例，避免把"故意坏掉的实现"混进构建）；复现命令见"命令"字段。 |
| `本设计会破坏的三种情况` | **① 跨线程共享表的旧用法从"能跑"变成"全拒 + 悬空风险"**：任何对非 owner 线程的 insert/get/remove/bump_epoch 现在返回 `E_OWNER_MISMATCH`（epoch 查询返回 0）；owner 线程退出后表不可迁移（无 rebind 接口），arena 回收后表指针悬空而 owner guard 只检查线程标识、不检查对象存活。判据：handle.c 五个入口的 owner check；§5；§8①。<br>**② 共用 arena 并发建表会撞坏 bump 分配器**：本包只把"epoch 发号"做成并发安全；`lv_arena_alloc` 仍无原子/锁，两个线程在同一 arena 上并发建表可能拿到重叠的槽位数组（静默互踩，不崩溃）。判据：arena.c `lv_arena_alloc` 无原子；测试/模型要求 per-thread arena；§8②。<br>**③ 显式高位 epoch 永久耗尽自动配额 + 显式/自动残余竞态**：`create_epoch(MAX-1)` 或 bump 到高位后，后续 `lv_ht_create` 永远 NULL（原契约的自然推论，本包首次用公共路径精确钉住）；并发下显式值仍可能与"推进前已发放的自动 epoch"撞值（调用方义务）。判据：`test_epoch_quota_exhaustion_atomic`、`neg_handle_epoch_overflow_wrap`、§6/§8③。 |


## 0 接口核对（逐条对照 `src/lv_mps.h` / `src/kernel/internal.h` / `sync.h` / 派单与规格原文）

> 派单硬纪律 4：逐条对照规格原文核对接口注释，不一致就上报。下表是逐条结果。

| # | 原文（文件:行） | 核对结论 | 处置 / 上报 |
|---:|---|---|---|
| 1 | `lv_mps.h:88-96` "lv_ht_create 自动分配一个进程内唯一的 pool_epoch（单调递增计数器）……计数器到顶后本函数返回 NULL……显式 create_epoch(UINT64_MAX-1) 或 bump_epoch 到高位会把计数器推到顶，从而永久耗尽自动配额" | **一致**。实现用 CAS 循环保持"进程内唯一 + 单调 + 到顶拒绝"；并发下"单调"应读作"CAS 全序上的单调"（不同线程观察次序可不同，唯一性是精确的）。 | 头注释未提"并发安全"措辞；建议协调者在 `lv_mps.h` 补一行（共享写区）。 |
| 2 | `lv_mps.h:90-93` 配额耗尽 / 显式高位永久耗尽 | **一致**；本包首次用**公共路径**把它变成可执行判据：`create_epoch(UINT64_MAX-1)` 成功后自动分配必须 NULL。 | 无（新增 `test_epoch_quota_exhaustion_atomic`）。 |
| 3 | `lv_mps.h:97-103` 五个函数签名 | **签名零变化**；但头注释没有"跨线程访问"的行为契约。本包新增：非 owner → `E_OWNER_MISMATCH`、epoch 查询 → 0。 | **契约缺口（需协调者补一行）**；实现已按闭集错误码落地，不新增码。 |
| 4 | 规格 §7.3 / §14.2 I2：句柄形态、三重校验、remove 代际递增、bump 使全部旧句柄失效 | **未改**：三重校验、代际递增、退役槽、容量上限、跨池隔离全部保留；同线程语义由原有 6466 checks 全绿证明。 | 无。 |
| 5 | 改造前 `handle.c:50-52` "线程假设：当前库按单次调用串行……若将来要求并发创建表，应把本计数器改为 _Atomic uint64_t + CAS 循环（仅改本文件一处，接口不变）" | **本包正是执行这句话**：改为 `lv_atomic_u64` + CAS 循环，接口不变。 | 无（该注释已被本次改造替换为并发说明）。 |
| 6 | `internal.h:14-17` `lv_ht_next_epoch_from`：cur==MAX → TRI_PROBLEM 且不写 *out | **一致**：纯函数签名/语义未变，继续作为 CAS 循环里的判界点；边界单测（`test_next_epoch_from_boundaries`）仍绿。 | 无。 |
| 7 | `sync.h:56-63` 单写者断言：check 失败**不崩溃、返回 false**，处置权在调用方 | **一致**：表入口把 false 映射为 `E_OWNER_MISMATCH` 拒绝（不崩溃）；负例 4 直接验证裸 guard 对非 owner 返回 false。 | 无。 |
| 8 | 派单第 5 条：句柄表本身是否需要锁——给出判断与理由，明确本层假设 | **已落地**：选"单 owner 无锁 + 跨线程拒绝"；假设、理由、对 T2/T4 的影响见 **§5**。 | **需协调者确认该细化解释**（D-025 的表只写了"全局/原子操作"）。 |
| 9 | 派单第 6 条：用 `lv_owner_guard` 在表上标注 owner，跨线程访问时 check 返回 false | **已落地**：`lv_handletab` 内嵌 `owner`（handle.c:109），`lv_owner_bind`（:265）在构造时绑定创建线程；五个入口先 check。 | 无。 |
| 10 | `audit/error-code-registry.md:21`：`E_OWNER_MISMATCH` "待定：所有权校验 / B4 / 未发射（已排期）" | **本包首次发射该码（handle.c 4 处 return：:408/:455/:487/:530）**；B4 已收口但未发射，属排期漂移。 | **需协调者更新登记表**（改为"已发射：handle.c 跨线程所有权校验，T1-b"）。 |
| 11 | `audit/final-acceptance.md` §五："E_OWNER_MISMATCH 0 发射点 / 所有权层未实现所有者校验（真实缺口）" | 本包消解该缺口之一：单写者断言就是**可执行的校验点**（不是资源所有权登记）。 | **需协调者复核**：判据 3 从 14/17 → 15/17；final-acceptance 正文该行改写。 |
| 12 | 规格 §14.7 "每个码必须有发射点与判据" | 本包给 `E_OWNER_MISMATCH` 提供了发射点与判据（跨线程 = 错误），**不新增未发射码**。 | 无。 |

---

## 1 派单六条要求 ↔ 实现 ↔ 判据

| # | 要求 | 实现（handle.c 行） | 可执行判据 | 变异 |
|---:|---|---|---|---|
| 1 | epoch 分配原子化：8 线程各 100 张表，800 epoch 两两不同（精确） | `lv_ht_claim_epoch`（:160-188）：单条 CAS 线性化；成功领取值唯一 | `test_concurrent_epoch_unique`（test_handle.c:1009）：8×100×**5 轮**，每轮 800 个 + 总计 4000 个 epoch 排序后严格递增；每张表还做 insert/get/remove 往返 | **M1 5/5、M2 5/5 被杀** |
| 2 | 计数器用 `lv_atomic_u64` + CAS 循环，不用裸 ++ | `static lv_atomic_u64 lv_ht_next_epoch`（:85）；发号 CAS（:171）、显式推进 CAS（:204）；无 `++` / `+=` / `lv_a64_add` | 结构检查（报告"产物证据"）；并发唯一性测试（同 #1） | M1（非原子读改写）/ M2（不重试）被杀 |
| 3 | 溢出显式拒绝、不回绕：到 UINT64_MAX 返回 NULL | `lv_ht_next_epoch_from`（:137-152）+ claim 判界（:166-169）+ create 快照拒绝（:286） | `test_epoch_quota_exhaustion_atomic`（:1336）：`create_epoch(MAX-1)` → 计数器到 MAX → `lv_ht_create` **NULL**；8 线程 × 100 次并发请求 **nulls=800 / nonnull=0**；之后仍 NULL；显式 MAX 仍合法 | **M3 5/5 被杀** |
| 4 | 显式 epoch 仍推进计数器（原语义） | `lv_ht_advance_epoch`（:193-214）：CAS 取 max(counter, epoch+1)；被 `lv_ht_create_epoch`（:326）与 `lv_ht_bump_epoch`（:522）调用；推进发生在"发布之前" | 既有精确用例：`create_epoch(e)` 后 auto==e+1、`bump(future)` 后 auto==future+1；新增 `test_concurrent_explicit_advances_counter`（:1114）：8 线程 × 25 轮，每轮 `auto > E`（严格）；400 个显式+自动 epoch 两两不同 | **M5 5/5、M6 5/5 被杀** |
| 5 | 句柄表本身是否需要锁：给出判断与理由，写明本层假设并选一种落地 | **不用锁**：表归 owner 线程（分片所有权）；跨线程访问被拒绝而不是串行化；见 §5 | 见 §5 + `test_owner_guard_cross_thread` + 负例 4 | **M4 5/5 被杀**（去掉全部 owner 断言） |
| 6 | 单写者断言：`lv_owner_guard` 标注 owner；跨线程 check 返回 false、不崩溃 | `lv_owner_guard owner`（:109）；`lv_owner_bind`（:265）；五个入口 check（epoch :352、insert :407、get :454、remove :486、bump :529）；拒绝前不读表内非原子字段 | `test_owner_guard_cross_thread`（:1225）：**两个方向**（主线程建表/worker 访问、worker 建表/主线程访问）；5 个入口全 `E_OWNER_MISMATCH`、epoch=0、裸 guard false、主线程仍 true、表状态未破坏 | **M4 5/5 被杀**；负例 4 演示"去掉断言 = 跨线程被接受" |

---

## 2 并发测试明细（`tests/unit/test_handle.c`，15563 checks / 96 ms（含进程启动））

| 测试函数 | 规模 | 精确断言（不是"接近"） | 目的 |
|---|---|---|---|
| `test_concurrent_epoch_unique`（:1009） | 8 线程 × 100 张表 × 5 轮；每线程独立 arena；原子门同时起跑 | 每轮 800 个、总计 4000 个自动 epoch：排序后**严格递增**（等价于两两不同）；无 0；每线程 produced==100；每张表 insert/get/remove 成功 | 判据 #1/#2（T1 出口） |
| `test_concurrent_explicit_advances_counter`（:1114） | 8 线程 × 25 轮，每线程 `create_epoch(E)` 后立刻 `lv_ht_create`；E 取 2^56 起的稀疏值 | 每轮 **auto > E**（严格，逐条断言）；200 个显式 + 200 个自动 epoch 排序后严格递增；failures==0 | 判据 #4（显式也推进 + 并发不混用） |
| `test_owner_guard_cross_thread`（:1225） | 线程 2 次（两个方向）+ 裸 guard | 方向 A：insert/get/remove/bump 全 `E_OWNER_MISMATCH`、epoch==0、guard_ok==false、主线程仍 true、原句柄仍有效、表 epoch 未变；方向 B：worker 建表后主线程 5 个入口全拒绝 | 判据 #5/#6 |
| `test_epoch_quota_exhaustion_atomic`（:1336，**main 最后执行**） | 单线程 + 8 线程 × 100 次 + 最后 epoch 边界（8 线程 × 1 次） | ① `create_epoch(MAX-2)` 后计数器 = MAX-1；8 线程各建 1 张表：**恰好 1 成功**（epoch==MAX-1）/ **7 NULL**；② 到顶后 `lv_ht_create` NULL ×2；③ 并发 800 次请求 nulls==800 且 nonnull==0；之后仍 NULL；④ `create_epoch(MAX)` 仍成功；再 NULL | 判据 #3（到顶拒绝、不回绕、最后 epoch 精确、并发成立） |
| 既有 17 个测试函数 | 原 6466 checks | 全部保留、全绿（同线程语义零回归） | 规格 §7.3 / I2 / 跨池隔离 / 容量 / ABA / 代际级联 / 空指针稳健性 |

反脆弱纪律（沿用 `test_sync.c`）：每个等待（`gate_wait` / `spin_until`）都有迭代上限，实现坏掉时报 FAIL 不挂死；测试只在"自己的 owner 线程"内操作表，跨线程只经原子标志握手，测试自身无数据竞争。

---

## 3 变异测试（判别力证据，7 组）

方法：对 `src/kernel/handle.c` 副本施加**单点**变异 → 与 `tests/unit/test_handle.c` 隔离编译（+ arena.c/sync.c）→ 运行取 exit。M0 = 原样复制（对照组）。

| 变异 | 内容 | 单测（5 次） | 目标负例（10 次） | 现场（杀死的断言） |
|---|---|---|---|---|
| **M0 对照** | 原样复制 | **5/5 绿**（另 10/10 绿；加最后 epoch 边界断言后的最终版本另 3/3 绿） | 4 个负例在真实现上 5/5 exit 1 | ——（证明变异管线不误杀） |
| **M1** | 计数器改普通 `uint64_t`，CAS 换成"读 -> 写回"（裸 ++ 语义） | **5/5 红** | `neg_handle_concurrent_plain_epoch` **10/10 检出**（对照组 exit 0） | `FAIL concurrent epoch uniqueness: epoch 重复或乱序`（实测 700 对重复级联） |
| **M2** | 保留原子，但 CAS **只试一次、失败直接返回旧值**（不重试） | **5/5 红**（另 20/20 红） | `neg_handle_concurrent_no_cas_retry` **10/10 检出** | `FAIL concurrent epoch uniqueness: epoch 重复或乱序 at [2409]`（**诚实记录**见下） |
| **M3** | 到 MAX 时发 MAX 并把计数器 +1（回绕到 0）；同时删掉 create 的耗尽快照 | **5/5 红** | `neg_handle_epoch_overflow_wrap` **10/10 检出** | `test_handle.c:1423 lv_a32_load(&null2) == CONC_THREADS - 1u`（回绕让第二个线程也成功 → 成功数 2 / NULL 数 6）；`lv_ht_create==NULL`、`nonnull==0u` 也红 |
| **M4** | 删掉全部 `if (!lv_ht_owner_ok(ht))` 守卫（裸 guard 仍在，但无人检查） | **5/5 红** | `neg_handle_concurrent_owner_unchecked` **10/10 检出** | `c.get_r == E_OWNER_MISMATCH`（insert/get/remove/bump 四条都红） |
| **M5** | `create_epoch` 不推进计数器 | **5/5 红** | （负例 3 的对照组也会红：它依赖"显式值推进"把计数器推到顶） | 既有 `lv_ht_epoch(auto_tab) == e + 1u`；并发 `failures == 0u` |
| **M6** | `bump_epoch` 不推进计数器 | **5/5 红** | —— | 既有用例 6（bump 到 future 后 auto==future+1）：`1/15563 checks FAILED` |

**一条诚实的记录（本包自身的证伪式自检）**：M2 第一版单测**存活过 1/3 次**——初版并发用例是"3 轮 + 每次建表后夹带 insert/get/remove"，线程被这些工作错开，8 个线程的"读 -> CAS"窗口不总重叠。据此把工作线程改成**紧循环建表**（去掉每次建表后的往返，只在最后验证一次表可用）并把轮数从 3 提到 5，M2 随后 **20/20 被杀**。这不是"补测试凑绿"，是变异测试逼出来的判别力缺口（与 report-T1a 记录 M3b/M4 的教训同法）。 **最终版本（加入 §6.4 最后 epoch 边界断言后）复跑：M0 3/3 绿，M1–M6 各 3/3 红。**

---

## 4 负例（必须失败样例，官方套件 `OK: failed as expected`）

| 文件 | 被禁止的实现（变异） | 对照组（库必须满足） | 变异体（必须展示被禁止行为） | 判定 |
|---|---|---|---|---|
| `neg_handle_concurrent_plain_epoch.c` | 裸 ++ 顶替原子计数器（读 -> 写回不原子） | 8×100 张表、**5 轮**；每轮 800 epoch 两两不同 | 普通 `uint64_t` + barrier 对齐"读"后写回：确定性 700 对重复 | 真实现 5/5 exit 1；M1 10/10 exit 0 |
| `neg_handle_concurrent_no_cas_retry.c` | 原子 CAS 但只试一次、失败不重试 | 同上（5 轮 × 800） | 每轮 8 线程读到同值，1 个 CAS 成功、其余发放被抢走的旧值：700 对重复 | 真实现 5/5 exit 1；M2 10/10 exit 0 |
| `neg_handle_epoch_overflow_wrap.c` | 到 MAX 回绕（发号序列 MAX-1, MAX, 0） | `lv_ht_next_epoch_from(MAX)=TRI_PROBLEM` 且不写 *out；MAX-1 可发放；`create_epoch(MAX-1)` 后 `lv_ht_create=NULL` | 本地回绕发号器演示序列 MAX-1,MAX,0；用真实库证明回绕出的 0 号表与显式 0 号池**互相接受句柄**（跨池别名） | 真实现 5/5 exit 1；M3 10/10 exit 0 |
| `neg_handle_concurrent_owner_unchecked.c` | 删掉 owner 断言（也不加锁） | 跨线程 5 个入口全 `E_OWNER_MISMATCH`、epoch=0、裸 guard false、主线程 true、表状态不被破坏 | 本地"无断言表"接受跨线程写并改状态（live=1、epoch+1） | 真实现 5/5 exit 1；M4 10/10 exit 0 |

**EXIT-CODE 约定（与项目 tests/negative 一致）**：`exit 1` = 对照组成立且变异体展示违规（样例如期失败，make 判 OK）；`exit 0` = 任一组不如期（实现退化或样例失去判别力，make 判红）。这就是"负例在实现坏掉时会真的抓到"的可执行证据。


## 5 第 5 条：句柄表本身是否需要锁？（本层假设、选择、理由、对 T2/T4 的影响）

### 5.1 本层假设（一句话，先写死）

> **一张 `lv_handletab` 在同一时刻只属于创建它的线程（owner）。跨线程只传句柄值（`lv_handle` 是 16 字节纯值），不传表指针，也不并发调用表的任何入口。句柄表是"对象"，不是"消息通道"。**

依据：`audit/concurrency-model.md` §2"每个对象在同一时刻只属于一个线程；跨线程只传消息，不共享可变状态"；句柄表 API 接收的是表指针而不是句柄值，调用方本来就不该把表指针交给别的线程；D-025 的出口是"热路径无争用"，而 insert/get/remove 是对象生命周期热路径。

### 5.2 选择：单 owner 无锁 + owner 断言拒绝（不选"每表一把锁"）

落地：
- **不加表锁**。`lv_ht_insert / lv_ht_get / lv_ht_remove / lv_ht_bump_epoch` 内部没有任何 mutex/rwlock/自旋，热路径零同步。
- **全局共享的只有 epoch 命名空间**（`lv_ht_next_epoch`）：`lv_atomic_u64` + CAS。这正是 concurrency-model.md 表中"句柄表 | 全局 | 原子操作（代际用 CAS）"真正指的东西——全局的是**发号器**，不是表对象。
- 表内嵌 `lv_owner_guard`（handle.c:109），构造时 `lv_owner_bind` 绑定创建线程（:265）；五个入口先 `lv_owner_check`；非 owner → `E_OWNER_MISMATCH(12)`（epoch 查询 → 0），并且**在拒绝前不读表内非原子字段**，因此断言本身不制造数据竞争。

不选"跨线程加锁"的理由（按强度排序）：

| # | 理由 | 说明 |
|---:|---|---|
| 1 | **与 D-025 的出口冲突** | 加锁会把每次对象创建/查询都变成表级争用；D-025 明确"多线程 + 全局锁 = 单线程 + 切换开销"是要避免的退化方向。 |
| 2 | **当前没有消费者** | 全仓 `lv_ht_*` 只在单线程测试里被调用；生产路径（T2/T4）尚未接入。为没有消费者的跨线程语义付热路径代价，是投机性设计。 |
| 3 | **锁的创建本身不安全** | `sync.h` 的锁只能从 arena 分配、无 destroy；而 `lv_arena_alloc` 是普通 bump 分配器（非线程安全）。"并发创建一张带锁的表"这个前提本身就不成立——会形成循环依赖。 |
| 4 | **与派单 #6 语义矛盾** | 派单要求"跨线程访问时 check 返回 false"；若允许"加锁后跨线程成功"，同一对象会同时出现"check=false 但操作成功"，契约自相矛盾。 |
| 5 | **失效可观测** | 单 owner 模型下，一旦有人跨线程调用 → 立即 `E_OWNER_MISMATCH`（可定位、可断言），而不是"偶发数据竞争/静默状态损坏"。 |

### 5.3 对 T2 / T4 的影响（必须写清）

| 批次 | 影响 | 要求 / 后果 |
|---|---|---|
| **T2（注册表 / 池分片）** | 分片对象同样按 owner 线程归属；分片锁保护的是"分片内部的登记状态"，**不是句柄表**。**不得把同一张句柄表当作跨分片/跨线程共享结构**。 | 若某分片线程需要为别的线程发资源句柄：① 每个工作线程持有**自己的**句柄表（per-thread table）；或 ② 把"创建资源"请求发给 owner 线程，由 owner 建表/插句柄，再把 `lv_handle` **值**回传（跨线程传 16 字节纯值安全）。传 `lv_handletab*` 会被 E_OWNER_MISMATCH 拒绝。 |
| **T4（交接 / 每对象互斥）** | 交接对象本身按 concurrency-model.md §3 #5"每对象一把锁"；句柄表**不在交接路径上**。但若交接协议想把"池/表"的所有权从 old 线程转到 new 线程，**当前接口没有 rebind/transfer 入口**。 | 两条合法路径：① **池重启语义**——old 表随 arena 回收，new 线程新建表（epoch 由 `create_epoch` / `bump_epoch` 分配，旧句柄全部失效，§7.4）；② **新增接口** `lv_ht_bind_owner(ht)`（仅在旧 owner 停止写、且有 fencing 证据后由新 owner 调用）——属接口扩展，需要 ADR + 改 `lv_mps.h`（协调者写区）。**在扩接口前，T4 不得跨线程改表**；如果忘了换 owner，E_OWNER_MISMATCH 会把错误暴露出来，而不是静默写坏。 |
| **T3（引用计数原子化）/ 其它层** | 不受影响；本包不改变句柄/句柄表对外形态。 | 句柄表仍按"每表 owner 私有"使用。 |

### 5.4 若协调者裁定"表必须跨线程共享"：变更点与代价（本包不预先做）

| 项 | 内容 |
|---|---|
| 变更点 | `lv_handletab` 增加 `lv_mutex *lock`（create 时从 arena 取并 init）；insert/get/remove/bump_epoch 全部 lock/unlock；owner guard 降级为仅调试断言（或删除）。 |
| 前置条件 | 必须先解决"arena 并发分配"（否则含锁的表本身无法安全创建），或给锁单独一个线程安全分配器。 |
| 代价 | 热路径每次操作多一次锁；共享表成为所有线程的争用点（与 D-025 冲突）；`lv_mps.h` 契约与头注释要重写；`test_handle.c` 需新增"并发 insert/get 正确性"压力测试（本包没有写，因为没有该语义）。 |
| 为什么现在不预留 | 预加锁会制造"库已支持共享表"的错误预期；正确做法是等 T2/T4 提出真实需求后走接口变更流程。 |

### 5.5 判据（可执行）

| 判据 | 证据 |
|---|---|
| 结构：有 owner 字段 + 五个入口检查，且**没有**锁 | handle.c:109 / :265 / :352 / :407 / :454 / :486 / :529；`grep lv_mutex` 在 handle.c 中 0 处 |
| 行为：跨线程访问被拒绝且不崩溃 | `test_owner_guard_cross_thread`（两方向 5 入口全 `E_OWNER_MISMATCH`、裸 guard false、主线程 true、表状态不破坏） |
| 反例：去掉断言会怎样 | 变异 M4（删除全部 owner 检查）→ 单测 5/5 红；`neg_handle_concurrent_owner_unchecked` 10/10 检出（exit 0） |
| 同线程语义零回归 | 原有 6466 checks 全绿；全量 15563 checks 绿 |

---

## 6 并发窗口与残余竞态（诚实登记）

### 6.1 发号窗口（为什么 CAS 循环是精确的）

每个线程：`load(counter) → 判界（lv_ht_next_epoch_from）→ CAS(counter, cur, cur+1)`。CAS 是全序的单一线性化点：
- 成功的 CAS 使 counter 从 cur 变成 cur+1；之后任何成功 CAS 的期望值必然 >= cur+1，所以**同一 cur 只会被发放一次**；
- CAS 失败返回"当时实际值"，必须**重读重试**；若把失败当成功（变异 M2），失败线程会发放已被别人领走的 cur → 撞值；
- 若不用原子（变异 M1），两个线程可能读到同一 cur 并各自写回 cur+1 → 撞值。
因此"800/4000 个 epoch 两两不同"是**精确保证**，不是概率性质（测试用严格递增断言验证）。

### 6.2 显式推进：为什么"先占号、后发布"

`create_epoch(E)` 在构造表**之前**、`bump_epoch(E)` 在改表**之前**用 CAS 把计数器推到 max(counter, E+1)。若反过来（先发布后推进），会存在窗口：并发自动分配在推进前读到 counter == E 并 CAS 成功 → 自动表拿到 E；随后显式表也用 E → 同 epoch 两表。先占号把"本调用返回之后开始的自动分配"排除在 E 之外。

代价（已在降级说明 2 登记）：`create_epoch` 在参数校验**之后**、构造**之前**占号；若随后 arena OOM，会留下一个 epoch 洞（只浪费配额、不产生撞值）。参数非法的失败路径仍在占号之前，原"失败不推进"语义保留。

### 6.3 残余竞态（不扩大保证）

若另一个线程的自动分配在本调用**推进之前**已经领到 E，则两张表会同 epoch。触发需要 counter 已到达 E 附近且自动分配在窗口内抢到；典型用法（显式 epoch 用于池启动/重启，值远高于当前自动域）不会命中。契约边界：`lv_mps.h` 已写"一个 epoch 只对应一个池实例"；显式重复/回退值本来就被定义为调用方意图（原单线程语义也允许"同 epoch 两视图"）。本包**不声称**能消除该竞态——消除它需要记录"已发放 epoch 集合"（无界状态，B1 裁定④已否决）。

### 6.4 最后一个 epoch 的边界（已做成可执行断言）

- 把计数器推到 `UINT64_MAX-1`（公共路径 `create_epoch(MAX-2)`）后，8 线程各请求 1 张表：**恰好 1 个成功**（epoch == MAX-1）、**7 个 NULL**，随后 `lv_ht_create` 恒 NULL。测试 `test_epoch_quota_exhaustion_atomic` 里逐值断言（`succ==1 / nulls==7 / 成功者 epoch==MAX-1`）。
- 唯一"已构造但领号失败"的浪费分支：快照看到 MAX-1、构造完成后 CAS 时发现 MAX 已被别的线程领走 → 返回 NULL，已分配的 arena 段无法回收（bump 分配器）。该分支在 8 线程边界测试里可能被执行（多个线程先 peek 到 MAX-1 再构造），但无法确定性断言其发生次数——登记为"行为正确、次数不可断言"（见"未完成"5）。

### 6.5 为什么不用 lv_a64_add 发号

`lv_a64_add` 是"原子加"，不能表达"到 MAX 拒绝且不递增"（MAX+1 回绕），也不能把 `lv_ht_next_epoch_from` 的判界放进线性化点。CAS 循环是现有接口里唯一同时满足"精确唯一 + 溢出拒绝 + 单调推进"的组合；代价只是并发建表时 CAS 失败重试（无锁自旋，不阻塞）。

---

## 7 平台与工具链

| 项 | 实测 | 证据 |
|---|---|---|
| 编译器 | `cc.exe (Rev5, Built by MSYS2 project) 16.1.0`（mingw-w64） | `cc --version` |
| 原子载体 | `sync.h` 的 `lv_atomic_u64` 是 `_Atomic uint64_t` 结构体；`sync.c` 用 `__atomic_*` 内建实现 | handle.c 只经 `lv_a64_load / lv_a64_cas` 访问计数器（无直接 `__atomic` 调用） |
| 静态初始化 | `static lv_atomic_u64 lv_ht_next_epoch = { 1u };` 编译通过（C17） | 全量构建 exit 0 |
| 线程 | pthread（winpthreads），`-D_POSIX_C_SOURCE=200809L` 由 Makefile 提供 | 并发测试 8 线程 × 5 轮全部通过 |
| 构建锁 | `mingw32-make lock-check` 前后均 `[lock] free`；构建期间无并发 clean | B 与结束复查 |
| 判定工具 | 无 TSan/ASan（本机没有）；替代 = 压力 + 精确断言 + 7 组变异 | 见 §3 |
| 单测运行时间 | `test_handle` 隔离运行 **96 ms**（含进程启动；另一次测量 40 ms。Mutation 对照 10 次合计 209 ms） | 隔离运行计时 |

---

## 8 「本设计会破坏的三种情况」（详述）

### ① 跨线程共享表的旧用法：从"能跑"变成"全拒"，且 owner 线程退出后表悬空

- **触发**：任何线程把 `lv_handletab*` 传给另一个线程并调用 insert/get/remove/bump_epoch/epoch；或 owner 线程退出后，别的线程仍持有该表指针（例如从全局变量取用）。
- **后果**：前者立即 `E_OWNER_MISMATCH`（epoch 查询返回 0）——这是**行为收紧**，不是崩溃；后者更危险：arena 回收后表内存已释放，而 `lv_owner_guard` 只存线程标识、**不校验对象存活**，迟到的调用是 UAF（悬空指针），可能读到已复用的内存。如果新线程的 `pthread_self` 位模式恰好复用了旧 owner 的标识，owner check 甚至可能 fail-open（这是 T1a 报告"三种情况③"已登记的 guard 无代际问题在本层的投影）。
- **判据**：handle.c 五个入口的 owner check；`lv_handletab` 没有 rebind/transfer 接口；arena 生命周期归调用方（§7.7）。
- **补救**：① 调用方必须把表当线程私有对象管理（随 arena 一起回收）；② 若确需跨线程交接表，走 §5.4 的接口扩展（rebind + fencing 证据），或按"池重启"语义重建表（旧句柄全失效）；③ 若要防 UAF，需要对象代际/arena 存活位（当前接口无载体，属架构扩展）。

### ② 共用 arena 并发建表：bump 分配器被撞坏（本包不修复）

- **触发**：多个线程并发调用 `lv_ht_create` 且**共用同一个** `lv_arena`（例如图省事用一个全局 arena 建所有表）。
- **后果**：`lv_arena_alloc` 是普通 bump 分配器（读-改 `used`，无原子/无锁）。两个线程可能拿到**同一段内存**：两张表的 `lv_handletab` 或槽位数组重叠 → 互相踩坏（一张表的 insert 会改写另一张表的 slots/free_head），表现为"偶发、静默、难复现"的错误，而不是崩溃。本包的并发测试之所以每线程一个 arena，就是为了不把测试本身放进这个陷阱。
- **判据**：arena.c `lv_arena_alloc` 无原子/锁；`lv_ht_create` 的并发安全只覆盖 epoch 发号（构造仍用 arena）；模型本来就是 per-call / per-thread arena。
- **补救**：并发创建必须每线程独立 arena（当前模型）；若 T2 需要在运行时共享 arena 创建对象（如分片锁），必须先给 arena 加锁或改用线程本地分配器——这是 T2 的前置架构决定，不是句柄表能局部解决的。

### ③ 显式高位 epoch：永久耗尽自动配额 + 显式/自动残余竞态

- **触发**：调用方用 `lv_ht_create_epoch(MAX-1)` 或 `lv_ht_bump_epoch(ht, 高位)` 指定接近上界的 epoch（例如"池重启代际"取了个很大的值）。
- **后果**：按契约"显式值也推进计数器"，计数器被推到 MAX（或接近 MAX）后，后续 `lv_ht_create` **永久返回 NULL**——这不是内存不足，而是 epoch 空间耗尽（进程级、不可再生）。调用方若把 NULL 当"内存不足"重试会死循环。并发下另有残余竞态（§6.3）：显式值可能与"推进前已发放的自动 epoch"撞值，导致两张表同 epoch（跨池别名）。这两条都不是崩溃，而是"看起来能跑、实际配额/隔离被破坏"。
- **判据**：`lv_mps.h:90-93` 契约原文；`test_epoch_quota_exhaustion_atomic`（公共路径精确钉住）；`neg_handle_epoch_overflow_wrap`（回绕 = 跨池别名反例）。
- **补救**：进程重启是唯一恢复自动配额的方式；避免用高位显式 epoch；显式值应取"专用且远离自动域"的值；若将来要支持无限 epoch 空间，需要复合域（generation, epoch）或已发放集合——都属接口/架构变更（无界状态曾被 B1 否决）。

---

## 9 给协调者的接口/登记待办（不在本包写区）

| # | 事项 | 位置 | 为什么必须由协调者做 |
|---:|---|---|---|
| 1 | 补 `lv_mps.h` 的并发/所有权契约：表操作只允许创建线程；非 owner 返回 `E_OWNER_MISMATCH`，epoch 查询返回 0 | `src/lv_mps.h:97-103` 附近 | 冻结头/共享写区 |
| 2 | 更新 `E_OWNER_MISMATCH` 登记：从"B4 / 未发射（已排期）"改为"已发射：handle.c 跨线程所有权校验（T1-b）" | `audit/error-code-registry.md:21` | audit 共享写区 |
| 3 | 复核判据 3 计数：14/17 → **15/17**，并改写"E_OWNER_MISMATCH 真实缺口"该行 | `audit/final-acceptance.md` §五 | audit 共享写区 |
| 4 | T2/T4 派单时明确：不得跨线程共享 `lv_handletab`；若需要所有权迁移，先提 `lv_ht_bind_owner` 接口扩展（ADR） | 派单模板 / 各批接口头 | 架构决定 |
| 5 | 若采纳"表可跨线程共享"（与 §5 相反），需先解决 arena 并发分配 + 改 `lv_mps.h` 契约；本包已给出变更点与代价 | §5.4 | 架构决定 |


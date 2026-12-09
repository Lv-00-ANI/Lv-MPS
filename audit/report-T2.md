# report-T2 注册表与池分片（分片 + 每片锁 / D-025 多线程内核）

| 字段 | 值 |
|---|---|
| **package** | **T2：注册表与池分片（D-025 分片所有权模型 / audit/concurrency-model.md 第 2 节）**。把 registry.c 与 pool.c 从「单表无锁」改为「分片 + 每片锁」：registry 按 id 哈希分 **8 片**、pool 按 **resource_id** 分 8 个槽位片 + 按 **type** 分 8 个声明片；跨片聚合量 lv_reg_active_count / lv_pool_in_use 取**方案 A（原子总数）**；分片带来的第 4 个真问题（容量精确性）用**跨片无锁空闲栈 + 单调新槽游标**解决；**全部锁路径一次只持一把分片锁，跨片双锁路径 = 无**。派单 3 个真问题逐条落地（第 1–3 节）、4 条并发测试 + 声明表并发测试全绿（第 5 节）、5 个负例全部在套件内 OK: failed as expected（第 7 节）、8 组变异（M0 对照 + 7 个单点变异）的判别力实测（第 6 节）。全量 mingw32-make clean test **exit 0**（20 unit / 212 negative / 48 adversarial；test_registry 1658 checks / test_pool 26615 checks）。git status 仅本包 9 个可写文件，check-ownership.sh 无共享文件越界。 |
| **论域版本** | **DOMAIN-1**（绑定 LV-MPS-ENG-SPEC-001@v1.2；未新增论域内类型；未新增错误码；未改任何共享文件；sh scripts/check-ownership.sh → 「未发现共享文件越界（改动 10 个文件）」） |
| **可写文件** | 1. src/kernel/registry.c（修改，670 行 / 32139 B：8 分片 + 每片锁 + 跨片无锁空闲槽栈 + active 原子计数；**6 个公开函数签名零变化**）<br>2. src/kernel/pool.c（修改，612 行 / 30909 B：槽位按 rid 分 8 片 + 声明按 type 分 8 片 + 跨片无锁空闲栈 + live 原子计数；**10 个公开函数签名零变化**）<br>3. tests/unit/test_registry.c（修改，1693 行 / 66025 B，**1658 checks**；新增 3 组并发测试，原 1348 checks 全部保留）<br>4. tests/unit/test_pool.c（修改，1233 行 / 43173 B，**26615 checks**；新增 2 组并发测试，原 14443 checks 全部保留）<br>5. tests/negative/neg_registry_concurrent_dup_lost_update.c（新建，196 行 / 6998 B）<br>6. tests/negative/neg_registry_concurrent_active_plain.c（新建，180 行 / 6216 B）<br>7. tests/negative/neg_registry_concurrent_capacity_stranded.c（新建，195 行 / 6390 B）<br>8. tests/negative/neg_pool_concurrent_double_issue.c（新建，225 行 / 7528 B）<br>9. tests/negative/neg_pool_concurrent_type_shard.c（新建，133 行 / 5287 B）<br>10. audit/report-T2.md（本报告）。<br>临时验证产物全部在 %TEMP%/t2-mut/、%TEMP%/t2-mutbuild/（变异体源码 / 变异可执行 / 隔离测试二进制），不落仓库、不进 build/。 |
| **命令** | 按实际执行顺序（PowerShell + MSYS2 mingw-w64；工作目录 C:/Users/xingg/Desktop/lv-MPS）：<br>**A 构建设置检查**：mingw32-make lock-check → [lock] free。<br>**B 官方入口（完整套件）**：mingw32-make clean test → **exit 0**，2026-12-09 23:43:52 → 23:46:06（134 s），日志末行 [all tests passed]；计数 unit=20 negative=212 adversarial=48；其中 unit test_registry: 1658 checks, 0 failed、test_pool: 26615 checks passed，5 个 [negative] neg_{registry,pool}_concurrent_* 全部 OK: failed as expected。结束复查：mingw32-make lock-check → [lock] free。<br>**注（诚实记录）**：更早一次 mingw32-make clean test（约 23:26）被**上层工具 120 s 调用超时打断**（构建进程被杀，遗留 .buildlock；下一次 acquire 按「owner pid 不存活即陈旧」规则接管）。那不是构建失败；判据只取最后一次**完整**运行（B）。第一次日志被 B 覆盖。<br>**C 隔离单测（官方库源码直编，绕开整套件）**：cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_registry.c src/kernel/registry.c src/kernel/arena.c src/kernel/sync.c src/kernel/errors.c -o %TEMP%/t2-mutbuild/iso_registry.exe → 运行 exit 0，unit test_registry: 1658 checks, 0 failed（**159 ms** 含进程启动）；test_pool.c 同法（+ src/kernel/pool.c）→ exit 0，**26615 checks**（**168 ms**）。<br>**D 负例判别力**：真实现上 5 个负例各直跑 3 次：**3/3 exit 1**（样例如期失败）。<br>**E 变异测试（8 组：M0 对照 + R1–R3 + P1–P4，临时目录 %TEMP%/t2-mut，不入仓）**：对 src/kernel/registry.c / src/kernel/pool.c 副本施加**单点**变异 → 与对应单测/负例隔离编译 → 运行取 exit（矩阵见第 6 节）。<br>**F 结构/所有权检查**：git status --porcelain（仅 9 个可写文件）；sh scripts/check-ownership.sh；grep 核对分片宏 / 锁点 / 原子计数点（行号见各节）；Get-ChildItem 取产物时间戳。 |
| **退出码** | **0**（最后一条命令 = B 的 mingw32-make clean test，exit 0；C 隔离运行 exit 0；D 真实现 3/3 exit 1 属设计预期；E 中 M0 exit 0 = 绿、变异体被测出时单测 exit 1 / 负例 exit 0 属判据成立；F 均 exit 0）。 |
| **产物证据** | [unit] tests/unit/test_registry.c → unit test_registry: 1658 checks, 0 failed<br>[unit] tests/unit/test_pool.c → test_pool: 26615 checks passed<br>[negative] neg_registry_concurrent_dup_lost_update / active_plain / capacity_stranded、neg_pool_concurrent_double_issue / type_shard → OK: failed as expected（×5，B）<br>[all tests passed]（B，23:46:06；20 unit / 212 negative / 48 adversarial）<br>负例直跑（真实现）：5 个文件各 **3/3 exit 1**<br>变异矩阵（E）：M0 单测 5/5 绿；R1 5/5 被杀、R2 20/20、R3 10/10、P1 10/20、P2 5/5、P3 6/20、P4 10/10（见第 6 节诚实记录）<br>结构证据：#define LV_REG_SHARD_BITS 3u（registry.c:87）、_Static_assert(sizeof(lv_reg_slot) == 76u)（:107）、lv_reg_slot_alloc（:243）、lv_a32_{add,sub}(&r->active) 唯一 3 处（:540/:542/:595）、lv_reg_active_count 无锁（:604）；#define LV_POOL_SHARD_BITS 3u（pool.c:90）、_Static_assert(sizeof(lv_pool_slot) == 16u)（:104）、lv_pool_slot_alloc（:228）、lv_pool_decl_claim（:275）、lv_a32_{add,sub}(&p->live)（:587/:622）、lv_pool_in_use 无锁（:666）<br>文件时间戳：src/kernel/registry.c 23:15:14 / 32139 B；src/kernel/pool.c 23:17:14 / 30909 B；tests/unit/test_registry.c 23:30:05 / 66025 B；tests/unit/test_pool.c 23:31:37 / 43173 B；build/liblvmps.a 23:44:00 / 833272 B；build/test_registry.exe 23:44:17；build/test_pool.exe 23:44:15<br>git status --porcelain 仅 10 个可写文件（9 个实现/测试 + 本报告）；sh scripts/check-ownership.sh → [ownership] 未发现共享文件越界（改动 10 个文件）<br>结束后 mingw32-make lock-check → [lock] free；无残留 make/cc 进程 |
| **不变量覆盖** | **I2（任何句柄/对象失效 -> 返回 E_STALE，绝不崩溃）**：全部错误路径与并发路径不变；新增并发测试对未登记/已 END 的 id 只断言错误码；neg_pool_concurrent_type_shard 钉住「type 不参与第 7.3 节校验」。<br>**D-025 T2 出口「多线程注册无丢失，分片锁可测」**：判据 = test_reg_concurrent_insert_exact_total（8×100=800 个 id、容量恰 800：**800 次成功、0 失败、800 条全部可查、第 801 条 E_ARENA_FULL 精确**）+ test_reg_concurrent_same_id_exactly_one_winner（25 轮 × 8 线程抢同一 id：**每轮恰好 1 OK / 7 E_TYPE_MISMATCH**）+ test_pool_concurrent_acquire_release_exact（8×500=4000：**4000 次成功、resource_id 恰为 1..4000 各一次、in_use=4000；并发释放后 in_use=0；再顺序取满 4000 且第 4001 次 E_POOL_FULL**）。<br>**跨片聚合量（方案 A）语义**：test_reg_concurrent_mixed_active_truth（8 线程并发 insert/lookup/transition/END 共 1600 个 id：结束后 active_count == 线程自报可服务数 == **逐条 lookup 真值扫描** == 600）；test_pool_concurrent_acquire_release_exact 的 in_use 精确断言 + 释放归零；neg_registry_concurrent_active_plain 钉住「非原子计数 = 错」。<br>**容量口径（E_ARENA_FULL / E_POOL_FULL 精确、跨片可复用）**：test_reg_capacity_full_and_slot_reuse 原用例保持全绿（a/b/c 登记、END b、再登记 d 成功：FNV 实测 a→片4、b→片5、c→片2、d→片3 —— 回收槽必须**跨片**可用，否则假满）；test_reg_concurrent_insert_exact_total 末尾「END 一个 → 不同 id 再登记成功 → 再一条 E_ARENA_FULL」；池侧 test_capacity_full_no_eviction / test_many_cycles 保持全绿；neg_registry_concurrent_capacity_stranded 钉住「分片切容量 = 假满」。<br>**第 7.3 节句柄校验只有 存在+epoch+gen 三条**：test_null_and_corrupt_robustness 的伪造 type 用例保持全绿（lv_pool_validate/release 对 type=0xFFFFFFFF 仍 LV_OK）；neg_pool_concurrent_type_shard 钉住「按 handle.type 选片 = 把 type 变成有效性谓词」。<br>**第 4.5 节 Poolable 三谓词 / 第 7.2 节 END 三选一 / 第 7.6 节生命周期 8×8 闭集 / 第 4.3 节模块组分类**：本包未改语义，原有用例（test_reg_lifecycle_all_64_cells、test_reg_end_three_kinds、test_declare_predicates、test_mg_classify_* 等）全绿。<br>**第 7.7 节热路径零分配**：test_no_alloc_hot_path 保持全绿（acquire/validate/release/declare 前后 lv_arena_used 不变）；结构性理由：新增锁/桶/声明表全在 create 一次取走，热路径只做原子与槽位读写。<br>**第 14.7 节错误码闭集**：未新增码；E_ARENA_FULL 仍由 insert 槽位耗尽、声明表满发射；E_POOL_FULL 仍由 acquire 槽位耗尽发射。 |
| **违规样例** | **5 个必须失败样例，全部在官方套件里 OK: failed as expected（B），真实现直跑 3/3 exit 1**；每个样例都是「对照组 + 变异体」两段结构（只写恒假断言会永远绿，因此对照组成立时样例必红）：<br>1. tests/negative/neg_registry_concurrent_dup_lost_update.c —— 被禁止：**查重与登记分处两段临界区**。对照组：8 线程抢登记同一 id，必须恰好 1 OK / 7 E_TYPE_MISMATCH（5 轮）。变异体：8 线程先各自查重（都看到空）、barrier 对齐到「已检查未登记」，再各自登记 → 同一 id **8 条登记项**（身份分裂）。<br>2. tests/negative/neg_registry_concurrent_active_plain.c —— 被禁止：**跨片聚合量用普通整数读改写**（方案 A 退化）。对照组：8×300 个 id 并发 insert→LOADING→READY，join 后 active_count 必须**精确 2400**。变异体：读在临界区外、写只加锁 → 300 轮后计数只剩 **300**（丢更新 2100 次）。<br>3. tests/negative/neg_registry_concurrent_capacity_stranded.c —— 被禁止：**容量按分片切份额 / 每片各留空闲链**。对照组：容量 8，8 线程并发登记→并发 END→并发再登记（新 id，跨分片），三波必须 8/8/8 全成功。变异体：两片各 4 槽、8 个 id 全落一片 → 全局在册 4 < 容量 8 却 **4 次 E_ARENA_FULL（假满）**。<br>4. tests/negative/neg_pool_concurrent_double_issue.c —— 被禁止：**槽位领取用非原子读改写**（double issue）。对照组：容量 4000，8 线程各 acquire 500 次，必须 4000 次全成功、resource_id 恰 1..4000 各一次、in_use=4000。变异体：读在临界区外、写只加锁 → 4000 次 acquire 只得 **500 个**不同 resource_id（重复颁发 3500 次）。<br>5. tests/negative/neg_pool_concurrent_type_shard.c —— 被禁止：**按 handle.type 选分片**（把 type 变成有效性谓词）。对照组：acquire type=6 后把句柄 type 伪造为 0xFFFFFFFF，validate/release 必须都 LV_OK、之后旧句柄 E_STALE_HANDLE、in_use=0。变异体：两片模型按 type&1 选片，伪造 type 的**合法**句柄被误报 E_STALE_HANDLE。 |
| **未完成** | 1. **未在 Linux / 其它平台复跑**：本机 MSYS2 mingw-w64 GCC 16.1.0；pthread 用 winpthreads，跨平台行为未实测。<br>2. **无 TSan / ASan**（本机没有）：替代证据 = 精确断言（800/4000 两个方向精确）+ 1600 个 id 的混合真值扫描 + 8 组变异；没有 race detector 就不宣称「已证明无数据竞争」。<br>3. **未做性能基准**：只给算法代价（多一条原子 RMW / insert-end 多一条 CAS / 读接口多一次分片锁），没有吞吐、伸缩曲线、缓存行伪共享测量。<br>4. **未测 >8 线程**：并发测试与 N=8 对齐；16/32 线程下分片争用与全局空闲栈 CAS 的伸缩性未测。<br>5. **未做「destroy 与在途操作并发」的专门压力测试**：实现已做原子 destroyed 旗 + 每个入口在片锁内二次检查（destroy 返回后所有入口 GONE），但只有设计论证，没有确定性交错测试。<br>6. **未做确定性调度注入**：并发窗口的复现依赖压力/barrier，没有受控调度器（concurrency-model.md 第 5 节第三项手段未建）。<br>7. **头文件并发契约未写**：registry.h / pool.h / lv_mps.h 没有「哪些函数可多线程调用 / destroy 与在途操作的边界 / 锁不可重入」的契约 —— 属共享写区，需协调者补（第 12 节 #1）。<br>8. **未提供跨分片原子快照 API**：active_count / in_use 是单点精确值，不是「同时刻的全表快照」；若 T4 需要快照需新接口（本包不发明）。<br>9. **未做空闲槽栈的每线程缓存**：全局栈是 insert/end（acquire/release）的第二条全局 CAS；可优化为「每片空闲链 + 全局兜底」，本包为容量精确性选全局栈（第 4.4 节）。<br>10. **未把 sync.h 加入 test_headers.c**：共享文件不在本包写区；等价覆盖由 test_registry.c / test_pool.c 直接 include kernel/sync.h 提供（与 T1-b 同一处置）。<br>11. **未更新 audit/error-code-registry.md / final-acceptance.md / collab-ledger.md**：audit 共享写区（第 12 节）。 |
| **降级说明** | 1. **池槽位分片键偏离派单字面（按 rid 而非 type）**：规格第 7.3 节的校验只有「存在 + epoch + gen」三条，handle.type 是**不透明标签、不是有效性谓词**（test_pool.c 的伪造 type 用例与台账 B1 裁决 2 钉死）。若按 handle->type 选槽位片，伪造 type 会把查找导向错误分片、把合法句柄误报 E_STALE_HANDLE。故：**槽位按 resource_id 分片（句柄查找键）**，**声明表按 type 分片（派单要求落在这里）**；两族锁互不嵌套。反例见 neg_pool_concurrent_type_shard，论证见第 1.3 节。<br>2. **读接口内部 cast 掉 const 去拿分片锁**：lv_reg_lookup（registry.c:460 起）、lv_pool_validate（pool.c:640 起）、lv_pool_is_poolable（pool.c:503 起）保持签名/const 不变，但内部用 (lv_registry *) / (lv_pool *) 拿锁（对象本身不是 const，合法）。代价：const 不再等于「无同步」；头注释未写，属契约缺口（第 0 节 #14）。<br>3. **空闲槽供给是跨片共享的无锁栈（不是每片各留空闲链）**：这是容量精确性的代价（第 4 节）。它不是锁（单条 CAS、无阻塞），但确实是 insert/end/acquire/release 的第二条全局原子操作。若协调者要求「零跨片共享原子」，则必须接受分片假满（neg_registry_concurrent_capacity_stranded 展示的正是这种退化）。<br>4. **pool 的 destroy 语义**：原子 destroyed 旗 + 逐片锁清槽 + 最后 live 归零；「destroy 返回后所有入口 GONE」成立；但**并发调用两次 destroy 不是幂等的**（调用方义务，与 arena 寿命纪律同源）。在途操作与 destroy 并发时，返回值可能是旧语义码（例如 E_POOL_FULL），线性化在 destroy 之前 —— 已登记。<br>5. **registry 槽数组不做 memset**（与 B3-a 同口径，省 76 MiB 扫描）：fresh 槽在被领取前不在桶链、不在空闲栈，任何线程都读不到；pool 槽数组**保留 memset**（16 MiB）：未发放槽必须是「从未分配」的样子（gen=0/live=0），否则伪造句柄可能撞上垃圾值把 E_STALE_HANDLE 变成「碰巧有效」。<br>6. **池声明表**：全局 64 条上限用 lv_atomic_u64 CAS 门（lv_pool_decl_claim，pool.c:275），每片仍持有 64 项定长数组（8×64×8 B = 4 KiB 常数开销）—— 用固定内存换「声明读路径无全局锁」。<br>7. **方案 A 的可见性代价**（派单表 A 行已列）：每次状态变更多一条原子 RMW；active / live 与各分片槽位状态的可见性不是同一时刻（外部观察者把两个读数拼起来时可能「短暂不一致」）；单次 API 调用的返回值本身是精确的（线性化点 = 那条原子 load 或 RMW）。<br>8. **ABA 标签是 32 位**：空闲栈头是 u64（低 32 = 槽索引+1，高 32 = 标签），标签每次 push/pop +1，2^32 次后回绕；回绕只降低「同一槽位离开又回到栈顶」的 ABA 防护强度，不破坏正确性。没有 128 位 CAS 接口（sync.h 冻结），故不升级。<br>9. **无锁栈与分片辅助代码在 registry.c / pool.c 各有一份（约 100 行重复）**：新增 src/kernel/shard.c 不在本包可写文件清单内（任何 src/**/*.h 也不可改），因此选择重复 + 报告登记为技术债。若协调者允许新文件，可收敛为唯一实现点（第 12 节 #4）。<br>10. **分片常量（N=8、SHARD_BITS=3）在各 .c 内部宏里，未进头文件**（头冻结）：改 N 必须同时改桶索引位移（(h >> SHARD_BITS)）与池槽位片；已在代码注释标注，但编译器不会跨文件校验这个耦合。 |
| **本设计会破坏的三种情况** | **① 聚合量从「可重算视图」变成「独立维护的状态」**：旧 active_count 是扫槽位过滤出来的视图，槽位是唯一事实源；新实现多了原子计数（registry.c:540/542/595，pool.c:587/622），若未来有任何绕过 transition/end/insert（或 acquire/release）直接改槽位的代码，计数会漂移，且**无法靠扫表自证**（扫表要 N 把锁，违反「一次一把」）。另：方案 A 的计数与分片状态不是同一可见性时刻（外部观察者）。判据：唯一更新点 + neg_registry_concurrent_active_plain。<br>**② 读接口从无锁变成要拿分片锁**：lv_reg_lookup（:480）、lv_pool_validate（:654）、lv_pool_is_poolable（:515）会拿锁。后果：(a) 读会被写阻塞（读不再无等待）；(b) **新增重入禁令** —— pthread 默认互斥量不可重入，若调用方在持有同一分片锁的路径上回调本层读接口就自死锁（本层没有回调，但 T3/T4 的宿主/日志/handover 可能有）；(c) const 不再等于「无同步」。判据：锁点清单第 3.2 节 + sync.c 非递归锁注释。<br>**③ 槽位跨片即时复用**：END/release 在**同一临界区内**把槽位压回全局空闲栈（registry.c:600 前、pool.c:629），立刻可被任意分片的下一次 insert/acquire 复用。后果：(a) 任何跨 API 保存的槽位指针/索引（本层不暴露，但内部调试或未来优化容易引入）会 UAF；(b) 池的 validate→release 之间是 TOCTOU（校验成功不代表资源没被释放/复用；旧实现也有，但分片后锁粒度与窗口形态变了）；(c) destroy 必须逐片锁清槽，destroy 与在途操作并发时返回值可能落在 destroy 线性化点之前。判据：push 在锁内、destroy（:424-457）。 |

---

## 0 接口核对（逐条对照规格原文核对 registry.h / pool.h 的接口注释）

> 派单硬纪律 4：逐条对照规格原文核对接口注释，不一致就上报。下表是逐条结果。

| # | 原文（文件:行 / 规格节） | 核对结论 | 处置 / 上报 |
|---:|---|---|---|
| 1 | registry.h:34 「capacity 上限 0xFFFFF，超限返回 NULL（不静默截断）」 | **一致**：lv_reg_create 在分配前拒绝 0 与 >0xFFFFF；test_reg_capacity_ceiling_boundary 保持全绿（含 arena_used==0 的「拒绝先于分配」）。 | 无 |
| 2 | registry.h:37-39 「type 为 0 视为非法（E_TYPE_MISMATCH）；同 id 重复登记 E_TYPE_MISMATCH（id 是身份）」 | **一致**：type==0 与重复 id 都在分片锁内判定；并发下由同一条临界区保证「查重 + 登记」原子（neg_registry_concurrent_dup_lost_update 的反例面）。 | 无 |
| 3 | registry.h:41-43 「查询：未登记 E_STALE_HANDLE；id 过长 E_INTERNAL」 | **一致**：lv_reg_lookup 在片锁内读槽位并拷贝出参；超长 id 在入口拒绝（未拿锁）。 | 无 |
| 4 | registry.h:45-48 「非法转移 E_NOT_READY；终止态出发 E_DESTROYED」 | **一致**：8×8 表驱动未改；只把状态写入放进片锁（test_reg_lifecycle_all_64_cells 全绿）。 | 无 |
| 5 | registry.h:50-53 「END 产生 lv_end_record 并移出可服务集合；非法 kind E_INTERNAL；未登记 E_STALE_HANDLE」 | **一致**：先摘链、再拷贝记录、再把槽位压回全局栈；G12「三种都删除」保持。 | 无 |
| 6 | registry.h:55-56 「当前处于可服务状态（READY/RUNNING）的实例数」 | **一致（方案 A）**：计数点只随「进/出可服务态」变化（transition + end）；输入态/终止态不计。 | 语义不变，实现从「扫表」改为「原子计数」（第 2 节） |
| 7 | registry.h:45-56（无并发/线程契约） | **缺口**：头注释没有「多线程可调用性 / 读接口拿锁 / destroy 无 / 锁不可重入」。实现按 D-025 落地，但调用方从冻结头看不到。 | **需协调者补一行**（共享写区，第 12 节 #1） |
| 8 | pool.h:19 「epoch 必须是本池的启动代际；池重启后必须用新 epoch 重建」 | **一致**：epoch create 后不可变，读它不拿锁（第 7.4 节池重启语义不变）。 | 无 |
| 9 | pool.h:21-27 「三谓词缺一不可；未声明一律非 Poolable；is_poolable 三态」 | **一致**：三谓词判定在声明片锁内完成；is_poolable 未声明仍 UNDECIDABLE（test_declare_predicates 全绿）。 | 无 |
| 10 | pool.h:29-34 「非 Poolable E_NOT_POOLABLE；容量满 E_POOL_FULL（不静默截断/淘汰）；池已销毁 E_POOL_GONE」 | **一致**：类型门先于容量门（先拿类型片锁读声明、释放后再取槽位），test_acquire_failure_atomicity 全绿。 | 无 |
| 11 | pool.h:36-40 「池 epoch 不符 E_POOL_EPOCH；gen 不符/已归还 E_STALE_HANDLE」 | **一致**：precheck 顺序（可达 → 非空 → epoch → rid 界内 → 槽位状态 → gen）逐条保持；test_epoch_priority_and_no_truncation 全绿。 | 无 |
| 12 | pool.h:42-43 「validate：只验不取。同上错误码。」 | **一致**：validate 不写 live/gen/空闲链，只加读锁（test_validate_no_take 全绿）。 | 无 |
| 13 | pool.h:45-46 「池销毁：之后所有操作 E_POOL_GONE（不是崩溃）」 | **一致**：destroy 返回后所有入口先查原子旗 → GONE；查询归零。并发 destroy 非幂等已登记（降级说明 4）。 | 无 |
| 14 | pool.h:48-50 in_use / capacity / epoch 查询 | **一致**：in_use 为方案 A 原子 load；capacity/epoch create 后不可变；destroyed 后都归零（test_destroy_semantics 全绿）。 | 无 |
| 15 | pool.h:31-33 「句柄形态 {pool_epoch, resource_id, gen, type}；resource_id 1-based；gen 从 1 起」 | **一致**：新槽 gen=1；release 后 gen+1 复用；退役槽永不复用（test_release_reuse_gen / test_many_cycles 全绿）。 | 无 |
| 16 | 规格第 7.3 节：**校验只有「存在 + epoch 匹配 + gen 匹配」三条**；type 是不透明标签（台账 B1 裁决 2） | **一致**：槽位片以 rid 为键；handle.type 不参与查找/校验。**反例面**：neg_pool_concurrent_type_shard（按 type 选片 = 误杀合法句柄）。 | 无（本包的关键设计约束，见第 1.3 节） |
| 17 | 规格第 14.7 节 每码有发射点；不新增码 | **一致**：未新增码；E_ARENA_FULL（insert 槽位耗尽 / declare 满）、E_POOL_FULL（acquire 槽位耗尽）、E_POOL_GONE/EPOCH/STALE/NOT_POOLABLE 发射点均在。 | 无 |
| 18 | 规格第 7.7 节 热路径内存：per-call arena，热路径无独立分配 | **一致**：锁/桶/声明表全在 create 一次取走；insert/end/lookup/transition/active_count/acquire/release/validate 零 arena 调用（test_no_alloc_hot_path 全绿）。 | 无 |
---

## 1 真问题之一：分片数与哈希

### 1.1 N = 8（2^3），两个结构同一取值

| 项 | 值 | 判据 / 理由 |
|---|---|---|
| N | **8** = 2^3 | 必须 2 的幂：分片选择用位掩码 h & 7，无除法、无取模 |
| 幂次 | LV_REG_SHARD_BITS = 3u（registry.c:87）、LV_POOL_SHARD_BITS = 3u（pool.c:90） | 结构检查：宏存在且单一取值点 |
| 目标线程数 | 4–16（8 线程时平均一片一线程；16 线程时才两线程共用） | D-025 用途是超高频协调；N 太小会退化为全局锁，N 太大则每片固定开销上涨 |
| 容量上限下的桶内存 | registry：每片桶数 = ceil(0xFFFFF/8) 向上取 2 的幂 = **0x20000**；8 片合计 0x100000 个桶 = **4 MiB**，与改造前单表**完全相同** | 计算：0xFFFFF=1,048,575；ceil/8=131,072=0x20000；×8×4 B=4 MiB（改造前 pow2(0xFFFFF)=0x100000，同样 4 MiB） |
| 小容量的空片开销 | capacity=3 → 每片 1 个桶，8 片共 32 B；capacity=800 → 每片 128 桶，共 4 KiB | 空片只多一个桶指针 + 一把锁（pthread_mutex_t 实测 8 B） |
| 锁对象 | registry 8 把；pool 8 把槽位片锁 + 8 把声明片锁（实测 sizeof(pthread_mutex_t)=8） | 常数开销：registry 64 B、pool 128 B |
| pool 声明数组 | 8 片 × 64 项 × 8 B = 4 KiB（全局仍只允许 64 条声明） | 用固定内存换「声明读路径无全局锁」 |

### 1.2 registry：按 id 哈希，同一 id 永远同一片（无跨片锁的前提）

- 分片键：sidx = lv_reg_id_hash(id) & (N-1)（FNV-1a 32 位低 3 位），函数 lv_reg_shard_of。
- **同一 id 永远落同一分片**：lv_reg_id_hash 是 id 字节串的纯函数，insert / lookup / transition / end 四个入口都先算同一个 h 再取 & 7；分片映射本身不随并发改变。因此「一个 id 的全部操作都在同一把锁下」成立 —— 这是本层无跨片锁的全部前提。
- 片内桶索引必须取**分片位之上的位**：b = (h >> 3) & (bucket_count - 1)（函数 lv_reg_bucket_of）。若桶索引再用低位，同一分片的所有 id 的低 3 位相同 → 有效桶数缩小 8 倍（退化成长链）；这是分片后容易犯的一个隐蔽错误，代码里已写注释。
- 实测分布：并发测试用的 id 形如 r<tid>-<i>（8 线程 × 100 个），FNV 低 3 位分布**恰好每片 100 个**（手工计算 + 测试通过即证）；片内 128 桶的占用在 72–79 个不同桶之间（均匀）。

### 1.3 pool：两族分片键（槽位按 rid / 声明按 type）——与派单字面的偏离及其理由

派单写「按 type（pool）哈希到 N 个分片」。落地时这一句必须拆成两个结构：

| 结构 | 查找键 | 分片键 | 理由 |
|---|---|---|---|
| 类型声明表（Poolable 三谓词） | type | type & 7 | 声明表就是 type → 三谓词的判定表；**派单的「按 type 分片」落在这里** |
| 资源槽位（gen/live/retired/空闲栈） | **resource_id** | (rid-1) & 7 | 句柄只有 rid 能定位槽位；而第 7.3 节规定 **type 不参与校验**（不透明标签），按 handle->type 选片会把伪造/损坏 type 的**合法**句柄导向错误分片 → 误报 E_STALE_HANDLE = 违反第 7.3 节 |

证据链：
1. 规格第 7.3 节「校验：句柄存在 且 epoch 匹配 且 gen 匹配 → 有效」—— 只有三条，没有 type。
2. 台账 B1 裁决 2：handle.type 是不透明标签。
3. tests/unit/test_pool.c 的 test_null_and_corrupt_robustness（原有断言，本包未改）：把句柄 type 改成 0xFFFFFFFF 后 validate/release 必须仍 LV_OK。
4. 反例：tests/negative/neg_pool_concurrent_type_shard.c —— 两片模型按 type&1 选片，伪造 type 的合法句柄被误报 E_STALE_HANDLE（样例如期失败）。

因此本包的选择是：**槽位按 rid 分片（正确性必需），声明按 type 分片（派单要求落地）**。这不是「绕开派单」，是把「按 type 哈希」从通用口号落到它唯一成立的载体上；代价 = 池多一族锁（8 把声明片锁），已计入 1.1 节。

---

## 2 真问题之二：跨分片聚合量（方案 A：原子总数）

### 2.1 三方案对比与选择

| 方案 | 做法 | 代价（逐条对派单表） | 本包取舍 |
|---|---|---|---|
| **A 原子总数** | 维护 lv_atomic_u32，每次改变聚合量的操作在同一临界区做一次原子 RMW；读 = 单条原子 load | 每次状态变更**多一条原子操作**；计数与分片状态**不是同一可见性时刻**（外部观察者可能短暂不一致）；单次调用返回值精确 | **选中**（registry 的 active、pool 的 live 都是 A） |
| B 逐片求和 | 读时遍历 N 片、逐片加锁求和 | 读 **O(N) 且要拿 N 把锁**；读到的仍是**不同时刻的快照**（先读的片可能已被改）；且 lv_reg_active_count / lv_pool_in_use 的 const 无锁签名会被改成「会拿 N 把锁」—— 并发语义**变化**（读阻塞、与 destroy/调用方锁序纠缠） | 不选 |
| C 近似值 | 只保证单调 / 不精确 | 语义弱化，必须写进契约（「active_count 可能偏小/偏大」）—— 但现有测试与审计都以「精确」为判据（如 test_reg_active_count_multiple_and_end），写弱化契约等于宣布既有判据失效 | 不选 |

**选择理由**：
1. 读路径 O(1)、无锁 —— 方案 B 恰恰把「分片解决写竞争」换成了「读变成 N 把锁」，而 active_count / in_use 是**读多写少**的量（运维/交接/审计会频繁读），把代价放到读上是反向优化。
2. 现有契约是精确值（原实现扫表；测试逐条断言），方案 C 会破坏已冻结的判据。
3. 方案 A 与「一次只持一把分片锁」天然兼容：RMW 在**同一个临界区内**完成，不需要跨片取锁（第 3 节因此可以写「无」）。

### 2.2 方案 A 的落地与正确性论证

| 位置 | 更新点 | 时机 |
|---|---|---|
| registry transition | lv_a32_sub(&r->active,1) / lv_a32_add(&r->active,1)（registry.c:540/542） | 仅当转移**跨越**「可服务态集合 {READY,RUNNING}」边界；同态内转移（READY→RUNNING）不动计数 |
| registry end | lv_a32_sub(&r->active,1)（:595） | 仅当被删除实例当前处于可服务态 |
| registry insert | 不动计数 | 新登记项初始 ST_CREATED（不可服务） |
| pool acquire | lv_a32_add(&p->live,1)（pool.c:587） | 槽位落定（live=1）后、解锁前 |
| pool release | lv_a32_sub(&p->live,1)（:622） | 校验通过后、解锁前 |
| pool destroy | 所有片清槽后 lv_a32_store(&p->live,0) | 最后一步（此前所有在途操作要么已在片锁内完成，要么在片锁内看到 destroyed 后退出） |

**正确性论证（为什么读到的值是精确的）**：
- 每个更新点都是**单条原子 RMW**，是它所对应的那次状态变更的**线性化点**；RMW 与状态写入在同一临界区内，因此同一分片的其它操作看到的顺序 = 计数顺序。
- lv_reg_active_count / lv_pool_in_use 是单条原子 load，它的返回值等于某个合法操作交错前缀上的真实计数 —— 即「该 load 线性化点上的精确值」。
- 「与分片可能短暂不一致」的准确含义：**只有当外部观察者把计数与逐片状态分两次读时**，两次读之间可能发生变更；任何**单次** API 调用都不会返回「一半旧一半新」的拼接值（方案 B 才会）。这条已写进 pool.c / registry.c 的文件头注释与 lv_reg_active_count 的函数注释。

**判据**：
- test_reg_concurrent_mixed_active_truth：8 线程并发 insert/lookup/transition/END，1600 个 id，结束后 active_count == 线程自报数 == **逐条 lookup 真值扫描数**（三者必须相等）；变异 R2（非原子 RMW）20/20 被杀。
- test_pool_concurrent_acquire_release_exact：4000 次并发 acquire 后 in_use == 4000，并发释放后 in_use == 0；变异 P3（非原子 RMW）见第 6 节诚实记录。
- neg_registry_concurrent_active_plain：非原子计数在 8×300 次并发转移后只剩 300（真值 2400）。

### 2.3 代价（必须写清）

| 代价 | 说明 |
|---|---|
| 每次状态变更多一条原子 RMW | transition 只在跨可服务态边界时付费；insert 不付费；acquire/release 每次一条 |
| 计数与分片状态非同一时刻 | 外部观察者分开读时可能短暂不一致；单次调用精确（2.2 节） |
| 不能「扫表重算」自证 | 审计重算需 N 把锁，与本层「一次一把」纪律冲突 → 若 T3/T4 需要审计重算，应新增慢路径接口（未提供，第 12 节 #3） |

---

## 3 真问题之三：锁的层级与死锁 —— 跨片双锁路径 = 无

### 3.1 规则

> **一次只持一把分片锁，禁止嵌套。** 任何需要「跨片」的操作要么逐片取放（不嵌套），要么用方案 A/C。

本包**逐条审计了全部会拿锁的路径**，结论：**没有任何路径同时持两把锁（跨片双锁路径 = 无）。**

### 3.2 全部持锁路径清单（文件:行）

| 函数 | 拿的锁 | 锁点 | 释放点 | 峰值持锁数 |
|---|---|---|---|---|
| registry lv_reg_insert | 该 id 的片锁 | :437 | :440 / :444 / :456（三条返回路径都解锁） | **1** |
| registry lv_reg_lookup | 该 id 的片锁 | :480 | :483 / :494 | **1** |
| registry lv_reg_transition | 该 id 的片锁 | :521 | :524 / :528 / :547 | **1** |
| registry lv_reg_end | 该 id 的片锁 | :573 | :576 / :582 / :600 | **1** |
| registry lv_reg_active_count | **不拿锁**（原子 load，:604） | — | — | **0** |
| registry lv_reg_create | 不拿锁（单线程构造锁对象） | — | — | **0** |
| pool lv_pool_acquire | 先 type 片锁，**释放后**再 slot 片锁 | type :553、slot :568 | type 在 :555/:559/:562 全部释放后才执行 :568；slot 在 :570/:577/:593 | **1** |
| pool lv_pool_release | 该 rid 的 slot 片锁 | :609 | :611 / :616 / :629 / :636 | **1** |
| pool lv_pool_validate | 该 rid 的 slot 片锁 | :654 | :656 / :660 | **1** |
| pool lv_pool_declare_type | 该 type 的声明片锁 | :471 | :473 / :485 / :490 / :499 | **1** |
| pool lv_pool_is_poolable | 该 type 的声明片锁 | :515 | :517 / :521 | **1** |
| pool lv_pool_destroy | 逐片 slot 锁，**取-放-取-放** | :445 | :451（循环内释放） | **1** |
| pool lv_pool_in_use / capacity / epoch | **不拿锁**（原子 load / 不可变字段） | — | — | **0** |

**关键证据（type 锁与 slot 锁不重叠）**：lv_pool_acquire 里 type 片锁的最后一条释放语句在 **:562**，而第一条 slot 片锁获取在 **:568** —— 中间隔了槽位领取（无锁 CAS），不存在「同时持有两把锁」的指令窗口。这是「两族锁」设计能保持「一次一把」的唯一关键点，已写进 pool.c 文件头。

### 3.3 为什么「无」是结构性结论，不是「没检查到」

| # | 结构性理由 |
|---:|---|
| 1 | **所有临界区都是叶子代码**：持锁区内只做内存读写与原子 CAS，不调用任何其它会拿锁的公开接口（grep 可核：持锁区内无 lv_reg_* / lv_pool_* 调用）。因此不可能出现「持 A 拿 B」。 |
| 2 | **跨片操作被设计成「不需要」**：跨片聚合量走方案 A（原子计数），不逐片求和（第 2 节）；容量供给走无锁栈（第 4 节），不逐片取锁。凡有跨片性质的操作都不拿第二把锁。 |
| 3 | **destroy 是逐片取放**：lv_pool_destroy 对 8 个片锁依次 lock/unlock（:445/:451 循环），任意时刻最多一把。 |
| 4 | **无锁、无等待的原子操作不是锁**：空闲栈 CAS 不阻塞、无优先级反转、不持有期间等待任何东西；它不在「锁层级」里，因此不产生锁序与死锁可能（代价是全局争用点，见 4.4 节）。 |

**因此**：本层不存在锁序（lock order）概念 —— 只有一把锁会被持有，也就不存在环路等待。

### 3.4 与 T1-b 的对照

T1-b 的句柄表是「单 owner 无锁 + 跨线程拒绝」；本层的 registry / pool 是**共享对象**（任何线程可调），因此必须有锁，但把锁做成「分片 + 每片一把 + 一次一把」。两者共同的上位模型是 D-025「分片所有权」：句柄表的「所有权」落在**线程**，登记表/池的「所有权」落在**分片**。

---

## 4 分片引入的第 4 个真问题：容量精确性（跨片槽位供给）

> 派单列了 3 个真问题；实现时发现分片必然带出第 4 个：**容量口径**。它不是聚合量问题，也不能靠 A/B/C 三选一解决。

### 4.1 为什么分片会破坏容量口径

- registry.h 的容量口径是「当前登记数」。tests/unit/test_registry.c 的 test_reg_capacity_full_and_slot_reuse **用公共路径钉死**：容量 3，登记 a/b/c，END b，再登记 d **必须成功**。
- FNV 实测分片：**a→片4、b→片5、c→片2、d→片3、e→片0**。b 与 d 不同片！
- 所以任何「每片各留空闲链」或「容量按片切份额」的实现，都会在这个用例上返回假 E_ARENA_FULL（b 的槽位在片 5，d 在片 3 用不到），除非允许槽位跨片流动。
- 池同理：test_capacity_full_no_eviction 释放后重取必须复用同一槽位；test_many_cycles 500 轮复用；并发测试要求 4000 次 acquire 全成功（容量恰 4000）。
- **负例③**（neg_registry_concurrent_capacity_stranded.c）把这种退化做成可执行反例：两片各 4 槽、8 个 id 全落一片 → 全局在册 4 < 容量 8，却有 4 次 E_ARENA_FULL。

### 4.2 解法：跨片无锁空闲栈 + 单调新槽游标

槽位三态（任一时刻恰好一种）：

    在册(live)  |  空闲栈(跨片共享，无锁)  |  尚未发放(fresh，单调游标)

- 取槽（lv_reg_slot_alloc registry.c:243 / lv_pool_slot_alloc pool.c:228）：
  1. 先弹**空闲栈**（复用任意分片归还的槽）；
  2. 栈空则用 CAS 领**新槽**（fresh 游标 0..capacity）；
  3. 再弹一次空闲栈（关闭「弹栈空 → 别人 END 归还 → 读游标已满 → 误报满」的窗口）。
- 归还（END / release）：在**持有该槽位所在分片锁**时压回空闲栈（lv_reg_slot_push registry.c:221、lv_pool_slot_push pool.c:210）。摘下与压栈之间槽位对任何查找都不可见，故「锁内摘下 → 无锁栈 → 另一分片锁内复用」没有双写窗口。
- 栈头是一个 64 位打包值：低 32 位 = 槽索引+1（0=空栈），高 32 位 = 每次 push/pop 递增的 ABA 标签；用 lv_a64_cas 单点交换。槽位的 next 字段改成 lv_atomic_u32（在册时作桶链链接、空闲时作栈链接，两种用途不会同时可见）。

### 4.3 精确性论证（为什么「全满」判定是精确的，不是概率）

- 不变式：capacity = live + stack_size + (capacity - fresh)（三态划分）。
- 取槽失败的条件：空闲栈空 **且** fresh 已达 capacity **且** 再弹一次仍空。
- 若第三次弹栈在时刻 t 观察到栈空，则 fresh 已满（单调，之前读到过 capacity 就不会回落）→ 在 t 时刻每个槽位要么在册、要么已被某个并发在途 insert/acquire 领取（弹栈成功 = 该调用已预留槽位）。因此失败可线性化到 t：**此刻容量确实没有可分配的槽位**，E_ARENA_FULL / E_POOL_FULL 正确。
- 反过来：只要有空槽，三次尝试中必有一次拿到（栈或游标），不会假满。
- 判据：test_reg_concurrent_insert_exact_total（容量恰 800：800 成功、0 失败、第 801 条 E_ARENA_FULL、END 后新 id 跨片复用成功）；test_pool_concurrent_acquire_release_exact（容量恰 4000：4000 成功、第 4001 条 E_POOL_FULL、并发释放后重取满 4000）。

### 4.4 代价与备选

| 方案 | 代价 | 本包 |
|---|---|---|
| 跨片无锁栈 + fresh 游标（选中） | insert/end、acquire/release 各多一条全局 CAS；高争用下该 CAS 是全局竞争点（但不阻塞、无锁序）。 | **选中**：容量精确 + 无锁层级 |
| 每片各留空闲链 | 无跨片 CAS；但会**假满**（负例③）—— 违反 registry.h 容量口径 | 不选 |
| 容量按片切份额 | 同上假满，且池的 rid 序列会被打散（test_acquire_fields 要求跨 type 的 rid 连续 1,2,3,4） | 不选 |
| 全局互斥量保护空闲链 | 容量精确，但把全局锁放回热路径 —— D-025 明确反对，且会与本层「一次一把分片锁」的审计目标混淆（全局锁 + 分片锁 = 两把） | 不选 |
---

## 5 并发测试明细（tests/unit/test_registry.c 1658 checks / test_pool.c 26615 checks）

| # | 测试函数（文件:行） | 规模 | 精确断言（不是「接近」） | 对应派单判据 |
|---:|---|---|---|---|
| 1 | test_reg_concurrent_insert_exact_total（test_registry.c:1274） | 8 线程 × 100 个不同 id，容量恰 800 | 每线程 100 成功、**总计 800**（不多不少）；失败 0；800 个 id **逐条可查**；第 801 条 E_ARENA_FULL；END 一个后新 id（不同片）登记成功、再一条又满 | 并发测试 1 |
| 2 | test_reg_concurrent_same_id_exactly_one_winner（:1384） | 25 轮 × 8 线程抢登记同一 id（每线程不同 type） | **每轮恰好 1 个 LV_OK / 7 个 E_TYPE_MISMATCH / 0 个其它错误**；赢家 type 被保留（输家不覆盖）；active_count=0 | 并发测试 2 |
| 3 | test_reg_concurrent_mixed_active_truth（:1573） | 8 线程 × 200 个 id（1600）并发 insert/lookup/transition/END 混合；四种轨迹（DRAINED / RUNNING / READY 一半 END / FAILED） | 线程自报可服务数 = 75/线程（共 600）；**active_count == 600 == 逐条 lookup 真值扫描**；中间每条 id 的 lookup 状态与期望逐条一致；1600 条中 1400 条在册、200 条已 END 后 E_STALE_HANDLE | 并发测试 3 |
| 4 | test_pool_concurrent_acquire_release_exact（test_pool.c:1010） | 8 线程 × 500 次 acquire（4000，容量恰 4000）；并发 validate；并发 release；再顺序取满 | **4000 次全部成功**；resource_id 恰为 1..4000 各一次（无 double issue / 越界 / 漏发）；in_use=4000；并发释放后 **in_use=0**；顺序重取 4000 全成功、第 4001 次 E_POOL_FULL | 并发测试 4 |
| 5 | test_pool_concurrent_declare_exact_capacity（:1157） | 8 线程 × 8 个类型并发 declare（共 64），每类型再同值声明 ×2、异值声明 ×1 | **64 条恰好成功**（不是「最多 64」）；0 失败；64 个 type 都 LEGAL；第 65 条 E_ARENA_FULL 且 UNDECIDABLE；64 个类型各取一个资源、in_use=64 | 声明表并发（额外覆盖） |

**反脆弱纪律**（沿用 test_sync.c / test_handle.c）：每个等待（gate_wait）都有迭代上限（2e8），实现坏掉时报 FAIL 不挂死；测试自身无数据竞争（工作线程只写自己的 arg 字段、跨线程计数走 lv_atomic_u32、线程在 join 后读）；registry / pool 只在主线程 create，工作线程只调 API。

**计数变化**：test_registry 1348 → **1658** checks（+310）；test_pool 14443 → **26615** checks（+12172，其中并发 4000 取 / 验 / 还各 4000 条 CHECK_OK + 精确 id 断言）。隔离运行：registry 159 ms、pool 168 ms（含进程启动）。

---

## 6 变异测试（判别力证据，8 组：M0 对照 + 7 个单点变异）

方法：对 src/kernel/registry.c / src/kernel/pool.c 副本施加**单点**变异 → 与对应单测（tests/unit/test_registry.c / test_pool.c）或目标负例隔离编译 → 运行取 exit。M0 = 原样复制（对照组，证明变异管线不误杀）。临时产物在 %TEMP%/t2-mut，不入仓。

| 变异 | 内容 | 单测被杀次数 | 目标负例（实现退化时负例应 exit 0 = 被检出） |
|---|---|---|---|
| **M0 对照** | 原样复制 | registry **5/5 绿**；pool **5/5 绿** | ——（证明管线不误杀） |
| **R1** | insert 去掉分片锁（查重与登记不再互斥） | **5/5 红** | neg_registry_concurrent_dup_lost_update **4/5 检出**（1 次未撞出） |
| **R2** | active 计数改成非原子 load+store（方案 A 退化） | **20/20 红** | neg_registry_concurrent_active_plain **17/20 检出** |
| **R3** | 不再复用空闲槽（弹栈结果丢弃，fresh 只进不出） | **10/10 红** | neg_registry_concurrent_capacity_stranded **10/10 检出** |
| **P1** | fresh 游标 CAS 改成非原子 load+store（槽位 double issue） | **10/20 红** | neg_pool_concurrent_double_issue **12/20 检出** |
| **P2** | release 不再递增 gen（ABA 防护失效） | **5/5 红**（既有 ABA 用例确定性命中） | ——（既有单测即判据） |
| **P3** | live 计数改成非原子 load+store | **6/20 红** | neg_pool_concurrent_double_issue **5/20 检出** |
| **P4** | 把 handle.type 加进槽位校验（type 变成有效性谓词） | **10/10 红** | neg_pool_concurrent_type_shard **10/10 检出** |

**诚实记录（本包自身的证伪式自检）**：
1. **R2 首版只 4/5 被杀**（混合测试 48 id/线程时「进入可服务态」只有 144 次，非原子 RMW 的窗口太窄）。据此把 MIX_PER_THREAD 从 48 提到 **200**（600 次进入可服务态），R2 随后 **20/20 被杀**。这不是「补测试凑绿」，是变异测试逼出来的判别力缺口（与 report-T1b 第 3 节记录 M2 首版 1/3 存活同法）。
2. **P1 / P3 单次运行判别率只有 30–60%**：它们的写入窗口是「load → store」两条指令，且 acquire 路径上的空闲栈/fresh CAS 天然把 8 个线程错开（缓存行乒乓给了额外串行化）。把池并发测试从 400 提到 **4000** 次后 P1 从 0/10 升到 10/20，P3 仍在 6/20 附近徘徊。**结论：这两条退化在单次运行里可能逃逸，重复多轮必杀；这是负例判别力的边界（登记为已知限制），不是实现缺陷**。registry 侧同类变异 R2 能被 20/20 杀死，是因为 600 次 RMW 的暴露足够。
3. R3 首版变异**编译失败**（删掉两处 pop 调用后 lv_reg_slot_pop 变成未使用静态函数 → -Wunused-function + -Werror）。改成「弹栈结果丢弃」后编译通过 —— 变异体也必须过 -Werror，否则测的不是行为。

---

## 7 负例（必须失败样例）明细

> 约定（与项目 tests/negative 一致）：**exit 1 = 对照组成立且变异体展示违规**（样例如期失败，make 判 OK）；**exit 0 = 任一组不如期**（实现退化或样例失去判别力，make 判红）。

| 文件 | 被禁止的实现 | 对照组（真库必须满足） | 变异体（必须展示的违规） | 实测 |
|---|---|---|---|---|
| neg_registry_concurrent_dup_lost_update.c | 查重与登记分处两段临界区 | 8 线程抢同一 id，5 轮每轮 **1 OK / 7 E_TYPE_MISMATCH** | 先查重（都空）→ barrier → 各自登记：同一 id **8 条登记项**（身份分裂） | 真实现 3/3 exit 1；R1 变异体 4/5 检出 |
| neg_registry_concurrent_active_plain.c | 聚合量用普通整数读改写 | 8×300 并发 insert→LOADING→READY，active_count **精确 2400** | 读在临界区外、写只加锁：300 轮后计数 **300**（丢 2100） | 真实现 3/3 exit 1；R2 变异体 17/20 检出 |
| neg_registry_concurrent_capacity_stranded.c | 容量按分片切份额 / 每片各留空闲链 | 容量 8，并发 登记→END→再登记（新 id），三波 **8/8/8 全成功** | 两片各 4 槽、8 个 id 全落一片：全局在册 4 < 8 却 **4 次 E_ARENA_FULL** | 真实现 3/3 exit 1；R3 变异体 10/10 检出 |
| neg_pool_concurrent_double_issue.c | 槽位领取用非原子读改写 | 容量 4000，8×500 acquire：**4000 成功、rid 恰 1..4000 各一次、in_use=4000** | 读在临界区外、写只加锁：4000 次 acquire 只得 **500 个**不同 rid（重复 3500） | 真实现 3/3 exit 1；P1 12/20、P3 5/20 检出 |
| neg_pool_concurrent_type_shard.c | 按 handle.type 选分片（type 变成有效性谓词） | acquire type=6 → 伪造 type=0xFFFFFFFF → validate/release **都 LV_OK**、旧句柄后 E_STALE_HANDLE、in_use=0 | 两片按 type&1 选片：伪造 type 的**合法**句柄被误报 E_STALE_HANDLE | 真实现 3/3 exit 1；P4 变异体 10/10 检出 |

**为什么负例写成「对照组 + 变异体」**（与项目其它包同口径）：只写恒假断言会永远绿；两段结构使它在对应实现退化时**对照组转红（exit 0）**，于是 make negative 真能抓到实现退化。这就是第 6 节用变异体实测「检出率」的原因。

---

## 8 本设计会破坏的三种情况（详述）

### ① 聚合量从「可重算视图」变成「独立维护的状态」

- **触发**：任何绕过 lv_reg_transition / end / insert（或 lv_pool_acquire / release）直接改槽位的代码 —— 未来的批量迁移、恢复重放、调试工具、或「为性能顺手改字段」的优化；以及把 active_count / in_use 与逐片状态分两次读取、期望得到「同一时刻快照」的外部观察者。
- **后果**：前者让计数漂移（槽位在册但计数少/多），且**无法用扫表自证**（扫表要 N 把锁，与「一次一把」纪律冲突，本层不提供慢路径）；后者看到的是两个线性化点之间的值（单次调用本身精确，但两个调用之间没有原子性）。
- **判据**：lv_reg_transition 的 3 处、lv_pool_acquire / release 各 1 处是**唯一**更新点（grep 可核）；neg_registry_concurrent_active_plain 展示非原子维护的后果；test_reg_concurrent_mixed_active_truth 用「真值扫描 == active_count」把漂移变成可判定的失败。
- **补救**：把「槽位写必须经过公开入口」写成 T3/T4 的层间纪律（第 9 节）；若需要审计重算，新增「逐片加锁求和」的慢路径接口（本包不发明，第 12 节 #3）。

### ② 读接口从无锁变成要拿分片锁

- **触发**：任何对 lv_reg_lookup / lv_pool_validate / lv_pool_is_poolable 的调用（无论单线程还是多线程）；尤其是「在持有某个锁的路径里回调这些读接口」的新代码。
- **后果**：(a) **读不再无等待**：读者会被同分片的写者阻塞（这是保证「不读到正在初始化的槽位」的必要成本）；(b) **新增重入禁令**：sync.h 的 lv_mutex 是 pthread 默认互斥量（非递归），若调用方持有同一分片锁时再调本层读接口 → **自死锁**（本层内部没有回调，但 T3/T4 的宿主 / 日志 / handover 可能有）；(c) const 参数不再意味着「无同步」—— 代码里用 (lv_registry *) / (lv_pool *) 拿锁，头注释未写这一点。
- **判据**：锁点清单 3.2 节；sync.c 的 lv_mutex_lock 注释「非递归锁，重复 lock 会死锁」；pool.c 文件头对「两族锁不嵌套」的说明。
### ③ 槽位跨片即时复用

- **触发**：任何跨 API 保存槽位身份（指针或索引）的代码；以及「validate 成功后假设资源仍可用」的调用方；以及 destroy 与在途操作并发。
- **后果**：(a) END / release 在同一临界区内把槽位压回**全局**空闲栈，任意分片的下一次 insert / acquire 可立刻复用它 —— 保存的槽位指针会 UAF（本层不暴露槽位指针，但内部/未来优化容易引入）；(b) validate → release 之间是 TOCTOU（旧实现也有，但分片后「槽位可能被另一个分片复用」这一形态是新出现的）；(c) destroy 必须逐片锁清槽，destroy 与在途操作并发时，在途调用可能返回落在 destroy 线性化点之前的旧语义码（本包只保证 **destroy 返回后**一律 GONE）。
- **判据**：lv_reg_end 的 push 位置（:600 前）、lv_pool_release 的 push（:629）、lv_pool_destroy（:424-457）；test_pool_concurrent_acquire_release_exact 的「并发释放 → in_use=0 → 顺序重取满 4000」证明复用是即时的。
- **补救**：不暴露槽位身份（本层已做）；句柄有效性只用 gen（已做，test_many_cycles 500 轮 ABA 钉住）；destroy 与在途操作不并发（调用方义务，与 arena 寿命同源）。

---

## 9 对 T3 / T4 的约束

> T1-b 已示范「把假设写成对下游的约束」；本包沿用并固定。

| 批次 | 约束 | 理由 / 违反后果 |
|---|---|---|
| **T3（日志每写入者 / 桥引用计数原子 / host 状态原子）** | ① 不得在持有本层分片锁的路径内调用本层接口；本层不提供「持锁回调」（非递归锁会自死锁）。 | 锁层级第 3 节；同步原语无递归。 |
| | ② 日志 / 恢复若要记录「登记 / 池变更」，必须在**释放**分片锁之后写日志（不得把 I/O 放进临界区）。 | 本层临界区是叶子代码；日志写盘会让分片锁持有时间不可控。 |
| | ③ 不得把 lv_reg_active_count / lv_pool_in_use 与其它全局量拼成「快照」—— 不同对象之间没有跨对象原子性。 | 方案 A 的语义边界 2.2 节。 |
| | ④ 原子操作统一走 sync.h；T3 的 refcount / host 状态原子与方案 A 的计数同源，不得混用裸 ++。 | D-025；neg_registry_concurrent_active_plain 是反例面。 |
| | ⑤ registry / pool 的槽 / 桶 / 声明表在 create 时**一次分配，不支持 grow**；T3 需要「运行期增加资源」必须新建对象（新 arena / 新表），不得改本层结构。 | 第 7.7 节热路径零分配；create 一次性取内存。 |
| **T4（handover 互斥 + 并发不变量重述）** | ① handover 锁与本层分片锁**不得嵌套**：合法顺序是「取 handover 锁 → 做快照 / 决策 → 释放 → 再调 registry / pool」；反向（持分片锁调 handover）不存在，也不得引入。 | 两套锁属于不同层；嵌套会形成锁序，且 handover 等待可能很长。 |
| | ② I-D / I-E / I-G 的「时刻」必须由 handover 自己的 **fence** 定义；active_count / in_use 只是瞬时聚合值，**不能当 fence 用**（它们是线性化点上的精确值，但不是跨对象快照）。 | concurrency-model.md 第 4 节「时刻要指明时间线」。 |
| | ③ 本层对象（registry / pool）是**跨线程共享**的，与 T1-b 句柄表（单 owner）不同：任何线程可调，**不需要**所有权迁移 / rebind；但锁与槽驻留 arena，**arena 回收前必须无在途调用**。 | 锁从 arena 分配且无 destroy（sync.h 寿命纪律）。 |
| | ④ 压力测试可复用本包的 8 线程门控骨架（gate_wait + 原子计数 + join 后断言）；但 E_ARENA_FULL / E_POOL_FULL 的「精确」包含并发在途 insert / acquire 的占用 —— **最后一个槽位只有一个线程能拿到**，测试不得假设「全局还剩一个槽位就必然成功」。 | 4.3 节的精确性论证；否则测试会偶发假红。 |
| | ⑤ T4 若需要「登记表 / 池的全局快照」，必须新增慢路径接口（逐片加锁求和），**不得**在本层内部用方案 B 替换方案 A（会改变读语义并引入 N 把锁）。 | 2.1 节；第 12 节 #3。 |
| **通用** | 不得在持有本层锁时调用任何可能阻塞的接口（I/O、日志、回调、其它锁）。本层临界区只做内存与原子操作。 | 3.3 节结构性理由 1。 |

---

## 10 残余竞态与边界（诚实登记）

| # | 项 | 说明 / 边界 |
|---:|---|---|
| 1 | 空闲栈 ABA 标签 32 位回绕 | 2^32 次 push/pop 后标签回绕，只降低「同一槽位离开又回到栈顶」的防护强度，不破坏正确性（栈上槽位在册时不可达）。无 128 位 CAS 接口（sync.h 冻结）。 |
| 2 | lv_reg_active_count 与分片状态的可见性 | 单条原子 load 精确；与逐片状态分开读时可能短暂不一致（方案 A 固有，2.3 节）。 |
| 3 | 读接口拿锁 | lookup / validate / is_poolable 会被同分片写者阻塞；且非递归锁 → 持锁回调会死锁（第 8 节②）。 |
| 4 | destroy 与在途操作 | 原子旗 + 片锁内二次检查；destroy 返回后一律 GONE；**并发两次 destroy 不是幂等**（调用方错误）。 |
| 5 | arena 寿命 | 锁与槽都在 create 时从 arena 取；arena reset/destroy 前必须无在途调用（T1-a 已登记的寿命纪律，本层不新增校验）。 |
| 6 | registry 槽数组不 memset | fresh 槽在被领取前不可达（不在桶链、不在空闲栈），故不读未初始化内存；test_reg_capacity_ceiling_boundary 的 96 MiB arena 用例保持全绿。 |
| 7 | pool 槽数组 memset | capacity 上限时 create 写 16 MiB（改造前同成本）；这是「伪造句柄不能撞上垃圾」的载体（第 7.3 节 / I2）。 |
| 8 | 分片常量耦合 | N=8 / SHARD_BITS=3 是各 .c 内部宏；桶索引用 (h >> SHARD_BITS)，改 N 必须同时改位移与池槽位片（编译器不跨文件校验）。 |
| 9 | 全局空闲栈争用 | insert/end、acquire/release 各一条全局 CAS；高争用下是竞争点（不阻塞、无锁序）。优化方向：每片本地缓存 + 全局兜底（未做，第 12 节 #5）。 |
| 10 | 无确定性调度注入 | 并发窗口靠压力 / barrier 复现；concurrency-model.md 第 5 节的「受控调度」未建。 |
| 11 | 未测 destroy 并发压力 | 语义论证 + 原子旗 / 二次检查 + 单测，但无专门交错测试（未完成 5）。 |

---

## 11 平台与工具链

| 项 | 实测 | 证据 |
|---|---|---|
| 编译器 | cc.exe (Rev5, Built by MSYS2 project) 16.1.0（mingw-w64） | cc --version |
| 线程 | pthread（winpthreads），-D_POSIX_C_SOURCE=200809L 由 Makefile 提供 | 并发测试全绿（8 线程 × 多组） |
| 锁对象大小 | sizeof(pthread_mutex_t) = 8、sizeof(pthread_rwlock_t) = 8（本机） | 探针程序输出；对齐闭集 {1,2,4,8,16} 由 sync.c 静态断言保证 |
| 槽位布局 | sizeof(lv_reg_slot)=76（静态断言 registry.c:107）、sizeof(lv_pool_slot)=16（pool.c:104） | 编译期证；布局变化会响亮失败 |
| 原子载体 | lv_atomic_u64 / u32（sync.h），实现为 __atomic_*（sync.c） | 本层只用 lv_a64_* / lv_a32_*，无直接 __atomic 调用 |
| 构建锁 | mingw32-make lock-check 前后均 [lock] free；全量运行期间无并发 clean | A / B 前后复查 |
| 判定工具 | 无 TSan / ASan（本机没有）；替代 = 压力 + 精确断言 + 8 组变异 + 5 负例 | 第 5–7 节 |
| 全量耗时 | 134 s（B）；隔离单测 registry 159 ms / pool 168 ms | 时间戳与 Stopwatch |

---

## 12 给协调者的接口/登记待办（不在本包写区）

| # | 事项 | 位置 | 为什么必须由协调者做 |
|---:|---|---|---|
| 1 | 补 registry.h / pool.h / lv_mps.h 的**并发契约**：哪些函数可多线程调用；lv_reg_lookup / lv_pool_validate 内部会拿分片锁（读可被写阻塞）；lv_pool_destroy 与在途操作的边界；本层锁非递归、禁止持锁回调 | 三个头文件的函数注释 | 共享写区 / 冻结头 |
| 2 | 更新 audit/error-code-registry.md：E_ARENA_FULL / E_POOL_FULL 的发射点描述加上「分片路径（全局槽位供给耗尽）」；E_POOL_GONE 的 destroy 语义注明「destroy 返回后」 | audit 共享写区 | audit 共享写区 |
| 3 | 若 T4 需要「登记表 / 池的原子快照」或「审计可重算的 active_count」，需要新接口（慢路径：逐片加锁求和）—— 本包不发明 | registry.h / pool.h | 接口变更流程 + ADR |
| 4 | 允许新增 src/kernel/shard.c（或内部头）以收敛 registry.c / pool.c 里重复的无锁栈 + 分片辅助（现约 100 行 × 2 份） | src/kernel/ | 本包可写文件清单不含新文件；任何 src/**/*.h 不可改 |
| 5 | 若吞吐目标要求消除「全局空闲栈」竞争点：需批准「每片本地空闲缓存 + 全局兜底」改造（容量精确性不变，但要处理缓存漂移 / 回收） | registry.c / pool.c / 报告 | 架构决定（D-025 代价裁决） |
| 6 | 复核 T2 出口判据：audit/concurrency-model.md 第 6 节的 T2 出口「多线程注册无丢失，分片锁可测」可标记为已达成（证据第 5/6/7 节）；判据计数与 final-acceptance.md 相应行更新 | audit 共享写区 | audit 共享写区 |
| 7 | 在 audit/collab-ledger.md 记录本包与「容量口径 = 第 4 个真问题」的结论 | audit 共享写区（只追加） | 台账只追加纪律 |

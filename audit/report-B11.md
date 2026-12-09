# report-B11 · 补最后两项登记偏离（A 真实文件系统 IO 绑定 / B G80 槽位表）

> 本包收口总验收的两项登记偏离：
> **A** 磁盘 IO 绑定未实现（lv_store_io 只有内存实现；真实文件系统是缺失的一层）；
> **B** G80 交接×宿主无绑定（handover 只表达服务权，不绑定宿主槽位；「能被交接」靠调用方分发门）。
> 论域版本：DOMAIN-1（audit/domain-registry.md）。规格：LV-MPS-ENG-SPEC-001@v1.2。

| 字段 | 值 |
|---|---|
| **package** | **B11：A 真实文件系统 IO 绑定 + B G80 槽位表（交接×宿主的内核强制点）**。<br>**A**：新增 src/kernel/store_fs.c（lv_store_io 的真实文件系统实现：名字可逆编码 + 临时文件 + Windows 原子替换 + 前缀枚举 + 故障注入），新增 1 个单测 + 3 个负例；**在真实磁盘上重跑 I-S1/I-S3/I-S4 判据**（append/archive/锚点链/快照/实例/缓存重建校验）。<br>**B**：新增 src/meta/slots.h（新公共头，待协调者审）+ src/meta/slots.c（槽位表：一槽一绑定、fence 单 CAS 换绑、call 校验绑定、abort 恢复绑定、并发安全），新增 1 个单测 + 3 个负例；**把 G80 从「调用方义务」升级为「内核强制」**（见 §3.4，含精确边界）。<br>两批均做判别力验证：12 组单点变异全部检出（§5）。 |
| **论域版本** | **DOMAIN-1**（绑定 LV-MPS-ENG-SPEC-001@v1.2）。未新增论域内类型/枚举/错误码：槽位表是 src/meta 的新对象（用既有 lv_ho / lv_* 原语），文件系统绑定只是 lv_store_io 的另一个实现；错误码全部来自 §14.7 闭集（发射点见 §6）。 |
| **可写文件** | 1. src/kernel/store_fs.c（新建，34007 B / 800 行，公开面声明在文件头，测试以 extern 引用 —— B1 先例）<br>2. src/meta/slots.h（新建公共头，12160 B / 97 行，**待审**）<br>3. src/meta/slots.c（新建，25018 B / 567 行）<br>4. tests/unit/test_store_fs.c（新建，54117 B / 1280 行，**349 checks**）<br>5. tests/unit/test_slots.c（新建，68849 B / 1803 行，**1452 checks**）<br>6. tests/negative/neg_storefs_nonatomic_write.c（新建，8816 B / 226 行）<br>7. tests/negative/neg_storefs_read_contract.c（新建，7726 B / 213 行）<br>8. tests/negative/neg_storefs_list_prefix.c（新建，9750 B / 262 行）<br>9. tests/negative/neg_slots_two_bindings.c（新建，5779 B / 163 行）<br>10. tests/negative/neg_slots_noncurrent_call.c（新建，6997 B / 184 行）<br>11. tests/negative/neg_slots_fence_split_abort.c（新建，10069 B / 277 行）<br>12. audit/report-B11.md（本文件）<br>共享文件 Makefile / scripts/ / src/lv_mps.h / src/kernel/sync.h / 其它既有 src/**/*.h **零改动**（make 的 wildcard 自动收编 src/*/*.c；sh scripts/check-ownership.sh -> 「未发现共享文件越界（改动 12 个文件；含本报告）」）。 |
| **命令** | 按实际执行顺序（PowerShell + MSYS2 mingw-w64；工作目录 C:\Users\xingg\Desktop\lv-MPS）：<br>**1 构建前置**：mingw32-make lock-check -> [lock] free（构建前后各一次）。<br>**2 官方入口**：mingw32-make clean test -> **exit 0**，日志 %TEMP%/b11-full-test-final.log（773 行，末行 [all tests passed]）；计数 unit 24 / negative 234 / adversarial 48；OK: failed as expected 行 234、FAIL: unexpectedly passed 行 0、BUG FOUND 行 0；本包两个单测 unit test_slots: 1452 checks, 0 failed、unit test_store_fs: 349 checks, 0 failed；6 个新负例全部 OK: failed as expected。<br>**3 隔离直跑 / 抗抖动**：build/test_slots.exe x5 -> 1452/1452/1452/1452/1452 checks, 0 failed（exit 0 x5）；build/test_store_fs.exe x5 -> 349 checks, 0 failed（exit 0 x5）；6 个新负例各 x3 -> **exit 1,1,1**。日志 %TEMP%/b11-flaky.log。<br>**4 Windows 替换原语实测**（私有探针，不入仓）：%TEMP%/b11-probes-final.log（原文见 §1.3）。<br>**5 变异测试**（私有目录 %TEMP%/b11-mut3/，仓库源码未改）：对 store_fs.c 5 个单点变异、slots.c 7 个单点变异，逐个编译成变异体并跑「配对负例 + 对照负例 + 单测」；基线（未变异）两者单测 exit 0。结果 %TEMP%/b11-mut3/result.txt：**12/12 DETECTED**（§5）。<br>**6 结构检查**：nm -u build/meta/slots.o、nm -u build/kernel/store_fs.o（§4.6 / §1.5 原文）；sh scripts/check-ownership.sh；sh scripts/check-ascii.sh -> OK ascii。 |
| **退出码** | **0**（最后一条命令 = mingw32-make clean test，exit 0；步骤 3 的负例 exit 1 属设计预期；变异步骤的「单测变红」是判据成立）。 |
| **产物证据** | **构建产物（2026-12-10 采集）**：<br>build/liblvmps.a \| 1112578 B \| 04:56:23 \| sha256 573913E06DC23DC9211A66119E9C5E54D82F30E122B5FC86F841BB4096FAE58F<br>build/test_slots.exe \| 629406 B \| 04:56:50 \| sha256 0DBA30EBEE3BAE1ECBBBACBA90E996AC217B27A4B24F74E4EE2714FFA132393D<br>build/test_store_fs.exe \| 645192 B \| 04:56:54 \| sha256 759ED9AFBA9889E3D159F64A67352518E4F4D9155E4E516D544006439F219367<br>6 个负例 exe 的字节数与 sha256 见 §5.3。<br>**nm 证据（零 malloc / 依赖边界）**：<br>nm -u build/meta/slots.o = lv_a64_cas lv_a64_init lv_a64_load lv_arena_alloc lv_ho_abort lv_ho_begin lv_ho_enter lv_ho_fence lv_ho_leave lv_ho_phase_of lv_mutex_create lv_mutex_lock lv_mutex_unlock lv_rwlock_create lv_rwlock_rdlock lv_rwlock_unlock lv_rwlock_wrlock memcpy memset strcmp strlen（**无 malloc 族**；对 handover 的调用 = 本层的设计输入，见 §3.5 锁序）。<br>nm -u build/kernel/store_fs.o = __imp__commit __imp__errno __imp__fileno __imp__fullpath __imp__getpid __imp__mkdir __imp_CloseHandle __imp_CreateFileA __imp_GetFileSizeEx __imp_GetLastError __imp_MoveFileExA __imp_ReadFile __imp_ReplaceFileA __mingw_snprintf closedir fclose fflush fopen fwrite lv_arena_alloc memcpy memset opendir readdir remove stat64i32 strcmp strlen strncmp strrchr（**无 malloc 族**；原子替换原语 = ReplaceFileA + MoveFileExA）。<br>**探针原文**：%TEMP%/b11-probes-final.log。**变异结果原文**：%TEMP%/b11-mut3/result.txt。 |
| **不变量覆盖** | **I-S1（真实磁盘）**：一个提交 = 一个对象（segments/<段名>/<8 位序号>）；归档只写新段首提交，旧段对象字节前后逐字节相等（单测 test_store_roundtrip 在真实目录上重放）；写失败三阶段（写前/提交前/崩溃残留）目标对象保持旧值，「要么旧要么新」（test_write_failure_atomicity）；**已打开的读者句柄**在替换后仍读到完整旧对象（test_replace_preserves_open_handles，确定性）；并发读者只读到完整旧/新内容（test_atomic_replace_under_concurrent_reads）；负例 neg_storefs_nonatomic_write（对照组 + 截断写变异体）。<br>**I-S3（真实磁盘）**：归档产生锚点提交、Continues-From: repo#ID 逐字合法、重开沿链回溯到根（test_store_roundtrip）；撕裂尾部被整体丢弃、同一 seq 可重试。<br>**I-S4（真实磁盘）**：snapshot_put_layers / instance_put / cache_build / cache_verify 在真实目录上跑通，verify 判逐字节等价（first_diff=SIZE_MAX）；缓存构建半途失败后 verify 判「缺缓存」E_STALE_HANDLE，重试后通过。<br>**§9.3 原子文件替换**：算法 = 临时文件 + ReplaceFileA（存在时）/MoveFileExA（新建时）；Windows 三种原语的实测差异见 §1.3；失败注入 stage 1/2/4 目标保持旧值，stage 3「结果未知」如实上抛。<br>**I-D（槽位绑定面）**：slots.h 的 5 条判据逐条落地（§3.2）；单测覆盖逐相位服务面、fence 单赢家、abort 恢复、并发分发、fence 观察者只看到 role 1/2（120 轮 x 3 读者）、call 与 fence 竞争下旧/新回调零重叠、4 槽 bind/call/unbind churn；负例 neg_slots_* 三条。<br>**G80**：见 §3.4 与 §3.6；负例 neg_slots_noncurrent_call 把 G80 原症状（FENCED 两侧都成功）做成变异体。 |
| **违规样例** | **6 个必须失败样例，官方套件全部 OK: failed as expected，隔离直跑各 x3 exit 1**；每个都是「对照组 + 变异体」两段结构：<br>1. neg_storefs_nonatomic_write.c —— 非原子写（对照组：stage 1/2/4 失败后旧值逐字节不变；变异体：截断后写一半留下 torn 文件）。<br>2. neg_storefs_read_contract.c —— 缺失当空对象 / 容量不足静默截断（对照组：E_STALE_HANDLE + len 0 / E_ARENA_FULL + 所需长度；变异体：朴素 read 两条都违反）。<br>3. neg_storefs_list_prefix.c —— 不按前缀枚举 / 临时文件当对象（对照组：前缀、长度、回调中止码、.lvtmp 不可见；变异体：朴素 list 全泄漏）。<br>4. neg_slots_two_bindings.c —— 一槽两绑定（对照组：二次 bind E_NOT_READY、绑定数恒 1、非当前者被拒；变异体：两个 bound 标志 + 两 call 都成功）。<br>5. neg_slots_noncurrent_call.c —— FENCED 下两侧都 call 成功（G80 原症状；对照组逐相位只有当前绑定者能接 call；变异体：只看「有服务者」不看绑定的朴素门）。<br>6. neg_slots_fence_split_abort.c —— 两步换绑（0 绑定窗口）/ abort 不恢复（对照组：12 轮 x 3 读者只观察 role 1/2、abort 后绑定恢复且旧实例服务；变异体：两步状态 + 不恢复 abort）。 |
| **未完成** | 见 §9（并发读/写可得性边界、无目录 fsync、无删除/GC、路径长度上限、单写者假设、>16 线程未测、无 TSan/ASan、非密码学哈希等）。 |
| **降级说明** | 见 §1.2/§1.4/§1.5（文件系统绑定）与 §3.7（槽位表）：名字可逆编码、Windows 原子替换的可得性边界、lv_slots_handover 逃逸口、交接中不允许解绑、call 准入记账等设计选择的理由与代价。 |

---

## 0 接口注释 ↔ 规格原文逐条核对（硬纪律 4）

### 0.1 任务 A：store_internal.h 的 lv_store_io 契约 ↔ 规格原文

| # | 接口注释 / 派单口径（文件:行） | 规格原文（节） | 核对结论 | 处置 |
|---:|---|---|---|---|
| 1 | store_internal.h 头：本层是**逻辑层**，所有持久化经 read/write/list；真实文件系统绑定是该 IO 的一个实现 | §10 无 IO 抽象条款（§10 是存储语义；物理实现未规定） | **规格未规定，工程决定**（B10 已登记；本包把该实现补上） | 一致，无偏离；B10 报告 §F 的「一行绑定」在本包兑现 |
| 2 | read：存在 -> 长度；buf==NULL/cap==0 -> 只回长度；cap<长度 -> E_ARENA_FULL 且 *out_len 给所需；不存在 -> E_STALE_HANDLE + 0；失败不修改对象 | §9.3 非原子文件写入可能写一半（读取侧反面）；§10.7 不完整条目整体丢弃 | **一致**（逐条实现，单测 test_read_contract） | 无 |
| 3 | write：成功 = 内容恰好 buf；失败 = 内容可能是 buf 的任意前缀，不得「中间被改写/与 buf 无关」；len==0 = 空对象；无删除原语；同名整体替换 | §9.3「原子文件替换：要么旧要么新」；§10.2 历史永不改写；§10.8 日志一般不删 | **一致且更强**：本绑定失败时目标保持**旧值**（不是前缀），这是 §9.3 的字面要求；B10 契约里的「前缀」是给内存绑定/追加式绑定留的最低容忍 | 语义更强，登记于 §1.2；不隐藏「结果未知」形态（stage 3 测试） |
| 4 | list：枚举以 prefix 开头的对象；顺序未定义；回调非 LV_OK 终止枚举并把它作为返回值 | §10 未规定 IO 枚举；§10.3 对象名形态由 B10 工程决定 | **一致**（单测 test_list_contract；负例 neg_storefs_list_prefix） | 无 |
| 5 | 「真实文件系统上 I-S1 的前提 = write 原子」；「rename 覆盖已存在文件在 Windows 需要特殊处理」 | §9.3 原子替换；§10.2 历史永不改写；I-S1（§14.6） | **一致**；Windows 实测见 §1.3（rename 失败 / MoveFileEx 受限 / ReplaceFileA 可用） | 无 |
| 6 | 「IO 失败必须能注入」——可注入性是正确性的前提 | §9.3 / §10.7（崩溃恢复的正确性靠半途失败验） | **一致**：保留 stage 1/2/3/4 注入；真实失败路径（磁盘满/权限）自然上抛 | 无 |
| 7 | 容量/路径限制：B10 逻辑层对象名上限（段名 31 / 实例 id 63 / hex 16） | §10.3/§10.9 目录形态；§7.7 热路径内存 | **一致**（绑定限制远高于对象名上限；见 §1.5） | 无 |

### 0.2 任务 B：handover.h / G80 / §8 ↔ 槽位表设计

| # | 接口注释 / 规格原文（文件:行） | 核对结论 | 处置 / 上报 |
|---:|---|---|---|
| 1 | handover.h:6「I-D 切换前后，任一时刻恰有一个实例服务同一槽位」 vs §14.3 同文 | 字面一致；并发下「任一时刻」欠定义（T4 已改写为线性化点两侧） | 槽位表沿用 T4 的线性化点方法（§3.5）；新表述见 §3.2 判据 5 |
| 2 | handover.h:36-42「同一槽位在任一时刻只能存在一个 handover 对象」「经桥/注册表层持有槽位表才能强制，属 B8 范围」 | **本层兑现「槽位表」**：lv_slots_begin 对同一槽位拒绝第二个交接/绑定；但**外部** lv_ho_begin 直接建同名 handover 仍不可见（handover 没有全局表） | 本层只强制「经槽位表的路径」；跨对象同名 handover 仍是调用方义务（§3.4 边界第 2 条） |
| 3 | §8.2「旧实例停止接新任务，在途仍可继续（含写）」 | 一致：槽位表的 call 准入按 handover 的 lv_ho_enter 相位表（DRAINING 起旧实例**新请求**被拒；在途任务靠 enter/leave 记账，DRAINING 内仍可 lv_ho_old_write） | 实现为「call = 准入 + 分发 + 结算」；见 §3.3 |
| 4 | §8.5 安全移交点三条记账 + 「延迟写入陷阱」 | 一致：槽位表的 call 是第 4 条真实输入（在途服务），使 fence 在旧实例仍有在途 call 时必被安全点拒绝 | 单测 test_call_records_inflight |
| 5 | §8.9 E 步「abort 的逆 = 切回原服务者」 | 一致：槽位表的 abort = lv_ho_abort（服务权回 old）+ 一条 CAS 恢复绑定；已提交/已中止时原样上抛 E_NOT_READY | 单测 test_abort_paths；负例 neg_slots_fence_split_abort |
| 6 | G80 原文「handover 只表达服务权……「能被交接」不能由内核强制，只能由调用方用分发门」 | **本包把强制点做进内核对象**：绑定唯一性 + call 校验 + fence/abort 换绑原子性（§3.4）；**精确边界**：绕过槽位表的直接宿主调用仍不可强制（宿主 ABI 无槽位参数） | 建议 spec-gaps G80 状态改为「已由 B11 槽位表关闭（边界见报告 §3.4）」；见 §7 |
| 7 | G31「槽位名语法/长度/唯一性规格未定义」 | 槽位表沿用 handover 的口径（只拒绝空串/超长），不发明字符集；实例 id 沿用登记表/G21 口径（1..63、无 '/'、可打印） | 一致；缺口建议 G-B11-1（§7） |
| 8 | handover.h:138-150「并发契约（D-028，T4 后）」 | 槽位表遵守：逐调用线性化、锁内只调 sync/handover（handover 锁是叶锁）、回调在锁外 | 锁序与 nm 证据见 §3.5 / §4.6 |

---

## 1 任务 A：真实文件系统 IO 绑定（src/kernel/store_fs.c）

### 1.1 对象名 -> 路径的映射

对象名按 '/' 切分组件，逐组件编码后拼成 root 下相对路径：

| 对象（逻辑层用法） | 相对路径 |
|---|---|
| 提交 segments/<段名>/<8 位序号> | 同形目录树；段名 [a-z0-9-]、序号 8 位十进制 |
| 类型快照 types-snapshot/<16 hex> | 同形 |
| 实例注册 instances/<实例 id> | 同形 |
| 缓存 cache/<实例 id> | 同形 |
| 临时文件（非对象） | root/.lvtmp/t[pid]_[nonce]_[seq].tmp（同卷；永不枚举） |

组件编码（可逆、文件系统安全）：
- **字面量**：组件满足 1..200 字节、首字符 [a-z0-9]、其余 [a-z0-9._-]、不以 '.' 结尾、且不是 Windows 保留设备名（CON/PRN/AUX/NUL/COM1..9/LPT1..9，取 '.' 前部分大小写无关比较）时原样写盘。
- **转义**：否则写 '~' + 每字节两位小写十六进制。字面量首字符与 '~' 不相交；大小写不敏感文件系统上也不会互撞；解码是单射。
- 为什么必须编码：实例 id 只受「1..63、无 '/'、可打印」约束（G21），其中 ':' '?' '*' 与大写/保留名都可能出现；直接拼路径会在这些 id 上把对象空间弄坏。编码让「逻辑层接受的 id」与「绑定能存的文件」一一对应，**不做静默改名**。
- list 只把**可解码**的目录项视为对象；外部条目（解码失败）跳过；root/.lvtmp 整棵子树永远不是对象空间。
- 限制（显式拒绝，不截断）：单组件编码后 <= 200 字节；完整路径 < 260 字节（Windows ANSI MAX_PATH）；对象名 < 512 字节。本项目对象名上限（段名 31 / 实例 id 63 / hex 16）远低于此。

### 1.2 write 的原子性算法与失败语义

    write(name, buf, len):
      1) 校验名字/路径；建父目录；建 .lvtmp
      2) 写 root/.lvtmp/t[pid]_[nonce]_[seq].tmp：
         fopen("wb") -> fwrite 全量 -> fflush -> _commit(FlushFileBuffers) -> fclose
      3) 提交（二选一）：
         目标不存在 -> MoveFileExA(tmp, target, MOVEFILE_WRITE_THROUGH)
         目标已存在 -> ReplaceFileA(target, tmp, NULL, REPLACEFILE_WRITE_THROUGH, ...)
         （ReplaceFile 报 FILE_NOT_FOUND 时走新建路径；改名撞上并发创建时重试一次替换路径）
      4) 提交成功后不再有会失败的步骤

失败语义（比 lv_store_io 契约最低要求更强）：
- **提交之前的任何失败**：目标对象原样保留（旧对象仍在；新对象则不存在），临时文件被删除；绝不留半个目标文件。
- **进程在「临时文件已写、未提交」时崩溃**：目标仍是旧值，临时文件残留在 .lvtmp/（不是对象，永不进 list）；下次 write 用新序号，残渣不被采信。
- **提交之后**：对象已是新内容；不存在「提交成功却报错」路径（B10 契约允许的「结果未知」在真实绑定下不出现，但契约本身未变，测试 stage 3 仍钉住「报错即不声称成功」）。
- **不是崩溃事务**：ReplaceFile/MoveFileEx 提供命名空间级替换 + WRITE_THROUGH 刷盘；跨「目录项 + 数据」的掉电原子性依赖 OS/文件系统。这是真实绑定能声明的最强边界（§8 破坏情况 A-1）。

### 1.3 Windows「覆盖已存在文件」实测（探针原文，%TEMP%/b11-probes-final.log）

工具链：MSYS2 mingw-w64 GCC 16.1.0 + msvcrt + Windows NT 10。三次关键实测：

    P1  rename(2) 覆盖已存在目标：
        rename(a,b) over existing: rc=-1 errno=17 (File exists)          => 不能用 rename
    P1  MoveFileExA + MOVEFILE_REPLACE_EXISTING（无读者）：
        MoveFileExA replace: rc=1 lasterr=0 ; b.txt content=CCCC len=4    => 无打开句柄时可行
    P2  MoveFileExA + REPLACE_EXISTING（目标被读者以 FILE_SHARE_DELETE 打开）：
        reader-open MoveFileEx: ok=0 err=5   (ERROR_ACCESS_DENIED)        => 有读者时不可行
    P3  ReplaceFileA + REPLACEFILE_WRITE_THROUGH（同一「目标被读者打开」场景）：
        ReplaceFileA reader-open: ok=1 err=0                              => 本绑定采用的路径
    P4  ReplaceFileA 目标不存在：
        ReplaceFileA missing target: ok=0 err=2  (ERROR_FILE_NOT_FOUND)   => 走 MoveFileEx 新建
    P5  替换后读者语义（关键）：
        ReplaceFile ok=1; reader handle after replace: got=8192 non-O=0; fresh open: NNN...
        => 已打开句柄继续读**完整旧对象**；新 open 读**完整新对象**

因此本绑定的提交 = ReplaceFileA（已存在）/ MoveFileExA（新建）；读者 = CreateFileA 且共享 READ|WRITE|DELETE（读者不阻塞替换，替换也不破坏已打开句柄的旧视图）。

### 1.4 并发读写的可得性边界（必须写清，不扩大承诺）

在 300 次覆盖写 × 2 个高频读者 × 8 KiB 对象的压力下（单测 test_atomic_replace_under_concurrent_reads）：
- **成功打开的对象**：长度恒为 8192，内容只可能是「全 A」或「全 B」——没有一次混合/截断（bad_len=0、bad_mixed=0）。
- **替换瞬间的新 open**：会出现瞬时 E_STALE_HANDLE（目录项不可见窗口）或 E_INTERNAL（共享冲突），实测瞬时失败 9.7 万~12.2 万次（成功读约 2.8 万~3.4 万次；测试日志打印 race: reads=... transient_open_fail=...）。这是 Windows 命名空间层面的**可得性边界**，不是数据撕裂：已打开的句柄永远读到完整旧/新内容。
- 存储逻辑层是单写者（B10 契约，§10 并发未规定），正常使用（open 读、append 写、cache verify 读）不发生「同一对象并发读写」；该边界登记为诚实限制（§9）。
- 若调用方需要并发读写同一对象，应在 store 层做串行化或重试；本绑定不把瞬时失败伪装成成功。

### 1.5 热路径 / 分配 / 限制

- 零 malloc：控制块从 lv_store_io_fs_open 的 arena 分配；read/write/list 只用定长栈缓冲（nm 证据见头表）。
- read：CreateFileA（共享 READ|WRITE|DELETE）-> GetFileSizeEx -> ReadFile 循环；长度与内容取自**同一 handle**，没有 stat -> open 的 TOCTOU。
- list：从 root 递归遍历（深度上限 8），跳过 .lvtmp，组件解码后与 prefix 比较；顺序未定义（契约允许；store 的 registry_load 自行排序）。**不做目录级剪枝：每次 list 是 O(对象数) 全树遍历**（B10 的 open 全量扫描代价在真实目录上同样存在）。
- 公开面：lv_store_io_fs_open / _face / _root / _write_calls / _read_calls / _list_calls / _fail_write_at / _fail_read_at / _fail_list_at / _clear_faults / _tmp_files 共 11 个符号；声明放在 store_fs.c 顶部，测试以 extern 引用（本包写区未含新头，B1 先例；不是 ABI 面）。

---

## 2 任务 A 判据表（规则 -> 单测 -> 负例 -> 变异）

| # | 规则 / 契约 | 单测（test_store_fs.c） | 必须失败样例 | 变异（§5） |
|---:|---|---|---|---|
| R1 | 打开：参数/root 存在/是目录；名字映射的非法形态显式拒绝 | test_open_and_path_safety | — | — |
| R2 | read：缺对象 / 只查长度 / 容量不足 / 空对象 / 内容逐字节 / 故障上抛 | test_read_contract | neg_storefs_read_contract | f1 / f2 |
| R3 | write：覆盖替换（Windows 上 rename 不可用，走 ReplaceFileA）、空对象、成功不留临时文件 | test_write_atomic_replace | neg_storefs_nonatomic_write | f5 |
| R4 | write 失败三阶段：目标保持旧值 / 新对象不存在 / 崩溃残渣不进对象空间 / stage 3 不谎报成功 | test_write_failure_atomicity | neg_storefs_nonatomic_write | f5 |
| R5 | 原子替换对**已打开读者句柄**的语义：旧句柄读旧、新 open 读新 | test_replace_preserves_open_handles | neg_storefs_nonatomic_write | f5 |
| R6 | 并发读者：成功读到的一定是完整旧/新（无混合、无短读）；瞬时打不开如实报错 | test_atomic_replace_under_concurrent_reads | neg_storefs_nonatomic_write | f5 |
| R7 | list：前缀过滤、长度、回调中止码、.lvtmp 不可见、外部条目跳过、故障上抛 | test_list_contract | neg_storefs_list_prefix | f3 |
| R8 | 名字编码：Windows 非法字符 / 大写 / 保留设备名 / '%' 前缀的往返；list 逐字还原 | test_name_encoding_roundtrip | —（f4 变异用保留名） | f4 |
| R9 | 与逻辑层集成（真实磁盘）：append / archive / I-S1 旧段字节 / 重开 / 锚点链 / 快照 / 实例 / 缓存重建校验 / 撕裂尾部丢弃与重试 | test_store_roundtrip | neg_storefs_read_contract（读面）/ neg_storefs_list_prefix（枚举面） | f1/f3 |
| R10 | IO 失败注入下的逻辑层行为：open 只读、append/archive/cache_build 半途失败不谎报、重开后历史不变、open 读/list 失败上抛 | test_store_io_failure_semantics | neg_storefs_nonatomic_write（写面） | f1/f2/f5 |
| R11 | 环物理路径/长度限制：非法对象名、超长组件、超长路径显式 E_INTERNAL | test_open_and_path_safety | — | — |

注：R1/R8/R11 属结构性/边界规则，删一条检查会让实现崩溃或产生错误路径，不适合做单点变异；由单测性质断言覆盖。

---

## 3 任务 B：G80 槽位表（src/meta/slots.h / slots.c）

### 3.1 问题与定位

G80 原状（audit/spec-gaps.md 原文摘要）：handover 只表达「服务权」，不标识宿主槽位；lv_host 三态不随交接变化；内核没有槽位表把实例绑定到宿主。因此「交接后旧实例不得再服务」**不能由内核强制**，只能由调用方用 lv_ho_serving_pair 的单次读实现分发门（收尾批次集成测试把它写成集成协议，并用「无门时 FENCED 两实例都可 call 成功」证明缺口可达）。

本层 = **handover 的外部强制点**：

| 层 | 职责 |
|---|---|
| handover | 只表达服务权（相位 / 排空 / 安全点 / I-D 单字原子） |
| **槽位表** | 强制「谁能接 call」：唯一绑定 + 分发点校验 + 换绑原子性 |

### 3.2 五条判据 -> 机制（逐条对应派单表）

| # | 判据 | 机制（slots.c） | 判据（可执行） |
|---:|---|---|---|
| 1 | 一个槽位同一时刻只绑定一个实例 | 绑定字是一个 64 位原子 (gen << 32) \| role，role ∈ {0=未绑定, 1=A(old), 2=B(new)}；lv_slots_bind 在槽位锁内检查 role==0，安装是一条 CAS (g,0)->(g+1,A)；已有绑定（含同 id）-> E_NOT_READY。**结构上**只有一个 role 字段，「两个实例同时是当前绑定」不可表达（lv_slots_bound_count 按构造只 0/1） | 单测 test_plain_bind_exclusive / test_begin_initial / 并发 test_concurrent_bind_single_winner（16 线程恰 1 赢家、15 E_NOT_READY）；负例 neg_slots_two_bindings；变异 s1 |
| 2 | 交接 fence 时原子换绑 | lv_slots_fence：槽位锁临界区内先 lv_ho_fence（服务权转移），成功后**一条** lv_a64_cas 把 (g,A) 换成 (g+1,B)；fence 拒绝时绑定不变。所有经槽位表的 call 必须先在槽位锁内读绑定字 -> 看不到「服务权已转移、绑定未换」；锁外观察者用一条 64 位 load，只可能读到两端 | 单测 test_drain_fence_commit（换绑前后 role/gen 精确 +1）、test_observe_word、并发 test_concurrent_fence_single_winner（8 线程恰 1 赢家）、test_concurrent_fence_observation（120 轮 x 3 读者只看到 role 1/2、计数恒 1、gen 精确 +1）；负例 neg_slots_fence_split_abort；变异 s3 |
| 3 | 通过槽位表的 call 必须校验绑定 | lv_slots_call：槽位锁内读绑定字并 strcmp 实例 id；不是当前绑定者 -> E_NOT_READY 且**不触达回调**（回调计数可证）；是则**锁外**执行回调 | 单测 test_plain_bind_exclusive / test_call_admission（逐相位服务面）/ 并发 test_concurrent_call_parallel_dispatch（8 回调同时在途：锁外回调、不串行化）；负例 neg_slots_noncurrent_call；变异 s2 |
| 4 | abort 后绑定恢复 | lv_slots_abort：槽位锁临界区内 lv_ho_abort（服务权回 old），成功后若绑定是 (g,B) 则**一条** CAS 回 (g+1,A)；abort 失败（已提交/已中止/内部损坏）不改绑定并上抛 | 单测 test_abort_paths（fence 前/后两条路径、gen +1）、test_observe_word；负例 neg_slots_fence_split_abort；变异 s4 |
| 5 | 并发安全 | 每槽一把 lv_mutex（create 时付清）串行化 bind/unbind/begin/fence/abort/call 准入与 current 快照；绑定字单字 CAS；表用 lv_rwlock 保护槽位数组发布（一次分配、只增不删、地址稳定）；锁序**表读写锁 -> 槽位锁 -> handover 锁**，表锁不与槽位锁嵌套，handover 不回调本层 -> 无锁序环；回调在槽位锁外 | 16 线程 bind 恰 1 赢家；8 线程同槽并发分发（max_in_call=8）；16 线程 unbind 恰 1 赢家；8 线程 fence 恰 1 赢家；120 轮换绑观察；call 与 fence 竞争下旧/新回调**零重叠**；4 槽 bind/call/unbind churn + 观察者（绑定数恒 <=1、当前 id 恒在已知集合） |

### 3.3 接口（待审；摘要）

    lv_slots *lv_slots_create(lv_arena *a, uint32_t capacity);
    lv_err    lv_slots_bind(lv_slots *t, const char *slot, const lv_slot_inst *inst);
    lv_err    lv_slots_unbind(lv_slots *t, const char *slot, const char *inst_id);
    lv_err    lv_slots_begin(lv_slots *t, lv_arena *a, const char *slot, lv_ho_class cls,
                             const lv_slot_inst *old_inst, const lv_slot_inst *new_inst,
                             lv_ho **out_ho);
    lv_err    lv_slots_fence(lv_slots *t, const char *slot);
    lv_err    lv_slots_abort(lv_slots *t, const char *slot);
    lv_err    lv_slots_call(lv_slots *t, const char *slot, const char *inst_id,
                            uint64_t op, uint64_t arg);
    lv_err    lv_slots_current(const lv_slots *t, const char *slot, char out_id[LV_SLOT_ID_CAP]);
    uint32_t  lv_slots_bound_count(const lv_slots *t, const char *slot);
    lv_ho    *lv_slots_handover(const lv_slots *t, const char *slot);

- lv_slot_inst = {id, call, self}：槽位表属 meta 层，只认识「可调用实例」，**不 include plugin/plugin.h**（层向 kernel -> manifest -> meta -> plugin）；宿主适配由上层/测试用 trampoline 提供（§3.6 用真实 lv_host 演示）。
- lv_slots_begin 拥有 handover 的创建：交接只能经槽位表开始，old/new 两个实例在 begin 时登记，old 成为当前绑定；fence/abort 的换绑与 handover 的服务权转移在**同一临界区**内完成。
- 交接协议其余入口（enter/leave/drain/note_*/safe_point/old_write/commit/destroy_old）仍走 handover.h：lv_slots_handover 返回句柄。**fence/abort 必须走槽位表**：直接 lv_ho_fence 会造成「服务权归 new、绑定仍归 old」，之后两侧 call 都被拒（**失败关闭**），只能 abort 恢复 —— 这是「换绑与服务权转移不可分离」的强制点（单测 test_direct_fence_fail_closed）。
- 交接进行中不允许 unbind（绑定归进行中的交接所有；要停服务用 abort、结束交接用 commit）；终态（COMMITTED/ABORTED）才允许解绑绑定者。
- 错误码：E_INTERNAL（非法入参/非法 id/同 id/内部 CAS 不可达失败/handover E_INTERNAL 上抛）、E_NOT_READY（已有绑定/已有交接/未绑定/身份不符/交接中解绑/分发时非当前绑定或准入被拒/fence/abort 前置不满足）、E_STALE_HANDLE（槽位不存在）、E_ARENA_FULL（表满/lv_ho_begin arena 不足）。不新增码。

### 3.4 G80 如何从「调用方义务」升级为「内核强制」（本包核心结论）

**升级前**：唯一性判定由调用方写在自己的分发门里（读 lv_ho_serving_pair 的单次读、自己决定派给谁）。缺口在两个意义上成立：
1. **机制不在内核**：正确性依赖每个调用方都写对门；漏写/写错就是「两个实例同时服务」。
2. **没有跨对象载体**：同名的两个实例/两个交接对象在内核里没有任何共享状态能阻止它们同时被派发。

**升级后（4 个机制点）**：
1. **槽位 -> 实例的绑定是内核对象**：lv_slots_begin 登记 old/new 并绑定 old；绑定字只有一个 role 字段。任何经内核分发点的服务，其准入必须先在该槽位锁内通过绑定校验；「两个实例同时是当前绑定」在内核数据结构上**不可表达**（不是靠纪律，是表示上不存在）。
2. **换绑与服务权转移不可分离**：fence 在槽位锁临界区内完成 lv_ho_fence + 一条 CAS 换绑；abort 同样。调用方不再需要「记得 fence 之后换分发门」——槽位表就是那个门。直接绕过槽位表的 fence 会失败关闭（不会两侧都服务）。
3. **分发准入与排空记账共用一本账**：lv_slots_call 在回调前后做 lv_ho_enter/leave。于是：旧实例有在途 call 时排空未完成 -> fence 被安全点拒绝；fence 之后到达的旧实例 call 被绑定校验/enter 双重拒绝；fence 之前的新实例 call 同理。结论：**不存在经槽位表分发、由非服务者服务完成的 call**。
4. **观察/测试可判定**：lv_slots_bound_count 是一条 64 位 load 的观察点；lv_slots__observe（测试用内部诊断）给出 (gen, role)，一次换绑只前进一代。负例 neg_slots_noncurrent_call 把 G80 原症状（FENCED 两侧都成功）做成变异体；对照组用真库证明同一场景下旧实例 E_NOT_READY、新实例 LV_OK。

**精确边界（必须一起写，否则是过度承诺）**：
- 本层强制的是「**经槽位表分发**的服务调用」。宿主 ABI（plugin.h）仍是直接 call 的：绕过 lv_slots_call 直接 lv_host_call 不受本层约束——内核不能阻止调用方不调用内核接口。升级的含义是：**「能被交接」所需的唯一性判定与换绑机制由内核提供**，调用方不再自己发明分发门；一旦绕过，就是**显式**的绕过，而不是隐藏的调用方义务。
- **外部**直接 lv_ho_begin 建同名 handover 仍不可见（handover 没有全局注册表；本层只强制经槽位表的路径）。跨对象同名 handover 的唯一性仍是调用方义务（G31/G80 的剩余缺口）。
- 单槽吞吐受槽位锁串行化（每次 call：表读锁 + 槽位锁 + handover enter/leave 锁）。这是「内核强制点」的代价（§8 破坏情况 B-2）。

### 3.5 线性化点与锁序

| 操作 | 线性化点 |
|---|---|
| bind / unbind / begin 的绑定发布 | 槽位锁临界区内**一条** 64 位 CAS（(g,0)->(g+1,A) / (g,A)->(g+1,0)） |
| fence 的 I-D 转移 + 换绑 | handover 的 CAS（服务权）与槽位表的 CAS（绑定）在**同一槽位锁临界区**内；对外观察者（槽位锁外）只看到换绑前或换绑后 |
| abort 的恢复 | handover abort 的 CAS + 槽位表**一条** CAS（仅当绑定是 B） |
| call 的准入（绑定校验） | 槽位锁内对绑定字的**一条** 64 位 load；与 fence/abort 的换绑互斥 |
| call 的服务权准入 | lv_ho_enter 的 handover 锁临界区（相位判定 + 在途记账） |
| 观察 | lv_slots_bound_count 一条 64 位 load；lv_slots_current 持槽位锁取 role+id 一致快照 |

锁序：**表读写锁 -> 槽位锁 -> handover 对象锁**。表锁只在查找/创建槽位时持有且**不与槽位锁嵌套**（查完即释放）；槽位锁内调用 handover 入口（begin/fence/abort/enter/leave/phase_of）顺序恒为 slot -> ho；handover 不回调本层、不持有其它锁，因此无反向获取、无锁序环。回调在槽位锁之外执行（回调内不得对同一槽位做修改操作；本层不承诺可重入）。

### 3.6 真实 lv_host 集成演示（test_slots.c test_host_slot_binding_g80）

两个 lv_host 各注册同名插件 inst，trampoline 包成两个 lv_slot_inst。交接前两个宿主都是 READY（「能服务」不等于「在服务」，G66/G80 的事实）；经槽位表只有旧宿主被服务，新宿主 E_NOT_READY；drain -> fence 后旧宿主 E_NOT_READY、新宿主 LV_OK；宿主三态始终 READY（说明唯一性不可能由宿主状态表达，只能由槽位表强制）。同测试显式演示**边界**：直接 lv_host_call 绕开槽位表时两个宿主都成功——与 §3.4 的精确边界一致。

### 3.7 降级说明（槽位表）

1. **引入 call 准入记账**：为了与 I-G / 安全点 / fence 同源，槽位表的 call 在回调前后做 lv_ho_enter/leave。副作用：DRAINING 起旧实例的**新请求**被拒（这正是 §8.2「旧实例停止接新任务」的字面要求），在途任务靠 admit 时的 enter 记账继续到 leave 为止；在途任务内的写仍走 lv_ho_old_write（D-014）。这与收尾批次集成协议里「DRAINING 期间旧实例仍可服务已绑定任务」一致（已绑定 = 已准入）；但「DRAINING 期间仍接受**新**请求」不被允许。
2. **交接中不允许 unbind**：否则 fence 无法从 old 换到 new，槽位会卡在失败关闭。终态才允许解绑。
3. **lv_slots_handover 逃逸口**：返回 handover 句柄供协议其余入口使用；fence/abort 直调会造成失败关闭（有测试钉住），不是静默错误。
4. **实例 id 复用**：unbind 后允许另一个可调用对象复用同一 id（id 是实例身份，不是句柄）；调用方不得用「旧 id」指代新对象（与登记表重复 id 的纪律同源）。
5. **单槽锁串行化**：fence/abort/绑定变更与 call 准入共享同一把槽位锁；回调本身在锁外，但准入/换绑是串行的。
6. **arena 生命周期**：槽位表/槽位/锁对象生命周期 = create 的 arena；handover 对象来自 lv_slots_begin 传入的 arena。lv_slots_begin 在槽位锁内做 lv_ho_begin 的 arena 分配 —— arena 不是线程安全的，多个 begin 并发共用同一 arena 是调用方义务（与 B10 scratch arena 同口径）。

---

## 4 任务 B 判据表（规则 -> 单测 -> 负例 -> 变异）

| # | 规则 | 单测（test_slots.c） | 必须失败样例 | 变异（§5） |
|---:|---|---|---|---|
| S1 | 参数/容量/身份校验；未绑定/不存在槽位的错误码 | test_create_and_validation | — | — |
| S2 | bind 排他（判据 1） | test_plain_bind_exclusive | neg_slots_two_bindings | s1 |
| S3 | begin：建 handover + 登记 old/new + 绑定 old；重复 begin/bind 拒绝 | test_begin_initial | neg_slots_two_bindings | s1 / s6 |
| S4 | call 校验绑定（判据 3）+ 交接准入与 handover 相位一致 | test_call_admission | neg_slots_noncurrent_call | s2 / s5 |
| S5 | fence 换绑（判据 2）：DRAINED 才能 fence、role/gen 精确 +1、重复 fence 拒绝、commit/destroy 后新实例继续服务 | test_drain_fence_commit | neg_slots_fence_split_abort | s3 / s6 |
| S6 | abort 恢复（判据 4）：fence 前/后两条路径；已提交不可中止 | test_abort_paths | neg_slots_fence_split_abort | s4 |
| S7 | 解绑规则：身份校验、交接中拒绝、终态允许 | test_begin_initial / test_drain_fence_commit / test_observe_word | — | s7 |
| S8 | 在途 call 进 handover 安全点账（fence 被拒）；abort 时已准入的新实例 call 允许完成（与 handover 在途语义一致） | test_call_records_inflight | — | s5 |
| S9 | 绕过槽位表直接 lv_ho_fence -> 失败关闭（两侧 E_NOT_READY），abort 恢复 | test_direct_fence_fail_closed | — | s6 |
| S10 | 真实宿主集成（G80）：FENCED 后旧宿主拒、新宿主服务；宿主三态不变；直接 host call 的边界 | test_host_slot_binding_g80 | neg_slots_noncurrent_call | s2 / s6 |
| S11 | 容量上限 | test_capacity | — | — |
| S12 | 回调语义：错误码原样返回、op/arg/self 传递、热路径零分配 | test_callback_semantics | — | — |
| S13 | 观测字：gen 单调 +1、role 闭集、未绑定 0、槽位不存在 | test_observe_word | neg_slots_fence_split_abort | s3 |
| S14 | 并发 bind 恰 1 赢家（16 线程） | test_concurrent_bind_single_winner | — | s1 |
| S15 | 并发分发：8 回调同时在途（锁外回调） | test_concurrent_call_parallel_dispatch | — | — |
| S16 | 并发 unbind 恰 1 赢家（16 线程） | test_concurrent_unbind_single_winner | — | s7 |
| S17 | 并发 fence 恰 1 赢家（8 线程） | test_concurrent_fence_single_winner | — | s3 / s6 |
| S18 | 120 轮换绑观察：role 只 1/2、计数恒 1、两端都观察到、gen 精确 +1 | test_concurrent_fence_observation | neg_slots_fence_split_abort | s3 |
| S19 | call 与 fence 竞争：旧/新两侧回调零重叠；fence 前旧可服务、fence 后旧全拒、新服务 | test_concurrent_call_fence_no_overlap | neg_slots_noncurrent_call | s5 |
| S20 | 4 槽 bind/call/unbind churn + 观察者：绑定数恒 <=1、当前 id 恒在已知集合 | test_concurrent_churn | — | — |

### 4.6 结构/依赖证据（可检查）

- nm -u build/meta/slots.o 只依赖 lv_a64_* / lv_arena_alloc / lv_ho_* / lv_mutex_* / lv_rwlock_* / memcpy / memset / strcmp / strlen：**无 malloc 族**；对 handover 的调用是本层的设计输入（§3.5 锁序）。
- nm -u build/kernel/store_fs.o：Win32 文件 API + C 运行库 + lv_arena_alloc，**无 malloc 族**。

---

## 5 判别力：单点变异矩阵 12/12

私有目录 %TEMP%/b11-mut3/（仓库源码未改；每个变异体只做一个单点文本替换）。判据：
- 单测**变红**（exit != 0）说明行为变化被观察到；
- 配对负例 **exit 0** 说明该负例的变异体展示了违规（对照组 + 变异体结构成立）；
- 对照负例保持 **exit 1**（失败是定向的，不是把实现整体搞坏）。

| 变异 | 改掉的关键检查 | 单测 | 配对负例 | 对照负例 | 结论 |
|---|---|---|---|---|---|
| f1 read_missing_is_empty | 缺对象时返回 LV_OK（当成空对象） | 1 | 0 | 1 | DETECTED |
| f2 read_short_cap_truncates | 容量不足时截断后返回成功（不报 E_ARENA_FULL） | 1 | 0 | 1 | DETECTED |
| f3 list_prefix_ignored | list 不按 prefix 过滤 | 1 | 0 | 1 | DETECTED |
| f4 reserved_device_not_escaped | Windows 保留设备名不转义（con/nul 落成设备名） | 1 | -（单测覆盖） | 1 | DETECTED |
| f5 commit_truncate_write | 提交从原子替换改成「截断目标后原地写」 | 1 | -（单测覆盖） | 1 | DETECTED |
| s1 bind_allows_rebind | bind 不检查已有绑定（允许覆盖绑定） | 1 | 0 | 1 | DETECTED |
| s2 call_no_identity_check | call 不比对实例 id（任意 id 可接） | 1 | 0 | 1 | DETECTED |
| s3 fence_two_stores | 换绑从单条 CAS 改成两条 store（gen 前进两代） | 1 | -（单测覆盖） | 1 | DETECTED |
| s4 abort_keeps_new_binding | abort 不恢复绑定（仍绑 new） | 1 | 0 | 1 | DETECTED |
| s5 call_enter_ignored | call 不做 handover 准入/在途记账 | 1 | -（单测覆盖） | 1 | DETECTED |
| s6 fence_skips_handover | fence 不转移服务权（只换绑） | 1 | 0 | 1 | DETECTED |
| s7 unbind_wrong_id | unbind 不校验身份（谁都能解绑） | 1 | -（单测覆盖） | 1 | DETECTED |

**判读：12/12 DETECTED。** 基线（未变异）两个单测 exit 0。原始结果：%TEMP%/b11-mut3/result.txt。
注：f4/f5/s3/s5/s7 的配对负例列 '- 表示该变异由单测确定性钉住（负例的对照组不经过该路径，按设计只用于「被禁止行为可达」的演示，不承担该变异的检出）。

### 5.3 负例构建产物（2026-12-10 04:58:37~45 采集）

| 产物 | 字节 | sha256 |
|---|---:|---|
| build/neg_slots_fence_split_abort.exe | 376684 | 570AF8ED814B1D0CE3FCBE18424A84E7E91D1E62C4F49129B188A3C4983D57BB |
| build/neg_slots_noncurrent_call.exe | 366955 | 41EA57DCF61190057C8B26D3F627C88ECACD86DD5F1A5D001F5CAB90C6BC8FFB |
| build/neg_slots_two_bindings.exe | 365416 | 856B984DB7BEECDAE279248D1AFC3E1760326FEE806E1D8EFC5DF90A1B296273 |
| build/neg_storefs_list_prefix.exe | 366549 | C793009758711F409193E8928DCC13ECFCDFAA59A0B2EF2DBCC3E7208BA08F3F |
| build/neg_storefs_nonatomic_write.exe | 366369 | 9973259CA163D2658A0FB7B446261CEDF8BEA9400C42571A1F6C0158D6AE385E |
| build/neg_storefs_read_contract.exe | 365664 | 4C196DB7F2AEF39E018EE304A092074AE5D908133C289DF1A4FA76FCBF9E1671 |

---

## 6 错误码发射点（建议协调者登记进 audit/error-code-registry.md）

本包**不新增错误码**，只新增既有闭集码的发射点：

| 码 | 值 | 发射点（本包新文件） | 判据 |
|---|---:|---|---|
| E_STALE_HANDLE | 10 | store_fs.c read（对象文件不存在，CreateFile 报 FILE/PATH_NOT_FOUND）；slots.c call/unbind/fence/abort/current/handover（槽位不存在） | 对象/槽位不存在（不是「空」） |
| E_ARENA_FULL | 51 | store_fs.c read（调用方缓冲不足，*out_len 给所需）；slots.c create 失败（返回 NULL）、bind/begin（表满）、lv_ho_begin 上抛 | 容量耗尽（显式拒绝） |
| E_INTERNAL | 255 | store_fs.c（非法入参/名字不可映射/路径超限/CreateFile/ReadFile/fopen/fwrite/fflush/_commit/ReplaceFileA/MoveFileExA 失败）；slots.c（非法入参/非法 id/相同 id/内部 CAS 不可达失败/handover E_INTERNAL 上抛/call leave 失败） | 非法入参 / 内部不自洽 / IO 失败 |
| E_NOT_READY | 30 | slots.c bind（已有绑定/已有交接）、unbind（未绑定/身份不符/交接中）、call（非当前绑定/handover 准入拒绝）、fence（无交接/非 old 绑定/handover 拒绝）、abort（无交接/handover 拒绝） | 相位/身份/唯一性不满足 |

未发射的既有码（E_TYPE_MISMATCH 等）本包语义不使用（§14.7「未发射的码不加」）。

---

## 7 规格缺口建议（建议协调者登记进 audit/spec-gaps.md）

| 编号（建议） | 位置 | 缺口 | 本实现当前处理 |
|---|---|---|---|
| G-B11-1 | §8（交接） | 规格没有「槽位表 / 槽位-实例绑定」概念；「交接后谁能接 call」只在 §8.2 的职责句里隐含 | 本包以 meta/slots.h 实现（一槽一绑定 + fence 单 CAS 换绑 + call 校验 + abort 恢复）；建议把该接口并入 §8 修订 |
| G-B11-2 | §8.2 / §8.5 | 「旧实例停止接新任务」与「在途任务记账」的关系未写：在途任务是否必须经同一本账、DRAINING 期间新请求是否该被内核拒绝 | 槽位表的 call 以 handover 的 enter/leave 作准入与在途记账（DRAINING 起旧实例新请求拒绝；在途靠 enter 记账，DRAINING 内可写） |
| G-B11-3 | §4.8 / §8 / G80 | 宿主 ABI 无槽位参数：绕过槽位分发的直接宿主调用不可强制；「内核强制」边界未写 | 本包明确边界（报告 §3.4）：强制「经槽位表分发」的服务；直接宿主调用是显式绕过 |
| G-B11-4 | §10.3 / §9.3 | 「原子文件替换」在 Windows 上的语义/可得性未写：ReplaceFile 期间并发 open 可能瞬时失败（目录项不可见/共享冲突）；已打开句柄的视图保持不变 | 本包实测并登记（§1.3/§1.4）；建议规格写明「原子性指已打开句柄的完整性 + 失败不产生半个对象，不承诺新 open 的瞬时可得性」 |
| G-B11-5 | §10.3 / G21 | 对象名 -> 文件名的映射未规定；实例 id 字符集可包含 Windows 非法字符/保留设备名 | 本包用可逆转义（字面量 + ~hex），不做静默改名；建议规格允许绑定层做「可逆编码」并保留名字的字节等价 |
| G-B11-6 | §10.9 | 文件系统绑定是否要求 fsync/目录项持久性、并发读者语义未规定 | 本包做 _commit（FlushFileBuffers）+ WRITE_THROUGH；不发「崩溃事务」承诺（§8 破坏情况 A-1） |

---

## 8 本设计会破坏的三种情况

### 8.1 任务 A（真实文件系统绑定）

| # | 情况 | 破坏机制 | 本设计的边界 / 为什么 |
|---:|---|---|---|
| A-1 | **掉电/内核崩溃恰好发生在「临时文件已写、ReplaceFile 提交中」** | ReplaceFileA/MoveFileExA 只提供命名空间级替换 + WRITE_THROUGH 刷盘；跨「目录项 + 数据」的掉电原子性依赖 OS/文件系统。极端情况下可能留下旧对象（可接受）或不可预期的目录项状态（依赖 NTFS 日志） | 边界：本绑定**不是崩溃事务**。可声明的是：提交前失败目标保持旧值、提交后对象完整；掉电一致性由 OS 承担（§1.2）。真实崩溃恢复需要上层日志/恢复流程（B10 的 §9 语义），不在绑定层。 |
| A-2 | **同一对象被并发读写（多个 store 实例/外部进程同时写）** | 两个写者都做「临时文件 + ReplaceFile」：后提交者赢，前者的提交从可读序列中消失（B10 破坏情况 1 在真实磁盘上同样成立）。读者侧还会看到瞬时打不开（§1.4） | 界：单写者假设（B10 契约 + §10 未规定并发写）；本绑定不提供跨进程锁/CAS。读者瞬时失败如实返回 E_STALE_HANDLE/E_INTERNAL，不伪装成功。 |
| A-3 | **路径长度/组件限制与「内存绑定能接受的输入」不同** | 名字编码后组件 <= 200 字节、完整路径 < 260 字节（Windows ANSI MAX_PATH）；超限显式 E_INTERNAL。内存绑定没有这个限制，于是「同一逻辑对象名在两种绑定上的可接受集不同」 | 界：显式拒绝（不截断、不改名）；本项目对象名上限（段名 31 / 实例 id 63 / hex 16）远低于限制。若规格要求任意长名字，需要改用 \\?\ 扩展路径（未实现，登记 §9）。 |

### 8.2 任务 B（槽位表）

| # | 情况 | 破坏机制 | 本设计的边界 / 为什么 |
|---:|---|---|---|
| B-1 | **调用方绕过槽位表直接 call 宿主** | 宿主 ABI 仍是直接 call 的；直接 lv_host_call 不经过绑定校验 -> FENCED 下旧、新宿主都能被调（G80 原症状在「显式绕过」时仍可达） | 界：内核强制的是「经槽位表分发」的服务（§3.4）；绕过它成为**显式**行为而不是隐藏的调用方义务。若要让宿主 ABI 本身不可绕过，需要改 plugin ABI（加槽位参数/把分发点下沉到 host），超出本包写区（plugin.h 冻结）。 |
| B-2 | **单槽热路径被槽位锁串行化** | 每次 call 需要：表读锁 + 槽位锁（绑定校验）+ handover enter/leave 锁；fence/abort/绑定变更与 call 准入共享同一把槽位锁。高频同槽服务下锁竞争会限制吞吐 | 界：这是「内核强制点」的代价；回调本身在锁外执行（8 回调同时在途的测试），锁只覆盖准入/记账。若需要无锁分发，需要把绑定字观察改成无锁读 + 在途计数原子化（会引入更大的语义复杂度）。未做性能基准（§9）。 |
| B-3 | **abort 时已准入的新实例 call 允许完成** | abort 不等待新实例在途 call（与 handover 的 abort 语义一致：abort 丢弃新实例但不清空真实在途记账）。因此在「abort 之后」的短窗口里，旧实例恢复服务与新实例在途 call 的执行可能时间上重叠 | 界：I-D 按**线性化点**成立（T4 §3.1），不是「任一瞬间」；「两个实例同时是**当前绑定**」不可能（绑定字只有一个 role）。已准入的 call 按在途语义完成，是 handover 的既有语义（abort 明确不宣称为「无在途」）。 |

---

## 9 未完成 / 诚实边界

1. **并发读写的可得性边界**（§1.4）：Windows 原子替换期间新 open 可能瞬时失败。已打开的句柄永远读到完整旧/新；**不承诺并发 open 的瞬时可得性**。存储逻辑层单写者，本边界不落在正常使用路径上。
2. **不是崩溃事务**（§8 A-1）：_commit + WRITE_THROUGH 是刷盘/命名空间级保证，不是跨数据的掉电事务；没有目录 fsync 概念（Windows 无对应原语）。B10 的「结果未知」形态在真实绑定下不出现，但契约本身未变。
3. **无删除原语/GC**：lv_store_io 没有 delete；缓存/快照/归档段/.lvtmp 残渣只增不减（与 B10 破坏情况 3 同源）。.lvtmp 残渣永不进入对象空间，但物理上需要外部清理。
4. **路径限制**（§8 A-3）：完整路径 < 260 字节（未使用 \\?\ 扩展路径）；单组件编码后 <= 200 字节。
5. **单写者假设**（继承 B10）：两个 store 实例/外部进程并发写同一 root 会互相覆盖（最后一个 ReplaceFile 赢）；本绑定不提供跨进程锁。
6. **无性能基准**：只给算法代价（open 全量扫描 + list 全树遍历；槽位表每次 call 两次锁 + handover enter/leave），没有吞吐/latency 曲线。
7. **未测 >16 线程**：并发测试按 8/16 线程对齐 D-025；32/64 线程与高争用下的调度行为未测。
8. **无 TSan/ASan**：本机没有；替代证据 = 精确断言 + 压力测试 + 12 个变异 + 6 个负例 + 5 次抗抖动。不宣称「已证明无数据竞争」。
9. **Windows 专有原语**：ReplaceFileA/MoveFileExA/CreateFileA 是 Win32 API；本绑定是 Windows 实现，POSIX/io_uring 未来需要另一个实现（同一张脸）。rename 语义差异已实测记录（§1.3）。
10. **哈希非密码学**（继承 B10）：内容标识/摘要用 FNV-1a 64；绑定层不改变这一点。
11. **槽位表未进 ABI 主头**：slots.h 是 meta 层公共头（新，待审），不并入 lv_mps.h（共享只读头未改）。
12. **外部同名 handover 不可见**（§3.4 边界第 2 条）：跨对象唯一性仍是调用方义务；本层只强制经槽位表的路径。

---

## 10 结论（一句话）

两项偏离均已补完并有正反判据：
- **A**：store_fs 在真实目录上重放 I-S1/I-S3/I-S4；write 的原子性用「临时文件 + Windows 实测选出的 ReplaceFileA/MoveFileExA」落地，失败三阶段保持旧值、已打开读者句柄保持旧视图、并发成功读只见完整旧/新（判据 2 的磁盘前提）。
- **B**：槽位表把「槽位 -> 当前服务实例」变成内核对象：一槽一绑定（判据 1）、fence 单 CAS 换绑（判据 2）、call 校验绑定（判据 3）、abort 恢复（判据 4）、并发安全（判据 5）；配合 handover 的进入/离开记账，**「能被交接」从调用方自写分发门升级为内核分发点的强制检查**（边界见 §3.4）。
- 官方套件 mingw32-make clean test exit 0（unit 24 / negative 234 / adversarial 48，本包 1452 + 349 checks、6 负例）；12 组单点变异 12/12 检出。

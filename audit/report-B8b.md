# report-B8b 跨语言桥（桩运行时验证）

> **一句话结论**：`src/bridge/bridge.h` 的 **9 个函数符号全部实现**（另有 1 个测试专用内部符号）；
> 派单 7 项判据全部落地，**350 checks**、**25 个必须失败的负例全部如期 exit 1**；
> **24 组变异全部被检出**且对照组负例仍绿；`mingw32-make clean test` **exit 0**
> （unit 18 / negative 187 / adversarial 30，末行 `[all tests passed]`）。
> 接口注释与规格原文核对出 **4 条不一致（C-I1–C-I4）** + **10 条缺口（G-B8b-1–G-B8b-10）**，
> 其中 C-I2（+1 规则同时挂在 transfer_in 与 transfer_out 上）与 C-I3（无句柄表参数却要求判句柄无效）是实质缺陷；
> C-I1（「没有任何语言对象指针」的措辞）影响派单要求的结构证明，已在 §3 重述并给出可复核的准确命题。

## 0 这条路径验证什么（写进报告开头）

规格 S10.3 / 项目章程 10.3：

> **C 路径验证内核本身，Python 路径验证「桥」这个抽象。两者验证的东西不同，不能合并。**

本环境没有 CPython 头，本包因此**不绑定真实运行时**：测试里实现 `lv_bridge_ops` 的五个函数（桩运行时），
验证**与语言无关**的桥协议本身：三约束、句柄搬运、引用计数、attach/detach 时序。

| 本包验证 | 本包不验证（不得假设） |
|---|---|
| 哑桥三约束（S4.4）在本层可测载体的存在与可破坏性 | 真实 CPython 嵌入（解释器初始化、GIL、GC 交互） |
| 跨语言只搬 `lv_handle`、搬运成功即 retain(+1) | 语言侧对象语义（桥不解释也不验证） |
| detach 是 attach 的逆；有在途引用不得 detach | **C 路径**（B8-a 职责）——本包不假设其行为 |
| 语言名身份唯一、错误码闭集、三态不降格 | **内核侧插件行为**——本包不假设任何插件语义 |
| 热路径零分配、桥不把内核指针交给语言侧 | 多进程 / 沙箱隔离强度（桥必然在核态，S4.4） |

**剩余部分是可替换实现**：真实 CPython 绑定 = 本包已验证的协议层 + 语言侧五个函数
（`attach/detach/retain/release/refcount`；其中 refcount 本层不消费，见 D-13）。
语言侧换一个实现，本包的判据一条都不变。

---

## 1 实现包报告（`audit/report-schema.md` 十字段）

| 字段 | 值 |
|---|---|
| `package` | **B8-b：跨语言桥协议层（桩运行时）**。实现 `src/bridge/bridge.h` 全部 **9 个函数符号**：`lv_bridge_create` / `lv_bridge_register` / `lv_bridge_attach` / `lv_bridge_detach` / `lv_bridge_transfer_in` / `lv_bridge_transfer_out` / `lv_bridge_check_constraints` / `lv_bridge_count` / `lv_bridge_lang_at`。另有 1 个测试专用内部符号 `lv_bridge__inject`（非 static、不进公共头、不是 ABI 面，见 D-11）。 |
| `论域版本` | **DOMAIN-1**（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；引用 `audit/domain-registry.md` 的句柄形态、§13.0 三态、§14.2 I1–I3、§14.7 错误码闭集、S4.4 哑桥三约束；**未新增论域外类型**；**未改任何共享文件**） |
| `可写文件` | **27 个代码/测试文件 + 本报告（共 28 个）**，逐个（行数 / 字节，2026-12-09 07:56 实测）：<br>1. `src/bridge/bridge.c`（新建，372 行 / 18125 B / SHA256 `5CDFEA3F5D71`）<br>2. `tests/unit/test_bridge.c`（新建，1076 行 / 48866 B / SHA256 `CF64B2BE0A27`，**350 checks**）<br>3–27. 25 个负例（见 §2 表；36–108 行 / 1811–4263 B，合计 25 个文件 1663 行 / 79347 B）<br>28. `audit/report-B8b.md`（本文件，新建）。<br>**未改动**：`Makefile`、`scripts/`、`src/lv_mps.h`、`src/manifest.h`、`src/kernel/internal.h`、`src/bridge/bridge.h` 及全部 `src/**/*.h`（`git status --porcelain` = **27 个 `??` 新文件 + 本报告**，无任何已跟踪文件被改）。<br>合计（27 个代码文件）：**3111 行 / 146338 B**。 |
| `命令` | 1. `cd C:/Users/xingg/Desktop/lv-MPS`<br>2. **最终判据（独占窗口）**：`mingw32-make clean test`（2026-12-09 13:18:05–13:20:36，耗时 **151.1 s**）→ `EXIT=0`（同日 07:54 的首次全量运行同样 exit 0；两次均在独占窗口内跑完）<br>3. 隔离单测（不依赖其它包在途文件）：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_bridge.c src/bridge/bridge.c src/kernel/arena.c src/kernel/errors.c src/kernel/handle.c -o %TEMP%\b-bridge\test_bridge.exe` → exit 0（350 checks, 0 failed）<br>4. 25 个负例逐个隔离编译/运行（同 3 的 CFLAGS，链接 `src/bridge/bridge.c + src/kernel/{arena,errors,handle}.c`）：全部 exit 1<br>5. 变异测试（**24 组**；变异体全部在 `%TEMP%\b-bridge-mut\`，未落仓库）：每组编译单元测试 + 目标负例 + 对照负例，跑三次<br>6. `nm -u build/bridge/bridge.o`（4 行未定义符号，无 malloc 族）<br>7. `nm --defined-only build/bridge/bridge.o`（10 个 `T` 符号 = 9 接口 + 1 注入）<br>8. `git status --porcelain`（清点改动）<br>**窗口与锁**：`[lock] free`；运行后无残留锁；无并发构建争用。 |
| `退出码` | **0**（最终 `mingw32-make clean test`；隔离单测 exit 0；25 个负例全部如期 exit 1；变异套件 24/24 检出、对照组全绿） |
| `产物证据` | 最终运行：**unit 18 / negative 187 / adversarial 30** 全部执行（本包新增 unit 1 个 + negative 25 个）；`unit test_bridge: 350 checks, 0 failed`；末行 `[all tests passed]`，`MAKE_EXIT=0`；日志 620 行 / 69944 B（`%TEMP%\b-bridge-final2.log`）。<br>**复核者注意**：日志里 `FAIL: unexpectedly passed` / `BUG FOUND` 各有 1 次命中，位于 **Makefile 配方文本被 echo 的行**（日志第 15 / 18 行），不是测试结果；判据以 `[all tests passed]` + exit 0 为准。<br>产物时间戳：`build/bridge/bridge.o 19984 B @ 13:18:06`；`build/liblvmps.a 687078 B @ 13:18:12`；`build/test_bridge.exe 498500 B @ 13:18:17`；25 个 `build/neg_bridge_*.exe` @ 13:18:51–13:19:03。<br>`nm -u build/bridge/bridge.o` = **`lv_arena_alloc` / `memset` / `strcmp` / `strlen`**（无 `malloc` / `free` / `calloc` / `realloc`；`memcpy` 在 -O2 内联）。<br>`nm --defined-only` 恰为 10 个符号：9 个 `bridge.h` 函数 + `lv_bridge__inject`（测试专用）；无越界定义、无与其它包撞名。 |
| `不变量覆盖` | **§14.2 I2（句柄失效只返回码，绝不崩溃）**：载体 = `lv_bridge_handle_syntactically_ok` + 两个搬运入口的 `E_STALE_HANDLE` 出口；判法 = NULL / 全零 / `resource_id==0` / `gen==0` 四类句柄一律 `E_STALE_HANDLE` 且语言侧 retain/release 不被调用；负例 `neg_bridge_zero_handle`；空指针面在单测 `test_create_and_observers`。<br>**§14.2 I3（桥不得分配交还给内核的内存）**：载体 = 本层**无任何分配入口**，槽位与语言名只在 create 时从 arena 取；判法 = create 之后 register/attach/transfer/detach/check/count/`lang_at` 前后 `lv_arena_used` 不变 + `nm -u` 无 malloc 族；负例 `neg_bridge_hot_path_alloc`。<br>**§14.2 I1 的桥侧精神（交付给插件的缓冲区生命周期不超单次调用）**：语言侧每次拿到的只有 `const lv_handle*`（值语义）与不透明 rt；句柄指针不被桥保存、不跨调用复用（桥只保存句柄**值**的引用计数总量，不保存句柄指针）；单测 `test_c2_no_kernel_pointer_reaches_language` 记录语言侧收到的每个指针。<br>**§4.1 D 块 / §1.5.2 R-2（逆必须由内核持有入口）**：载体 = 槽位里保存的 `ops.detach` 入口 + attach/detach 状态机；判法 = 未 attach 不能 detach、重复 detach `E_NOT_READY`、detach 恰好交回 attach 的同一个 rt、失败保持 attached；负例 `neg_bridge_detach_inverse` / `neg_bridge_detach_twice` / `neg_bridge_double_attach` / `neg_bridge_ops_failure_no_state`。**逐效果逆登记在本层无载体**（与 B8-a 的 G-B8-1 同族，见「未完成 3」）。<br>**§13.0 三态不降格**：载体 = `lv_bridge_check_constraints` 的 UNDECIDABLE / PROBLEM / LEGAL 三出口；判法 = 输入缺失/对象不存在 -> UNDECIDABLE（不降格为 PROBLEM 或 LEGAL），三约束载体被破坏 -> PROBLEM，否则 LEGAL；负例 `neg_bridge_constraint_c1/c2/c3`。<br>**§14.7 错误码闭集**：载体 = `lv_bridge_rc_in_closed_set` + 归一化；判法 = 语言侧返回 7 / 200 归一化为 `E_INTERNAL`，闭集内失败码原样透传；负例 `neg_bridge_out_of_set_code`。<br>**规格 S4.4 哑桥三约束**：C1/C2/C3 的载体与运行时见证见 §3.4；负例 `neg_bridge_constraint_c1/c2/c3` + 单测 `test_c1_type_witness` / `test_c2_no_kernel_pointer_reaches_language`。 |
| `违规样例` | **25 个必失败样例，全部实测「隔离运行 exit 1 / 全量 `OK: failed as expected`」；每个都在对应变异体下被检出（目标负例 exit 0）**：见 §2 表逐条列出（4 个必填项缺失、1 个重复注册、1 个未注册语言、1 个搬运不 retain、1 个有引用 detach、1 个未 attach 搬运、1 个重复 detach、1 个 detach 逆身份、**3 个三约束注入**、以及 11 个附加检查：语言名身份、按值拷贝、重复 attach、无配对搬出、零句柄、闭集外码、容量满、热路径分配、ops 失败零状态、语言名入参域、记账饱和）。 |
| `未完成` | 1. **真实 CPython 绑定不在本包范围**（本环境无 CPython 头）：本层把「与语言无关的部分」全部验证，剩余是语言侧五个函数的可替换实现，见 §0。<br>2. **句柄语义有效性不在本层**（C-I3）：接口没有句柄表参数，只判语法无效（NULL / rid==0 / gen==0）；伪造句柄在桥层被判接受，单测 `test_handle_syntactic_validity` 钉住该边界。<br>3. **逐效果逆登记（R-2/I0）无载体**：本层能强制 attach/detach 的时序成对，不能强制「detach 真的撤销了语言侧全部效果」（与 B8-a C-6/G-B8-1 同族）。<br>4. **「一个语言一个桥」的跨实例唯一性无载体**（G-B8b-3，破坏情况①）：接口无全局注册表、无 destroy；只在单实例内强制。<br>5. **语言侧在 retain/release 之外自持的引用不可见**（G-B8b-4，破坏情况②）：桥只记本语言未归还次数；ops.refcount 按句柄查询且句柄不可枚举。<br>6. **C3/I3 在本接口上没有真实写入路径**（破坏情况③）：没有「语言侧填充内核缓冲区」入口，不能声称验证了 I3 的写入面。<br>7. **独立证伪（`tests/adversarial/adv_bridge_*.c`）不在本包写区**（k-verify 职责）：本报告只声称「搜索范围内未找到反例」（单测 + 25 负例 + 24 变异），不声称「主张成立」。<br>8. **线程安全**：单线程假设（线程模型未定，collab-ledger 待 Owner 裁决 ③），未加原子操作，避免制造「桥已线程安全」的错觉。<br>9. **`lv_bridge_destroy` 缺失**（接口事实，G-B8b-8）：桥与槽位存储绑定 arena，销毁 = 整块 reset/destroy；若在 attach 期间毁 arena，桥持 rt 而语言侧运行时仍在，接口无入口强制「先 detach 再毁 arena」。<br>10. **`tests/unit/test_headers.c` 未包含 `bridge/bridge.h`**（该文件非本包写区）：建议协调者把第 12 个公共头加入头文件冒烟测试；本包 `bridge.c` / `test_bridge.c` 均已包含该头，故 `bridge.h` 已进入构建基线。<br>**接口内**：9 个函数全部实现，无占位、无 TODO、无桩；`nm -u` 无 malloc 族。 |
| `降级说明` | **D-1（capacity 取值域）**：`lv_bridge_create` 对 `a==NULL` / `capacity==0` / `capacity>0xFFFFF` 返回 NULL；register 满额返回 `E_ARENA_FULL`（沿用 handle/registry/host 的 0xFFFFF 与「表容量满用 E_ARENA_FULL」惯例；规格未写，G-B8b-2）。<br>**D-2（注册入参码选择）**：`b==NULL` 或 `ops==NULL` -> `E_INTERNAL`；`lang` 为 NULL/空串/≥64 字节 -> `E_INTERNAL`（bridge.h 字面只写了 NULL/空串，超长按 G21 的 63+NUL 口径补）；必填项缺失 / 重复语言 -> `E_TYPE_MISMATCH`；满额 -> `E_ARENA_FULL`（G-B8b-9 登记「同一函数两类不成立用不同码」的依据未写）。<br>**D-3（注册按值拷贝）**：`ops` 结构按值拷入槽位，语言名复制进槽位并由 `ops.lang` 指回；注册后调用方改/释放表或名字缓冲区不影响桥。这是「结构上做不到悬垂指针」的一次应用，负例 `neg_bridge_ops_aliasing` 钉住。<br>**D-4（attach 失败零状态）**：`ops.attach` 用**本地临时量**接收 rt，成功后才写槽位；失败不落半成品、可原地重试。`ops` 返回闭集外码归一化为 `E_INTERNAL`（D-8）。<br>**D-5（搬运时序与记账）**：句柄语法无效 -> `E_STALE_HANDLE`（**先于**生命周期门，I2 优先）；目标语言未注册 -> `E_TYPE_MISMATCH`；未 attach -> `E_NOT_READY`；`retain/release` 失败不记账、不改状态；`transfer_out` 无在途账 -> `E_NOT_READY`（拒绝把语言侧计数减成负）；`outstanding==UINT32_MAX` 时 `transfer_in` 显式拒绝且**不调语言侧**（D-12，饱和不回绕，D-021 同法）。<br>**D-6（detach 三态门）**：未注册 -> `E_TYPE_MISMATCH`；未 attach 或有在途引用 -> `E_NOT_READY`；`ops.detach` 失败 -> 保持 attached（逆未完成），可重试。<br>**D-7（语言名身份）**：逐字节精确匹配、大小写敏感、不做前缀/子串/折叠；长度 [1,63] 字节（G-B8b-10）。<br>**D-8（错误码归一化）**：语言侧是外部代码，闭集外返回值归一化为 `E_INTERNAL`（与 B8-a D-6 同法）；闭集内失败码原样透传。<br>**D-9（check_constraints 判定域）**：`b==NULL` / `lang==NULL` / 未注册语言 -> `TRI_UNDECIDABLE`（输入缺失或对象不存在，不降格）；三载体破坏 -> `TRI_PROBLEM`；否则 `TRI_LEGAL`。PROBLEM 正常路径不可达（注册门已挡住），仅白盒注入可达 —— 与 B8-a `lv_host_consistency` 同法。<br>**D-10（线程）**：单线程假设。<br>**D-11（测试专用内部符号）**：`lv_bridge__inject` 非 static、不进公共头、不是 ABI 面，用于构造三约束的违反态；与 B8-a 的 `lv_host__inject_state` 同法同裁定，可随测试重命名/删除。<br>**D-12（记账饱和）**：见 D-5。饱和不是约束违反（check 仍 LEGAL），但 transfer_in 拒绝、detach 仍被拒。<br>**D-13（refcount 可选）**：`ops.refcount` 是观测钩子，本层不消费；设为必填会是一条无必要的约束（方法论「极小性」，见 §5 C-I1 附注）。语言侧建议实现，供诊断/测试使用。<br>**D-14（attach 的 out 参数残余暴露）**：`attach(void **out_rt)` 传给语言侧的是内核栈上的可写指针；本实现用本地临时量把损害限制在「单次调用内」，但**语言侧可以保存该指针并在返回后写它**——类型系统不能阻止，属 C2 的残余洞（§3.4 / §5 C-I4），真实绑定必须立即拷贝并丢弃该指针。<br>**D-15（观测口径）**：`lv_bridge_count` 返回**已注册语言数**（不是容量）；`lv_bridge_lang_at(i)` 按**注册序**遍历，越界返回 NULL；空入参（NULL 桥）返回 0 / NULL。规格未写（G-B8b-7）。 |

---

## 2 判据覆盖表（派单表逐条 -> 实现 -> 单测 -> 负例）

| # | 判据（派单原文） | 实现 | 单测 | 必须失败的负例 |
|---:|---|---|---|---|
| 1 | ops 任一必填为 NULL 即拒绝注册 | `lv_bridge_register`（`E_TYPE_MISMATCH`） | `test_register_required_members`（4 项各断言 + 计数不变 + 无半成品） | `neg_bridge_ops_null_attach` / `_detach` / `_retain` / `_release`（各一条） |
| 2 | 同一语言重复注册被拒（一个语言一个桥） | `lv_bridge_register` 的 `lv_bridge_find` 门 | `test_register_duplicate_language`（首个注册仍生效、后表不覆盖） | `neg_bridge_duplicate_lang` |
| 3 | 目标语言未注册 -> `E_TYPE_MISMATCH` | `transfer_in/out` 的查找门 | `test_transfer_prerequisites` | `neg_bridge_unregistered_lang` |
| 4 | 搬运成功即 retain（引用计数 +1） | `transfer_in` 调一次 `ops.retain`；`transfer_out` 调一次 `ops.release` | `test_transfer_increments_refcount`（同句柄两次搬入 -> 2；搬出 -1；到零释放） | `neg_bridge_transfer_no_retain` |
| 5 | detach 时仍有引用 -> `E_NOT_READY`，不静默丢弃 | `lv_bridge_detach` 的 `outstanding` 门 | `test_detach_with_outstanding_refs`（跨句柄不平衡也不放行） | `neg_bridge_detach_with_refs` |
| 6 | detach 是 attach 的逆 | 状态机 attach/detach 成对 + rt 身份 + 失败保持态 | `test_attach_detach_inverse` / `test_ops_failure_no_state` | **`neg_bridge_detach_inverse`**（逆接同一 rt、可往返）、`neg_bridge_transfer_before_attach`、`neg_bridge_detach_twice` |
| 7 | 三约束 check 返回三态 | `lv_bridge_check_constraints` 三载体 + 三态 | `test_check_constraints_three_state`（三值全覆盖 + 注入） | `neg_bridge_constraint_c1` / `_c2` / `_c3`（构造违反某一约束的注册） |
| 附 A | 语言名是身份（不别名化） | `strcmp` 精确匹配 | `test_register_duplicate_language` | `neg_bridge_lang_identity` |
| 附 B | 注册按值拷贝（无调用方内存依赖） | 槽位内拷贝 ops + name | `test_register_copy_semantics` | `neg_bridge_ops_aliasing` |
| 附 C | attach 只能成功一次 | `attached` 门 | `test_attach_detach_inverse` | `neg_bridge_double_attach` |
| 附 D | 无配对搬出必须拒绝 | `outstanding==0` 门 | `test_transfer_prerequisites` | `neg_bridge_release_unbalanced` |
| 附 E | 句柄无效 -> `E_STALE_HANDLE`（可判定部分） | `lv_bridge_handle_syntactically_ok` | `test_handle_syntactic_validity` | `neg_bridge_zero_handle` |
| 附 F | 错误码闭集（外部返回值归一化） | `lv_bridge_rc_in_closed_set` | `test_ops_failure_no_state` / `test_ops_failure_no_credit` | `neg_bridge_out_of_set_code` |
| 附 G | 容量满显式拒绝、不淘汰旧项 | `count >= capacity` 门 | `test_register_capacity` | `neg_bridge_capacity_full` |
| 附 H | 热路径零分配（C3 载体） | 无分配入口 | `test_zero_alloc_hot_path` | `neg_bridge_hot_path_alloc` |
| 附 I | ops 失败不得半成品/不得记账 | 失败路径零状态 | `test_ops_failure_no_state` / `test_ops_failure_no_credit` | `neg_bridge_ops_failure_no_state` |
| 附 J | 语言名入参域（NULL/空/超长） | `lang` 校验 | `test_register_language_name` | `neg_bridge_empty_lang` |
| 附 K | 记账饱和不回绕（D-021 同族） | `UINT32_MAX` 门 | `test_outstanding_saturation` | `neg_bridge_refcount_saturation` |

**每条检查都配了必须失败的负例**：上表 7 项派单判据 + 11 项附加判据 = 18 类检查，对应 25 个负例文件
（其中必填项 4 条、三约束 3 条按项拆分）。

---

## 3 一个必须做的结构证明：为什么「类型上不可能」比「约定不要做」强

> 派单要求：`lv_bridge_ops` 的函数表里没有任何语言对象指针参数 —— 这不是约定，是类型上不可能。
> 说明这对应哑桥三约束的哪一条，以及为什么「类型上不可能」比「约定不要做」强。

### 3.1 对应哪一条约束

**S4.4 哑桥约束一：只做句柄搬运，不做语义解释。**

理由（规格原文）：否则内核变成「理解所有语言」的怪物。本层的结构实现是：跨语言边界上**唯一的数据类型**
是 `lv_handle`（§7.3 的 24 字节值）与标量，协议表里没有任何**具名语言对象类型**。

### 3.2 类型论证

`lv_bridge_ops` 六个成员的形状（bridge.h:22–29）：

```c
const char *lang;                       /* 标量指针：身份字符串 */
lv_err (*attach)(void **out_rt);        /* 只收「语言自己的运行时槽」 */
lv_err (*detach)(void *rt);             /* 只收「语言自己的运行时」 */
lv_err (*retain)(const lv_handle *h);   /* 只收句柄 */
lv_err (*release)(const lv_handle *h);  /* 只收句柄 */
uint32_t (*refcount)(const lv_handle *h); /* 只收句柄，返回标量 */
```

「顺手解释语义」需要一个前提：**内核侧存在能把 rt 解释成语言对象的类型**。
这个前提在本层不成立，有三个可复核的证据：

| # | 证据 | 复核方法 |
|---:|---|---|
| 1 | `bridge.c` / `bridge.h` / `lv_mps.h` 不包含任何语言头（Python.h 等），编译单元里**没有 PyObject / PyThreadState 等类型的声明** | `grep -n "#include" src/bridge/bridge.c` |
| 2 | `bridge.c` 里 `rt` 的全部出现只有 3 类用途：存进槽位 / 作为 attach 的 out 参数（本地临时量）/ 作为 detach 的实参；**没有解引用、没有 cast、没有按 rt 分支** | `grep -n "\brt\b" src/bridge/bridge.c`（15 行命中，全部落在注释、结构体字段、赋值、传参） |
| 3 | 语言对象一旦要进入内核逻辑，必须写出 `(PyObject *)rt` 这类 cast —— 目标类型不存在，**编译直接失败**；要让它存在必须修改 `bridge.h` 引入语言头，而那会把「一个语言一个桥」降级成「内核集成所有语言」（S4.4 要防的正是这个） | 单测 `test_c1_type_witness`：`sizeof(lv_bridge_ops) == 6*sizeof(void*)` 的静态断言 + 五个函数指针签名的编译期见证 |

### 3.3 为什么「类型上不可能」强于「约定不要做」

| 维度 | 约定不要做 | 类型上不可能 |
|---|---|---|
| 谁在检查 | 人（评审、注释、测试） | 编译器（每次构建、每个调用点） |
| 失效方式 | 忘一次就中招；新成员复制旧注释继续错 | 写不出代码；要写必须先改冻结头 |
| 静默性 | 违反时系统照常运行（假绿） | 违反时编译失败（响亮） |
| 可审计性 | 需要人工逐行读 | 一条 `sizeof` 断言 + 一条 `grep` 就够 |

规格 §16.7 的原话：「**结构上做不到」强于「约定不要做」——两者的强度差一个数量级。**
本层的「结构上做不到」是：不是我们承诺不解释语言对象，而是**本翻译单元里没有能承载语言对象的类型**。
一旦有人试图引入，构建立刻红，且必须走 `bridge.h` 的接口变更流程（共享头，冻结面）。

### 3.4 证明边界（不扩大保证）

「类型上不可能」只覆盖**语言对象进入内核逻辑**这一件事，不是万能保证。以下三点必须写进边界，
否则就是把证明说强了（与 B5 的 U-12 裁定同一条纪律：不扩大保证）：

1. **rt 就是一个语言对象指针**（不透明）。所以 bridge.h:19–21 的「没有任何语言对象指针」**字面为假**，
   准确命题是「没有任何**具名/可解释**的语言对象类型；唯一跨边界的语言指针是不透明 `void*`，
   内核侧对它只做原样回传」。已在 §5 记为 **C-I1**，建议 bridge.h 改措辞。
2. **C2 的残余洞**：`attach(void **out_rt)` 把内核栈上的**可写指针**交给语言侧。类型不阻止语言侧保存它
   并在返回后写（本实现用本地临时量把损害限制在单次调用内，见 D-4 / D-14）。这是 C2
   「不直接持有内核指针」在本接口上的残余暴露，已在 §5 记为 **C-I4**。
3. **C3 的实例面不存在**（破坏情况③）：本接口没有「语言侧往内核给的缓冲区写」的入口，
   所以 C3 成立的原因是**没有写入路径**，不是因为有检查。`check_constraints` 的 LEGAL 只表示
   三个载体存在，**不表示任何写入发生过**（单测证明 LEGAL 时语言侧写入次数 = 0）。

C2 的运行时见证（单测 `test_c2_no_kernel_pointer_reaches_language`）：桩运行时记录它收到的每个指针参数，
断言其中没有 `lv_bridge*` 或 `lv_arena*` 的地址，且 detach 收到的 rt 与 attach 交出的完全相同（身份，不是替换）。

---

## 4 生命周期与引用计数协议（实现口径）

### 4.1 状态机（2 态 × 4 操作）

| 操作 \ 当前态 | detached（未 attach） | attached |
|---|---|---|
| `lv_bridge_attach` | `LV_OK` -> attached（调一次 `ops.attach`） | `E_NOT_READY` |
| `lv_bridge_detach` | `E_NOT_READY` | 在途账为 0：`LV_OK` -> detached（调一次 `ops.detach`）；否则 `E_NOT_READY` |
| `lv_bridge_transfer_in` | `E_NOT_READY` | `LV_OK`（调一次 `ops.retain`，记账 +1） |
| `lv_bridge_transfer_out` | `E_NOT_READY` | 账 > 0：`LV_OK`（调一次 `ops.release`，记账 -1）；否则 `E_NOT_READY` |

目标语言未注册：四个入口一律 `E_TYPE_MISMATCH`。句柄语法无效：两个搬运入口一律 `E_STALE_HANDLE`。

### 4.2 记账规则的唯一解

桥**只记每个语言的「未归还搬运次数」**（`outstanding`），不记「哪一笔对应哪个句柄」——
句柄是 24 字节值，接口没有容量参数让桥保存「句柄集合」，而句柄级配对是语言侧 `ops.release` 的天然义务
（它自己按句柄维护引用计数）。由此得到三条可测性质：

| # | 性质 | 判据 |
|---:|---|---|
| 1 | 搬运成功即 +1 / 搬出成功即 -1 | 语言侧 `refcount` 计数与桥侧记账同步；负例 `neg_bridge_transfer_no_retain` |
| 2 | 有在途账时 detach 必被拒，不静默丢弃 | 负例 `neg_bridge_detach_with_refs` |
| 3 | 无在途账的搬出必被拒，不把语言侧减成负 | 负例 `neg_bridge_release_unbalanced` |

**句柄错配的处置**（已知边界，G-B8b-5）：桥把 `release` 转给语言侧，由语言侧拒绝并透传错误，桥侧账不减少。
单测 `test_transfer_increments_refcount` 末尾钉住：h1 已归零但 h2 仍有一笔在途时，对 h1 的第三次搬出返回
语言侧的 `E_STALE_HANDLE`（而不是桥层编造一个「配对失败」），detach 仍因 h2 那笔被拒。

### 4.3 饱和与不变量

`outstanding` 到 `UINT32_MAX` 后**不 +1 回绕**，而是显式拒绝 `transfer_in`（`E_ARENA_FULL`）且不调语言侧。
理由与 D-021 相同：回绕会把「有在途引用」变成「没有在途引用」，让 detach 从不可达变成可放行 ——
**非空被回绕成空**正是要防的假绿方向。负例 `neg_bridge_refcount_saturation`。

---

## 5 接口注释与规格原文逐条核对（派单硬纪律 4）

> 方法：逐行读 `src/bridge/bridge.h` 的注释，与 `docs/spec/LV-MPS-ENG-SPEC-001@v1.2` 原文
> （S4.4，行 623–637；§14.2，行 2064–2075；§13.0，行 1831–1871；§7.3，行 1026–1045；§7.7，行 1091–1106；
> §1.5.2，行 242–268；§16.7，行 2370–2382）及 `PROJECT.md` 10.3 对照。
> 判定分四类：**矛盾 / 不可执行 / 缺口（语义或取值域） / 已确认一致**。本包只上报，不改共享头。

### 5.1 不一致（C-I1 – C-I4）

| # | 接口注释原文（位置） | 规格原文（行号） | 判定 |
|---:|---|---|---|
| **C-I1** | 「故意只有句柄与标量，**没有任何语言对象指针** —— 这就是哑桥三约束之一『只做句柄搬运，不做语义解释』的结构实现」（bridge.h:19–21） | S4.4 约束一「只做句柄搬运，不做语义解释」（631） | **措辞与事实不符（可修正）**：`attach(void **out_rt)` / `detach(void *rt)` 的 `rt` 就是语言侧对象指针（不透明 `void*`）；`lang` 也不是句柄而是字符串。结构上成立的准确命题是「没有**具名/可解释**的语言对象类型 + 唯一跨边界语言指针只做原样回传」。另：`refcount` 是「语义观测」而非「句柄搬运」，与「表里只有句柄搬运」的说法也不一致。**建议**：改成「没有任何具名语言对象类型；唯一的跨边界语言指针是不透明 `void* rt`，内核侧不解引用、不 cast、只原样交回」。 |
| **C-I2** | 「搬运成功即 retain 一次（**引用计数 +1**）」（bridge.h:40–44，注释同时覆盖 `transfer_in` 与 `transfer_out` 两个声明） | S4.4 只说「桥负责跨语言资源的所有权转移」（635），未给引用计数方向 | **自相矛盾**：若字面套用到 `transfer_out`，引用计数只增不减 -> `detach` 永远不可达，协议不可用。实现取舍：`transfer_in` 调 `ops.retain`（+1）、`transfer_out` 调 `ops.release`（-1）（D-5）；**注释必须按方向写清**，否则「retain 一次」会被读成两个方向都 +1。 |
| **C-I3** | 「句柄无效 -> `E_STALE_HANDLE`」（bridge.h:41，适用于 `transfer_in` / `transfer_out`） | §7.3「校验：存在 且 epoch 匹配 且 gen 匹配 -> 有效」（1037）；§14.2 I2「任何句柄失效 -> 返回 E_STALE」（2069） | **不可执行（接口缺参数）**：两个搬运函数的签名只有 `(lv_bridge*, const char*, const lv_handle*)`，**没有 `lv_handletab*`**；「存在/epoch 匹配/gen 匹配」全都要句柄表才能判。本层只能判语法无效（NULL / `resource_id==0` / `gen==0`，依据 handle.c 的 0 哨兵与 `LV_HT_GEN_INIT==1`），其余按 §13.0 属「外部状态不可得」= **不可判**。单测 `test_handle_syntactic_validity` 明确钉住「伪造句柄会被接受」，防止有人误以为桥层校验过语义有效性。**建议**：给接口加句柄表参数，或把「语义有效性由调用方/真实绑定负责」写进契约。 |
| **C-I4** | 「C2 不持内核指针：**桥侧拿到的只有 lv_handle 与自己的 rt**」（bridge.h:51–55） | S4.4 约束二「**只通过内核协议交互，不直接持有内核指针**」（632） | **转写丢合取项 + 主语错位 + 漏写残余暴露**：(a) 丢了「只通过内核协议交互」；(b) 原文主语是「桥不持内核指针」，注释改写成「桥侧拿到的东西清单」（主语变成语言侧，方向反了）；(c) 未写 `attach(void **)` 把内核侧可写指针交给语言侧的残余暴露（§3.4 第 2 条、D-14）。 |

### 5.2 缺口（G-B8b-1 – G-B8b-10，编号由协调者分配）

| 建议编号 | 位置 | 缺口 | 本包处理 |
|---|---|---|---|
| **G-B8b-1** | bridge.h:34 | 「ops 任一**必填项**为 NULL」未列举哪些必填；`refcount` 若必填则本层无消费者（冗余约束，违反极小性） | 取 `{attach,detach,retain,release}` 必填、`refcount` 可选（D-13）；单测把「缺 refcount 仍必须能注册/attach/搬运」钉成断言 |
| **G-B8b-2** | bridge.h:37 | `lv_bridge_create` 的 `capacity` 上下界、0 语义未定义 | 0 与 >0xFFFFF 返回 NULL；满额 `E_ARENA_FULL`（D-1，G26/G27 同族） |
| **G-B8b-3** | S4.4:625 / bridge.h:36 | 「一个语言一个桥」是**全局**（内核内）性质，但接口只有实例内去重、无 destroy、无全局注册表 | 只在单实例内强制；跨实例唯一性登记为调用方义务（G9「一个 epoch 一个池」同族）；见破坏情况① |
| **G-B8b-4** | bridge.h:46–49 | 「detach 前必须**所有引用计数**归零」的观测面未定：语言侧 refcount 是按句柄的，桥的句柄集合不可枚举 | 只强制桥侧搬运记账归零；语言侧自持引用不可见，见破坏情况② |
| **G-B8b-5** | bridge.h:43–44 | `transfer_out` 是否必须与某次 `transfer_in` 的同句柄配对未写 | 桥只记总数、不判配对；错配由语言侧 `ops.release` 拒绝并透传（§4.2） |
| **G-B8b-6** | bridge.h:55–56 | 「可测的部分」未定义：三约束哪些部分在运行时判、PROBLEM 的判定域是什么 | D-9 定义三载体 + 三态判定域；PROBLEM 仅白盒注入可达 |
| **G-B8b-7** | bridge.h:58–59 | `count` 是「已注册数」还是「容量」；`lang_at` 的序与越界行为未定 | 已注册数；注册序；越界返回 NULL（D-15） |
| **G-B8b-8** | bridge.h（全文件） | 无 `lv_bridge_destroy`；桥槽位与语言名绑定 arena，无入口强制「先 detach 再毁 arena」 | 生命周期 = arena（与 B8-a host 同构）；边界登记 |
| **G-B8b-9** | bridge.h:35–36 | 同一函数内两类「注册不成立」用不同码（lang 非法 -> E_INTERNAL；必填缺失/重复 -> E_TYPE_MISMATCH）的依据未写；容量满、未注册语言的码选择依据也未写 | 按字面 + 项目惯例落地（D-2 / D-8），登记 |
| **G-B8b-10** | S4.4 / bridge.h:23 | 语言标识（`lang`）的语法、大小写、字符集、长度上限均未定义 | 逐字节精确匹配、大小写敏感、[1,63] 字节（D-7） |

### 5.3 已核对一致（不多报）

- bridge.h:3「依据：规格 S4.4（一个语言一个桥，桥在内核态）」—— S4.4:625 原句「一个语言一个桥，桥必然在内核态」，**引用准确**；桥实现在 `src/bridge/bridge.c`（编译进内核库 `liblvmps.a`），核态位置成立。
- bridge.h:12「类型只在此声明一次（S15.9）」—— `lv_bridge_ops` 只在 bridge.h 声明，`lv_handle` / `lv_err` / `lv_tri` / `lv_arena` 复用 `lv_mps.h`，无另立，**符合 §15.9**。
- bridge.h:24–28 的五个函数签名与「语言侧必须实现的函数表」自洽；`lv_bridge_ops` 的成员顺序/类型与桩实现完全一致（编译期见证）。
- 空指针 / 未知语言只返回码不崩溃（I2 的空指针面）与 B8-a、B1 的既有口径一致。
- 三态名称取 `lv_tri_name` 的论域值（LEGAL/PROBLEM/UNDECIDABLE），不另立拼写（§15.9）。
- 错误码全部取自 §14.7 闭集；语言侧返回值归一化与 B8-a D-6 同法。

---

## 6 变异测试记录（24/24 检出；对照组负例全部仍绿）

> 判据（派单）：删掉一条关键检查 -> 对应用例变红，且对照组负例仍绿。
> 每组变异体单独编译，未落仓库（`%TEMP%\b-bridge-mut\`）；三列含义：unit = 单测必须红（exit≠0），
> target = 目标负例必须 exit 0（检出），control = 无关负例必须 exit 1（仍绿）。

| 变异体 | 删/改的关键检查 | 单测 | 目标负例（exit 0 = 检出） | 对照负例（exit 1 = 仍绿） |
|---|---|---|---|---|
| M01 | attach 必填项 NULL 检查 | RED（**0xC0000005**） | `neg_bridge_ops_null_attach` DETECTED | `_null_detach` GREEN |
| M02 | detach 必填项 NULL 检查 | RED（**0xC0000005**） | `neg_bridge_ops_null_detach` DETECTED | `_null_attach` GREEN |
| M03 | retain 必填项 NULL 检查 | RED（**0xC0000005**） | `neg_bridge_ops_null_retain` DETECTED | `_null_release` GREEN |
| M04 | release 必填项 NULL 检查 | RED（**0xC0000005**） | `neg_bridge_ops_null_release` DETECTED | `_null_retain` GREEN |
| M05 | 重复语言检查 | RED | `neg_bridge_duplicate_lang` DETECTED | `_unregistered_lang` GREEN |
| M06 | transfer_out 无在途账检查 | RED | `neg_bridge_release_unbalanced` DETECTED | `_detach_twice` GREEN |
| M07 | detach 在途引用检查 | RED | `neg_bridge_detach_with_refs` DETECTED | `_detach_twice` GREEN |
| M08 | detach 未 attach 检查 | RED | `neg_bridge_detach_twice` DETECTED | `_transfer_before_attach` GREEN |
| M09 | transfer 未 attach 检查 | RED | `neg_bridge_transfer_before_attach` DETECTED | `_double_attach` GREEN |
| M10 | transfer_in 不调 `ops.retain` | RED | `neg_bridge_transfer_no_retain` DETECTED | `_ops_null_attach` GREEN |
| M11 | detach 不调 `ops.detach`（逆不执行） | RED | `neg_bridge_detach_inverse` DETECTED | `_ops_null_attach` GREEN |
| M12 | `check_constraints` 所有 PROBLEM 分支降为 LEGAL | RED | `neg_bridge_constraint_c1` DETECTED | `_ops_null_attach` GREEN |
| M13 | C1 载体检查（retain/release 非空） | RED | `neg_bridge_constraint_c1` DETECTED | `_constraint_c2` GREEN |
| M14 | C2 载体检查（detached 不得持 rt） | RED | `neg_bridge_constraint_c2` DETECTED | `_constraint_c1` GREEN |
| M15 | C3 载体检查（arena 非空） | RED | `neg_bridge_constraint_c3` DETECTED | `_constraint_c1` GREEN |
| M16 | 句柄语法有效性检查 | RED（**0xC0000005**） | `neg_bridge_zero_handle` DETECTED | `_unregistered_lang` GREEN |
| M17 | 闭集外返回码归一化 | RED | `neg_bridge_out_of_set_code` DETECTED | `_ops_null_attach` GREEN |
| M18 | 语言名按值拷贝 | RED | `neg_bridge_ops_aliasing` DETECTED | `_ops_null_attach` GREEN |
| M19 | 容量门（改为返回 LV_OK） | RED | `neg_bridge_capacity_full` DETECTED | `_duplicate_lang` GREEN |
| M20 | 重复 attach 检查 | RED | `neg_bridge_double_attach` DETECTED | `_detach_twice` GREEN |
| M21 | attach 失败时提前提交 rt/attached | RED | `neg_bridge_ops_failure_no_state` DETECTED | `_detach_twice` GREEN |
| M22 | 热路径零分配（在 transfer_in 里分配 arena） | RED | `neg_bridge_hot_path_alloc` DETECTED | `_ops_null_attach` GREEN |
| M23 | 语言名入参域（空/超长） | RED | `neg_bridge_empty_lang` DETECTED | `_ops_null_attach` GREEN |
| M24 | 记账饱和门（删掉后回绕） | RED | `neg_bridge_refcount_saturation` DETECTED | `_ops_null_attach` GREEN |

**为什么 M01–M04 / M16 的单测是崩溃（0xC0000005）仍然是有效检出**：这四组变异删掉的正是「必填项/句柄有效性」
门，于是测试（和任何调用方）会把 NULL / 非法句柄交给语言侧，桩运行时按下标写入 -> 空指针解引用。
这恰好说明**缺失检查直接打开了 I2「绝不崩溃」的崩溃面**，不是「测试写法问题」；
判据仍按三列：单测非 0（红）+ 目标负例 0（定向检出）+ 对照负例 1（未整体损坏）三项同时成立。

**为什么必须有对照组**：只证明「变异后目标负例 exit 0」不足以排除「变异把整个桥搞坏了」的替代解释；
对照负例在同样变异体下仍 exit 1，证明失败是**定向的**（B2-a / B7-a / B8-a 同法，已成本项目惯例）。

**变异覆盖与检出一览**：24/24 检出（目标负例 exit 0），对照组 24/24 仍绿（exit 1），单测 24/24 变红。

---

## 7 本设计会破坏的三种情况

### ① 「一个语言一个桥」在跨实例层面不可强制 —— 两个桥可以各自注册同一语言

**触发**：`lv_bridge_create` 被调用两次，两个桥各注册 `"python"`。两次都成功（`lv_bridge_count` 各为 1）。
**后果**：同一个语言在进程内出现两个桥、两份运行时 rt、两套引用计数；同一 `lv_handle` 可以在两个桥里各搬一次，
语言侧计数与内核侧所有权账分裂。S4.4 的「一个语言一个桥」是内核级全局性质，本接口只在**实例内**强制。
**为什么本层补不上**：唯一的结构办法是全局注册表，但接口**没有 destroy**（G-B8b-8），
全局注册表会无界增长且无法注销（一个语言一生只注册一次，换桥即泄漏）；这属于接口扩展，
不在本包发明。与 G9「一个 epoch 一个池」同族：**调用方义务，必须写进契约**。
**判据**：两个桥各自注册 `"python"` 均返回 `LV_OK`（单测夹具 `make_bridge` 每次新建桥；注册不共享状态）。
**建议**：登记 G-B8b-3；若将来加 `lv_bridge_destroy`，可同时加进程级语言唯一性门。

### ② detach 前置的「引用归零」只覆盖桥侧搬运记账，语言侧自持引用不可见

**触发**：语言侧在 `ops.retain` 之外自行持有引用（真实 CPython 的典型：解释器对象缓存、循环 GC 引用、
GIL 下的借用引用升级）。桩里可以直接演示：桩在内部额外保存一份引用（不经 `ops.retain`），
然后 `transfer_in` 一次再 `transfer_out` 一次，桥侧账归零 -> `detach` 返回 `LV_OK`，
**但语言侧仍持有该句柄对象**。
**后果**：`detach` 声称「所有引用归零后关闭运行时」，实际语言侧还有对象指向内核资源；
运行时销毁后这些对象变成悬垂引用。这是桥最典型的资源泄漏，而本层**没有载体**能发现：
桥只记「本语言未归还的搬运次数」，句柄是值类型、桥不保存句柄集合，`ops.refcount` 按句柄查询但没有枚举入口。
**判据**：单测/桩演示（本包未写成正式负例，因为「语言侧私自加引用」不在协议判据内，属真实绑定义务）；
接口暴露见 G-B8b-4。
**建议**：真实绑定必须在 `ops.detach` 内部自己检查语言侧计数（或让 `detach` 失败），
桥层无法代替；契约里应写「引用归零是语言侧义务，桥只保证搬运记账」。

### ③ C3「写入经内核分配器」在本接口上没有实例面 —— I3 既不可被违反也不可被验证

**触发**：`check_constraints` 返回 `TRI_LEGAL` 时，本层**没有任何「语言侧写入」发生过**：
接口不存在「语言侧往内核给的缓冲区写」的入口（这是 I3/I1 唯一会真实出现的场景）。
**后果**：C3 与 I3 在本层成立的原因是**没有写入路径**，不是因为有检查；LEGAL 只证明三个载体（搬运入口、
不持外来指针、有 arena）存在。一旦真实 CPython 绑定需要回填复杂对象（字符串、缓冲区、结构体），
必然新增「填充内核缓冲区」的入口，届时 I3 的全部风险（分配器不一致、越界写、生命周期超调用）
才第一次出现 —— 那时代码已不在本包判据覆盖内。
**判据**：单测 `test_zero_alloc_hot_path`（LEGAL 状态下 `lv_arena_used` 不变）+ `nm -u build/bridge/bridge.o`
（无 malloc 族）+ `test_c2_no_kernel_pointer_reaches_language`（语言侧从未收到内核指针，除 attach 的 out 参数）。
**建议**：真实绑定的缓冲区回填入口必须单独开包验证 I1/I3，不能引用本报告的 LEGAL 作为 I3 已证的依据。

---

## 8 与 B8-a（C 路径）的边界（本报告不假设任何插件行为）

| 项 | C 路径（B8-a，不在本包） | 本包（B8-b） |
|---|---|---|
| 是否需要桥 | **不需要**（同语言同 ABI，桥退化为恒等，D-023/G63） | **需要**（真桥：跨语言所有权转移） |
| 验证对象 | **内核本身**（宿主对插件的行为时序） | **桥这个抽象**（三约束 / 搬运 / 引用计数 / 时序） |
| 关键不变量 | 行为时序、ABI 门、三态闭集（I2、R-2 粗粒度逆） | S4.4 三约束、I1/I2/I3 的桥侧载体、attach/detach 逆 |
| 共享缺口族 | 逐效果逆登记无载体（G-B8-1） | 同族：detach 只保证时序成对，不保证效果撤销（未完成 3） |
| 结论可否外推 | **不能**：C 路径成立不推出桥成立 | **不能**：桥协议成立不推出任何 C 插件行为 |

`PROJECT.md` 10.3 明文「两者验证的东西不同，不能合并」；本报告严格只覆盖 Python 桥的协议层，
未读、未改、未假设 `src/plugin/` 与 `src/meta/`、`src/kernel/` 的插件语义。

---

## 9 规格缺口建议（编号由协调者分配，本包不自行落 `spec-gaps.md`）

| 建议编号 | 位置 | 缺口 | 本包处理 |
|---|---|---|---|
| G-B8b-1 | bridge.h:34 | 「必填项」未列举；refcount 必填会是无消费者的冗余约束 | 4 必填 + refcount 可选（D-13） |
| G-B8b-2 | bridge.h:37 | create 的 capacity 取值域/0 语义 | 0 与超限 NULL；满额 E_ARENA_FULL（D-1） |
| G-B8b-3 | S4.4:625 / bridge.h:36 | 「一个语言一个桥」的跨实例唯一性无载体 | 单实例内强制；其余登记为调用方义务（破坏情况①） |
| G-B8b-4 | bridge.h:46–49 | detach 前置「所有引用计数归零」的观测面 = 语言侧义务 | 只强制桥侧搬运账（破坏情况②） |
| G-B8b-5 | bridge.h:43–44 | transfer_out 的句柄级配对义务未写 | 桥只记总数，错配透传语言侧错误（§4.2） |
| G-B8b-6 | bridge.h:55–56 | 「可测的部分」与 PROBLEM 判定域未定义 | D-9 三载体 + 三态判定域 |
| G-B8b-7 | bridge.h:58–59 | count 语义与 lang_at 的序/越界未定义 | 已注册数 / 注册序 / 越界 NULL（D-15） |
| G-B8b-8 | bridge.h 全文件 | 无 destroy；arena 生命周期与 attach 期重叠无入口强制 | 生命周期 = arena；边界登记 |
| G-B8b-9 | bridge.h:35–36 | 同函数内两类注册失败码不同的依据未写 | 按字面 + 惯例（D-2） |
| G-B8b-10 | S4.4 / bridge.h:23 | 语言标识的语法/大小写/字符集/长度未定义 | 逐字节精确、大小写敏感、[1,63]（D-7） |
| G-B8b-11 | `audit/error-code-registry.md` | 本包新增发射点未登记：`E_TYPE_MISMATCH`（注册缺必填/重复/未注册语言）、`E_NOT_READY`（时序门/在途引用）、`E_STALE_HANDLE`（语法无效句柄）、`E_ARENA_FULL`（容量满/记账饱和/arena 不足）、`E_INTERNAL`（非法入参/闭集外码） | 本包不改该文件；建议协调者增记 B8-b 发射点 |

另有 3 条裁决建议随报告提交（不阻塞本包）：

1. **C-I2 的裁决**：把 bridge.h:42 改为「`transfer_in` 成功即 `retain` 一次（+1）；`transfer_out` 成功即 `release` 一次（-1）」。
2. **C-I3 的裁决**：或给两个搬运函数加 `lv_handletab *` 参数（真正可判语义有效性），或在契约里写清「句柄语义有效性不在桥层」。
3. **C-I1 的裁决**：把「没有任何语言对象指针」改成「没有任何具名语言对象类型；唯一跨边界语言指针为不透明 `void*`，只原样回传」。

---

## 10 复核指引（协调者按此逐条复核，不看自述）

1. `mingw32-make clean test` 重跑 -> 期望 **exit 0**、末行 `[all tests passed]`、`unit test_bridge: 350 checks, 0 failed`。
2. 隔离编译 `tests/unit/test_bridge.c src/bridge/bridge.c src/kernel/{arena,errors,handle}.c` -> 期望 exit 0（不依赖其它包在途文件；B1 第 12 轮隔离构建纪律）。
3. `nm -u build/bridge/bridge.o` -> 期望只有 `lv_arena_alloc` / `memset` / `strcmp` / `strlen`（无 malloc 族）。
4. `nm --defined-only build/bridge/bridge.o | grep " T "` -> 期望 10 个符号：`bridge.h` 9 个 + `lv_bridge__inject`。
5. 25 个负例逐个跑 -> 期望全部 **exit 1**；每个负例的期望码在文件头注释中写明。
6. 变异：`%TEMP%\b-bridge-mut\manifest.json` 含 24 组变异体与目标/对照负例；重跑应得 **24/24 检出、对照组全绿**。
7. `git status --porcelain` -> 期望只有本包 27 个新文件 + 本报告，**无共享文件改动**；`mingw32-make lock-check` -> `[lock] free`。
8. 结构证明复核：`grep -n "\brt\b" src/bridge/bridge.c`（15 行，全部是注释/结构体字段/赋值/传参，无解引用无 cast）；
   `grep -n "#include" src/bridge/bridge.c`（只有 `bridge/bridge.h` 与 C 标准头，无语言头）。

# report-B8b 跨语言桥（桩运行时验证）

> **一句话结论**：`src/bridge/bridge.h` 的 **9 个函数符号全部实现**（另有 2 个测试专用内部符号）；
> 派单 7 项判据全部落地，**492 checks**、**28 个必须失败的负例全部如期 exit 1**；
> 本版 **12 组变异全部被检出**且对照组负例仍绿（首版 24 组已随记账重构作废，见 §6）；
> `mingw32-make clean test` **exit 0**（unit 19 / negative 199 / adversarial 48，末行 `[all tests passed]`）。
> **B8v 裁定 U-3 / U-4 已落地**：记账改为按 (lang,handle) 分别记、失败零效果（§11）；
> 接口注释与规格原文核对出 **4 条不一致（C-I1–C-I4）** + **10 条缺口（G-B8b-1–G-B8b-10）**，
> 其中 C-I2（retain 方向）与 C-I3（无句柄表却要求判无效）已被 D-024 采纳并改写契约，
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
| `package` | **B8-b：跨语言桥协议层（桩运行时）**。实现 `src/bridge/bridge.h` 全部 **9 个函数符号**：`lv_bridge_create` / `lv_bridge_register` / `lv_bridge_attach` / `lv_bridge_detach` / `lv_bridge_transfer_in` / `lv_bridge_transfer_out` / `lv_bridge_check_constraints` / `lv_bridge_count` / `lv_bridge_lang_at`。另有 2 个测试专用内部符号：`lv_bridge__inject`（三约束载体注入）与 `lv_bridge__inject_ref_sat`（按句柄记账饱和注入）（非 static、不进公共头、不是 ABI 面，见 D-11）。**B8v 裁定 U-3/U-4 的落地**：记账结构由「每语言一个总数」改为「每 (lang,handle) 一项」，所有 retain/release 失败路径零效果（§11）。 |
| `论域版本` | **DOMAIN-1**（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；引用 `audit/domain-registry.md` 的句柄形态、§13.0 三态、§14.2 I1–I3、§14.7 错误码闭集、S4.4 哑桥三约束；**未新增论域外类型**；**未改任何共享文件**） |
| `可写文件` | **31 个代码/测试文件 + 本报告（共 32 个）**，逐个（行数 / 字节 / SHA256 前 12 位，2026-12-09 15:48 实测）：<br>1. `src/bridge/bridge.c`（**重构**，553 行 / 27202 B / SHA256 `F0FC1D38D790`；U-3/U-4 落地）<br>2. `tests/unit/test_bridge.c`（**扩展**，1272 行 / 56925 B / SHA256 `A4C35C78D42E`，**492 checks**）<br>3–30. **28 个负例**（见 §2 表；`tests/negative/neg_bridge_*.c`，36–118 行 / 1811–5007 B，合计 1965 行 / 93279 B；其中 3 个为本轮新增：`neg_bridge_per_handle_accounting` / `neg_bridge_release_error_zero_effect` / `neg_bridge_ref_table_grow_fail`，1 个重写：`neg_bridge_refcount_saturation`）<br>31. `tests/adversarial/adv_bridge_detach_no_silent_discard.c`（**仅期望值更新**，248 行 / 9905 B / SHA256 `5C23F39DE47A`；攻击构造未改，获协调者授权，见 §11.5）<br>32. `audit/report-B8b.md`（本文件）。<br>**未改动**：`Makefile`、`scripts/`、`src/lv_mps.h`、`src/manifest.h`、`src/kernel/internal.h`、`src/bridge/bridge.h` 及全部 `src/**/*.h`；其余 7 个 `adv_bridge_*.c`（v-b8 写区）零改动。<br>**基线说明**：本包首版交付已由协调者提交为 `109bb02`；本轮 U-3/U-4 增量随并行提交 `705debc` 一并入树（协调者所为），末次单元测试增量（记账表扩容失败用例）仍在工作区。 |
| `命令` | 1. `cd C:/Users/xingg/Desktop/lv-MPS`<br>2. **最终判据（独占窗口）**：`mingw32-make clean test`（2026-12-09 15:45:12–15:47:51，耗时 **159.3 s**）→ `EXIT=0`（跑前 `mingw32-make lock-check` = `[lock] free`，T1/p-host 并行构建期间串行执行）<br>3. 隔离单测（不依赖其它包在途文件）：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_bridge.c src/bridge/bridge.c src/kernel/arena.c src/kernel/errors.c src/kernel/handle.c -o %TEMP%\b-bridge\test_bridge.exe` → exit 0（**492 checks, 0 failed**）<br>4. **28 个负例**逐个隔离编译/运行（同 3 的 CFLAGS）：全部 exit 1<br>5. **8 个 `adv_bridge_*` 独立用例**隔离编译/运行（同 3）：全部 exit 0（含 v-b8 的 80 224 checks 记账差分与 850 checks 往返循环）<br>6. 变异测试（**12 组本版变异**；变异体在 `%TEMP%\b-bridge-mut2\`，未落仓库）：每组编译单元测试 + 目标负例 + 对照负例，跑三次<br>7. `nm -u build/bridge/bridge.o`（5 行未定义符号，无 malloc 族）<br>8. `nm --defined-only build/bridge/bridge.o`（**11 个 `T` 符号** = 9 个接口 + 2 个测试专用内部符号；另有 2 个静态内部函数）<br>9. `git status --porcelain`（清点改动）<br>**窗口与锁**：`[lock] free`；运行后无残留锁；与 t1-sync / p-host 的构建通过 `scripts/build-lock.sh` 串行。 |
| `退出码` | **0**（最终 `mingw32-make clean test`；隔离单测 exit 0；28 个负例全部如期 exit 1；8 个 adv_bridge 全绿；本版变异 12/12 检出、对照组全绿） |
| `产物证据` | 最终运行：**unit 19 / negative 199 / adversarial 48** 全部执行（本包交付 unit 1 个 + **28 个 bridge 负例** + 8 个 bridge 独立用例）；`unit test_bridge: 492 checks, 0 failed`；末行 `[all tests passed]`，`MAKE_EXIT=0`；日志 683 行 / 78090 B（`%TEMP%\b-bridge-final3.log`）。<br>**复核者注意**：日志里 `FAIL: unexpectedly passed` / `BUG FOUND` 各有 1 次命中，位于 **Makefile 配方文本被 echo 的行**（日志第 15 / 18 行），不是测试结果；判据以 `[all tests passed]` + exit 0 为准。<br>产物时间戳：`build/bridge/bridge.o 30654 B @ 15:45:13`；`build/liblvmps.a 710440 B @ 15:45:20`；`build/test_bridge.exe 542055 B @ 15:45:26`；28 个 `build/neg_bridge_*.exe` @ 15:46:01–15:46:13；`build/adv_bridge_*.exe` @ 15:47:22–15:47:24。<br>`nm -u build/bridge/bridge.o` = **`lv_arena_alloc` / `memcpy` / `memset` / `strcmp` / `strlen`**（无 `malloc` / `free` / `calloc` / `realloc`）。<br>8 个 `adv_bridge_*` 独立用例全部 `ADV PASS`：记账差分 80 224 checks、往返循环 850 checks、attach/detach 逆 64、三约束 48、语言身份 69、句柄语法 50、错误反应 60、detach 不静默丢弃 53（U-3 期望值更新后）。 |
| `不变量覆盖` | **§14.2 I2（句柄失效只返回码，绝不崩溃）**：载体 = `lv_bridge_handle_syntactically_ok` + 两个搬运入口的 `E_STALE_HANDLE` 出口；判法 = NULL / 全零 / `resource_id==0` / `gen==0` 四类句柄一律 `E_STALE_HANDLE` 且语言侧 retain/release 不被调用；负例 `neg_bridge_zero_handle`；空指针面在单测 `test_create_and_observers`。<br>**§14.2 I3（桥不得分配交还给内核的内存）**：载体 = 本层**无任何分配入口**，槽位与语言名只在 create 时从 arena 取；判法 = create 之后 register/attach/transfer/detach/check/count/`lang_at` 前后 `lv_arena_used` 不变 + `nm -u` 无 malloc 族；负例 `neg_bridge_hot_path_alloc`。<br>**§14.2 I1 的桥侧精神（交付给插件的缓冲区生命周期不超单次调用）**：语言侧每次拿到的只有 `const lv_handle*`（值语义）与不透明 rt；句柄指针不被桥保存、不跨调用复用（桥只保存句柄**值**的引用计数总量，不保存句柄指针）；单测 `test_c2_no_kernel_pointer_reaches_language` 记录语言侧收到的每个指针。<br>**§4.1 D 块 / §1.5.2 R-2（逆必须由内核持有入口）**：载体 = 槽位里保存的 `ops.detach` 入口 + attach/detach 状态机；判法 = 未 attach 不能 detach、重复 detach `E_NOT_READY`、detach 恰好交回 attach 的同一个 rt、失败保持 attached；负例 `neg_bridge_detach_inverse` / `neg_bridge_detach_twice` / `neg_bridge_double_attach` / `neg_bridge_ops_failure_no_state`。**逐效果逆登记在本层无载体**（与 B8-a 的 G-B8-1 同族，见「未完成 3」）。<br>**§13.0 三态不降格**：载体 = `lv_bridge_check_constraints` 的 UNDECIDABLE / PROBLEM / LEGAL 三出口；判法 = 输入缺失/对象不存在 -> UNDECIDABLE（不降格为 PROBLEM 或 LEGAL），三约束载体被破坏 -> PROBLEM，否则 LEGAL；负例 `neg_bridge_constraint_c1/c2/c3`。<br>**§14.7 错误码闭集**：载体 = `lv_bridge_rc_in_closed_set` + 归一化；判法 = 语言侧返回 7 / 200 归一化为 `E_INTERNAL`，闭集内失败码原样透传；负例 `neg_bridge_out_of_set_code`。<br>**规格 S4.4 哑桥三约束**：C1/C2/C3 的载体与运行时见证见 §3.4；负例 `neg_bridge_constraint_c1/c2/c3` + 单测 `test_c1_type_witness` / `test_c2_no_kernel_pointer_reaches_language`。 <br>**B8v U-3（按 (lang,handle) 分别记账）**：载体 = `lv_bridge_ref` 表 + `lv_bridge_refs_of_lang`；判法 = 每个句柄单独计数，计数到 0 即出表，detach 要求该语言无任何记账项（`in h0 / out h1` 不得抵账）；单测 `test_per_handle_accounting` / `test_ref_table_growth`，负例 `neg_bridge_per_handle_accounting`。<br>**B8v U-4（失败零效果）**：载体 = transfer_in/out 的「先校验（含容量预留）后修改」顺序；判法 = retain/release 返回失败后记账逐项不变、detach 结论不变、修复后可重试；单测 `test_failure_zero_effect`，负例 `neg_bridge_release_error_zero_effect` / `neg_bridge_ops_failure_no_state`。 |
| `违规样例` | **28 个必失败样例，全部实测「隔离运行 exit 1 / 全量 `OK: failed as expected`」；每个都在对应变异体下被检出（目标负例 exit 0）**：见 §2 表逐条列出（4 个必填项缺失、1 个重复注册、1 个未注册语言、1 个搬运不 retain、1 个有引用 detach、1 个未 attach 搬运、1 个重复 detach、1 个 detach 逆身份、**3 个三约束注入**、**U-3 每句柄记账**、**U-4 失败零效果**、**记账表扩容失败**、以及 11 个附加检查：语言名身份、按值拷贝、重复 attach、无配对搬出、零句柄、闭集外码、容量满、热路径分配、ops 失败零状态、语言名入参域、记账饱和）。 |
| `未完成` | 1. **真实 CPython 绑定不在本包范围**（本环境无 CPython 头）：本层把「与语言无关的部分」全部验证，剩余是语言侧五个函数的可替换实现，见 §0。<br>2. **句柄语义有效性不在本层**（C-I3 / G70）：接口没有句柄表参数；实现只判**语法**无效（NULL / rid==0 / gen==0），伪造句柄在桥层被判接受，单测 `test_handle_syntactic_validity` 钉住该边界。**契约措辞差异待裁决**：D-024 后的 bridge.h 写「transfer 只判非 NULL + 目标语言已注册」，而实现与 v-b8 的 `adv_bridge_handle_syntax_priority`（50 checks）都保留语法无效拒绝 —— 两者是否一致需协调者裁决（本包不擅自删检查或改共享头，见 D-18）。<br>3. **逐效果逆登记（R-2/I0）无载体**：本层能强制 attach/detach 的时序成对，不能强制「detach 真的撤销了语言侧全部效果」（与 B8-a C-6/G-B8-1 同族）。<br>4. **「一个语言一个桥」的跨实例唯一性无载体**（G71，破坏情况①）：接口无全局注册表、无 destroy；只在单实例内强制。<br>5. **语言侧在 retain/release 之外自持的引用不可见**（G72，破坏情况②）：U-3 之后桥侧能拒绝**错配搬出**（`in h0 / out h1` 不再泄漏），但语言侧若在 `ops.retain` 之外自行持有引用，桥仍看不见；`ops.refcount` 按句柄查询且句柄不可枚举。<br>6. **C3/I3 在本接口上没有真实写入路径**（破坏情况③）：没有「语言侧填充内核缓冲区」入口，不能声称验证了 I3 的写入面。<br>7. **U-4 的残余**（语言侧部分效果）：语言侧「先 -1 再报错」时，桥侧账保留（零效果成立），但语言侧计数已少 1，桥无法撤销 —— v-b8 的 `adv_bridge_ops_error_reactions` §7 保留该边界；契约已把「失败必须零效果」写成语言侧义务（§11）。<br>8. **记账表 0xFFFFF 项的「到顶」路径未直接构造**（需 2^20 个不同句柄）：测试构造的是同一码路径「扩容分配失败 → E_ARENA_FULL」（负例 `neg_bridge_ref_table_grow_fail`）。<br>9. **独立证伪（`adv_bridge_*`）由 v-b8 交付**：本包只做 1 处期望值更新（授权范围内），不声称「主张成立」，只声称「本包判据 + v-b8 用例在搜索范围内一致」。<br>10. **线程安全**：单线程假设（线程模型由 T1 改造中；本层未加原子操作，不制造「桥已线程安全」的错觉）。<br>11. **`lv_bridge_destroy` 缺失**（G74）：桥与槽位/记账表绑定 arena，销毁 = 整块 reset/destroy；attach 期间毁 arena 的行为接口未定义。<br>12. **`tests/unit/test_headers.c` 未包含 `bridge/bridge.h`**（该文件非本包写区）：建议协调者把第 12 个公共头加入头文件冒烟测试；本包 `bridge.c` / `test_bridge.c` 均已包含该头，故 `bridge.h` 已进入构建基线。<br>**接口内**：9 个函数全部实现，无占位、无 TODO、无桩；`nm -u` 无 malloc 族。 |
| `降级说明` | **D-1（capacity 取值域）**：`lv_bridge_create` 对 `a==NULL` / `capacity==0` / `capacity>0xFFFFF` 返回 NULL；register 满额返回 `E_ARENA_FULL`（沿用 handle/registry/host 的 0xFFFFF 与「表容量满用 E_ARENA_FULL」惯例；规格未写，G-B8b-2）。<br>**D-2（注册入参码选择）**：`b==NULL` 或 `ops==NULL` -> `E_INTERNAL`；`lang` 为 NULL/空串/≥64 字节 -> `E_INTERNAL`；必填项缺失 / 重复语言 -> `E_TYPE_MISMATCH`；满额 -> `E_ARENA_FULL`（G-B8b-9）。<br>**D-3（注册按值拷贝）**：`ops` 与语言名按值拷入槽位；注册后调用方改/释放表或名字缓冲区不影响桥（负例 `neg_bridge_ops_aliasing`）。<br>**D-4（attach 失败零状态）**：`ops.attach` 用本地临时量接收 rt，成功后才写槽位；失败不落半成品、可原地重试；闭集外码归一化（D-8）。<br>**D-5（搬运失败零效果）**：retain/release 失败不记账、不改状态；闭集内失败码透传、闭集外归一化 `E_INTERNAL`；修复后可重试（U-4 落地，§11.3）。<br>**D-6（detach 三态门）**：未注册 -> `E_TYPE_MISMATCH`；未 attach 或**该语言仍有任一 (lang,handle) 记账项** -> `E_NOT_READY`；`ops.detach` 失败 -> 保持 attached（逆未完成），可重试。<br>**D-7（语言名身份）**：逐字节精确匹配、大小写敏感、不做前缀/子串/折叠；长度 [1,63] 字节（G-B8b-10）。<br>**D-8（错误码归一化）**：语言侧是外部代码，闭集外返回值归一化为 `E_INTERNAL`（与 B8-a D-6 同法）；闭集内失败码原样透传。<br>**D-9（check_constraints 判定域）**：NULL/未注册 -> `TRI_UNDECIDABLE`；三载体破坏 -> `TRI_PROBLEM`；否则 `TRI_LEGAL`；PROBLEM 仅白盒注入可达。<br>**D-10（线程）**：单线程假设（T1 改造中，本层不引入原子操作）。<br>**D-11（测试专用内部符号）**：`lv_bridge__inject` / `lv_bridge__inject_ref_sat` 非 static、不进公共头、不是 ABI 面，可随测试重命名/删除（与 B8-a `lv_host__inject_state` 同法）。<br>**D-12（记账饱和）**：按 (lang,handle) 的 count 到 `UINT32_MAX` 后 `transfer_in` 显式拒绝 `E_ARENA_FULL`、不调语言侧；饱和态 detach 仍被拒（负例 `neg_bridge_refcount_saturation`）。<br>**D-13（refcount 可选）**：`ops.refcount` 是观测钩子，本层不消费；设为必填会是无必要的冗余约束（极小性）。<br>**D-14（attach 的 out 参数残余暴露）**：`attach(void **out_rt)` 传给语言侧的是内核栈上的可写指针；本实现用本地临时量把损害限制在单次调用内，但语言侧可保存并回写（C2 的残余洞，§3.4 / C-I4）；真实绑定必须立即拷贝并丢弃。**D-15（观测口径）**：`lv_bridge_count` 返回已注册语言数（不是容量）；`lv_bridge_lang_at(i)` 按注册序遍历，越界返回 NULL；空入参 0/NULL。<br>**D-16（记账表结构，U-3）**：单表 `lv_bridge_ref { pool_epoch, resource_id, gen, type, lang, count }`（32 B/项），初始 16 项（create 时 512 B 从 arena 落位），满则 2 倍扩容，上限 **0xFFFFF** 项，到顶/分配失败 -> `E_ARENA_FULL`；计数到 0 即 swap-remove 出表。扩容发生在 `transfer_in` 新句柄路径且**先于**语言侧调用；旧表块留给 arena 整块回收（不在热路径 free，I1/I3）。<br>**D-17（transfer_out 错配码，U-3）**：目标语言**完全没有**在途记账 -> `E_NOT_READY`（生命周期式拒绝）；该语言有账但此 (lang,handle) 无账 -> **`E_STALE_HANDLE`**（桥层直接拒绝，不调用语言侧 release —— 这正是 U-3 的修复点；v-b8 `adv_bridge_accounting_fuzz` 的独立 oracle 期望同码）。<br>**D-18（句柄语法检查与 D-024 措辞）**：D-024 后契约写「transfer 只判非 NULL + 目标语言已注册」，实现（及 v-b8 用例）保留 NULL / rid==0 / gen==0 的语法拒绝（依据 handle.c 的 0 哨兵与 `LV_HT_GEN_INIT==1`）。两者差异登记为待裁决项（未完成 2）；本包不擅自删检查、不改共享头。 |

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
| 附 L | **U-3 按 (lang,handle) 分别记账**（detach 要求全部句柄归零） | `lv_bridge_ref_find` / `lv_bridge_refs_of_lang` / `lv_bridge_ref` 表 | `test_per_handle_accounting` / `test_ref_table_growth` | `neg_bridge_per_handle_accounting`（宽松语言侧 `in h0 / out h1` 不得让 detach 成功） |
| 附 M | **U-4 失败零效果**（retain/release 失败不改任何计数） | transfer_in/out 的「先校验（含容量预留）后修改」顺序 | `test_failure_zero_effect` | `neg_bridge_release_error_zero_effect` / `neg_bridge_ops_failure_no_state` |
| 附 N | 记账表扩容/容量满显式拒绝（不静默截断、不丢项） | `lv_bridge_refs_reserve` / `lv_bridge_refs_grow` | `test_ref_table_growth` / `test_ref_table_growth_failure` | `neg_bridge_ref_table_grow_fail` |

**每条检查都配了必须失败的负例**：上表 7 项派单判据 + 14 项附加判据 = **21 类检查**，对应 **28 个负例文件**
（其中必填项 4 条、三约束 3 条按项拆分；U-3/U-4 与记账容量各 1 条）。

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
| `lv_bridge_detach` | `E_NOT_READY` | 该语言无任何 (lang,handle) 记账项：`LV_OK` -> detached；否则 `E_NOT_READY` |
| `lv_bridge_transfer_in` | `E_NOT_READY` | `LV_OK`（调一次 `ops.retain`，该句柄记账 +1） |
| `lv_bridge_transfer_out` | `E_NOT_READY` | 该语言无任何账 -> `E_NOT_READY`；有账但此句柄无账 -> `E_STALE_HANDLE`；此句柄有账 -> `LV_OK`（调一次 `ops.release`，-1，到零出表） |

目标语言未注册：四个入口一律 `E_TYPE_MISMATCH`。句柄语法无效：两个搬运入口一律 `E_STALE_HANDLE`（先于生命周期门）。

### 4.2 记账结构（U-3 后：按 (lang,handle)）

| # | 性质 | 判据 |
|---:|---|---|
| 1 | 搬运成功即 +1 / 搬出成功即 -1（按句柄） | 语言侧 refcount 与桥侧记账同步；负例 `neg_bridge_transfer_no_retain` |
| 2 | detach 要求**所有句柄**的账为 0（不是总数） | 负例 `neg_bridge_detach_with_refs`；U-3 反例「in h0 / out h1」由 `neg_bridge_per_handle_accounting` 钉住 |
| 3 | 错配搬出在**桥层**被拒，不依赖语言侧 | 负例 `neg_bridge_per_handle_accounting`（语言侧宽松返回 OK 也不泄漏） |
| 4 | retain/release 失败零效果（先校验、后修改） | 负例 `neg_bridge_release_error_zero_effect` / `neg_bridge_ops_failure_no_state` |

记账表：`lv_bridge_ref { pool_epoch, resource_id, gen, type, lang, count }`（32 B/项），初始 16 项（create 时从 arena 落位），满则 2 倍扩容，上限 0xFFFFF 项，到顶/分配失败 -> `E_ARENA_FULL`（D-16）。计数到 0 即 swap-remove 出表，因此「该语言有没有记账项」等价于「还有没有未归还引用」——detach 与 transfer_out 的第一道门都是它。

**码选择（D-17）**：目标语言无任何账 -> `E_NOT_READY`；有账但此 (lang,handle) 无账 -> **`E_STALE_HANDLE`**。
**为什么不是把错配交给语言侧**：v-b8 U-3 的最小复现正是语言侧「宽松地返回 OK」——交给它等于把「静默泄漏」的防线建在被检查方身上。

### 4.3 饱和与不变量

按 (lang,handle) 的 `count` 到 `UINT32_MAX` 后**不 +1 回绕**，而是显式拒绝 `transfer_in`（`E_ARENA_FULL`）且不调语言侧。
理由与 D-021 相同：回绕会把「有在途引用」变成「没有在途引用」，让 detach 从不可达变成可放行 —— **非空被回绕成空**正是要防的假绿方向。负例 `neg_bridge_refcount_saturation`。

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
| **G-B8b-4** | bridge.h:51-67 | 「detach 前必须**所有引用计数**归零」的观测面：语言侧 refcount 是按句柄的，桥的句柄集合不可枚举 | U-3 后桥按 (lang,handle) 记账并强制全部归零（D-16）；语言侧在 retain/release 之外自持的引用仍不可见（破坏情况②，G72） |
| **G-B8b-5** | bridge.h:40-49 | `transfer_out` 是否必须与某次 `transfer_in` 的同句柄配对未写 | U-3 裁定后按 (lang,handle) 记账：错配在桥层直接 `E_STALE_HANDLE`、语言侧零调用（D-17）；不再依赖语言侧兜底 |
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

### 5.4 B8v 裁定触发的契约变更（协调者写区，本包只消费）

| 本包上报 | 处置（协调者，2026-12-09） | 状态 | 对本包实现的影响 |
|---|---|---|---|
| C-I2（+1 规则同时挂两个方向） | **D-024**：改为方向决定计数（in +1 / out -1），bridge.h:40-49 已改 | **已采纳** | 与实现一致，无需改代码 |
| C-I3（无句柄表却要求判句柄无效） | **D-024**：改为「transfer 只判非 NULL + 目标语言已注册；有效性由内核句柄表保证」 | **已采纳（措辞与实现仍有差异，D-18）** | 实现保留语法无效拒绝；差异登记为待裁决（未完成 2） |
| U-3（只看总数记账 -> 静默泄漏） | **裁定**：按 (lang,handle) 分别记账，detach 要求全部为 0；bridge.h:51-67 已增条款 | **已采纳，本包已实现**（§11.2） | 记账结构重构 + 2 个新负例 + 1 处 adv 期望值更新 |
| U-4（release 先 -1 再报错 -> 永久不可 detach） | **裁定**：失败必须零效果（先校验后修改）；bridge.h:51-67 已增条款 | **已采纳，本包已实现**（§11.3） | transfer_in/out 顺序约束 + 1 个新负例 |
| C-I1（「没有任何语言对象指针」措辞） | 未裁 | **待裁** | 报告 §3 已给准确命题，不改实现 |
| C-I4（C2 转写丢合取项 + out 参数残余暴露） | 未裁 | **待裁** | D-14 记录残余暴露 |


---

## 6 变异测试记录（本版 12/12 检出；对照组负例全部仍绿）

> 判据（派单）：删掉一条关键检查 -> 对应用例变红，且对照组负例仍绿。
> **记账结构重构（U-3）使首版 24 组变异体全部失效** —— 它们针对旧的 `slot->outstanding` 总数实现；
> 本版针对新代码重建 12 组（变异体在 `%TEMP%\b-bridge-mut2\`，未落仓库；首版记录保留在提交 `109bb02` 的历史版本）。
> 三列含义：unit = 单测必须红（exit≠0），target = 目标负例必须 exit 0（检出），control = 无关负例必须 exit 1（仍绿）。

| 变异体 | 删/改的关键检查 | 单测 | 目标负例（exit 0 = 检出） | 对照负例（exit 1 = 仍绿） |
|---|---|---|---|---|
| M01 | attach 必填项 NULL 检查 | RED（**0xC0000005**） | `neg_bridge_ops_null_attach` DETECTED | `_null_detach` GREEN |
| M02 | 重复语言检查 | RED | `neg_bridge_duplicate_lang` DETECTED | `_empty_lang` GREEN |
| M03 | transfer 的「未 attach」门 | RED | `neg_bridge_transfer_before_attach` DETECTED | `_duplicate_lang` GREEN |
| M04 | detach 的在途记账门 | RED | `neg_bridge_detach_with_refs` DETECTED | `_detach_twice` GREEN |
| M05 | detach 不调 `ops.detach`（逆不执行） | RED | `neg_bridge_detach_inverse` DETECTED | `_ops_null_attach` GREEN |
| M06 | **记账查找退化为「该语言任意一项」**（重现 U-3 旧缺陷） | RED | `neg_bridge_per_handle_accounting` DETECTED | `_unregistered_lang` GREEN |
| M07 | **release 先 -1 再报错**（重现 U-4 旧缺陷） | RED | `neg_bridge_release_error_zero_effect` DETECTED | `_unregistered_lang` GREEN |
| M08 | **retain 先 +1 再报错** | RED | `neg_bridge_ops_failure_no_state` DETECTED | `_duplicate_lang` GREEN |
| M09 | 记账表扩容失败不报错（静默丢项） | RED | `neg_bridge_ref_table_grow_fail` DETECTED | `_duplicate_lang` GREEN |
| M10 | 记账饱和门（删掉后回绕） | RED | `neg_bridge_refcount_saturation` DETECTED | `_duplicate_lang` GREEN |
| M11 | 句柄语法检查退化为「只判 NULL」 | RED | `neg_bridge_zero_handle` DETECTED | `_empty_lang` GREEN |
| M12 | 闭集外返回码归一化 | RED | `neg_bridge_out_of_set_code` DETECTED | `_empty_lang` GREEN |

**为什么 M01 的单测是崩溃（0xC0000005）仍然是有效检出**：删掉必填项检查后，测试会把 NULL 交给语言侧桩，
桩按下标写入 -> 空指针解引用。这恰好说明**缺失检查直接打开了 I2「绝不崩溃」的崩溃面**，不是「测试写法问题」；
判据仍按三列：单测非 0（红）+ 目标负例 0（定向检出）+ 对照负例 1（未整体损坏）三项同时成立。

**变异覆盖与检出一览**：本版 **12/12 检出**（目标负例 exit 0），对照组 **12/12 仍绿**（exit 1），单测 12/12 变红。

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
**后果**：`detach` 声称「所有引用归零后关闭运行时」，实际语言侧还有对象指向内核资源；运行时销毁后这些对象变成悬垂引用。**U-3 之后范围收窄但仍存在**：桥现在按 (lang,handle) 记账，能拒绝「in h0 / out h1」这类错配搬出（负例 `neg_bridge_per_handle_accounting`），但语言侧在 `ops.retain` 之外自行持有的引用（解释器缓存、循环 GC）桥仍不可见 —— 因为 `ops.refcount` 按句柄查询且桥没有句柄枚举入口。
**判据**：单测/桩演示（本包未写成正式负例，因为「语言侧私自加引用」不在协议判据内，属真实绑定义务）；
接口暴露见 G-B8b-4。
**建议**：真实绑定必须在 `ops.detach` 内部自己检查语言侧计数（或让 `detach` 失败），桥层无法代替；契约里应写「引用归零是语言侧义务，桥只保证搬运记账」。G72 保持登记，范围从「错配搬出也泄漏」收窄为「语言侧自持引用不可见」。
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
**建议**：真实绑定的缓冲区回填入口必须单独开包验证 I1/I3，不能引用本报告的 LEGAL 作为 I3 已证的依据。。**U-3/U-4 不改变本条结论**：记账改造没有引入任何新的写入路径，C3 的实例面仍不存在。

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
| G-B8b-4 | bridge.h:51-67 | detach 前置「所有引用计数归零」的观测面：U-3 后桥按 (lang,handle) 记账并强制全部归零；语言侧自持引用仍不可见（G72） | D-16/D-17；破坏情况② |
| G-B8b-5 | bridge.h:40-49 | transfer_out 的句柄级配对义务：U-3 后由桥层按 (lang,handle) 记账判定，错配直接 E_STALE_HANDLE（不再依赖语言侧） | D-17 |
| G-B8b-6 | bridge.h:55–56 | 「可测的部分」与 PROBLEM 判定域未定义 | D-9 三载体 + 三态判定域 |
| G-B8b-7 | bridge.h:58–59 | count 语义与 lang_at 的序/越界未定义 | 已注册数 / 注册序 / 越界 NULL（D-15） |
| G-B8b-8 | bridge.h 全文件 | 无 destroy；arena 生命周期与 attach 期重叠无入口强制 | 生命周期 = arena；边界登记 |
| G-B8b-9 | bridge.h:35–36 | 同函数内两类注册失败码不同的依据未写 | 按字面 + 惯例（D-2） |
| G-B8b-10 | S4.4 / bridge.h:23 | 语言标识的语法/大小写/字符集/长度未定义 | 逐字节精确、大小写敏感、[1,63]（D-7） |
| G-B8b-11 | `audit/error-code-registry.md` | 本包新增发射点未登记：`E_TYPE_MISMATCH`（注册缺必填/重复/未注册语言）、`E_NOT_READY`（时序门/在途引用）、`E_STALE_HANDLE`（语法无效句柄）、`E_ARENA_FULL`（容量满/记账饱和/arena 不足）、`E_INTERNAL`（非法入参/闭集外码） | 本包不改该文件；建议协调者增记 B8-b 发射点 |

另有裁决状态（2026-12-09 更新）：

1. **C-I2 的裁决（已完成，D-024）**：bridge.h 已改为「`transfer_in` +1 / `transfer_out` -1」两方向不对称。
2. **C-I3 的裁决（已完成，D-024）**：契约写「transfer 只判非 NULL + 目标语言已注册；有效性由内核句柄表保证」；**实现与契约措辞差异（保留语法无效拒绝）待协调者裁决**，见 D-18 / 未完成 2。
3. **C-I1 的裁决（待办）**：建议改成「没有任何具名语言对象类型；唯一跨边界语言指针为不透明 `void*`，只原样回传」。
4. **U-3/U-4（已完成，本包已实现）**：见 §11；新增发射点仍建议登记 `audit/error-code-registry.md`（G-B8b-11）。

---

## 10 复核指引（协调者按此逐条复核，不看自述）

1. `mingw32-make clean test` 重跑 -> 期望 **exit 0**、末行 `[all tests passed]`、`unit test_bridge: 492 checks, 0 failed`（本轮实测 unit 19 / negative 199 / adversarial 48，159.3 s，15:45:12–15:47:51）。
2. 隔离编译 `tests/unit/test_bridge.c src/bridge/bridge.c src/kernel/{arena,errors,handle}.c` -> 期望 exit 0（不依赖其它包在途文件；B1 第 12 轮隔离构建纪律）。
3. `nm -u build/bridge/bridge.o` -> 期望只有 `lv_arena_alloc` / `memcpy` / `memset` / `strcmp` / `strlen`（无 malloc 族）。
4. `nm --defined-only build/bridge/bridge.o` -> 期望 **11 个 `T` 符号**：`bridge.h` 9 个 + `lv_bridge__inject` + `lv_bridge__inject_ref_sat`；另有 2 个静态内部函数。
5. **28 个 bridge 负例**逐个跑 -> 期望全部 **exit 1**；每个负例的期望码在文件头注释中写明。重点：`neg_bridge_per_handle_accounting`（U-3）、`neg_bridge_release_error_zero_effect`（U-4）、`neg_bridge_ref_table_grow_fail`（扩容码路径）。
6. **8 个 `adv_bridge_*`** 隔离跑 -> 期望全部 exit 0；其中 `adv_bridge_accounting_fuzz`（80 224 checks）、`adv_bridge_refcount_cycle`（850）、`adv_bridge_ops_error_reactions`（60）是 v-b8 独立基线，本包只更新了 `adv_bridge_detach_no_silent_discard` 的**期望值**（攻击构造未改）。
7. 变异：`%TEMP%\b-bridge-mut2\manifest.json` 含 **12 组本版变异体**与目标/对照负例；重跑应得 **12/12 检出、对照组全绿**（首版 24 组针对旧总数实现，已作废）。
8. `git diff 109bb02 --stat -- src/bridge tests/unit/test_bridge.c tests/negative tests/adversarial/adv_bridge_* audit/report-B8b.md` -> 期望恰为本包文件（bridge.c 重构、test_bridge.c 扩展、28 个 bridge 负例、1 个 adv 期望值更新、本报告）；`mingw32-make lock-check` -> `[lock] free`。
9. 结构证明复核：`grep -c "\brt\b" src/bridge/bridge.c` = **15**（全部是注释/结构体字段/赋值/传参，无解引用无 cast）；`grep -n "#include" src/bridge/bridge.c` 只有 `bridge/bridge.h` + `stdbool/stddef/stdint/string.h`，无语言头。

---

## 11 B8v 证伪裁定落地记录（U-3 / U-4，2026-12-09 追加）

### 11.1 裁定来源

v-b8 独立证伪交付 18 个对抗用例、803 807 条断言，找到 4 条「主张 vs 实现/契约」不一致（U-1–U-4）。
其中两条落在本包：

| 编号 | v-b8 结论 | 裁定 | 落地位置 |
|---|---|---|---|
| **U-3** | 只看总数记账：`in h0` / `out h1` 使总数归零 -> detach `LV_OK` 而 h0 真实引用仍为 1（成功 + 泄漏 + 无痕迹） | **按 (lang,handle) 分别记账**；detach 要求**所有**句柄为 0 | §11.2 |
| **U-4** | release 先 -1 再报错 -> 桥侧账永久 +1，detach 永不可达（且 check_constraints 仍 LEGAL） | **失败必须零效果**（先校验、后修改） | §11.3 |

协调者已把两条裁定写入 `src/bridge/bridge.h`（bridge.h:51-67，本包只消费；共享头未由本包改）。

### 11.2 U-3 落地：按 (lang, handle) 记账

**数据结构**：单表 `lv_bridge_ref { pool_epoch, resource_id, gen, type, lang, count }`（32 B/项），
以语言槽下标 + 句柄值（逐字段比较，不用 memcmp 以避开填充字节）为键。
计数到 0 即 swap-remove 出表，因此「该语言有无记账项」等价于「有无未归还引用」。
**容量**：初始 16 项（create 时从 arena 落位 512 B），满则 2 倍扩容，上限 **0xFFFFF** 项；
到顶或分配失败 -> `E_ARENA_FULL`（不静默截断、不淘汰旧项，D-16）。
**扩容时序**：新句柄的容量预留发生在调用 `ops.retain` **之前**（失败时账不变，只有 arena 额度可能已预留）。

**错误优先级**（两个搬运入口共用 `lv_bridge_transfer_precheck`）：

1. `b`/`lang` 为 NULL -> `E_INTERNAL`；2. 语言未注册 -> `E_TYPE_MISMATCH`；
3. 句柄语法无效 -> `E_STALE_HANDLE`（先于生命周期门，I2 优先）；4. 未 attach -> `E_NOT_READY`。

`transfer_out` 在通过前置后：该语言**无任何账** -> `E_NOT_READY`；**有账但此句柄无账** -> `E_STALE_HANDLE`（桥层直接拒绝，**不调用** `ops.release`）。
**语义变化（诚实登记）**：错配搬出从「转给语言侧裁决并透传错误」改为「桥层直接 `E_STALE_HANDLE`、语言侧零调用」；
同句柄已归零但其它句柄有账时也返回 `E_STALE_HANDLE`（v-b8 `adv_bridge_accounting_fuzz` 的独立 oracle 期望同码）。

**新增/更新负例**：`neg_bridge_per_handle_accounting`（新增，宽松语言侧也不泄漏）、
`neg_bridge_ref_table_grow_fail`（新增，扩容失败 `E_ARENA_FULL` 且零效果）、
`neg_bridge_refcount_saturation`（重写为按句柄饱和）、`neg_bridge_detach_with_refs`（保留，语义更强）。

### 11.3 U-4 落地：失败零效果（先校验、后修改）

| 路径 | 顺序（实现） | 失败时的效果 |
|---|---|---|
| `transfer_in` | 查记账项 -> 饱和检查 ->（新句柄）容量预留/扩容 -> `ops.retain` -> **成功才** +1/追加项 | 账不变；语言侧未被调用（预留失败时）或调用后失败（仍不记账） |
| `transfer_out` | 查记账项（无账/无此句柄直接拒绝）-> `ops.release` -> **成功才** -1/出表 | 账不变，detach 仍被拒；修复后可重试 |
| `attach` | `ops.attach` 用本地临时量接 rt -> 成功才写槽位 | 无半成品，可重试 |
| `detach` | 全部句柄账为 0 才调 `ops.detach` -> 成功才清状态 | 保持 attached，可重试 |

**显式残余（不扩大保证）**：语言侧「先 -1 再报错」的**部分效果**桥无法撤销。
桥层保证的是「桥自己不因失败改账」，语言侧必须遵守契约新增的「失败必须零效果」义务；
v-b8 的 `adv_bridge_ops_error_reactions` §7 保留该边界（契约化后的语言侧义务，不是桥可实现的动作）。
**新增负例**：`neg_bridge_release_error_zero_effect`（release 失败后 detach 仍被拒、retain 失败不留账、闭集外码零效果）。

### 11.4 变异证据（本版 12/12）

首版 24 组变异体针对旧总数实现，重构后全部失效；本版重建 12 组，覆盖 U-3/U-4 的关键点（M06/M07/M08）。
结果：**12/12 检出**（目标负例 exit 0）、**对照组 12/12 仍绿**（exit 1）、**单测 12/12 变红**。详见 §6。

### 11.5 与 v-b8 独立基线的关系（唯一一处期望值更新）

`tests/adversarial/adv_bridge_detach_no_silent_discard.c` Part 2 的**攻击构造未改**（`in h0` + 宽松语言侧 `out h1`），
只更新期望值以对齐 U-3：

| 位置 | 裁定前期望 | 裁定后期望（本次更新） |
|---|---|---|
| Part 2 `transfer_out(h1)` | `LV_OK`（泄漏成立） | **`E_STALE_HANDLE`**，且 `release_calls` 不增（桥层拒绝） |
| Part 2 `detach` | `LV_OK`（静默丢弃） | **`E_NOT_READY`**，`detach_calls` 不增 |
| Part 2 结尾 | `total_refs()==0` | 删去该断言（宽松桩按构造不减自身计数），改为断言桥侧 detach 可达 + 语言侧 release 恰 1 次 |

其余 7 个 `adv_bridge_*` 零改动（U-3 后仍全绿：80 224 / 850 / 64 / 48 / 69 / 50 / 60 checks）。
这是「期望值可改、攻击构造不可改」在裁定落地时的执行记录（协调者授权）。

### 11.6 本轮新增/更新的检查与负例映射

| 检查 | 实现 | 单测 | 负例 |
|---|---|---|---|
| U-3 每 (lang,handle) 记账 | `lv_bridge_ref` 表 / `lv_bridge_ref_find` / `lv_bridge_refs_of_lang` | `test_per_handle_accounting` / `test_ref_table_growth` | `neg_bridge_per_handle_accounting` |
| U-3 detach 全句柄归零 | detach 的 `refs_of_lang` 门 | `test_detach_with_outstanding_refs` | `neg_bridge_detach_with_refs` |
| U-3 错配搬出桥层拒绝（E_STALE_HANDLE） | transfer_out 的记账项查找 | `test_per_handle_accounting` | `neg_bridge_per_handle_accounting` |
| U-4 retain 失败零效果 | transfer_in 顺序 | `test_failure_zero_effect` | `neg_bridge_ops_failure_no_state` |
| U-4 release 失败零效果 | transfer_out 顺序 | `test_failure_zero_effect` | `neg_bridge_release_error_zero_effect` |
| 记账表容量/扩容 | `lv_bridge_refs_reserve` / `lv_bridge_refs_grow` | `test_ref_table_growth` / `test_ref_table_growth_failure` | `neg_bridge_ref_table_grow_fail` |
| 按句柄饱和不回绕 | `count == UINT32_MAX` 门 | `test_outstanding_saturation` | `neg_bridge_refcount_saturation` |

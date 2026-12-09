# report-B8py 真实 CPython 桥（B8-b 桩桥之外的 CPython 集成）

> **一句话结论**：实现 src/bridge/bridge.h 的 lv_bridge_ops 五个函数（lang / attach / detach /
> retain / release / refcount）的**真实 CPython 3.14 嵌入版**；单元测试 **259 checks / 0 failed**，
> 4 个必须失败的负例**全部如期失败**，全量 **mingw32-make clean test exit 0**
> （unit 20 / negative 207 / adversarial 48，末行 [all tests passed]）。
> 真桥验证的是 **CPython 集成本身**（Py_Initialize/Py_Finalize、GIL 纪律、PyObject 操作、
> PyLong 承载 lv_handle、Python 侧 del 触发 release）；桩桥（B8-b）验证的是**与语言无关的桥协议**。
> 两者是不同层次，不能互相替代（规格 S10.3 / PROJECT.md 10.3）。
> 接口注释与规格原文逐条核对出 **8 条缺口（B8py-G1 – B8py-G8）**，本包只上报、不改冻结头。
>
> **本设计会破坏的三种情况**见 §8；**真桥与桩桥的差别**见 §7。

## 0 这条路径验证什么

规格 S4.4：一个语言一个桥，桥必然在内核态；哑桥三约束（只搬句柄 / 不持内核指针 / 写入经内核分配器）。
PROJECT.md 10.3：**C 路径验证内核本身，Python 路径验证「桥」这个抽象。两者验证的东西不同，不能合并。**

| 本包（真桥）验证 | 本包不验证（不得假设） |
|---|---|
| 真实 CPython 3.14 的初始化/终结生命周期（Py_IsInitialized 1 -> 0） | 内核本体行为（B8-a / B8-b 职责） |
| 每个 PyObject 操作都在持 GIL 时发生（PyGILState_Ensure/Release） | 桥协议层（bridge.c）的记账逻辑（B8-b 职责，未改动一行） |
| lv_handle 四元组经 PyLong + Python 对象无损往返 | 多进程/沙箱隔离强度（S4.4 只说桥在核态） |
| 语言侧引用计数的 +1 / -1 / 到零释放 / 失败零效果 | 资源池、任务执行、插件语义（不在桥层） |
| 两线程并发 retain/release 计数不丢、不崩 | 桥协议层自身的并发安全（D-10 单线程假设未改，T3 待办） |
| attach 是 detach 的逆（Py_Finalize 后 Py_IsInitialized 为假） | C3「写入经内核分配器」的真实写入面（G73，仍无实例） |

**真实与桩的分界线**：桩桥的运行时是测试里自己写的五个函数（内存计数器 + 假 rt 令牌）；
真桥的运行时是进程内真实 CPython 3.14.6。测试日志里打印的解释器版本串
3.14.6 (main, Jun 11 2026, 17:35:29)  [MINGW GCC 16.1.0 64 bit (AMD64)]
来自 Py_GetVersion()，不是常量字符串 —— 这是「不是桩」的可复核证据（§1 产物证据第 1 行）。

## 1 实现包报告（audit/report-schema.md 十字段）

| 字段 | 值 |
|---|---|
| package | **B8-py：真实 CPython 桥**。实现 lv_bridge_ops 的 **5 个函数**：lang / attach / detach / retain / release / refcount；另有 **9 个测试/诊断专用内部符号**（lv_pybridge__*，非 ABI 面，见 python_internal.h）与 1 个生产入口 lv_bridge_python_ops。**桥协议层 src/bridge/bridge.c 与桩桥 tests/unit/test_bridge.c 零改动**。 |
| 论域版本 | **DOMAIN-1**（绑定 LV-MPS-ENG-SPEC-001@v1.2；引用 S4.4 哑桥三约束、§7.3 句柄形态、§14.2 I2/I3、§14.7 错误码闭集、D-024 搬运方向、D-025 多线程、G72/G73/G71 边界；**未新增论域公共类型**：lv_pybridge__* 全部在新增的非 ABI 内部头 python_internal.h 里）。 |
| 可写文件 | **7 个源文件 + 本报告（共 8 个）**，行数/字节/SHA256 前 12 位（2026-12-09 22:46 实测）：<br>1. src/bridge/python_bridge.c（**新**，1212 行 / 43986 B / SHA12 AAB81BC3B8C1）<br>2. src/bridge/python_internal.h（**新，非 ABI 内部头**，60 行 / 4595 B / SHA12 451E9FE7FC78；由协调者授权创建：不在冻结头清单、只被测试与真桥消费）<br>3. tests/unit/test_python_bridge.c（**新**，910 行 / 36894 B / SHA12 D59062A4E240，**259 checks**）<br>4. tests/negative/neg_pybridge_ungil_access.c（新，58 行 / 2546 B / SHA12 A577B5CAE2B4）<br>5. tests/negative/neg_pybridge_release_zero_effect.c（新，94 行 / 4039 B / SHA12 893ACA7B1689）<br>6. tests/negative/neg_pybridge_detach_with_refs.c（新，83 行 / 3687 B / SHA12 09D0836789A9）<br>7. tests/negative/neg_pybridge_nonhandle.c（新，123 行 / 5807 B / SHA12 EDCCEA5CC058）<br>8. audit/report-B8py.md（本文件）。<br>**未改动**（逐项复核）：Makefile、scripts/、src/lv_mps.h、src/kernel/sync.h、src/bridge/bridge.h 及任何 src/**/*.h；bridge.c 与其余测试文件零改动。git status 里 Makefile 的改动是**协调者本轮加的 4 处 PY_LIB**（链接行），不是本包所为。 |
| 命令 | 1. cd C:/Users/xingg/Desktop/lv-MPS<br>2. **跑前判据**：mingw32-make lock-check -> **加锁检查 [lock] free**（本次完整运行前）；运行结束后再次 lock-check -> **free**<br>3. **最终判据**：mingw32-make clean test（2026-12-09 22:46:39 – 22:49:23，**164.4 s**；后台 job 起止时间）-> **EXIT=0**，末行 [all tests passed]<br>4. 隔离单测（不依赖 Makefile 全量流程）：cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_python_bridge.c build/liblvmps.a C:/msys64/mingw64/lib/libpython3.14.dll.a -o build/test_python_bridge.exe -> 运行 **259 checks, 0 failed, RESULT: PASS, exit 0**<br>5. **4 个负例**逐个隔离编译/运行（同 4 的 CFLAGS）：neg_pybridge_release_zero_effect / _detach_with_refs / _nonhandle -> **exit 1**（如期失败）；neg_pybridge_ungil_access -> 进程 **0xC0000005** 崩溃退出（无 GIL 的 PyObject 操作被 CPython 强制拒绝，见 §6 负例 1）<br>6. nm -u build/bridge/python_bridge.o（**56 个未定义符号**：全部 CPython API / pthread / CRT；**无 lv_arena_alloc、无 malloc/free/calloc/realloc 族**）<br>7. nm --defined-only build/bridge/python_bridge.o（**1 个生产 T 符号** lv_bridge_python_ops + **9 个测试专用 T 符号** lv_pybridge__*）<br>8. sh scripts/check-ascii.sh -> OK ascii: Makefile<br>9. sh scripts/check-ownership.sh -> 仅 Makefile 一处共享文件改动（协调者所为）<br>10. git status --porcelain（清点改动：7 个新文件 + 协调者的 Makefile）<br>**窗口与锁**：运行前 [lock] free；运行中独占总窗口（前一轮被上层 120 s 超时打断、遗留陈旧锁 pid 1037，按 scripts/build-lock.sh 的陈旧锁规则接管后完成，见 §10 说明）；运行后无残留锁。 |
| 退出码 | **0**（最终 mingw32-make clean test；隔离单测 exit 0；3 个契约负例 exit 1 + 1 个 GIL 负例崩溃退出，均符合 negative 的「必须失败」要求） |
| 产物证据 | 日志尾部关键行（%TEMP%\lvpy-probe\full-test3.log，80634 B / 704 行）：<br>1. [python_bridge] embedded CPython: 3.14.6 (main, Jun 11 2026, 17:35:29)  [MINGW GCC 16.1.0 64 bit (AMD64)]<br>2. unit test_python_bridge: 259 checks, 0 failed<br>3. RESULT: PASS<br>4. [negative] tests/negative/neg_pybridge_ungil_access.c -> OK: failed as expected<br>5. [negative] ...neg_pybridge_detach_with_refs.c / _nonhandle.c / _release_zero_effect.c -> 均 OK: failed as expected<br>6. [negative] 共 207 个 / [unit] 共 20 个 / [adversarial] 共 48 个<br>7. [all tests passed]（末行）<br>8. 产物时间戳：build/bridge/python_bridge.o 95251 B @ 22:46:42；build/liblvmps.a 810882 B @ 22:46:48；build/test_python_bridge.exe 530802 B @ 22:47:11；4 个 build/neg_pybridge_*.exe 368911–372747 B @ 22:48:31–22:48:33。<br>**复核者注意**：日志里 FAIL 字样只命中 **2 行**，均为 Makefile 配方文本被 echo 的行（第 15 / 18 行），不是测试结果；判据以末行 [all tests passed] + exit 0 为准。 |
| 不变量覆盖 | **§14.2 I2（句柄失效只返回码，绝不崩溃）**：载体 = lv_py_handle_syntactically_ok（NULL / rid==0 / gen==0 -> E_STALE_HANDLE，先于任何 PyObject 操作）+ ops 入口的零效果拒绝；真桥额外把 Python 内异常捕获为 E_INTERNAL，不穿成崩溃（单测 test_ops_table / test_refcount_semantics）。<br>**§14.2 I3（桥不得分配交还给内核的内存）**：载体 = 语言侧状态由 CPython 分配器（PyMem_Raw / PyObject 堆）管理，C 侧从不调用 lv_arena_*；判法 = nm -u 无 lv_arena_alloc + 集成测试前后 lv_arena_used 逐字节不变；单测 test_bridge_integration。<br>**规格 S4.4 C1（只做句柄搬运，不做语义解释）**：载体 = ops 表 6 个指针成员（无语言对象槽位）+ 搬运入口只收 const lv_handle*；Python 侧只有一个 24 字节线格式（四元组），不做任何语义解释；编译期 sizeof 断言 + 函数指针签名见证（单测 test_ops_table / 负例 neg_pybridge_nonhandle）。<br>**规格 S4.4 C2（不持内核指针）**：载体 = lv_py_runtime 只含 PyObject/PyThreadState/pthread_t；python_bridge.c 无任何 lv_bridge* / lv_arena* **指针类型**（精确正则 lv_bridge\s*\*|lv_arena\s*\* 命中 0；6 处 lv_bridge 字样全部是注释或协议函数表类型 lv_bridge_ops 本身）；lv_handle 指针只在调用期间读取、不保存；见 §9 复核点 5。<br>**规格 S4.4 C3（写入经内核分配器）**：本层无任何内核写入路径（G73 边界，不声称已验证）；语言侧分配全部在 CPython 分配器内。<br>**B8v U-4（失败必须零效果）**：载体 = retain/release 的「先校验（存在性/饱和/反序列化/分配）后修改」顺序；注入点只在「校验已过、写尚未发生」处；判法 = 失败后 refcount / 表项数 / 归零释放事件数全不变，可重试；单测 test_refcount_semantics + 负例 neg_pybridge_release_zero_effect。<br>**B8v U-3 的语言侧对应（按句柄分别记账）**：语言侧 dict 每个句柄独立计数；错配 release 在桥层与语言侧各有一道门；单测 test_refcount_semantics。<br>**D-025 多线程 / GIL 纪律**：每个 PyObject 操作都在 PyGILState_Ensure/Release 间；attach 末尾 PyEval_SaveThread 交还 GIL；两裸线程并发 retain 同一句柄计数精确 = 2*N（单测 test_gil_concurrent 直接调语言侧 ops；协议层并发安全不在本包，见 §10 边界）。<br>**attach/detach 互逆（§1.5.2 R-2 精神）**：detach 成功等价于 Py_IsInitialized()==0；失败路径（有引用 / 非 owner 线程 / 错 rt / 并发在途）均保持 attached 可重试；单测 test_attach_detach_inverse / test_detach_gates。<br>**§14.7 错误码闭集**：所有返回值取自闭集（E_STALE_HANDLE / E_NOT_READY / E_OWNER_MISMATCH / E_ARENA_FULL / E_INTERNAL / E_TYPE_MISMATCH / LV_OK）；外部 Python 异常不穿出闭集（一律 E_INTERNAL）。 |
| 违规样例 | **4 个必须失败的样例（实测均如期失败）**：<br>1. tests/negative/neg_pybridge_ungil_access.c —— **不持 GIL 调 PyObject 操作**：裸 pthread 调违规探针，CPython 3.14 直接崩溃（进程 0xC0000005）-> negative 判 OK；若某构建静默放行则 exit 0 检出违规。<br>2. tests/negative/neg_pybridge_release_zero_effect.c —— **release 失败改变了计数（违反 U-4 零效果）**：注入「校验已过、尚未修改」的失败，断言 refcount 仍为 2、表形状与归零事件不变、可重试；一旦失败路径先改后报错 -> VIOLATION/BAD -> exit 0。<br>3. tests/negative/neg_pybridge_detach_with_refs.c —— **detach 时仍有引用**：ops.retain 后 detach -> E_NOT_READY；Python 侧 bind 自持引用同样拒绝；被拒 detach 不得 finalize 解释器或改计数；归零后 detach 成功且 Py_IsInitialized==0。<br>4. tests/negative/neg_pybridge_nonhandle.c —— **跨语言传非 lv_handle 结构（类型上不可能，配断言用例）**：编译期 ops 表 6 指针 + 签名见证；运行期伪造 24 字节非句柄结构（gen==0）被语法门拒绝且语言侧零效果；Python 侧 lv_mps.Handle 不可实例化；真实句柄只回四元组。 |
| 未完成 | 1. **桥协议层的并发安全未验证**：bridge.c 的 per-(lang,handle) 记账表仍是普通 uint32 计数（B8-b D-10 单线程假设；D-025 的 T3 待办）。本包并发测试直接调**语言侧 ops**（GIL 串行化），不声称「经 lv_bridge_transfer_* 的并发搬运安全」。<br>2. **C3 的真实写入面不存在**（G73）：本接口没有「语言侧写内核缓冲区」入口；真桥只证明语言侧不消耗内核 arena（nm + lv_arena_used 不变），不证明 I3 的写入面。<br>3. **插件装载路径未接**：本包只交付 lv_bridge_ops 语言侧，不涉及 Python 插件发现/装载/交接（S4.8 路径与 B8-a 同族，无消费者）。<br>4. **跨进程/跨解释器唯一性无载体**（G71 残余）：两个宿主进程可各 Py_Initialize 一套 runtime；本包只在同进程内把第二实例 attach 收紧为 E_NOT_READY。<br>5. **语言侧「值副本」引用不可见**（G72 残余）：Python 代码把 handle 的 24 字节数值抄进普通容器不经过 bind/retain，本桥不计数；detach 会放行（§8 破坏情况②）。<br>6. **Py_FinalizeEx 返回 -1 的分支未构造**：实测均为 0；该分支代码存在（返回 E_INTERNAL，桥层账保留），但无确定性构造手段。<br>7. **free-threaded（无 GIL）CPython 构建未验证**：本机 3.14 是 GIL 构建；PyGILState_* 在 free-threaded 语义不同，本报告不外推。<br>8. **UINT32_MAX 饱和路径未构造**：需同一句柄 2^32 次 retain，测试只构造注入失败与表外 release（同一码路径的先校验分支）。<br>9. **第三方扩展模块 / 子解释器 / Py_InitializeEx(0) 未验证**：本桥只嵌入基础运行时。 |
| 降级说明 | **D-1（attach 不幂等，显式报错）**：已 attached 或进程里已有非本桥解释器 -> E_NOT_READY；理由：Py_Initialize 是进程级单例，静默幂等会让「谁负责收尾」不可判定（与 bridge.c 重复 attach 显式拒绝同裁定）。<br>**D-2（attach 返回时交还 GIL）**：attach 在 Py_Initialize 之后、交出 rt 之前调用 PyEval_SaveThread；返回时调用线程**不持 GIL**。理由：冻结接口没有「释放 GIL」入口，若 attach 持 GIL 返回，多线程内核（D-025）里其他线程永远拿不到 GIL。这是「取 GIL」在真桥里的正确落点（初始化期间持 GIL），登记为缺口 B8py-G1。<br>**D-3（detach 必须与 attach 同线程）**：PyEval_RestoreThread 必须回到持有该 PyThreadState 的线程；跨线程 detach 返回 E_OWNER_MISMATCH（闭集内码），不静默替别人收尾。登记缺口 B8py-G3。<br>**D-4（语言侧运行时是进程单例）**：冻结的 ops 签名没有 rt 参数，retain/release/refcount 只能访问全局运行时；Py_Initialize 本身也是进程全局。这不是实现选择，是冻结接口 + 解释器模型的结构推论（§8 破坏情况③）。<br>**D-5（句柄线格式自选）**：规格未定义语言侧如何承载 lv_handle；本包定「固定小端 24 字节 -> PyLong」，并用 Handle 对象的 fields() 回四元组证明无损。登记缺口 B8py-G4。<br>**D-6（refcount 语义 = 语言侧计数）**：bridge.h 只把 refcount 当可选观测钩子（D-13）；本包返回**语言侧引用表**的计数，与桥协议层记账是两本账（§5 给出并存的例子）。登记缺口 B8py-G5。<br>**D-7（Py_FinalizeEx 失败残余）**：返回 -1 时解释器已终结，但本包按诚实口径返回 E_INTERNAL（不报成功）；桥层会保留 attached 记账，重试 detach 得 E_NOT_READY，登记为残余（未完成 6）。<br>**D-8（Py_Initialize 而非 Py_InitializeEx(0)）**：实现按派单原文用 Py_Initialize()；副作用是宿主进程会安装 CPython 的默认信号处理。作为「内核态库」这是残余（应在生产化时评估 Py_InitializeEx(0)），本包不擅自偏离派单。<br>**D-9（测试专用非 ABI 符号）**：lv_pybridge__* 非 static、不进公共头、不是 ABI 面，可随测试重命名/删除（与 B8-a lv_host__inject_state、B8-b lv_bridge__inject 同法）；集中声明在新增内部头 src/bridge/python_internal.h（协调者授权）。<br>**D-10（归零释放事件采样上限 256）**：rt->released 列表只采样前 256 条，累计计数不截断；采样仅用于观测/诊断，不影响协议。 |

## 2 接口注释与规格原文逐条核对（派单硬纪律 4）

方法：逐行读 bridge.h:19–29（函数表契约）、bridge.h:40–49（搬运方向与句柄检查）、
bridge.h:54–67（生命周期与 U-3/U-4）、bridge.h:78–83（三约束可测判据），对规格
S4.4（docs/spec/LV-MPS-ENG-SPEC-001.md:623–637）、§7.3、§14.2 I2/I3、§13.0、§14.7 与
PROJECT.md 10.3；再对派单表五个函数的实现要点逐条核对。本包只上报，不改共享头。

### 2.1 与规格原文一致（不多报）

| 项 | 核对 |
|---|---|
| 一个语言一个桥 | 语言名 "python"，逐字节精确匹配；bridge.h:23 的身份串口径与 S4.4:625 一致 |
| 只搬句柄 | ops 表只有标量与 lv_handle 指针；真桥语言侧只承载 24 字节线格式，不解释语义（S4.4:631） |
| 不持内核指针 | 运行时只有 PyObject/PyThreadState/pthread_t；lv_handle 指针不保存（S4.4:632） |
| attach/detach 成对 | detach 成功 <=> Py_IsInitialized()==0；detach 失败保持 attached（bridge.h:54–56） |
| 按 (lang,handle) 记账 | 桥层记账在 bridge.c（未改）；语言侧另有独立按句柄计数（U-3 同构） |
| 失败零效果 | retain/release 全部「先校验后修改」；注入验证（U-4，bridge.h:61–67） |
| 错误码闭集 | 全部返回码在 §14.7 闭集内；Python 异常归一化为 E_INTERNAL（§14.7 / B8-a D-6 同法） |
| 三态不降格 | 本层不产出 lv_tri，不涉及 §13.0；桥层三态口径未改 |

### 2.2 不一致 / 不可执行 / 缺口（B8py-G1 – B8py-G8）

| # | 接口/派单原文 | 规格原文 | 判定 |
|---|---|---|---|
| **B8py-G1** | 派单：attach = 「Py_Initialize + 取 GIL + 产出 rt」 | S4.4 只说「初始化运行时」（bridge.h:24），未规定 attach 返回时 GIL 归属 | **语义缺口**：真桥必须在返回前交还 GIL（否则第 2 个线程永远拿不到 GIL）；「取 GIL」的落点是「初始化期间持 GIL」。建议规格补一句「attach 返回后调用线程不持 GIL」。 |
| **B8py-G2** | bridge.h:24「初始化运行时」/ 派单「attach/detach 幂等或明确报错，由你选」 | S4.4 未规定幂等性 | **取值缺口**：本包选「明确报错」（重复 attach -> E_NOT_READY；未 attach detach -> E_NOT_READY）。规格应写明选择权在语言侧并登记所选语义。 |
| **B8py-G3** | bridge.h:25「detach 必须是 attach 的逆」 | S4.4:635 只说桥负责所有权转移，未规定逆的线程归属与粒度 | **不可执行部分**：PyEval_RestoreThread/Py_FinalizeEx 有线程状态归属，跨线程 detach 在本机模型下不可执行；本包以 E_OWNER_MISMATCH 显式拒绝。建议规格写明「detach 与 attach 同线程」。 |
| **B8py-G4** | 派单：retain/release「用 PyLong 承载句柄」；bridge.h:40「成功即 retain」 | S4.4 未定义跨语言句柄的线格式/承载方式 | **缺口（实现自选）**：本包定「固定小端 24 字节 -> PyLong」，无损往返四元组；建议规格只要求「无损往返」，不锁死 Python 实现细节。 |
| **B8py-G5** | 派单：refcount =「观测当前计数」；bridge.h:28 | S4.4 无 refcount 概念；bridge.h 只说可选观测钩子（D-13 / G-B8b-1） | **缺口**：未写明观测的是「语言侧计数」还是「桥层记账」；两者独立且可不同（§5 示例）。 |
| **B8py-G6** | bridge.h:27「到零由语言侧释放」 | S4.4 未定义「释放」的效果面（是否必须释放对象 / 是否可观测 / 失败怎么办） | **缺口**：本包以「删除语言侧表项 + 记一次归零事件」实现，并由 Python Handle 对象的析构触发；建议规格登记释放效果的最小要求。 |
| **B8py-G7** | S4.4:625「一个语言一个桥」 | 规格未规定同进程内两个 lv_bridge 实例注册同一语言后同时 attach 的处置 | **缺口（真桥收紧）**：CPython 解释器是进程单例；本包让第二个实例 attach 返回 E_NOT_READY（比 G71 的「跨实例不可强制」更严），登记为语言侧义务。 |
| **B8py-G8** | bridge.h:54「detach 是 attach 的逆」 | 规格未规定 Py_FinalizeEx 返回错误（-1）时桥层状态如何处置 | **缺口**：本包返回 E_INTERNAL 但解释器已终结；桥层会保留 attached 记账，重试不可达。登记残余（未完成 6）。 |

### 2.3 派单五函数逐条核对结论

| 派单要点 | 实现 | 判据/证据 |
|---|---|---|
| lang 返回 "python" | static const ops.lang = "python" | 单测 test_ops_table |
| attach = Py_Initialize + 取 GIL + 出 rt | 真 Py_Initialize；初始化期间持 GIL 建状态；PyEval_SaveThread 交还后出 rt | 单测 test_attach_detach_inverse / test_attach_self_check（attach 自检 1+1） |
| detach = Py_Finalize（attach 的逆） | 同线程 PyEval_RestoreThread -> Py_FinalizeEx；成功后 Py_IsInitialized==0 | 单测判据 5；负例 detach_with_refs |
| retain = +1（PyLong 承载句柄） | dict[PyLong(handle)] count +1；PyLong 由 24 字节小端编码 | 单测 test_refcount_semantics / test_handle_roundtrip |
| release = -1，到零释放 | count -1；到 0 删表项 + 记归零事件；Python 侧 del 触发同路径 | 单测 test_python_del_triggers_release |
| refcount = 观测当前计数 | 读语言侧 dict；失败按 0（无错误通道） | 单测 test_refcount_semantics |

## 3 GIL 纪律模型（D-025 多线程内核）

| 时机 | GIL 状态 | 由谁获取/释放 |
|---|---|---|
| attach 进入 | 无（调用线程可能不持 GIL） | Py_Initialize 内部获取；初始化期间本线程持 GIL |
| attach 建语言侧状态 | **持** | 本线程（main tstate 当前） |
| attach 返回前 | **交还**（PyEval_SaveThread） | 本线程 |
| 每次 ops（retain/release/refcount） | 进入时**不持** | PyGILState_Ensure / Release 包裹全部 PyObject 操作 |
| 诊断入口（eval/exec/observers） | 同上 | 同上 |
| Python 对象析构 | **已持**（解释器调用析构时必然持 GIL） | 析构路径直接操作 dict，不再 Ensure |
| detach 前半（状态检查） | 不持 | g_py_mu 保护 |
| detach 后半（finalize） | **持**（PyEval_RestoreThread 拿回） | attach 同线程 |

纪律的可复核证据：
1. 单测 test_gil_discipline：attach 后主线程 PyGILState_Check==0；Python 代码内 lv_mps.gil_held()==1。
2. 单测 test_gil_concurrent：两个**裸 pthread**（从未调用过 PyGILState_Ensure）并发 retain 同一句柄
   各 200 次 -> 最终 refcount 精确 = 400，release 后精确 = 0；独立句柄互不串账；裸线程观测 refcount 可见主线程持有的 200。
3. 负例 neg_pybridge_ungil_access：不持 GIL 的 PyObject 操作在 CPython 3.14 上直接崩溃 -> 「GIL 是硬约束，不是约定」。
4. 锁序：普通路径固定「g_py_mu -> GIL」；唯一反序可疑点是 Python 析构路径 —— 它不碰 g_py_mu（只原子读 g_py），因此不会与「detach 持锁等 GIL」形成环（python_bridge.c 注释 + §9 复核点）。
5. 并发边界：本包只保证**语言侧 ops** 的线程安全（GIL 串行化语言侧计数表）；桥协议层 bridge.c 的记账仍是 D-10 单线程假设，未改、未测并发（见未完成 1）。

## 4 引用计数协议（语言侧）

状态机（语言侧 dict：handle -> count）：

| 操作 \ 状态 | 表内无该句柄 | 表内有 count=1 | 表内有 count>1 |
|---|---|---|---|
| ops.retain | 建项 count=1 | count+1 | count+1（到 UINT32_MAX 显式 E_ARENA_FULL，不回绕） |
| ops.release | E_STALE_HANDLE（零效果） | 删项 + 记归零事件 -> LV_OK | count-1 -> LV_OK |
| ops.refcount | 0 | 1 | count |
| Python bind | 建项 count=1 + 返回 owns=1 Handle | count+1 | count+1 |
| Python del Handle | —（owns 表项必存在，否则先退还） | 同 release 到零 | count-1 |

零效果验证（四类失败面）：
1. 语法无效句柄（NULL / rid==0 / gen==0）：E_STALE_HANDLE，不进入 Python（单测 test_refcount_semantics）。
2. 表外 release：E_STALE_HANDLE，别的句柄计数不变（单测 + 负例 release_zero_effect）。
3. 注入的 release 失败（校验已过、写尚未发生）：E_INTERNAL，count 不变、表形状不变、归零事件不变、可重试（负例 release_zero_effect）。
4. 注入的 retain 失败：E_INTERNAL，不建表项、语言侧无残留（单测 test_refcount_semantics）。

饱和：count 到 UINT32_MAX 后 retain 显式 E_ARENA_FULL 且不调用修改（D-021 同族：不回绕把「有引用」变成「无引用」）。

## 5 句柄承载与「类型上不可能」证明

C 侧到 Python 侧的线格式（固定小端 24 字节 -> PyLong）：

| 字节区间 | 字段 | 宽度 |
|---|---|---|
| [0..7] | pool_epoch | 8 |
| [8..15] | resource_id | 8 |
| [16..19] | gen | 4 |
| [20..23] | type | 4 |

编码 PyLong_FromUnsignedNativeBytes(LITTLE_ENDIAN)；解码 PyLong_AsNativeBytes(LITTLE_ENDIAN | UNSIGNED_BUFFER | REJECT_NEGATIVE)，要求所需字节数 <= 24，否则拒绝（不做截断）——「非规范整数不是任何 lv_handle 的编码」。

Python 侧 Handle 对象只有 value（PyLong）与 owns（是否持有一份语言侧引用）两个字段：
- fields() -> (pool_epoch, resource_id, gen, type)：无损回四元组（单测三类边界句柄：1/随机/UINT64_MAX + UINT32_MAX 全通过）；
- count() -> 当前语言侧计数；
- tp_new 拒绝 Python 直接实例化（TypeError）：非 lv_handle 结构在类型层造不出来；
- owns=1 时 tp_dealloc 调 release（Python 侧 del 的协议效果）；owns=0 是视图（eval_handle 注入），不改变计数。

「类型上不可能」的三层见证（负例 neg_pybridge_nonhandle）：
1. 编译期：sizeof(lv_bridge_ops) == 6*sizeof(void*)（无语言对象槽位）；sizeof(lv_handle)==24；retain/release 函数指针类型只收 const lv_handle*（签名不符 -> -Werror 编译失败）。
2. 运行期 C 侧：伪造 24 字节非句柄结构（含语言对象指针字段、gen==0）传进 ops：E_STALE_HANDLE，语言侧引用表逐项不变；不崩溃、不解释。
3. 运行期 Python 侧：lv_mps.Handle() / Handle(1) 均 TypeError；真实句柄 fields() 只回 4 项。

## 6 生命周期：attach / detach

attach 判定顺序：[out_rt NULL -> E_INTERNAL] -> [mu 内：已 attached -> E_NOT_READY] -> [进程已有非本桥解释器 -> E_NOT_READY]
-> Py_Initialize -> 建运行时（自检 1+1）-> PyEval_SaveThread -> 发布 g_py -> 出 rt。
attach 失败路径：清对象 + Py_FinalizeEx + 释放 rt，不留半状态（可原地重试）。

detach 判定顺序（顺序即契约）：
1. NULL -> E_STALE_HANDLE；未 attached -> E_NOT_READY；rt 不匹配 -> E_STALE_HANDLE；
2. g_py_active != 0（有并发调用在途）-> E_NOT_READY（不 finalize 正在被用的解释器）；
3. 非 attach 线程 -> E_OWNER_MISMATCH；
4. 语言侧引用表非空 -> E_NOT_READY（不静默丢弃；恢复可重试状态）；
5. 清 Python 对象 -> 释放 rt -> Py_FinalizeEx -> Py_IsInitialized()==0。

真机观测（单测反复验证）：Py_IsInitialized 0 -> attach -> 1 -> detach -> 0 -> attach -> 1 -> detach -> 0；
本机 3.14.6 连续 30 轮 init/finalize 往返实测成立（§9 环境实测），但规格不保证任意扩展模块可重入 —— 本桥不承载第三方扩展，故声明可用。

## 7 真桥与桩桥的差别（重点）

| 维度 | 桩桥（B8-b：test_bridge.c 的五个桩函数） | 真桥（B8-py：本包） |
|---|---|---|
| 运行时 | 测试自写的内存计数器 + 假 rt 令牌（数值 0xABC0） | 进程内真实 CPython 3.14.6（Py_GetVersion 输出） |
| attach 的逆 | 回调 memset 状态 + rt 身份比较 | Py_Initialize / Py_FinalizeEx，Py_IsInitialized 1 -> 0 |
| 句柄承载 | lv_handle 结构体按值/按指针在 C 里传递，memcmp 比较 | 24 字节固定线格式 -> PyLong -> Python Handle 对象；fields() 回四元组 |
| 引用计数 | 桩的 C 静态数组 | Python dict[PyLong->PyLong]，全部修改在 GIL 下 |
| GIL | 不存在（无语言运行时），协议测试不涉及 | 每个 PyObject 操作 Ensure/Release；裸线程并发 retain 计数精确 |
| Python 侧 del | 不存在 Python 侧 | 真实 Python 对象析构 -> tp_dealloc -> release -> 归零事件（判据 3 的真桥版） |
| 失败零效果 | 用桩的标志位模拟失败 | 真实 Python 分配/异常路径 + 注入到「校验已过、写未发生」的分支；release 失败计数逐项不变 |
| detach 的门 | 只看桥层按 (lang,handle) 记账（G72 不可见） | 语言侧再查自己的 dict：Python bind 自持引用同样挡住 detach（对 G72 的补强） |
| 跨实例同一语言 | 两个 lv_bridge 实例可各自注册并**同时 attach**（B8v F-8，G71 未强制） | 解释器进程单例：第二个实例 attach -> E_NOT_READY（收紧） |
| GIL 违规样例 | 无法构造（无 Python） | 可构造：无 GIL 调 PyDict_New -> CPython 崩溃（负例 ungil_access） |
| 共享代码 | bridge.c 协议层（本包一行未改） | bridge.c 协议层 + python_bridge.c 语言侧（并列共存） |

**一句话**：桩桥证明「桥这个抽象」的协议正确；真桥证明「把桥接到 CPython 上」时协议仍然成立，且暴露出只属于真运行时的行为（GIL、解释器单例、Python 析构、finalize 不可逆残余）。桩桥的 492 checks 与真桥的 259 checks 不能互相替代。

## 8 本设计会破坏的三种情况

### ① 「一个语言一个桥」在跨进程/跨解释器层面仍不成立（G71 残余）

本桥把**同进程内**的多实例收紧为解释器单例（第二实例 attach -> E_NOT_READY），
但两个宿主进程可以各自 Py_Initialize 一套 Python runtime、各自注册 "python" 桥。
规格 S4.4 的「一个语言一个桥」是内核级/进程级性质，跨进程没有注册表、没有 destroy、
也没有桥身份传递通道。**破坏场景**：两个进程交换 lv_handle 值时，epoch 命名空间即使
全局唯一（句柄表 CAS 发号）也无法证明对方用的是同一个「桥」；跨进程的资源所有权转移
在本接口上不存在可校验载体。

### ② 语言侧「值副本」引用不可见（G72 残余）

本桥能拒绝「语言侧计数表非空」的 detach（Python bind 自持引用会被挡住），
但 Python 代码可以把 handle 的 24 字节数值从 fields() 抄进任意普通容器（list、dict、
文件、另一个进程），这类引用**不经过** Handle owns / bind / ops.retain，语言侧计数表为 0。
**破坏场景**：detach 成功、解释器 finalize 后，Python 侧仍留着「句柄数值」；若内核侧
epoch/gen 尚未回收，该值在另一个解释器里可以被重新 bind —— 桥层无法观测、无法计数、
无法拒绝。这是「语言侧在 ops 之外自持引用不可见」的具体化，U-3 只能保证搬运记账这一面。

### ③ 解释器是进程级全局：detach 会拆掉同进程其它 Python 消费者

Py_Initialize/Py_FinalizeEx 是进程级操作。本桥用「进程里已有解释器则 attach 拒绝」只防住了
**attach 冲突**，防不住 **detach 的副作用**：若同进程还有其它组件（插件、日志钩子、
第三方 C 扩展）在非本桥路径上使用 Python C API，本桥 detach 的 Py_FinalizeEx 会把它们
一起终结；此后它们再调用 PyObject API 即为 UB（本机实测无 GIL 调用是崩溃）。
**破坏场景**：内核把 Python 桥当可插拔语言支持使用，而进程内另有 Python 使用者时，
一次正常 detach 就会让另一个组件进入「已 finalize 的解释器」状态；本接口没有
「引用解释器」或「共享运行时」的协商通道（G71/G74 同族）。

## 9 复核指引（不看自述，按命令复跑）

1. mingw32-make lock-check -> 期望 [lock] free（跑前）。
2. mingw32-make clean test -> 期望 exit 0、末行 [all tests passed]；日志里
   unit test_python_bridge: 259 checks, 0 failed；4 个 neg_pybridge_* 均 OK: failed as expected；
   解释器版本行 [python_bridge] embedded CPython: 3.14.6 ...。
3. 隔离单测（不依赖其它包）：用 §1 命令 4 的 cc 行编译并运行 -> 259 checks / PASS。
4. 4 个负例逐个隔离编译运行：3 个 exit 1；neg_pybridge_ungil_access 非零（0xC0000005 崩溃，
   这是「无 GIL 的 PyObject 操作被 CPython 强行拒绝」的证据，不是测试缺陷）。
5. C2/C3 结构复核：grep -nE 'lv_bridge\s*\*|lv_arena\s*\*' src/bridge/python_bridge.c 无命中（6 处 lv_bridge 字样均为注释/lv_bridge_ops 类型本身）；
   nm -u build/bridge/python_bridge.o 无 lv_arena_alloc / malloc 族；
   nm --defined-only 恰为 1 个生产符号 + 9 个 lv_pybridge__* 测试符号（全局符号共 10 个，其余均为 static）。
6. 冻结头复核：git status --porcelain 只应有 7 个新文件 + 协调者的 Makefile（4 处 PY_LIB）；
   src/bridge/bridge.h / src/lv_mps.h / src/kernel/sync.h 零改动。
7. 零效果复核：连续两次注入 release 失败后 refcount 仍为 2，清注入后两次 release 归零（负例 2 的断言）。
8. 环境实测（本报告据此声明「真解释器可用」）：Python 3.14.6 / 头文件
   C:/msys64/mingw64/include/python3.14 / 导入库 C:/msys64/mingw64/lib/libpython3.14.dll.a /
   运行库 C:/msys64/mingw64/bin/libpython3.14.dll；探针实测 30 轮 init/finalize 往返 OK。

## 10 环境与过程说明（诚实记录）

- 本包第一次全量运行被上层工具的 120 s 等待超时打断（构建进程被杀、遗留陈旧 .buildlock，
  pid 已死）；按 scripts/build-lock.sh 的陈旧锁规则接管后重跑完成。最终判据来自**完整、
  未被中断**的那次运行（full-test3.log，EXIT=0）。
- 真桥依赖 Makefile 的 PY_INC / PY_LIB：原 Makefile 只把 PY_LIB 定义、未挂到 4 处测试
  链接行；协调者本轮修正为 "$t" $(LIB) $(PY_LIB)（4 处全部命中）。本包未改 Makefile。
- 测试不 include Python.h（只经 src/bridge/python_internal.h 的诊断入口），因此测试编译行
  不需要 PY_INC，只需要链接期导入库。
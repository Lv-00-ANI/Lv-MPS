# report-B8a C 插件宿主路径（无桥）

> **一句话结论**：`src/plugin/plugin.h` 的 11 个函数符号全部实现，状态机 4 操作 × 3 态 = **12 格穷尽**；
> 18 个必须失败的负例全部如期失败，15 组变异全部被检出且对照组仍绿；
> `mingw32-make clean test` exit 0（unit 17 / negative 162 / adversarial 30）。
> **接口注释与规格原文核对出 11 条不一致**（C-1–C-11），其中 C-3 / C-6 是实质缺口，其余为引用错节、无依据或取值域缺口。

## 0 这条路径验证什么（写进报告开头）

> **C 插件不需要桥**：桥负责跨语言资源所有权转移，而 C 插件与内核同语言同 ABI，
> 转移本身就是 ABI 的一部分。

所以这条路径验证的是**内核本身**，不是抽象 —— 这是它与 Python 路径的根本区别
（`PROJECT.md` 10.1 / 10.3：C 路径验证「内核是否正确」，Python 路径验证「桥这个抽象是否正确」，**两者验证的东西不同，不能合并**）。

| 本报告验证 | 本报告不验证（不得假设） |
|---|---|
| 宿主对**外部代码**（插件）的行为时序：注册 -> init -> call -> fini -> 注销 | 桥的三条哑约束（规格 S4.4）是否成立 |
| ABI 主版本门：不符即 `E_TYPE_MISMATCH`，无兼容层 | Python 解释器嵌入、引用计数、GIL 协调 |
| fini 是 init 的逆（可观测的时序/状态部分） | 桥的所有权转移（I3）与跨语言语义 |
| 窄签名 ctx（只有 arena + 不透明 host） | 多进程/沙箱隔离强度 |

**特别说明（派单要求）**：本报告**不假设桥的行为**。文中出现「桥」仅为划界，不构成对桥实现的任何主张；
C 路径与 Python 路径的判据不可互相替代。

---

## 1 实现包报告（`audit/report-schema.md` 十字段）

| 字段 | 值 |
|---|---|
| `package` | **B8-a：C 插件宿主路径（无桥）**。实现 `src/plugin/plugin.h` 全部 11 个函数符号：`lv_host_create` / `lv_host_check_abi` / `lv_host_register` / `lv_host_init` / `lv_host_call` / `lv_host_fini` / `lv_host_unregister` / `lv_host_state` / `lv_host_count` / `lv_host_consistency` / `lv_plugin_state_name`。另有 1 个测试专用内部符号 `lv_host__inject_state`（非 static、不进公共头，见降级 D-9）。 |
| `论域版本` | `DOMAIN-1`（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；引用 `audit/domain-registry.md` 的四构造二关系、§7.6 八态、§14.7 错误码闭集；**未新增论域外类型**；**未改任何共享文件**） |
| `可写文件` | **20 个代码/测试文件 + 本报告（共 21 个）**，逐个（行数 / 字节 / SHA256 前 12 位，2026-12-09 07:25 实测）：<br>1. `src/plugin/host.c`（新建，573 行 / 22823 B / `432DD5D8D6C1`）<br>2. `tests/unit/test_plugin.c`（新建，1002 行 / 40819 B / `1946A6D52DFA`，**330 checks**）<br>3–20. 18 个负例（见 §5 表，全部 37–87 行 / 1298–4265 B）<br>21. `audit/report-B8a.md`（本文件，新建）。<br>**未改动**：`Makefile`、`scripts/`、`src/lv_mps.h`、`src/manifest.h`、`src/kernel/internal.h`、`src/plugin/plugin.h` 及全部 `src/**/*.h`（`git status --porcelain` 只有 20 个 `??` 新文件 + 本报告）。 |
| `命令` | 1. `cd C:/Users/xingg/Desktop/lv-MPS`<br>2. **最终判据（独占窗口）**：`mingw32-make clean test`（2026-12-09 07:20:23–07:23:24，耗时 181.7 s）→ `EXIT=0`<br>3. 隔离单测（不依赖其它包在途文件）：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_plugin.c src/plugin/host.c src/kernel/arena.c src/kernel/errors.c -o %TEMP%\p-host\test_plugin.exe` → exit 0（330 checks, 0 failed）<br>4. 18 个负例逐个隔离编译/运行（同 3 的 CFLAGS）：全部 exit 1（`OK: failed as expected`）<br>5. 变异测试（**15 组**；变异体全部在 `%TEMP%\p-host-mut\`，未落仓库）：单测必须红；目标负例必须 exit 0（检出）；对照负例必须 exit 1（仍绿）<br>6. `nm -u build/plugin/host.o`（3 行未定义符号，无 malloc 族）<br>7. `nm --defined-only build/plugin/host.o`（12 个符号，与接口面逐一对应）<br>8. `git status --porcelain`（清点改动）。<br>**窗口与锁**：`[lock]` 等待行 = **0**（无争用）；运行后无残留锁目录。 |
| `退出码` | **0**（最终 `mingw32-make clean test`；隔离单测 exit 0；18 个负例全部如期 exit 1；变异套件 15/15 检出、对照组全绿） |
| `产物证据` | 最终运行：**unit 17 / negative 162 / adversarial 30** 全部执行（其中本包新增 unit 1 个 + negative 18 个）；`unit test_plugin: 330 checks, 0 failed`；末行 `[all tests passed]`，`MAKE_EXIT=0`；`[lock]` 等待 0 条。<br>**复核者注意**：日志里 `FAIL: unexpectedly passed` / `BUG FOUND` 各有 1 次命中，位于 **Makefile 配方文本被 echo 的行**（第 15 / 18 行），不是测试结果；判据以 `[all tests passed]` + exit 0 为准。日志全文：`%TEMP%\p-host-final1.log`（566 行 / 65462 B @ 2026-12-09 07:23:24）。<br>产物时间戳：`build/plugin/host.o 23614 B @ 07:20:33；build/liblvmps.a 666798 B @ 07:20:34；build/test_plugin.exe 463262 B @ 07:21:06；18 个 build/neg_plugin_*.exe 07:22:19–07:22:28`。<br>`nm -u build/plugin/host.o` = **`lv_arena_alloc` / `memset` / `strcmp` 三个**（无 `malloc` / `free` / `calloc` / `realloc`；`memcpy` 在 -O2 内联）。<br>`nm --defined-only` 恰为 12 个符号：11 个 `plugin.h` 函数 + `lv_host__inject_state`（测试专用）；无越界定义、无与其它包撞名。 |
| `不变量覆盖` | **§14.2 I2（失效只返回码，绝不崩溃）**：载体 = `lv_host_lookup` 的 `E_STALE_HANDLE` 出口；判法 = 未登记 id 的 init/call/fini/unregister 四入口全部返回 `E_STALE_HANDLE` 且计数不变；负例 `neg_plugin_unknown_id`。<br>**§14.2 I1（交付给插件的缓冲区生命周期不超单次调用）精神**：载体 = `lv_host_make_ctx` 的栈上 ctx；判法 = 插件只能在回调期间看到 ctx，宿主不在回调外持有插件指针；单测 `test_lifecycle_roundtrip` 断言每次回调拿到的 ctx 都满足 `abi_major/abi_minor/arena/host` 四项。<br>**§13.0 三态不降格**：载体 = `lv_host_consistency(NULL)` → `TRI_UNDECIDABLE`（输入缺失，不降格为 LEGAL）；判法 = 单测 + 负例 `neg_plugin_consistency_half_state`。<br>**§14.7 错误码闭集**：载体 = `lv_host_err_is_closed` + `lv_host_normalize_plugin_rc`；判法 = 外部代码返回 7 / 200 时归一化为 `E_INTERNAL`，闭集内失败码原样透传；负例 `neg_plugin_out_of_set_code`。<br>**§1.5.2 R-2 / §4.1 D 块（粗粒度逆）**：载体 = 状态机 FINI 行 + 「成功 fini 回到注册态」；判法 = init(fini(x)) = x 的状态往返 + 可再次 init；负例 `neg_plugin_fini_before_init` / `neg_plugin_fini_twice`。**逐效果登记无载体**（C-6 / 缺口 G-B8-1），见「未完成 3」。<br>**§7.6 生命周期由内核强制**：载体 = 4×3 操作-状态表；判法 = 12 格穷尽（单测 `test_ops_x_states_exhaustive`）。 |
| `违规样例` | **18 个必失败样例，全部实测「隔离运行 exit 1 / 全量 `OK: failed as expected`」；且每个都在对应变异体下被检出（exit 0）**：<br>1. `neg_plugin_abi_major.c`（ABI 主版本 2 必须被拒）<br>2. `neg_plugin_vtable_null_init.c`（init 缺员）<br>3. `neg_plugin_vtable_null_fini.c`（fini 缺员）<br>4. `neg_plugin_vtable_null_call.c`（call 缺员）<br>5. `neg_plugin_fini_before_init.c`（未 init 就 fini）<br>6. `neg_plugin_fini_twice.c`（重复 fini）<br>7. `neg_plugin_unregister_unfini.c`（未 fini 就注销）<br>8. `neg_plugin_call_before_init.c`（init 前 call）<br>9. `neg_plugin_call_after_fini.c`（fini 后 call）<br>10. `neg_plugin_state_half_init.c`（半初始化中间态：回调内状态不是 REGISTERED / init 失败后不是 FAILED）<br>11. `neg_plugin_consistency_half_state.c`（consistency 对闭集外状态判 LEGAL）<br>12. `neg_plugin_ctx_narrow.c`（ctx 加宽 / 不透明 host 可改宿主登记表）<br>13. `neg_plugin_duplicate_id.c`（重复 id 覆盖身份）<br>14. `neg_plugin_capacity_full.c`（容量满静默成功）<br>15. `neg_plugin_unknown_id.c`（未登记 id 返回成功）<br>16. `neg_plugin_id_too_long.c`（64 字符 id 截断接受）<br>17. `neg_plugin_out_of_set_code.c`（闭集外错误码穿透）<br>18. **`neg_plugin_attack_no_inverse.c`（派单要求的攻击性测试：init 里分配但不登记逆动作，然后尝试 unregister —— 必须被拒）**。 |
| `未完成` | 1. **Python 桥路径不在本包范围**：本报告不假设桥的行为，不声称任何跨语言所有权结论。<br>2. **独立证伪（`tests/adversarial/adv_plugin_*.c`）不在本包写区**（k-verify 职责）：本包只交付单测 + 负例 + 变异证据；本报告不声称「主张成立」，只声称「搜索范围内未找到反例」。<br>3. **逐效果逆登记（R-2 / I0）在本层无载体**：宿主只有 vtable 级 init/fini 两个函数指针，无逐效果处置登记表参数（C-6，建议登记 G-B8-1）。<br>4. **插件宿主三态与 §7.6 八态的映射未实现**（规格未定义，本层不发明，C-7，建议登记 G-B8-2）。<br>5. **插件发现/加载未实现**：`LV_PLUGIN_ENTRY_SYMBOL` / `lv_plugin_entry_fn` 无消费者，`lv_host_register` 直接收 vtable 指针（C-8，建议登记 G-B8-3）。<br>6. **宿主无 destroy 入口**（`plugin.h` 无此声明）：生命周期绑定 arena，整块释放；这是接口事实而非遗漏。<br>7. **并发**：单线程假设（线程模型未定，collab-ledger 待 Owner 裁决 ③），未加原子操作，避免制造「宿主已线程安全」的错觉。<br>8. **`tests/unit/test_headers.c` 未包含 `plugin/plugin.h`**（该文件非本包写区）：建议协调者把第 11 个公共头加入头文件冒烟测试；本包 `host.c` / `test_plugin.c` 均已包含该头，故 `plugin.h` 已进入构建基线（B5 第 1 轮教训：未被 include 的头 = 未被验证的头）。<br>**接口内**：11 个函数全部实现，无占位、无 TODO、无桩；`nm -u` 无 malloc 族。 |
| `降级说明` | **D-1（容量/长度取值域规格未写）**：`capacity==0` 与 `capacity>0xFFFFF` 返回 NULL；id 空串或 >63 字符返回 `E_INTERNAL`（与 registry 的 G21/G26/G27 惯例一致）。<br>**D-2（次版本语义）**：主版本必须相等（不符 `E_TYPE_MISMATCH`）；插件 minor > 宿主 minor 拒绝；插件更旧（minor ≤ 宿主）接受 —— 依据 §6.6「增加可选方法不会让旧插件失效」的兼容方向，规格未给 C ABI 次版本语义（C-5）。<br>**D-3（state 未命中返回值）**：`found=false` 时返回闭集哨兵 `PLUGIN__COUNT`（与 `BOOT__COUNT` / `END__COUNT` 同法；不冒名三态之一）。<br>**D-4（回调期重入拒绝）**：`depth>0` 时 register/init/fini/unregister 一律 `E_NOT_READY`；只读查询（state/count/consistency）与嵌套 call 放行。规格无明文，是「外部代码 + 不存在半初始化中间态」的载体；代价见「破坏情况 ②」。<br>**D-5（consistency 判定域）**：空宿主 `TRI_LEGAL`（全称命题空集为真）；NULL 宿主 `TRI_UNDECIDABLE`（输入缺失）；闭集外状态或空 vtable `TRI_PROBLEM`（C-11）。<br>**D-6（外部返回码归一化）**：插件回调返回 §14.7 闭集外的值时归一化为 `E_INTERNAL`；init 失败落 `FAILED`，call 失败不改生命周期态。<br>**D-7（缺成员用 E_TYPE_MISMATCH）**：vtable 三成员缺失是「行为契约不符」（§5.1 类型是行为契约），与主版本不符同族，**不是** `E_INTERNAL`；负例钉住该选择。<br>**D-8（错误码选择）**：未 fini 注销/时序错 `E_NOT_READY(30)`、未登记 `E_STALE_HANDLE(10)`、容量满 `E_ARENA_FULL(51)`（不是 `E_POOL_FULL`）、重复 id/成员缺失 `E_TYPE_MISMATCH(11)`、参数非法 `E_INTERNAL(255)`。**需在 `audit/error-code-registry.md` 为这 5 个码增记 B8-a 发射点**（该文件非本包写区）。<br>**D-9（测试专用内部符号）**：`lv_host__inject_state` 非 static、不进公共头、不是 ABI 面（与 B1 对 `lv_ht_next_epoch_from` 的裁定同法），用于构造「半初始化中间态」证据。<br>**D-10（内存代价）**：槽 80 B；`capacity=0xFFFFF` 时槽数组约 80 MiB，create 一次付清（与 registry 的 76 MiB 同量级）；热路径零分配由单测 `test_zero_alloc_hot_path` 钉住。 |

---

## 2 判据覆盖表（派单表逐条 -> 实现 -> 单测 -> 负例）

| 判据 | 实现 | 单测 | 负例 |
|---|---|---|---|
| ABI 主版本不符 `E_TYPE_MISMATCH`，不提供兼容层 | `lv_host_check_abi`（major 不等即拒；minor 方向见 D-2） | `test_check_abi` / `test_entry_handshake` | `neg_plugin_abi_major`（主版本 2 必须被拒） |
| vtable 三成员任一 NULL 即拒绝注册 | `lv_host_register`（`E_TYPE_MISMATCH`） | `test_register_rejects_null_members` | `neg_plugin_vtable_null_init` / `_fini` / `_call`（各一条） |
| fini 必须是 init 的逆 | 状态机 FINI 行 + 成功后回 `REGISTERED` | `test_lifecycle_roundtrip` / `test_ops_x_states_exhaustive` | `neg_plugin_fini_before_init` / `neg_plugin_fini_twice` |
| 未 fini 就 unregister 必须被拒（`E_NOT_READY`） | 状态机 UNREGISTER 行（READY 禁止） | `test_lifecycle_roundtrip` / `test_ops_x_states_exhaustive` | `neg_plugin_unregister_unfini` |
| 不存在半初始化中间态：状态查询只能是三态之一 | 状态迁移在回调返回后；`lv_host_consistency` 检闭集 | `test_lifecycle_roundtrip`（回调内查状态） / `test_consistency` | `neg_plugin_state_half_init` / `neg_plugin_consistency_half_state` |
| 窄签名：ctx 只有 arena 与不透明 host | `lv_plugin_ctx` 四字段 + `lv_host_make_ctx` | `test_ctx_narrow_signature` + `test_lifecycle_roundtrip`（re_* 全 E_NOT_READY） | `neg_plugin_ctx_narrow`（结构绊线 + 能力越界） |
| **攻击性测试（派单）** | 「未 fini 不能注销」的 READY 门 | —（负例承担） | **`neg_plugin_attack_no_inverse`** |
| 行为时序：init 前/ fini 后不得 call | 状态机 CALL 行 | `test_ops_x_states_exhaustive` / `test_lifecycle_roundtrip` | `neg_plugin_call_before_init` / `neg_plugin_call_after_fini` |
| 注册身份唯一 + 容量门 | `lv_host_register`（`E_TYPE_MISMATCH` / `E_ARENA_FULL`） | `test_register_happy_and_duplicate` / `test_register_capacity_full_and_slot_reuse` | `neg_plugin_duplicate_id` / `neg_plugin_capacity_full` |
| id 长度边界（63 + NUL） | register/lookup 同口径 | `test_register_id_copy_semantics` | `neg_plugin_id_too_long` |
| 未登记 id：只返回码、不崩溃（I2） | `lv_host_lookup` | `test_null_and_unknown_inputs` | `neg_plugin_unknown_id` |
| 错误码闭集（外部返回值归一化） | `lv_host_normalize_plugin_rc` | `test_plugin_rc_normalization` | `neg_plugin_out_of_set_code` |

---

## 3 状态机：4 操作 × 3 态 = 12 格穷尽

| 操作 \ 当前态 | `PLUGIN_REGISTERED` | `PLUGIN_READY` | `PLUGIN_FAILED` |
|---|---|---|---|
| `lv_host_init` | `LV_OK` → READY | `E_NOT_READY` | `E_NOT_READY` |
| `lv_host_fini` | `E_NOT_READY` | `LV_OK` → REGISTERED（逆） | `E_NOT_READY` |
| `lv_host_call` | `E_NOT_READY` | `LV_OK`（返回值透传/归一化） | `E_NOT_READY` |
| `lv_host_unregister` | `LV_OK`（无逆可做） | **`E_NOT_READY`（未 fini）** | `LV_OK`（清理出口） |

**5 格允许 + 7 格拒绝 = 12/12**，`test_ops_x_states_exhaustive` 逐格断言返回码与后置状态。

**为什么 FAILED 允许注销**：init 失败无逆可做；fini 失败逆未完成，宿主不能替插件补偿 —— FAILED 是「本次注册的清理态」，
唯一出口是注销（与 registry 的 `FAILED -> DESTROYED` 同构，`audit/domain-registry.md`）。
若 FAILED 不可注销，则失败实例永远无法清理 —— 那是资源泄漏，不是安全（D-010 的同一论证）。

**为什么状态迁移放在回调返回之后**：若 init 回调前就置 READY，则回调失败时「READY 是假的」；
若 fini 回调前就置 REGISTERED，则 fini 失败时「逆已完成是假的」。两处都既是正确性也是可观测性
（插件可在自己的回调里查询状态，`neg_plugin_state_half_init` 把这条做成必须失败的判据）。

---

## 4 必须做的攻击性测试（派单原文 -> 逐条落地）

> 派单：**「写一个故意违纪的插件：在 init 里分配内存但不登记逆动作，然后尝试 unregister。
> 它必须被拒（未 fini）或被 consistency 检出，不能静默成功。」**

| 攻击动作 | 期望 | 实测（`neg_plugin_attack_no_inverse`） |
|---|---|---|
| 插件在 init 里 `lv_arena_alloc(ctx->arena, 64, 8)`，返回 `LV_OK` 但不登记任何逆 | 分配发生（前置条件） | `g_allocated==true`、`arena_used` 增长 |
| 攻击 1：在 **init 回调内** 调 `lv_host_unregister(h, "evil")` | 被拒（回调期不可重入） | `E_NOT_READY` |
| 攻击 2：init 返回后（READY 态）立刻 `lv_host_unregister`，绕过 fini | 被拒（未 fini） | `E_NOT_READY` |
| 拒绝后：登记项 / 状态 / 计数是否被偷改 | 不变 | 计数 1、状态 READY、found=true |
| 「被拒的注销」是否回收了 arena 字节（假装清理） | 不回收（bump 分配器语义；宿主不按插件记账） | `arena_used` 不下降 |
| 只有走完 fini（插件自报逆完成）后才允许注销 | 允许 | fini `LV_OK` -> 注销 `LV_OK`、计数 0 |

**结论**：该违纪插件**不能静默成功** —— 它被「未 fini 不能注销」的 READY 门拒绝；
**但宿主也无法检出它分配的资源没有逆**：consistency 只校验状态闭集，arena 是调用方的、宿主不按插件记账。
这正是「破坏情况 ①」与缺口 C-6/G-B8-1 的可执行证据。

---

## 5 接口注释与规格原文逐条核对（派单硬纪律 4）

> 方法：逐行读 `src/plugin/plugin.h` 的注释，与 `docs/spec/LV-MPS-ENG-SPEC-001@v1.2` 原文（行号）及 `PROJECT.md` 对照。
> 判定分四类：**矛盾 / 无依据 / 缺口（取值域） / 已确认一致**。**本包只上报，不改共享头**（plugin.h 是协调者写区）。

| # | 接口注释原文（位置） | 规格/章程原文（行号） | 判定 |
|---:|---|---|---|
| C-1 | `C 插件与内核共享同一 ABI，无桥（规格 S1.3 / S4.4）`（`plugin.h:1`） | §1.3（187–195）是三层构件与单根加载链，**无 ABI 内容**；§4.4（623–637）是桥，字面为「**一个语言一个桥**，桥必然在内核态」（625）。「C 不需要桥」的依据在 **`PROJECT.md` 10.1/10.3（254、275–278）**；且 §17（2385–2390）把「**纯裸 ABI 无桥**」列为**已放弃方案**（理由：崩溃同进程、无类型检查、内存自管）。 | **引用错节 + 规格缺节（无依据）**。规格无「C 插件 ABI/宿主」章节；§4.4 与 §17 的字面与 `PROJECT.md` 10.3 冲突，需 ADR 裁决。建议登记 **G-B8-0**。 |
| C-2 | `插件入口上下文：窄签名（规格 S4.8：参数越多，启动路径越多）`（16–17） | §4.8（686–694）是「单实例锁与唯一入口」，691 行「窄签名（入口参数极少）｜参数越多，启动路径越多」讲的是**系统唯一可执行入口**，不是插件回调 ctx。 | **原则挪用**：同一句话，对象不同。窄签名方向可类推，但「规格 S4.8」不是插件 ctx 的依据。 |
| C-3 | `插件只能拿到 arena 与不透明宿主句柄，拿不到内核内部指针`（17–18） | §4.4 哑桥三约束第 2 条（632）「只通过内核协议交互，不直接持有内核指针」是**桥**的约束；C 路径无桥，本条是类比移植。 | **矛盾（类型不透明 ≠ 能力隔离）**：`ctx->host` 实际是 `lv_host*`（内核对象指针）；同进程同 ABI 下插件可把它转回 `lv_host*` 并调用**全部** `lv_host_*` 入口（含 register/unregister）。「不透明」只挡字段布局，不挡 API 能力。本层用 D-4 的时序门缓解，但那是「约定不要做」，不是 §16.7 的「结构上做不到」。 |
| C-4 | `插件必须导出三项，缺一即拒绝注册`（25） | 规格**无** init/fini/call 三元组；§3.1（341–345）插件定义是「可撤销的变更 + 可响应的依赖 + 经统一中介读写」；§1.5.2（242–268）只讲逆登记在内核，无 ABI 回调生命周期。 | **无依据（实现选择）**。且「三项」与结构体四字段（`id` + 三函数指针）措辞不一致 —— `id` 不是回调。建议登记 **G-B8-3**（与 C-8 同一缺口族）。 |
| C-5 | `ABI 检查：主版本不符返回 E_TYPE_MISMATCH，不提供兼容层`（45–46） | §11.5（1669–1677）「主版本不同即不兼容」是**协议引用**的兼容规则；§6.6（899）「增加可选方法不会让旧插件失效」是协议 `interface_hash` 的次版本语义。两者都不是 C ABI 版本规则。 | **跨对象挪用 + 次版本语义缺口**：minor 方向规格未写，本实现见 D-2。 |
| C-6 | `卸载 = fini + 注销。未 fini 就 unregister 必须被拒（E_NOT_READY）`（52） | §4.1 D 块（582、589–594）「卸载必须是加载的逆」支持「fini 是逆」；但 §1.5.2 R-2 判据 2（262）要求「处置的执行入口指向**内核可调用的地址，不是插件私有函数指针**」—— `fini` 的实现体是插件私有代码，内核只持有 vtable 里的函数指针；**逐效果处置登记表在本层没有载体**（与 B7-a 的 G45 同族）。 | **部分一致 + 证明义务不可执行**：本层能强制「未 fini 不能注销」的**时序**，不能强制「fini 真的撤销了 init 的全部效果」。攻击性测试 `neg_plugin_attack_no_inverse` 钉住这一边界。建议登记 **G-B8-1**（实质缺口）。 |
| C-7 | 三态 `PLUGIN_REGISTERED / PLUGIN_READY / PLUGIN_FAILED`（55–60） | §7.6（1069–1089）八态生命周期 `CREATED/LOADING/READY/RUNNING/DRAINING/DRAINED/FAILED/DESTROYED`；**两套生命周期的映射未定义**。 | **两套生命周期并存 + 映射缺口**：本层不发明映射（spec-gaps 纪律）。建议登记 **G-B8-2**。注意 §7.6 的 `LOADING` 是合法中间态，与「不存在半初始化中间态」不是同一套状态机，不能互相引用。 |
| C-8 | `LV_PLUGIN_ENTRY_SYMBOL` / `lv_plugin_entry_fn`（33–35） | 无任何函数消费；`lv_host_register` 直接收 vtable 指针，宿主没有「按符号发现插件」的入口。规格无入口符号约定。 | **无依据 + 死声明**；且与 41 行「内核只看到一个 vtable 指针」自相矛盾 —— 若入口符号是既有约定，加载路径就存在第二形态（entry_fn 握手），而宿主 API 不体现它。本包在 `test_entry_handshake` 中演示握手（major 2 被拒），但**不声称宿主消费该符号**。建议登记 **G-B8-3**。 |
| C-9 | `lv_host *lv_host_create(lv_arena *a, uint32_t capacity)`（39） | 规格未定义 capacity 上下界与 0 语义（§4.5 池容量上限 0xFFFFF 属资源池，G27 同类缺口）；id 长度上限亦未写。 | **缺口（取值域）**：实现按 registry 惯例（0 与 >0xFFFFF 返回 NULL；id ≤63），见 D-1。 |
| C-10 | `lv_plugin_state lv_host_state(const lv_host *h, const char *id, bool *found)`（62） | 未定义 `found=false` 时返回什么。 | **缺口（返回值域）**：实现返回 `PLUGIN__COUNT` 哨兵（不冒名三态），见 D-3。 |
| C-11 | `判据：注册表里所有插件要么 READY 要么 FAILED 或 REGISTERED，不存在半初始化中间态`（65–67） | 未定义空宿主、NULL 宿主、损坏槽位的判定。 | **缺口（判定域）**：实现为 空→LEGAL / NULL→UNDECIDABLE / 闭集外→PROBLEM（见 D-5）；且 consistency **只能**检出闭集外状态，检不出「插件分配资源不登记逆」（C-6 同一缺口）。 |

**已核对一致（不多报）**：`lv_plugin_vtable` 三成员签名与 `lv_plugin_ctx` 四字段（18–31）内部自洽；`lv_host` 不透明转发声明（37）与 `ctx.host` 的 `void*` 形态一致；`lv_err` 返回约定与 §14.7 闭集一致；「注销 = fini + 注销」的**时序**部分与 §4.1 D 块一致（差异见 C-6）；`lv_plugin_state_name` 的闭集外哨兵与 `lv_state_name` / `lv_end_kind_name` 同口径。

---

## 6 变异测试记录（15/15 检出；对照组负例全部仍绿）

> 判据（派单）：删掉一条关键检查 -> 对应用例变红，且对照组负例仍绿。每条变异体单独编译，未落仓库（`%TEMP%\p-host-mut\`）。

| 变异体 | 删/改的关键检查 | 单测 | 目标负例（exit 0 = 检出） | 对照负例（exit 1 = 仍绿） |
|---|---|---|---|---|
| M01 | ABI 主版本检查删除（major 2 返回 `LV_OK`） | RED（7 failed） | `neg_plugin_abi_major` DETECTED | `neg_plugin_fini_twice` GREEN |
| M02 | init 成员 NULL 检查删除 | RED（3 failed） | `neg_plugin_vtable_null_init` DETECTED | `neg_plugin_vtable_null_fini` GREEN |
| M03 | fini 成员 NULL 检查删除 | RED（3 failed） | `neg_plugin_vtable_null_fini` DETECTED | `neg_plugin_vtable_null_init` GREEN |
| M04 | call 成员 NULL 检查删除 | RED | `neg_plugin_vtable_null_call` DETECTED | `neg_plugin_vtable_null_init` GREEN |
| M05 | FINI 允许从 REGISTERED 执行 | RED | `neg_plugin_fini_before_init` DETECTED | `neg_plugin_call_before_init` GREEN |
| M06 | fini 成功后不回注册态（逆不成立） | RED | `neg_plugin_fini_twice` DETECTED | `neg_plugin_duplicate_id` GREEN |
| M07 | UNREGISTER 允许从 READY 执行 | RED（10 failed） | `neg_plugin_unregister_unfini` + `neg_plugin_attack_no_inverse` DETECTED | `neg_plugin_fini_before_init` GREEN |
| M08 | init 回调前置 READY（早产状态迁移） | RED（1 failed） | `neg_plugin_state_half_init` DETECTED | `neg_plugin_vtable_null_init` GREEN |
| M09 | 回调期注销深度门删除 | RED（75 failed） | `neg_plugin_attack_no_inverse` DETECTED | `neg_plugin_call_after_fini` GREEN |
| M10 | consistency 不检查闭集外状态 | RED（2 failed） | `neg_plugin_consistency_half_state` DETECTED | `neg_plugin_unknown_id` GREEN |
| M11 | 闭集外错误码归一化关闭 | RED（2 failed） | `neg_plugin_out_of_set_code` DETECTED | `neg_plugin_duplicate_id` GREEN |
| M12 | id 64 字符检查删除（截断接受） | RED（2 failed） | `neg_plugin_id_too_long` DETECTED | `neg_plugin_unknown_id` GREEN |
| M13 | 容量门返回成功（不截断登记） | RED（2 failed） | `neg_plugin_capacity_full` DETECTED | `neg_plugin_duplicate_id` GREEN |
| M14 | 重复 id 检查删除 | RED（3 failed） | `neg_plugin_duplicate_id` DETECTED | `neg_plugin_capacity_full` GREEN |
| M15 | CALL 允许从 REGISTERED 执行 | RED（6 failed） | `neg_plugin_call_before_init` + `neg_plugin_call_after_fini` DETECTED | `neg_plugin_fini_twice` GREEN |

**为什么必须有对照组**：只证明「变异后负例 exit 0」不足以排除「变异把整个宿主搞坏了」的替代解释；
对照组负例在同样变异体下仍 exit 1，证明失败是**定向的**（B2-a / B7-a 同法，已成本项目惯例）。

---

## 7 本设计会破坏的三种情况

**① 「fini = 逆」只有粗粒度时序门 —— 插件在 init 里分配的资源可以不登记逆，宿主检不出。**
触发：插件 init 调 `lv_arena_alloc(ctx->arena, ...)` 或做任何外部效果，返回 `LV_OK` 但不登记逆动作（本层也没有逐效果登记入口，C-6）。
后果：`lv_host_unregister` 只检查状态（READY 拒绝），不检查「效果是否已撤销」；一旦插件走完 `fini`（哪怕 `fini` 什么都不做），注销就成功，效果残留且从登记表消失 —— 这正是 §8.11 细节一警告的「撤销校验假通过」。arena 是调用方的，宿主不按插件记账，残留只能靠 arena 整体 reset/destroy 兜底。
判据：`neg_plugin_attack_no_inverse` —— 分配发生、`unregister` 在 READY 态被拒；但 `fini` 返回 `LV_OK` 后即放行，宿主没有任何数据可用于判断逆是否真的完成。

**② 「不透明 host」只是类型不透明，不是能力隔离 —— 插件可保存 `ctx->host` 在回调之外重入全部宿主 API。**
触发：插件把 `ctx->host` 存进自己的静态变量，回调返回后在「插件自己的时序」里调 `lv_host_unregister(h, "other")` / `lv_host_register` / `lv_host_init`。单线程假设下宿主无法区分「调用者是插件还是内核」。
后果：C 路径没有进程边界、没有句柄权限位，「插件拿不到内核内部指针」在**能力**意义上不成立（C-3）。本层的 D-4 只拦「回调期间」的重入；回调之间的重入无法拦。与 §16.7「结构上做不到强于约定不要做」冲突 —— 本层是约定强度。
判据：`neg_plugin_ctx_narrow` 断言 `ctx.host` 不是 arena、`sizeof(lv_plugin_ctx)` 保持窄形态、回调期改状态被拒；但**回调外**的重入无载体可测（宿主是单线程无凭证的）。

**③ 「三态 + consistency」只能检出状态闭集外的损坏，不能证明覆盖 —— 空宿主与合法三态都判 LEGAL。**
触发：宿主为空（`count==0`）时 consistency 返回 `TRI_LEGAL`；或者一个插件**确实**在合法三态内但行为已坏（init 里分配、fini 不撤销）时，consistency 仍 LEGAL。
后果：这正是 §13.10 第 2 类假绿「被测的量恒为空」的同族 —— `TRI_LEGAL` 只证明「已登记槽位都在闭集内」，不证明「确实检查过任何插件」，更不证明「插件行为正确」。本层没有 `expected` 基数参数（`lv_host_consistency` 签名不可改，plugin.h 是共享头），所以无法像 `lv_report` 那样用 `checked vs expected` 表达覆盖面。
判据：单测 `test_create_ok_and_empty` / `test_consistency` —— 空宿主 LEGAL、注入闭集外状态才 PROBLEM；两者之间没有「检查过但没发现问题」的第三档。

---

## 8 与 Python 路径的边界（本报告不假设桥的行为）

| 项 | C 路径（本包） | Python 路径（不在本包） |
|---|---|---|
| 是否需要桥 | **不需要**（同语言同 ABI） | 需要（嵌入解释器 + 引用计数 + GIL 协调） |
| 验证对象 | **内核本身**（宿主对插件的行为时序） | **桥这个抽象**（跨语言所有权转移） |
| 关键不变量 | 行为时序一致（init/fini/call/注销）、ABI 门、三态闭集 | I3（桥不得分配交还给内核的内存）、I1 的跨语言版本、GIL 下的所有权 |
| 本报告的结论能否外推 | **不能**：C 路径成立不推出桥成立 | **不能**：桥的行为未在本包出现 |

`PROJECT.md` 10.3 明文「两者验证的东西不同，不能合并」；本报告严格只覆盖 C 侧。

---

## 9 规格缺口建议（编号由协调者分配，本包不自行落 `spec-gaps.md`）

| 建议编号 | 位置 | 缺口 | 本包处理 |
|---|---|---|---|
| G-B8-0 | 规格 S1.3 / S4.4 / §17 | 规格无「C 插件 ABI/宿主」章节；§4.4 字面「一个语言一个桥」与 `PROJECT.md` 10.3「C 不需要桥」冲突；§17 把「纯裸 ABI 无桥」列为已放弃 | 本层按 `PROJECT.md` 实现；**需 ADR 裁决**（C-1） |
| G-B8-1 | 规格 §1.5.2 R-2 / §14.2 I0 | 逐效果处置登记在本层无载体：宿主只有 vtable 级 init/fini，无登记表参数；「fini 返回 OK」≠「逆已完成」（C-6） | 只强制时序门；登记（破坏情况 ①） |
| G-B8-2 | 规格 §7.6 | 插件宿主三态与八态生命周期的映射未定义（C-7） | 不发明映射；登记 |
| G-B8-3 | 规格 无对应节 | `LV_PLUGIN_ENTRY_SYMBOL` / `lv_plugin_entry_fn` 无消费者；「插件必须导出三项」无规格依据（C-4/C-8） | 实现 `lv_host_register` 直收 vtable；握手仅由单测演示 |
| G-B8-4 | 规格 无对应节 | `lv_host_create` 的 capacity 上下界/0 语义、id 长度上限、state 未命中返回值、consistency 空/损坏判定均未定义（C-9/C-10/C-11） | 按 registry 惯例实现，D-1/D-3/D-5 |
| G-B8-5 | `audit/error-code-registry.md` | `E_TYPE_MISMATCH` / `E_NOT_READY` / `E_STALE_HANDLE` / `E_ARENA_FULL` / `E_INTERNAL` 的 B8-a 发射点未登记 | 本包不改该文件；建议协调者增记 |

---

## 10 复核指引（协调者按此逐条复核，不看自述）

1. `mingw32-make clean test` 重跑 → 期望 exit 0、末行 `[all tests passed]`、`unit test_plugin: 330 checks, 0 failed`。
2. 隔离编译 `tests/unit/test_plugin.c src/plugin/host.c src/kernel/arena.c src/kernel/errors.c` → 期望 exit 0（不依赖其它包在途文件；B1 第 12 轮的隔离构建纪律）。
3. `nm -u build/plugin/host.o` → 期望只有 `lv_arena_alloc` / `memset` / `strcmp`（无 malloc 族）。
4. 18 个负例逐个跑 → 期望全部 exit 1；每个负例的期望码在文件头注释中写明。
5. 变异：`%TEMP%\p-host-mut\manifest.json` 含 15 组变异体与目标/对照负例；重跑应得 15/15 检出、对照组全绿。
6. `git status --porcelain` → 期望只有本包 20 个新文件 + 本报告，**无共享文件改动**。

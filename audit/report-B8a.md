# report-B8a C 插件宿主路径（无桥）

> **一句话结论**：`src/plugin/plugin.h` 的 11 个函数符号全部实现；B8v 证伪提出的 **U-1（FAILED 绕过 fini 义务）**、
> **U-2（vtable 无 ABI 版本字段）** 两条裁定已落地（G75 / G76），状态机改为 4 操作 × 3 态新前置集（5 允许 / 7 拒绝）；
> **18 个负例 → 21 个负例**（新增 3 条回归钉），**18 组变异 18/18 检出**且对照组全绿；
> `mingw32-make clean test` **exit 0**（unit 19 / negative 199 / adversarial 48，末行 `[all tests passed]`）。
> 接口注释与规格原文核对结论 11 条（C-1–C-11），其中 C-1 / U-2 已由协调者改头关闭。

## 0 这条路径验证什么（写进报告开头）

> **C 插件不需要桥**：桥负责跨语言资源所有权转移，而 C 插件与内核同语言同 ABI，
> 转移本身就是 ABI 的一部分。

所以这条路径验证的是**内核本身**，不是抽象 —— 这是它与 Python 路径的根本区别
（`PROJECT.md` 10.1 / 10.3：C 路径验证「内核是否正确」，Python 路径验证「桥这个抽象是否正确」，
**两者验证的东西不同，不能合并**；协调者裁定 **D-023 / G63**：S17 放弃的是「裸 ABI 作为所有语言的通用边界」，
C 的桥退化为**恒等桥**，每个语言一个桥仍然成立）。

| 本报告验证 | 本报告不验证（不得假设） |
|---|---|
| 宿主对**外部代码**（插件）的行为时序：注册 -> init -> call -> fini -> 注销；**FAILED 态的逆义务路径** | 桥的三条哑约束（规格 S4.4）是否成立 |
| ABI 门：**注册时用插件自报的 abi_major/abi_minor 校验**（G76），不符即 `E_TYPE_MISMATCH` | Python 解释器嵌入、引用计数、GIL 协调 |
| fini 是 init 的逆：合法前置 `{READY, FAILED}`（G75）；成功 fini 回到注册态 | 桥的所有权转移（I3）与跨语言语义 |
| 窄签名 ctx（只有 arena + 不透明 host） | 多进程/沙箱隔离强度 |
| 行为时序门：init 前 / fini 后不得 call；未 fini（含 FAILED）不得注销 | 逐效果处置登记（G64，本层无载体） |

**特别说明（派单要求）**：本报告**不假设桥的行为**。U-3 / U-4 属 B8-b 桥路径（b-bridge 执行），不在本包范围；
文中出现「桥」仅为划界。

---

## 1 实现包报告（`audit/report-schema.md` 十字段）

| 字段 | 值 |
|---|---|
| `package` | **B8-a：C 插件宿主路径（无桥）**。实现 `src/plugin/plugin.h` 全部 11 个函数符号：`lv_host_create` / `lv_host_check_abi` / `lv_host_register` / `lv_host_init` / `lv_host_call` / `lv_host_fini` / `lv_host_unregister` / `lv_host_state` / `lv_host_count` / `lv_host_consistency` / `lv_plugin_state_name`；另有测试专用内部符号 `lv_host__inject_state`（非 static、不进公共头，D-9）。**本轮（B8v 裁定落地）**：G75 fini 前置改为 `{READY, FAILED}`；G76 `lv_host_register` 用 vtable 自报版本校验；2 个证伪用例转为回归钉；新增 3 个负例；重做 18 组变异。 |
| `论域版本` | `DOMAIN-1`（绑定 `LV-MPS-ENG-SPEC-001@v1.2`；引用 `audit/domain-registry.md` 的四构造二关系、§7.6 八态、§14.7 错误码闭集、`audit/spec-gaps.md` 的 G63–G68 / G75 / G76；**未新增论域外类型**）。**未改共享文件**：`src/plugin/plugin.h` 的两次修订由协调者提交（1b33ce4），本包只消费。 |
| `可写文件` | **33 个代码/测试文件 + 本报告（共 34 个）**（行数 / 字节，2026-12-09 15:40 实测；哈希为 SHA256 前 12 位）：<br>1. `src/plugin/host.c`（588 行 / 24421 B / `2106BA09E4A1`）<br>2. `tests/unit/test_plugin.c`（1064 行 / 44694 B / `62733B05C31C`，**360 checks**）<br>3–23. 21 个负例（见 §6 表；其中 3 个本轮新增：`neg_plugin_failed_unfini_unregister` 63 行、`neg_plugin_failed_fini_unreachable` 51 行、`neg_plugin_self_abi_mismatch` 79 行；其余 18 个只改 vtable 初始化器与受影响的期望值）<br>24–33. 10 个 `tests/adversarial/adv_plugin_*.c`（**经协调者明确授权、唯我执行**更新：初始化器改新布局 + 期望值改新语义；攻击构造保留、用例 0 删减；其中 2 个原本断言「缺陷存在」的用例改为**回归钉**，见 §2.3）<br>34. `audit/report-B8a.md`（本文件）。<br>**未改动**：`Makefile`、`scripts/`、`src/lv_mps.h`、`src/manifest.h`、`src/kernel/internal.h`、`src/plugin/plugin.h` 及全部 `src/**/*.h`、`src/kernel/sync.*`、`src/bridge/*`、`tests/**/adv_bridge_*`、`tests/**/neg_bridge_*`、`tests/unit/test_bridge.c`。 |
| `命令` | 1. `cd C:/Users/xingg/Desktop/lv-MPS`<br>2. **最终判据（串行独占窗口，入口先 `mingw32-make lock-check`）**：`mingw32-make clean test` → 2026-12-09 15:50:13–15:52:42，`EXIT=0`，149.6 s；日志 `%TEMP%\p-host-u12c.log`（683 行 / 78250 B）；同一代码快照的前一窗口 15:37:30–15:40:07 亦 `EXIT=0`（157.4 s，`%TEMP%\p-host-u12b.log`），`[lock]` 等待行 **0**，`BUG FOUND` **0**，`FAIL: unexpectedly passed` **0**，末行 `[all tests passed]`<br>3. 隔离单测：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/unit/test_plugin.c src/plugin/host.c src/kernel/arena.c src/kernel/errors.c -o %TEMP%\p-host3\test_plugin.exe` → exit 0（360 checks, 0 failed）<br>4. 21 个负例逐个隔离编译/运行（同 3 的 CFLAGS）：全部 exit 1<br>5. 10 个 `adv_plugin_*` 逐个隔离运行：全部 exit 0（ADV PASS，共 **722 427 checks**）<br>6. 变异测试（**18 组**；变异体在 `%TEMP%\p-host-mut2\`，未落仓库）：单测必须红；负例目标必须 exit 0（检出）；adv 目标必须 exit≠0（回归钉检出）；对照负例必须 exit 1<br>7. `nm -u build/plugin/host.o`（`lv_arena_alloc` / `memset` / `strcmp` 三个，无 malloc 族）<br>8. 过程记录：15:28–15:31 的一次全量运行 `EXIT=2`，**唯一红点**为 `adv_bridge_detach_no_silent_discard`（b-bridge 在途 U-3 修复未同步，非本包）；15:37 与 15:50 两次串行重跑均 `EXIT=0`，本表以 15:50 最终窗口为准。 |
| `退出码` | **0**（最终 `mingw32-make clean test`；隔离单测 exit 0；21 个负例全部如期 exit 1；10 个 adv_plugin 全 PASS；变异 18/18 检出、对照组全绿） |
| `产物证据` | 最终运行：**unit 19 / negative 199 / adversarial 48** 全部执行；本包 `unit test_plugin: 360 checks, 0 failed`；21 个 `neg_plugin_*` 逐个 `OK: failed as expected`（脚本核对：每个 `[negative] neg_plugin_` 行后紧跟 OK，无例外）；10 个 `adv_plugin_*` 全 `ADV PASS`（79 / 34 / 562 / 27 / 52 / 114 / 55 / 50 / 1453 / 720001 checks，合计 **722 427**）；末行 `[all tests passed]`，`MAKE_EXIT=0`；`[lock]` 等待 0 条。<br>产物时间戳（最终窗口）：`build/plugin/host.o 23850 B @ 15:50:19；build/liblvmps.a 715298 B @ 15:50:19；build/test_plugin.exe 477148 B @ 15:50:36；build/adv_plugin_failed_cleanup_bypass.exe 317834 B @ 15:52:36；build/neg_plugin_self_abi_mismatch.exe 305790 B @ 15:51:43；build/neg_plugin_failed_unfini_unregister.exe 305077 B @ 15:51:41；build/neg_plugin_failed_fini_unreachable.exe 305025 B @ 15:51:41`（`liblvmps.a` 大小含并行包改动，非本包）。<br>`nm -u build/plugin/host.o` = `lv_arena_alloc / memset / strcmp`（无 `malloc` / `free` / `calloc` / `realloc`；`memcpy` 在 -O2 内联）。`nm --defined-only` = 11 个 `plugin.h` 函数 + `lv_host__inject_state`，无越界定义。<br>变异：**18/18 检出**（见 §7），对照组 18/18 仍绿。<br>提交状态：本包 33 个代码/测试文件已由协调者随 705debc 提交；本报告为追加修改。 |
| `不变量覆盖` | **§14.2 I2（失效只返回码，绝不崩溃）**：载体 = `lv_host_lookup` 的 `E_STALE_HANDLE` 出口；判法 = 未登记 id 的 init/call/fini/unregister 四入口全部 `E_STALE_HANDLE` 且计数不变；负例 `neg_plugin_unknown_id`。<br>**§14.2 I1 精神（缓冲区生命周期不超单次调用）**：载体 = `lv_host_make_ctx` 栈上 ctx；单测断言每次回调拿到的 ctx 都满足 `abi_major/abi_minor/arena/host`。<br>**§13.0 三态不降格**：载体 = `lv_host_consistency(NULL)` → `TRI_UNDECIDABLE`；负例 `neg_plugin_consistency_half_state`。<br>**§14.7 错误码闭集**：载体 = `lv_host_err_is_closed` + `lv_host_normalize_plugin_rc`；负例 `neg_plugin_out_of_set_code`。<br>**§1.5.2 R-2 / §4.1 D 块（粗粒度逆 + G75 失败态路径）**：载体 = 状态机 FINI 行（`READY/@FAILED` 都放行）+ 成功 fini 回注册态 + UNREGISTER 只放行 REGISTERED；判法 = 12 格穷尽 + init 失败/ fini 失败两条失败路径；负例 `neg_plugin_failed_fini_unreachable` / `neg_plugin_failed_unfini_unregister` / `neg_plugin_fini_before_init` / `neg_plugin_fini_twice`。**逐效果登记仍无载体**（G64）。<br>**§7.6 生命周期由内核强制**：载体 = 4×3 表；判法 = 12 格穷尽（`test_ops_x_states_exhaustive` + `adv_plugin_lifecycle_gate_matrix`）。<br>**G76 / ABI 门（注册路径）**：载体 = `lv_host_register` 首段的 `lv_host_check_abi(vt->abi_major, vt->abi_minor)`；判法 = 自报 2.0 / 0.0 / 1.1 全拒、1.0 接受；负例 `neg_plugin_self_abi_mismatch` + 回归钉 `adv_plugin_abi_register_unchecked`。 |
| `违规样例` | **21 个必失败样例，全部实测「隔离运行 exit 1 / 全量 `OK: failed as expected`」；每个都被对应变异体检出**：<br>1. `neg_plugin_abi_major.c`（主版本 2 被拒：纯函数 + 握手 + 登记）<br>2–4. `neg_plugin_vtable_null_{init,fini,call}.c`（三成员缺一）<br>5. `neg_plugin_fini_before_init.c`（REGISTERED 不能 fini）<br>6. `neg_plugin_fini_twice.c`（重复 fini）<br>7. `neg_plugin_unregister_unfini.c`（READY 不能注销）<br>8. **`neg_plugin_failed_unfini_unregister.c`（G75：FAILED 未 fini 直接注销必须被拒 —— U-1 回归钉）**<br>9. **`neg_plugin_failed_fini_unreachable.c`（G75：FAILED 上 fini 必须可达，回调必须进入 —— U-1 回归钉）**<br>10. **`neg_plugin_self_abi_mismatch.c`（G76：vtable 自报 major=2 / major=0 / 次版本高于宿主必须被拒 —— U-2 回归钉）**<br>11. `neg_plugin_call_before_init.c`<br>12. `neg_plugin_call_after_fini.c`<br>13. `neg_plugin_state_half_init.c`（半初始化中间态）<br>14. `neg_plugin_consistency_half_state.c`<br>15. `neg_plugin_ctx_narrow.c`（ctx 加宽 / 不透明 host 能力越界）<br>16. `neg_plugin_duplicate_id.c`<br>17. `neg_plugin_capacity_full.c`<br>18. `neg_plugin_unknown_id.c`<br>19. `neg_plugin_id_too_long.c`<br>20. `neg_plugin_out_of_set_code.c`（含 FAILED 必须先 fini 再注销）<br>21. **`neg_plugin_attack_no_inverse.c`（派单要求的攻击性测试；G75 后失败态变体由 #8 覆盖）**。 |
| `未完成` | 1. **B8v U-3 / U-4 属桥路径**（b-bridge），不在本包；本报告不假设桥行为。<br>2. **独立证伪（`tests/adversarial/adv_plugin_*.c`）本轮由协调者授权本包更新期望值**（唯我执行）：本包不声称「证伪独立」，只声称「按裁定同步后仍是回归钉」；v-b8 的原始反例记录保留在 `audit/report-B8v.md`（其冻结哈希与 22 组变异已被本轮取代，见 §11）。<br>3. **逐效果逆登记（R-2 / I0）在本层无载体**（G64）：G75 只关闭「FAILED 无逆路径」，不能证明「fini 真的撤销了 init 的效果」；`adv_plugin_evil_init_no_inverse` 仍演示全绿 + arena 泄漏。<br>4. **插件宿主三态与 §7.6 八态映射未实现**（G66，本层不发明）。<br>5. **插件发现/加载未实现**：`LV_PLUGIN_ENTRY_SYMBOL / lv_plugin_entry_fn` 仍无消费者（G67）；G76 后版本在 vtable 里，但静态注册仍是调用方手工调 `register`。<br>6. **宿主无 destroy 入口**（`plugin.h` 无声明）：生命周期绑定 arena。<br>7. **并发**：单线程假设（线程模型未定；T1-a 并发原语属 t1-sync 包，非本层）。<br>8. **`tests/unit/test_headers.c` 未含 `plugin/plugin.h`**（非本包写区）；本包 `host.c / test_plugin.c` 包含它，故已进入构建基线。<br>**接口内**：11 个函数全部实现，无占位、无 TODO、无桩；`nm -u` 无 malloc 族。 |
| `降级说明` | **D-1（容量/长度取值域）**：`capacity==0` 与 `>0xFFFFF` 返回 NULL；id 空串/>63 字符 `E_INTERNAL`（与 registry 的 G21/G26/G27 惯例一致；G68）。<br>**D-2（次版本语义）**：主版本必须相等；插件 minor > 宿主 minor 拒绝；更旧接受（依据 §6.6 兼容方向；规格未给 C ABI 次版本语义）。**G76 起该规则同时用于注册门。**<br>**D-3（state 未命中）**：`found=false` 返回 `PLUGIN__COUNT` 哨兵（不冒名三态）。<br>**D-4（回调期重入拒绝）**：`depth>0` 时 register/init/fini/unregister 一律 `E_NOT_READY`；只读查询与嵌套 call 放行。规格无明文，是「外部代码 + 无半初始化中间态」的载体；代价见 §8 破坏情况 ②。<br>**D-5（consistency 判定域）**：空宿主 `LEGAL`；NULL 宿主 `UNDECIDABLE`；闭集外状态 / 空 vtable `PROBLEM`（G67 相邻）。<br>**D-6（外部返回码归一化）**：§14.7 闭集外值归一化 `E_INTERNAL`；init/fini 失败落 FAILED，call 失败不改生命周期态。<br>**D-7（缺成员用 E_TYPE_MISMATCH）**：vtable 缺 init/fini/call 是行为契约不符（§5.1），与 ABI 不符同族，不是 `E_INTERNAL`。<br>**D-8（错误码选择）**：时序错 `E_NOT_READY(30)`、未登记 `E_STALE_HANDLE(10)`、容量满 `E_ARENA_FULL(51)`、重复 id/成员缺失/ABI 不符 `E_TYPE_MISMATCH(11)`、参数非法 `E_INTERNAL(255)`。**已在 `audit/error-code-registry.md` 的 B8 发射点登记项内**（该文件非本包写区；B9 核对）。<br>**D-9（测试专用内部符号）**：`lv_host__inject_state` 非 static、不进公共头（与 B1 `lv_ht_next_epoch_from` 同法）。<br>**D-10（内存代价）**：槽 80 B；`capacity=0xFFFFF` 时约 80 MiB，create 一次付清；热路径零分配（`test_zero_alloc_hot_path`）。<br>**D-11（G75 后的状态语义）**：FAILED 上成功 fini 回到 `REGISTERED`（可重新 init，也可注销）；fini 失败留在 FAILED 并允许重试；FAILED 上 init/call 仍拒。**不含第四态**。<br>**D-12（G76 的校验顺序）**：register 顺序 = h/vt 非空 → 重入门 → **自报版本门** → id 合法性 → 三成员 → 重复 id → 容量；版本门在 id/成员检查之前，保证「外国 ABI 一律先报 `E_TYPE_MISMATCH`」。<br>**D-13（adv 更新的授权边界）**：只改初始化器与新语义期望值；2 个证伪用例（bypass / abi_unchecked）改为回归钉；**未删任何用例**；对应用例 checks 变化已在 §2.3 列明。 |

---

## 2 B8v 裁定落地（U-1 / U-2）

> 来源：`audit/report-B8v.md`（v-b8，18 个对抗用例 / 80 万断言）；裁定见 `audit/collab-ledger.md`
> 「B8 证伪：4 条不一致的裁定」；缺口编号 `audit/spec-gaps.md` **G75 / G76**。

### 2.1 U-1：FAILED 绕过 fini 义务 —— 真缺陷（G75）

| 项 | 旧行为（被证伪） | 新行为（本轮实现） |
|---|---|---|
| init 失败 -> FAILED 后 `fini` | `E_NOT_READY`，回调 0 次 —— **逆不可达** | `LV_OK`，回调进入 1 次，成功后回 `REGISTERED` |
| FAILED 后 `unregister` | `LV_OK` —— **partial effect 静默丢弃** | `E_NOT_READY`（必须先 fini） |
| fini 失败 -> FAILED 后重试 `fini` | `E_NOT_READY`（无重试路径） | 允许重试；失败留 FAILED |
| READY 后 `unregister` | `E_NOT_READY` | 不变（READY 门保持） |
| 注销的合法前置 | `REGISTERED / FAILED` | **仅 `REGISTERED`**（fini 成功后到达） |

**实现**：`k_lv_host_op_allowed` 的 FINI 行改为 `{false, true, true}`、UNREGISTER 行改为 `{true, false, false}`；
fini 成功分支统一写回 `PLUGIN_REGISTERED`（READY 与 FAILED 同一出口）。
**理由（引用裁定）**：若 FAILED 不能 fini，插件可用「init 取资源后返回错误」推进 FAILED，使逆不可达再直接注销 ——
partial effect 静默丢弃，与 R-1「无处置不效果」直接冲突；义务类操作必须留一条即使在失败态也能走的路径。

### 2.2 U-2：vtable 无 ABI 版本字段 —— 接口没写全（G76）

| 项 | 内容 |
|---|---|
| 接口（协调者改） | `lv_plugin_vtable` 增加 `abi_major` / `abi_minor`（插件自报版本），置于结构体首部 |
| 实现 | `lv_host_register` 首段调用 `lv_host_check_abi(vt->abi_major, vt->abi_minor)`；不符 `E_TYPE_MISMATCH`，登记项不产生 |
| 语义 | 主版本不等即拒；插件 minor 高于宿主即拒；插件更旧（minor ≤ 宿主）接受；**没有兼容层** |
| 结构事实 | `sizeof(lv_plugin_vtable) == 2*sizeof(uint32_t) + 4*sizeof(void*)`（x64 = 40 B）；`offsetof(abi_major)==0` |

### 2.3 两个原本断言「缺陷存在」的证伪用例 → 回归钉

> 协调者授权原文：「这 6 个里有 2 个原本断言的是『缺陷存在』（bypass 与 abi_unchecked）。
> 修完后它们是**回归钉**：断言缺陷不再存在。**不要说成『用例失效所以删掉』** —— 那会把证伪证据一起删了。」
> 授权范围：初始化器改新布局、期望值改新语义；**攻击构造不改、断言结构不改、用例数量不删**；唯我执行。

| 用例 | 旧主张（反例成立） | 新主张（回归钉） | checks |
|---|---|---|---|
| `adv_plugin_failed_cleanup_bypass` | init 失败后 fini 不可达、unregister 成功 | **FAILED 不能绕过 fini**：unregister 被拒；fini 可达且回调进入；重试路径存在 | 49 → **52** |
| `adv_plugin_abi_register_unchecked` | 无版本通道，自报 major-2 可注册/init/call | **注册门拒绝自报 major-2**；四个入口全 `E_STALE_HANDLE`、回调零进入；对照 1.0 接受 | 19 → **34** |

其余 8 个用例只做初始化器/期望值同步，未改变攻击构造：
`abi_gate`（79，不变）、`error_code_passthrough`（562，不变）、`evil_init_no_inverse`（27，不变）、
`lifecycle_gate_matrix`（114，oracle 换新前置集）、`no_half_state`（40 → 55，失败边改走 G75 义务路径并补一次观测）、
`reentrant_mutations`（50，不变）、`slot_churn`（1453，make_vt 补自报版本）、`state_machine_fuzz`（720001，oracle 同步 G75 契约；
其可达空间仍是 `{absent, REGISTERED, READY}`，FAILED 边由矩阵用例覆盖，已在文件头写明）。

---

## 3 判据覆盖表（派单表逐条 + B8v 追加 -> 实现 -> 单测 -> 负例/回归钉）

| 判据 | 实现 | 单测 | 负例 / 回归钉 |
|---|---|---|---|
| ABI 主版本不符 `E_TYPE_MISMATCH`，不提供兼容层 | `lv_host_check_abi` | `test_check_abi` / `test_entry_handshake` | `neg_plugin_abi_major`；`adv_plugin_abi_gate` |
| **G76：注册用插件自报版本校验** | `lv_host_register` 版本门 | `test_register_version_gate` | **`neg_plugin_self_abi_mismatch`**；**`adv_plugin_abi_register_unchecked`（回归钉）** |
| vtable 三成员任一 NULL 即拒绝注册 | `lv_host_register` | `test_register_rejects_null_members` | `neg_plugin_vtable_null_{init,fini,call}` |
| fini 是 init 的逆；REGISTERED 不能 fini；重复 fini 被拒 | FINI 行 + 成功回注册态 | `test_lifecycle_roundtrip` / `test_ops_x_states_exhaustive` | `neg_plugin_fini_before_init` / `neg_plugin_fini_twice` |
| **G75：FAILED 也必须能 fini（逆义务路径）** | FINI 行 `{READY, FAILED}` | `test_failed_init_path` / `test_failed_fini_path` | **`neg_plugin_failed_fini_unreachable`**；**`adv_plugin_failed_cleanup_bypass`（回归钉）** |
| **G75：FAILED 未 fini 不得注销** | UNREGISTER 行 `{REGISTERED}` | `test_failed_init_path` / `test_ops_x_states_exhaustive` | **`neg_plugin_failed_unfini_unregister`** |
| 未 fini（READY）不得注销 | UNREGISTER 行 | `test_lifecycle_roundtrip` | `neg_plugin_unregister_unfini` |
| 不存在半初始化中间态：状态查询只能是三态之一 | 迁移在回调返回后；consistency 检闭集 | `test_lifecycle_roundtrip` / `test_consistency` | `neg_plugin_state_half_init` / `neg_plugin_consistency_half_state`；`adv_plugin_no_half_state` |
| 窄签名：ctx 只有 arena 与不透明 host | ctx 四字段 + make_ctx | `test_ctx_narrow_signature` | `neg_plugin_ctx_narrow` |
| **攻击性测试（派单）** | READY 门 + FAILED 门双路径 | —（负例承担） | `neg_plugin_attack_no_inverse`（READY 路径）+ **`neg_plugin_failed_unfini_unregister`（FAILED 路径）** |
| 行为时序：init 前 / fini 后不得 call | CALL 行 | `test_ops_x_states_exhaustive` | `neg_plugin_call_before_init` / `neg_plugin_call_after_fini` |
| 注册身份唯一 + 容量门 | register | `test_register_happy_and_duplicate` / `test_register_capacity_full_and_slot_reuse` | `neg_plugin_duplicate_id` / `neg_plugin_capacity_full` |
| id 长度边界（63 + NUL） | register/lookup 同口径 | `test_register_id_copy_semantics` | `neg_plugin_id_too_long` |
| 未登记 id：只返回码、不崩溃（I2） | `lv_host_lookup` | `test_null_and_unknown_inputs` | `neg_plugin_unknown_id` |
| 错误码闭集（外部返回值归一化） | `lv_host_normalize_plugin_rc` | `test_plugin_rc_normalization` | `neg_plugin_out_of_set_code` |

---

## 4 状态机：4 操作 × 3 态 = 12 格穷尽（G75 后）

| 操作 \ 当前态 | `PLUGIN_REGISTERED` | `PLUGIN_READY` | `PLUGIN_FAILED` |
|---|---|---|---|
| `lv_host_init` | `LV_OK` → READY | `E_NOT_READY` | `E_NOT_READY` |
| `lv_host_fini` | `E_NOT_READY` | `LV_OK` → REGISTERED（逆） | **`LV_OK` → REGISTERED（G75 清理）** |
| `lv_host_call` | `E_NOT_READY` | `LV_OK`（返回值透传/归一化） | `E_NOT_READY` |
| `lv_host_unregister` | `LV_OK` | `E_NOT_READY`（未 fini） | **`E_NOT_READY`（逆未完成，必须先 fini）** |

**5 格允许 + 7 格拒绝 = 12/12**，`test_ops_x_states_exhaustive` 与 `adv_plugin_lifecycle_gate_matrix` 各自独立穷尽。
**与旧表的差异只有 2 格**：`(FINI, FAILED): 拒绝 -> 允许`、`(UNREGISTER, FAILED): 允许 -> 拒绝` —— 这正是 U-1 的两面。

**为什么状态迁移放在回调返回之后**：若 init 回调前就置 READY/若 fini 回调前就置 REGISTERED，回调失败时该状态是假的。
插件可在自己的回调里查询状态（`neg_plugin_state_half_init` 与 `adv_plugin_no_half_state` 把这条做成判据；
G75 后 fini 从 FAILED 执行时，回调内观测到的仍是 FAILED）。

---

## 5 必须做的攻击性测试（派单原文 -> 逐条落地，G75 后两形态）

> 派单：**「写一个故意违纪的插件：在 init 里分配内存但不登记逆动作，然后尝试 unregister。
> 它必须被拒（未 fini）或被 consistency 检出，不能静默成功。」**

| 攻击形态 | 用例 | 结果 |
|---|---|---|
| A：init **成功**（READY）后尝试 unregister | `neg_plugin_attack_no_inverse` | 拒绝 `E_NOT_READY`；fini 后才允许；arena 字节不回收（bump 语义） |
| **B（G75 新增）：init 取资源后返回错误（FAILED）再尝试 unregister** | **`neg_plugin_failed_unfini_unregister`** | **拒绝 `E_NOT_READY`**；必须 fini 后才可注销 —— U-1 的旧通道已关闭 |
| C：FAILED 上 fini 是否可达 | **`neg_plugin_failed_fini_unreachable`** | 可达（`LV_OK`、回调进入、状态回 REGISTERED 后可注销） |
| D：全绿假象（init 取资源 + fini 空实现） | `adv_plugin_evil_init_no_inverse` | 仍然全绿 + arena 泄漏 —— **G64 边界**，不是 U-1 回归 |

**结论**：U-1 关闭后，「init 返回错误」不再是规避逆义务的通道；但**「fini 自称成功而实际不撤销」仍不可检出**（G64），
这是本层接口的结构边界，报告 §8 破坏情况 ① 保留。

---

## 6 接口注释与规格原文逐条核对（派单硬纪律 4；含本轮改头后的状态）

> 方法：逐行读 `src/plugin/plugin.h` 注释，与 `docs/spec/LV-MPS-ENG-SPEC-001@v1.2` 原文（行号）、`PROJECT.md`、`audit/spec-gaps.md` 对照。
> 本包只上报，不改共享头。**状态列**：关闭 = 协调者已改头/已裁定；待补 = 仍在 spec-gaps 开放。

| # | 接口注释原文（位置） | 规格/章程原文（行号） | 判定 | 状态 |
|---:|---|---|---|---|
| C-1 | `C 插件与内核共享同一 ABI，无桥（规格 S1.3 / S4.4）`（`plugin.h:1` 旧版） | §1.3 无 ABI；§4.4 字面「一个语言一个桥」；§17 把「纯裸 ABI 无桥」列为已放弃；依据在 `PROJECT.md` 10.1/10.3 | **引用错节 + 规格缺节** | **关闭**：协调者按 D-023 / G63 改头，写明「S17 放弃的是裸 ABI 作为所有语言的通用边界；C 的桥是恒等桥，每语言一个桥仍成立」 |
| C-2 | `窄签名（规格 S4.8：参数越多，启动路径越多）`（16–17） | §4.8 是系统唯一可执行入口的窄签名，不是插件回调 ctx | **原则挪用**（对象不同） | 待补（措辞级，无行为影响） |
| C-3 | `插件只能拿到 arena 与不透明宿主句柄，拿不到内核内部指针`（17–18） | §4.4 哑桥约束 2 是桥的约束；C 无桥 | **矛盾（类型不透明 ≠ 能力隔离）**：`ctx->host` 是 `lv_host*`，插件可调全部 `lv_host_*` | **G65（待补）** |
| C-4 | `插件必须导出五项（含两项 ABI 版本），缺一即拒绝注册`（34） | 规格无 init/fini/call 三元组；§3.1 插件定义不同层 | **无依据（实现选择）**；G76 后措辞已与结构体（2 版本 + id + 3 函数指针 = 五项）一致 | **部分关闭**（措辞已修；ABI 生命周期仍属实现选择） |
| C-5 | `ABI 检查：主版本不符返回 E_TYPE_MISMATCH，不提供兼容层`（58–59） | §11.5 讲协议引用兼容，不是 C ABI；§6.6 是 protocol 次版本 | **跨对象挪用 + 次版本语义缺口** | **基本关闭**：G76 把版本放进 vtable 并作为注册门输入；minor 方向是本层 D-2（规格仍无 C ABI 次版本条款） |
| C-6 | `卸载 = fini + 注销。未 fini 就 unregister 必须被拒`（65–73） | §1.5.2 R-2 判据 2「执行入口不是插件私有函数指针」；§4.1 D 块 | **部分一致 + 证明义务不可执行**：G75 后失败态也有 fini 路径，但逐效果登记仍无载体 | **G64（待补）** |
| C-7 | 三态 `REGISTERED / READY / FAILED`（74–79） | §7.6 八态；映射未定义 | **两套生命周期并存** | **G66（待补）** |
| C-8 | `LV_PLUGIN_ENTRY_SYMBOL / lv_plugin_entry_fn`（46–48） | 无消费者；G76 后版本在 vtable，但静态注册仍不经 entry | **死声明 / 无规格依据** | **G67（保留为动态加载预留）** |
| C-9 | `lv_host_create(lv_arena*, uint32_t capacity)`（52） | capacity 上下界/0 语义、id 长度未定义 | **缺口（取值域）** | **G68（待补）** |
| C-10 | `lv_host_state(..., bool *found)`（81） | `found=false` 返回值未定义 | **缺口（返回值域）**；实现 `PLUGIN__COUNT`（D-3） | 随 G68 |
| C-11 | consistency 注释（84–86） | 空宿主/NULL/损坏判定未定义 | **缺口（判定域）**；实现 D-5 | 随 G68 |
| C-12 | ~~vtable 无 ABI 版本字段~~（U-2 缺口，原 B8-a 报告 C 系列外） | — | **已关闭**：G76 裁定并落地；新增 `adv_plugin_abi_register_unchecked` 回归钉 | **关闭** |

**已核对一致**：`lv_plugin_vtable` 五项签名与 `lv_plugin_ctx` 四字段自洽；`lv_err` 返回与 §14.7 闭集一致；
「注销 = fini + 注销」的时序部分与 §4.1 D 块一致；名称表闭集外哨兵与 `lv_state_name / lv_end_kind_name` 同口径。

---

## 7 变异测试记录（18/18 检出；对照组 18/18 仍绿）

> 判据（派单）：删掉一条关键检查 -> 对应用例变红，且对照组负例仍绿。变异体在 `%TEMP%\p-host-mut2\`（未落仓库）。
> 目标为 negative 时期望 exit 0（违规被检出）；目标为 adv（回归钉）时期望 exit≠0（缺陷复活即红）。

| 变异体 | 删/改的关键检查 | 单测 | 目标（负例 exit 0 / adv exit≠0 = 检出） | 对照负例（exit 1 = 仍绿） |
|---|---|---|---|---|
| M01 | ABI 主版本门（check_abi 放行） | RED（12 failed） | `neg_plugin_abi_major` + `adv_plugin_abi_gate` DETECTED | `neg_plugin_fini_twice` GREEN |
| M02 | init 成员 NULL 检查删除 | RED（3） | `neg_plugin_vtable_null_init` DETECTED | `neg_plugin_vtable_null_fini` GREEN |
| M03 | fini 成员 NULL 检查删除 | RED（3） | `neg_plugin_vtable_null_fini` DETECTED | `neg_plugin_vtable_null_init` GREEN |
| M04 | call 成员 NULL 检查删除 | RED（3） | `neg_plugin_vtable_null_call` DETECTED | `neg_plugin_vtable_null_init` GREEN |
| M05 | **FINI 行 FAILED 列关闭（U-1 旧缺陷）** | RED（27） | **`neg_plugin_failed_fini_unreachable` + `adv_plugin_failed_cleanup_bypass` DETECTED** | `neg_plugin_fini_twice` GREEN |
| M06 | fini 成功后不回注册态 | RED（34） | `neg_plugin_fini_twice` + `adv_plugin_lifecycle_gate_matrix` DETECTED | `neg_plugin_duplicate_id` GREEN |
| M07 | UNREGISTER 行 READY 列放开 | RED（12） | `neg_plugin_unregister_unfini` + `neg_plugin_attack_no_inverse` DETECTED | `neg_plugin_fini_before_init` GREEN |
| M08 | **UNREGISTER 行 FAILED 列放开（U-1 旧缺陷复活）** | RED（28） | **`neg_plugin_failed_unfini_unregister` + `adv_plugin_failed_cleanup_bypass` DETECTED** | `neg_plugin_call_after_fini` GREEN |
| M09 | init 回调前置 READY（早产迁移） | RED（1） | `neg_plugin_state_half_init` + `adv_plugin_no_half_state` DETECTED | `neg_plugin_vtable_null_init` GREEN |
| M10 | 回调期注销深度门删除 | RED（90） | `neg_plugin_attack_no_inverse` + `adv_plugin_reentrant_mutations` DETECTED | `neg_plugin_call_after_fini` GREEN |
| M11 | consistency 不检查闭集外状态 | RED（2） | `neg_plugin_consistency_half_state` DETECTED | `neg_plugin_unknown_id` GREEN |
| M12 | 闭集外错误码归一化关闭 | RED（2） | `neg_plugin_out_of_set_code` DETECTED | `neg_plugin_duplicate_id` GREEN |
| M13 | id 64 字符检查删除（截断接受） | RED（2） | `neg_plugin_id_too_long` DETECTED | `neg_plugin_unknown_id` GREEN |
| M14 | 容量门返回成功 | RED | `neg_plugin_capacity_full` DETECTED | `neg_plugin_duplicate_id` GREEN |
| M15 | 重复 id 检查删除 | RED（3） | `neg_plugin_duplicate_id` DETECTED | `neg_plugin_capacity_full` GREEN |
| M16 | **register 自报版本门删除（U-2 旧缺陷复活）** | RED（6） | **`neg_plugin_self_abi_mismatch` + `adv_plugin_abi_register_unchecked` DETECTED** | `neg_plugin_duplicate_id` GREEN |
| M17 | ABI 次版本门删除 | RED（6） | `neg_plugin_self_abi_mismatch` + `adv_plugin_abi_gate` DETECTED | `neg_plugin_fini_twice` GREEN |
| M18 | CALL 行 REGISTERED 列放开 | RED（6） | `neg_plugin_call_before_init` + `neg_plugin_call_after_fini` DETECTED | `neg_plugin_fini_twice` GREEN |

**M05 / M08 / M16 是本轮新增**：它们直接验证 U-1/U-2 的修复不是「改文档」，而是可被变异打红的检查。
**对照组意义**：只证明「变异后目标变红」不足以排除「变异把整层搞坏」；对照组仍绿证明失败是定向的（B2-a / B7-a 同法）。

---

## 8 本设计会破坏的三种情况

**① 「fini = 逆」仍是粗粒度时序门 —— G75 关闭了「失败态无逆路径」，但没有关闭「fini 空实现」。**
触发：插件 init 调 `lv_arena_alloc(ctx->arena, ...)` 或做任何外部效果；fini 返回 `LV_OK` 但什么都不撤销
（`adv_plugin_evil_init_no_inverse`：init/fini/call/unregister 六连绿 + 资源仍计在 arena 上）。
后果：宿主能强制「注销前必有一次成功的 fini」（G75 后连 FAILED 路径也强制），但没有任何数据判断这次 fini 是否真的撤销了 init 的效果 ——
逐效果处置登记（R-2 / I0）在本层无载体（G64）。这正是 §8.11 细节一警告的「撤销校验假通过」。
判据：`adv_plugin_evil_init_no_inverse`（全绿假象）；U-1 修复只改变「失败态能不能 fini」，不改变「fini 是否可信」。

**② 「不透明 host」只是类型不透明，不是能力隔离 —— 插件可保存 `ctx->host` 在回调之外重入全部宿主 API。**
触发：插件把 `ctx->host` 存进静态变量，回调返回后调 `lv_host_unregister(h, "other")` / `register` / `init`。
后果：C 路径没有进程边界、没有句柄权限位，「插件拿不到内核内部指针」在能力意义上不成立（G65）；D-4 只拦回调期间重入。
判据：`neg_plugin_ctx_narrow`（结构绊线 + 回调期改状态被拒）；**回调之外**的重入无载体可测（单线程无凭证）。

**③ 「三态 + consistency」只能检出状态闭集外的损坏，不能证明覆盖。**
触发：空宿主 `count==0` 时 consistency 返回 `TRI_LEGAL`；插件在合法三态内但行为已坏（G64）时仍是 LEGAL。
后果：§13.10 第 2 类假绿「被测的量恒为空」同族；签名无 `expected` 基数（`plugin.h` 不可改），无法像 `lv_report` 那样表达覆盖面。
判据：`test_create_ok_and_empty` / `test_consistency`；空宿主与合法三态都 LEGAL，没有「检查过但没发现问题」的第三档。

---

## 9 与 Python 路径的边界（本报告不假设桥的行为）

| 项 | C 路径（本包） | Python 路径（B8-b，不在本包） |
|---|---|---|
| 是否需要桥 | **不需要**（桥退化为恒等桥；D-023 / G63） | 需要（嵌入解释器 + 引用计数 + GIL 协调） |
| 验证对象 | **内核本身**（宿主对插件的行为时序） | **桥这个抽象**（跨语言所有权转移） |
| 关键不变量 | 行为时序一致、ABI 注册门、三态闭集、失败态逆路径 | I3、I1 跨语言版本、GIL 下所有权、G72/G73 边界 |
| 本报告结论能否外推 | **不能** | **不能**：桥的行为未在本包出现；U-3/U-4 属 B8-b |

`PROJECT.md` 10.3 明文「两者验证的东西不同，不能合并」；本报告严格只覆盖 C 侧。

---

## 10 规格缺口（协调者已分配编号）

| 编号 | 内容 | 状态 |
|---|---|---|
| **G75** | FAILED 态原本不可达 fini，插件可用 init 返回错误规避逆义务 | **已裁定并落地**（fini 前置 = `{READY, FAILED}`，本包实现） |
| **G76** | vtable 无 ABI 版本字段，check_abi 无输入 | **已裁定并落地**（vtable +abi_major/abi_minor；register 自报校验） |
| G63 | 「C 无桥」与 S17 放弃「纯裸 ABI 无桥」的关系 | **已裁定 D-023**；协调者已改头（C-1 关闭） |
| G64 | fini=init 的逆只有粗粒度时序；R-2 逐效果登记无载体 | 待补（§8 破坏情况 ①） |
| G65 | 「不透明 host」不是能力隔离 | 待补（§8 破坏情况 ②） |
| G66 | 宿主三态与 §7.6 八态映射未定义 | 待补 |
| G67 | entry symbol / `lv_plugin_entry_fn` 无消费者 | 保留为动态加载预留 |
| G68 | ctx/host/容量/state 未命中返回值等取值域未定义 | 待补（D-1/D-3/D-5） |

**本包不改 `audit/spec-gaps.md`**；以上为引用与落地状态。

---

## 11 复核指引（协调者按此逐条复核，不看自述）

1. `mingw32-make lock-check` → 期望 `[lock] free`；再 `mingw32-make clean test` → 期望 exit 0、末行 `[all tests passed]`、
   `unit test_plugin: 360 checks, 0 failed`、21 个 `neg_plugin_*` 全 OK、10 个 `adv_plugin_*` 全 ADV PASS。
2. 隔离编译 `tests/unit/test_plugin.c src/plugin/host.c src/kernel/arena.c src/kernel/errors.c` → exit 0（不依赖其它包在途文件）。
3. `nm -u build/plugin/host.o` → 只有 `lv_arena_alloc / memset / strcmp`（无 malloc 族）。
4. **U-1 复核**：`cc ... tests/negative/neg_plugin_failed_fini_unreachable.c ...` → exit 1；`neg_plugin_failed_unfini_unregister` → exit 1。
   手工路径：init 失败 → `fini` 返回 LV_OK 且回调进入；在 fini 前 `unregister` 返回 `E_NOT_READY`。
5. **U-2 复核**：构造 `{2u,0u,"x",...}` 的 vtable 交给 `lv_host_register` → `E_TYPE_MISMATCH`、count 0、init/call 返回 `E_STALE_HANDLE`。
6. 变异：用 `%TEMP%\p-host-mut2\manifest.json` 的 18 组变异体重跑 → 期望 18/18 检出、对照组全绿（M05/M08/M16 对应 U-1/U-2）。
7. **v-b8 报告的冻结值已被本轮取代**：`host.c` 新 sha256 = `2106BA09E4A1…`；`report-B8v.md` 的 §9.6 冻结哈希与 22 组变异
   是修复前证据，**保留但不再作为当前基线**；U-3/U-4 的桥侧证据由 b-bridge 收口。
8. `git status` → 本包代码已随 705debc 提交，仅 `audit/report-B8a.md` 为本次追加修改；无共享文件由本包改动。

# report-B8v · 证伪包：B8 C 插件宿主（host.c / plugin.h）+ 跨语言桥（bridge.c / bridge.h）

> 方法论 §16.5 第 2 条：**证明与反例不得同源**。本报告只找反例：不写业务代码、不改 `src/`、不改任何 `.h`、不改他人测试。
> 格式依据 `audit/report-schema.md` §3（证伪包：被证伪主张 / 主张者 / 反例 / 搜索范围 / 独立工具）。
> **「未找到反例」不等于「主张成立」** —— 它只说明下文各条「搜索范围」列出的输入/路径内没有反例。

| 项 | 值 |
|---|---|
| 论域版本 | **DOMAIN-1**（`audit/domain-registry.md`；绑定规格 `LV-MPS-ENG-SPEC-001@v1.2`） |
| 被证伪包 | **B8-a C 插件宿主路径**（`src/plugin/plugin.h` / `src/plugin/host.c`，主张者 **p-host**）<br>**B8-b 跨语言桥协议层**（`src/bridge/bridge.h` / `src/bridge/bridge.c`，主张者 **b-bridge**） |
| 证伪者 | **v-b8**（独立证伪子代理；只写 `tests/adversarial/adv_plugin_*.c`、`adv_bridge_*.c` 与本报告） |
| 实现冻结证据 | `src/plugin/host.c` 22823 B，sha256 `432DD5D8D6C1B43285A0B7C3FA56435CC2783312BA98E64ECC725F50ACDDB8CC`（= report-B8a 冻结值）<br>`src/bridge/bridge.c` 18125 B，sha256 `5CDFEA3F5D71574FA16BC976ACBAB87585D510F20640C07DBAA31C452D5EB38B`（= report-B8b 冻结值）<br>`src/plugin/plugin.h` 3161 B，sha256 `C3E3C9C640378797265392E07B49055D9664BB2C8F3ADD8C639FB8B7A1B452E5`<br>`src/bridge/bridge.h` 3937 B，sha256 `937B4E11CB5965BD79442917C7539E07942D0D0096B06FA50790DAAE3A4099AA`<br>`tests/unit/test_plugin.c` 40819 B，sha256 `1946A6D52DFA1EFE5F31BAD464D3CA215DF26CC91B864C6B0D06296D2209B7A0`（330 checks 口径）<br>`tests/unit/test_bridge.c` 48866 B，sha256 `CF64B2BE0A27A99E81E54EE94B0CBF242D475843EADBB76438BAFC9C48F6B6A0`（350 checks 口径）<br>`Makefile` 4511 B，sha256 `1E70556F765184379931755805ED79C41DA264C9E1DC4B0FD01D45BEDEC41AF1`<br>**窗口内未改 `src/**`、任何 `.h`、`Makefile`、`scripts/`、他人测试**：`git status --porcelain` 只把本包 18 个 `tests/adversarial/adv_{plugin,bridge}_*.c` 列为未跟踪新文件（另含并行包 t1-sync 的 sync 文件，非本包） |
| 可写文件（实际改动，逐个列出） | 18 个对抗用例 + 本报告（共 19 个；合计 146139 B）：`adv_plugin_lifecycle_gate_matrix.c`（8287 B，114 checks）<br>`adv_plugin_abi_gate.c`（6320 B，79）<br>`adv_plugin_abi_register_unchecked.c`（6455 B，19）<br>`adv_plugin_failed_cleanup_bypass.c`（7169 B，49）<br>`adv_plugin_no_half_state.c`（8411 B，40）<br>`adv_plugin_evil_init_no_inverse.c`（6062 B，27）<br>`adv_plugin_reentrant_mutations.c`（7316 B，50）<br>`adv_plugin_error_code_passthrough.c`（6441 B，562）<br>`adv_plugin_slot_churn.c`（11630 B，1453）<br>`adv_plugin_state_machine_fuzz.c`（7617 B，720001）<br>`adv_bridge_refcount_cycle.c`（7834 B，850）<br>`adv_bridge_detach_no_silent_discard.c`（8925 B，48）<br>`adv_bridge_attach_detach_inverse.c`（8145 B，64）<br>`adv_bridge_ops_error_reactions.c`（8780 B，60）<br>`adv_bridge_one_language_one_bridge.c`（11507 B，69）<br>`adv_bridge_handle_syntax_priority.c`（6862 B，50）<br>`adv_bridge_constraints_three_state.c`（7284 B，48）<br>`adv_bridge_accounting_fuzz.c`（11094 B，80224）<br>`audit/report-B8v.md`（本文件）<br>合计独立断言 **803 807 条**，全部 ADV PASS。**未改动**：`src/**`、`*.h`、`Makefile`、`scripts/`、`tests/unit/`、`tests/negative/`、其它包的 `audit/*.md` |
| 命令 | **基线（本包用例落地前的同树运行）**：`mingw32-make clean test` → exit 0。<br>**最终判据（含本包 18 个用例，独占窗口）**：工作目录 `C:\Users\xingg\Desktop\lv-MPS`，`mingw32-make clean test`，日志 `%TEMP%\b8v-final2.log`（2026-12-09 14:51:15–14:53:55，77 104 B，672 行）→ **MAKE EXIT=0**，末行 `[all tests passed]`。<br>隔离运行（不依赖 Makefile 目标，直接编译源文件；与 Makefile 同款 CFLAGS）：插件用例<br>`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -Isrc tests/adversarial/<case>.c src/plugin/host.c src/kernel/arena.c src/kernel/errors.c -o build/<case>.exe`；桥用例同式但换 `src/bridge/bridge.c src/kernel/{arena,errors,handle}.c`。18 个用例逐个 exit 0。<br>变异敏感度：`powershell -NoProfile -ExecutionPolicy Bypass -File build/b8v-mut/run_mut.ps1`（22 个单点变异，变异体只在 `build/b8v-mut/`，结果存 `%TEMP%\b8v-mut-results.json`；源码零改动，运行前后 `host.c`/`bridge.c` sha256 不变）。<br>fuzz 种子：插件状态机 `0xFEEDB8B8`（20 000 ops），桥记账 `0x5EEDB8B8`（20 000 ops），槽位洗牌 `0x12345678`/`0xC0FFEE`；全部确定性可复跑。 |
| 退出码 | **0** —— 最终 `mingw32-make clean test` = 0；unit **19** / negative **193** / adversarial **48**（原 30 + 本包 18）全部执行；本包 18 个 `ADV PASS` 全绿、803 807 checks、0 failed；22 个变异体 22/22 被检出、21 个对照组仍绿（M19 无同层对照，见 §6）。 |
| 产物证据 | 最终日志尾行（≤10 行，日志为 PowerShell UTF-16LE）：`[adversarial] tests/adversarial/adv_plugin_abi_gate.c` → `ADV PASS: ABI gate matrix 5x4 + entry handshake, 79 checks`；`adv_plugin_lifecycle_gate_matrix` → `ADV PASS: plugin lifecycle 4 ops x 3 states complete, 114 checks`；`adv_bridge_accounting_fuzz` → `ADV PASS: 20000 random ops against independent accounting oracle, 80224 checks`；`adv_plugin_state_machine_fuzz` → `ADV PASS: 20000 random ops against independent 3-state oracle, 720001 checks`；`[all tests passed]`；`MAKE EXIT=0`。<br>产物时间戳：`build/liblvmps.a` 699 504 B @ 14:51:23；`build/test_plugin.exe` 463 262 B @ 14:51:43；`build/test_bridge.exe` 498 500 B @ 14:51:28；`build/adv_plugin_state_machine_fuzz.exe` 318 765 B @ 14:53:52；`%TEMP%\b8v-final2.log` 77 104 B @ 14:53:55。<br>运行前后 `src/plugin/host.c` = `432DD5D8…`、`src/bridge/bridge.c` = `5CDFEA3F…`（与主张者冻结值逐字节一致）；`sh scripts/build-lock.sh status` 运行后 `[lock] free`。 |

---

## 1 结论一览

| # | 主张（出处） | 结论 | 证据（本包用例） |
|---:|---|---|---|
| P-1 | **init 前不能 call**：CALL 仅在 READY 合法（`plugin.h:57-59` + B8-a 状态表） | **未找到反例** | `adv_plugin_lifecycle_gate_matrix`（12 格逐格 + 回调零副作用，114 checks） |
| P-2 | **fini 后不能再 call**：fini 成功回到 REGISTERED 后 CALL 被拒（`plugin.h:57-61`） | **未找到反例** | 同上 + `adv_plugin_reentrant_mutations`（50） |
| P-3 | **未 fini 不能 unregister**：`plugin.h:61` 字面「卸载 = fini + 注销。未 fini 就 unregister 必须被拒（E_NOT_READY）」 | **找到反例（U-1，主张与实现不一致）**：FAILED 态（init 失败或 fini 失败后）**不经 fini 就能 unregister 成功**，且该路径正是「失败即规避逆义务」的攻击面 | `adv_plugin_failed_cleanup_bypass`（49 checks，钉住全流程） |
| P-4 | **ABI 主版本不符即拒**：主版本不等返回 `E_TYPE_MISMATCH`、无兼容层（`plugin.h:54-55` + B8-a 判据 1） | **纯函数层未找到反例；机制层找到反例（U-2，已登记缺口 G67 的后果）**：`lv_host_check_abi` 全矩阵正确，但**注册路径没有 ABI 通道**，未自检的 major-2 vtable 可被直接注册并调用 | `adv_plugin_abi_gate`（79）+ `adv_plugin_abi_register_unchecked`（19） |
| P-5 | **状态机 4 操作 x 3 态 = 12 格穷尽**（`host.c:26-35` 表 + B8-a §3） | **未找到反例**：12/12 格返回码、后置状态、回调调用次数全部与独立 oracle 一致；20 000 ops 随机差分无隐藏分支 | `adv_plugin_lifecycle_gate_matrix`（114）+ `adv_plugin_state_machine_fuzz`（720001） |
| P-6 | **无半初始化中间态**：已登记槽位状态恒在 `{REGISTERED, READY, FAILED}`，迁移在回调返回后生效（`plugin.h:65-67`） | **可观测层未找到反例；发现 3 类假绿场景（F-5/F-6/F-10）**：FAILED 被 `consistency` 判 LEGAL（半初始化**资源**不可见）、fini 执行中允许自调用、空宿主恒 LEGAL | `adv_plugin_no_half_state`（40）+ `adv_plugin_reentrant_mutations`（50）+ `adv_plugin_evil_init_no_inverse`（27） |
| B-1 | **transfer_in = +1、transfer_out = -1**（D-024；`bridge.h:40-49`） | **未找到反例**：32 轮 in/out（同句柄 2 次、跨句柄、跨语言）后语言侧计数归零、free 次数正确、detach 仅在零时可达；20 000 ops 随机差分与独立记账 oracle 一致 | `adv_bridge_refcount_cycle`（850）+ `adv_bridge_accounting_fuzz`（80224） |
| B-2 | **detach 时仍有引用必须 E_NOT_READY，不静默丢弃**（`bridge.h:51-52`） | **严格语言侧未找到反例；宽松语言侧找到条件反例（U-3，落在 G72/G-B8b-5 已登记边界内）**：语言侧 release 不校验句柄身份时，桥侧记账归零、detach 返回 LV_OK，而真实引用仍残留 —— 典型「静默丢弃」 | `adv_bridge_detach_no_silent_discard`（48） |
| B-3 | **一个语言一个桥**：同一 lang 重复注册 `E_TYPE_MISMATCH`（`bridge.h:33-37`） | **实例内未找到反例；进程级找到范围反例（F-8，已登记 G71）**：两个桥实例可各自注册 `python` 且同时 attach，形成两套运行时 | `adv_bridge_one_language_one_bridge`（69） |
| B-4 | **attach/detach 互逆；未 attach 不能 transfer；重复 detach 被拒**（`bridge.h:51-54` + B8-b 判据 6） | **未找到反例**：2 态 x 4 操作矩阵、rt 令牌身份、失败保持态与原地重试全部符合 | `adv_bridge_attach_detach_inverse`（64） |
| B-5 | **桩运行时 retain/release 返回错误时桥如何反应**：不记账、不改状态、修复后可重试（B8-b D-5/D-6/D-8） | **闭集/闭集外错误码行为未找到反例；「先应用 -1 再报错」找到条件反例（U-4，协议假设未入契约）**：桥侧账永久 +1，detach 永不可达，且 `check_constraints` 仍 LEGAL | `adv_bridge_ops_error_reactions`（60） |

> 本报告**没有把已登记边界 G63–G74 当缺陷报**（派单明示）。它们导致的假绿场景登记在 §5，仅作为「即使全绿也不能推出什么」的边界说明。

### 1.1 反例 / 现象清单（本包新报）

| 编号 | 归属主张 | 类型 | 一句话 | 处置建议 |
|---|---|---|---|---|
| **U-1** | P-3 | **反例（主张原文与实现不一致）** | FAILED 态绕过「未 fini 不能 unregister」：init 失败后 fini 根本不可达、unregister 却成功；fini 失败后同样只能 unregister。副作用被静默丢弃，插件可用「init 返回错误」主动规避逆义务 | 二选一：①把 `plugin.h:61` 改成「READY 态必须被拒」；②在 `spec-gaps.md` 登记 FAILED 清理出口（建议 G-B8-6）。当前实现报告 §3 有设计理由，但 spec-gaps 未登记该豁免 |
| **U-2** | P-4 | **反例（机制层）/ 已登记缺口的可执行证据** | ABI 门只在纯函数 `lv_host_check_abi` 与合作式 entry 握手；`lv_host_register` 无版本通道，外来 ABI 的 vtable 直接可用 | 已登记 G67；建议把「ABI 门不是注册门」写进 `plugin.h` 注释，避免「调过 check_abi」被当作注册已校验 |
| **U-3** | B-2 | **条件反例（落在 G72/G-B8b-5 边界内）** | 语言侧 release 不做句柄身份校验时，桥侧 `outstanding` 归零、detach 成功，但按句柄记账的真实引用仍为 1 —— 静默丢弃 | 已登记 G72 / G-B8b-5；建议契约明写「detach 只保证桥侧搬运记账归零，引用归零是语言侧义务」 |
| **U-4** | B-5 | **条件反例（新协议假设缺口，建议登记 G-B8b-12）** | release「先应用 -1 再返回错误」时桥侧账永久 +1，之后任何平衡 in/out 都不能修复，detach 永不可达；「失败=零效果」这一假设未写进契约 | 建议 `bridge.h` 明写错误语义（失败必须零效果），或新增「放弃在途账」的显式入口；登记为 G-B8b-12 |

---

## 2 B8-a C 插件宿主（主张者 p-host）

> B8 的特殊性：前七批对象是数据，本批对象是**外部代码**。所以本包把「数据一致」扩展为「行为时序一致」：
> 不只断言返回值与状态，还断言**回调是否被调用**、**回调期间看到什么状态**、**坏行为（返回错误 / 返回成功但不做事 / 重复 init）下宿主如何反应**。

### P-1 / P-2 init 前不能 call；fini 后不能再 call

- **被证伪主张**：`plugin.h:57-61` + B8-a 状态表：CALL 仅在 `PLUGIN_READY` 合法；init 前 CALL 与 fini 成功后 CALL 必须 `E_NOT_READY`，且插件 call 回调不得被调用（时序门必须在「进插件」之前）。
- **主张者**：**p-host**（B8-a 实现包；`audit/report-B8a.md`）。
- **反例**：**未找到**。
- **搜索范围**：
  1. 12 格矩阵（4 操作 x 3 态）逐格：每格独立建宿主、独立驱动到目标态，断言返回码 == 状态机 oracle；拒绝格额外断言三个回调计数器全为 0、状态与计数不变；允许格断言对应回调恰好 1 次、后置状态正确（114 checks，`adv_plugin_lifecycle_gate_matrix`）。
  2. 显式三条：init 前 CALL → `E_NOT_READY` 且 call 回调 0 次；重复 init → 第二次 `E_NOT_READY` 且 init 回调仍 1 次；fini 成功后 CALL → `E_NOT_READY` 且 call 回调 0 次。
  3. 未登记 id：init/fini/call/unregister 四入口一律 `E_STALE_HANDLE`（I2 口径），回调 0 次，不崩溃。
  4. 随机差分：16 个插件 id、容量 16、20 000 次随机 (op,id)，逐步断言返回码/后置状态/found/count/consistency；无分歧（`adv_plugin_state_machine_fuzz`，720001 checks）。
  5. 回调期间的重入矩阵另见 P-6（`adv_plugin_reentrant_mutations`）。
- **独立工具**：自写状态机 oracle（按 `plugin.h` 文本重写期望表，不引用 `host.c` 的分派表）；独立夹具（自建 probe vtable、独立计数器）；xorshift64 确定性 PRNG 与独立模型；未复用 `tests/unit/test_plugin.c` 的任何 helper / 负例 / 变异脚本。

### P-3 未 fini 不能 unregister —— **找到反例（U-1）**

- **被证伪主张**：`plugin.h:61` 原文：「卸载 = fini + 注销。**未 fini 就 unregister 必须被拒（E_NOT_READY）**」；B8-a 判据表同列。
- **主张者**：**p-host**（B8-a）。
- **反例**：**找到，最小可执行反例 = `tests/adversarial/adv_plugin_failed_cleanup_bypass.c`**（49 checks，exit 0 = 该主张被绕过）。
  1. 插件 `init` 先从 `ctx->arena` 取 128 B，再返回 `E_INTERNAL` → 宿主状态 **FAILED**（`lv_host_state == 2`，found=true）。
  2. `lv_host_fini` → `E_NOT_READY`（30），fini 回调 0 次 —— **逆函数根本不可达**。
  3. `lv_host_unregister` → **LV_OK**（0），count 归 0，`consistency == TRI_LEGAL`；`arena_used` 从未下降 → **partial effect 被静默丢弃**。
  4. 第二形态：`init` 成功、`fini` 返回业务错误 `E_DRAINING`（31）→ FAILED；fini 不能重试（`E_NOT_READY`）、init 不能重试、call 被拒；`unregister` 仍 **LV_OK** —— 未完成的逆同样被静默丢弃。
  5. 对照：READY 态 unregister 仍被拒（`E_NOT_READY`）—— 说明被绕过的不是「READY 门」，而是「未 fini」这个**字面主张**。
  6. 攻击含义：插件只要让 init 或 fini 返回错误，就获得一条**不执行逆、直接清理登记项**的通道；宿主没有任何数据能发现这一点。
- **搜索范围**：init 失败（错误码取闭集内 `E_INTERNAL` 与闭集外造型各一次）、fini 失败（`E_DRAINING`）、READY 对照、注销后状态/found/count/consistency/arena 用量逐项断言。
- **独立工具**：自写「先取资源再报错」的插件夹具（记录 `lv_arena_used` 前后值），独立 oracle 断言 12 格之外的这条路径；不复用 p-host 的 `neg_plugin_attack_no_inverse`（该负例只覆盖 READY 门，未覆盖 FAILED 清理出口）。
- **分类说明**：B8-a 报告 §3 有「FAILED 是本次注册的清理态」的设计理由披露，**因此不是未披露的代码缺陷**；但 `spec-gaps.md` 未登记该豁免，`plugin.h:61` 字面主张与实现不一致 —— 按 §3 证伪包格式作为**反例**上报，处置建议见 U-1。

### P-4 ABI 主版本不符即拒 —— 纯函数成立，机制层找到反例（U-2）

- **被证伪主张**：`plugin.h:54-55`「ABI 检查：主版本不符返回 `E_TYPE_MISMATCH`，不提供兼容层」；B8-a 判据 1。
- **主张者**：**p-host**（B8-a）；相关缺口 G67（entry symbol 无消费者）已在 `spec-gaps.md` 登记。
- **反例**：
  - **纯函数层：未找到反例。** `lv_host_check_abi(major, minor)` 在 5×4 矩阵（major ∈ {0,1,2,9,UINT32_MAX} × minor ∈ {0,1,2,UINT32_MAX}）中严格等于「major==1 且 minor<=0」；拒绝码恒为 `E_TYPE_MISMATCH`；纯函数（同输入同输出）。vtable 三成员缺失也一律 `E_TYPE_MISMATCH`（`adv_plugin_abi_gate`，79 checks）。
  - **机制层：找到反例（U-2）。** 最小可执行反例 = `adv_plugin_abi_register_unchecked.c`（19 checks）：构造一个「按 ABI major 2 构建、且不自我校验」的 vtable → `lv_host_check_abi(2,0) == E_TYPE_MISMATCH`（11），但 `lv_host_register` 返回 **LV_OK**、`lv_host_init` 返回 **LV_OK**、`lv_host_call` 返回 **LV_OK**，插件回调收到 `ctx.abi_major == 1`。结构事实：`sizeof(lv_plugin_vtable) == 4*sizeof(void*)`（id + init + fini + call），**没有版本字段**；`lv_host_register` 签名也没有 (major, minor) 通道。唯一防御是插件自己调用 `lv_host_check_abi` 的**合作式** entry 握手。
- **搜索范围**：全 (major,minor) 矩阵；entry 握手 5 组；三成员缺失 3 组；`sizeof` 布局断言；外来 ABI vtable 直接注册 + init/call/fini 全流程；`ctx` 版本字段观测。
- **独立工具**：自写矩阵生成器与 oracle（按「主版本相等 + 次版本不高于宿主」重写），自写「外来 ABI 插件」夹具；不复用 `test_plugin.c` 的 `demo_entry`。
- **分类说明**：G67 已登记「entry symbol 无消费者」；本反例是**该缺口的后果**（注册路径没有 ABI 门）。按派单纪律不作为新缺陷，登记为**假绿场景**：单测里「调过 `check_abi` 再注册」的通过，不能证明宿主会拒绝不合作的插件。

### P-5 状态机 12 格穷尽

- **被证伪主张**：`host.c:26-35` 表 + B8-a §3：4 操作 x 3 态 = 12 格，5 允许 / 7 拒绝；拒绝不改状态；状态迁移只由 init/fini 驱动（call 失败不改生命周期态）。
- **主张者**：**p-host**（B8-a）。
- **反例**：**未找到**。
- **搜索范围**：
  1. 12 格逐格（见 P-1 第 1 条）；拒绝格断言「回调未进入 + 状态未变 + count 未变」，允许格断言「恰 1 次回调 + 后置状态」。
  2. 状态可达性：REGISTERED（仅 register）、READY（init 成功）、FAILED（init 失败）三种驱动方式各验证一次。
  3. 迁移边界的唯一性：call 成功/失败均不改状态（`adv_plugin_error_code_passthrough` 18 闭集码 + 14 闭集外造型 × call，状态恒 READY）；init/fini 失败 → FAILED；fini 成功 → REGISTERED；init 成功 → READY。
  4. 随机差分：20 000 次随机 (op,id) 与独立 3 态 oracle 逐步比对返回码/后置态/found/count/consistency，0 分歧（`adv_plugin_state_machine_fuzz`）。
  5. 数据一致性压力：容量边界、同一桶哈希链头/中/尾摘链、槽位复用 100 轮、id 前缀歧义（`id1` vs `id10`）、63/64 字节 id 边界（`adv_plugin_slot_churn`，1453 checks）。
- **独立工具**：独立 3 态 oracle + 独立 xorshift64 生成器 + 独立 FNV-1a 桶预言（槽位压力用）；未复用 `host.c` 的 `k_lv_host_op_allowed` 或 `test_plugin.c` 的 `drive_to`。

### P-6 无半初始化中间态

- **被证伪主张**：`plugin.h:65-67`「判据：注册表里所有插件要么 READY 要么 FAILED 或 REGISTERED，**不存在半初始化中间态**」；B8-a 判据 5（回调期间状态仍是迁移前态）。
- **主张者**：**p-host**（B8-a）。
- **反例**：**可观测层未找到反例**；发现 3 类假绿场景（F-5/F-6/F-10）。
  - 回调内观测：init 中 `lv_host_state` 恒 REGISTERED、call 中恒 READY、fini 中恒 READY（found=true），`consistency` 恒 LEGAL；嵌套调用（A.init → B.call）中 B 观测 A 仍为 REGISTERED —— 迁移确实在回调返回后提交（`adv_plugin_no_half_state`，40 checks）。
  - init 失败后：状态 FAILED（闭集内），fini 不可达，`consistency` LEGAL。
  - fini 失败后：状态 FAILED（闭集内），不可复活，`consistency` LEGAL。
  - 「半初始化」的唯一可构造形态是**闭集外状态**（B8-a 用白盒注入构造）；正常路径不可达。
- **搜索范围**：三个回调内的自观测 + 嵌套观测 + 失败两路径 + `consistency` 在 4 个时点的读数 + 观测值闭集检查（所有观测值 < `PLUGIN__COUNT`）。
- **独立工具**：自写双插件（P 在回调内自观测，Q 在嵌套 call 内观测 P）夹具；未复用 `test_plugin.c` 的 `probe`。
- **假绿场景（已登记边界，不算缺陷）**：
  1. **F-5**：FAILED 是闭集内的「合法态」——`lv_host_consistency` 对「init 取了资源后失败」仍返回 `TRI_LEGAL`。可观测的「无半初始化」只覆盖**状态寄存器**，不覆盖**资源**（`adv_plugin_evil_init_no_inverse` 27 checks 钉住：全绿序列 + arena 字节泄漏）。
  2. **F-6**：`fini` 执行期间允许自调用（D-4 已登记「嵌套 call 允许」）——服务与撤销重叠。`adv_plugin_reentrant_mutations` 实测：fini 回调内 `lv_host_call(self)` 返回 **LV_OK** 且 call 回调被进入（50 checks）。
  3. **F-10**：空宿主 `consistency == TRI_LEGAL`（全称命题空集为真，B8-a D-5 口径），且接口无 `expected` 基数（`plugin.h` 签名不可改），LEGAL 不能证明「检查过任何插件」。

### 2.x 附加攻击（派单重点：坏行为插件）

| 攻击 | 用例 | 结果 |
|---|---|---|
| 插件返回错误（18 闭集码 × 3 回调 + 14 闭集外造型 × 3 回调） | `adv_plugin_error_code_passthrough`（562） | 闭集内原样透传、闭集外归一化 `E_INTERNAL`；init/fini 失败 → FAILED，call 失败 → 保持 READY；每格回调恰 1 次。**未找到反例** |
| 插件返回成功但不做事（init 取资源、fini 空实现） | `adv_plugin_evil_init_no_inverse`（27） | 宿主 6 连绿（init/fini/call/unregister 全 LV_OK + 两次 consistency LEGAL），资源未回收 —— C-6/G64 已登记边界的假绿 |
| 插件重复 init（外部重复 + init 回调内自 init + call/fini 内自 init + 对其它插件 init） | `adv_plugin_lifecycle_gate_matrix` + `adv_plugin_reentrant_mutations` | 全部 `E_NOT_READY`，回调不再被进入。**未找到反例** |
| 回调内重入四类修改（register/init/fini/unregister，self 与 other 各一组） | `adv_plugin_reentrant_mutations`（50） | 16 条路径全部 `E_NOT_READY`；只读查询放行；嵌套 call 放行（D-4 已登记）。**未找到反例** |
| 槽位/桶链/身份压力（容量、哈希碰撞、前缀、63/64 字节） | `adv_plugin_slot_churn`（1453） | 无别名、无丢项、consistency 恒 LEGAL。**未找到反例** |

---

## 3 B8-b 跨语言桥（主张者 b-bridge）

> 桥最典型的错误是**静默丢弃**：看起来成功、实际泄漏、无痕迹。本包对每条主张都问同一个问题：
> 「成功返回之后，另一本账（语言侧按句柄的引用）还剩什么？」

### B-1 transfer_in = +1 / transfer_out = -1（D-024）

- **被证伪主张**：`bridge.h:40-49` + D-024 + B8-b D-5：transfer_in 成功调一次 `ops.retain`（语言侧 +1，桥侧 `outstanding` +1）；transfer_out 成功调一次 `ops.release`（-1 / -1）；反复 in/out 后计数必须回到 0；只 in 不 out 必须挡住 detach。
- **主张者**：**b-bridge**（B8-b；`audit/report-B8b.md`）。
- **反例**：**未找到**。
- **搜索范围**：
  1. 32 轮「attach → in h0 ×2、in h1 ×1 → 中途 detach 被拒（语言侧不被调用）→ out h1、out h0、out h0 → 零后 detach 成功」；每轮断言语言侧按句柄计数、free 次数（每轮 2 次到零释放）、detach 收到的 rt 令牌 == 该轮 attach 交出的令牌、detach 后 transfer 不再触达语言侧（`adv_bridge_refcount_cycle`，850 checks）。
  2. 泄漏一个引用后 detach：`E_NOT_READY` 且语言侧 detach/release 调用数不增、引用数不变；归还后 detach 成功（同文件末节）。
  3. 随机差分：2 语言 × 4 句柄 × 6 类入口 × 20 000 ops；每步断言返回码 == 独立 oracle，且 `sum(语言侧按句柄计数) == 桥侧 outstanding`；末尾用公开 API 逐句柄排空后两语言均 detach 成功（`adv_bridge_accounting_fuzz`，80224 checks）。
  4. 错误注入不破坏方向：retain 失败不 credit、release 失败不 drop（见 B-5）。
- **独立工具**：自写表驱动的按句柄桩运行时（句柄→计数表、到零计 free，拒绝负数）；独立 oracle（按协议文本重写每入口期望码）；未复用 `test_bridge.c` 的 `stub_rt` 与 `test_required_negative_expectations`。

### B-2 detach 时仍有引用必须 E_NOT_READY，不静默丢弃 —— 严格侧成立，宽松侧条件反例（U-3）

- **被证伪主张**：`bridge.h:51-52`「detach 前必须**所有引用计数**归零；detach 时仍有人持有 -> `E_NOT_READY`（不静默丢弃）」；B8-b 判据 5。
- **主张者**：**b-bridge**（B8-b）；边界 G72（语言侧自持引用不可见）/ G-B8b-5（句柄级配对是语言侧义务）已在报告与缺口表登记。
- **反例**：
  - **严格语言侧（协议成立的那一侧）：未找到反例。** 三种泄漏形态（同句柄 2 个引用、跨句柄、跨语言）下 detach 一律 `E_NOT_READY`（30），`ops.detach` / `ops.release` 调用数均不增，语言侧计数不变；桥在拒绝期间仍可继续 transfer；归还后 detach 成功且只成功一次（`adv_bridge_detach_no_silent_discard` Part 1，48 checks）。
  - **宽松语言侧：找到条件反例（U-3）。** 当语言侧 `release` 对「不匹配/未知句柄」也返回 LV_OK（不校验句柄身份）时：`in h0`（真实引用 1）→ `out h1`（语言侧返回 OK）→ 桥侧 `outstanding` 归零 → `detach` 返回 **LV_OK**，而按句柄记账的 h0 引用仍为 1。**结果：成功 + 泄漏 + 无痕迹**，正是「静默丢弃」。
- **搜索范围**：三种泄漏形态 × 拒绝后的可用性/计数/调用数；双语言独立记账；宽松 release 夹具下的最小复现；`check_constraints` 在拒绝与成功两处均 LEGAL（说明该检查不覆盖引用真实性）。
- **独立工具**：两套独立桩（严格 per-handle 校验型、宽松不校验型），独立计数器与断言；未复用 B8-b 的 `stub_*` 与 `neg_bridge_detach_with_refs`。
- **分类说明**：G72 / G-B8b-5 已登记「语言侧自持引用不可见 / 句柄级配对是语言侧义务」，**不作为新缺陷**；登记为**假绿场景**：桥的 `E_NOT_READY` 只证明「桥侧搬运记账非零被拒」，不能证明「真实引用已归零被拒」。

### B-3 一个语言一个桥

- **被证伪主张**：`bridge.h:33-37`「一个语言一个桥」；同一 lang 重复注册 -> `E_TYPE_MISMATCH`（身份冲突，不是覆盖）。
- **主张者**：**b-bridge**（B8-b）；跨实例唯一性缺口 G71 已登记。
- **反例**：
  - **实例内：未找到反例。** 精确重复、同一 lang 换一份 ops 表、大小写变体（`Python`）、前缀（`python3`/`pytho`）、尾随空格（`python `）都被当作**不同身份**（后 4 个允许注册、互不影响）；`attach("PYTHON")` -> `E_TYPE_MISMATCH`；63 字节名可注册、64 字节 -> `E_INTERNAL`；空串/NULL -> `E_INTERNAL`；容量满时新语言 `E_ARENA_FULL` 且旧项完好；注册按值拷贝名字与 ops（注册后改写调用方缓冲区/表，桥行为不变）（`adv_bridge_one_language_one_bridge`，69 checks）。
  - **进程级：找到范围反例（F-8）。** 两个 `lv_bridge` 实例各自注册 `python` 均 LV_OK，且可**同时 attach**、各自持有独立运行时与引用账 —— 「一个语言一个桥」作为内核级全局性质不成立（G71 已登记「只在单实例内强制」）。
- **搜索范围**：实例内 7 类名字语义 + 长度边界（0/63/64）+ 容量满 + 拷贝语义；跨实例双注册与双 attach；`count`/`lang_at` 语义与越界。
- **独立工具**：自写名字矩阵与可变缓冲区夹具；本包全部回调自写，未复用 `test_bridge.c` 的夹具。

### B-4 attach/detach 互逆；未 attach 不能 transfer；重复 detach

- **被证伪主张**：`bridge.h:51-54` + B8-b 判据 6/D-4/D-6：attach/detach 成对；transfer 前必须 attach；重复 attach / 重复 detach 被拒；attach 失败零状态可重试；detach 失败保持 attached 可重试；detach 交回 attach 的**同一个** rt。
- **主张者**：**b-bridge**（B8-b）。
- **反例**：**未找到**。
- **搜索范围**：2 态 x 4 操作矩阵（未注册语言 4 入口 `E_TYPE_MISMATCH`；未 attach transfer `E_NOT_READY` 且语言侧零调用；重复 attach `E_NOT_READY` 且只建过一个运行时；无配对 out `E_NOT_READY` 且 release 零调用；detach 成功恰一次、rt 令牌相等；重复 detach `E_NOT_READY` 且不再调 detach；detach 后 re-attach 得到新令牌；attach 失败/闭集外码后不落半状态、可重试；detach 失败保持 attached、期间 transfer 仍可用、修复后重试成功）（`adv_bridge_attach_detach_inverse`，64 checks）。
- **独立工具**：自写单调令牌桩（记录每次交出的 rt 与 detach 收回的 rt）与 2 态 oracle；未复用 `test_bridge.c` 的 `test_attach_detach_inverse`。

### B-5 桩运行时 retain/release 返回错误 —— 闭集行为成立，发现条件反例（U-4）

- **被证伪主张**：B8-b D-5/D-6/D-8：`retain`/`release` 等外部回调失败 **不记账、不改状态**；闭集内码原样透传、闭集外归一化 `E_INTERNAL`；语言侧修好后可重试。
- **主张者**：**b-bridge**（B8-b）。
- **反例**：
  - **闭集/闭集外错误码：未找到反例。** retain 失败 → 不 credit（detach 立即成功、语言侧 0 引用）；release 失败 → 账保留（detach 被拒、语言侧计数不变），修复后 out 成功、detach 成功；attach 失败 → 不 attached、transfer 被拒、可重试；detach 失败 → 保持 attached、可重试；闭集外码（2/77/200）归一到 `E_INTERNAL`（`adv_bridge_ops_error_reactions` 前 6 节，60 checks）。
  - **「先应用 -1 再报错」：找到条件反例（U-4）。** 语言侧 release 先把自己的计数 -1、然后返回 `E_ARENA_FULL`：`transfer_out` 返回 `E_ARENA_FULL`（51），语言侧计数已 0，**桥侧 `outstanding` 仍为 1**；修复后重试 out 得到 `E_STALE_HANDLE`（10，语言侧已无可减）；`detach` 恒 `E_NOT_READY`（30）；再追加 3 轮平衡的 in/out 也无法修复，`detach` 仍不可达。**结论：桥侧账永久泄漏、桥进入不可逆的不可 detach 状态，而 `check_constraints` 仍 `TRI_LEGAL`。** 该反例成立的前提「失败 == 零效果」在 `bridge.h` 中没有写明，属**协议假设缺口**（建议登记 G-B8b-12）。
- **搜索范围**：4 个 ops 回调 × {闭集失败码, 闭集外码} × 状态/记账后置；失败后重试；部分效果（先 -1 后报错）最小复现与 3 轮修复尝试；`check_constraints` 在卡死状态的判定。
- **独立工具**：自写「可注入部分效果」的桩（与 B8-b 的桩不同：它故意先改计数再返回错误），独立记账断言；未复用 B8-b 的负例或单测。
- **分类说明**：B8-b 已登记 G-B8b-5（句柄级配对义务在语言侧），但**「失败=零效果」这一更强的假设没有登记**，且它决定「可修复重试」这一主张是否成立 —— 故按反例上报（U-4），建议补契约措辞并登记缺口。

### 3.x 附加攻击（桥的观测面与边界）

| 攻击 | 用例 | 结果 |
|---|---|---|
| 句柄语法无效（NULL/全零/rid==0/gen==0）在 4 个生命周期时点的优先级 | `adv_bridge_handle_syntax_priority`（50） | 未注册语言 → `E_TYPE_MISMATCH` 优先；已注册时两个搬运入口一律 `E_STALE_HANDLE`（先于 attach/detach 门），语言侧零调用。**未找到反例** |
| 语义无效但语法合法的伪造句柄（超大 rid / 错 epoch / 任意 type） | 同上 | 桥**接受**（LV_OK）并可平衡后 detach —— G70 已登记「本层无句柄表」。假绿：语法检查通过 ≠ 句柄有效 |
| 三约束三态判定域与纯观察性 | `adv_bridge_constraints_three_state`（48） | NULL/未注册/空桥 → UNDECIDABLE；detached/attached/有在途引用 → LEGAL；C1/C2/C3 载体被白盒注入破坏 → PROBLEM；检查期间语言侧零调用。**未找到反例** |
| `count` / `lang_at` 语义 | `adv_bridge_constraints_three_state` + `adv_bridge_one_language_one_bridge` | 已注册数、注册序、越界 NULL、NULL 桥 0。**未找到反例** |

---

## 4 反例最小复现汇总（供协调者复核）

| 编号 | 复现命令（隔离编译，与 Makefile 同 CFLAGS） | 期望观察 |
|---|---|---|
| U-1 | `cc … tests/adversarial/adv_plugin_failed_cleanup_bypass.c src/plugin/host.c src/kernel/arena.c src/kernel/errors.c -o x && x` | exit 0（用例通过 = 反例成立）：init 失败后 fini 不可达、unregister 返回 LV_OK、fini 回调 0 次、consistency LEGAL |
| U-2 | `cc … tests/adversarial/adv_plugin_abi_register_unchecked.c src/plugin/host.c src/kernel/arena.c src/kernel/errors.c -o x && x` | exit 0：`check_abi(2,0)=11` 但 register/init/call 全 0 |
| U-3 | `cc … tests/adversarial/adv_bridge_detach_no_silent_discard.c src/bridge/bridge.c src/kernel/{arena,errors,handle}.c -o x && x` | exit 0：宽松语言侧下 detach 返回 LV_OK，而按句柄引用仍 1 |
| U-4 | `cc … tests/adversarial/adv_bridge_ops_error_reactions.c src/bridge/bridge.c src/kernel/{arena,errors,handle}.c -o x && x` | exit 0：先 -1 后报错 → 后续 detach 恒 E_NOT_READY |

> 说明：这四个用例都是「打在实现上的探针」，**用例本身 exit 0 = 实现表现为预期（即反例存在/边界被钉住）**；若后续修复改变行为，用例会转红，需与主张措辞/契约同步更新。

---

## 5 已登记边界导致的假绿场景（**不是缺陷**，派单明示不作为违规上报）

| # | 已登记边界 | 假绿场景（本包实测） | 用例 |
|---:|---|---|---|
| F-5 | C-6 / G64：宿主只有 vtable 级 init/fini，无逐效果逆登记 | 「init 取资源 + fini 空实现」全绿通过；FAILED 态也被 consistency 判 LEGAL | `adv_plugin_evil_init_no_inverse`、`adv_plugin_failed_cleanup_bypass` |
| F-6 | D-4：回调期只拦状态修改，嵌套 call 放行 | fini 执行中允许自调用（LV_OK），服务与撤销重叠 | `adv_plugin_reentrant_mutations` |
| F-7 | G73：C3/I3 在桥接口没有写入路径 | `check_constraints` 返回 LEGAL 时语言侧写入次数恒 0；LEGAL 不证明 I3 被验证 | `adv_bridge_constraints_three_state` |
| F-8 | G71：一个语言一个桥跨实例不可强制 | 两个桥实例同时持有 `python` 运行时、两套引用账 | `adv_bridge_one_language_one_bridge` |
| F-9 | G70：桥无句柄表，只判语法无效 | 伪造 rid/epoch/type 的句柄被接受并可完成一次 in/out | `adv_bridge_handle_syntax_priority` |
| F-10 | C-11 / D-5：consistency 无 expected 基数 | 空宿主与合法三态恒 LEGAL，「检查过但没有插件」与「全部合法」不可区分 | `adv_plugin_no_half_state`、`adv_plugin_lifecycle_gate_matrix` |
| F-11 | G67：entry symbol 无消费者 | 「调过 `check_abi` 再注册」的测试全绿，但不能推出宿主会拒绝不合作插件（U-2） | `adv_plugin_abi_register_unchecked` |
| F-12 | G72 / G-B8b-5：语言侧自持引用/句柄级配对不可见 | detach 的 `E_NOT_READY` 只覆盖桥侧记账；宽松语言侧下静默丢弃（U-3） | `adv_bridge_detach_no_silent_discard` |

**另**：G63（C 的桥退化为恒等）、G65（不透明 host 不是能力隔离）、G66（三态与八态映射未定义）、G68（ctx 取值域）、G69（D-024 方向）、G74（无 bridge destroy）在本包搜索中**未被当作缺陷**；其中 G63/G65/G66 不构成本包的断言对象（本包只验证「宿主对插件的时序」与「桥的搬运记账」，不验证隔离强度与八态映射）。

---

## 6 变异敏感度（22/22 检出；对照组 21/22 仍绿）

> 判据：删掉/改坏一条关键检查 → 对应用例必须转红（DETECTED）；无关用例必须仍绿（GREEN），以排除「变异把整层搞坏」的替代解释。
> 变异体只在 `build/b8v-mut/`（未入仓库），由 `run_mut.ps1` 生成/编译/运行；源码 `host.c`/`bridge.c` 运行前后 sha256 不变。

| 变异体 | 改坏的关键检查 | 目标用例（exit≠0 = 检出） | 对照用例（exit 0 = 仍绿） |
|---|---|---|---|
| M01 | ABI 主版本门（major 2 也放行） | `adv_plugin_abi_gate` DETECTED | `adv_plugin_lifecycle_gate_matrix` GREEN |
| M02 | CALL 允许从 REGISTERED 执行 | `adv_plugin_lifecycle_gate_matrix` DETECTED | `adv_plugin_error_code_passthrough` GREEN |
| M03 | UNREGISTER 允许从 READY 执行 | `adv_plugin_lifecycle_gate_matrix` DETECTED | `adv_plugin_slot_churn` GREEN |
| M04 | init 失败后回 REGISTERED（不落 FAILED） | `adv_plugin_failed_cleanup_bypass` DETECTED | `adv_plugin_abi_gate` GREEN |
| M05 | init 的 depth 重入门删除 | `adv_plugin_reentrant_mutations` DETECTED | `adv_plugin_slot_churn` GREEN |
| M06 | 闭集外返回码不再归一化 | `adv_plugin_error_code_passthrough` DETECTED | `adv_plugin_lifecycle_gate_matrix` GREEN |
| M07 | 重复 id 检查删除 | `adv_plugin_slot_churn` DETECTED | `adv_plugin_error_code_passthrough` GREEN |
| M08 | id 上限 63 → 64 | `adv_plugin_slot_churn` DETECTED | `adv_plugin_error_code_passthrough` GREEN |
| M09 | 容量门删除 | `adv_plugin_slot_churn` DETECTED | `adv_plugin_abi_gate` GREEN |
| M10 | init 回调前就置 READY（早产迁移） | `adv_plugin_no_half_state` DETECTED | `adv_plugin_abi_gate` GREEN |
| M11 | fini 成功后不回 REGISTERED | `adv_plugin_lifecycle_gate_matrix` DETECTED | `adv_plugin_abi_gate` GREEN |
| M12 | detach 的在途引用门删除 | `adv_bridge_detach_no_silent_discard` DETECTED | `adv_bridge_one_language_one_bridge` GREEN |
| M13 | transfer_in 不调 retain | `adv_bridge_refcount_cycle` DETECTED | `adv_bridge_one_language_one_bridge` GREEN |
| M14 | transfer_out 不调 release | `adv_bridge_refcount_cycle` DETECTED | `adv_bridge_one_language_one_bridge` GREEN |
| M15 | 重复语言检查删除 | `adv_bridge_one_language_one_bridge` DETECTED | `adv_bridge_attach_detach_inverse` GREEN |
| M16 | 句柄语法检查删除 | `adv_bridge_handle_syntax_priority` DETECTED | `adv_bridge_one_language_one_bridge` GREEN |
| M17 | 无在途账时 transfer_out 放行 | `adv_bridge_attach_detach_inverse` DETECTED | `adv_bridge_refcount_cycle` GREEN |
| M18 | 闭集外返回码不再归一化 | `adv_bridge_ops_error_reactions` DETECTED | `adv_bridge_refcount_cycle` GREEN |
| M19 | attach 成功不提交 rt/attached | `adv_bridge_attach_detach_inverse` DETECTED | —（attach 被破坏会影响所有桥用例，无同层对照；不计入对照组统计） |
| M20 | detach 成功不清 attached | `adv_bridge_attach_detach_inverse` DETECTED | `adv_bridge_one_language_one_bridge` GREEN |
| M21 | 桥容量门删除 | `adv_bridge_one_language_one_bridge` DETECTED | `adv_bridge_refcount_cycle` GREEN |
| M22 | 空语言名检查删除 | `adv_bridge_one_language_one_bridge` DETECTED | `adv_bridge_refcount_cycle` GREEN |

**汇总**：22/22 检出；21 个对照组 21/21 仍绿；M19 无对照（说明见上）。

---

## 7 未判定项（判不了，写明原因；**空 = 声称全判**）

| # | 未判定项 | 原因 |
|---:|---|---|
| 1 | **线程/并发安全** | 两层与内核其余层一致的「单线程假设」（B8-a D-10 / B8-b D-10；collab-ledger 待裁决 ③）。本包不做并发攻击；`lv_host`/`lv_bridge` 无原子操作，不能声称线程安全 |
| 2 | **真实 CPython 绑定** | 本环境无 CPython 头；桥层只用桩运行时验证协议。B8-b 已声明「剩余是可替换实现」，本包不扩大保证 |
| 3 | **arena 生命周期与 attach 期重叠** | G74 已登记「无 `lv_bridge_destroy`，销毁 = arena 整块释放」；在 attach 期间 reset/destroy arena 的行为属接口未定义，本包**故意不测**（测了也只是 UB 现象） |
| 4 | **白盒注入 C1 后的搬运入口** | `lv_bridge__inject(C1)` 把 retain/release 置 NULL 后，`transfer_in` 会经空函数指针崩溃（实测 0xC0000005）。该状态只能由**测试专用、非 ABI 面**的注入符号构造（注册门在生产路径挡住），且 B8-b 只声明 `check_constraints` 能检出 PROBLEM，未声明 PROBLEM 后桥仍安全。按「不把测试专用入口的构造当缺陷」的既有惯例，登记为**边界观察**：PROBLEM 不是安全态，白盒注入后不得继续驱动桥 |
| 5 | **逐效果逆登记 R-2 / I0** | G64 已登记：本层没有逐效果处置登记表参数，`fini` 返回 OK ≠ 逆已完成。本包只能验证时序门（见 F-5），不能判定「逆是否真的完成」 |
| 6 | **桥引用真实性的第三方见证** | 桥与语言侧都在本进程内，桩运行时是测试自写；真实语言运行时若违反「失败=零效果」（U-4）或「句柄级配对」（U-3），本层无载体判定 —— 属契约/语言侧义务，非本层可判 |

---

## 8 与已登记缺口（G63–G74）的关系

| 缺口 | 本包处理 |
|---|---|
| G63（C 的桥退化为恒等） | 不作为缺陷；本包只验证 C 宿主的时序不变量 |
| G64（fini=init 的逆只有粗粒度时序；R-2 无载体） | 不作为缺陷；F-5 + U-1 是其可执行后果 |
| G65（不透明 host 不是能力隔离） | 不作为缺陷；本包不声称隔离强度（回调外重入无载体可测） |
| G66（宿主三态与八态映射未定义） | 不作为缺陷；本包只用三态做判据 |
| G67（entry symbol 无消费者） | 不作为缺陷；U-2 是它的机制后果（假绿 F-11） |
| G68（ctx 取值域未定义） | 不作为缺陷；本包只观测 `abi_major/abi_minor/arena/host` 四项 |
| G69（D-024 方向裁定） | 作为 B-1 的主张来源；**未找到反例** |
| G70（桥无句柄表） | 不作为缺陷；F-9 假绿 |
| G71（一个语言一个桥跨实例无载体） | 不作为缺陷；F-8 假绿 |
| G72（detach 前置引用归零只覆盖桥侧记账） | 不作为缺陷；U-3 是它的可执行反例（F-12） |
| G73（C3/I3 无写入路径） | 不作为缺陷；F-7 假绿 |
| G74（无 bridge destroy） | 不作为缺陷；未判定项 3 |
| （新增建议） | **G-B8b-12**：`ops.retain/release` 的错误语义（「失败=零效果」）未入契约；U-4 证明它决定「可修复重试/可 detach」是否成立 |

---

## 9 复核指引（协调者按此逐条复核，不看自述）

1. `mingw32-make clean test` 重跑 → 期望 exit 0、末行 `[all tests passed]`；adversarial 应为 **48**（30 + 本包 18），unit 19 / negative 193（数值随并行包增减，以本包 18 个用例全 `ADV PASS` 为准）。
2. 逐条隔离：按 §1/§4 的命令逐个编译运行 18 个 `adv_{plugin,bridge}_*.c` → 全部 exit 0，输出 `ADV PASS` 行与 §1 表中 checks 数一致（总计 803 807 checks）。
3. 重点复核本包 4 个「反例/边界」用例：`adv_plugin_failed_cleanup_bypass`（U-1）、`adv_plugin_abi_register_unchecked`（U-2）、`adv_bridge_detach_no_silent_discard` Part 2（U-3）、`adv_bridge_ops_error_reactions` 第 7 节（U-4）—— 它们 exit 0 表示实现**如本报告所述**；若期望行为改变，用例应同步更新/转红。
4. 变异：重建 22 个变异体后跑 `run_mut.ps1` → 期望 22/22 DETECTED、对照组 GREEN（M19 无对照）。
5. `git status --porcelain` → 期望只有本包 18 个 `tests/adversarial/adv_{plugin,bridge}_*.c`（未跟踪）与本报告，**无 `src/`、`.h`、`Makefile`、`scripts/`、他人测试改动**；`sh scripts/build-lock.sh status` → `[lock] free`。
6. 冻结哈希：`sha256sum src/plugin/host.c src/bridge/bridge.c` 应分别为 `432DD5D8…` / `5CDFEA3F…`（与主张者冻结值一致）。

---

**一句话总结**：两条路径的**主状态机/记账协议在搜索范围内没有找到实现级反例**（12 格、attach/detach 逆、±1 搬运、错误码归一化、槽位复用、20 000 ops 差分全部一致）；
但证伪发现 4 条需要处置/登记的「主张 vs 实现/契约」不一致：**U-1 FAILED 态绕过「未 fini 不能 unregister」**（主张措辞，需改或登记）、
**U-2 ABI 门不是注册门**（G67 已登记缺口的后果）、**U-3 宽松语言侧下 detach 静默丢弃真实引用**（G72 边界内的可执行反例）、
**U-4 错误后部分效果使桥永久不可 detach**（建议新登记 G-B8b-12）。其余全绿均为**已登记边界下的假绿**（§5），不构成违规。

# src/v111/cic — lvcic-model v1、kplug.decider_cic 与 M2 判定池/缓存

本目录是 lv-MPS 自有的 CIC 前端/适配层、判定池/缓存与内核材料判定插件实现；`external/level-cic-kernel` 只读、不修改。公共契约使用 `include/lvmps/common.h`、`include/lvmps/kernel/judge.h` 与 M2 的 `include/lvmps/kernel/cic.h`；本目录的 `cic.h` / `cic_plugin.h` 是模块头（非公共 ABI），只有 `src/v111/internal/cic/cic_internal.h` 包含 `lz2_*` 类型。

## 0. 文件

| 文件 | 职责 |
|---|---|
| `cic.h` | 模块接口：lvcic-model AST/构建/编码/哈希/解码、workspace 限制与生命周期、`lv_cic_decider` 配置/统计、最小基础模型 helper |
| `cic_model.c` | 规范编码/解码/哈希/校验（纯数据，无 CIC 头、无句柄） |
| `cic_workspace.c` | 有界 CIC workspace（arena/pool/theta/kernel/delta）尺寸与重置 |
| `cic_translate.c` | 模型项→CIC 项翻译、句柄/cid 映射、常量声明、kernel/env 初始化、有界 check/infer |
| `cic_decider.c` | `lv_decider` 实现：请求校验、三态/错误映射、预算/深度/字节记账、证据与统计 |
| `cic_plugin.h` | 初材插件入口符号声明（`lvmps_kernel_plugin_v1`、`lvmps_decider_cic_v1`、M2 `lvmps_decider_cic_ops_v1`）与插件描述符版本常量 `LVCIC_PLUGIN_VERSION=1`；实现在 `src/v111/plugins/initial/kplug_decider_cic.c`（初材 .so，不编入库） |
| `cic_config.c` | M2 配置/版本身份（adapter/decider/codec/evidence 版本、CIC commit 与构建常量摘要、config digest）、能力/边界位、worker 自检（正/负样本） |
| `cic_cache.c` | M2 有界内存判定缓存：完整键 + 规范字节逐字节校验、LRU 淘汰、失效（ALL/BY_MODEL_HASH/BY_KEY_DIGEST/BY_CONFIG）、统计 |
| `cic_pool.c` | M2 有界判定池：独立 worker（`lv_cic_decider` + 自有 workspace）、独占租用、有界等待队列、创建自检/周期漂移检查/隔离、统计 |
| `cic_runtime.c` | M2 运行时：`lv_cic_runtime` 生命周期、一次性 configure、decide（缓存命中/池执行）、`lv_cic_decider_ops` 观察面 |
| `internal/cic/cic_internal.h` | 唯一包含 CIC 头的内部头（含 CIC 的 lv-MPS 侧适配单元使用） |
| `internal/cic/cic_runtime_internal.h` | 无 CIC 依赖的运行时内部结构/原型（config/cache/pool/runtime） |
| `internal/cic/cic_model_internal.h` | 无 CIC 依赖的内部 helper 原型（模型校验/规范编码） |

## 1. lvcic-model v1 规范编码（字节格式）

规范字节是模型身份、比较、缓存键与证据的唯一权威；CIC 项/句柄/指针永不进入字节。格式版本 1，schema 版本 `LVMPS_TYPE_SCHEMA_VERSION=1`（进入字节与哈希）。所有整数为**小端 u32**（以下 `u8/u16/u32` 同理）；无填充、无对齐字节、无宿主字节序依赖。

```text
LVCICMOD                      8 字节 ASCII magic
u32 codec_version             = 1（LVCIC_MODEL_CODEC_VERSION）
u32 schema_version            = 1（LVMPS_TYPE_SCHEMA_VERSION）
u32 flags                     = 0
meta:
  u32 scope_len; bytes         1..95 字节，无 NUL；对应 lv_cic_model.scope
  u32 abstractions_len; bytes  同上
  u32 residuals_len; bytes     同上
u32 decl_count                0..32
u32 node_count                0..256
u32 obligation_count          0..32
nodes[node_count]:            规范后序、去重、仅含可达节点
  u8  kind                    0..10（见 §1.1）
  u8  flags                   = 0
  u16 reserved                = 0
  u32 a                       依 kind（见 §1.1）
  u32 child[3]                依 kind 使用的子项节点下标；未用字段必须为 0
  u32 list_len[3]             依 kind 使用的表长度；未用字段必须为 0
  对 l=0..2（仅 kind 使用该表时）：u32 元素 × list_len[l]（节点下标）
  固定部分 32 字节 + 表元素
decls[decl_count]:
  u32 flags                    bit0 TRANSPARENT，bit1 HAS_BODY；其他位必须 0
  u32 type_node                节点下标
  u32 body_node                节点下标；无 body 时为 0xFFFFFFFF（LVCIC_MODEL_NONE）
obligations[obligation_count]:
  u32 prop_node                节点下标
  u32 proof_node               节点下标
```

### 1.1 节点 kind 与字段约束

| kind | 值 | a | child | list |
|---|---|---|---|---|
| SORT | 0 | universe level | 全 0 | 全 0 |
| VAR | 1 | de Bruijn index | 全 0 | 全 0 |
| CONST | 2 | 声明下标（模型内，0-based） | 全 0 | 全 0 |
| PI | 3 | 0 | child[0]=dom, child[1]=cod | 全 0 |
| LAM | 4 | 0 | child[0]=dom, child[1]=body | 全 0 |
| APP | 5 | 0 | child[0]=fn, child[1]=arg | 全 0 |
| IND | 6 | self 变量 id | 全 0 | list[0]=params, list[1]=indices, list[2]=ctors（ctors 长度 ≥1） |
| CONSTRUCT | 7 | 构造子下标 | child[0]=ind | list[0]=args |
| CASE | 8 | 0 | child[0]=motive, child[1]=scrut | list[0]=branches |
| FIX | 9 | 0 | 全 0 | list[0]=refs（长度恰为 5） |
| LETIN | 10 | 0 | child[0]=ty, child[1]=val, child[2]=body | 全 0 |

- **规范后序**：任一节点引用的子项/表元素节点下标必须 **严格小于** 当前节点下标；节点表下标从 0 开始。
- **去重**：结构相同的节点（kind、a、映射后的 child、映射后的各表元素相同；不含名字/位置）只保留首次出现的一个节点。
- **可达性**：仅保留从根可达的节点。根顺序固定：按声明顺序（先 type，若有 body 再 body），再按义务顺序（先 prop 再 proof）。每个根的遍历顺序固定：先 child[0..2] 中该 kind 使用的槽位（升序），再 list[0..2] 中使用的表（升序，表内按原顺序）。首次完成后序即规范顺序。
- **名字不进入模型**：lvcic-model 不携带绑定名/声明名，因此名字不参与字节与哈希（T2 要求）；诊断仅用上述元数据与下标。
- 空表：`list_len=0`，不写元素；读入时空表 `list_off=0`。
- 元数据三项必须非空（模型范围、抽象、未建模残留须显式登记）；为空或超长被拒绝。

### 1.2 哈希与解码严格性

- `content_hash = FNV-1a 64(规范字节)`：offset basis `0xcbf29ce484222325`，prime `0x100000001b3`；与 `lvmps_fnv1a64(bytes,len)` 一致；`lvcic_model_hash()` 先规范编码再求 FNV。
- FNV-1a 64 仅用于追溯/缓存键，**不是**抗碰撞安全原语；相等性权威是规范字节逐字节比较。
- 解码器只接受**严格规范**输入：校验 magic/版本/flags/长度/字段规则/引用严格小于自身/无多余字节；解码后再规范编码，要求与输入**逐字节相同**，否则 `LV_E_TYPE_MISMATCH`。因此重复节点、不可达节点、乱序/非后序、别名都会被拒绝。
- 哈希/编码不依赖 CIC、workspace、arena 地址或进程；同一模型跨实例/跨进程字节相同。
- 上限：节点 256、表元素 512、声明 32、义务 32、字符串 95、规范字节 16384。超限为 `LV_E_ARENA_FULL`（解码）或 `LV_E_ARENA_FULL` + 所需长度（编码）；结构/语义非法为 `LV_E_TYPE_MISMATCH`；NULL 实参/前条件为 `LV_E_INTERNAL`。

### 1.3 语义与 M1 判定

模型 = 声明列表 + 证明义务列表（`proof : prop`）。`lv_judge_request.view` 即该规范字节；`view_codec = LVCIC_MODEL_CODEC_VERSION = 1`。

判定流程（单次 decide，使用一份独立 workspace）：
1. 校验请求：`view_codec==1`；`facts_codec==0`（**0 = 无操作事实**）；`facts.len==0`；view 非空且 `len<=16384`。
2. 预算门：`steps==0` / `bytes==0` → UNDECIDABLE/BUDGET_EXHAUSTED（STEPS/BYTES）；`depth==0` → UNDECIDABLE/DEPTH_EXCEEDED（DEPTH）。不进行任何 CIC 工作。
3. 解码规范模型（失败→错误状态，见 §2）；计算模型最大项高度 `model_depth`（叶=1，含所有节点子项/表元素）。
4. `bytes < workspace_bytes(limits) + view.len` → UNDECIDABLE/BUDGET_EXHAUSTED/BYTES。
5. 空模型（0 声明 0 义务）→ UNDECIDABLE/MISSING_COVERAGE；CONSTRAINT 判定要求至少 1 条义务（否则 UNDECIDABLE/MISSING_COVERAGE）；TYPE 判定允许仅声明。
6. `model_depth > budget.depth` 或 `>128`（CIC 结构深度上限）→ UNDECIDABLE/DEPTH_EXCEEDED/DEPTH。
7. 安装：重置 workspace（arena 新一代 / pool 新身份 / kernel/theta/delta），按规范后序翻译项（句柄表 arena 局部），声明常量（cid = 100 + 声明下标，避开 CIC 默认 kind 的 1..13），装配 env 与 kernel。
8. 有界检查（顺序）：每个声明：`infer(type)` 必须为 YES（类型良构）；若有 body：`check(body, type)`；每条义务：`check(proof, prop)`。
9. 三态聚合：`PROBLEM` 吸收，其次 `UNDECIDABLE`，全部 LEGAL 才 LEGAL。任一项 CIC 内部缺陷/未分类结果 → 返回错误（`LV_E_INTERNAL`），judge 强制 UNDECIDABLE，绝不 LEGAL。

**翻译覆盖**：M1 的 v1 入口（`lvcic_ws_install` / `lvcic_ws_translate`）保持 SORT/VAR/CONST/PI/LAM/APP/LETIN，并对 IND/CONSTRUCT/CASE/FIX 返回 `LV_E_OUT_OF_SCOPE`（M1 测试契约）。M2 判定器走 `lvcic_ws_install_ext` / `lvcic_ws_translate_ext`：新增 IND/CONSTRUCT/CASE 的判定与 FIX 的翻译；边界与模型约定见 §7，不改变 lvcic-model v1 格式版本（§1.1 的 CASE 两个子项 child[0]=motive、child[1]=scrut 与头文件/格式一致，M1 从未编码过 CASE 节点，故无既有样例变化）。

**判定边界**：CIC 只判断模型/证明项的数学可靠性（类型正确性、转换、δ/ζ 归约等）。它不判定数值区间/额度/路径/时序等业务命题，不执行约束，不证明行为正确；这些由检查插件/约束机制/离线证明义务承担。一个“LEGAL”只表示：按给定模型与证明项，本判定器检查通过。

## 2. 请求、错误、三态与诊断映射

### 2.1 请求契约（`lv_judge_request`）

- `judge_kind`：实例创建时固定为 `LV_JUDGE_TYPE` 或 `LV_JUDGE_CONSTRAINT`；不匹配 → `LV_E_OUT_OF_SCOPE`/OUT_OF_SCOPE。
- `view_codec`：必须为 1；否则 `LV_E_TYPE_MISMATCH` + `LV_REASON_VERSION_MISMATCH`。
- `facts_codec`：必须为 0（M1 无操作事实）；否则 `LV_E_TYPE_MISMATCH` + `VERSION_MISMATCH`。
- `facts`：必须为空；非空 → `LV_E_OUT_OF_SCOPE`/OUT_OF_SCOPE（不静默忽略）。
- `view.len==0` → `LV_E_TYPE_MISMATCH`/TYPE_MISMATCH；`view.ptr==NULL`（len>0）→ `LV_E_INTERNAL`/INTERNAL；`view.len>16384` → `LV_E_ARENA_FULL`/CAPACITY。
- `mode`：M1 判定与模式无关（接受受限/非受限；模式由门/授权强制执行，判定器不解释策略）。
- 预算：默认/推荐取自 `LVMPS_TYPE_MODEL_BUDGET_{STEPS=200000,BYTES=65536,DEPTH=128}`（m1 契约）；默认 workspace 42,128 字节（limits 1536/16/64），`65536-42128=23408` 字节留给 view，覆盖最大 16384 字节模型。`lvmps_cic_decider_min_budget()` 给出确切下限：`steps>=1, bytes>=workspace_bytes+view_len, depth>=1`。
- 证据：`evidence.kind=LV_EVIDENCE_CIC`、`version=1`、`data=view.ptr`、`len=view.len`、`digest=fnv1a64(view bytes)`（调用方缓冲；空 view 时 NONE）。无 CIC 句柄/指针。

### 2.2 CIC 结果映射（先判 `has_err`）

| CIC 结果 | lv verdict | status | reason | budget_kind |
|---|---|---|---|---|
| YES（无错） | LEGAL | LV_OK | NONE | NONE |
| NO（无错） | PROBLEM | LV_OK | TYPE_MISMATCH | NONE |
| INC / CUT_FUEL | UNDECIDABLE | LV_OK | BUDGET_EXHAUSTED | STEPS |
| INC / CUT_DEPTH | UNDECIDABLE | LV_OK | DEPTH_EXCEEDED | DEPTH |
| INC / CUT_LEVEL | UNDECIDABLE | LV_OK | UNDECIDABLE | NONE |
| INC / CUT_LOOKUP | UNDECIDABLE | LV_OK | MISSING_COVERAGE | NONE |
| INC / CUT_RESOURCE | UNDECIDABLE | LV_OK | CAPACITY | BYTES |
| INC / CUT_UNKNOWN 或 CUT_NONE | UNDECIDABLE | LV_E_INTERNAL | INTERNAL | NONE |
| has_err: BAD_REF / OBJ_NOT_FOUND | UNDECIDABLE | LV_OK | MISSING_COVERAGE | NONE |
| has_err: BAD_DEBRUIJN / STUCK / OBJ_READONLY / OBJ_BAD_NAME / OBJ_WRONG_LAYER / OM_* | PROBLEM | LV_OK | TYPE_MISMATCH | NONE |
| has_err: ARENA_FULL / ARENA_ALIGN | UNDECIDABLE | LV_OK | CAPACITY | BYTES |
| has_err: DEPTH_EXCEEDED | UNDECIDABLE | LV_OK | DEPTH_EXCEEDED | DEPTH |
| has_err: INTERNAL / NOT_INITED / ALREADY_INITED / REENTRANT / MOD_CONFLICT / REPORT_AGGREGATED / 未知 | UNDECIDABLE | LV_E_INTERNAL | INTERNAL | NONE |

- `PROBLEM` 是**确定的类型层拒绝**（模型/证明不合法），`status=LV_OK`；`UNDECIDABLE` 是“判不了/缺覆盖/预算或资源不足”；两者都不产生效果，绝不被折叠为 LEGAL。
- `LV_E_*` 状态由 decider 返回、judge 传播并强制 `verdict=UNDECIDABLE`；`out->reason` 与 `diag` 保留具名原因。
- 资源上限（arena/pool 满、模型超限）为 `CAPACITY`（或 view 超限时 `LV_E_ARENA_FULL`），**不是**模型错误，也绝不是通过。

### 2.3 预算与深度语义（M1 限制）

- **steps**：`remaining = budget.steps`；每次 CIC 入口以 `fuel.red=min(remaining,UINT32_MAX)` 调用；调用后 `remaining -= spent`（`lz2_kernel_fuel_spent`），下溢钳 0；下一次调用前 `remaining==0` 则该条不再执行，直接计 UNDECIDABLE/BUDGET_EXHAUSTED/STEPS 并停止后续条目。总消耗 `<= budget.steps`；不重试（M1）。
- **depth**：先按模型语法高度 `model_depth` 预检；`>budget.depth` 或 `>128` → DEPTH_EXCEEDED。CIC 的 `infer/conv` 自身写死 `LZ2_MAX_STRUCT_DEPTH=128`，不读 `fuel.depth`（T2 §2.4）；`fuel.depth` 仅 `whnf` 读取。因此 M1 对 `budget.depth<128` 的保证是“模型语法高度不超过预算且 CIC 在 128 结构上限内运行”；更细的运行时归约深度预算需 CIC 所有者支持（CIC-001 §2.11/§3），不声称逐次归约深度精确受限。CIC 报 `CUT_DEPTH`/`LZ_E_DEPTH_EXCEEDED` 一律映射 DEPTH_EXCEEDED，不重试放大。
- **bytes**：`budget.bytes < workspace_bytes(limits)+view.len` → UNDECIDABLE/BUDGET_EXHAUSTED/BYTES（未进入 CIC 工作区；解码只用有界栈）；view 超过 16384 → E_ARENA_FULL/CAPACITY。
- **无重试/无回退**：M1 不对 CUT_FUEL 放大预算重试；调用方可以新请求显式提高预算（受策略限制）。

## 3. Workspace、句柄翻译与生命周期

- 默认 limits：`term_cap=1536, pool_cap=16, theta_cap=64`；`lvcic_workspace_bytes` 约 42,128 字节（随 CIC 运行时 sizeof 与限制计算，不手写常量）；要求调用方 16 字节对齐内存。布局：impl 控制块 + arena 缓冲（`LZ2_ARENA_MIN`）+ pool 控制块/槽区 + theta 缓冲/表 + kernel 块 + delta 缓冲；全部 16 字节对齐，均在调用方内存内，CIC 路径无堆分配。
- **每判定重置**：`lvcic_ws_install` 重置 arena（CIC 自增 arena gen）、重建 pool 身份、重建 kernel/theta/delta；随后翻译/声明/装配。旧 term/cid/句柄不跨判定；翻译表 `term_map[256]`、`decl_cid[32]`、`decl_handle[32]` 位于 workspace 内部（仅内部头可见）。
- **句柄翻译**：模型项按规范后序 1:1 映射为 arena 局部 `lz2_term`；`CONST(decl)` → `cid = 100 + decl`（`decl<32`），否则 → `0xFFFFFFFE`（保证未声明，令 CIC env 报 MISSING→BAD_REF→UNDECIDABLE/MISSING_COVERAGE）。声明的 pool handle 仅存内部诊断/测试表。公共值/证据/模型字节不含 `lz2_*` 或 CIC 句柄。
- **并发**：一个 decider 实例内嵌一把 mutex，串行化 decide（单 workspace），符合 judge.h “CIC 池串行化自身实例”；不同 decider 实例（类型/约束）各自独立 workspace；judge 锁不在回调内持有。
- **统计**（`lv_cic_stats`）：`decisions=legal+problem+undecidable`，`errors` 为 status!=OK 的决策数，`steps_used`、`obligations_checked`、`declarations_checked`、`workspace_resets`（含 decider 初始化那次 reset）、`last_cut/last_cic_err/last_reason/last_model_depth/last_model_hash`。

## 4. CIC 能力边界与需所有者事项（CIC-001 跟踪）

适配层实测/采用的边界（外部内核不改）：

- **Build**：CIC 20 个生产源以 `-std=c11 -O2 -g -Wall -Wextra -Werror -pedantic` 编译干净；不需 `LZ2_TEST_BUILD`；生产源不需要 POSIX 宏（POSIX 宏只影响 CIC 自带测试 `test_obj_locate_scale_class.c`）。**不要**把 lv-MPS 的 `-Wswitch-enum` 用于 CIC 源（`rewrite.c:187` 会失败）；libcic 用独立 CIC flags。
- **M1 已用**：arena/pool/obj/kernel/theta/delta、`lz2_sort/var/const/pi/lam/app/letin`、`lz2_obj_declare/find/decl_type/decl_body`、`lz2_obj_kernel_init`、`lz2_kernel_check/infer`、`lz2_kernel_set_fuel/fuel_spent`、`lz2_arena_gen`。
- **限制（显式登记，不假装支持）**：
  - `Fix`/良基递归：`wf` 哨兵情形返回 INC/CUT_LOOKUP；无 WellFounded 环境 → 当前不可接受。M2 前端可翻译 FIX，但判定在安装前登记为边界（UNDECIDABLE/MISSING_COVERAGE，`"cic.fix_wellfounded"`），绝不 LEGAL。
  - 带索引归纳（indexed）：外部 CIC 头当前对部分 indexed 正性已可判（索引不含自引用时通过），但索引依赖未完整建模；M2 适配层按冻结契约把所有 indexed 登记为边界（`"cic.indexed_positivity"`），保守拒绝。IND/CONSTRUCT/CASE 的 M2 翻译与判定见 §7；Const 头归纳/消去（resolver）未覆盖。
  - depth 预算：`infer/conv` 不读 `fuel.depth`（CIC-001 §2.11）。
  - `conv` 的 `spent` 口径不完整；M1 只用 `kernel_check/infer` 的 spent，不依赖 `conv` spent。
  - 无完整范式/打印/term 序列化：规范模型编码/哈希由 lv-MPS 自建（lvcic-model）；CIC 不负责交换格式。
  - 对象层默认 kind 占 cid 1..13；适配层从 100 起分配。
  - `lz2_obj_save/load` 不用于类型快照；缓存/恢复只用规范字节（M2 做持久缓存）。
  - 单实例非线程安全：一判定一 workspace + 实例互斥；不跨线程共享。
- **需 CIC 所有者（CIC-001）**：POSIX 测试修复/稳定计时判据；干净 commit+内容哈希与 LF 分发；版本宏/config digest/构建配方；许可/NOTICE/版权与 lv-MPS 整体许可；哪些基础命题须 CIC 证明；深度运行时预算/中断/资源扣账；Fix/indexed positivity 支持；稳定诊断/打印；term codec/hash（若 CIC 提供，可替换内部编码但公共不变）。
- **许可**：CIC 为 Apache-2.0（`external/level-cic-kernel/LICENSE`；无 NOTICE）；lv-MPS 侧保留来源/commit/digest 登记，发布前需所有者确认版权/NOTICE 与整体许可。本轮不复制 CIC 源码入仓库、不修改 external。

## 5. kplug.decider_cic 内核插件

- **源码/产物**：包装源 `src/v111/plugins/initial/kplug_decider_cic.c`（task-18 承接；不在 `src/v111/cic/`、不编入 `liblvmps_v111.a`），由 build owner 的 `v111-plugins` 构建为 `$(BUILD)/v111/kplug/kplug_decider_cic.so`。`.so` 以 `-fPIC -shared` 构建、不链接 `liblvmps_v111.a/libcic.a`；其引用的 `lvmps_*` 符号在 dlopen 时由宿主解析（lead M1 冻结裁定：宿主以 `-Wl,--whole-archive liblvmps_v111.a libcic.a -Wl,--no-whole-archive -rdynamic` 导出符号；不做共享库）。包装源只经 `cic/cic.h` 调用适配代码，不直接出现 `lz2_*`。
- 描述符（M2，lead 裁定 A）：`api_version=LVMPS_KERNEL_PLUGIN_API_VERSION`、`kind=LV_KPLUG_KIND_DECIDER`、`version=LVCIC_PLUGIN_VERSION=1`、`plugin_id="kplug.decider_cic"`、`id_hash=0x8494e549f1a772ac`、`abi=1.0`、`dependencies={"kplug.type_system"}`、`required_mechanisms=0`、`build_id="lvcic-model-v1+m2"`。描述符版本与判定/证据版本分离：loader/initial_plan 按 1 比较；`view->version`、`evidence.version`、`diag.component_version`、`config_info.decider_version` 为 `LVCIC_DECIDER_VERSION=LVMPS_CIC_EVIDENCE_VERSION=2`。
- 入口：`lvmps_kernel_plugin_v1()` 返回静态描述符；`lvmps_decider_cic_v1()` 返回当前绑定的 `const lv_decider *`（未初始化/已 fini 为 NULL）；M2 新增 `lvmps_decider_cic_ops_v1()` 返回同一实例的 `const lv_cic_decider_ops *`（未初始化/已 fini 为 NULL；M1 插件可不导出）。
- `init(env, &state)`：`env->judge==NULL` → `LV_E_NOT_READY`（启动失败关闭）；否则创建 TYPE 运行时（默认 pool：instances=1、queue_max=8、cache 关闭、默认 workspace limits；控制面分配，判定路径无分配）并把运行时 decider 视图 `lvmps_judge_bind` 到 `env->judge`；绑定失败（如重复绑定）→ 销毁运行时并返回原错误；成功后发布 state。单实例：重复 init → `LV_E_NOT_READY`。
- `fini(state)`：`lvmps_judge_unbind(judge, LV_JUDGE_TYPE)`（已解绑视为成功）→ 销毁运行时（释放池/缓存/workspace）→ 清状态；可幂等重试；`fini(NULL)` 返回 OK（init 失败未发布 state）。
- **M2 状态**：M1 的 48KiB 静态 workspace 已移除；workspace/decider 池与缓存由运行时管理（`cic_runtime.c`/`cic_pool.c`/`cic_cache.c`），按 §7 配置/观察。单实例语义（每进程一个内核 kplug.decider_cic）保持不变。
- **测试**：`tests/v111/unit/cic_plugin_test.c` 直接编译包装源覆盖描述符/id/hash/init/fini/绑定/失败关闭；`tests/v111/unit/cic_m2_plugin_ops_test.c` 覆盖 M2 ops/config/cache/版本分离；`.so` 的 dlopen 装载与初材组装配由初材组/集成测试（M1.3/M2 独立验证）覆盖，本模块单测不声称覆盖 dlopen 路径。

## 7. M2 前端扩展、判定池/缓存与能力边界

M2 保持 lvcic-model v1 格式、M1 `lv_decider` ABI 与 M1 的 20 项测试/独立探针不变；新增语义在 `lvcic_ws_translate_ext` / `lvcic_ws_install_ext`（判定器使用），M1 的 v1 入口保留原行为（供 M1 测试与兼容）。

### 7.1 模型约定（IND/CONSTRUCT/CASE/FIX）

- **IND**：`params` / `indices` / `ctors` 为项表；`a` 是**自引用自由变量 id**。构造子类型内，在绑定深度 `d` 处写 `VAR(self + d)` 表示"正在定义的归纳"（CIC 的 de Bruijn 自由变量约定）。翻译先 `lz2_ind_begin` 保留句柄 `h`，把构造子类型中匹配的自引用替换为 `h`（回填/自句柄形式），再 `lz2_ind_set_tables`、`lz2_ind_wellformed`、`lz2_check_positivity_backfilled`。递归 `Nat` 例：`ctors=[VAR0, PI(VAR0, VAR1)]` → 回填后 `[h, PI(h,h)]`。
- **CONSTRUCT**：`ind` 子项必须是可判定的归纳项（通常为内联 IND 节点；`CONST` 头需要 resolver，当前不支持，会得到非 LEGAL）；`args` 依次作为构造子的实参，以应用脊 `App(...App(Construct(ind, idx, []), a0)..., an)` 翻译。`S O` 在模型中写 `APP(CONSTRUCT(1, ind), O)`，`args` 为空；`Construct` 的 args 表不作为递归实参表。
- **CASE**：`child[0]=motive`、`child[1]=scrut`、`list[0]=branches`（每个构造子一项、顺序一致；无 binder 的构造子用裸项，带 binder 的用 lambda 链）。`motive` 是依赖动机 `lam(x:I). P`；`Case` 的类型是 `App(motive, scrut)`。scrutinee 类型头必须是内联 `Ind`（无 resolver 不解析 `Const` 头）。
- **FIX**：`list[0]` 恰为 5 个引用 `[A, R, wf, P, F]`（模型只能表达真实引用，v1 无常量哨兵）。翻译为 `lz2_fix`；**判定为登记边界**：CIC 无 WellFounded 环境，任何含 FIX 的模型在安装前直接判 UNDECIDABLE/MISSING_COVERAGE，`detail="cic.fix_wellfounded"`，绝不 LEGAL。
- **声明/判定**：声明 `type` 是 IND 节点时按归纳声明处理（wellformed + strict positivity；不调用 `infer(Ind)`，CIC 对自引用/回填形态的 Ind 推断为 INC/CUT_LEVEL）；其他声明 `infer(type)`，有 body 时 `check(body,type)`，每条义务 `check(proof,prop)`，三态聚合同 M1（PROBLEM > UNDECIDABLE > LEGAL）。
- **边界**（均登记且绝不 LEGAL）：
  - FIX → UNDECIDABLE / MISSING_COVERAGE / `"cic.fix_wellfounded"`；
  - indexed 归纳（indices 非空）→ UNDECIDABLE / MISSING_COVERAGE / `"cic.indexed_positivity"`：适配层保守拒绝所有带索引家族（CIC 当前对部分 indexed 正性已可判，但索引依赖未完整建模；能力边界按冻结头保持，CIC-001 可在所有者确认后放宽）；
  - nested（构造子类型内的嵌套 Ind）或残余 positivity UNKNOWN → UNDECIDABLE / MISSING_COVERAGE / `"cic.nested_positivity"`；
  - 负/非严格正性、畸形 Ind、坏分支数、构造子下标越界 → PROBLEM / TYPE_MISMATCH（status LV_OK）；
  - 缺失常量（`CONST(decl)` 且 `decl >= decl_count`）→ MISSING_COVERAGE（保留 PROBLEM 吸收语义：与坏证明混合时仍 PROBLEM）；
  - 预算/深度先耗尽时优先报告预算原因（BUDGET_EXHAUSTED/DEPTH_EXCEEDED）。
- **CUT_LEVEL 映射**：非 Ind 模型沿用 M1（UNDECIDABLE/UNDECIDABLE）；含 IND 的模型把 CIC 的 `CUT_LEVEL`（归纳宇宙不可推断）映射为 UNDECIDABLE/MISSING_COVERAGE（覆盖缺口），不折叠为 PROBLEM/LEGAL。
- **证据**：`evidence.kind=LV_EVIDENCE_CIC`、`version=2`（`LVMPS_CIC_EVIDENCE_VERSION`）、`data=request view 字节`、`len=view.len`、`digest=FNV-1a64(view)`；无 CIC 句柄/指针。失败/池拒绝不产生伪造证据（NONE）。

### 7.2 配置/版本身份（`lv_cic_config_info`）

- 常量：`LVMPS_CIC_ADAPTER_VERSION=1`、`LVMPS_CIC_MODEL_CODEC_VERSION=1`、`LVMPS_CIC_MODEL_ENCODING_VERSION=1`、`LVMPS_CIC_MODEL_SCHEMA_VERSION=1`、`LVMPS_CIC_CACHE_FORMAT_V1=1`、`LVMPS_CIC_CACHE_KEY_V1=1`、`LVMPS_CIC_EVIDENCE_VERSION=2`；`decider_version=2`。
- `cic_commit_hash` = FNV-1a 64（CIC 固定 commit 字符串 `3f81a322b1881086e651fc4f9873e602d112b9a3`，CIC-001；pin 变化必须同步并改变证据/config）；`cic_config_digest` = 对有效 CIC 常量（`LZ2_MAX_STRUCT_DEPTH`、表/arena/池/theta 容量、delta/binding 上限、sizeof/布局大小、`LZ2_ARENA_MIN` 等）的规范小端编码做 FNV-1a 64；`config_digest` = 对版本/能力/边界/上限 + 上述两个 digest 的规范编码做 FNV-1a 64。三者均非零。
- 能力位 `capabilities = IND|CONSTRUCT|CASE|LETIN|FIX_TRANSLATE`；边界位 `boundaries = FIX_WELLFOUNDED|INDEXED_POSITIVITY|NESTED_POSITIVITY`；`max_limits={16384,256,128}`。

### 7.3 判定池（`lv_cic_pool`）

- 配置（`lv_cic_runtime_config.pool`）：`instances` 1..8（默认 1）、`queue_max` 0..64（默认 8；0=不排队）、`limits` 零字段取默认（term 1536/pool 16/theta 64；范围 64..16384 / 2..256 / 4..128）、`flags/reserved` 必须 0。`configure` 仅在运行时创建后、首次判定前调用一次；再次调用或判定后调用 → `LV_E_NOT_READY/NOT_READY/`detail `"cic.configure_order"`（失败校验不消耗该次机会）。
- Worker：每个实例独立 `lv_cic_decider` + 自有 workspace（`posix_memalign` 16B 对齐，控制面分配；判定路径无分配/无 CIC 句柄跨线程）。创建时运行固定正/负样本自检（LEGAL + PROBLEM）；之后每 `LVCIC_DRIFT_INTERVAL=64` 次判定前再自检（drift check），并核对 config digest。自检失败 → 隔离（`quarantined`，不再接新请求、不产出判定）；无健康实例 → `LV_E_UNJUDGED/CHECKER_UNAVAILABLE/detail "cic.pool_unavailable"`、verdict UNDECIDABLE。`replaced` 预留（M2 不自动重建被隔离实例）。
- 队列：请求独占一个空闲健康 worker；无空闲且等待数已达 `queue_max` → `LV_E_POOL_FULL/CAPACITY/detail "cic.pool_full"`、verdict UNDECIDABLE；否则等待（`queue_peak` 记录峰值）。均失败关闭且不改写已有判定。
- 统计（`lv_cic_pool_stats`）：`instance_count/busy/waiting/queue_depth/queue_peak/queue_max/queue_rejected/drift_checks/drift_failures/self_checks/decisions/completed/failed/quarantined/replaced`。`decisions` = 运行时处理的判定调用总数（含缓存命中与拒绝），`completed` = status==LV_OK（含缓存命中），`failed` = 返回错误状态（含池满/不可用）。

### 7.4 判定缓存（`lv_cic_cache`）

- 默认关闭（`cache.enabled=0`）；启用时 `capacity` 1..64。控制面预分配条目与模型字节存储；判定路径无分配；LRU 淘汰。
- 键（`LVMPS_CIC_CACHE_KEY_V1`）：模型 FNV + **规范字节逐字节比较**、model format/encoding/schema、view_codec、facts_codec + facts hash、完整预算（steps/bytes/depth）、judge_kind、evidence_version、cache_format、key_version、config_digest、cic_config_digest。**绑定/view_epoch 不在 CIC 缓存键**：类型侧编译视图与重验负责绑定/根/view_epoch/gate 核验；CIC 命中只复用同键证据，不替代类型/检查绑定或视图核验。
- 语义：仅 `status==LV_OK` 的判定入缓存；UNDECIDABLE/INC 只在确切预算键下缓存，不作为永久不可判定；不同预算/配置/模型/事实即 miss 并重算；同模型不同 key 计入 `stale_rejects`；同 hash 不同字节（碰撞/腐坏）计入 `verify_failures` 且不作为命中；命中重建 `lv_verdict`（证据 data 指向本次请求 view，digest/len/version 与重算一致；`steps_used` 不增加）。
- 失效（`invalidate_cache`，filter`{struct_size,scope,model_hash,key_digest,config_digest,flags,reserved}`）：`ALL` 清空；`BY_MODEL_HASH` 清该模型 hash 的全部条目（含不同预算）；`BY_KEY_DIGEST` 清该键摘要条目；`BY_CONFIG`：`config_digest` 为 0 或当前值 → 清空全部，否则清与给定值不同的条目。结果 `matched/invalidated/remaining/config_digest`；坏 filter → `LV_E_INTERNAL/detail "cic.args"`；失效不改变已返回判定，只使后续请求重算。
- 统计（`lv_cic_cache_stats`）：`capacity/entries/hits/misses/stores/evictions/invalidations/stale_rejects/verify_failures/inc_entries/last_key_digest`；`inc_entries` 为当前缓存中 UNDECIDABLE 条目数。
- 持久缓存/恢复/跨进程校验属 M6b（M2 仅内存派生缓存）；CIC 配置/decider 变化改变 evidence/config digest，旧条目不可能命中，类型侧重验 evidence 三元组。

### 7.5 ops 观察面与错误口径

- `lvmps_decider_cic_ops_v1()`（可选导出）：`api_version=LVMPS_CIC_API_VERSION`、`struct_size`、`ctx`、`get_config_info/configure/get_pool_stats/get_cache_stats/invalidate_cache`。`configure` 校验：NULL/struct_size/flags/reserved → `LV_E_INTERNAL/detail "cic.args"`；api_version 不符 → `LV_E_TYPE_MISMATCH/ABI_INCOMPATIBLE/detail "cic.args"`；范围越界 → `LV_E_TYPE_MISMATCH/MISSING_COVERAGE/detail "cic.config"`；判定后/重复 configure → `LV_E_NOT_READY/NOT_READY/detail "cic.configure_order"`。
- 判定映射（M2 与 M1 一致处）：`LV_E_POOL_FULL/CAPACITY/"cic.pool_full"`、`LV_E_UNJUDGED/CHECKER_UNAVAILABLE/"cic.pool_unavailable"` 均 verdict UNDECIDABLE；负正性等安装期畸形模型为 PROBLEM/status LV_OK；边界为 UNDECIDABLE/status LV_OK/MISSING_COVERAGE + token。
- 诊断 detail 稳定 token：`"cic.args"`、`"cic.config"`、`"cic.configure_order"`、`"cic.pool_full"`、`"cic.pool_unavailable"`、`"cic.fix_wellfounded"`、`"cic.indexed_positivity"`、`"cic.nested_positivity"`（`LVMPS_CIC_DETAIL_*`）。

### 7.6 能力边界与 CIC-001 更新

- 已用 CIC 能力：`lz2_ind_begin/set_tables`、`lz2_ind_wellformed`、`lz2_check_positivity_backfilled`、`lz2_construct`、`lz2_app`、`lz2_case`、`lz2_fix`、`lz2_kernel_check/infer`；仍不使用 resolver / `lz2_obj_bind_const`（Const 头归纳/消去不在 M2 覆盖内，登记为未覆盖；内联 Ind 形式已足够表达 Nat 等基本归纳）。
- 外部 CIC 头（`3f81a32`）的 `lz2_check_positivity` 已放宽部分 indexed 正性（索引不含自引用时可通过）；按冻结契约，适配层仍把所有 indexed 归为登记边界 `cic.indexed_positivity`，避免在索引依赖未完整建模时过度声称；如所有者确认并更新契约，可改为按 positivity 结果判定。
- Fix 仍无 WellFounded 环境；递归 Ind 的 `infer(Ind)` 仍为 INC/CUT_LEVEL（因此只对 Ind 声明走 wellformed+positivity，不运行 `infer(Ind)`）。
- 其它 CIC 需求（POSIX 测试宏、版本宏/config digest、许可/NOTICE、depth 运行时预算、稳定诊断、term codec/hash）仍由 CIC-001 跟踪；本轮未改 `external/`、未运行 CIC 自带测试套件。

## 6. 构建与测试

- 仓库集成（L0/m0-contract）：`make BUILD=/var/tmp/<dir> v111-test`；CIC 20 源由独立 CIC flags 编入 `$(BUILD)/v111/libcic.a`；`src/v111/cic/*.c` 自动进 v111 库（C17 flags + CIC 头路径）；测试以 whole-archive 链接 `liblvmps_v111.a + libcic.a` 并 `-rdynamic`（供初材 `.so` 解析宿主符号）。
- 初材插件：`make BUILD=<dir> v111-plugins` 将 `src/v111/plugins/initial/kplug_*.c` 编为 `$(BUILD)/v111/kplug/kplug_*.so`（`-fPIC -shared`，不链接两库；`src/v111/plugins/**` 从 V111_SRC 排除）；`LVMPS_V111_KPLUG_DIR` 指向该目录。
- 独立复跑（不依赖 Makefile/libcic.a，复制 CIC 到 /var/tmp 构建）：
  ```sh
  bash tests/v111/unit/cic_independent_run.sh
  ```
  脚本把 `external/level-cic-kernel/src` 只读复制到 `/var/tmp/lv-mps-cic-independent/cic-src`，以 C11 编译 20 个 CIC 源、C17 编译适配层与所需固定点对象，编译并运行全部 `cic_*_test.c` / `neg_cic_*.c` / `adv_cic_*.c`；负例按 `LVMPS-NEG-RESULT` 协议精确核对退出码与具名原因；空套件/超时/信号不算通过。
- 测试清单（M2，独立脚本 29 项）：unit 7（M1 4：模型编解码/哈希、workspace/翻译、decider/judge、插件；M2 3：`cic_m2_inductive_test` 归纳/消去/边界、`cic_m2_runtime_test` 池/缓存/configure/失效、`cic_m2_plugin_ops_test` 插件 ops/版本分离）；negative 16（M1 13 + M2 3：Fix 边界、indexed 边界、负正性）；adversarial 6（M1 3 + M2 3：边界/变异/缓存永不伪造 LEGAL、缓存隔离与并发、池满/排队/不可用失败关闭）。
- 证据与限制见 `audit/implementation/v111-m1-cic-report.md`、`audit/implementation/v111-m2-cic-report.md`；测试通过不等于 MPS-41–44 整项通过；独立验证另见 `audit/verification/v111/M1/` 与 `audit/verification/v111/M2/`。

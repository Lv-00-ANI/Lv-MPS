# v1.11 CIC 集成审计与架构方案（task-5 / T2）

| 项 | 内容 |
|---|---|
| 状态 | **审计与架构方案（待 lead 汇总；本阶段不改源码、不提交、不推送）** |
| 任务 | task-5（T2 CIC 集成审计） |
| 审计对象 | lv-MPS 生效设计 D13 v1.11；`external/level-cic-kernel` @ `3f81a32`（2026-12-10，工作树干净） |
| 写区 | 仅 `audit/implementation/v111-cic-plan.md` |
| 环境 | WSL2 Ubuntu，Linux 6.18.33.2-microsoft-standard-WSL2 x86_64；GCC 11.4.0；Python 3.10.12；GNU Make 4.3；12 核 |
| 证据口径 | 本报告只记录本次实际执行的只读审计与 `/var/tmp` 独立构建/探针；**不构成 MPS-01–54 的通过证据**，不宣称实现完成或生产可用。 |

## 0. 结论摘要

1. **CIC 可以作为 lv-MPS 类型/约束模型的数学可靠性判定内核嵌入，但只能放在控制面**（类型注册、装配、交接、恢复、缓存重建、离线证明检查），**不能放进热路径，也不能代替检查插件或约束执行**。这与 D13 §5.4、§6.3、§17.2、§18.1、P-006/P-007/P-011 一致。
2. **推荐形态**：外部 CIC 仓库保持用户维护、**不修改**；lv-MPS 自建 CIC 前端/适配层（属于 lv-MPS，可重写），将 CIC 作为**内核材料/内核判定插件**（实现固定点“判定器”接口）接入；CIC 的 commit、编译配置、构建产物 digest 进入程序映像与类型缓存键。固定点是**判定器接口与语义契约**，不是把 CIC 源码搬进 lv-MPS 固定点。若首版尚无插件装载器，可先静态链接进引导映像，但边界/ABI/版本记录必须先定。
3. **CIC 不是运行时检查器**：它不检查对象/任务是否满足类型要求、不执行约束、不做处置、不证明行为正确；运行时由半内核检查插件作类型层三态判断，约束由内核边界机制独立执行。CIC 也不自动判定算术/范围包含等命题——它检查“模型良构/证明项是否通过”，未提供证明项的义务只能登记为未建模或交给受信检查插件。
4. **Linux/WSL 构建可行性：生产源可构建，测试套件当前不能可靠全绿。** 生产 20 个 `.c` 在 `-std=c11 -O2 -pedantic -Wall -Wextra` 下 0 警告；测试 132 个 `.c`（131 判据 + 1 探针）中，`test_obj_locate_scale_class.c` 在严格 `-std=c11` 的 glibc 下因 `clock_gettime/CLOCK_MONOTONIC` 未声明而**编译失败**；加 `-D_POSIX_C_SOURCE=200809L` 后可编译，但其“违规样例”计时断言在 10 并发负载下出现 11–14/14 波动，隔离顺序运行 3 次均 14/14。这是**测试基础设施问题**，不是内核判定错误，但会阻塞“Linux `make` 全绿”的证据口径。
5. **许可证**：Apache-2.0（含专利授权）；工作树无 `NOTICE` 文件；`docs/05-history.md` 的 Q1/Q2 仍把许可证/版权归属列为待确认；lv-MPS 自身 README 标注“许可待定”。嵌入/发布前需所有者确认版权与 NOTICE/第三方声明。
6. **文档与代码存在明显漂移**：README 称 131/131，`docs/00` 称 125 判据/19,858 行，`docs/04` 称 128；实际 132 个测试文件、19,206 行 `.c`。`docs/04` 的 `kind_pin`/槽容量问题在源码中已修；`term.h` 的“阶段 E 未实现”注释已过期；`kernel_flow.h` 与 `.c` 对 `conv` 的 `spent` 口径不一致。审计以源码与实际运行为准，并建议 CIC 所有者同步文档。
7. **CIC 侧建议优先处理**（详见 §8）：Linux 测试可移植性与计时稳定性；API/ABI/配置摘要的版本契约；术语规范化序列化/内容哈希或明确由适配层自建；线程/池共享契约；`Fix`/带索引归纳/`lz2_obj_save` 等能力边界；许可证/NOTICE 与构建 CI。

---

## 1. 审计范围、对象与证据

### 1.1 对象清单

- `external/level-cic-kernel/`：用户维护的独立仓库（remote `https://github.com/Lv-00-ANI/level-cic-kernel.git`，HEAD `3f81a322b1881086e651fc4f9873e602d112b9a3`）。`external/` 在 lv-MPS 根仓库 `.gitignore` 中；lv-MPS 的 `git status` 不跟踪它。
- 源码：`src/` 20 个 `.c`（19,206 行）+ 24 个 `.h`（4,889 行）；`tests/` 132 个 `.c`（131 判据 + `probe_constants_cfg.c`）；`tools/run_all_c.py`；`Makefile`；`README.md`；`LICENSE`；`docs/00–06`。
- CIC 工作树内的 `build/` 有约 57.2 MB 的 Windows `.exe` 与 bench 产物（`.gitignore` 忽略 `build/`、`*.exe`）；不属于源码交付，不应进入 lv-MPS 构建/提交。

### 1.2 本次实跑命令与结果

在 `/var/tmp` 独立目录复制 `src/tests/tools/Makefile` 后构建；**未写入 `external/`**，未修改 CIC 源码。核心命令如下（WSL Ubuntu）：

~~~sh
# 生产源严格编译（不带测试宏）
cd /var/tmp/cic-audit
gcc -std=c11 -O2 -pedantic -Wall -Wextra -Isrc -c src/*.c
# → 20 个 .o，0 警告；未定义 LZ2_TEST_BUILD
~~~

测试运行器的固定参数（来自 `tools/run_all_c.py`）：

~~~text
gcc -std=c11 -O2 -pedantic -Wall -Wextra -Isrc -Itests -DLZ2_TEST_BUILD \
    -o build/<test> tests/<test>.c src/*.c
~~~

- 用**与官方运行器相同的参数**、在 `/var/tmp/cic-audit-par` 以 10 并发跑完整 132 个测试文件：**131 个通过，1 个编译失败**。
  - 失败：`test_obj_locate_scale_class.c` —— `clock_gettime(CLOCK_MONOTONIC, ...)` 隐式声明；`-std=c11` 下 glibc 未暴露 POSIX 声明。
  - 加 `-D_POSIX_C_SOURCE=200809L` 后该文件可编译；在 10 并发负载下它出现 `PASS 12/14`（违规样例计时对照失败）；隔离顺序运行 3 次均 `PASS 14/14`。说明该判据的“违规样例”依赖计时阈值，易受并行负载影响。
- 官方 `make` 只是 `python3 tools/run_all_c.py` 的包装；脚本逐测试串行编译（本机约 20 s/测试），本次未等待串行全程完成；完整结果取自上述同参数并发运行与定向复现。
- 嵌入探针（`/var/tmp/cic-audit/embed_probe.c`，直接链接 20 个源）：
  - `arena_init=0`、`kernel_init=0`、`lz2_kernel_sizeof()=320`（本构建；使用时应调用函数而非写死）；
  - `check(Sort0:Sort1)` → `kind=1 (YES)`，`spent=7`；`check(Sort0:Sort0)` → `kind=0 (NO)`；
  - `fuel.red=0` 时 `check` → `kind=2 (INC), cut=1 (CUT_FUEL)`；
  - `infer(Pi Prop Prop)` → `YES`；
  - 注册 13 个默认 kind 后，`lz2_obj_declare(..., cid=4, ...)` 返回 `17 (LZ_E_BAD_REF)`；改用 `cid=100` 返回 `0`、`handle=14` → **默认 kind 记录占用 cid 1..13**，适配层必须避开；
  - 通过对象池+`lz2_obj_kernel_init` 声明透明常量后，`check(Const100:Sort1)`、`conv(Const100,Sort0)`、`infer(Const100)` 均为 `YES`；`conv(Const100,Sort0)` 的 `spent=0`（见 §2.4/§2.7）；
  - 调用后 `delta_depth=0`、`theta_depth=0`（每次顶层调用清 Δ 的契约）。

### 1.3 证据边界

- 本次未对 CIC 做形式化证明，未验证其数学可靠性本身；只验证接口、构建、测试现状与嵌入可行性。
- 未在 lv-MPS 上实现/运行任何集成代码；本报告是架构与验证规划，不构成 MPS-41–44 通过证据。
- CIC 测试通过只说明其自述判据在当前环境通过；CIC 自己也声明“不保证行为正确、不保证一致性元定理”，详见 §4。
- 版本/提交可复现性以 `external/level-cic-kernel` 的 `3f81a32` 为准；后续 CIC 更新须重新审计并更新程序映像/缓存键。

---

## 2. CIC 内核接口与调用约定

### 2.1 模块分层与入口

`docs/01-architecture.md`（与源码 include 实测一致）分层：

| 层 | 模块 | 说明 |
|---|---|---|
| 门面 | `kernel_flow.c`、`obj_flow.c`、`env_adapter.c` | 总流程/对象组合根/对象环境适配 |
| 对象与外围 | `obj.c`、`sig.c`、`name_eval.c`、`testif.c`、`argcheck.c`、`test_expect.c` | 对象池、构造子签名、名字求值（测试）、测试支撑 |
| 判定与归约 | `conv.c`、`infer.c`、`whnf.c`、`posjudge.c`、`pos.c`、`level.c`、`theta.c` | 转换、类型推断、弱头归约、严格正性、层级、局部上下文 |
| 表示与工具 | `term.c`、`subst.c`、`rewrite.c`、`stackcap.h` | 项/arena/错误码、代换、唯一遍历、栈容量 |

关键结构分野（结构性保证，不是口头约定）：

- `obj.h` 不包含任何判定层头（`conv.h`/`infer.h`/`whnf.h`）；对象层只给判定层提供常量，判定层不能反向触达对象层。
- `conv` 与 `infer` 的循环由 `lz2_conv_hooks` 回调打断；`whnf` 通过 `lz2_env` 回调获得常量。
- 生产代码无文件级可变状态；测试专用模块（`testif.c`、`name_eval.c`、`test_expect.c`）与 `#ifdef LZ2_DBG_NAME` 下的诊断计数器除外。
- 没有全局分配器、文件 I/O、OS 接口、线程模型、默认配置、命令行、错误恢复策略；这些由调用者提供。
- **多实例**：一个进程内可有多个独立 arena/pool/kernel；实例之间不共享状态。但**单个实例不是线程安全的**（见 §2.8）。

推荐调用路径（适配层按用途选择）：

~~~text
模型检查（推荐主路径）:
  lz2_arena_init
    → 构造项（lz2_sort/var/const/pi/lam/app/ind/construct/case/fix/letin）
    → [可选] 对象池：lz2_obj_pool_sizeof / lz2_obj_pool_bytes → pool_init
                  → lz2_obj_kind_register_defaults → lz2_obj_declare（常量）
    → [可选] lz2_obj_kernel_init（组合 pool + arena gen + kernel）
    → lz2_kernel_placement_new + lz2_kernel_init（th_buf/th_types/th_names/th_cap）
    → lz2_kernel_set_fuel → lz2_kernel_check / lz2_kernel_infer / lz2_kernel_conv
    → 读取 lz2_verdict 与 lz2_kernel_fuel_spent

声明/归纳/证明检查（需要更低层入口时）:
  lz2_check_inductive_sig / lz2_declare_inductive(_c) / lz2_check_positivity(_c/_backfilled)
  lz2_obj_bind_const + lz2_infer_r(resolver) 或直接使用 Ind 节点构造 Case
  lz2_check_fuel / lz2_check / lz2_infer / lz2_conv（自备 hooks/theta/delta）
~~~

注意：`lz2_kernel_*` 门面**不暴露** `lz2_resolver`（Const→Ind）、不暴露 Θ 的 push/pop，也不允许调用者传入 `lz2_conv_hooks`。若模型使用 `Const(cid)` 自引用的归纳类型（CIC 当前唯一能表达递归归纳的路径），`Case` 的推断需要 `lz2_infer_r` 的 resolver，或由适配层构造显式 `Ind` 节点；仅靠 `lz2_kernel_check` 可能得到 `CUT_LOOKUP`/`BAD_REF`。详见 §2.8、§8。

### 2.2 Arena（项存储）

- 项是 32 位 **1-based** 句柄（0 = 无效）；`struct lz2_tnode` 为 16 字节（tag/flags/free_min/a/b/c）；不可变：构造器只写一次，归约分配新节点，不修改已有节点。
- `lz2_arena_init(a, buf, cap, term_cap)`：调用者提供缓冲区；arena **不增长**；容量不够返回 `LZ_E_ARENA_FULL`。
- 最小缓冲区：`LZ2_ARENA_MIN(term_cap) = sizeof(lz2_tnode)*term_cap + LZ2_TABLE_BYTES_FOR(term_cap) + 64`；表区为 `8 * clamp(term_cap, 64, 65536)` 字节（`LZ2_TABLE_ARENA_CAP=65536`）。不要手算，直接使用宏/运行时 API。
- 数组构造子（`Ind` 的 params/indices/ctors、`Construct` 的 args、`Case` 的 branches、`Fix` 的 5 个 refs）通过 arena side table 存储；表句柄 1-based；**必须先建表→填表→建节点**（表元须严格先于表头）；构造失败时 `lz2_table_discard` 只重置视图，不回收表区。
- `lz2_arena_gen`/`lz2_arena_alive`：arena 有实例代际；重 init 会递增 gen。对象层声明会记录 arena 地址+gen；适配器/环境适配器据此拒绝旧代句柄（见 §2.5）。
- `lz2_arena_rewind` 只允许回退“从未发布给调用者的节点/表元”；不要手工改 `a->nterms`。`lz2_ind_begin/set_tables/abort` 支持自引用归纳的两阶段构造。
- `lz2_arena` 结构体字段在 `term.h` 公开，但**不要依赖内部字段做业务**；只通过公开函数/宏操作。调试时 `a->terms` 可达，但稳定性不在契约内。

### 2.3 Pool（对象层）

- 对象池控制块不透明（`lz2_obj_pool`）；调用者提供控制块缓冲（8 字节对齐，`lz2_obj_pool_sizeof()` 字节）与槽区缓冲（8 字节对齐、不与控制块重叠、`lz2_obj_pool_bytes(cap)` 字节）。
- 句柄 32 位：8 位 generation + 24 位 slot index（1-based；0 = 无句柄）；回收槽时 generation+1；每槽复用 `LZ2_OBJ_REUSE_PER_SLOT=256` 次后永久退役；总周转上限 ≈ cap×256。
- **容量实际上限 1,048,576**：`obj_idx_cap(cap)` 的开放寻址要求索引槽数 ≥ 2×cap，而索引表上限为 2^21；`cap` 落在 (2^20, 2^24] 会返回 `LZ_E_ARENA_FULL`（不是 INTERNAL）。不要按 16M 规划。
- 对象类别：`META`（type_id=16）、`BIND`(17)、`DECL`(18)、`KIND`(19)；普通对象 type_id ≥ 16；cid 是 API 层的稳定键（`find`/`undeclare`/`next`），但**默认 kind 记录占用 cid 1..13**（本次探针确认 cid=4 冲突）。
- `lz2_obj_kind_register_defaults` 注册 13 个 kind 记录（`lz2_obj_kind_default_count()=13`）；`lz2_obj_declare` 声明常量时记录 type/body/transparent/height，并绑定 arena 地址+gen（`lz2_obj_decl_origin`）。
- `lz2_obj_env_ctx` / `lz2_env_from_obj`：将对象池的声明转为 `lz2_env` 四回调；`lz2_env_obj_ctx_init` 从 arena 取 gen。arena 重 init 后旧 ctx 的查询返回 `MISSING`（→ 判定层 `BAD_REF`），不会用旧句柄误判。**池可比 arena 活得久，但声明的 term payload 必须与当前 arena 代际一致**；适配层必须显式管理生命周期。
- **序列化限制**：`lz2_obj_save/load` 只承载对象表（term 以调用者提供的 term ID 映射）；`obj_save` 一旦遇到活 `KIND` 对象就返回 `LZ_E_BAD_REF`（`obj.h` 明示）。因此**不能把对象池 save/load 当作 lv-MPS 类型快照方案**，尤其注册默认 kind 后。`load` 失败会清空池身份；`refcount` 不随流传输；epoch 只是信息不是门禁。
- `lz2_obj_invariant`/`survey` 可用于诊断；`lz2_obj_open/close` 管理 handle_count；`unref` 在 refcount=1 且 kind_pin>0 时返回 `LZ_E_OM_KIND_CONSTRAINT`（防止删除仍被 kind 引用的声明）。

### 2.4 Budget（步数与深度）

- `lz2_fuel { uint32_t red; uint32_t depth; }`；默认 `red=100000`、`depth=LZ2_MAX_STRUCT_DEPTH`（当前 128）。
- **两步数/深度语义**：
  - `red` 是归约/判定步数预算；耗尽 → `INC/CUT_FUEL`（可尝试更大 `red` 重试，但有界）。
  - `LZ2_MAX_STRUCT_DEPTH=128` 是编译期结构/递归上限；`infer`/`conv` 用自身 depth 计数对照该常量，**不读取 `fuel.depth`**；`whnf` 读取 `fuel.depth` 作为递减预算。因此 `CUT_DEPTH` 不能靠“加大 fuel 重试”消除；需改编译期常量（并重新审计/重新构建），或缩小模型。
  - `lz2_fuel` 在调用链上**严格不增**；`lz2_kernel_set_fuel` 设置“下一次调用初值”，入口不写回初值；`lz2_kernel_fuel_spent` 报 `infer`/`check` 的消耗；`conv` 的消耗口径见下。
- **预算记账缺口**：`lz2_kernel_conv` 将 `hooks.fuel` 指向局部副本，结构性比较路径不写回；本次探针 `conv(Const100,Sort0)` 的 `spent=0`，而 R-PI 路径会扣减 `hooks->fuel`。`kernel_flow.h` 仍写“conv 不能报”，`kernel_flow.c` 的 D2 注释又暗示已修，二者口径不一致。**适配层不得依赖 `conv` 的 `spent` 做资源核算**；应以实际传入的 fuel 与 verdict 的 cut 为准，并按更保守的预算计账。
- 预算必须显式设置并记录；不要把默认值当成“无限”。`LZ2_CUT_UNKNOWN` 出现即为未分类缺陷，必须失败关闭并记故障事实。

### 2.5 Hooks / 环境 / 回调

- `lz2_env`（`whnf.h`）四回调：
  - `get_type(ctx,obj,out)`：常量类型；未声明返回 `LZ2_LOOKUP_MISSING`；
  - `get_body(ctx,obj,out)`：返回 `LZ2_LOOKUP_OK` / `NO_BODY`（不透明/公理/仅有签名）/ `MISSING`（引用损坏）；
  - `is_transparent(ctx,obj)`：**必须是对象的纯函数**（同参数同答案）；
  - `get_height(ctx,obj)`：当前归约不读取，保留。
- 对象层适配器（`env_adapter.h`）：`lz2_env_obj_ctx` 保存 `magic`、`pool`、`arena`、`gen`；`lz2_env_obj_ctx_init` 从 arena 取 gen；`lz2_env_from_obj` 生成 env。`lz2_obj_kernel_init`（`obj_flow.h`）是池 + arena + kernel 的组合根；`lz2_obj_kernel` 必须比 `lz2_kernel` 活得久，pool 比两者都活得久。
- `lz2_conv_hooks`（`conv.h`）：`type_of`、`is_prop` 用于证明无关性（R-PI）；`fuel` 共享预算；`binders_entered` 仅观测。**缺 hook 只会让转换更窄（不会产生假 YES），但“更窄”不等于“更严格/更少消耗”**；`lz2_kernel_conv` 传 NULL hook，因此是**纯结构比较**；要 R-PI 必须走 `lz2_check`/`lz2_infer`（内部装配 hooks）或自备正确 hooks 调用 `lz2_conv`。
- `lz2_resolver`（`infer.h`）：`lz2_infer_r` 的可选回调，把 `Const(cid)` 解析为 `Ind` 句柄，供 `Case` 规则使用；`lz2_kernel_*` 不暴露它。若模型使用 Const 自引用归纳，适配层需直接调用 `lz2_infer_r`/`lz2_check_*` 并在自己的 resolver 中查 `lz2_obj_resolve_const` 或自己的映射。
- 回调纪律：无全局状态、可重入、纯读、不可在回调内重入 CIC 或修改 lv-MPS 授权/存储状态；回调运行期间的数据由调用者保证生命周期（见 `infer.h` 的 env 拷贝说明）。不要在回调中持锁/阻塞/分配；`lz2_env` 的 `is_transparent` 改变会破坏归约顺序假设。
- 每次判定独立：Δ（已展开常量集）由调用者提供，`infer` 内部复制一份；`lz2_kernel_*` 每次调用前后清 Δ；**Δ 不跨判定**。`whnf_cache` 只在一次判定内有效，键 `(term, allow_delta, delta_n)`；改变 Δ 内容必须清空缓存；不得跨 arena reset/env 变化复用。

### 2.6 三值判定与错误

- `lz2_verdict { uint8_t kind; uint8_t has_err; lz2_cut cut; lz2_err err; lz2_term at; }`；`kind`: `LZ2_V_NO=0`、`LZ2_V_YES=1`、`LZ2_V_INC=2`。
- **`lz2_v_err(err, at)` 返回 `kind=INC`、`has_err=1`**，并按错误码映射 `cut`（`ARENA_FULL/ALIGN→RESOURCE`、`DEPTH_EXCEEDED→DEPTH`、`BAD_REF/BAD_DEBRUIJN/OBJ_NOT_FOUND→LOOKUP`、`STUCK→LEVEL`、其余→UNKNOWN，见 `term.c` 注释）。因此**“INC + has_err”不等于“预算耗尽”**：`lz2_infer` 对不合法项也返回 `INC` 带具名错误（`infer.h`：“INC with a named error: the term is not well typed”）。折叠前必须先看 `has_err`/`err`。
- `cut` 取值：`NONE/FUEL/DEPTH/LEVEL/LOOKUP/RESOURCE/UNKNOWN`；`LZ2_CUT_UNKNOWN` 是缺陷标记，不应作为合法未判定理由。
- 否定证据的纪律：
  - `lz2_conv`/`lz2_check` 返回 NO 是“确定不可转换/不匹配”；`lz2_conv_rpi` 的 NO 只是“规则不适用/未证明”，**不能**当不等；不要直接暴露/使用 `lz2_conv_rpi` 作为否定证据。
  - `lz2_struct_eq` 在预算内比不完也返回 0；需要区分“不等/没比完”时必须用 `lz2_struct_eq_decided`（`*decided`），并配合 `lz2_struct_size_bounded`；`lz2_struct_eq_slow` 仅测试构建。
  - `lz2_conv_tristate` 返回 1/0/-1（0 才是确定不等）；为保持诊断与证据，适配层优先返回完整 `lz2_verdict` 而不是只取 tristate。
- 错误码闭集：`lz2_err`（`term.h`）含 `LZ_E_ARENA_FULL/ALIGN`、`BAD_REF`、`BAD_DEBRUIJN`、`STUCK`、`OBJ_*`、`OM_*`、`NOT_INITED/ALREADY_INITED/REENTRANT`、`MOD_CONFLICT`、`REPORT_AGGREGATED`、`INTERNAL`；`lz2_err_name` 全量覆盖。`LZ_E_BAD_REF` 同时表示“句柄无效”和“句柄不是该构造子”（`lz2_try_*`），适配层若需区分应依赖诊断上下文，不要自造码。
- 11 个构造子：`Sort/Var/Const/Pi/Lam/App/Ind/Construct/Case/Fix/LetIn`；归约 β/δ/ζ/ι/fix；conv 中实现 η 收缩（`lz2_eta_contract`）与 R-PI（经 hooks）；无 `Cast`/`Proj`/`Meta`（由上层/编码处理）。

### 2.7 句柄翻译与边界（关键）

CIC 有三类局部句柄：`lz2_term`（arena 局部，1-based）、表句柄（arena 局部，1-based）、`lz2_handle`（pool 局部，1-based，含 gen+idx）；另有 `cid`（对象层稳定键，非句柄）。共同纪律：

1. **数值相同不表示跨 arena/pool 相同对象**：两个新 arena 的第一个 `Sort` 都是同一个数值；同一数值在各自 arena 是不同的项。句柄只在签发它的 arena/pool 内有效；跨 arena 传句柄是调用者错误，内核无法检测（README 明示）。
2. **适配层必须翻译**：在边界处把 lv-MPS 的类型/资源/模型引用翻译为本地 arena 的项/对象；跨 arena 需要**重建项**或使用自己的规范表示；不能把 `lz2_term`/`lz2_handle`/指针写入 lv-MPS 持久化/缓存/跨域消息。
3. **对象层稳定键是 `cid`**（+ 类型身份/版本），但默认 kind 占用 1..13；常量 cid 应从约定的非保留区分配。对象池句柄只在池内有效；pool 生命周期可长于 arena，但声明 payload 的 term 必须与 arena 代际匹配（env adapter 用 arena 地址+gen 检查）。
4. **arena 代际**：`lz2_arena_init` 重初始化会 bump gen；适配层若复用同一 buffer 重建 arena，旧 env ctx/旧 term 句柄全部失效；必须新建 ctx/kernel 或重新初始化，并让旧缓存/旧映射失效。
5. **不持久化句柄**：没有 term 序列化/哈希/跨 arena 导入导出；对象层 `lz2_obj_save/load` 需要调用者映射 term ID，且带 kind 时不可保存。lv-MPS 的 `content_hash`/类型快照必须基于**规范模型字节**，由适配层自己实现/校验（见 §4、§6、§8）。
6. **跨进程**：`lv_handle` 是 lv-MPS 的跨进程身份；CIC 句柄是进程内/实例内临时值。两者不能直接互换；跨进程传输用 lv-MPS 的持久身份 + 规范模型/内容哈希，接收端重建 CIC 实例与项。

### 2.8 判定能力边界（源码/判据现状）

- **转换/推断**：11 个构造子均有归属规则；`Fix` 的 `wf` 哨兵情形返回 `INC/CUT_LOOKUP`（未提供证明）；真实 `wf` 情形虽已检查 ①②④⑤ 字段，但 `lz2_inf_fix` 对 `wf` 的检查仍以 `INC/CUT_LOOKUP` 结束（没有 `WellFounded` 环境）。因此**当前 `Fix` 不能被接受为 YES**；`WellFounded`/良基递归类型尚未完整支持。
- **归纳类型/严格正性**：`lz2_check_positivity` 对带 indices 的归纳类型返回 `UNKNOWN`（拒绝）；嵌套正性偏保守（放弃参数一致性检查，`List T` 注释称被接纳、但仅正性在参数位置的嵌套可能被拒绝）；`lz2_declare_inductive` 的变量约定不能表达递归构造子，递归声明须走 `Const(cid)` 约定（`lz2_declare_inductive_c` + `lz2_obj_bind_const` + resolver）。正性检查是保守的，**不是一致性证明**。
- **宇宙层级**：只有具体层级（Prop=0，Type n=n+1）；无层级多态、无 `imax`、无累积性（Sort 层级比较是精确等价）；`conv` 没有累积子类型。
- **η**：conv 支持；**无泛型算术/策略/证明搜索**；证明项必须由上层提供；`lz2_check(proof, proposition)` 只检查是否良类型/可转换。
- **R-PI**：`lz2_kernel_conv` 无 R-PI（结构比较）；`lz2_check`/`infer` 内部有；直接调用 `lz2_conv` 需自备 hooks 或接受更窄。
- **无完整范式**：`whnf` 只弱头归约；无 `normalize` 接口；需要范式/规范化由调用者遍历（`lz2_rewrite`/`lz2_for_each` 或自行实现，但不要复制判定规则）。
- **文档漂移**：`term.h` 多处“阶段 A/E 暂不支持”注释已落后于实现（`Ind/Construct/Case/LetIn` 已有规则）；`docs/04` 的 `kind_pin` 与池容量“未修”条目在源码中已处理；`limits.h` 仍按旧 1024 论证；README/docs 测试数不一致。集成前应以源码+实测为准，并要求 CIC 所有者同步。

---

## 3. Linux/WSL 构建可行性、依赖与许可证

### 3.1 可行性结论

- **生产源**：Linux/WSL 上可直接以 C11 编译，20 个 `.c` 严格告警 0；不依赖 OS/线程/堆分配，适合嵌入。
- **测试套件**：官方运行器在 WSL Ubuntu/GCC 11.4 上**不能直接全绿**：
  1. `test_obj_locate_scale_class.c` 在 `-std=c11` 下缺 `_POSIX_C_SOURCE`，`clock_gettime/CLOCK_MONOTONIC` 未声明 → 编译失败；
  2. 加宏后，其计时型“违规样例”在 10 并发负载下不稳定（12/14；隔离顺序 3×14/14），说明判据对时序/负载敏感。
- **建议**（交 CIC 所有者）：
  - 测试文件加 `#define _POSIX_C_SOURCE 200809L`（或运行器 CFLAGS 加 `-D_POSIX_C_SOURCE=200809L`）；这是测试可移植性修复，不改生产语义。
  - 计时型判据改用“隔离进程+校准/多次取中位/足够宽的绝对与相对阈值”，或拆分性能基准与正确性判据；不要用并行负载下的计时对照作为正确性证据。
  - 增加 Linux CI（GCC/Clang，C11，固定环境），并同步 README/`docs/00`/`docs/04` 中的测试数与结果。
- **lv-MPS 自身 Linux 验收**：按 AGENTS §8 在 WSL Ubuntu 独立构建目录执行；CIC 测试结果不能直接当作 lv-MPS 验收证据，需在 lv-MPS 的构建与测试中重跑/登记。

### 3.2 构建特性与依赖

- C11（README 写 C11，但 AGENTS 要求 C17；两者可共存，编译时按 lv-MPS 规范用 C17 或明确 C11 兼容；需验证 C17 下 0 警告/行为一致）。本次用 `-std=c11` 验证。
- 运行期依赖：仅 C 标准库（`<stddef.h> <stdint.h> <string.h> <stdio.h>` 等）；`obj.c` 无条件 `#include <stdio.h>`，`printf` 仅在 `#ifdef LZ2_DBG_NAME` 下出现（该宏还会引入一个文件级诊断计数器；生产构建不得定义）。
- 构建/测试依赖：GCC（或 Clang）、Python 3（`tools/run_all_c.py`）；`Makefile` 只是 Python 包装，无独立编译配方；Windows 可用 `python tools/run_all_c.py`。测试没有额外库依赖（除 POSIX 时钟）。
- 无动态分配、无线程、无网络、无文件 I/O（生产路径）；对象序列化的 I/O 通过调用者回调完成。
- 测试专用：`LZ2_TEST_BUILD` 开启 `lz2_theta_sizeof`/`lz2_theta_placement_new`/`lz2_struct_eq_slow`/`name_eval.c`/`testif.c` 等；**生产链接不得定义该宏**，否则可能依赖测试符号/改变行为。
- 可配置常量全部集中在 `src/config/limits.h`（`#ifndef` 可覆盖，但产品构建不带 `-D`）；`LZ2_MAX_STRUCT_DEPTH`、`LZ2_TABLE_ARENA_CAP`、`NE_MAX_*`、`LZ2_MAX_TERM_STR_CAP=2*depth` 等**会改变可达判定/内存布局/错误边界**。lv-MPS 必须把生效常量与编译选项纳入程序映像/缓存键，不能只记 commit。
- 无 SONAME/ABI 版本宏、无符号版本化；建议 lv-MPS 以**源码级/静态库级**集成并记录 digest；若做动态库，需自建 ABI 版本与符号校验。

### 3.3 许可证与合规

- `LICENSE` 为 **Apache License 2.0**；`README` 明示选择 Apache-2.0 是为了专利授权且便于嵌入；版权声明为 “Copyright (c) 2026 the level-cic-kernel authors”。
- 当前工作树**没有 `NOTICE` 文件**；`docs/05-history.md` 的 Q1/Q2 仍待确认“许可证选择/版权归属是否完全由项目所有者持有”；`docs/04` §9.1 也把 LICENSE/版权列为发布前硬阻塞（虽然后续已加入 LICENSE，但版权归属仍需确认）。
- 若 lv-MPS 分发/发布包含 CIC 源码或静态链接产物：
  - 保留 Apache-2.0 许可证文本与版权声明；如有 `NOTICE` 则随附；
  - 若修改 CIC 文件（本阶段禁止），需标明修改；lv-MPS 适配层是独立作品，建议明确边界与版权；
  - lv-MPS 自身的许可证“待定”（README）；需所有者决定整体许可与第三方声明兼容性；
  - Apache-2.0 与 GPLv2 不兼容（与 GPLv3 兼容）；若 lv-MPS 未来采用 copyleft，需先决策。
- 建议：在 lv-MPS 中增加 `THIRD-PARTY-NOTICES`/`third_party/level-cic-kernel/LICENSE`（经所有者批准），登记 CIC commit、来源 URL、版权与许可证；构建产物附带 SBOM/来源清单。

---

## 4. CIC 在 lv-MPS 中的定位：类型/约束数学可靠性判定内核

### 4.1 D13 的边界

- D13 §5.1/§5.4：类型是约束集 = **CIC 模型** + **检查插件**；CIC 负责模型自身数学可靠性（良构/一致/推导的表达），检查插件负责对象/任务/操作是否满足类型要求；CIC 不检查命题兑现/行为正确；检查插件不执行约束。
- D13 §6.3：约束执行与类型无关；内核边界机制直接执行约束并处置；检查插件只给三态判断。
- D13 §17.2：类型是基础，所有权/约束由类型派生；§18.1：判定器是固定点之一，CIC 不是业务/策略。
- D13 §5.4：在线只接纳受限构造/有界递归；更强命题走离线路径；稳态热路径不查类型注册、不跑 CIC（P-007）。
- P-011：基础类型/基础检查插件是根；用户类型/检查插件链以基础为根，无自证/互证环；候选不得自证；装配前核验绑定、无部分发布。

因此，**CIC 的职责是“模型/证明的数学检查器”，不是“运行时类型检查器/约束执行器/策略引擎”**：

| 层 | 问题 | 由谁回答 | 运行时/控制面 | 失败语义 |
|---|---|---|---|---|
| CIC 模型判定 | 模型是否良构？归纳声明是否严格正？证明项是否通过？转换是否成立？ | CIC（本报告内核） | 控制面/离线 | 不可判定/错误 → 不注册/阻断；不默认通过 |
| 检查插件判断 | 具体对象/任务/操作是否满足类型要求？ | 半内核检查插件（CIC 不参与运行时） | 边界拦截（受限） | 满足/不满足/无法判定；缺失/超预算/不可用→不通过 |
| 约束执行/处置 | 所有权/额度/期限/作用域/权限/边界是否违反？如何处理？ | 内核边界机制 + 默认/用户处置插件 | 运行路径 | 生效前阻断；越界默认终止+报告异常；处置不得放行 |

**特别澄清“约束数学可靠性”**：CIC 能检查“模型/证明项”的类型正确性，但**不会自动判定数值区间包含、位图覆盖、额度运算、路径前缀等业务/约束命题**。这些命题若要以 CIC 作为数学依据，必须由上层（或离线工具）给出：
1. 形式化命题（类型/谓词）；
2. 证明项（或明确的受信检查插件计算/公理声明）；
3. 模型范围、抽象与未建模残留登记。
CIC 只保证“给定证明项通过检查”这一层；不保证命题选择正确、模型完整、行为兑现（H1 残余）。

### 4.2 推荐嵌入形态

**推荐（架构上最干净）**：
- CIC 外部仓库保持用户维护；在 lv-MPS 构建中作为**固定版本的外部内核材料**（建议：经所有者批准后 vendored 至非 `external/` 的受控目录，或从 pin 的源码/制品构建；无论哪种，记录 commit + source digest + build flags + config digest + artifact digest）。
- lv-MPS 自建 **CIC 适配层/前端**（属于 lv-MPS，可重写）：负责规范模型编解码/哈希、CIC 项构造、arena/pool/kernel 生命周期、预算、三态映射、缓存、恢复、句柄翻译。**不把 CIC 类型暴露给 lv-MPS 公共头/插件 ABI**。
- CIC + 适配层封装为**内核材料判定插件** `lv_decider_cic`（实现固定点“判定器”接口）；用户不可替换；只随内核更新/自举路径更新；其版本/digest 进入程序映像。
- 首版若插件装载器尚未完成：先静态链接进引导映像（D13 §17.1 允许实现形态内联/静态链接/动态库/独立进程，但须满足同一可观察契约）；边界、ABI、版本和测试从第一天按插件化设计，后续切换不改语义。

**不推荐**：
- 把 CIC 放进检查插件（混淆类型层与模型判定；检查插件要求无堆/无阻塞/热路径有界，CIC 不满足且不应满足）；
- 把 CIC 放进热路径逐操作调用（D13/P-007 明确禁止；CIC 是控制面判定器）；
- 把 CIC 句柄/内部结构暴露到 lv-MPS 公共 API 或持久化格式；
- 修改 `external/` 或让 lv-MPS 适配依赖 CIC 未公开内部函数（`*_int.h`/static/结构体内部字段）。

### 4.3 与“机制内核/内核插件”的关系

- 固定点是**判定器接口与语义契约**（三态证据、模型/证明请求、版本/预算/错误信封），以及 arena、句柄表、通道、git、装载原语。
- CIC 是该固定点的**初始受信实现**，以内核材料插件形式提供；它不是机制内核源码的一部分，也不是用户可替换插件。这样既保持“判定器不可绕过/不可替换”，又允许 CIC 通过内核自举路径更新（A0–A3、旧规则检验、不自证）。
- 详见 §5。

---

## 5. 机制内核边界与内核插件清单

> 依据 D13 §18.1（固定点与供给原语）、§19.1/§19.3（内核机制/内核组件由内核授权管理）、§10.6（启动顺序与初始信任）、P-007/P-011。以下为**架构建议**，待 lead 汇总为 P-013+；不是当前实现现状。

### 5.1 机制内核（固定点 + 最小核心机制）

**不可插件化、不可撤销的固定点**：

| 固定点 | 职责 | 关键不变量/边界 |
|---|---|---|
| Arena | 作业区/内存；每次判定/操作的有界工作区；不增长、不分配 | 调用者提供缓冲；容量失败显式；不跨越边界泄漏句柄 |
| 句柄表 | 身份/代际/epoch；本地句柄、跨进程身份、资源句柄的统一底座 | 代际失效确定；跨域不借用；不得把本地句柄当跨进程身份 |
| 判定器接口 | 三态判定契约 + 证据/预算/错误信封；接受规范模型/证明请求，返回判定与证据；**不承载策略** | 三态不可折叠；失败关闭；未分类缺陷显式；实现可替换但接口/语义固定 |
| 通道/调用门 | 受治理入口；所有授权与修改必经；效果记录/故障事实的强制挂点 | 不可绕过；失败关闭；处置不豁免；调用门不因角色/来源放行 |
| git（底层） | 程序版本/提交/回滚/只增历史 | 历史只增；回滚新提交；标准 git 格式 |
| 供给原语 | C 插件装载、标准 git 访问、初始引导入口 | 不承载策略；信任锚由部署声明；不自证 |

**最小核心机制（内置于机制内核、不可被插件绕过；只提供执行/表达，不提供策略）**：

1. **启动与信任根**：固定点 + 受信初始材料装载；启动不加载未提交工作树；无部分发布；失败保留旧代/不启动半成品（§5.3/§10.6/§18.2）。
2. **统一证据/错误信封**：三态（合法/有问题/无法判定）+ 具名原因 + 预算种类 + 位置 + 版本 + 证据引用；操作标识/时序/读集；与 lv-MPS 现有 `lv_tri`/`lv_report` 思想一致，但应作为新架构统一信封，不复用旧切片的限制。
3. **调用门强制与失败关闭**：受治理效果在生效前经过门；越界/未判定/缺失不产生效果；调用门提供最小故障事实生成/记录挂点（故障事实不可被处置插件删除）。
4. **配置/程序映像元数据**：ABI/codec/type-schema/decider 版本；CIC commit/build config digest；可复现性/签名策略（发布版可复现且签名，开发版无签名）；程序映像定位。
5. **最小身份/代际/模式标记**：句柄/能力携带模式（受限/非受限）与代际；跨模式不得洗白（§6.7）；具体授权策略不在固定点。

**明确不属于机制内核**（见 §5.2）：类型注册/快照、CIC 适配/模型编解码、检查插件、默认授权策略、处置插件、协议系统、模块组、约束/所有权执行策略、效果日志/outbox/恢复存储、调度/工作线程、语言桥、诊断/验证、缓存。它们以**内核插件**或**用户插件**实现；即使首版静态链接，也必须按插件边界/ABI/版本化设计。

> 说明：D13 把“判定器”列为固定点，同时要求“内核由 C 插件组成、CIC 不改”；本建议把“判定器接口/信封”放固定点，把 CIC+适配层作为内核材料判定插件实现该接口，从而同时满足两者。若所有者裁定 CIC 源码必须直接进入固定点映像，只需把“判定插件”降为“固定点内建实现”，接口/边界/版本契约不变。

### 5.2 内核插件清单（建议）

**A. 受信初始/内核材料（用户不可替换；只随内核更新/自举路径）**

| 插件 | 职责 | 备注 |
|---|---|---|
| 元协议/装载内核插件 | 启动、装载、元协议内核部分、A0–A3/兼容检验 | 初始根；与固定点/供给原语配合 |
| 内核默认授权插件 | 默认授权模型、内核组件治理、独立授权/委托/签发约束 | 用户不可直接替换；用户可在域内绑定自己的授权插件 |
| 基础类型 + 基础检查插件 | 内存/CPU/GPU/资源/可访问范围/所有权等根类型及检查 | 基础检查满足最小 CPU/内存：预计算/有界、无堆分配/阻塞/系统调用、超预算/缺失不通过 |
| CIC 判定插件（`lv_decider_cic`） | lv-MPS CIC 适配层 + 外部 CIC；模型/证明数学可靠性检查 | 外部 CIC 固定 commit/digest；不进入热路径；用户不可替换；只走内核更新路径 |

**B. 内核 C 插件（内核管理；用户不能直接替换/接管；更新走内核/自举路径）**

| 插件 | 职责 |
|---|---|
| 类型注册与类型快照 | 类型记录、模型/检查插件绑定、模型范围/抽象/残余、内容哈希、版本、`types-snapshot/` 只追加 |
| 协议系统 | 协议定义/实例/系统；版本/解析域/组合；与类型权威协作 |
| 模块组/分类/装配 | 清单、成员谓词、候选选择、依赖图、装配阶段、发布前绑定核验、无部分发布 |
| 约束/所有权/资源执行与准入 | 调用门内检查/占用/预留/生效；默认阻断/终止/报告；与类型层判断分离 |
| 效果日志/outbox/恢复/关键绑定 | 效果记录、待定清单、outbox、故障事实、授权/处置/模式绑定、存储耐用等级、恢复对账 |
| 调度/工作线程/判定实例池 | 控制面单写、判定池（独立工作区）、热路径不发 CIC/不逐请求元操作；扩缩与自检 |
| 语言桥（C/Python/Lean/CUDA） | 受信/隔离边界、桥接、资源入口；不因语言/来源获得信任或豁免 |
| 存储/git 访问 | 结构库、快照、日志、缓存；git CLI 封装；AT0–AT4 语义由上层使用 |
| 诊断/验证/自举检验 | 自检、A0–A3、漂移检测、证据记录；不替代独立验证 |
| 故障默认处置 | 各类故障/越界的默认行为；可被用户处置插件按类别替换/扩展；失效退回默认 |

**C. 用户可替换/用户插件（按域绑定；不属内核材料）**

- 用户授权插件（按域/组件；可多套；未指定用内核默认）；
- 用户处置插件（阻断后处置；不得豁免/放行/删除故障事实；失效退回默认）；
- 用户类型 + 用户检查插件（以基础类型/基础检查插件为根；依赖闭合/无环/版本匹配；不可自证/互证；变更产生新类型版本）；
- 用户元协议/元内容、业务插件、服务提供者；其权限来自授权/机制，不来自“用户/元/内置”身份。

**D. 外部组件（非 lv-MPS 插件，但属交付链）**

- `external/level-cic-kernel`（用户维护；Apache-2.0；固定版本；不改）；
- 系统 git CLI、宿主 OS/文件系统、CPython/Lean/CUDA 运行时（按 §11/§12 信任与隔离要求）。

### 5.3 实施顺序建议（对齐 lead 的“先机制内核，后内核插件”）

1. **P0 决策/提案**：机制内核边界、判定器接口/证据信封、CIC 嵌入形态、基础类型集合、CIC 侧修复/新接口清单、许可证/NOTICE；形成 P-013+/APR。
2. **P1 机制内核**：arena、句柄表、通道/调用门、判定器接口、启动/信任根、统一三态信封与失败关闭；最小可用自检/探针；所有内核插件通过接口接入。
3. **P2 CIC 适配与判定插件**：规范模型编解码/哈希、CIC 项构造/生命周期、预算/三态/缓存/恢复、类型注册绑定；Linux CI 与负例。
4. **P3 基础类型/基础检查器 + 类型注册/装配**：根链、依赖图、拓扑装载、无自证、装配前核验；基础类型模型与最小预算检查。
5. **P4 其余内核插件**：约束/所有权/准入、效果/outbox/恢复/关键绑定、协议系统/模块组、调度/桥；用户类型/检查插件接入；MPS-41–44 证据。
6. 每阶段：独立验证、反例、变异对照；不把未执行计入通过；旧切片不得当 v1.11 证据。

---

## 6. 适配层设计（lv-MPS 自有的 CIC 前端/适配层）

> 适配层属于 lv-MPS，可重写；不修改 `external/`。以下按“规范模型 → CIC 运行时 → 证据/缓存/恢复”的数据流组织。现有 `src/runtime/` 是旧阶段切片，不作为设计约束；实现时按本方案重构/新建。

### 6.1 分层与不变量

建议模块边界（名称示意，最终由 P-013+ 定）：

~~~text
lv_type_model     规范模型 AST / 编解码 / 内容哈希 / 版本 / 模型范围登记   (纯数据，无 CIC 依赖)
lv_cic_adapter    模型 → CIC 项构造；arena/pool/kernel/θ/Δ/fuel 生命周期；
                  三态映射；句柄翻译；预算；错误分类                           (lv-MPS 代码，唯一 include CIC 头)
lv_cic_decider    实现固定点判定器接口；CIC + 适配层；内核材料              (不暴露 CIC 类型)
lv_type_registry  类型记录/绑定/快照/版本/依赖图/自证检查                    (内核插件)
lv_checker_*      检查插件 ABI/装载/预算/三态/证据                           (半内核；基础版内核材料)
lv_admission      调用门内准入/占用/生效/效果/处置（与 CIC 无关）            (内核插件)
~~~

不变量：

- 除 `lv_cic_adapter` 内部外，任何模块/公共头/插件 ABI 不出现 `lz2_*` 类型、常量、句柄、回调。
- 适配层输入是**规范模型字节 + 类型元数据 + 证明义务**，输出是**三态判定 + 证据**；不输出 CIC 句柄。
- CIC 每次判定使用独立 arena/pool/kernel（或每 worker 独立）；不跨判定共享可变状态；不跨线程共享实例。
- 适配层不解释业务语义/不执行约束；只做模型检查与证据映射。
- 规范模型字节是持久化/哈希/比较的唯一权威；CIC 项/句柄是临时派生。

### 6.2 规范模型（term/规范化）

CIC 没有解析器/printer/term 序列化，因此 lv-MPS 必须定义**自己的规范模型表示**（D13：不定义 Lean 输入格式；系统构造 → 标准 CIC 语义）：

1. **模型 AST**：建议采用显式、版本化的规范编码（如确定性二进制 TLV 或规范 S 表达式；禁止依赖 JSON 键顺序/浮点/本地化/指针/句柄）。节点至少覆盖：`Sort(level)`、`Var(deBruijn)`、`Const(type_ref)`、`Pi(dom,cod,optional_name)`、`Lam(dom,bod,optional_name)`、`App(fn,arg)`、`Ind(params,indices,ctors)`、`Construct(ind,idx,args)`、`Case(motive,scrut,branches)`、`Fix(refs[5])`、`LetIn(ty,val,bod)`；以及类型记录元数据（scope/abstraction/residual/证明义务/检查插件绑定/构成/依赖）。
2. **规范编码规则**：
   - 表顺序固定（params/indices/ctors/args/branches/refs 按语义顺序）；不放 map 迭代序；
   - 绑定名不参与结构身份（CIC `struct_eq` 排除名字）；如保留名字仅作诊断，且不进入 content_hash 或单列；
   - level 用规范无符号整数编码；不出现负零/浮点/宿主字节序（固定小端/网络序）；
   - `Const` 引用使用**类型身份 + 版本/content_hash**的稳定映射，不使用 CIC cid/句柄；cid 由适配层在单次判定内按规范顺序/映射表分配（避开 1..13 保留区）；
   - 编码版本、算法/参数、类型 schema 版本进入哈希前域。
3. **哈希与版本**：`content_hash = H(encoding_version || canonical_bytes || model_scope || checker_binding || composition_versions || deps)`（具体算法如 SHA-256/BLAKE3 由 lv-MPS 决定；不依赖 CIC）。任何模型/检查插件/构成/依赖/范围元数据变化 → 新 `type_version`；旧实例固定旧版本。**不要用 CIC 句柄、地址、`lz2_struct_eq` 结果或 `lz2_obj_save` 流作为身份**。
4. **CIC 项构造**：
   - `Var` 使用 de Bruijn 索引；适配层负责闭项/开项与 θ（若检查开放项）；关闭模型通常从空 Θ 开始。
   - `Const` 需要环境：为已注册类型/常量建立本地 `env`（可用 `lz2_obj_declare`/`env_adapter` 或自定义只读 env）。未解析引用必须返回 `MISSING`（→ `BAD_REF`/`CUT_LOOKUP`），不得静默当作不透明成立。
   - 归纳声明：优先用 `lz2_check_inductive_sig` + `lz2_declare_inductive_c`（Const 自引用）或 `lz2_ind_begin/set_tables`（自引用回填）并做 positivity 检查；非递归可用 `lz2_declare_inductive`。**带 indices 的归纳当前 positivity 为 UNKNOWN（拒绝）**；`Fix` 带 `wf` 当前不能接受；若模型需要这些，必须等待 CIC 扩展或在模型范围中明确不支持/降级为检查插件义务（但类型模型不可假装已证）。
   - `Case` 若 scrutinee 类型头是 `Const(cid)`，需要 resolver（`lz2_infer_r` + `lz2_obj_resolve_const` 或适配层映射）；否则构造显式 `Ind` 节点。
   - 声明/证明检查：对每个声明（类型/定义）用 `lz2_check`/`lz2_check_fuel` 检查 `term : type`；对证明义务用 `lz2_check(proof, proposition)`；记录每个判定的 verdict/`err`/`cut`/`at`/spent。
5. **“规范化”的边界**：
   - **语义等价**用 CIC 的 `conv`/`check`（β/δ/ζ/ι/η + R-PI 经 hooks），不要用语法相等/`lz2_struct_eq` 代替；
   - CIC **没有完整范式**；不要在适配层承诺“归一化到唯一范式”；若需要 canonical form 用于表达/显示，只能作为编码规范化（排序/消除名字等），不能改变语义；
   - 需要遍历/替换项时用 `lz2_rewrite`/`lz2_for_each`（唯一遍历引擎），不要复制判定规则；
   - `lz2_struct_eq_decided` 仅在确实需要“结构不等”证据时使用，并检查 `decided`；不要用它替代 `conv`。

### 6.3 Handle 边界

| 对象 | 生命周期/作用域 | 适配层规则 |
|---|---|---|
| `lz2_term` | 单 arena；arena 重建后全部失效 | 不离开 arena；映射表不持久化；跨 arena 重建项 |
| 表句柄 | 单 arena；不回收 | 仅在同一判定内使用；`discard` 只重置视图 |
| `lz2_handle` | 单 pool；gen+idx；池回收复用 | 仅在同一池内使用；不持久化；不使用数值作为 lv-MPS 身份 |
| `cid` | 单 pool；稳定键 | 适配层自建 `lv_type/const → cid` 映射；避开 1..13；不把 cid 当跨版本身份（版本变则新映射） |
| `lz2_arena gen` | 单 arena 对象重 init 递增 | 重建 arena 时递增/重建所有映射；env ctx 重建；旧缓存失效 |
| lv-MPS `lv_handle`/type id | 跨进程/跨域 | 与 CIC 句柄分离；跨进程用规范模型/内容哈希/登记记录重建 |

- 适配层维护一个显式的 **translation table**（类型/常量引用 → 本地 cid/term；可含 `arena_epoch`、`model_version`）；当 arena 重建、类型版本变化、pool reset 时整表重建；不提供“把 term 从一个 arena 拷到另一个 arena”的隐式魔法。
- 若未来 CIC 提供 term 导入/导出/内容哈希，可替换适配层内部编码；但 lv-MPS 外部身份仍以规范模型/hash 为准。
- 反向边界：CIC 回调（env/resolver）不得把 `lz2_*` 句柄传给 lv-MPS；只返回本地模型/映射查询结果。

### 6.4 Arena 与内存策略

- lv-MPS 现有 `lv_arena` 是 per-call 作业区；CIC 需要**原始、对齐、可计算大小**的缓冲。不要在热路径临时 `malloc`；在控制面可使用专用 workspace（或从 lv-MPS 作业区分配 16 字节对齐块，但需保证 CIC 生命周期不超过作业区）。
- 为每次 CIC 判定准备：
  - arena 缓冲：`LZ2_ARENA_MIN(term_cap)`，16 字节对齐；`term_cap` 由模型规模估算并有上限；
  - pool（若用对象层）：控制块 `lz2_obj_pool_sizeof()`（8 对齐）+ 槽区 `lz2_obj_pool_bytes(cap)`（8 对齐，不重叠）；cap 远小于 1,048,576；
  - kernel 控制块：`lz2_kernel_sizeof()`（8 对齐）；Θ 存储 `LZ2_THETA_MAX_BYTES`（8 对齐）+ `th_types/th_names/th_cap`；
  - 可选 cache 缓冲（`lz2_whnf_cache_init` 的 term/val/delta/allow 数组，cap 为 2 的幂，≥2）；
  - resolver、env ctx、Δ 缓冲（`NE_MAX_DELTA=64` 量级；按需）。
- 缓冲初始化：使用 `lz2_kernel_placement_new`/`lz2_obj_pool_placement_new` 或先清零，避免脏内存触发历史类问题；即使源码已处理部分字段，适配层仍应把“未初始化缓冲”视为风险并清零/placement_new。
- 容量/上限失败（`ARENA_FULL`、table cap、pool cap/index geometry）是**资源错误**，不是“模型错误”；映射为未判定/阻断并记录原因；不得静默截断/重试无界。`LZ2_TABLE_ARENA_CAP=65536` 与 `LZ2_MAX_STRUCT_DEPTH=128` 是真实模型规模边界；大模型需分片/离线，不在热路径硬塞。
- 单次判定结束可整体丢弃 arena；对象池如需跨判定复用，必须保证无旧 term 引用（pool 声明的 payload/arena gen 校验）；更简单的第一版：**每次判定独立 arena/pool**，避免生命周期耦合与跨代污染。

### 6.5 预算、重试与失败分类

- 每个判定显式设置 `lz2_fuel`（例如注册期/离线用较大 `red`，上限固定；不得默认无限）；`depth` 由编译期 `LZ2_MAX_STRUCT_DEPTH` 决定（128），不能通过 fuel 调大。
- 失败分类（建议策略，待所有者定阈值）：
  - `CUT_FUEL`：允许**有界**重试（如 red 放大 2–4 倍、总次数/总步数上限）；仍失败 → 未判定/阻断；记录每次预算与消耗。
  - `CUT_DEPTH`：不可通过 fuel 重试；换更大编译期上限需重新构建/审计（不建议为单模型改全局）；按“模型过深/不支持”阻断。
  - `CUT_LOOKUP`：缺少声明/类型/环境 → 阻断/待补材料；不要当作模型错误。
  - `CUT_RESOURCE`：arena/表/缓冲不足 → 阻断；可增大 workspace（有界）后重试一次。
  - `CUT_LEVEL`：类型/层级约束无法判定 → 阻断/待补证明。
  - `CUT_UNKNOWN` 或 `has_err` 且 `err=INTERNAL`/`OM_*`：内核缺陷/不一致；失败关闭 + FaultRecord；不得当作普通未判定静默吞掉。
  - `has_err` 且 `STUCK/BAD_REF/BAD_DEBRUIJN`：多为模型/声明不合法（确定性问题）；映射 PROBLEM/阻断；保留 `err/cut/at`。
- **不要**把 `INC` 折叠为 `NO`（拒绝合法模型）或 `YES`（接受非法模型）；不要在未记录原因的情况下把所有 INC 都当“重试”。
- 预算/消耗进入证据与缓存（CIC commit/config/budget policy）；同一模型在不同预算下结果不同（YES vs INC）是合法现象，缓存键必须包含预算策略或缓存只存“确定性结论 + 预算记录”。

### 6.6 缓存设计

- **CIC 内部 whnf cache**：仅单次判定内使用；键 `(term, allow_delta, delta_n)`；不得跨判定/跨 env/跨 arena；不要持久化。
- **lv-MPS 派生缓存**（可删除、不可自证）：
  - Key：`type_id/type_version/content_hash` + `model_encoding_version` + `CIC commit` + `CIC build_config_digest`（含 `LZ2_MAX_STRUCT_DEPTH` 等） + `adapter_version` + `checker_binding` + `composition/deps versions` + `budget_policy_version` + `type_schema_version`；
  - Value：规范模型字节（或其 digest+引用）、CIC verdict/证据（`kind/has_err/cut/err/at` 描述、spent、预算策略）、证明义务检查记录、时间/工具版本、校验和；**不含 CIC 句柄/指针/arena 地址**；
  - 加载校验：先验表示/版本/依赖/来源（D13 §5.4）；校验失败或 cache 与权威快照不一致 → 隔离、报告首个差异；不得用缓存覆盖快照；
  - 同输入/同版本重建规范字节不一致 → 按 §12.1 隔离并报告；缓存可丢弃重建；快照只追加；
  - CIC 更新（commit/config 变化）→ 旧缓存全部失效/需重验；若重验结果与旧证据不同，阻断并报告，不得静默沿用旧 verdict；是否因此产生新类型版本由所有者裁定（建议：把 decider 版本纳入类型证据绑定，重验后按需要新版本）。
- 判定结果是否可缓存：YES/NO 可缓存（带版本/预算/证据）；INC 仅作为“该预算下未判定”缓存，不能作为“永久不可判定”；重试后覆盖/追加证据，不删除历史。

### 6.7 三值/错误映射（CIC → lv-MPS）

建议以 **lv_tri + 具名原因 + CIC 原始证据** 表达；映射函数必须集中唯一，禁止各调用点自行解释：

| CIC 结果 | 判定 | 映射 `lv_tri` | 动作/备注 |
|---|---|---|---|
| `kind=YES, has_err=0` | 模型良构/证明通过/可转换 | `TRI_LEGAL` | 仅表示模型层成立；不表示行为正确/约束满足；进入下一阶段注册/装配 |
| `kind=NO, has_err=0`（来自 `lz2_check`/`lz2_conv`） | 确定不匹配/不可转换 | `TRI_PROBLEM` | 拒绝/阻断；保留原 `at`/诊断；不要用 `lz2_conv_rpi` 的 NO |
| `kind=INC, has_err=0, cut=FUEL` | 步数耗尽 | `TRI_UNDECIDABLE` | 可有界重试；记录预算；仍失败→阻断 |
| `kind=INC, has_err=0, cut=DEPTH` | 深度/结构超限 | `TRI_UNDECIDABLE` | 不可靠加 fuel 重试；阻断或要求更大编译期上限（重审） |
| `kind=INC, has_err=0, cut=LOOKUP/LEVEL` | 缺声明/层级约束无法判定 | `TRI_UNDECIDABLE` | 待补材料/证明；阻断；不得默认通过 |
| `kind=INC, has_err=0, cut=RESOURCE` | arena/表/缓冲耗尽 | `TRI_UNDECIDABLE` | 资源阻断；可增大 workspace（有界）重试 |
| `kind=INC, has_err=0, cut=UNKNOWN` | 未分类缺陷 | `TRI_UNDECIDABLE` + **故障事实** | 失败关闭；记 FaultRecord；不得当普通未判定 |
| `kind=INC, has_err=1, err=STUCK` | 类型/参数不匹配 | `TRI_PROBLEM` | 模型错误；拒绝；保留 err/cut/at |
| `kind=INC, has_err=1, err=BAD_REF/BAD_DEBRUIJN` | 坏引用/坏 de Bruijn/句柄错 | `TRI_PROBLEM` | 模型/映射错误；拒绝；不要重试为 YES |
| `kind=INC, has_err=1, err=OBJ_NOT_FOUND` | 常量/对象缺失 | `TRI_UNDECIDABLE`（若绑定已知缺失则 PROBLEM/阻断） | 缺少声明/映射；阻断/待补；保留原因 |
| `kind=INC, has_err=1, err=ARENA_FULL/ALIGN` | 资源/对齐 | `TRI_UNDECIDABLE` | 资源/配置错误；阻断；记原因 |
| `kind=INC, has_err=1, err=INTERNAL/OM_*` | 内核内部/对象约束异常 | `TRI_UNDECIDABLE` + FaultRecord | 失败关闭；报告缺陷/隔离；不得吞错 |

规则：

- **先判 `has_err`**：`INC+err` 可能表示确定的不合法项，不能一律当“预算不足”；`INC` 且无 err 才按 `cut` 分类。
- **不把 NO 当 INC、不把 INC 当 NO/YES**；不把 `at=0`/空诊断当“通过”。
- 每个判定保存：CIC commit/config、模型版本、证据（verdict 原值、err/cut/at、spent、预算）、检查阶段、操作标识；错误码若需对 lv-MPS 暴露，新增/映射到新架构的闭集，保留 CIC 原码作为证据；不要复用已删除的 `E_DEPTH_EXCEEDED` 空洞而不重新登记（见 `audit/error-code-registry.md`）。
- 检查插件三态映射另立：满足→LEGAL；不满足→PROBLEM；无法判定→UNDECIDABLE；缺失/不可用/超预算→**不通过**（准入阻断；诊断区分 UNDECIDABLE vs PROBLEM，但任何非 LEGAL 都不产生效果）。CIC 结果不直接触发处置；处置只在阻断后由内核默认/用户处置插件执行。

### 6.8 恢复与持久化

- **权威输入**：`types-snapshot/` 中的类型记录 + 规范模型字节 + 模型范围/抽象/残余 + 检查插件绑定/构成/依赖 + 内容哈希；实例注册事实；授权/处置/模式绑定（与类型注册并列）。CIC 不持久化任何东西；适配层/注册表负责。
- **恢复流程**（对齐 D13 §12.1/§12.3/§12.5）：
  1. 取同一类型版本/绑定；验快照 hash/签名/来源（按部署策略）；缺权威输入→阻断；
  2. 用新 arena/pool 重建 CIC 项（从规范字节）；重建 cid 映射；验模型（可复用同版本已验证据，但须确认 CIC commit/config/预算键一致；否则重验）；
  3. 与旧缓存/旧规范字节比对：同输入/同版本不一致 → 隔离争议、报告首个差异；不得静默选择其一；
  4. 恢复检查插件绑定/依赖图/根；缺失/版本不符→阻断；不默认通过；
  5. 不从缓存/日志复活任务授权；不恢复旧 CIC 句柄；不重放外部效果；未决按 §12.4 对账；
  6. 重建不改变内核绑定；涉及 CIC 更新/内核更新走自举路径（旧规则检验、A0–A3、不自证）。
- **CIC 更新**：CIC commit/build config 进入程序映像与缓存键；升级前旧规则验证候选（含 CIC/适配层/基础类型/检查插件）的 A0–A3 与兼容性；提交后生效，失败/撤回保留旧代；不得用候选新规则自证/自批（P-011）。
- **持久化禁止项**：CIC 句柄/指针、arena 地址、pool 句柄、`lz2_obj_save` 流（尤其带 kind 时）、仅内存可重建的 whnf cache、未校验的缓存 verdict、旧 generation 的映射表。

### 6.9 多实例与线程模型

- 单实例非线程安全：arena/pool 可变；`const` pool 的 cid/name 查询会惰性建索引并写内存；不得多线程共享。
- 推荐：每个并发判定一个独立 workspace（arena/pool/kernel/θ/Δ/cache），即“判定池”；空闲实例复用前必须重新初始化/清空所有映射；跨线程只传规范模型/结果，不传句柄。
- 控制面：类型注册单写者（或类型权威串行提交）；判定池可并行计算模型，但注册提交/快照追加按单写者/事务边界；不持锁跨回调；env/resolver 回调只读不可变快照，不调用 lv-MPS 可变路径。
- 热路径：稳态业务不调用 CIC、不查类型注册、不跑检查插件重编译；只使用装配时预计算的本地视图（D13 §5.4、P-007）。
- 多进程：CIC 无全局状态，适合每进程独立实例；跨进程身份用 lv-MPS 的持久身份/内容哈希；不要假设 CIC 句柄跨进程有效。

---

## 7. 类型注册、检查插件、基础类型与用户类型接入

### 7.1 类型记录（建议 schema）

类型注册记录必须自足、可追溯、可版本化；字段（具体编码由 P-013+ 定）建议至少包含：

| 字段 | 内容 |
|---|---|
| `type_id` | 稳定身份（命名空间/名称/权威）；不随版本变 |
| `type_version` | 版本（建议由内容派生或单调；旧版本只追加） |
| `content_hash` | 规范模型+元数据的哈希（含编码版本/范围/绑定/构成/依赖） |
| `model` | 规范模型字节 + `model_encoding_version`；CIC 模型（可近似） |
| `model_scope` | 假设/抽象/未建模残留/覆盖范围；登记并随版本保存 |
| `cic_evidence` | CIC commit/config digest、模型判定 verdict/证据、预算、证明义务与检查结果 |
| `checker_binding` | 检查插件 id/version/hash、预算声明、依赖与版本、授权/可用状态 |
| `composition` | 类型构成边（被构成的类型 id/版本/角色），树/图；用于与检查插件依赖对应校验 |
| `deps_closure` | 依赖闭合/根引用（基础类型/基础检查插件）；无环/拓扑序 |
| `authority` | 类型权威/发布者；签名/来源（部署策略） |
| `status` | draft/model-verified/bound/published/unavailable/revoked/...（状态机） |

- **变更规则**：模型、检查插件、构成、依赖任一变化 → 新 `type_version`；模型范围/近似边界变化也应产生新版本（至少必须随快照保存并在实例绑定中固定；建议纳入版本）；旧实例固定旧版本，不追溯改写；撤销运行时授权走授权/撤回链，不等下次装载。
- **快照**：`types-snapshot/` 只追加；存规范模型+记录+证据+hash；不存 CIC 句柄/临时项；恢复同绑定。

### 7.2 注册/装配流程

1. **提交**：类型权威提交记录+规范模型+范围声明+检查插件绑定+构成/依赖+（可选）证明义务。
2. **模型校验**：
   - 解析规范编码（适配层），校验 schema/引用/无环/版本；
   - 构造 CIC 项（新 arena）；解析/登记常量与归纳声明；执行模型判定（`lz2_check` 等）；归纳走 `check_inductive_sig`+positivity；证明义务用 CIC 检查；
   - 失败（PROBLEM/INC/错误）→ 不注册/阻断；记录证据；不得默认通过或降级为无类型。
3. **检查插件绑定校验**：
   - 已注册、已授权、可用；版本与类型版本匹配；依赖与 `composition` 对应（直接/传递边一致）；依赖闭合、无环、可解析到基础类型/基础检查插件根；缺失→类型不可用/阻断；
   - 检查插件预算声明：CPU 步数/时间上界、内存、是否分配/阻塞、可重入、上下文；基础类型检查插件满足内核最小要求（预计算/有界、无堆分配/无阻塞/无系统调用；超预算/缺失/不可用不通过）。
4. **自证/环检查**：候选不得用自身新类型/新检查插件批准自身注册；类型-检查插件互证环/自引用/无根→拒绝；候选检查插件不得作为根；基础类型/基础检查插件为根（P-011）。
5. **原子发布**：装配/发布前核验类型注册（CIC 模型、检查插件绑定、构成/依赖/范围）、授权/处置/模式绑定、依赖可用；默认模式受限；检查绑定/根缺失阻断；未完成校验不得发布/产生效果/部分可见（§5.2、§5.4、§6.7、§12.5）。
6. **缓存/索引**：写类型快照、内容哈希、派生视图；旧版本保留；通知受影响依赖/分类重算（协议/分类链）；不得用清单格式合格冒充类型证明。

### 7.3 基础类型与基础检查插件（根）

- **定位**：基础（内核自带）类型面向资源与所有权：内存、CPU、GPU 及其他资源及可访问范围；基础检查插件是根；属内核材料，用户不可替换；更新只走内核更新/自举路径（§5.1/§5.4/§5.5/§10.6/P-007/P-011）。
- **建议最小根集合**（首版尽量小、可扩展；具体由所有者定）：
  1. **资源种类**：内存/CPU/GPU/其他资源（闭集或可扩展类型；其他资源由用户类型扩展，但根提供通用资源类型）。
  2. **资源区域/范围**：地址/长度/配额/可访问范围（可访问范围是“可访问范围”而非仅地址；含 CPU 份额/时间、GPU 设备/显存范围等）。
  3. **所有权/访问**：所有者、读/写/执行/网络等访问模式、借用/转移/归还关系（“所有权由类型派生”）。
  4. **资源句柄/标识**：与 lv-MPS 句柄/代际/池身份的对应；不把 CIC 句柄当资源句柄（D13 §5.4：局部项编号不直接作资源句柄）。
- **CIC 模型**：用归纳类型/谓词建模资源种类、范围包含/不相交、所有权关系、访问模式、转移/借用前后状态；登记模型范围/抽象/未建模残留；可近似。CIC 不提供线性/仿射类型、时态/效果、算术求解；这些是**未建模残留**，由检查插件/内核边界实际执行。
- **基础检查插件**：预计算/编译约束视图；拦截路径无堆分配/无阻塞/无系统调用；O(1)/有界查表或确定步数；超预算/缺失/不可用→不通过；可依赖其他检查插件但须与类型构成对应/版本匹配/闭合无环；不可自行声明非受限/豁免。
- 例（说明性，不是最终模型）：
  - `Region`（资源种类/标识/范围）与 `AccessWithin`（请求范围 ⊆ 允许范围）作为 CIC 谓词/命题；证明义务由上层提供证明项或显式声明为“检查插件计算义务/未建模”；
  - `Owned(r, owner)`/`Transferred(r, from, to)` 建模所有权事实与转移规则；运行时由内核所有权执行机制/检查插件检查真实状态；CIC 只检查模型/规则/证明项；
  - 未建模：并发竞态、线性资源唯一性、地址别名/OS 映射、实际硬件配额、行为是否兑现——登记残余，由边界/测试/对抗审核承担（H1）。
- 基础类型的 CIC 模型应与基础检查插件的检查项有清晰对应关系（模型→检查项映射表）；模型可近似，但不能把“模型未覆盖”当通过；缺失模型/绑定→阻断。

### 7.4 用户类型与用户检查插件

- 用户类型按需定义并注册；必须绑定 CIC 模型 + 已注册/已授权/可用的检查插件；依赖须与类型构成对应、版本匹配、闭合/无环、以基础类型/基础检查插件为根；用户类型/检查插件不得自证/互证为根；候选不得批准自身注册（P-011）。
- 用户类型可复用基础类型、已注册类型构成；CIC 模型可近似，须登记模型范围/抽象/未建模残留；修改模型/检查插件/构成/依赖→新类型版本；旧实例固定旧版本；版本快照/恢复一致；缺失/不可用→类型不可用，阻断（不回退无类型/默认通过）。
- 用户检查插件同样声明预算并遵守拦截；可收紧不能放宽强制等级；只能做类型层判断（满足/不满足/无法判定+证据），不执行约束、不修改对象、不做处置；不得通过检查插件影响 CIC 判定/授权/模式/故障事实；失效/超预算/不可用→不通过/阻断，退回默认处置（只在阻断后）。
- 用户类型/检查插件的**信任**来自授权/部署声明，不因用户/语言/签名自动成立；用户类型模型/检查插件的正确性是注册/验证义务，不由 CIC 自动证明（CIC 只保证模型/证明项的数学检查；模型充分性/检查器一致性是显式验证义务）。

### 7.5 检查插件接口（与 CIC 的接口分离）

建议定义稳定的半内核检查 ABI（具体由 P-013+ 设计）：

- 输入：对象/插件/任务/操作的类型化视图、上下文（只读）、类型版本/绑定、预计算约束视图、预算。
- 输出：`满足 / 不满足 / 无法判定` + 证据（规则/版本/位置/预算/原因）；不得有副作用/业务写入/系统调用。
- 预算：CPU 步数/时间上界、内存、分配/阻塞/重入声明；拦截路径无堆分配/阻塞/系统调用；O(1)/有界或确定步数；超预算→不通过。
- 装载/依赖：与类型版本绑定；类型版本被引用时不得静默卸载/替换；多版本可并存；拓扑装载；缺失阻断。
- 与 CIC 的关系：CIC 判定模型/证明层；检查插件在类型层对具体对象做判断；**检查插件运行时不得调用 CIC/解析模型/分配**（预计算视图除外）；CIC 结果不替代检查插件判断，检查插件判断不改变 CIC 模型/证明结论；两者都非行为正确性证明。
- 约束执行：检查插件只给判断；内核边界机制根据类型/约束/授权执行阻断/终止/报告；用户处置插件只在阻断后替换/扩展处置；不得放行/豁免/删除故障事实。

### 7.6 类型构成与 CIC 常量映射

- 每个类型版本对应一组 CIC 声明（类型/谓词/归纳/定义）与映射表：`lv_type_ref (id, version) ↔ 本地 Const cid / Ind 节点`；构成边的版本必须与类型版本绑定；模块化模型可复制/引用组件类型。
- 映射版本变化/缺失/循环→阻断；`Const` 无法解析→`CUT_LOOKUP`/`BAD_REF`；不得静默把缺失当公理/不透明通过。
- 类型-检查插件依赖图与类型构成图**同一套边语义**（直接/传递），注册时比对；不一致/缺边/多边→拒绝（P-006/P-011）。
- 基础类型为根；用户类型依赖必须能解析到根；候选不得以自己/新规则批准自身；装配前核验、无部分发布。

---

## 8. CIC 缺少的能力、需要所有者提供/决策的事项

### 8.1 CIC 当前缺少的能力（相对 lv-MPS 集成需要）

| 能力 | 现状/影响 | lv-MPS 应对 |
|---|---|---|
| 解析器/elaborator/前端语法 | CIC 只接收 C 构造的项；不接受文本/Lean 输入 | lv-MPS 自建规范模型/前端；CIC 不定义 Lean 输入格式 |
| 项/模型的序列化、反序列化、内容哈希、打印 | 无 term codec/hash/printer（`lz2_term_str` 仅在 limits.h 注释出现，未导出） | 适配层自建规范编码/哈希；CIC 只需重建 |
| 跨 arena 导入/导出/句柄翻译 | 明确由调用者负责；无 helper | 适配层重建项/映射；不持久化句柄 |
| 持久化/恢复 | CIC 完全无状态、不持久化；对象层 save/load 不支持带 kind 的池 | 类型快照+规范模型+重建；不用 obj save/load |
| 线程安全/共享 | 单实例非线程安全；const 查询惰性写索引；无锁 | 每 worker 独立实例；不共享；单写者提交 |
| 结构化类型/记录/投影 | 无 record/Proj；用 Ind/Case 编码；`Proj` 明确不提供 | 用编码+证明义务；模型范围登记 |
| 线性/仿射/所有权/效果/时态 | 无原生线性类型/效果/时态；只能谓词近似 | 模型近似 + 残留登记；运行时检查/约束执行 |
| 宇宙多态/imax/累积性 | 仅具体层级；无多态/累积 | 模型用具体层级；跨层级通用性可能受限（或编码替代） |
| 元变量/合一/强制转换/隐式参数 | 无 | 上层 elaboration 生成具体项；CIC 只检查 |
| 证明搜索/策略/算术求解 | 无；仅检查给定证明项 | 上层/离线工具/受信检查插件提供证明或计算；CIC 不自动求解 |
| Fix/良基递归 | `wf` 哨兵→INC/LOOKUP；真实 wf 仍 INC/LOOKUP（无 WellFounded env）；当前无法接受 Fix | 模型尽量避免 Fix；等待 CIC 扩展/提案；不得假装接受 |
| 带索引归纳/嵌套正性 | indexed→UNKNOWN（拒绝）；嵌套正性保守（参数一致性未检查） | 模型限制/编码；等待 CIC 扩展；明确范围 |
| 完整范式/规范化 | 仅 whnf；无 normalize | 仅需语义等价时用 conv/check；canonical 仅编码层 |
| 可调深度/时间预算 | `LZ2_MAX_STRUCT_DEPTH` 编译期 128；`fuel.depth` 对 infer/conv 无效；无时间/中断预算 | 记录配置；必要时重编+重审；模型规模控制；阻塞风险由上层监控 |
| `conv` 消耗核算 | `conv` 结构性路径不报 spent；hook fuel 局部副本；文档不一致 | 不依赖 conv spent；按输入预算/证据核算 |
| `kernel_flow` 能力 | 不暴露 resolver、Θ push/pop、conv hooks；`kernel_conv` 无 R-PI | 需要时直接用低层 `lz2_infer_r`/`lz2_check`；适配层封装 |
| 对象层 kind/cid/容量 | 默认 kind 占 cid 1..13；实际 pool cap 1M；save 遇 kind 拒绝；`kind_pin` 历史问题源码已修但文档滞后 | 映射避开保留 cid；cap 规划；不用 save/load；以源码为准 |
| 构建/测试可移植性 | Linux 严格 c11 下 1 测试编译失败；计时对照负载敏感；文档计数漂移 | 提请 CIC 所有者修复；lv-MPS CI 先打补丁/隔离性能测试；不把该结果当 lv-MPS 验收 |
| ABI/版本/配置摘要 | 无正式 ABI 版本/配置 digest API | 适配层记录 commit+flags+limits；构建产物 digest 入映像 |
| 诊断/错误位置 | verdict 仅 `at`（term 句柄）；无 source location/pretty print | 适配层维护模型位置映射；错误证据附模型路径 |

### 8.2 对 CIC 所有者的修改/新接口提案（不修改 external，只提案）

**P0（集成阻塞/必须先明确）**：

1. **Linux 测试可移植性与稳定性**：为 `test_obj_locate_scale_class.c` 加 `_POSIX_C_SOURCE 200809L`（或运行器 CFLAGS）；将计时型违规对照改成稳定判据/隔离基准；增加 Linux CI（GCC/Clang, `-std=c11`、C17 兼容验证）；同步 README/docs 的测试数与“全绿”声明。
2. **稳定 API/ABI/配置契约**：提供版本宏/语义化版本/变更记录；明确公开头 ABI 与 `config/limits.h` 常量对行为/布局的影响；发布时提供 config digest/构建配方；承诺不破坏性变更或升主版本。
3. **许可证/版权/NOTICE**：确认版权归属（`docs/05` Q1/Q2）；补充 NOTICE/第三方声明模板；明确可嵌入/再分发条款（Apache-2.0 已具备，但版权/NOTICE 需落实）。
4. **术语/模型交换契约**：建议 CIC 提供**规范项/声明序列化 + 内容哈希**（至少可选的确定性 codec），或正式确认“由集成方自建规范编码、CIC 不负责”；当前 lv-MPS 需自建，风险在适配层，应明确责任边界与兼容版本。
5. **线程/实例共享契约**：在 README/头文件明确“单实例单线程；独立实例可并行；const pool 查询会惰性写索引、不得并发共享”；提供/建议并发使用规范；避免调用者误共享。
6. **对象层保存/加载与 kind 的边界**：明确 `lz2_obj_save` 在 kind 存在时不可用是永久限制还是后续扩展；为 lv-MPS 类型快照给出推荐路径（当前=外部自建）。

**P1（影响模型能力/集成质量）**：

7. **`Fix`/良基递归**：提供 `WellFounded` 环境/接口或明确最小良基递归支持；否则 lv-MPS 模型不得使用 `Fix`（或仅作不透明常量且登记未建模，不建议）。
8. **带索引归纳/嵌套正性**：支持 indexed positivity 或明确边界；说明参数一致性/`List T` 等嵌套形式的准确规则；避免“被拒绝但原因不明”。
9. **宇宙多态/累积性**：明确是否有计划；若无，lv-MPS 模型设计需按具体层级/编码约束。
10. **证明无关性/R-PI 与预算**：让 `lz2_kernel_conv` 可配置 R-PI 或明确推荐使用 `lz2_check`；统一 `conv` 的 `spent` 口径（或明确不报）；明确 `fuel.depth` 在 infer/conv 无效的契约（已有文档部分说明，但需统一）。
11. **结构化诊断**：提供 term/声明打印或结构化导出（不改判定语义），便于适配层错误证据定位；或明确由适配层维护位置映射。
12. **对象层 cid 保留区/容量**：明确默认 kind 占用 cid 1..13 的规则并导出宏/常量；确认 pool cap=1,048,576 与 `lz2_obj_pool_bytes` 的长期口径；可选支持更大 pool 或明确不。
13. **`kernel_flow` 能力**：是否暴露 resolver/Θ/conv hooks 的正式低层入口；否则适配层依赖 `infer_r`/`check_fuel` 等非门面 API，需要稳定承诺。

**P2（可选/优化）**：

14. 时间/中断预算、资源扣账回调、可调深度（需重新审计）；更大 table cap/分块；`lz2_arena_rewind` 回滚语义扩展；池/arena 统计 API；更多错码细分（`BAD_REF` 区分坏句柄/错 tag，但涉及闭集/ABI）。
15. 术语打印/规范化/η 扩展/累积性等，按 lv-MPS 模型需求排期。

### 8.3 需要所有者（用户）决策的事项

1. **CIC 嵌入/分发形态**：vendored 源码（非 `external/`，经批准）还是 pin 源码/制品构建；是否接受 Apache-2.0 NOTICE/第三方声明；lv-MPS 整体许可如何声明。
2. **CIC 固定版本/升级策略**：pin commit `3f81a32` 或更新；更新是否触发所有类型重验/新类型版本；CIC 变更由谁批准、如何做 A0–A3。
3. **CIC 是“内核材料判定插件”还是“固定点内建实现”**；是否接受本报告 §5 的机制内核边界与插件清单。
4. **基础类型集合与 CIC 模型范围**：内存/CPU/GPU/其他资源/可访问范围/所有权的具体类型与最小模型；哪些未建模残留可接受；由谁编写/批准基础模型与检查器。
5. **规范模型编码/哈希算法/版本策略**：自建编码的 schema/算法；类型版本是否包含模型范围/检查插件依赖；CIC commit/config 是否纳入版本或仅证据/缓存键。
6. **约束证明义务**：哪些约束必须以 CIC 证明项作为数学依据；哪些由受信检查插件计算/声明；未建模/未证明项如何阻断或登记；不允许假通过。
7. **预算/重试/性能策略**：默认 fuel/深度（128）/最大重试/workspace 上限；是否允许为特定类型重编/离线；CIC 更新是否可改变判定结果的处理。
8. **检查插件 ABI/最小预算**：半内核检查插件接口、预算声明、装载/依赖/根校验、CIC 与检查插件职责边界；基础检查插件的最小性能测试口径。
9. **类型/约束失败语义**：CIC 判定失败/未判定映射到 lv-MPS 错误/准入/故障事实的最终口径；检查插件超预算/缺失是 PROBLEM 还是 UNDECIDABLE（准入均阻断）的登记方式。
10. **谁提供证明/模型**：类型权威/用户/离线工具/自动生成器；CIC 不提供证明搜索；需要明确“没有证明项”的模型是否只能作为未建模近似并如何登记。

---

## 9. 集成风险与测试建议

### 9.1 风险登记

| # | 风险 | 影响 | 触发/证据 | 缓解/检测 |
|---|---|---|---|---|
| R1 | 句柄跨 arena/pool 混用或翻译错 | 误判/接受非法项/崩溃（内核不检测） | 同数值句柄不同项；arena 重建 | 适配层唯一翻译；映射表带 arena gen/版本；禁止句柄外泄/持久化；跨 arena 重建项；测试隔离/重建 |
| R2 | 三态折叠错误（INC↔NO/YES；忽略 `has_err`） | 拒绝合法或接受非法；违反 D13/MPS-41 | `lz2_v_err` 返回 INC+err；`conv_rpi` 的 NO；`struct_eq` 0 歧义 | 集中映射函数；先判 has_err/cut；不直接用 rpi/struct_eq 作否定；真值表测试+变异对照 |
| R3 | `spent`/预算误解；`CUT_DEPTH` 无限重试 | 资源耗尽/不终止/误判 | `conv` spent 不完整；`fuel.depth` 无效；depth 编译期 128 | 记录实际输入预算；按 cut 分类；depth 不靠 fuel 重试；上限/超时+故障事实；测试边界 |
| R4 | 共享 CIC 实例/池/arena 导致数据竞争 | 静默错误/内存破坏 | `const` pool 查询惰性写索引；无锁；多线程 | 每 worker 独立实例；不共享；单写者注册；线程/TSan 测试（注明 TSan 局限） |
| R5 | 脏缓冲/未初始化/保留 cid/池容量 | 假错/句柄冲突/容量拒绝 | 探针 cid=4 → BAD_REF；默认 kind 1..13；pool cap 实际 1M；脏内存历史 | placement_new/清零；cid 分配避开 1..13；cap 规划；初始化失败测试 |
| R6 | 缓存/快照漂移与陈旧 verdict | 旧绑定/旧 CIC 下复用错误证据 | CIC commit/config/模型/检查插件变更；缓存键缺字段 | 完整缓存键；加载校验表示/依赖/来源；同输入/版本字节比对；CIC 更新全失效/重验；快照只追加 |
| R7 | 持久化 CIC 句柄/指针/obj save 流 | 恢复后错项/失效 | `lz2_obj_save` 遇 kind 拒绝；句柄 arena 局部 | 只持久化规范模型/hash/记录；适配层重建；禁止 `lz2_obj_save` 作类型快照；恢复测试 |
| R8 | 模型/证明超出 CIC 能力却假称已证 | 假通过/错误安全声明 | Fix wf/带索引归纳/嵌套正性/算术/行为；CIC 仅检查证明项 | 模型范围/残留登记；不支持项阻断/提案；不接受“未判定”为通过；测试边界与负例 |
| R9 | CIC 测试/文档漂移/CI 失败 | 误以为内核全绿；阻塞 Linux 验收 | 132 文件 vs 131/128/125；POSIX 编译失败；计时波动 | 以实际 CI 为准；CIC 所有者修复；lv-MPS 独立验收；记录版本/环境/命令 |
| R10 | 许可证/版权/NOTICE 不清 | 发布/合规阻塞 | Q1/Q2；无 NOTICE；lv-MPS 许可待定 | 所有者确认；第三方声明/许可证文本；来源/digest 清单 |
| R11 | 类型-检查插件依赖与构成不对应/自证环 | 无根/循环/绕过检查 | 依赖多边/少边；候选自批；无根 | 注册期图比对/闭合/无环/根检查；候选不自证；拓扑装载；无部分发布；负例/变异 |
| R12 | 检查插件超预算/分配/阻塞/系统调用/失效 | 热路径不确定性/安全边界破坏 | 用户检查插件不守预算；基础检查器性能 | 预算/ABI 强制；基础检查器最小测试；超预算/缺失不通过；默认处置；故障事实 |
| R13 | 模型/检查插件跨版本静默替换或旧实例漂移 | 旧实例语义变化/恢复不一致 | 类型版本/检查插件变更；缓存/交接 | 新版本规则；旧实例固定；交接兼容/重新分类/重授权；快照/恢复同绑定；不静默跨版本 |
| R14 | 基础类型模型过强/过弱或与检查器不一致 | 假安全/误拒 | 模型近似/残留未登记；模型-检查器对应缺失 | 最小根集合；模型范围/抽象/残余显式；模型↔检查项映射；验证/对抗测试；不把模型当行为证明 |
| R15 | 资源/内存上限（arena/table/pool）低估 | 大模型失败/拒绝服务 | table cap 65536；深度 128；pool 1M | 规模预算/离线路径；失败关闭并报告；容量测试；不静默截断 |
| R16 | 未分类缺陷（CUT_UNKNOWN/INTERNAL）被吞 | 静默错误/假通过 | 未映射错误码；内部不变量破坏 | 失败关闭+FaultRecord；映射表全覆盖；fuzz/畸形输入；不得归为普通未判定 |
| R17 | 权限/模式/授权与类型判断混淆 | 检查插件/模型被当授权；非受限洗白 | 类型层与运行层边界；句柄模式 | 明确职责；检查插件不执行约束；模式/授权独立记录；调用门强制；测试 CIC/检查器无法放行 |

### 9.2 测试与验证建议（按层）

**A. 适配层/编解码/身份（无 CIC 语义也可测）**

1. 规范编码确定性与 round-trip：同一模型多次编码字节相同；不同进程/构建相同；解码-重编码不变；版本/长度/字段校验；未知/重复/缺字段拒绝。
2. 内容哈希：改一个字段（模型/范围/检查绑定/构成/依赖）→ hash 必变；名字/顺序不改变语义的项按约定处理；不同编码版本不碰撞；算法/版本进哈希前域。
3. 句柄边界：同数值跨 arena 的项被适配层视为不同；arena 重 init 后旧映射/旧缓存失效；pool reset/回收后旧 handle 失效；跨进程/重启恢复不依赖句柄；映射表清理/无泄漏。
4. cid 映射：避开 1..13；重复/缺失/循环拒绝；声明/查找/回收；大量常量稳定性。
5. arena/pool 尺寸：`LZ2_ARENA_MIN` / `pool_bytes` 边界；刚好够/少 1 字节；table cap；pool cap 边界（含 1M 附近）；未对齐/重叠/脏缓冲；失败后状态可用于后续/不半初始化。
6. 模型规模：最大声明数/表元素/深度边界；超限返回明确资源错误并阻断；记录实际用量。

**B. CIC 判定适配与三态映射**

7. 真值表：对每个 `kind/has_err/cut/err` 组合构造测试（含 `lz2_v_err` 各码、`CUT_UNKNOWN`、`STUCK`、`BAD_REF`、`ARENA_FULL`、`DEPTH`、`LOOKUP`、`RESOURCE`、`LEVEL`）验证映射与动作；**禁止** INC→NO/YES、has_err 忽略、UNKNOWN 当普通未判定。
8. 证明/模型正例：Sort/Pi/Lam/App/LetIn/Ind/Construct/Case 的基本检查；递归归纳（Const 约定）与 resolver；非递归 Ind；posititivity OK/负位置/嵌套/带索引（预期 UNKNOWN 拒绝）；Fix 哨兵/真 wf（预期 INC）；η 等价；R-PI（经 `lz2_check`）；层级规则。
9. 负例：类型不匹配、坏 de Bruijn、未声明 Const、坏引用、错误目标、缺失 resolver、超出深度、fuel=0、arena 满、table 满、bad handle；精确断言拒绝原因/cut/err；不得把崩溃/超时/信号当“成功拒绝”。
10. 预算：`CUT_FUEL` 重试有界（记录尝试/消耗）；`CUT_DEPTH` 不可靠 fuel 重试；`spent` 不被依赖；`LZ2_CUT_UNKNOWN` → 故障事实；预算策略/缓存键一致性。
11. 缓存：同键命中/不同键不命中；CIC commit/config/预算/检查插件/依赖任一变化失效；损坏/篡改/旧版本缓存拒绝；缓存不覆盖快照；同输入/版本不一致隔离并报告首个差异。
12. 恢复：快照→重建→重验；CIC/检查插件/依赖缺失→阻断；旧实例固定；新版本/新代；不复活任务授权；缓存丢弃重建；恢复失败保留责任/故障事实。
13. 多实例/并发：每线程独立实例；共享实例应被禁止/检测（由适配层封装强制）；并发注册单写者；池/缓存无交叉污染；长时间 churn/GC（arena 重置、pool 回收）无泄漏/句柄复用错误。TSan/ASan 条件允许时跑并注明限制。

**C. 类型注册/检查插件/装配（MPS-41–44 对应）**

14. MPS-41：类型注册必须绑定 CIC 模型 + 检查插件；模型缺失/不可用/检查插件缺失/未授权/版本不符→阻断；模型范围/抽象/残余可追溯；满足→继续；不满足/未判定→按策略处理；验证 CIC 不检查行为/命题兑现（行为不符但模型/检查通过的例子，说明残余由运行时/H1 承担）；基础类型/检查插件根与用户类型无根/自证/互证环负例。
15. MPS-42：模型/检查插件/构成/依赖任一变更→新类型版本；旧实例固定旧版本；快照/恢复同绑定；CIC commit/config 变化→重验/失效/阻断（按决策）；缓存与快照一致性；回滚保留旧代。
16. MPS-43：检查插件依赖与构成对应（多边/少边/版本不符/环/无根拒绝）；拓扑装载顺序；缺失阻断；基础检查插件无堆分配/无阻塞/无系统调用/有界步数（可用拦截/统计/超时测试）；超预算/缺失/不可用→不通过；装配/发布前核验类型/授权/处置/模式绑定；未完成不发布/不产生效果/不部分可见。
17. MPS-44：约束执行独立于类型：构造“检查插件判满足但约束越界”与“检查插件判不满足/未判定”的样例，验证内核边界仍阻断/终止/报告；用户处置插件不能放行/豁免/删除故障事实；失效退回默认；CIC/检查插件不写业务效果、不终止执行；行为残余由运行时/测试/对抗审核承担。
18. 类型/检查插件自证/互证：候选新规则/新检查插件不得验证/批准自身；旧规则检验候选（内核/基础材料更新路径）；失败/撤回保留旧代；无部分发布（P-011）。
19. 依赖/协议/分类联动：类型版本变更触发受影响协议/候选重分类；不自动允许热替换；重新分类≠授权更新；旧实例/旧绑定不静默跨版本（P-007/§5.4）。
20. 基础类型专项：内存/CPU/GPU/范围/所有权模型正例/负例；可访问范围越界、所有权转移/借用、跨域/独立授权；模型未覆盖项显式登记；基础检查器与模型对应；基础类型不可用户替换/仅内核更新路径。

**D. 独立验证与证据口径**

- 测试实现与测试预期分离；至少一组合法对照、一组定向违规、一组单点变异；违约样例必须可失败（CIC 的自述经验：约 81% 判据无违规对照的历史教训）。
- 精确校验错误码/原因/退出值；超时/信号/无法启动不算成功拒绝（AGENTS §8）。
- 所有证据记录：版本/commit、CIC commit/config、环境、命令、输入、预算、预期、观察、偏差、未覆盖；落盘 `audit/verification/` 或 `audit/implementation/`（本次审计仅报告）。
- 不把本报告或 CIC 测试套件结果当作 MPS-41–44 通过；需在 lv-MPS 构建/测试中按上述用例执行并独立复核。
- Linux 验收在 WSL Ubuntu 独立构建目录；CIC 测试修复前后的口径都要记录（当前：1 编译失败；加宏后并发波动；隔离 3×14/14）。

---

## 10. 实施路线与交付物建议

| 阶段 | 交付 | 验收要点 |
|---|---|---|
| P0 决策/提案 | P-013+（机制内核边界、判定器接口、CIC 嵌入/基础类型/许可/版本）；对 CIC 所有者的接口/修复提案；APR | 所有者确认；CIC 侧 P0 修复/承诺；无未决阻塞 |
| P1 机制内核 | arena/句柄/调用门/判定器接口/启动与信任根/统一三态信封；最小探针 | 固定点边界/不变量测试；无策略/无 CIC 依赖；失败关闭；可重入/失败路径 |
| P2 CIC 适配/判定插件 | 规范模型 codec/hash；CIC 项构造/预算/三态/缓存/恢复；类型记录 CIC 证据；Linux CI | 编码/句柄/三态/预算/恢复/负例/变异；CIC commit/config 记录；不泄露句柄 |
| P3 基础类型/检查插件/注册装配 | 基础类型 CIC 模型+基础检查器；类型注册/依赖/根/自证/快照/装配前核验 | MPS-41–43 关键负例；基础检查器最小预算；无部分发布；拓扑/环/根 |
| P4 其余内核插件/用户类型/验收 | 约束/所有权/准入、效果/outbox/恢复、协议系统/模块组、桥/调度；用户类型/检查插件；MPS-41–44 证据与独立验证 | 全链路正/负/并发/恢复/故障；独立验证；未覆盖显式；不宣称旧测试=通过 |

**本阶段不做**：不改源码、不改 `external/`、不提交/推送、不开始实现；由 lead 汇总 P-013+/APR 后统一审核与重构。

---

## 附录 A：CIC 关键 API/常量速查（本次核对）

| 项 | 内容 | 位置 |
|---|---|---|
| Arena | `lz2_arena_init`、`LZ2_ARENA_MIN(term_cap)`、`lz2_arena_gen`、`lz2_arena_rewind`、`lz2_arena_invariant` | `term.h` |
| Term handles | 32-bit 1-based；`LZ2_TERM_NONE=0`；构造子 11 个；table 1-based | `term.h` |
| Table | `lz2_table_new/fill/len_ex/get/view/discard`；表区 `LZ2_TABLE_ARENA_CAP=65536` | `term.h`、`config/limits.h` |
| Errors | `lz2_err` 闭集；`lz2_err_name`；`LZ_E_ARENA_FULL/ALIGN`、`BAD_REF`、`BAD_DEBRUIJN`、`STUCK`、`OBJ_*`、`OM_*`、`INTERNAL` | `term.h` |
| Verdict | `lz2_verdict`；YES/NO/INC；`cut`；`lz2_v_err` 返回 INC+has_err | `term.h`、`term.c` |
| Fuel | 默认 `red=100000`、`depth=128`；`LZ2_MAX_STRUCT_DEPTH=128`；`fuel.depth` 仅 whnf 有效 | `whnf.c`、`config/limits.h`、`docs/02` |
| Conv | `lz2_conv`、`lz2_conv_core`、`lz2_conv_rpi`（NO=规则不适用）、`lz2_conv_tristate` | `conv.h` |
| Infer | `lz2_infer(_r)`、`lz2_check(_fuel)`、`lz2_is_prop`、`lz2_check_args_against_sig`、`lz2_resolver` | `infer.h` |
| Kernel flow | `lz2_kernel_sizeof/placement_new/init`、`check/infer/conv`、`set_fuel/fuel_spent`、`theta_depth/delta_depth` | `kernel_flow.h` |
| Env | `lz2_env`（get_type/get_body/is_transparent/get_height）；`LZ2_LOOKUP_OK/NO_BODY/MISSING` | `whnf.h` |
| Obj env | `lz2_env_obj_ctx`、`lz2_env_from_obj`、`lz2_obj_kernel_init` | `env_adapter.h`、`obj_flow.h` |
| Pool | `lz2_obj_pool_sizeof/bytes/init`、`LZ2_OBJ_MAX_CAP=1<<24`、索引几何实际 cap ≤ 1<<20、churn=cap×256 | `obj.h`、`obj_limits.h`、`obj.c` |
| Pool kinds/cid | 默认 13 kind；cid 1..13 保留；`lz2_obj_kind_register_defaults`；`lz2_obj_declare`/`bind_const`/`resolve_const` | `obj.h`、探针 |
| Save/load | `lz2_obj_save/load`：term ID 由调用者映射；含 KIND 时 save 返回 `LZ_E_BAD_REF` | `obj.h` |
| Positivity | `lz2_check_positivity(_c/_backfilled)`；`lz2_declare_inductive(_c)`；indexed→UNKNOWN | `posjudge.h`、`sig.h` |
| Eta | conv 中 `lz2_eta_contract` 参与；无完整 normalize 接口 | `conv.c`、`posjudge.h` |
| Term printer | 未实现/未导出（`lz2_term_str` 仅注释） | 源码核对 |
| Test-only | `LZ2_TEST_BUILD`（`theta_sizeof/placement_new`、`struct_eq_slow`、`name_eval`、`testif`） | `theta.h`、`term.h`、`name_eval.h` |

## 附录 B：本次审计命令与结果（可复跑摘要）

~~~text
# 1) 复制（只读源 → /var/tmp；不写 external）
cp -a external/level-cic-kernel/{src,tests,tools,Makefile} /var/tmp/cic-audit/

# 2) 生产编译（无测试宏）
cd /var/tmp/cic-audit
gcc -std=c11 -O2 -pedantic -Wall -Wextra -Isrc -c src/*.c
# 结果：20 个 .o，无警告

# 3) 同官方 flags 的完整测试（10 并发，/var/tmp/cic-audit-par）
#    结果：131 通过 / 1 编译失败（test_obj_locate_scale_class.c：
#    clock_gettime/CLOCK_MONOTONIC 未声明；-std=c11 下缺 _POSIX_C_SOURCE）

# 4) 加 -D_POSIX_C_SOURCE=200809L 后
#    结果：并发负载下该测试 PASS 12/14（违规样例计时对照失败）；
#    隔离顺序 3 次：PASS 14/14

# 5) 嵌入探针（/var/tmp/cic-audit/embed_probe）
#    arena_init=0；kernel_init=0；check(Sort0:Sort1)=YES spent=7；
#    fuel=0 → INC/CUT_FUEL；declare_const cid=4 → BAD_REF(17)；
#    cid=100 → OK(handle=14)；conv/infer/check 透明常量均 YES；
#    conv(Const100,Sort0) spent=0；delta_depth/theta_depth=0
~~~

## 附录 C：与 D13/提案条款对应索引

- 类型 = CIC 模型 + 检查插件；类型只判断；约束执行独立：D13 §5.1/§5.4/§6.3/§9.5、P-006、MPS-41–44。
- 类型/检查插件根、禁止自证、装配前核验、无部分发布：D13 §5.3/§5.4、P-011、MPS-19/41/43。
- 内核/半内核角色、独立授权、故障默认/替换、恢复绑定：D13 §9.5、§10.6、P-007、MPS-45–49。
- 固定点/内核插件化/git/自举：D13 §18.1/§18.2、P-002、P-011。
- 存储/恢复/outbox/关键绑定/故障事实：D13 §12.1–§12.5、P-008、MPS-50–54。
- 约束模式/默认禁止/信任隔离：D13 §6.7/§11、P-008/P-010。
- 证据口径：D13 附录 C.2；AGENTS §8/§10；本报告不构成 MPS 通过证据。


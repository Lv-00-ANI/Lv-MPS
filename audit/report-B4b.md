# report-B4b · 资源池（Poolable 谓词 + 句柄颁发校验 + 四条 E_POOL_* 码）

| 字段 | 值 |
|---|---|
| `package` | B4-b 资源池：实现 `src/kernel/pool.h` 全部函数（规格 §4.5 / §7.3 / §7.4 / §14.7） |
| `论域版本` | `DOMAIN-1`（audit/domain-registry.md；规格 LV-MPS-ENG-SPEC-001@v1.2） |
| `可写文件` | 实际改动 15 个文件（逐个）：<br>src/kernel/pool.c<br>tests/unit/test_pool.c<br>tests/negative/neg_pool_aba.c<br>tests/negative/neg_pool_create_bounds.c<br>tests/negative/neg_pool_epoch.c<br>tests/negative/neg_pool_full.c<br>tests/negative/neg_pool_gone.c<br>tests/negative/neg_pool_hot_path_alloc.c<br>tests/negative/neg_pool_not_poolable.c<br>tests/negative/neg_pool_redeclare.c<br>tests/negative/neg_pool_truncation.c<br>tests/negative/neg_pool_tri_downgrade.c<br>tests/negative/neg_pool_undeclared.c<br>tests/negative/neg_pool_validate_mutates.c<br>audit/report-B4b.md |
| `命令` | 1) `mingw32-make clean test`（工作目录 `C:\Users\xingg\Desktop\lv-MPS`，有构建锁；最终一次在含 B4-a 的集成树上执行）<br>2) 变异测试（临时工作区 `%TEMP%\b4b-mut`，不入仓）：对 `src/kernel/pool.c` 的副本施加单点变异 → `cc -std=c17 -O2 -Wall -Wextra -Werror -Wswitch-enum ... -Isrc -c mut_pool.c` → 链接 `tests/unit/test_pool.c` 与配对/对照负例 → 用未变异副本做基线。仓库源码零改动，变异前后 `pool.c` sha256 均为 `EB39FD03EA4C6B99455091C1D6D2ABC2B3EBEDDD7372F13F45F1476014D7A5E4` |
| `退出码` | `0`（最后一条命令 `mingw32-make clean test`；shell `$LASTEXITCODE = 0`） |
| `产物证据` | 日志尾部关键行（文件 `%TEMP%\b4b-final.log`，最后写入 2026-12-09 03:16:41）：<br>`test_pool: 14443 checks passed`<br>`[negative] tests/negative/neg_pool_gone.c`<br>`  OK: failed as expected`<br>`[negative] tests/negative/neg_pool_truncation.c`<br>`  OK: failed as expected`<br>`[negative] tests/negative/neg_pool_validate_mutates.c`<br>`  OK: failed as expected`<br>`[all tests passed]`<br>12 个 pool 负例全部 `OK: failed as expected`<br>产物时间戳：src/kernel/pool.c @ 2026-12-09 02:33:11 size=17862；tests/unit/test_pool.c @ 02:36:52 size=33030；build/liblvmps.a @ 03:15:31 size=569176；build/test_pool.exe @ 03:15:44 size=403156；build/neg_pool_*.exe（12 个）@ 03:16:14–03:16:19 size 294843–296863 |
| `不变量覆盖` | **I2（界内；载体：`pool.c: lv_pool_lookup` 的内部结果枚举；判法：STALE_ARG/BOUNDS/ABSENT/RETIRED/GEN 一律映射 `E_STALE_HANDLE`，NULL 池/句柄、伪造句柄、64 位超大 rid 均只返回错误码不崩溃）**；§7.3 三重校验（载体：`lv_handle{pool_epoch,resource_id,gen,type}` 对槽位 `{live,gen}`；判法：存在 ∧ epoch 匹配 ∧ gen 匹配才 `LV_OK`）；§7.4 池重启隔离（载体：`handle.pool_epoch` vs `pool.epoch`；判法：新池同 rid/gen 的旧句柄必须 `E_POOL_EPOCH`）；§14.7 四码分开发射（载体：`pool.c` 的四个 `return` 分支；判法：四码各有必须失败样例，见下表）；§13.0 三态不降格（载体：`lv_pool_is_poolable` 返回值；判法：未声明/池不可达→`TRI_UNDECIDABLE`，已声明缺谓词→`TRI_PROBLEM`，三谓词全真→`TRI_LEGAL`）；§13.2 判据 3（未知可以拒绝、不可以放行：`acquire` 对未声明类型发射 `E_NOT_POOLABLE`）；§7.7 热路径零分配（载体：`arena_used` + 源文件声明；判法：acquire/release/validate/declare/destroy 前后 `lv_arena_used` 不变，`pool.c` 中 malloc/calloc/realloc/free 调用 0 处、不包含 `<stdlib.h>`）。<br>**界**：单线程、单进程内存记账层；池不持有真实资源；代际级联（父→派生）与跨进程/崩溃恢复不在本包界内（见「未完成」）。 |
| `违规样例` | 12 个必须失败样例（逐个列出；`mingw32-make test` 全部报 `OK: failed as expected`）：<br>neg_pool_not_poolable.c — R1：已声明但缺 queryable/releasable/serializable 任一谓词的类型仍可入池<br>neg_pool_undeclared.c — R2：未声明类型被默认可入池（并把三态查询降格）<br>neg_pool_tri_downgrade.c — R3：is_poolable 三态映射降格/顶替（未声明→PROBLEM/LEGAL、池不可达→给出结论）<br>neg_pool_full.c — R8：容量满仍准入（静默截断/淘汰）或用 `E_ARENA_FULL` 顶替 `E_POOL_FULL`<br>neg_pool_aba.c — R5/R6：复用槽位 gen 不递增、ABA 旧句柄归还新资源、二次归还<br>neg_pool_epoch.c — R7：跨池/池重启旧句柄被接受，或 epoch 码与 stale 码双向混用<br>neg_pool_gone.c — R9：destroy 后 acquire/release/validate/declare 仍成功或错误码被顶替<br>neg_pool_validate_mutates.c — R10：validate 消耗/改变资源状态（验过=取过）<br>neg_pool_redeclare.c — R11：冲突重声明被接受（类型标签静默改判）<br>neg_pool_create_bounds.c — R12：容量 0/超 20 位上限/arena 不足仍产出（半成品）池<br>neg_pool_truncation.c — R14：64 位 `resource_id` 被截断成 32 位后误中真实槽位（位宽压缩必须显式拒绝）<br>neg_pool_hot_path_alloc.c — R13：热路径从 arena 分配（`arena_used` 增长） |
| `未完成` | 1) **代际级联（父句柄→派生句柄）未实现**：`pool.h` 冻结接口没有父句柄参数，池只能做「平表 + 槽位 gen」；B1 台账把代际级联排到 B4，但 B4-b 的写区不含接口头，故无法在不改头的前提下落地派生入口。若需要，应由协调者扩 `pool.h`/`handle.h` 并登记 spec-gap（不在本包写区）。<br>2) **未与 registry 的 END_POOL 处置对接**（§7.2「声明放资源池」= 从登记表转移到池）：`registry.h` 的 `lv_reg_end` 只返回 `lv_end_record`，`pool.h` 没有「接收转移」入口；跨层对接留给集成层（B5/B7），本包只实现池自身。<br>3) **单线程假设**：`live/free_head/gen` 更新无锁；线程模型未定（collab-ledger 开放决策 ③）。<br>4) **池不持有真实资源、不做跨进程/崩溃恢复**：§7.4 的「池 = 独立进程、崩溃后重启」只实现其代际语义（epoch 隔离）；进程隔离与资源重建属 B7。<br>5) **未更新 `audit/error-code-registry.md`（协调者写区）**：四个码现状态为「未发射（已排期 B4）」，请改为「已发射」，发射点写 `kernel/pool.c`：`E_NOT_POOLABLE`（acquire 类型门）、`E_POOL_FULL`（acquire 容量门）、`E_POOL_EPOCH`（lookup epoch 分支）、`E_POOL_GONE`（四项操作的池可达判定）。<br>6) **未写 `audit/debt.md`（协调者写区）**：建议条目债更新 —— ① 代际级联（池侧仍无派生句柄入口）；② END_POOL 转移入口（集成层）。<br>7) **规格缺口建议（请协调者登记 audit/spec-gaps.md）**：① `lv_pool_declare_type` 无「声明容量」参数（实现取常量 64，满→`E_ARENA_FULL`）；② 池容量上限未写（实现沿用 D03 §4.2 的 20 位对象索引口径 0xFFFFF，超限 create→NULL）；③ destroy 后查询函数语义未写（实现归零）；④ epoch 取值域未写（实现不设限，含 0 与 UINT64_MAX）；⑤ 同 epoch 两池在字段层不可区分（与 G9 同源，调用方义务）。<br>8) **开放问题 §18 第 8 项（池容量满策略：拒绝/淘汰/告警）未完成**：本包按派单选「拒绝」（`E_POOL_FULL`，不淘汰、不告警）；告警通道未实现，待压测后裁决。<br>9) **文档编号不一致（未改共享头）**：`pool.h` 头注释与派单引用「Poolable 谓词（规格 S6.3）」，而规格 v1.2 中 Poolable 定义在 **§4.5**（§6.3 是「子集判定」）；本报告按 §4.5 引用，头文件按冻结纪律保持原样。 |
| `降级说明` | 1) **容量上限 0xFFFFF（规格未写）**：采用 D03 §4.2 / `handle.c` 的 20 位对象索引口径，`create` 对 0 与超限显式返回 NULL（不静默截断）；`0xFFFFF * sizeof(slot) = 16 MiB`，任何 32/64 位平台都不溢出 size_t，故不另设乘法防护分支。若认定池不应受该限制，删掉该 check 即可回退（单点、可测，见 M10）。<br>2) **类型声明表容量 64（接口无参数）**：取与模块组协议集同量级的显式常量上界；满且是新类型 → `E_ARENA_FULL`（「登记表容量满」的既有口径，见 error-code-registry.md），原子拒绝、不淘汰既有声明；不是 `E_POOL_FULL`（那是池资源槽位满）。<br>3) **epoch 不强制非零/唯一**：最小性 —— 伪造零句柄已被 `resource_id==0` 与 `gen==0` 挡住，再加禁令推不出新性质；「一个 epoch 只对应一个池实例、重启换新 epoch」是调用方义务（`pool.h` 第 18 行契约，G9 同源）。<br>4) **未声明类型与已声明缺谓词都发射 `E_NOT_POOLABLE`**：准入是二值栅栏；三态差异保留在 `lv_pool_is_poolable`（UNDECIDABLE vs PROBLEM）。依据 §13.2 判据 3「未知可以拒绝、不可以放行」——不是把 UNDECIDABLE 降格成 PROBLEM，因为查询侧没有降格。<br>5) **`handle.type` 不参与有效性判定**：§7.3 的三条校验是「存在 + epoch + gen」；type 是**不透明标签**（collab-ledger B1 裁决 2），池不做闭集校验。改 type 标签不影响 release/validate（见单测），如需「类型不符」须另立判据（会与句柄表语义分叉）。<br>6) **`release` 的 epoch 判定先于 rid 界内**：跨池/池重启句柄（哪怕 rid 越界）必须得到 `E_POOL_EPOCH` 而非 `E_STALE_HANDLE`（派单要求两机制可分辨）；代价是全零伪造句柄（epoch=0）在非零 epoch 池上得到 `E_POOL_EPOCH` 而非 `E_STALE_HANDLE`（其 epoch 确实不符，语义成立；epoch 正确的伪造句柄仍得 `E_STALE_HANDLE`）。<br>7) **destroy 不释放 arena 内存、不清 epoch 字段**：只置 `destroyed` 并清空 `live`/空闲链，使池对象仍可读（「销毁后不崩溃」的载体）；池对象所在内存必须活到最后一次池调用之后（见「会破坏的三种情况」3）。<br>8) **池不可达时查询返回 0**（`in_use/capacity/epoch`）：uint 返回无法表达错误；0 是中性「无池」值，`epoch != 0` 可作存活判据。若要求「销毁后仍可读历史容量」，需改契约（接口头冻结，未改）。<br>9) **`create` 失败会留下已分配的 arena 记录**（arena 不可回收，与 `handle.c` 同）：调用方整块 `lv_arena_reset/destroy` 回收；池不持有 arena，`destroy` 不释放它。<br>10) **类型身份只绑定一次**（同值幂等 LV_OK / 异值 `E_TYPE_MISMATCH`）为规格未写的策略选择：理由是避免「已入池对象的准入状态被事后改写」；若允许改判，须同时定义已发句柄的处置，规格未给。<br>11) **「不可变对象」不适用于池**：池是状态机式资源管理器，`pool.h` 无「修改产生新池」形态；不可变纪律落在 B4-a 约束集（`lv_cs_merge` 输出新对象）。<br>12) **单线程**：与 `handle.c` 一致；并发语义未定义（见「会破坏的三种情况」2）。 |

## 四条 E_POOL_* 码的发射点与可分辨性（派单硬要求）

| 码 | 发射点（`src/kernel/pool.c`） | 必须失败样例 | 为什么不能合并 / 可分辨性证据 |
|---|---|---|---|
| `E_NOT_POOLABLE(43)` | `lv_pool_acquire`：`lv_pool_type_admissible` 为假（未声明 或 三谓词缺一） | neg_pool_not_poolable.c<br>neg_pool_undeclared.c | 与满池分开：`test_acquire_failure_atomicity` 断言「满池 + 坏类型」先报 43 而非 42；M1 只删除类型门即让该码消失 |
| `E_POOL_FULL(42)` | `lv_pool_acquire`：空闲链空且 `used == capacity` | neg_pool_full.c | 与 `E_ARENA_FULL(51)` 分开：负例显式断言不得返回 51；M7 把满池分支改成静默复用槽位后负例观察到违规 |
| `E_POOL_EPOCH(41)` | `lv_pool_handle_lookup`：`h->pool_epoch != p->epoch` | neg_pool_epoch.c | 与 `E_STALE_HANDLE(10)` 双向分开：负例断言「跨池/池重启→41」且「同 epoch 旧 gen→10」；M2（删 epoch 检查）与 M3（41 改成 10）分别被该负例抓出 |
| `E_POOL_GONE(40)` | `acquire/release/validate/declare_type` 的池可达判定（`p == NULL || p->destroyed`） | neg_pool_gone.c | M5 只删除 acquire 侧销毁检查，负例即观察到「销毁后仍准入」 |

## 接口覆盖（pool.h 全部 10 个函数）

| 函数 | 单测（tests/unit/test_pool.c） | 必须失败样例 |
|---|---|---|
| `lv_pool_create` | test_create_bounds_and_queries / test_max_capacity_boundary | neg_pool_create_bounds |
| `lv_pool_declare_type` | test_declare_predicates / test_declare_identity_and_table_capacity | neg_pool_redeclare / neg_pool_not_poolable |
| `lv_pool_is_poolable` | test_declare_predicates / test_destroy_semantics | neg_pool_tri_downgrade / neg_pool_undeclared |
| `lv_pool_acquire` | test_acquire_fields / test_acquire_failure_atomicity / test_capacity_full_no_eviction | neg_pool_full / neg_pool_not_poolable / neg_pool_undeclared |
| `lv_pool_release` | test_release_reuse_gen / test_aba_old_handle_rejected / test_double_release | neg_pool_aba / neg_pool_truncation |
| `lv_pool_validate` | test_validate_no_take / test_null_and_corrupt_robustness / test_epoch_priority_and_no_truncation | neg_pool_validate_mutates / neg_pool_truncation |
| `lv_pool_destroy` | test_destroy_semantics | neg_pool_gone |
| `lv_pool_in_use` / `lv_pool_capacity` / `lv_pool_epoch` | test_create_bounds_and_queries / test_destroy_semantics / test_max_capacity_boundary | neg_pool_gone（销毁后归零） |

单元测试共 **14443 条断言**（`test_pool: 14443 checks passed`）。

## 规则 → 单测 → 违规样例 对照

| 规则（编号） | 规格/契约 | 单测函数（tests/unit/test_pool.c） | 必须失败样例 | 变异 |
|---|---|---|---|---|
| R1 Poolable = queryable ∧ releasable ∧ serializable，缺一不可 | §4.5 | test_declare_predicates | neg_pool_not_poolable | M1 |
| R2 未声明 ≠ 默认可入池（准入拒绝）；三态查询 = UNDECIDABLE | §4.5 / pool.h / §13.0 | test_declare_predicates / test_declare_identity_and_table_capacity | neg_pool_undeclared | M1 / M9 |
| R3 三态不降格（LEGAL / PROBLEM / UNDECIDABLE） | §13.0 | test_declare_predicates / test_destroy_semantics | neg_pool_tri_downgrade | M9 |
| R4 acquire 颁发句柄：`pool_epoch` 盖戳、`resource_id` 1-based、`gen` 从 1 起 | §7.3 / pool.h | test_acquire_fields | neg_pool_epoch | M2 |
| R5 release 后同槽复用、gen 必须递增（防 ABA） | §7.3 | test_release_reuse_gen / test_aba_old_handle_rejected / test_many_cycles | neg_pool_aba | M4 |
| R6 release 已归还的句柄 → E_STALE_HANDLE（不重复入空闲链） | pool.h | test_double_release / test_capacity_full_no_eviction | neg_pool_aba | M4 |
| R7 池 epoch 不符 → E_POOL_EPOCH（≠ E_STALE）；epoch 先于 rid 界内；池重启隔离 | §7.4 / 派单 | test_epoch_mismatch_across_pools / test_epoch_priority_and_no_truncation | neg_pool_epoch | M2 / M3 |
| R8 容量满 → E_POOL_FULL（≠ E_ARENA_FULL），不静默截断、不淘汰、失败不写半成品句柄 | 派单 / pool.h | test_capacity_full_no_eviction / test_acquire_failure_atomicity | neg_pool_full | M7 |
| R9 destroy 后所有操作 E_POOL_GONE、查询归零、重复 destroy 不崩溃 | pool.h | test_destroy_semantics | neg_pool_gone | M5 |
| R10 validate 只验不取（不消耗、不改 live/gen） | pool.h | test_validate_no_take | neg_pool_validate_mutates | M6 |
| R11 类型身份只绑定一次：同值幂等 / 异值 E_TYPE_MISMATCH / 声明表满 E_ARENA_FULL | 设计选择（降级说明 2/10） | test_declare_identity_and_table_capacity | neg_pool_redeclare | M8 |
| R12 构造边界显式拒绝：容量 0、> 20 位上限、arena 不足 → NULL（不静默截断） | D03 §4.2 口径（降级说明 1） | test_create_bounds_and_queries / test_max_capacity_boundary | neg_pool_create_bounds | M10 |
| R13 热路径零分配（零 malloc / 零 arena 增长） | §7.7 | test_no_alloc_hot_path | neg_pool_hot_path_alloc | M11（复合） |
| R14 空指针 / 伪造句柄 / 64 位超大 rid 不崩溃且不截断（I2） | §14.2 I2 / D03 §4.2 | test_null_and_corrupt_robustness / test_epoch_priority_and_no_truncation | neg_pool_truncation / neg_pool_aba | M12 / M4 |

## 变异测试（判别力）

单点变异（M11 为复合注入，理由见注）：在 `%TEMP%\b4b-mut` 的 `pool.c` 副本上改单点逻辑 → 重编临时目标 → 重跑单测与配对/对照负例。仓库源码未改（变异前后 sha256 均为 `EB39FD03…D7A5E4`）。

| 变异 | 删除/改掉的关键检查 | 单测（FAIL / 14443） | 配对负例（0 = 违规被观察到） | 对照负例（必须仍非 0） |
|---|---|---|---|---|
| M1 | acquire 的类型准入（Poolable 三谓词门） | **17** | neg_pool_not_poolable **exit 0** | neg_pool_full exit 1 |
| M2 | 句柄校验的 epoch 分支（池代际隔离） | **15** | neg_pool_epoch **exit 0** | neg_pool_full exit 1 |
| M3 | `E_POOL_EPOCH` 映射（改成 `E_STALE_HANDLE`） | **11** | neg_pool_epoch **exit 0** | neg_pool_full exit 1 |
| M4 | release 的 gen 递增（防 ABA） | **5009** | neg_pool_aba **exit 0** | neg_pool_full exit 1 |
| M5 | acquire 的池销毁检查 | **2** | neg_pool_gone **exit 0** | neg_pool_not_poolable exit 1 |
| M6 | validate 的只读性（改成消耗：调 release） | **5530** | neg_pool_validate_mutates **exit 0** | neg_pool_epoch exit 1 |
| M7 | 容量满分支（改成静默复用槽 0） | **3498** | neg_pool_full **exit 0** | neg_pool_aba exit 1 |
| M8 | 冲突重声明的拒绝（改成后者赢） | **3** | neg_pool_redeclare **exit 0** | neg_pool_aba exit 1 |
| M9 | 未声明类型的 UNDECIDABLE（降格成 PROBLEM） | **2** | neg_pool_tri_downgrade **exit 0** | neg_pool_epoch exit 1 |
| M10 | create 的 20 位容量上限（显式拒绝） | **1** | neg_pool_create_bounds **exit 0** | neg_pool_aba exit 1 |
| M11 | 热路径零分配（复合：池持有 arena 引用 + acquire 每次 `lv_arena_alloc`） | **5** | neg_pool_hot_path_alloc **exit 0** | neg_pool_full exit 1 |
| M12 | `resource_id` 的 64 位判界（截断成 32 位） | **3** | neg_pool_truncation **exit 0** | neg_pool_full exit 1 |

判读：每条变异都出现「对应单测变红 + 配对负例 exit 0（违规被观察到）」，而对照负例保持 exit 1（失败是定向的，不是把实现整体搞坏）。M10 只有 1 条断言变红，说明「上限显式拒绝」是被精确钉住的一条检查，不是靠其他测试顺带覆盖。
注：M11 无法用单点表达（当前池结构体不持有 arena 引用），故为 3 处插入的复合变异；它证明 `neg_pool_hot_path_alloc` 能真实抓住「热路径分配」这一类缺陷。

## 本设计会破坏的三种情况

| # | 情况 | 破坏机制 | 本设计的边界 / 为什么 |
|---:|---|---|---|
| 1 | **同 epoch 多池，或池重启复用旧 epoch** | 句柄没有「池身份」，只有 `pool_epoch`（G9：同 epoch 两表不可区分）。两个池给同一 epoch 时，字段完全相同的句柄互相通过校验（单测 test_epoch_mismatch_across_pools 明确记录该边界）；重启复用旧 epoch 会让旧句柄「复活」指向新资源 —— 这正是 epoch 机制要防的东西 | `pool.h` 契约：epoch 必须是本池的启动代际、重启必须用新 epoch；本实现不强制唯一（最小性），唯一性由调用方保证。不满足契约时池无法检测 |
| 2 | **并发 / 多线程** | `live/free_head/gen` 更新无锁：两个线程同时 acquire 可能弹同一个空闲槽（颁发两个同槽同 gen 句柄）或撕裂空闲链；destroy 与 acquire 竞争会读写已清空的槽位状态；跨线程可见性无保证 | 单线程假设（与 handle.c 一致；线程模型是台账开放决策 ③）。若要并发，需把 free_head/live/gen 改成原子（acquire 用 CAS 弹链）并定义 destroy 与在途调用的同步协议 —— 接口不变，但语义要补规格 |
| 3 | **把池当资源本体，或 arena 生命周期错配** | 池只做记账：不持有资源指针、不校验外部资源是否真的被释放。release 后调用方继续使用资源、或 destroy 后假设外部资源已回收，池无法发现；另外 destroy 不释放 arena，若调用方先 `lv_arena_reset/destroy` 再调用池函数，池对象内存已失效（UAF），此时「销毁后不崩溃」不再成立 | 界：资源生命周期归调用方，池只保证「句柄账本」；池对象所在内存必须活到最后一次池调用之后（`pool.h` 未写这一条，已登记为降级说明 7 / 未完成 7③）。真实资源的回收、跨进程隔离属 B7 |

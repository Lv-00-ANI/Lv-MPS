# lv-MPS M3.2 MPS-21 单元结构分析服务实现与测试子报告（task-46）

| 项 | 内容 |
|---|---|
| 任务 | task-46（父任务 task-38 / m3-protocol）：实现 `include/lvmps/kernel/unit.h` 的 `lv_unit_ops`（`lvmps_unit_ops_v1`）与 MPS-21 测试 |
| 执行者 | m3-protocol/m3-unit-impl（M3 实现子代理） |
| 日期 | 2026-12-19 |
| 状态 | **实现与 ad hoc 测试完成；未提交、未推送**；官方 `make v111-test` 受构建锁争用及其他 lane 编译错误影响未跑完（见 §6）；官方 runner 对本 lane 26 测试 26/26 PASS |
| 依据 | `include/lvmps/kernel/unit.h`（冻结）；`audit/implementation/v111-m3-unit-report.md`；`audit/implementation/v111-m3-contract-review.md`（lead 冻结裁定 2–6）；D13 v1.11 §3.2/§3.2.1–3.2.4/附录 A.4；`audit/verification/v111/M3/oracle/O8-unit.md` |
| 写区 | `src/v111/kernel/unit/**`、`src/v111/internal/unit/**`、`tests/v111/unit/m3_unit_*`、`tests/v111/negative/neg_m3_unit_*`、`tests/v111/adversarial/adv_m3_unit_*`、`audit/implementation/v111-m3-protocol-unit-subreport.md` |
| 未改动 | 公共头 `include/**`、`Makefile`、`scripts/**`、`kplug_meta_loader.c`（父代理接线）、其他 lane 文件、旧树、`external/`、D13；未提交、未推送 |

## 0 结论摘要

1. **实现**：新增 `src/v111/kernel/unit/unit_service.c`（1997 行）与内部入口头 `src/v111/internal/unit/unit_internal.h`。状态用 heap `calloc`（不入 kernel plugin env arena）；`ops` 为首成员（`ops.ctx == state`）；`lvmps_unit_service_create()` 返回未 configure 的实例，`lvmps_unit_service_destroy()` 释放；每实例互斥锁串行化所有操作，无全局共享状态。未 configure 与重复 configure 返回 `E_NOT_READY / NOT_READY / unit.internal`。
2. **完整实现 unit.h 语义**：不可变、内容寻址的 `(unit_id, unit_version)` 登记；PUBLIC/PRIVATE 面孔与 DOMAIN/ORCHESTRATION/CONTROL 类型；ATOMIC/ROOT/AUX 入口绑定；ORCHESTRATES/REFERENCES 直接边；本地根/原子/入口规则；分析期目标解析、私面/控制面拒绝、跨 realm/内容 pin 拒绝、直接步重复 rule、环检测（先于层号）、可达集与 `expected_reachable_hash`、层号 `1+max(target)` 与 64 上限、报告限制 flags；`register/get/list/analyze/stats` 与逐项统计计数。
3. **D13 A.4 例可跑**：H/Check/W/L/P 层 0 atomic；F 层 1 非原子；给 H 加 `REFERENCES->P` 新版本后 H 层 1 仍 atomic（无 ROOT、无 ORCHESTRATES、root_face_id=0）、F 层 2 仍流程且步骤工作序 1/2/3 不变；移除后新版本 H 层 0、F 层 1；旧版本保留且分析结果不变。见 `tests/v111/unit/m3_unit_service_test.c` 的 `a4_*` 检查。
4. **测试**：`tests/v111/unit/m3_unit_service_test.c`（200 checks）、`tests/v111/unit/m3_unit_analysis_test.c`（83 checks）、`tests/v111/adversarial/adv_m3_unit_concurrent.c`（17 checks）、`tests/v111/adversarial/adv_m3_unit_mutation_retention.c`（27 checks）均 exit 0；`tests/v111/negative/neg_m3_unit_*.c` 22 个负例全部按首行指令精确退出 1 并打印 `LVMPS-NEG-RESULT`。共 26 个测试可执行文件、327 checks + 22 负例；经仓库官方 `scripts/run-v111-tests.py` 在仅含本 lane 测试的临时 root 上校验：`unit:2/2 negative:22/22 adversarial:2/2 total=26 passed=26 failed=0`。
5. **证据口径**：以上为 ad hoc 编译（WSL Ubuntu GCC 11.4.0，与 Makefile 相同严格 flags）真实运行结果；`make BUILD=/var/tmp/lv-mps-m3unit v111-test` 在本代理运行期间多次因构建锁被其他 lane 长时间持有而超时（3 次 180s、1 次 300s、1 次 600s 排队未取得），唯一一次取得锁的运行（尝试 5）完成了本 lane 源文件、库与两个单元测试的官方 Makefile 构建，但随后因其他 lane 的 `m4_auth_model_test.c` 编译错误中断；未取得官方全量 `v111-test` 结果（见 §6.2）。不宣称 MPS-21/G1 整项通过（仍需独立验证与 lead 复核）。
6. **契约缺口（已报告父代理，未静默偏离）**：`unit.h` 未明确 (a) `get_unit` 无 realm 时跨 realm 同名键的处理、(b) `list_units/analyze_units` 的 `realm==0` 语义、(c) `register_unit` 本地/分析期错误与 `failed_edge_index`/`failed_face_id` 的精确口径、(d) `stats` 各字段语义、(e) `faults` 是否要求事实记录。本实现的裁定见 §3，均已写入源码注释与本文；如 lead/独立验证口径不同，需 L0 澄清后调整。

## 1 交付物

| 文件 | 行数 | 说明 |
|---|---:|---|
| `src/v111/internal/unit/unit_internal.h` | 56 | host 入口：`lv_err lvmps_unit_service_create(void **out_state, const lv_unit_ops **out_ops);`、`void lvmps_unit_service_destroy(void *state);`；说明 heap 状态、configure 一次、生命周期与返回记录指针有效性 |
| `src/v111/kernel/unit/unit_service.c` | 1997 | `lv_unit_ops` 完整实现；`Makefile` 自动发现进 `liblvmps_v111.a` |
| `tests/v111/unit/m3_unit_test_util.h` | 572 | 测试本地工具：check 框架、服务 fixture、声明构造器、独立 FNV-1a 规范编码/可达集散列模型、负例结果辅助 |
| `tests/v111/unit/m3_unit_service_test.c` | 1684 | 生命周期/配置、A.4、不可变/幂等/冲突、原子/流程形状、局部错误映射、list/get/analyze/stats、容量、多实例（200 checks） |
| `tests/v111/unit/m3_unit_analysis_test.c` | 1119 | 目标解析/私面/控制面/跨 realm/pin、直接步重复 rule、环（3/2/双环/跨版本/环优先于深度）、0..64 深度链与 65 拒绝、可达集/expected hash/旧版本 pin（83 checks） |
| `tests/v111/negative/neg_m3_unit_*.c` | 22 文件 | 精确拒绝原因与 detail token、side_effect=0 校验 |
| `tests/v111/adversarial/adv_m3_unit_concurrent.c` | 510 | 10 线程并发：80 个独立登记、2 线程幂等重登记、2 线程同键冲突仲裁、2 线程分析；最终一致性/统计/哈希（17 checks） |
| `tests/v111/adversarial/adv_m3_unit_mutation_retention.c` | 333 | 登记后变异调用方声明缓冲/字段、输出截断与副本变异、旧版本保留、状态自有记录指针稳定性、销毁重建隔离（27 checks） |
| `audit/implementation/v111-m3-protocol-unit-subreport.md` | 本文件 | 实现/测试/未覆盖/阻塞/风险 |

未改公共头、Makefile、scripts、`kplug_meta_loader.c`、其他 lane、旧树、`external/`、D13；未提交。

## 2 实现结构（`unit_service.c`）

- **存储**：`unit_service` 首成员 `lv_unit_ops ops`（`_Static_assert(offsetof(unit_service, ops)==0)`，`ops.ctx==state`）；含 `pthread_mutex_t`、`max_units`、当前 `units/realms/atomic_units/flow_units`、累计计数与 `rejects[10]` 分类计数；`slots[256]` 固定槽（永不搬移）；每槽保存声明顺序视图（记录返回）与规范排序视图（内容哈希/等值比较），字符串复制入槽内缓冲。
- **登记**：`register_unit` 仅做本地校验，顺序为：参数/形状 → 面孔语义 → 入口结构 → 边语义（kind/order/自引用/重复）→ 角色/根/原子/AUX → 重复 face 绑定 → 构造规范候选与哈希 → 同键比对（等值幂等 / 异值 `unit.duplicate`）→ 容量（`E_POOL_FULL`）→ 入库并返回本地记录（`layer_valid=0`）。不解析目标、不查环、不查直接步重复 rule、不比较 expected hash、不算层号。
- **分析核心**：`get_unit`（单单元可达子图）与 `analyze_units`（filter 选择 + 可达闭包，或 realm 全部）共用 `unit_analyze_core`：
  1. 按 (unit_id, unit_version) 排序逐个处理图内单元，按声明顺序解析每条边：目标存在 → 同 realm → 内容 pin → 目标面存在 → PUBLIC → 非 CONTROL；
  2. 直接 ORCHESTRATES 步的非零 rule_id 重复（`unit.rule`）；
  3. 跨单元环 DFS（先于层号；记录首个回边及总回边数 `cycle_count`）；
  4. 可达集（ORCHESTRATES+REFERENCES 传递闭包，排除自身）按 (unit_id, unit_version) 排序，`FNV1a64(str(id)||u64(ver)||u64(content_hash))`，空集 = offset basis；比对 `expected_reachable_hash`；
  5. 层号 `1+max(target)`（无直接边为 0），>64 → `E_DEPTH_EXCEEDED`；按排序首超限单元报错；
  6. 生成行/报告。失败时返回首个违规并填 `report.result/reason/failed_*`；行缓冲不足属“分析成功但缓冲不足”，返回 `E_ARENA_FULL` 且 `*out_row_count` = 所需总数。
- **并发**：所有 ops 在实例互斥锁内执行；`get/analyze` 返回的记录/行指向状态自有槽存储（销毁前有效）。析构不保证与并发调用安全（调用方负责无在途操作，见内部头注释）。
- **不变量**：未 configure / 重复 configure / 失效 ctx 均失败关闭且不产生登记副作用；`register/get/analyze` 失败不改动注册表；所有拒绝经 `diag` + 分类计数报告；不静默截断或降级。

## 3 契约裁定与缺口（unit.h 未明确处）

| # | 事项 | 本实现裁定 | 依据/风险 |
|---:|---|---|---|
| 1 | 键域 | **(unit_id, unit_version) 在服务实例内全局唯一**；realm 属规范内容。同键不同 realm 或不同内容 → `unit.duplicate`。 | `lv_unit_key/get_unit` 无 realm；`unit.h` 明言“keyed by (unit_id, unit_version)”。若独立验证期望跨 realm 复用同键，需 L0 变更/加 realm 参数 |
| 2 | realm 0 | 声明 `realm==0` → `E_INTERNAL/unit.args`（零必需 id）；`list_units/analyze_units` 的 `realm==0` 表示全部 realm，非零精确匹配；filter 键须在所选 realm 内解析。 | 与 M3 兄弟服务（slots/protocol 拒绝 realm 0；list/classify 0=all）一致；`unit.h` 未明言 0=all，已作为缺口报告 |
| 3 | 记录数组顺序 | 记录 `faces/entries/edges` **保持声明顺序**；`content_hash` 与等值比较用规范排序编码。`failed_edge_index` 索引记录 `edges`（声明顺序），迭代顺序即声明顺序。 | `unit.h` 只规定哈希规范编码；沿用“数组借用后复制”的直观语义，便于调用方定位违规边 |
| 4 | `failed_face_id` | 边目标类违规取该边 `target_face_id`（未知目标/跨 realm/pin/缺面/私面/控制面/重复 rule/回边）；`reachable`/深度/无目标错为 0；filter 未知键为 0。`failed_unit_id/version/content_hash` 为首个违规单元。 | `unit.h` 仅说“identify the first violation when available” |
| 5 | 环的定位/计数 | DFS 起点按 (unit_id, unit_version) 排序、边按声明顺序；首条**回边**的源单元/边/目标面为 failed，`cycle_count` 为整图检测到的回边总数（2 环=1；3 环=1；两个不交 2 环=2）；环先于 reachable/层号/深度。 | 满足“环先于层号”；与 O8 的 `cycle_count>0` 兼容；精确计数口径已写入测试 |
| 6 | 深度定位 | 计算全图层号后，按 (unit_id, unit_version) 排序取首个 `layer>64` 单元为 failed（66 链唯一为顶单元；65 链合法 max_layer=64）。`get_unit` 检查该单元可达子图内所有单元。 | 与“层号上限 64”及 O8 边界一致 |
| 7 | 直接步重复 rule | 仅对 `ORCHESTRATES` 边；按单元排序与声明边顺序，第二个重复步的 `failed_face_id=target_face_id`、`failed_edge_index` = 该边索引；REFERENCES 不检查。 | `unit.h` “root may not orchestrate two direct steps…” |
| 8 | 本地 vs 分析期 | register 仅本地校验（含自引用 `unit.cycle`、本地根/原子/入口/重复面/重复 rule/重复边/重复 order）；目标存在/同 realm/pin/目标面/私面/控制面、跨单元环、直接步 rule 重复、expected hash、层号在 `get_unit/analyze_units`。 | `unit.h` 末段与报告 §2.6 |
| 9 | 未知单元 | `get_unit` 未知键 → `E_OUT_OF_SCOPE/MISSING_COVERAGE/unit.unknown`，不计数；`analyze` filter 未知键同样，填 `failed_unit_id/version`（`failed_unit_id` 指向状态内缓冲，直到下次此类失败/销毁）。 | `unit.h` 错误表 |
| 10 | 行/列表缓冲 | 列表：`*out_count` 总数，cap 不足填 cap 项并 `E_ARENA_FULL/CAPACITY/unit.capacity`；`out==NULL && cap==0` 仅计数（非空仍 `E_ARENA_FULL`）；`out==NULL && cap>0` 或 `out_count==NULL` → `E_INTERNAL/unit.args`。`analyze`：rows 满时 `report.result=E_ARENA_FULL`、`*out_row_count=总数`；`rows==NULL && cap==0` 仍运行并填 report（非空图返回 `E_ARENA_FULL`）；结构性失败时写 0 行、`*out_row_count=0`。 | `unit.h` 分析报告段 + M3 列表约定 |
| 11 | 输出 `struct_size` | 单输出结构（record/row/report/stats）接受 0 或当前大小（M2 约定）；输入结构（config/decl/key/request 及嵌套 face/entry/edge）要求精确等于当前大小；reserved/非法 flags → `E_INTERNAL/unit.args`。 | `unit.h` ABI 段；M2 输出宽容先例 |
| 12 | `faults` | 接受并保存指针但不发故障事实：`unit.h` 未定义 unit 故障类型；结构拒绝是分析结果（diag+stats），非 gate 效果；fault 记录要求有效 subject Cell，本服务无 Cell。 | 见 `unit.h` config 注释（仅“optional”）与 fault.h；已作为缺口报告 |
| 13 | `max_units` | `0` = 默认 256；`1..256` 生效；`>256` → `E_INTERNAL/unit.args`；满时新键 `E_POOL_FULL/CAPACITY/unit.capacity`（已有键幂等/冲突优先于容量）。 | config 字段无默认说明；与 `LVMPS_UNIT_MAX_UNITS=256` 对齐 |
| 14 | `stats` 语义 | `units/realms/atomic_units/flow_units` 当前值；`registrations` 每次成功的 `register_unit`（含幂等重登记）；`analyses`/`analysis_units` 仅 `analyze_units` 完成（`LV_OK` 或 rows 不足 `E_ARENA_FULL`）的调用次数与分析图单元总数（`get_unit` 不计）；`*_rejects` 按类别累计所有操作的首个违规（`root_rejects` 含 `unit.root_*` 与角色类 `unit.entry`；`target_rejects` 含 `unit.edge/unit.edge_order/unit.unknown_target`；`face_rejects` 含 `unit.face/unit.private_face/unit.face_kind`）；`capacity_rejects` 仅 `E_POOL_FULL` 登记拒绝（短列表/短行缓冲不计）。 | `unit.h` 仅给字段名；已列缺口。若独立验证对计数有不同定义，以 lead 澄清为准 |
| 15 | 入口/根错误归类细节 | **AUX 的 CONTROL/PUBLIC 校验先于 root/atomic 结构判定**（AUX 绑定错误优先报 `unit.entry`）；ROOT 绑 DOMAIN/CONTROL → `unit.root_domain`；ROOT 绑私有 ORCH → `unit.entry`；ATOMIC 绑非 DOMAIN → `unit.atomic_entry`；ATOMIC 绑私有 DOMAIN → `unit.entry`；AUX 非 CONTROL/私有 → `unit.entry`；重复 ROOT（即使同面）→ `unit.root_duplicate`；重复 ATOMIC → `unit.atomic_entry`；混角色/重复 AUX 同面 → `E_TYPE_MISMATCH/unit.entry`；隐藏 ORCH 面（原子或第二 ORCH）→ `E_OUT_OF_SCOPE/unit.entry`。 | `unit.h` 角色违规组；与 O8 列举一致；多违规组合的“首个”口径 |
| 16 | 非 ASCII | 面孔 name/signature 必须为可打印 ASCII（0x20–0x7E，非空、有界）；unit_id 仅要求非空 ≤96（未额外限制字符集）；`unit_id==target_unit_id` 且版本相同判自引用。 | `unit.h` 明言 name/signature ASCII；ID 未明言 |
| 17 | 幂等与哈希 | 同键同规范内容幂等（不同输入数组顺序亦幂等），返回已有记录与哈希；内容等值同时比较哈希与逐字段规范视图（防 FNV 碰撞）；`unit_id/version` 为键，同内容不同版本哈希不同。 | `unit.h` 不可变段 |
| 18 | 声明计数下界 | `face_count`、`entry_count` 必须 ≥1（`unit.h` 明定 1..MAX）；`entry_count==0` 属 `E_INTERNAL/unit.args`。因此“原子缺 ATOMIC 入口”负例应使用 **AUX-only**（`entry_count=1`）或 ATOMIC 绑非 DOMAIN 面构造，观察 `unit.atomic_entry`；`face_count==0` 同属 args。 | `unit.h` 声明注释；独立验证若用 entry_count=0 构造会先命中 args |
| 19 | filter 去重 | `analyze_units` 的 filter 键按 `(unit_id, unit_version)` 在所选 realm 解析后去重；重复键与超过 256 个键不溢出内部 selected 缓冲（仍要求每键形状合法；未知键报 `unit.unknown`）。 | 防御性实现；`unit.h` 未给 filter_count 上限 |

## 4 错误映射与 detail token（实现核对）

| 场景 | status / reason / detail | 计数类别 |
|---|---|---|
| 参数/struct_size/flags/reserved/空/超长 name/sig/零 id/非法计数/NULL 数组/坏记录尺寸 | `E_INTERNAL / INTERNAL / unit.args` | 不计 |
| 未 configure、重复 configure、失效内部状态 | `E_NOT_READY / NOT_READY / unit.internal` | 不计 |
| 重复 face_id/name/signature、坏 visibility/kind | `E_TYPE_MISMATCH / TYPE_MISMATCH / unit.face` | face_rejects |
| DOMAIN rule 0、ORCH/CONTROL rule≠0、单元内重复 rule、直接步重复 rule | `E_TYPE_MISMATCH / TYPE_MISMATCH / unit.rule` | rule_rejects |
| 非法 entry role、entry 面不存在、重复绑定面（混合/AUX） | `E_TYPE_MISMATCH / TYPE_MISMATCH / unit.entry` | root_rejects |
| 非法 edge kind、重复边（kind+target+ver+face） | `E_TYPE_MISMATCH / TYPE_MISMATCH / unit.edge` | target_rejects |
| ORCH order 0 / REF order≠0 / ORCH order 重复 | `E_TYPE_MISMATCH / TYPE_MISMATCH / unit.edge_order` | target_rejects |
| 自引用（同 id+version） | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.cycle` | cycle_rejects |
| 有 ORCHESTRATES 无 ROOT | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.root_missing` | root_rejects |
| 多个 ROOT | `… / unit.root_duplicate` | root_rejects |
| ROOT 无步 | `… / unit.root_empty` | root_rejects |
| ROOT 绑 DOMAIN/CONTROL | `… / unit.root_domain` | root_rejects |
| 原子缺/多 ATOMIC、ATOMIC 在流程、ATOMIC 非 DOMAIN | `… / unit.atomic_entry` | atomic_entry_rejects |
| AUX 非 CONTROL、隐藏/第二 ORCH 面、ROOT/ATOMIC/AUX 绑私有面 | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.entry` | root_rejects |
| 同键异内容（含异 realm） | `E_TYPE_MISMATCH / VERSION_MISMATCH / unit.duplicate` | duplicate_rejects |
| 登记时容量满 | `E_POOL_FULL / CAPACITY / unit.capacity` | capacity_rejects |
| 未知单元（get/filter） | `E_OUT_OF_SCOPE / MISSING_COVERAGE / unit.unknown` | 不计 |
| 边目标未登记 | `E_NOT_READY / NOT_READY / unit.unknown_target` | target_rejects |
| 目标跨 realm | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.edge` | target_rejects |
| pin 不符 | `E_TYPE_MISMATCH / TYPE_MISMATCH / unit.edge` | target_rejects |
| 目标面不存在 | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.face` | face_rejects |
| 目标面 PRIVATE | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.private_face` | face_rejects |
| 目标面 CONTROL | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.face_kind` | face_rejects |
| 跨单元环 | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / unit.cycle` | cycle_rejects |
| expected_reachable_hash 不符 | `E_TYPE_MISMATCH / TYPE_MISMATCH / unit.reachable` | reachable_rejects |
| layer>64 | `E_DEPTH_EXCEEDED / DEPTH_EXCEEDED / unit.depth` | depth_rejects |
| 列表/行缓冲不足 | `E_ARENA_FULL / CAPACITY / unit.capacity` | 不计（见 §3 #14） |

`unit.definition` token 保留未单独使用（其可机械判定的子情形已归入 `unit.face/entry/edge/rule` 与 `unit.args`）；若 lead 要求特定场景使用该 token，需明确映射。

## 5 测试覆盖矩阵

| 主题 | 覆盖载体 | 关键断言 |
|---|---|---|
| 生命周期/配置 | `m3_unit_service_test` `test_lifecycle` | create ABI/ops 字段；未 configure 五 op 均 `E_NOT_READY/unit.internal`；坏配置（NULL/size/flags/reserved/arena NULL/max_units 257）不改变未配置态；configure 一次、二次 `E_NOT_READY`；destroy(NULL) 安全 |
| D13 A.4 | `test_a4` | 五原子层 0；F 层 1；H2 层 1 仍原子、F2 层 2 仍流程；步骤序 1/2/3 不变；移除后 H3=0/F3=1；旧版本 H1/F1/H2/F2 保留且层/可达不变；哈希独立复算 |
| 规范编码/可达集哈希 | `test_immutability`、`test_a4`、`test_depth`、`test_reachable`、`test_targets` | `content_hash == 独立模型`；乱序面/入口/边同键幂等同哈希；可达集按 (id,ver) 排序且空集=offset；菱形/链/旧版本 pin |
| 原子/流程形状与本地错误 | `test_local_rules` | 多面+AUX+私有面原子合法；流程+AUX+REF 合法；参数/面孔/规则/入口/边/根/原子/AUX 约 60 项精确拒绝与计数 |
| 目标/分析期错误 | `test_targets`、`test_step_rules`、`test_reachable` | 私面/控制面/缺面/未知目标/跨 realm/pin 不符/直接步重复 rule/可达集不符的 get 与 analyze 双路径，含 `failed_*`、行未写、行缓冲 |
| 环与深度 | `test_cycles`、`test_depth` | 3 环/2 环/双不交环/跨版本环；环优先于深度（整 realm 判环、过滤子图判深度）；65 单元链（max layer 64）合法与 66 单元（layer 65）拒绝；`e64` 在超深 realm 内仍可分析；典型计数精确 |
| list/get/analyze/stats/容量/多实例 | `test_queries`、`test_lifecycle` | 排序、`layer_valid` 约定、短缓冲语义、filter 闭包/重复键/未知键/跨 realm 键、report 全字段与 flags、错误参数、stats 逐项、max_units=2 容量与幂等、双实例隔离 |
| 负例协议 | 22 个 `neg_m3_unit_*` | 首行指令 + `LVMPS-NEG-RESULT exit=1 reason=… side_effect=0`；每例核对 status/reason/detail、注册表无副作用（或 get/analyze 无 layer/行副作用） |
| 并发/变异/截断 | `adv_m3_unit_concurrent`、`adv_m3_unit_mutation_retention` | 10 线程混合操作后 90 units/149 registrations/1 duplicate/50 analyses 与逐行可达哈希；登记后变异调用方缓冲/字段不影响记录；截断列表与输出副本变异不影响注册表；状态自有指针稳定；销毁重建零残留 |

## 6 构建与测试命令、结果（WSL Ubuntu，GCC 11.4.0）

环境：`wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && ...'`；仓库挂载 `/mnt/c/Users/xingg/Desktop/lv-MPS`；`gcc (Ubuntu 11.4.0-1ubuntu1~22.04.3) 11.4.0`。

### 6.1 ad hoc 严格编译 + 运行（真实执行，全部通过）

编译 flags 与 Makefile `V111_CFLAGS` 一致：

```sh
CC="cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter \
    -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef \
    -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -Isrc/v111 -Itests/v111"
SRC="src/v111/kernel/unit/unit_service.c src/v111/abi/contract.c src/v111/fp/arena.c"
```

（ad hoc 直接编译时以 `src/v111/abi/contract.c` 提供 `lvmps_err_name/reason_name/diag_clear`、以 `src/v111/fp/arena.c` 提供 `lvmps_arena_create`；正式构建由 `liblvmps_v111.a` whole-archive 链接。）

| 测试 | 命令结果 | 结果 |
|---|---|---|
| `tests/v111/unit/m3_unit_service_test.c` | `$CC $SRC tests/v111/unit/m3_unit_service_test.c -o /var/tmp/m3unit/service_test && /var/tmp/m3unit/service_test` | exit 0：`M3U_UNIT PASS: m3_unit_service checks=200` |
| `tests/v111/unit/m3_unit_analysis_test.c` | 同上 | exit 0：`M3U_UNIT PASS: m3_unit_analysis checks=83` |
| `tests/v111/adversarial/adv_m3_unit_concurrent.c` | 同上 | exit 0：`M3U_UNIT PASS: adv_m3_unit_concurrent checks=17` |
| `tests/v111/adversarial/adv_m3_unit_mutation_retention.c` | 同上 | exit 0：`M3U_UNIT PASS: adv_m3_unit_mutation_retention checks=27` |
| 22 个 `tests/v111/negative/neg_m3_unit_*.c` | 逐个 `$CC $SRC tests/v111/negative/<name>.c -o /var/tmp/m3unit/neg/<name> && /var/tmp/m3unit/neg/<name>` | **22/22 exit 1**，均打印匹配的 `LVMPS-NEG-RESULT exit=1 reason=<E_*> side_effect=0`（见 §6.3） |
| 源文件严格编译 | `cc … -c src/v111/kernel/unit/unit_service.c -o /var/tmp/m3unit/unit_service.o` | exit 0（无 warning） |
| ASCII/行尾检查 | `make check-ascii` | exit 0：`OK ascii: 123 files (Makefile, scripts, include/lvmps/*.h, src/v111/**/*.c, tests/v111/harness)` |

### 6.2 官方 Makefile 入口（`make BUILD=/var/tmp/lv-mps-m3unit v111-test`）与官方 runner 协议验证

**Makefile 入口（未取得结果，阻塞于构建锁争用）**：

- 尝试 1（约 01:59–02:02）：`[lock] waiting: held by pid 6719 owner=root … cmd=make --no-print-directory LV_MPS_INTERNAL=1 _v111_test` → **`[lock] timeout after 180s`，exit 1**。
- 尝试 2（约 02:04–02:07）：同一构建锁仍由其他 lane 的 `_v111_test` 占用 → **`[lock] timeout after 180s`，exit 1**。
- 尝试 3（约 02:10–02:13）：锁持有者变为 pid 20318 `_v111_test`（`BUILD=/var/tmp/lv-mps-task42-full`，正在逐个链接/运行全量 v111 测试）→ 等待后仍 **`[lock] timeout after 180s`，exit 1**。
- 尝试 4（约 02:14–02:17）：锁仍由 pid 20318 占用（`pgrep` 显示其正在链接 `tests/v111/negative/neg_m3_lifecycle_*`，属全量测试构建尾段）→ **`[lock] timeout after 180s`，exit 1**。
- **尝试 5（约 02:20–02:24，`LOCK_SECS=300`）：成功取得锁并完成构建阶段前半**：官方 Makefile 编译 `src/v111/kernel/unit/unit_service.c` 进 `/var/tmp/lv-mps-m3unit/v111/obj/kernel/unit/unit_service.o` 与 `liblvmps_v111.a`，并构建 `tests/unit/m3_unit_service_test`、`tests/unit/m3_unit_analysis_test`（随后继续编译其他 lane 测试）；**最终因其他 lane 的 `tests/v111/unit/m4_auth_model_test.c:38` `del_grant` set-but-unused（`-Werror=unused-but-set-variable`）失败**，`v111-test` 未进入运行阶段。该错误不属本 lane；约 02:28 复查该文件已补 `(void)del_grant;`（其他 lane 修复）。
- 尝试 6（约 02:29–02:34，`LOCK_SECS=300`，lock 包裹的 `make` 仅构建本 lane 26 个测试目标）：锁被 `m3-slots`、`task42`（v111-harness）、`m3p`（v111-test）、`m3c`（v111-test）、`m4` 等连续占用 → **`[lock] timeout after 300s`，exit 1**。
- 尝试 7（约 02:35–02:48，`LOCK_SECS=900`）：取得锁后 `make` 报 `Nothing to be done` / `No rule to make target`——原因是裸调用内部目标（`$(V111_BUILD)/tests/%` 规则位于 `Makefile` 的 `ifeq ($(LV_MPS_INTERNAL),1)` 守卫内，见 Makefile 第 14/191 行）；这不是构建锁超时或源码问题。
- **尝试 8（约 02:46–02:58，正确口径：`bash scripts/build-lock.sh run -- make -j8 LV_MPS_INTERNAL=1 BUILD=… <本 lane 26 个测试目标>`）**：排队等待锁；期间锁持续由 `task42` 的全量 `_v111_test`（pid 51035，02:50 起）及其他 lane 持有，超过等待窗口仍未取得锁，已取消排队（无残留进程/无副作用）。**结论：未取得最终源码对应的官方 Makefile 全量/26 目标构建结果；官方 Makefile 构建证据停留在尝试 5（本 lane 源文件 + 库 + 两个单元测试，早于最后一次 AUX 顺序微调）；最终源码的编译与行为由 §6.1 的 ad hoc 严格编译 + 官方 runner 26/26 验证。**
- 当时 WSL 内并发存在 `make BUILD=/var/tmp/lv-mps-m3-slots v111-test`、`make BUILD=/var/tmp/lv-mps-m3v/lib v111-build v111-plugins`、`make BUILD=/var/tmp/lv-mps-m4v/lib v111-build v111-cic v111-plugins`、`make BUILD=/var/tmp/lv-mps-task42-full v111-test/v111-harness`、`make BUILD=/var/tmp/lv-mps-m3p v111-test`、`make BUILD=/var/tmp/lv-mps-m3c v111-test` 等多个 lane 构建；本代理未干预/未破坏他人锁、未绕过构建锁。
- 结论：**截至报告定稿，官方 `make v111-test` 全量入口结果未取得（阻塞于构建锁争用 + 其他 lane 曾有的编译错误，不是本 lane 代码/测试失败）**；已取得的官方 Makefile 证据为：本 lane 源文件与两个单元测试经官方 Makefile 规则编译/链接成功（该次构建早于最后一次 AUX 顺序微调）。待锁空闲后应补跑 `make BUILD=/var/tmp/lv-mps-m3unit v111-test`。本报告不把未执行的官方 `make` 全量入口计为通过。

**官方 runner 协议验证（真实执行，通过）**：为在无锁条件下验证测试文件符合 `scripts/run-v111-tests.py` 的 unit/negative/adversarial 协议，本代理在 `/var/tmp/m3unit/root` 建立仅含本 lane 测试与 `scripts/run-v111-tests.py` 的临时 root，以 ad hoc 编译产物放入 `/var/tmp/m3unit/rbuild/tests/{unit,negative,adversarial}/`，分别运行：

```sh
python3 /var/tmp/m3unit/root/scripts/run-v111-tests.py --suite all \
    --build /var/tmp/m3unit/rbuild --root /var/tmp/m3unit/root --timeout 60
```

结果：`summary suites=unit:2/2,negative:22/22,adversarial:2/2 total=26 passed=26 failed=0`，exit 0；负例逐项核对首行指令、退出码、reason token 与 `side_effect=0`；adversarial 并发/变异用例分别 114ms/6ms 通过（单跑 14ms/4ms）。该验证只覆盖本 lane 测试与 runner 协议，不等同于整库 `make v111-test`（后者还含其他 lane 测试与构建接线）。

### 6.3 负例结果（22/22）

每个文件首行声明 `/* LVMPS-NEG: reason=<TOKEN> exit=1 side_effect=0 */`；运行输出均为单行 `LVMPS-NEG-RESULT exit=1 reason=<TOKEN> side_effect=0`，退出码 1：

| 文件 | reason | detail（测试内校验） |
|---|---|---|
| neg_m3_unit_args | E_INTERNAL | unit.args |
| neg_m3_unit_atomic_entry | E_OUT_OF_SCOPE | unit.atomic_entry |
| neg_m3_unit_aux_entry | E_OUT_OF_SCOPE | unit.entry |
| neg_m3_unit_capacity | E_POOL_FULL | unit.capacity |
| neg_m3_unit_control_face_ref | E_OUT_OF_SCOPE | unit.face_kind |
| neg_m3_unit_cross_realm | E_OUT_OF_SCOPE | unit.edge |
| neg_m3_unit_cycle | E_OUT_OF_SCOPE | unit.cycle |
| neg_m3_unit_depth | E_DEPTH_EXCEEDED | unit.depth（reason=DEPTH_EXCEEDED） |
| neg_m3_unit_duplicate_conflict | E_TYPE_MISMATCH | unit.duplicate（reason=VERSION_MISMATCH） |
| neg_m3_unit_face_duplicate | E_TYPE_MISMATCH | unit.face |
| neg_m3_unit_private_face_ref | E_OUT_OF_SCOPE | unit.private_face |
| neg_m3_unit_reachable | E_TYPE_MISMATCH | unit.reachable |
| neg_m3_unit_root_domain | E_OUT_OF_SCOPE | unit.root_domain |
| neg_m3_unit_root_duplicate | E_OUT_OF_SCOPE | unit.root_duplicate |
| neg_m3_unit_root_empty | E_OUT_OF_SCOPE | unit.root_empty |
| neg_m3_unit_root_missing | E_OUT_OF_SCOPE | unit.root_missing |
| neg_m3_unit_rule_domain_zero | E_TYPE_MISMATCH | unit.rule |
| neg_m3_unit_rule_duplicate | E_TYPE_MISMATCH | unit.rule |
| neg_m3_unit_self_cycle | E_OUT_OF_SCOPE | unit.cycle |
| neg_m3_unit_target_pin | E_TYPE_MISMATCH | unit.edge |
| neg_m3_unit_unknown_target | E_NOT_READY | unit.unknown_target |
| neg_m3_unit_unknown_unit | E_OUT_OF_SCOPE | unit.unknown（reason=MISSING_COVERAGE） |

## 7 父代理接线说明（`kplug_meta_loader.c` 由父代理修改）

1. 在 `kplug_meta_loader.c` 中 `#include "internal/unit/unit_internal.h"`（构建已含 `-Isrc/v111`）。
2. 插件 init 中调用 `lvmps_unit_service_create(&g_unit_state, &g_unit_ops)`，保存 `g_unit_state` 与 `g_unit_ops`；**不要在 init 中调用 `configure`**（`configure` 由消费方/独立验证调用；我们的测试 fixture 与 `tests/v111/independent/m3/probes/m3_services.c::m3_svc_cfg_unit` 都会调用一次 `configure`；预配置会导致该调用返回 `E_NOT_READY`）。若父代理确需在 init 中配置，请先与 lead/独立验证协调口径。
3. 导出 `const lv_unit_ops *lvmps_unit_ops_v1(void)` 返回 `g_unit_ops`（`LVMPS_UNIT_OPS_SYMBOL`）；`g_unit_ops` 在 init 前为 NULL、fini 后为 NULL。
4. fini/失败清理中调用 `lvmps_unit_service_destroy(g_unit_state)` 并置 NULL（只调一次；调用前确保无在途 unit op）。
5. 消费方 `configure` 的 `lv_unit_config`：`struct_size=sizeof`、`flags=0`、`arena=env->arena`（必填非 NULL）、`faults=env->faults`（可选，当前不产生事实）、`max_units=0`（默认 256）或 `1..256`、`reserved=0`。`max_units` 可设为 `LVMPS_UNIT_MAX_UNITS`；独立验证 fixture 用 128，本实现支持。
6. 失效/未配置 ops 的返回：`E_NOT_READY/NOT_READY/unit.internal`；`ops->ctx` 直接是 `unit_service*`（首成员），无需额外转换。

## 8 未覆盖、限制与风险

1. **官方入口未跑通**：`make v111-test` 因构建锁被其他 lane 占用连续两次 180s 超时（§6.2）；需要在锁空闲后复跑，且当前其他 lane（assembly/lifecycle 等）实现状态可能影响整库构建/全量测试。ad hoc 结果不替代官方入口与全量回归。
2. **独立验证未做**：本报告只给实现与实现侧测试；MPS-21/G1 的独立验证（O8/M3-P08 探针、独立 canonical 模型、行为/优先级对照）未在本任务范围，不宣称通过。
3. **行为层不在结构分析范围**：分析报告固定置 `INTERNAL_RECURSION_UNCHECKED | LAYER_STRUCTURAL_ONLY | FACE_BEHAVIOR_NOT_PROVEN`；根不内联领域计算、面孔不复制业务选择、层号不作优先级/调度等行为命题仍需行为探针/审查，不由本服务证明。结构层仅能拒绝 `DOMAIN 作 ROOT`、`ORCH 面非 ROOT`、重复 rule 等可机械判定情形。
4. **内部递归**：不验证终止；自引用边（同 id+version）按 `unit.cycle` 本地拒绝；面内递归另验。
5. **契约缺口**：§3 的 17 项中尤其 #1（键全局唯一）、#2（realm 0=all）、#4/#5/#6（failed_* 与环计数/深度定位）、#14（stats 语义）为独立验证可能口径不一致处；已报告父代理，若 lead 裁定不同需调整实现与测试（不涉公共头变更的项可直接改；键/realm 语义若需改变则属行为口径变更，应显式记录）。
6. **持久化/恢复**：无持久化（内存注册表）；不涉 M6b/M2 快照；destroy 即丢失；不宣称跨进程/恢复。
7. **故障事实**：未发 fault facts（§3 #12）；若 M6a/验证要求结构拒绝入故障日志，需要新增契约（subject/op 口径）。
8. **性能/资源**：固定 256 槽、每槽约 12KB（约 3.2MB/实例，calloc 惰性页）；分析 O(n·(n+e)) 级，n≤256、e≤32/单元；未做热路径/内存上限测量（M8）。无删除/退役接口（unit.h 未定义）。
9. **未改写 `kplug_meta_loader.c`**：导出符号接线与独立验证的 `lvmps_unit_ops_v1` 解析依赖父代理完成；未接线前独立 M3 探针无法解析 unit ops。
10. **跨 lane 交互**：未改其他 lane 文件；其他 lane 的构建/测试占用锁导致官方入口阻塞；若其他 lane 的源文件当前处于半成品状态，整库 `v111-test` 可能失败于非本 lane 原因（例如 02:24 曾因 `m4_auth_model_test.c` 的 set-but-unused 失败），需以 `run-v111-tests.py` 的分项结果区分。
11. **独立探针 P08 的 `m3v.bad.auxdom` 构造问题（已报父代理，verifier 已修正）**：02:26 审阅 `tests/v111/independent/m3/probes/m3_p08_unit.c` 时，该段注释为 “AUX on DOMAIN face”，但 `m3_unit_add_entry(&b, 2u, LV_UNIT_ENTRY_AUX)` 实际绑定到 face 2（CONTROL，合法），且同时含 `ORCHESTRATES` 边、无 ROOT/ATOMIC；按 `unit.h` 首个违规应为 `unit.root_missing`，而探针期望 `unit.entry`。已请父代理转 verifier；随后（文件 mtime 02:27）verifier 已将该段修正为：face 1 DOMAIN、face 2 CONTROL、face 3 ORCHESTRATION+ROOT、`AUX` 绑定 face 1（DOMAIN）+ 一条 ORCHESTRATES 步——本实现对该构造返回 `unit.entry`（AUX 校验先于 root/atomic 判定），与该断言一致。本报告未运行该独立探针（由 verifier 执行），不对其整项结果作断言；审阅到的其余 P08 断言语义（A.4/哈希/环/深度/可达集/幂等/list 短缓冲/stats 下界/failed_*）与本实现及 §3 裁定一致。

## 9 复跑命令（建议在构建锁空闲时）

```sh
# 官方入口（推荐；BUILD 用独立目录）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS && make -j8 BUILD=/var/tmp/lv-mps-m3unit v111-test'

# 只跑本 lane 的 ad hoc（无锁；与 §6.1 相同）
wsl.exe -d Ubuntu -- bash -lc 'cd /mnt/c/Users/xingg/Desktop/lv-MPS &&   CC="cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -Isrc/v111 -Itests/v111" &&   SRC="src/v111/kernel/unit/unit_service.c src/v111/abi/contract.c src/v111/fp/arena.c" &&   for t in tests/v111/unit/m3_unit_service_test.c tests/v111/unit/m3_unit_analysis_test.c            tests/v111/adversarial/adv_m3_unit_concurrent.c tests/v111/adversarial/adv_m3_unit_mutation_retention.c; do     b=/var/tmp/m3unit/$(basename "$t" .c); $CC $SRC "$t" -o "$b" && "$b" || exit 1;   done'
```

（注：`$CC/$SRC/$t` 在 PowerShell 经 `wsl.exe` 传参时需转义 `$` 或改用脚本文件；本代理实际通过 `/var/tmp/m3unit/runall.sh` 与逐文件命令执行。）

## 10 协调与状态

- **父代理 m3-protocol**：本子任务实现完成；请按 §7 在 `kplug_meta_loader.c` 接线 `lvmps_unit_service_create/destroy` 与 `lvmps_unit_ops_v1` 导出（不预 configure）；在 task-38 报告/汇总中登记本 lane 结果与 §3 缺口，并决定是否补跑官方 `v111-test`。
- **lead**：如需对 §3 的键/realm/stats/failed_* 口径作出裁定，请明确；相应调整仅涉及本 lane 文件；公共头无需变更（除非决定给 `lv_unit_key` 增加 realm 等，属 L0 变更）。
- **独立验证**：O8/M3-P08 探针可直接经 `lvmps_unit_ops_v1` + `configure` 使用；实现侧测试的负例/断言仅为实现证据，不作为独立验证依据。已就 P08 的 `m3v.bad.auxdom` 构造问题（§8 #11）向父代理报告，请 verifier 修正为 face 1 或确认期望 token；若 verifier 有其它口径差异，请以 `unit.h` 冻结文本与本报告 §3 对照裁定。
- **未提交、未推送**；写区外未改任何文件。

# lv-MPS M3.2 MPS-21 契约补丁报告（单元 / 原子 / 根编排 / 直接引用 / 层号深度）

| 项 | 内容 |
|---|---|
| 任务 | task-36：M3.2 MPS-21 契约补丁：单元/原子/根编排/直接引用/层号深度（D13 §3.2、§3.2.1–3.2.4、§3.2.4、附录 A.4；T5 MPS-21；G1） |
| 执行者 | m3-contract（L0 委托） |
| 日期 | 2026-12-19 |
| 状态 | **待 lead 审核冻结**；未提交、未推送 |
| 依据 | 本任务描述；D13 v1.11 §3.2/§3.2.1–3.2.4/§3.3/§5.1/§17/附录 A.4；T5 MPS-21；M3.1 已落盘 9 头与报告；lead D-4 裁定（retire/tombstone 持久化）；m4-contract 关于 `lvmps_auth_m4_v1` 获取面的请求 |
| 写区 | 新增 `include/lvmps/kernel/unit.h`；小改 `include/lvmps/kernel/retire.h`（仅注释 D-4 + 追加 `lv_meta_loader_ext_ops.resolve_symbol`，不改既有字段/操作语义）；`audit/implementation/v111-m3-unit-report.md`；补记 `audit/implementation/v111-m3-contract-report.md` |
| 未改动 | 既有 26 个 M1/M2 公共头；M3.1 的 `protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle}.h`、`plugin/{protocol,meta}.h`（本次未改）；`README`、harness、`Makefile`、`scripts`、旧树、`external`、D13；未 include M4/M6b 新头；未提交 |
| 实现边界 | 只写 M3 头与报告；**不写实现/桩**；MPS-21 的 G1 证据由实现与独立验证产出；旧 309 与 M1/M2 证据不计入 |

## 0 结论摘要

1. **新增 `kernel/unit.h`（10 个 M3 头之第 10 个；M3 公共头合计 36；当前工作树 41 = 26 旧 + 10 M3 + 5 M4/M6b 在途）**：定义单元声明/记录、公开/私有面孔、入口绑定（ATOMIC/ROOT/AUX）、两类直接引用边（ORCHESTRATES/REFERENCES）、根编排唯一性与叶无根编排、原子性判定、跨单元环检查、层号=最大引用层+1、根可达集散列、内部递归另验声明、层号不兼作优先级/版本/域号，以及 `lv_unit_ops`（可选符号 `lvmps_unit_ops_v1`，建议由 kplug.meta_loader 导出，不新增固定点/kplug）。
2. **原子性与引用深度分别计算**：原子性仅由“无 ROOT 入口且无 ORCHESTRATES 边”决定；只读 REFERENCES 边只改层号，不改原子角色。D13 A.4 例：H/Check/W/L/P 层 0、F 层 1；给 H 增加 `REFERENCES -> P` 后 H 层 1（仍原子）、F 层 2（仍流程）；移除后恢复 H=0、F=1，均按不可变新单元版本重算（旧版本保留）。
3. **根编排唯一、叶无根编排**：非叶单元恰一个 ROOT 入口（PUBLIC ORCHESTRATION 面孔，rule_id=0）且至少一个 ORCHESTRATES 步；原子单元无 ROOT 且恰一个 ATOMIC 入口（PUBLIC DOMAIN 面孔），可有 AUX CONTROL 入口；AUX 不决定生命周期；ROOT 不得绑定 DOMAIN/CONTROL 面孔（根执行领域计算 → `unit.root_domain`）；空根（有 ROOT 无步）→ `unit.root_empty`；多个 ROOT → `unit.root_duplicate`；有步无根 → `unit.root_missing`。
4. **直接引用与面孔边界**：边只跨单元（自引用/跨单元环 → `unit.cycle`，先于层号拒绝）；边只能指向目标 PUBLIC 面孔；私有面孔 → `unit.private_face`；CONTROL 面孔 → `unit.face_kind`；CONTROL 不可作 ROOT/ATOMIC 入口。面孔记录只有 name/signature/visibility/kind/rule_id，无分支/候选/选择表；选择与步骤顺序只在根编排/ORCHESTRATES 边；根不承载领域规则（rule_id=0）；同一单元内重复 rule_id 或根直接编排两个相同 rule_id 的步骤 → `unit.rule`。
5. **层号/环/深度/可达集**：`layer(u)=0`（无直接边）或 `1+max(layer(target))`（ORCHESTRATES+REFERENCES 全算）；跨单元环先拒绝；层号上限 `LVMPS_UNIT_MAX_LAYER=64`（超限 `E_DEPTH_EXCEEDED/DEPTH_EXCEEDED`，detail `unit.depth`；接口声明 50 的使用）；`reachable_hash` 为可达集合按 (unit_id, unit_version) 排序后 `FNV(str id || u64 version || u64 content_hash)`，空集 = `0xcbf29ce484222325`；声明 `expected_reachable_hash!=0` 且不等 → `unit.reachable`（根可达集与声明不符）。
6. **层号不兼作优先级/版本/域号**：`layer` 仅结构只读字段；无 API 将 layer 用于调度/选择/版本/域/授权；步骤工作序是 ORCHESTRATES 边的 `order`（非层号、非引用边）；realm/unit_version 独立字段；分析报告固定置 `LV_UNIT_ANALYSIS_FLAG_LAYER_STRUCTURAL_ONLY`。
7. **内部递归终止另验**：单元图只含跨单元引用；自引用按 `unit.cycle` 拒绝；面实现内部递归不在本分析范围，必须由类型/检查器预算、测量递归界或证明另行验证；报告固定置 `LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED`；面孔 `INTERNAL_RECURSION` 标志仅信息性。
8. **D-4 与 M4 对接（顺带纳入 M3 报告/接口）**：
   - **D-4**（lead 2026-12-19）：M2 快照格式不变、不承载 tombstone；M6b 用结构层版本化 retirement record 持久化并在快照/恢复导入后应用；M3 只定义内存 tombstone/不可复活语义。已写入 `kernel/retire.h` 注释与 `v111-m3-contract-report.md`。
   - **M4 `lvmps_auth_m4_v1` 获取面**（m4-contract 请求）：在 `kernel/retire.h` 的 `lv_meta_loader_ext_ops` 追加 `resolve_symbol(ctx, load_id, symbol, out, diag)`（可选取导出符号的 supply 原语，不解释符号；ACTIVE 插件；未知 load id `E_STALE_HANDLE`、非 ACTIVE `E_NOT_READY`、缺符号 `E_OUT_OF_SCOPE/MISSING_COVERAGE`、空参 `E_INTERNAL`；指针在 loaded 期间有效）。M4 可用它解析可选扩展，缺失时 provider_caps=0/失败关闭；不定义 M4 类型、不 include M4 头。
9. **自测（WSL Ubuntu，GCC 11.4.0）**：`kernel/unit.h` 独立编译 OK；10 个 M3 头逐一严格编译 10/10 OK；ASCII_OK（unit.h/retire.h）；ad hoc 自测 `/var/tmp/m3_unit_selftest.c` **13 checks PASS**（含 D13 A.4 层号/原子不变性独立推演）；`check-headers.sh` **PASS 41 public headers**；`make check-ascii` RC=0（99 files）。未跑 `v111-check`/`v111-test`/`v111-harness`/M3 实现/独立验证。
10. **不宣称 MPS-21 或 G1 通过**；需实现 + 独立验证（T5 MPS-21 正例/负例/故障注入）后由 lead/验证方判定。

## 1 交付物

| 文件 | 变更 | 说明 |
|---|---|---|
| `include/lvmps/kernel/unit.h` | **新增**（533 行） | MPS-21 单元/原子/根编排/入口绑定/直接引用边/公开面孔/层号深度契约；`lv_unit_ops`（`lvmps_unit_ops_v1`） |
| `include/lvmps/kernel/retire.h` | 追加式小改（364 行） | 仅：① 注释写入 D-4 裁定；② `lv_meta_loader_ext_ops` 末尾追加 `resolve_symbol`（既有字段/顺序/语义不变）；③ 相关错误映射注释补充 |
| `audit/implementation/v111-m3-unit-report.md` | **新增** | 本文件 |
| `audit/implementation/v111-m3-contract-report.md` | 补记 | 头数 9→10、M3 合计 35→36、§12 补记 MPS-21 补丁/D-4/M4 resolve_symbol、自测更新 |

未改：`protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle}.h`、`plugin/{protocol,meta}.h`、全部 M1/M2 头、README、harness、Makefile、scripts、旧树、external、D13。未 include M4/M6b 新头。

**符号/ABI**：

| 常量/符号 | 值 |
|---|---|
| `LVMPS_UNIT_API_VERSION` / `LVMPS_UNIT_OPS_SYMBOL` | 1 / `lvmps_unit_ops_v1`（建议由 kplug.meta_loader 导出；可选扩展，不新增 kplug） |
| `LVMPS_UNIT_CONTRACT_VERSION` / `LVMPS_UNIT_CONTENT_MAGIC` | 1 / `"LVMPS-UN"` |
| `LVMPS_UNIT_MAX_LAYER` / `LVMPS_UNIT_MAX_UNITS` | 64 / 256 |
| `LVMPS_UNIT_REACHABLE_HASH_EMPTY` | `0xcbf29ce484222325`（FNV-1a 64 offset basis） |
| 上界 | ID 96、face name 64、signature 192、face 16、entry 8、edge 32 |

## 2 关键契约决策

### 2.1 单元与面孔

- **单元**是带边界的结构声明：`(unit_id, unit_version)` 为键，内容寻址 `content_hash` 覆盖 faces/entries/edges/expected_reachable_hash 的规范编码（FNV-1a 64；编码见头注释）。不可变；同键同内容幂等；同键异内容 `unit.duplicate`，需新版本；旧版本保留。
- **面孔**：`face_id`/`name` 单元内唯一；`visibility` PUBLIC/PRIVATE；`kind` DOMAIN/ORCHESTRATION/CONTROL；`rule_id`（DOMAIN 非零且单元内唯一；ORCHESTRATION/CONTROL 为 0）；`name/signature` 非空有界；`flags` 仅 `INTERNAL_RECURSION`（信息性）。
- **面孔不复制业务选择**：face 记录没有分支/候选/选择表；选择/步骤顺序只在根编排（ORCHESTRATES 边）；PUBLIC 面孔只暴露类型化操作；CONTROL 面孔不是引用目标；ROOT 不承载领域规则。结构层能检查“私面/控制面引用、DOMAIN 作 ROOT、重复 rule_id、root 空/多/缺”；“流程不要求调用方选择内部分支”还需行为探针/独立验证（报告显式列为未由结构分析证明，`LV_UNIT_ANALYSIS_FLAG_FACE_BEHAVIOR_NOT_PROVEN`）。

### 2.2 入口绑定、根编排与原子性

| 判定 | 规则 | 失败 token（status） |
|---|---|---|
| 原子（atomic） | `ROOT` 入口数 = 0 且 ORCHESTRATES 边数 = 0；必须恰有 1 个 `ATOMIC` 入口，绑定 PUBLIC DOMAIN 面孔；无 ORCHESTRATION 面孔；可有 AUX（CONTROL 面孔）与其他 PUBLIC DOMAIN 面孔 | 多/缺 ATOMIC、ATOMIC 面孔非 DOMAIN、ATOMIC 出现在流程 → `unit.atomic_entry`（`E_OUT_OF_SCOPE`） |
| 流程（非叶） | ORCHESTRATES 边数 ≥ 1；恰有 1 个 `ROOT` 入口，绑定 PUBLIC ORCHESTRATION 面孔（rule_id=0）；无 ATOMIC 入口；可有 AUX（CONTROL 面孔）与其他 PUBLIC DOMAIN/ORCHESTRATION 面孔（仅 ROOT 可绑定 ORCHESTRATION） | 有步无 ROOT → `unit.root_missing`；多个 ROOT → `unit.root_duplicate`；ROOT 绑定 DOMAIN → `unit.root_domain`；ROOT 绑定 CONTROL/私有 → `unit.entry`；有 ROOT 无步 → `unit.root_empty`；AUX 非 CONTROL → `unit.entry`；ORCHESTRATION 面孔未绑定 ROOT → `unit.root_missing`/`unit.root_duplicate` |
| 入口通用 | 入口必须绑定本单元 PUBLIC 面孔；同一面孔不可重复绑定；`face_id` 必须存在；AUX 数量受限 | `unit.entry`（`E_TYPE_MISMATCH` 或 `E_OUT_OF_SCOPE`） |
| 根唯一性 | 仅 ROOT 可决定单元生命周期/发布代；AUX（查询/取消）不决定生命周期；ATOMIC 仅原子可调用入口 | 违反即上述 root/entry 规则 |
| 叶无根编排 | 原子（含仅有 REFERENCES 边的非叶原子）没有 ROOT；叶（无边）必然原子；空图/深层引用均不产生 ROOT | 给原子加只读依赖：layer 变化、atomic 不变（见 §2.5） |

**根编排执行领域计算**：ROOT 必须绑定 ORCHESTRATION 面孔且 rule_id=0；若绑定 DOMAIN 面孔 → `unit.root_domain`（`E_OUT_OF_SCOPE`）；ORCHESTRATION 面孔不得作为 ATOMIC/AUX 入口；CU 的领域行为只在 DOMAIN 面孔（原子）中定义。这给出“根不做领域计算、不在根重复领域规则”的结构负例；行为层仍需验证根不内联摘要等规则（“同一行为规则多点定义”）。

### 2.3 直接引用边

- **两类边**：`ORCHESTRATES`（根的直接编排对象/步骤；使源成为非叶并强制 ROOT；`order` 非零且单元内唯一，表示工作顺序，不是层号/引用图边）；`REFERENCES`（只读参数/能力依赖；不使源成为流程；`order` 必须 0）。两类边都计入 layer 与 reachable。
- **目标校验（分析期）**：目标单元必须已注册（否则 `E_NOT_READY/unit.unknown_target`）；目标 realm 必须相同（否则 `E_OUT_OF_SCOPE/unit.edge`）；若声明 `target_content_hash!=0` 必须等于目标实际内容哈希（否则 `E_TYPE_MISMATCH/unit.edge`）；`target_face_id` 必须存在（`unit.face`）；必须 PUBLIC（`unit.private_face`）；不得为 CONTROL（`unit.face_kind`）；ORCHESTRATES/REFERENCES 目标可为 DOMAIN 或 ORCHESTRATION 面孔。
- **本地边规则（注册期）**：kind 合法；target id/version/face 非空；自引用（同 unit_id+version）→ `unit.cycle`；重复边（kind+target id+version+face）→ `unit.edge`；ORCHESTRATES order=0/重复 → `unit.edge_order`；REFERENCES order!=0 → `unit.edge_order`；目标可尚未注册（允许前向引用与环检测）。
- **同一行为规则多点定义**：单元内 DOMAIN face 的 rule_id 唯一（`unit.rule`）；ROOT 直接 ORCHESTRATES 的两个目标面孔若 rule_id 相同且非零 → `unit.rule`；ORCHESTRATION/CONTROL rule_id 非零 → `unit.rule`。跨单元/跨层重复规则可经 rule_id 清单由验证方审查（结构分析不声称穷尽语义等价）。
- **可达集与声明**：`reachable` = 从该单元出发经 ORCHESTRATES+REFERENCES 的传递闭包（不含自身）；`reachable_hash` 规范见 §2.4。`expected_reachable_hash != 0` 且不等 → `E_TYPE_MISMATCH/unit.reachable`（“根可达集与声明不符”）。未声明（0）不比较；分析报告仍给出计算值。

### 2.4 层号、环、深度与可达集散列

- **层号**：`layer(u)=0` 若直接边为空（ORCHESTRATES+REFERENCES 均无）；否则 `1+max(layer(v))`，v 遍历直接目标。仅跨单元引用；叶=0；深层引用按层号增长。
- **环检查**：分析图（`analyze_units`：filter 0 时 realm 内全部单元；否则 filter + 其可达单元；`get_unit`：该单元可达子图）先做 DFS 环检测；任意跨单元环（含自环）→ `E_OUT_OF_SCOPE/unit.cycle`（`cycle_count` 记录；`failed_unit_id`/`failed_edge_index` 定位）。环先于层号，绝不为环分配层号。
- **深度上限**：`layer > LVMPS_UNIT_MAX_LAYER(64)` → `E_DEPTH_EXCEEDED`（50；本接口声明使用 50）/ `LV_REASON_DEPTH_EXCEEDED`，detail `unit.depth`。深层引用（0..64）合法；超限拒绝，不退化为未知/截断。
- **可达集散列**：`FNV1a64(concat sorted by (unit_id, unit_version) of [str(unit_id) || u64(unit_version) || u64(content_hash)])`；空集 = FNV offset basis `0xcbf29ce484222325`；`content_hash` 取已注册目标的实际哈希（非边上的可选 pin）。实现/验证可独立复算。
- **重算**：结构变更（新增只读依赖、移除根、改步骤）必须注册新 `unit_version`（不可变）；再 `get_unit`/`analyze_units` 重算 layer/reachable/atomic。旧版本保留，旧引用仍解析旧版本。

### 2.5 D13 A.4 工作示例与“层号变、原子不变”

| 单元 | 结构 | 初始 layer/atomic | 加 `H REFERENCES P` 后 |
|---|---|---|---|
| P | 叶（无直接边） | 0 / atomic | 0 / atomic |
| L | 叶（无直接边） | 0 / atomic | 0 / atomic |
| H | 原子；无 ROOT/ORCHESTRATES；初始无依赖 | 0 / atomic | **1 / atomic（不变）** |
| Check | 叶/原子 | 0 / atomic | 0 / atomic |
| W | 叶/原子 | 0 / atomic | 0 / atomic |
| F | 流程：ROOT ORCHESTRATION；ORCHESTRATES H(order1)、Check(order2)、W(order3)；REFERENCES L | 1 / non-atomic | **2 / non-atomic（不变）** |

该例证明：只读参数依赖使 H/F 层号变化，原子角色与步骤顺序/行为不变；层号变化不作为优先级/调度/版本依据；移除 H→P 后（新版本）H=0、F=1。ad hoc 自测以独立局部模型推演该例（13 checks）。

### 2.6 不可变与重算、错误映射摘要

- **注册**（`register_unit`）：本地校验（faces、entries、edges 形状、本地 root/atomic、AUX、rule、self-edge/重复边）；不解析目标；返回记录 `layer_valid=0`。同键同规范内容幂等；异内容 `unit.duplicate`。
- **查询**（`get_unit`）：本地校验 + 可达子图分析（目标解析、环、直接步重复 rule、reachable hash、layer、深度）；成功返回 `layer_valid=1`、`layer`、`reachable_*`；失败按 §2.3/§2.4 映射并填 diag。
- **枚举**（`list_units`）：按 realm 列出本地记录（`layer_valid=0`；不要求目标已解析，便于完整装配枚举/部分图审计）；列表约定（cap 不足填 cap 项返回 `E_ARENA_FULL`，`*out_count` 总数）。
- **全图分析**（`analyze_units`）：分析集合=filter 0 时 realm 全部单元，否则 filter + 可达；行按 (unit_id, unit_version) 排序；成功返回 `LV_OK`+report.result=LV_OK+limits；失败返回首个错误状态并填 report.result/reason/failed_*；行缓冲不足：分析成功但 rows_cap 不足 → 填 cap 行、`*out_row_count`=总数、返回 `E_ARENA_FULL/unit.capacity`；rows==NULL/cap==0 允许（只填 report）。
- **状态/错误**：闭集不变；新增 detail token 见头注释（`unit.root_missing/root_duplicate/root_empty/root_domain/atomic_entry/private_face/face_kind/cycle/unknown_target/depth/reachable/capacity/...`）；`E_DEPTH_EXCEEDED` 仅本接口在层号超限时使用；未知/参数错误不产生副作用。
- **分析限制 flags**（成功/失败均置）：`INTERNAL_RECURSION_UNCHECKED`、`LAYER_STRUCTURAL_ONLY`、`FACE_BEHAVIOR_NOT_PROVEN`——防止把结构分析当行为/终止证明。

## 3 API / ABI / 状态机

- **ops 结构**：`lv_unit_ops` 含 `configure/register_unit/get_unit/list_units/analyze_units/stats`；`api_version=1`、`struct_size` 校验、reserved=0；`configure` 先于其他操作（arena、可选 faults、max_units）。
- **无独立状态机**：单元声明不可变（构造即终态），分析是只读派生；无“运行态/生命周期”；运行实例/Cell 生命周期仍在 `kernel/lifecycle.h`，结构声明与运行实例分离（D13 §3.2 “单元按构成、实例按身份”）。
- **无固定点**：分析是内核插件可选扩展（建议 kplug.meta_loader 导出），不新增 arena/句柄/判定器/门/通道；不暴露内部可变指针；用户 ABI 不涉及。

## 4 T5 MPS-21 覆盖（仅契约面）

| T5 要素 | M3.2 契约落点 | 验证提示/边界 |
|---|---|---|
| 观察载体：根编排、直接编排对象、公开面孔引用、直接引用与层号、原子角色 | `lv_unit_record`（root_face_id/atomic/layer/counts）、`lv_unit_edge`（ORCHESTRATES/REFERENCES）、`lv_unit_face`、`lv_unit_analysis_row` | `get_unit`/`analyze_units` 输出可枚举、可复算；与声明的 expected_reachable_hash 对照 |
| 正例：构造原子（无根编排），加只读参数依赖（公开面孔引用），层号变而原子角色不变；完整装配可枚举、可暴露多面孔；对照：加实际执行步骤改变构成 | 原子=无 ROOT/无 ORCHESTRATES；REFERENCES 只改 layer；ROOT ORCHESTRATES 使非叶；`list_units`/`analyze_units` 枚举；多 PUBLIC 面孔+AUX | A.4 例（§2.5）；再注册执行步骤/新版本后 atomic=0 且 root 唯一；对照层号变化不改 atomic/order/行为 |
| 负例：给原子加参数依赖却变原子角色；层号当优先级/调度依据；依赖引用私有面孔；根编排执行领域计算；同一行为规则多点定义；引用环；根可达集与声明不符 | 结构规则：atomic 仅由 ROOT/ORCHESTRATES 定；layer 无消费 API、`LAYER_STRUCTURAL_ONLY`、order 独立；PRIVATE→`unit.private_face`；DOMAIN 作 ROOT→`unit.root_domain`；重复 rule_id→`unit.rule`；环→`unit.cycle`；reachable 不等→`unit.reachable` | 负例逐一精确断言 status/detail；行为层“层号不作优先级”需比较改变层号前后行为/优先级一致；跨单元重复 rule_id 由验证清单审查；根内联领域计算需行为审查 |
| 故障注入：深层引用、多面孔、私有面孔引用变异、移除根编排、引用变化后重算层号；核对结构检查与可达对象 | 深度上限 64→`E_DEPTH_EXCEEDED/unit.depth`；face/entry 上界；私有目标拒绝；新版本移除 ROOT→`unit.root_missing`（或同时移除编排变原子）；新版本加/删 REFERENCES 后重算 layer/reachable；`analyze_units` 全图与 `get_unit` 子图 | 深层链 0..64 正例、>64 负例；变体注册为新版本；旧版本保留并仍可查询 |
| 判定条件：层号随只读依赖变而原子不变；原子无根；只引用公开面孔；层号不作优先级；根与可达集匹配 | 上述规则 + `expected_reachable_hash` + 固定分析限制 flags | 独立验证以黑盒/公共头构造正负例；本报告不宣称通过 |

**不宣称**：MPS-21 整项/ G1 通过；实现与独立验证（含行为探针）未做。

## 5 与 M1/M2/M3 的对接

- **M3.1 头**：未改 `protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle}.h`、`plugin/{protocol,meta}.h`；`unit.h` 不 include 它们，只依赖 `common.h`/`abi.h`/`kernel/fault.h`，避免耦合与循环。`lv_unit_ops` 建议由 **kplug.meta_loader** 作为可选扩展导出（`lvmps_unit_ops_v1`）；装配/清单校验可在阶段 2/4 前调用 `analyze_units`，但**未**扩展 `lv_assembly_request`（如需把 unit 声明纳入装配请求，走后续 L0 契约变更）。
- **M1/M2**：未改冻结头；未使用 M2 类型/快照；无新错误码/原因值（使用既有 `E_DEPTH_EXCEEDED`，本接口声明之）；不涉及 base/类型/CIC 目录。
- **D-4**（M6b 对接）：M2 快照格式不变；M6b 结构层版本化 retirement record 持久化 tombstone，并在快照/恢复导入后应用；M3 仅内存语义。已写入 `kernel/retire.h` 注释与本报告/M3 报告。
- **M4 对接**：`lv_meta_loader_ext_ops.resolve_symbol`（`kernel/retire.h`）供 M4 解析可选 `lvmps_auth_m4_v1`（及 M6a 可选处置扩展）；不定义/不 include M4 类型；缺失时调用方按失败关闭处理。既有 `get_hook_ops`（v1 auth/disposal/checker）、retire guard（AUTH/DISPOSAL/PLUGIN target + `unload_checked`）不变。
- **M6b**：无 include/无交叉依赖；unit 分析是纯结构，不触碰恢复/存储；深层引用/环与存储恢复无关。
- **kplug 清单**：不新增 kplug；`lvmps_unit_ops_v1` 为 kplug.meta_loader 可选扩展；MPS-30 的“清单=实际装载”由 M3 实现/验证登记。

## 6 自测命令与结果（WSL Ubuntu，GCC 11.4.0）

| # | 命令 | 结果 |
|---:|---|---|
| 1 | `printf '#include <lvmps/kernel/unit.h>\n' | cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only -x c -` | **OK**（首次缺 `lv_fault_log` 声明，补 `kernel/fault.h` 后通过） |
| 2 | 10 个 M3 头逐一同上编译（protocol.h、kernel/{protocol,assembly,slots,handover,lifecycle,retire,unit}.h、plugin/{protocol,meta}.h） | **10/10 OK** |
| 3 | 新/改头 ASCII 逐字节扫描（unit.h、retire.h） | **ASCII_OK** |
| 4 | 聚合自测：`cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude /var/tmp/m3_unit_selftest.c -o /var/tmp/m3_unit_selftest && /var/tmp/m3_unit_selftest`（源码副本 /var/tmp；include 10 新头 + M1/M2 核心头；13 项：常量/枚举/ABI/结构、D13 A.4 层号/原子不变性、层号≠优先级、结构纪律） | **`M3_UNIT_SELFTEST PASS: 13 checks`**，RC=0 |
| 5 | `bash tests/v111/harness/check-headers.sh` | **RC=0：`[headers] PASS: 41 public headers compile standalone (C17, -Werror); required set present; user/kernel surface separated`**（含 unit.h；required 旧 26/user-surface 未含 M3 新头，待 lead 集成） |
| 6 | `make check-ascii` | **RC=0：`OK ascii: 99 files`** |
| 7 | 未执行（显式） | `v111-check`/`v111-test`/`v111-harness`/`v111-plugins`/`check-doc`/`lock-test`；MPS-21 实现/独立验证；不把未执行计为通过 |

## 7 待 lead 审核/裁定

1. **头/符号归属**：新增 `kernel/unit.h` 与 `lvmps_unit_ops_v1` 作为 kplug.meta_loader 可选扩展；是否接受，或改由独立 kplug.unit / kernel/assembly 导出（本任务未新增 kplug）。
2. **模型确认**：ROOT（流程唯一入口）/ATOMIC（原子入口）/AUX（CONTROL 辅助入口）三入口角色；非叶恰好一个 ROOT+≥1 ORCHESTRATES；原子无 ROOT 且恰一个 ATOMIC；ORCHESTRATION 面孔必须且只能绑定 ROOT；AUX 仅 CONTROL；是否与你的 MPS-21 补丁要求一致。
3. **rule_id 语义**：DOMAIN 面孔必填非零、单元内唯一；根直接编排的步骤间不得重复 rule_id；跨单元/传递重复是否要更强拒绝（当前仅结构层 direct-step 检查 + 供验证清单审查）；是否需要在组装级做“全可达集 rule_id 唯一”检查。
4. **reachable_hash 口径**：包含全部直接边传递闭包（ORCHESTRATES+REFERENCES），排序 (unit_id, unit_version)，`str||u64||u64`；空集 offset；`expected_reachable_hash` 可选（0=不声明）。请确认。
5. **层号边界/深度错误**：`LVMPS_UNIT_MAX_LAYER=64`、`E_DEPTH_EXCEEDED`（50）由本接口声明使用；是否接受或改用 `E_OUT_OF_SCOPE + LV_REASON_DEPTH_EXCEEDED`。
6. **“面孔不复制业务选择”/“根编排不执行领域计算”**：结构层已用 PRIVATE/CONTROL 引用拒绝、DOMAIN 作 ROOT 拒绝、root rule_id=0、重复 rule 检查覆盖可机械部分；行为层（根不内联摘要、不把分支表交调用方）需独立验证行为探针。请确认验证口径。
7. **内部递归**：单元图不含自引用（自引用按 unit.cycle 拒）；实现内递归终止由类型/检查器预算或独立验证另证；分析报告固定标记 UNCHECKED。请确认不要求 unit.h 承载递归终止证明。
8. **集成**：`lv_assembly_request` 未加 units；如需装配阶段直接消费 unit 声明，请裁定字段/L0 变更；README/harness/contract_check 需由 lead 更新为 36 M3 头（当前树 41）；`required` 加 unit.h、`contract_check` 增 M3.2 断言。
9. **M4 `resolve_symbol`**：是否接受在 `lv_meta_loader_ext_ops` 追加此供应原语（仅供 M4/M6a 解析可选扩展符号；不定义 M4 类型）；若担心扩面可让 M4 实现期另加，但当前已落盘供评审。
10. **D-4 落点**：已写入 `kernel/retire.h` 注释与 M3 报告；请确认措辞与“M6b retirement record 应用在快照导入之后”的接口说明。
11. **MPS-21 证据边界**：本补丁只给契约/结构分析 API；G1 仍需 M3 实现 + 独立验证（正例/负例/故障注入/行为探针），不由本报告关闭。

## 8 未完成/未覆盖与风险（显式）

1. **无实现/无桩/无验证**：`lvmps_unit_ops_v1` 未实现；`register/get/list/analyze/stats` 无服务符号；MPS-21/G1 未通过；旧 309 与 M1/M2 证据不计入。
2. **契约—实现风险**：不可变单元版本的哈希规范化、目标延迟解析（前向引用/环）、可达集 hash、直接步 rule 重复、层号重算等由实现负责；若实现偏离规范编码则独立复算会失败（应为显式拒绝，不是修复）。
3. **行为层未由结构证明**：`FACE_BEHAVIOR_NOT_PROVEN` 明确；根编排执行领域计算（如把摘要算法内联进根）、同一行为规则跨单元重复、面孔复制业务选择的行为表现需类型/检查器/行为探针/审查；结构层只能给代理约束。
4. **内部递归**：本分析不证明终止；`INTERNAL_RECURSION_UNCHECKED` 显式；需要另行验证（预算/递归界/证明）。
5. **层号语义**：无 API 把 layer 作优先级/调度/版本/域；若上层模块（M5/调度）想用层号做选择，需另立契约并重新审核——本头不提供此语义。
6. **与 M3.1 的集成**：unit 声明未进入 `lv_assembly_request`；装配/清单如何注册/分析单元由实现/lead 决定；如需装配期强校验，需 L0 变更/实现接线。
7. **跨进程/跨语言**：结构记录同域布局；无 wire codec；跨域结构交换由 M8/版本化 codec 处理。
8. **MPS-21 行为/故障证据**：深层链 >64、环链定位、多面孔、私有引用变异、移除根编排、引用变化重算、非法 rule 重复等最终需实现 + 独立验证；本任务仅契约 + 自测向量。

## 9 复跑命令

```sh
# WSL Ubuntu，仓库 /mnt/c/Users/xingg/Desktop/lv-MPS
for rel in protocol.h kernel/protocol.h kernel/assembly.h kernel/slots.h kernel/handover.h kernel/lifecycle.h kernel/retire.h kernel/unit.h plugin/protocol.h plugin/meta.h; do
  printf '#include <lvmps/%s>\n' "$rel" | cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude -fsyntax-only -x c -
done
cc -std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -D_POSIX_C_SOURCE=200809L -pthread -Iinclude /var/tmp/m3_unit_selftest.c -o /var/tmp/m3_unit_selftest && /var/tmp/m3_unit_selftest
bash tests/v111/harness/check-headers.sh
make check-ascii
```

## 10 协调记录

- **lead**：task-36 描述（MPS-21 归 M3；单元/原子/根编排/入口绑定/直接引用边/公开面孔；跨单元环；层号=最大引用层+1；内部递归另验；层号不作优先级/版本/域；散列原子加只读参数依赖层号变原子不变；根唯一、叶无根、面孔不复制业务选择；API/错误映射/自测；只写 M3 头与报告）。D-4 裁定（M2 快照不变；M6b 结构层版本化 retirement record 在快照导入后应用）已纳入 `kernel/retire.h` 与 M3 报告补记。
- **m6b-contract**：完成通知与 D-4 登记（报告 §5 D-4）；其 recovery 不 include/drive handover/lifecycle；本补丁无冲突。
- **m4-contract**：请求 `lvmps_auth_m4_v1` 获取面；已在 `kernel/retire.h` 的 `lv_meta_loader_ext_ops` 追加 `resolve_symbol`（不改既有字段），并会在回信告知；M4 报告可登记“M3 提供可选符号解析原语，M4 解析 `lvmps_auth_m4_v1`，缺失时 provider_caps=0/失败关闭”。
- **未越权**：未改 M1/M2 头、README、harness、Makefile、scripts、旧树、external、D13；未写实现；未提交。

## 11 交付清单

- 公共头：`include/lvmps/kernel/unit.h`（新）；`include/lvmps/kernel/retire.h`（D-4 注释 + `resolve_symbol` 追加）。
- 报告：`audit/implementation/v111-m3-unit-report.md`（本文件）；`audit/implementation/v111-m3-contract-report.md` 补记。
- 临时自测：`/var/tmp/m3_unit_selftest.c`、`/var/tmp/m3_unit_selftest`（仓库外）。
- 未改动：既有 26 头、M3.1 其余 9 头、README、harness、Makefile、scripts、旧树、external、D13；未提交。

## 12 冻结确认（lead 评审，2026-12-19）

- 评审文件：[v111-m3-contract-review.md](v111-m3-contract-review.md)；结论：**M3 公共头与契约冻结（10 头，含 `kernel/unit.h`）**；task-36 接受。
- MPS-21 裁定：`unit.h`/`lvmps_unit_ops_v1` 归 `kplug.meta_loader` 可选扩展（不新增 kplug/固定点）；ROOT/ATOMIC/AUX 与根/原子/叶规则确认；`rule_id` 单元内唯一 + 根直接步骤重复拒绝，不要求跨单元全可达集唯一；层号/可达集/环/上限 64（接口声明使用 50）/`E_DEPTH_EXCEEDED`/`reachable_hash` 口径确认；原子性与引用深度分别计算、层号不兼优先级、内部递归另验、A.4 向量确认；行为层（根不内联领域规则、面孔不复制选择、层号不作优先级）由独立 M3 验证/对抗探针承担，结构层不宣称证明行为；报告限制 flags 接受；`lv_assembly_request` 本次不加 units（如需消费另立 L0）；`resolve_symbol` 保留；D-4 按结构层 retirement record/M6b 持久化/M2 快照不变。
- 后续：README/harness/required/user-surface/`contract_check` 由 lead 在 M4/M6b 头与 M7 构建稳定后统一整合；冻结后变更走显式 L0；本代理按指示**保持停写**（仅本报告文档补记）；未提交。

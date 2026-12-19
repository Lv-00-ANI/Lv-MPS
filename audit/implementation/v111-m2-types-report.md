# lv-MPS v1.11 M2.3 类型系统完整报告（task-29）

| 项 | 内容 |
|---|---|
| 任务 | task-29：M2.3 类型系统完整（用户类型/检查链/编译视图/重验/快照/所有权/用户检查） |
| 执行者 | m2-types |
| 日期 | 2026-12-18 |
| 状态 | **实现、测试与集成回归完成**；本报告只陈述已执行证据；不宣称任何 MPS 整项或 M2 出口/G 门通过；不提交 |
| 写区 | `src/v111/kernel/type/**`、`src/v111/internal/type/**`、`src/v111/plugins/initial/kplug_{type_system,base_types,base_checkers}.c`、`tests/v111/{unit,negative,adversarial}/*m2_type*`（含新增 `m2_type_test_util.h`）、本报告 |
| 未改动 | `include/lvmps/**`（按 m2-contract 冻结头实现；L0-M2-02 由 lead 落盘）、`Makefile`、`scripts/**`、`tests/v111/harness/**`、`tests/v111/independent/**`、`audit/verification/**`、旧 `src/tests/examples`、`external/`、D13/提案正文；未执行 git commit/push/reset/checkout/clean |
| 依据 | AGENTS.md；D13 v1.11（§5.4/§6.5/§9.5/§11/§12/§13/§17–§19、附录 B/C）；P-013（D2–D4/D7/D9）；架构报告 §7/§11/§18；T5 MPS-41/42/43/45/47；`v111-m2-contract-review.md`、`v111-m2-contract-report.md`、冻结 26 头（`type.h`/`kernel/type.h`/`kernel/cic.h` 等）；M1 冻结评审与类型报告；`audit/verification/v111/M2/**` oracle |
| 环境 | WSL2 Ubuntu 22.04；GCC 11.4.0；独立构建 `BUILD=/var/tmp/lv-mps-m2-types`；CIC 只读编译 `libcic.a`（未改 `external/`） |

## 0. 结论摘要

1. **API=2 与 M1 兼容**：`kplug.type_system` 以 `LVMPS_TYPE_SYSTEM_API_VERSION=2`、`struct_size=sizeof(lv_type_system_ops)` 导出全部 M1 操作与 9 个 M2 追加操作（`export_snapshot/import_snapshot/get_current_type/verify_type_pin/compile_check_view/get_check_view/invalidate_check_views/revalidate_check_views/check_view_stats`）；M1 字段/错误/操作语义保持，M1 类型测试 4 个 unit/6 个 negative/3 个 adversarial 全绿（§5.2）。
2. **用户类型/检查器链**：沿用 M1 用户 ABI 与注册规则（依赖闭合/版本匹配/单一 base 根/无自环/多根拒绝；成员链到 base；检查器依赖与类型构成对应；base 命名空间/ID/tag/FLAG 自证拒绝；同 `(id,version)` 幂等/异内容冲突；SLOW 检查器仍拒绝 `SLOW_PATH_DISALLOWED`）。M2 新增检查器依赖解析的**固定解析索引**（`dep_resolved_index`）：注册时确定的依赖版本在后续出现新 checker 版本时不被改写，旧类型绑定的闭包/根保持固定。
3. **类型/检查器 supersede、current 与 TypePin**：注册同 `type_id` 新版本使旧 current→`SUPERSEDED`（旧记录/旧绑定/旧视图/旧 pin 不变）；`get_current_type` 返回唯一 REGISTERED 版本；`verify_type_pin` 只按精确 `(type_id,type_version,content_hash)` 核验（`pin.missing`/`pin.mismatch`/`pin.args`），绝不取 latest；M2 无 unregister/retire/delete。
4. **编译检查视图/重验/失效与门版本**：注册 type 成功即编译 VALID 视图（type/checker 绑定、闭包哈希、模型 hash、根、CIC 证据三元组、表示版本）；compile 命中/新建、invalidate→STALE、revalidate（绑定/闭包/根重验 + CIC 重判；证据三元组变化或被失效则重编；失败→INVALID 保留精确错误/预算）、stats 全部落盘。fast CHECK 门钩子只用 VALID 视图：STALE→`E_CONSTRAINT_CHANGED`（保留 stale_reason、detail `view.stale`），INVALID→保留精确失败码/预算（detail `view.invalid`）；新 type 版本不使旧版本视图失效（旧实例固定旧版本）；`view_epoch` 为类型侧视图集 epoch，与 gate Cell `view_epoch` 不同域不比较；门提交点版本复核仍由 gate/constraint 路径负责。
5. **类型快照导出/导入/恢复**：按 `type.h` 规范容器（64B 头 + checker/type 排序 payload + payload_hash/snapshot_hash）确定性导出；`lv_bytes_out` 语义（容量不足零写入/required/E_ARENA_FULL+snapshot.size）；导入完整校验（magic/version/malformed/hash/record/closure/base/checker/root/phase/conflict/capacity/CIC），checker 绝不来自快照（base 由初材、user 由插件路径先注册且元数据逐项一致）；只增合并/防回退/防复活；`VERIFY_ONLY` 零变更；新追加 type 经当前 decider 重判并编译有效视图；失败零状态变化；空内容（仅 base 根、无 USER 类型）导入还原快照 generation（同绑定同字节），已有 USER 类型时无变化保持、有变化 `max(cur,snap)+1`（L0-M2-02 注释澄清）。
6. **所有权五维与基础目录扩展**：`lv_type_ownership` M2 扩展定义完整校验（present = dim/action/effect 任一非零；dim_decls 必覆盖全部声明维恰好一次、holder/rule 非空有界、SEPARABLE/COATTACHED 互斥、flag 已知；action 名唯一/mask 非零且为声明维子集/flags=0；effect_attribution 非空；action 可为空）；base 11 项全部填充完整扩展（每维声明 + transfer/end/delegate 动作 + 效果归属），用户类型可选（M1 档保持 M1 哈希；扩展存在时在 M1 哈希流后追加 `LVMPS_TYPE_OWNERSHIP_HASH_MARKER` + 扩展块）。11 项目录/必需根/保留区间不变。
7. **缺陷闭环 I-1（m2-verifier 预检）**：import 追加 type slot 后元素字符串指针未重绑，scratch 释放后悬空 → import 后 export/get_type SIGSEGV/抖动。修复 `ts_type_slot_rebind` 全量重建元素指针数组与 dim/action 字符串指针；audit 了 view/type 全部 scratch→registry 路径；新增堆 churn 回归（import→export/get_type/resolve_root/旧快照合并前后逐字节），valgrind 全绿；m2-verifier 复验 P04 54/54。
8. **验证**：M2 新增 3 个 unit（snapshot 66 断言、views 45、ownership 31）、5 个 negative、2 个 adversarial（snapshot 原子性/并发导出 9、view 失效重验并发门准入 7），本机独立 BUILD 全 PASS；全量 `v111-test` 在 22:52 快照为 136/137（唯一失败 `adv_cic_m2_cache_isolation` 属 m2-cic 缓存测试，非本任务写区）；M1 独立探针私有复跑 P01–P11 全 pass **202/0/0**、EU1–EU8 通过（run 目录在 `/var/tmp`，未写入 `audit/verification`）；5 个 M2 测试在 valgrind 下 rc=0 无错误。m2-verifier 预检报告（lead 转述）：P01–P11 287/287、EU1–EU8、I-1 复验通过；正式 signoff 由 lead 冻结快照后另跑。

## 1. 交付文件

| 文件 | 改动 | 内容 |
|---|---|---|
| `src/v111/internal/type/type_state.h` | 新增 | M2 内部状态/槽/视图槽结构、共享 helper 原型（仅实现与实现侧测试用，非公共 ABI） |
| `src/v111/kernel/type/type_system.c` | 重写扩展 | API=2、M1 注册/根/CIC/seal/stats、ownership M2 扩展与哈希规则、CIC 证据三元组、固定依赖解析、get_current_type/verify_type_pin、type slot 统一 rebuild + view 发布衔接 |
| `src/v111/kernel/type/type_view.c` | 新增 | 编译检查视图、闭包/根/内容哈希、compile/get/invalidate/revalidate/stats、fast CHECK 门钩子（VALID/STALE/INVALID 语义） |
| `src/v111/kernel/type/type_snapshot.c` | 新增 | 规范快照导出/导入/校验/只增合并/current 规则/generation/VERIFY_ONLY/CIC 重判/视图编译/原子应用 |
| `src/v111/kernel/type/base_types.c` | 扩展 | 11 项 base 类型填充完整 M2 ownership 扩展（每维声明/动作规则/效果归属）；目录/必需根不变 |
| `src/v111/kernel/type/base_checkers.c` | 未改 | 11 项 base 检查器（M1 已满足） |
| `src/v111/kernel/type/README.md` | 更新 | 模块职责/文件/边界/证据入口（替换 M0 占位 README） |
| `src/v111/plugins/initial/kplug_{type_system,base_types,base_checkers}.c` | 未改（核对） | 包装源已按 API=2 宏/结构编译；type_system 包装导出 `lvmps_type_system_ops_v1` 指向宿主导出实现 |
| `src/v111/internal/type/type_internal.h` | 未改 | 初材包装 helper/预算/容量/插件 id 不变（plugin descriptor version 保持 1，API 版本在 ops 内为 2） |
| `tests/v111/unit/m2_type_test_util.h` | 新增 | M2 实现侧测试夹具：ownership 扩展构造、版本化 checker/type、证据覆盖 decider、快照独立校验/篡改重算哈希/churn helper |
| `tests/v111/unit/m2_type_snapshot_test.c` | 新增 | 66 断言：布局/确定性/大小查询、fresh import/同绑定字节一致、idempotent/VERIFY_ONLY、新快照前移 current、旧快照不回退、TypePin、checker 缺失/不符、CIC 重判（PROBLEM/缺 decider）、fork/reactivation 冲突、tamper（magic/version/hash/truncated/trailing/record/base/closure/root）、堆 churn 回归 |
| `tests/v111/unit/m2_type_views_test.c` | 新增 | 45 断言：base/user 视图、hit、闭包/证据字段、invalidate→STALE→gate `E_CONSTRAINT_CHANGED` 零回调+BLOCKED 事实、revalidate 重编/保持 VALID、新版本不失效旧视图、旧/新 type_version 绑定行为、缺 decider→INVALID→精确失败码、证据版本变化→重编、stats 计数 |
| `tests/v111/unit/m2_type_ownership_test.c` | 新增 | 31 断言：base 11 项扩展完整性；M1 档/扩展档哈希与版本冲突；空 action 合法；12 类 partial/非法扩展拒绝与零副作用 |
| `tests/v111/negative/neg_m2_type_*.c`（5） | 新增 | ownership partial、snapshot tamper、snapshot missing checker、stale view gate、snapshot fork；精确退出码/原因/零副作用 |
| `tests/v111/adversarial/adv_m2_type_*.c`（2） | 新增 | snapshot 原子性（7 类篡改+重算哈希均零变更）与并发导出/恢复；view invalidate/revalidate 并发门准入（仅 OK 或 `E_CONSTRAINT_CHANGED`，零回调/一致计数/快照不受视图影响） |
| 本报告 | 新增 | `audit/implementation/v111-m2-types-report.md` |

未改：`include/lvmps/**`、`Makefile`、`scripts/**`、`tests/v111/harness/**`、`tests/v111/independent/**`、`audit/verification/**`、旧树、`external/`、D13/提案。测试由 Makefile 自动发现，无需改构建入口。

## 2. 设计要点

### 2.1 API=2 与 M1 兼容

- `lvmps_type_plugin_init` 设置 `ops.api_version=2`、`ops.struct_size=sizeof(lv_type_system_ops)` 并填充 M2 操作；`kplug.base_checkers/base_types` 的 `ts->api_version != LVMPS_TYPE_SYSTEM_API_VERSION` 检查与初材组/探针在同一宏下编译。
- 9 个 M2 操作以追加字段提供；M1 8 个操作与 `lv_type_record/lv_checker_record/lv_type_root_info/lv_type_system_stats` 字段不变。M1 记录中 `ownership` 前部字段不变，M2 扩展尾部零值= M1 档。
- M1 错误映射/原因闭集不变；M2 新操作在 `(status, reason)` 外以 `diag.detail` 稳定 token 区分（`type.h` `LVMPS_DETAIL_*`），不新增错误码/原因。

### 2.2 检查器/类型依赖链与固定解析

- 注册校验顺序与 M1 一致；检查器依赖在注册时按 `(id, min_version)` 选最高已注册版本并把 slot 索引记入 `dep_resolved_index[]`；视图闭包与重验使用该固定解析，后续新增 checker 版本不会改写既有绑定闭包。视图闭包=绑定 checker + 传递依赖，按 `(checker_id 字节序, version)` 升序计入 `closure_hash`。
- 仍拒绝：自依赖、重复依赖、未知/版本不足依赖、多根、无根；SLOW(`SLOW_PATH_DISALLOWED`)、零预算、未绑定类型、base 类型/命名空间；用户类型须有已注册成员链到 base、绑定 rooted checker、依赖对应构成成员且 checker 根 base 在成员链可达。

### 2.3 快照格式与哈希

- 严格按 `type.h`：64B 头（magic `LVMPS-TS`、format/schema/type_contract、flags=0、generation、checker/type 计数、payload_len、payload_hash=FNV(payload)、snapshot_hash=FNV(header[0..55]||payload)）；payload=checker_section||type_section，各自 u32 count + 有序记录；checker 按 `(checker_id, version)`、type 按 `(type_id, version)` 严格升序且无重复；字符串为 u32 len+bytes（无 NUL；拒绝内嵌 NUL）；所有权 M2 扩展块始终编码（全零= M1 档）。
- 导出包含全部 checker 与全部 type 版本（含 SUPERSEDED 与 current 标记）；不含 checker 函数指针/root 派生/pins/Cells/lease/故障/缓存/视图。FNV-1a 64 仅完整性/追溯（非密码学）；结构/根/闭包/CIC/绑定校验才是权威。
- 模型/类型 content hash：M1 档与 M1 逐字节相同；扩展存在时在 M1 哈希流后追加 `LVMPS_TYPE_OWNERSHIP_HASH_MARKER`（u32 LE）+ dim 声明 + action 规则 + effect attribution（顺序见 `kernel/type.h`）。导入时由字段独立重算并与记录 `content_hash` 比对。

### 2.4 导入校验顺序与错误映射

解析/结构校验在锁外（checker→type 解析与记录自校验、canonical 排序、哈希）→ 锁内 `snap_plan_locked`（phase→checker 匹配→base 根逐字段匹配→checker 闭包/根 DFS→type 成员闭包/深度/根/构成对应→binding/content hash/tag 唯一→merge/current 规划→容量）→ 解锁对新增 type 逐个 CIC 重判→ 锁内 generation 令牌复核→准备新视图→原子应用（status 更新→追加 type→发布视图→generation→结果）。任何失败零状态变化。

| 情形 | status / reason | detail |
|---|---|---|
| 参数/struct_size/flags/opts | `E_INTERNAL / INTERNAL` | `snapshot.args` |
| magic 不符 | `E_TYPE_MISMATCH / TYPE_MISMATCH` | `snapshot.magic` |
| format/schema/contract 不符 | `E_TYPE_MISMATCH / VERSION_MISMATCH` | `snapshot.version` |
| 长度越界/截断/尾随/乱序/重复/保留位/计数超界 | `E_TYPE_MISMATCH / TYPE_MISMATCH` | `snapshot.malformed` / `snapshot.size`（导出缓冲） |
| payload/snapshot 哈希不符 | `E_TYPE_MISMATCH / TYPE_MISMATCH` | `snapshot.hash` |
| 记录字段/模型哈希/content hash/binding 与 checker 不符 | `E_TYPE_MISMATCH / TYPE_MISMATCH`（ownership 缺项可保留 `MISSING_COVERAGE`） | `snapshot.record` |
| 快照闭包缺 checker/依赖/成员/base 根 | `E_TYPE_MISMATCH / MISSING_COVERAGE` | `snapshot.closure` |
| 快照 checker 未注册 | `E_TYPE_MISMATCH / MISSING_COVERAGE` | `snapshot.checker` |
| 快照 checker 元数据不符 | `E_TYPE_MISMATCH / TYPE_MISMATCH` | `snapshot.checker` |
| base 根未安装/缺失 | `E_NOT_READY / NOT_READY` | `snapshot.base` |
| base 记录与内核根不符/未知 base 身份 | `E_OUT_OF_SCOPE / OUT_OF_SCOPE` | `snapshot.base` |
| 未 seal 出现 USER 记录 | `E_NOT_READY / NOT_READY` | `snapshot.phase` |
| 根/自证（无根、环、自成员、用户 BASE_ROOT/base 命名空间、多根） | `E_OUT_OF_SCOPE / OUT_OF_SCOPE`（缺项可 `MISSING_COVERAGE`） | `snapshot.root` |
| CIC 重判 PROBLEM | `E_TYPE_MISMATCH / TYPE_MISMATCH`（保留原因/预算） | `snapshot.cic` |
| CIC UNDECIDABLE/缺 decider/预算 | `E_UNJUDGED / 保留原因 + budget_kind` | `snapshot.cic` |
| (id,version) 异内容 / current 回退或分叉 / 复活 | `E_TYPE_MISMATCH / VERSION_MISMATCH` | `snapshot.conflict` |
| 追加超 registry/view 容量 | `E_POOL_FULL / CAPACITY` | `snapshot.capacity` |
| 导出缓冲不足 | `E_ARENA_FULL / CAPACITY`（info 仍填，零写入，out->len=required） | `snapshot.size` |

**current 规则（与 m2-contract 裁定一致）**：每 type_id 快照恰一 REGISTERED（S），registry 当前 R。R=0→S 新 current；S=R→保持；S≠R 且快照含 R 标 SUPERSEDED 且 S 不存在 registry→前移（S 追加 current、R→SUPERSEDED、status_updates++）；S≠R 且快照含 R 标 SUPERSEDED 而 S 已是 registry 非 current→`snapshot.conflict`；快照不含 R→保持 R，快照版本追加/保持为 SUPERSEDED（S 即使为快照 current 也不激活，若 S 已非 current 保持原状）。每条非 current 快照版本追加为 SUPERSEDED；已有记录永不删改（除可证更新的 R→SUPERSEDED）。

**generation**：正常注册成功（checker/type 非幂等追加或 supersede）每次 +1；导出为当前值。导入：registry 无任何 USER-origin type（仅内核 base 根）→ 还原 snapshot generation（重导出同字节）；已有 USER 类型时，无追加/状态/current 变化→保持不变，否则 `max(cur,snap)+1`。（L0-M2-02 已在 `kernel/type.h` 注释明确。）

### 2.5 编译视图与门钩子

- `lv_check_view_info`：type/version/content_hash、checker 绑定、闭包（`closure_hash/closure_count`）、模型 hash/format/encoding、根（depth/type/version/checker）、CIC 证据三元组（kind/version/digest）、表示版本、`view_id/view_version/view_epoch/state/stale_reason`、`content_hash`（不含 id/version/epoch/state/计数）、created/validated generation。
- 注册 type 成功：在发布 type 槽前先发布 VALID 视图（先发布视图、后发布 type，release/acquire 使锁无关钩子看到 type 时必能看到有效视图）。
- `compile_check_view`：最新视图 VALID 且按当前权威重算的 canonical hash 相同→hit（`compile_hits++`，epoch 不变）；否则锁外重跑 CIC 判定，锁内校验绑定/闭包/根，发布新视图（id/version/epoch 单调递增，旧 VALID→STALE(VERSION_MISMATCH)），`compiles++`。错误：未知 type→`E_OUT_OF_SCOPE/MISSING_COVERAGE view.unknown`；坏格式→`E_TYPE_MISMATCH/VERSION_MISMATCH view.args`；缺 checker/依赖→`E_UNJUDGED/CHECKER_UNAVAILABLE view.checker_missing` 或 `E_OUT_OF_SCOPE/MISSING_COVERAGE view.binding`；CIC PROBLEM→`E_TYPE_MISMATCH/TYPE_MISMATCH view.cic_problem`；CIC UNDECIDABLE→`E_UNJUDGED` 保留原因/预算 `view.cic_undecidable`；容量→`E_POOL_FULL/CAPACITY view.capacity`。
- `invalidate_check_views(filter, reason,...)`：reason 须为已知非 NONE；默认仅 VALID→STALE，`target_state` 限定状态；变更时 epoch++、`invalidations++`；无匹配返回 OK matched=0；不改 type/其他视图；非法参数→`E_INTERNAL view.args`。
- `revalidate_check_views(filter, result,...)`：按 `(type_id,type_version)` 取最新视图（旧视图永不复活）；重验绑定/闭包/根并重跑 CIC；证据三元组/绑定不变且仍 VALID→`still_valid++`（validated_generation 更新）；否则新判定 LEGAL→新视图（旧→STALE；`recompiled++`）；失败→最新视图 INVALID（`failed++/invalidated++`，保留失败 status/reason/budget，继续其余）；返回 OK 表示已处理 filter；逐视图失败在 result。
- 门钩子：tag/version 解析同 M1；无 type→`E_UNJUDGED/MISSING_COVERAGE`；type 存在但无视图或 STALE→`E_CONSTRAINT_CHANGED/VERSION_MISMATCH`（或 stale_reason）detail `view.stale`；INVALID→若存精确失败码则用其（如缺 checker→`E_UNJUDGED/CHECKER_UNAVAILABLE`、缺绑定→`E_OUT_OF_SCOPE/MISSING_COVERAGE`、CIC PROBLEM→`E_TYPE_MISMATCH/TYPE_MISMATCH`、CIC UNDECIDABLE→`E_UNJUDGED` 保留原因/预算），否则 `E_CONSTRAINT_CHANGED`；detail `view.invalid`；VALID→调用绑定 checker（`facts_codec=0`、空 facts、视图 budget、`query.view_epoch=request.versions.view_epoch` 原样），三态/错误/非法 verdict 映射与 M1 相同。非 VALID 拒绝累计 `state_rejects`；gate 统一写 BLOCKED 事实、零回调/零预留。
- `view_epoch` 双域：类型侧 epoch（编译/失效递增，存于 view）与 gate Cell `versions.view_epoch`（constraint install 赋值）不数值比较；门提交点版本变化仍由 gate/constraint hook 复核。

### 2.6 所有权与基础目录

- M2 扩展 present 定义：`dim_decl_count>0 || action_rule_count>0 || effect_attribution_rules!=NULL`；present 时须完整：`dim_decl_count==popcount(dimensions)` 且按位各一次、effect_attribution 非空、action_rules 可空；部分扩展→`E_TYPE_MISMATCH/MISSING_COVERAGE`；未知 flag/非零 action flags/列表结构非法→`E_INTERNAL`。
- base 11 项（memory/cpu/gpu/path/handle/quota/effect/ownership/service/external_io/exec）各自按声明维填充 dim_decls（resource：SEPARABLE|END_ON_TERMINATE；effect/lifecycle：COATTACHED|END_ON_TERMINATE；definition：NON_TRANSFERABLE；domain：NON_TRANSFERABLE|COATTACHED）、动作规则（transfer=可转移维、end=全部声明维、delegate=SEPARABLE 维，均非零子集且名唯一）、非空 effect attribution；M1 列表字段保留。
- 类型层只判声明可采纳性；转移/END/授权/资源执行不在本服务（M2/M4/M6/M8）。base 扩展项仍为类型层目录/声明；不宣称 GPU/路径/外部 I/O/执行能力已实现。

### 2.7 缺陷 I-1 修复与同类路径审计

- 根因：`*dst = ty[ti]` 复制 scratch slot 的“元素指针数组”（`abs_ptrs[i]...`、dim/action 字符串指针）指向 scratch 内嵌数组；`ts_type_slot_rebind` 只重设数组头指针，未把元素/字符串指针重指到 dst 自身存储；scratch 释放后悬空。
- 修复：`ts_type_slot_rebind` 全量重建 11 组元素指针（循环 `TS_MAX_LIST`）+ `dim_decls`/`action_rules` 全量字符串指针（`TS_MAX_DIMS`/`TS_MAX_ACTIONS`），随后再设 own/comp/binding/rec 指针。import apply、type 注册、snapshot 视图准备均经该函数。
- 同类路径：view 槽 publish/import apply 后均调用 `ts_view_rebind`（info 的 checker/root 指针指向 view 槽自身数组）；snapshot 计划/校验阶段只读 scratch 或 registry 存储，不把 scratch 指针写入 registry；apply 后 scratch model bytes 所有权移交给 dst（scratch 置 NULL，清理不重复释放）。
- 回归：`m2_type_snapshot_test` 在 import 后、旧快照合并前后、fresh restore 后执行 `m2ty_churn`（64×8KiB 填 0xEE 后释放）再 export/get_type/resolve_root 并逐字节比对；valgrind 全绿；m2-verifier P04 54/54 复验通过。

## 3. 契约与实现裁定记录

1. **API=2 / evidence=2（L0-05/L0-06）**：type_system 按 `kernel/type.h` API=2 导出 M2 操作；CIC 证据三元组直接取 judge LEGAL verdict 的 `evidence.{kind,version,digest}`（m2-cic 将 version 置 2）；若 kind 非 CIC 则合成 `kind=CIC, version=evidence.version 或 LVMPS_CIC_EVIDENCE_VERSION, digest=FNV(model)`；重验比较三元组，version 变化触发重编新视图（测试用证据覆盖 wrapper 验证）。
2. **generation 口径（L0-M2-02）**：`empty registry` 实指“无 USER 类型记录（仅内核 base 根已装）”；恢复同绑定要求重导出一致；已有 USER 类型时按 `max(cur,snap)+1`。lead 已更新 `kernel/type.h` 注释，行为不变。
3. **类型内容哈希**：M1 档逐字节沿用 M1 输入；扩展存在时按 `kernel/type.h` 顺序追加 marker+扩展块。公共头未规定 M1 哈希字节流，测试/独立验证以“同内容幂等、异内容/扩展/版本冲突、导入重算校验、快照篡改拒绝”观察，不依赖固定哈希常量。
4. **检查器 SLOW**：M1/M2 type hook 只宿主 fast；SLOW 注册拒绝（`E_OUT_OF_SCOPE/SLOW_PATH_DISALLOWED`），慢路径/解释器/跨进程检查器属后续里程碑；M2 不提供 unregister/retire。
5. **视图容量**：实现上限 `TS_MAX_VIEWS=512`（bounded，不静默淘汰）；超限失败关闭 `E_POOL_FULL/CAPACITY view.capacity`；注册时视图容量不足使注册失败且回滚 type 槽（无半注册）。
6. **快照视图编译**：import 仅对新增 type 编译视图（使用重判证据），已存在 type 的视图不因 import 清理；失败导入零视图变化。
7. **导出缓冲**：`cap<required` 零写入、`out->len=required`、`E_ARENA_FULL/CAPACITY`、detail `snapshot.size`；`buf=NULL,cap=0` 仅作大小查询（仍返回 E_ARENA_FULL + required）；大于 `LVMPS_TYPE_SNAPSHOT_MAX_BYTES` 拒绝。
8. **多实例/隔离**：每包装映射一实例（M1 约定）；同路径双活跃实例仍非 M2 支持范围；M2 无持久化/跨进程/恢复编排。

## 4. 未覆盖与限制（显式保留）

1. **M2 范围**：无 checker/type unregister/retire/delete、无引用保护卸载/共享生命周期（M3，MPS-45 仅版本固定切片）；无持久类型快照文件/结构库写入/恢复编排/首差异隔离执行（M6b）；无 CIC 判定池/缓存于类型系统内（属 m2-cic `kplug.decider_cic`，类型视图只缓存自身派生结果）；无慢/解释器/跨进程检查器；无多进程/隔离/性能/TSan/断电耐久（M8/M6b）。
2. **所有权**：只做声明校验与可采纳性；转移/END/授权/资源执行、域治理、GPU/路径/额度/外部 I/O/执行入口的真实资源能力未实现；base 扩展项为声明性目录。
3. **快照**：仅类型/检查器定义与合并；不含任务/租约/临时授权/Cell/故障/outbox/缓存/pin/视图；不提供撤销/tombstone（记录只增）；不执行持久化或“隔离争议版本”，调用方比较规范字节并报告首差异（M6b）。
4. **验证局限**：新增测试为同进程实现侧与本地 valgrind；ASan 未单独构建（valgrind 无错误）；并发测试覆盖导出/注册与 view invalidate/revalidate/gate 交错，未做大规模压力/性能采样；M1/M2 独立探针由独立验证方执行，本报告只引用其通过结果；全量 v111-test 在本代理快照下唯一失败为 m2-cic 的 `adv_cic_m2_cache_isolation`（缓存 entries/misses 断言），不属本任务写区，需 m2-cic 收口后由 lead 复跑。
5. **不关闭 MPS**：MPS-41/42/43/45/47 仅 M2 切片证据；不宣称整项或 M2 出口/G 门通过；旧 309 不计入。

## 5. 验证与证据

### 5.1 环境与命令

```sh
# WSL2 Ubuntu 22.04, GCC 11.4.0；仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS
make -j8 BUILD=/var/tmp/lv-mps-m2-types v111-build        # RC=0
make -j8 BUILD=/var/tmp/lv-mps-m2-types v111-test         # 见 5.2
# M2 测试单跑（make 产物）：
/var/tmp/lv-mps-m2-types/v111/tests/unit/m2_type_snapshot_test
/var/tmp/lv-mps-m2-types/v111/tests/unit/m2_type_views_test
/var/tmp/lv-mps-m2-types/v111/tests/unit/m2_type_ownership_test
# valgrind：
valgrind --error-exitcode=99 --leak-check=no --quiet <test-binary>
# M1 独立探针（私有 runs 目录，不写 repo audit/verification）：
python3 tests/v111/independent/m1/scripts/run_all.py --backend real-abi \
  --build-root /var/tmp/lv-mps-m2-m1probe --runs-dir /var/tmp/m2-types-m1-runs \
  --run-id m2-types-regress-01
```

### 5.2 全量 v111-test（`/var/tmp/m2t-fulltest.log`，22:52 快照）

- `[run-v111-tests.py] summary suites=unit:43/43,negative:65/65,adversarial:28/29 total=137 passed=136 failed=1`。
- 本任务相关全部 PASS：
  - unit：`m1_type_cic_binding_test`、`m1_type_hook_test`、`m1_type_multi_instance_test`、`m1_type_registry_test`、`m2_type_ownership_test`（31）、`m2_type_snapshot_test`（66）、`m2_type_views_test`（45）。
  - negative：`neg_m1_type_{base_after_seal,cic_problem,missing_decider,self_member,unrooted_checker,zero_budget}`（6）；`neg_m2_type_{ownership_partial,snapshot_fork,snapshot_missing_checker,snapshot_tamper,view_stale_gate}`（5）全部 exit=1、具名原因、side_effect=0。
  - adversarial：`adv_m1_type_{concurrent_hook,self_cert,verdict_forgery}`（3）；`adv_m2_type_snapshot_atomicity`（9 断言）、`adv_m2_type_view_race`（7 断言）。
- 唯一失败：`adversarial/adv_cic_m2_cache_isolation`（`cs.entries == 1u && cs.misses == 7u` 断言），属 m2-cic 写区；本报告不将其计为通过，也未修改该测试。

### 5.3 M2 测试定向结果

- `m2_type_snapshot_test`：66/66 PASS（含独立头/布局/哈希校验、同绑定重导出逐字节一致、VERIFY_ONLY 计划与零变更、新快照前移 current 且旧版 SUPERSEDED、旧快照不回退、TypePin missing/mismatch、checker 缺失/不符、CIC PROBLEM/缺 decider、fork 冲突、8 类篡改拒绝、堆 churn 回归）。
- `m2_type_views_test`：45/45 PASS（base 11 视图、compile hit、invalidate→STALE→gate `E_CONSTRAINT_CHANGED` 零回调+BLOCKED 事实+1、revalidate 重编/stable、v2 注册不失效 v1 视图、旧/新 type_version 各自 checker 行为、缺 decider→INVALID→gate `E_UNJUDGED/CHECKER_UNAVAILABLE`、重绑重编、证据版本 2→3 重编且旧视图 STALE、最终 stats：views=18 valid=13 stale=3 invalid=2 compiles=18 invalidations=4 revalidations=10 revalidate_ok=3 recompiled=5 state_rejects=2）。
- `m2_type_ownership_test`：31/31 PASS（11 base 扩展完整性、M1 档注册、同版本加扩展冲突、扩展新版本、空 action 合法、12 类非法扩展零注册）。
- `adv_m2_type_snapshot_atomicity`：9/9 PASS（7 类篡改/重算哈希均拒绝且目标 stats/导出字节不变；clean import 后重导出一致；60 次并发导出容器合法、checker/type 计数一致；最终快照 fresh 实例恢复 11+10 且重导出一致）。
- `adv_m2_type_view_race`：7/7 PASS（40 轮 invalidate/revalidate 与 60 次门准入交错：仅 OK 或 `E_CONSTRAINT_CHANGED/VERSION_MISMATCH`、零回调违规、reason 正确；快照不随视图变化；最终视图 VALID、gate 通过；stats 一致：valid=12 state_rejects=stale compiles=53 recompiled=41 invalidations=41）。

### 5.4 valgrind（本机 WSL，`--error-exitcode=99 --leak-check=no --quiet`）

- `m2_type_snapshot_test` RC=0；`m2_type_views_test` RC=0；`m2_type_ownership_test` RC=0；`adv_m2_type_snapshot_atomicity` RC=0；`adv_m2_type_view_race` RC=0；无 invalid read/write/use-after-free 报告。

### 5.5 M1 独立探针回归（私有 run 目录，未写 repo `audit/verification`）

- `/var/tmp/m2-types-m1-runs/m2-types-regress-01`（22:58 快照）：P01 29、P02 26、P03 17、P04 24、P05 23、P06 18、P07 22、P08 18、P09 9、P10 9、P11 7，**全部 pass / 0 fail / 0 blocked，共 202**；EU1–EU8 通过。说明 M2 改动保持 M1 公共 ABI/行为与 M1 测试/探针兼容。

### 5.6 独立验证交叉引用（非本代理证据）

- lead 转述 m2-verifier 预检：P01–P11 287/287 全 pass、EU1–EU8 通过；I-1 修复后 P04 54/54 复验；正式 signoff 以 lead 冻结快照后新 run-id 为准。
- 本代理未修改 `tests/v111/independent/**`、`audit/verification/**`；本报告不替代独立验证证据。

## 6. 复跑与停写声明

- 复跑：`make -j8 BUILD=/var/tmp/lv-mps-m2-types v111-build` → `make -j8 BUILD=/var/tmp/lv-mps-m2-types v111-test`；M1 探针命令见 §5.1（建议 lead 使用独立 run-id 与私有/正式 runs 目录）。
- 本任务改动仅限 §1 列出的写区文件与 `/var/tmp` 证据/临时脚本；未改公共头、Makefile、scripts、harness、independent、audit/verification、旧树、external、D13；未提交/推送/reset/checkout。
- 报告落盘后本代理停止实现/测试写入，供 lead 冻结快照做 M2 signoff；若 signoff 发现类型系统缺陷，按 lead 指示再修复。



# M5.A 依赖边/解析绑定/视图/服务解析/代理实现报告（task-58）

| 项 | 内容 |
|---|---|
| 任务 | task-58（M5.A 依赖边/解析绑定/视图/服务解析/代理实现）；负责人 m5-deps |
| 日期 | 2026-12-19 |
| 状态 | 实现与实现侧测试落盘；未提交，待 lead 复核/复跑与独立验证（M5.V） |
| 设计权威 | D13 v1.11 §4.5–4.6/§5.5/§8.4–8.6/§9.1–9.3/§10.3/§20；P-013 D8/D9；冻结头 `kernel/{deps,views}.h`、`plugin/dependencies.h`（M5.1 冻结）；M6a `kernel/effect.h` 仅引用边界（撤销另 lane）；T5 MPS-03/09/10/36/37/38 |
| 写区 | `src/v111/kernel/deps/**`、`src/v111/kernel/views/**`、`src/v111/internal/deps/**`、`src/v111/plugins/initial/kplug_deps.c`、`tests/v111/{unit,negative,adversarial}/...m5_deps*/...m5_views*`、`tests/v111/fixtures/m5_deps_ext_*`、本报告；未改公共头/Makefile/scripts/harness/旧树/external/D13；未提交 |
| 范围声明 | 依赖边 D/R/V、两索引、变化键增量刷新与传播去重、committed 冻结/retiring 旧代清理、服务解析/稳定代理/提供者代/身份敏感/无裸名、声明/实际/commit 视图、导出/查询/统计；`plugin/dependencies.h` 用户扩展宿主；`lvmps_deps_ops_v1` 与 `kplug.deps` 包装。**未实现选择性撤销编排（`lvmps_revocation_ops_v1` 未导出、无桩）**，按指示留待后续 lane |

## 1. 交付物

| 路径 | 作用 |
|---|---|
| `src/v111/internal/deps/deps_internal.h` | 内部状态（边槽、发布槽/墓碑与代际历史、每 Cell desired/committed/retiring 视图、等待环图与统计）；共享原型 |
| `src/v111/kernel/deps/deps_service.c` | 17 个 `lv_deps_ops` 中的 configure、declare/withdraw/get/list_edge、announce/withdraw/get_provider、resolve_service、candidate_index、stats；确定性单边解析；edge/provider 校验与导出 |
| `src/v111/kernel/deps/deps_refresh.c` | refresh：变化键校验/规范化去重、候选边+实际引用+发布关系种子、provider→consumer 闭包不动点、等待环 SCC 与具体环链、身份保持/新绑定代、desired 原子替换；声明/实际视图的增量重算 |
| `src/v111/kernel/views/views_store.c` | get_view、list_view_entries、publish_view（epoch/round CAS、同轮校验、原子换入、旧 committed→retiring/无引用丢弃）、release_retiring（CLEANUP_VERIFIED+binding_gen）、actual_refs（committed+retiring）；视图状态聚合 |
| `src/v111/kernel/deps/deps_plugin_host.c` + `src/v111/internal/deps/deps_plugin_host.h` | `lvmps_dependencies_v1` 用户扩展宿主：经注入 resolver 获取 ACTIVE 记录/基础 desc/扩展/instance_state；校验身份/边界/尾零/OUTBOUND；深拷贝声明与暴露；声明映射为插件 Cell 的 deps 边（失败回滚、注销撤边）；曝光→发布输入桥；跨域补偿慢路径路由（有界重试、失败关闭、忙/重入拒绝）；meta_loader resolver helper |
| `src/v111/plugins/initial/kplug_deps.c` | `kplug.deps` 内核插件包装（id hash `0xa43ea01140b43192`），导出 `lvmps_deps_ops_v1`；init/fini 生命周期 |
| `tests/v111/unit/m5_deps_test_util.h` | 实现侧测试环境（真实 arena/CellCore/gate/loader/服务/包装；非测试源） |
| `tests/v111/unit/m5_deps_core_test.c` | 目录/发布/解析/域隔离/统计（41 checks） |
| `tests/v111/unit/m5_deps_refresh_test.c` | 刷新闭包/去重/稳定代理/身份敏感/等待环/发布-退休-actual_refs（54 checks） |
| `tests/v111/unit/m5_views_epoch_test.c` | 每 Cell 视图/epoch、committed 冻结、CAS、混轮拒绝、父子隔离、状态区分（29 checks） |
| `tests/v111/unit/m5_deps_wrapper_test.c` | 真实 `kplug_deps.so` 装载→ops→使用→卸载（8 checks） |
| `tests/v111/unit/m5_deps_host_test.c` | 用户扩展宿主：真实 meta_loader 装载 plain fixture、映射/回滚/暴露发布、补偿各模式/失败关闭/重入/未声明 OUTBOUND 拒绝（48 checks） |
| `tests/v111/fixtures/m5_deps_ext_{common.h,plain.c,comp.c,noout.c}` | 真实用户插件 .so：plain（BUSINESS，声明+暴露，无补偿）、comp（BUSINESS+OUTBOUND，补偿适配器，测试可控模式）、noout（有补偿但未声明 OUTBOUND） |
| `tests/v111/negative/neg_m5_deps_bare_realm.c`、`neg_m5_deps_stale_provider.c`、`neg_m5_views_publish_epoch.c`、`neg_m5_deps_release_unverified.c` | 负例（精确 err/reason/detail + 零副作用） |
| `tests/v111/adversarial/adv_m5_deps_cross_realm_taint.c`、`adv_m5_views_concurrent_publish.c` | 跨域不泄漏/不串域刷新；4 线程并发 publish CAS（恰一成功）与旧轮拒绝 |

另：`src/v111/kernel/dep/README.md` 为旧骨架占位（写区之外，未改）；本实现位于 `kernel/deps` 与 `kernel/views`，Makefile 自动发现已生效（无需改 Makefile）。

## 2. 语义与实现要点

### 2.1 目录与发布

- `lv_deps_service` 单实例互斥串行化全部 17 操作；无插件回调；返回记录借用服务槽内字符串/能力数组（槽不释放，稳定至销毁）。`resolve_service` 的输入借用复制到服务 scratch，输出同样由服务所有。
- 边槽保存输入声明（role/key/protocol/caps/pins/op/evidence，evidence 最多 512 字节复制）；`edge_id` 服务单调分配，`edge_gen` 声明为 1、withdraw 后 +1 并保留 withdrawn 记录（`get_edge` 可追溯）；`list_edges` 返回全部匹配边（active 与 withdrawn；调用方可按 active 过滤）。撤回边仍占用 `max_edges` 槽（审计保留）；`max_edges` 上限默认 512、硬上限 4096。
- 重复活跃 (consumer, role, realm, service_key) 拒绝 `deps.edge_duplicate`；未知/无效参数统一 `deps.args`，协议身份缺失 `deps.protocol_required`，Cell 未知 `deps.cell_unknown`，容量 `deps.capacity`。
- 发布按 (realm, service_key) 单当前项；注销保留墓碑 `last_provider_gen`，防止迟到旧 provider_gen 复活。替换要求 provider_gen 严格递增（否则 `deps.provider_gen`）；同 (provider,provider_gen) 同后端/可见性时协议/能力变化 `deps.publication_conflict`；同 (provider,provider_gen) 后端切换要求新后端非零时 backend_gen 递增、`BACKEND_REVALIDATED` 与 evidence 存在（否则 `E_NOT_READY/deps.revalidation_missing`，旧发布保持）；切到零后端（backend/backend_gen 均 0）允许且保留历史 backend_gen 以便后续非零后端继续递增。仅可见性变化（同后端/代）允许且要求协议/能力不变。DIRECT 要求 backend/backend_gen/backend_visible/REVALIDATED 全 0。
- 发布证据、声明证据、撤回证据均复制保存；`get_provider` 返回发布记录（含 evidence/caps）。

### 2.2 解析（`resolve_service` 与 refresh 基础解析共用）

判定顺序固定：提供者缺失（required UNSATISFIED/`deps.provider_absent`；optional OPTIONAL_ABSENT，按 views.h 的明确字段规则 detail=NULL、last_error=OK）→ 提供者就绪（required UNSATISFIED/`deps.provider_not_ready`，保留候选 provider/gen；optional OPTIONAL_ABSENT）→ 协议 protocol_id+content_hash（CONFLICT/`deps.protocol_conflict`）→ interface_hash（仅边非零时校验；CONFLICT/`deps.interface_conflict`）→ 必需能力（UNRESOLVABLE/`deps.capability_missing`）→ provider pin（CONFLICT/`deps.pin_conflict`）→ broker 后端缺失（required UNSATISFIED/`deps.backend_absent`；optional OPTIONAL_ABSENT）→ backend pin（按发布内部 backend/backend_gen 比较；CONFLICT/`deps.backend_pin_conflict`）→ 身份敏感/pin_backend 且 backend_visible=0（UNRESOLVABLE/`deps.identity_hidden`，隐藏字段置 0）→ SATISFIED。

- 就绪：当配置 `cells` 时 provider（及 broker 非零 backend）Cell 必须为 READY/RUNNING；其 committed 视图无未满足必需边（committed 为空时要求无 active 必需边；有 committed 条目时聚合状态必须为 SATISFIED）。
- 状态到 `last_error/last_reason`：UNSATISFIED（not ready/absent/backend absent/cycle）E_NOT_READY/NOT_READY；CONFLICT E_TYPE_MISMATCH/TYPE_MISMATCH；capability_missing E_UNJUDGED/MISSING_COVERAGE；identity_hidden E_OUT_OF_SCOPE/OUT_OF_SCOPE；SATISFIED 与 OPTIONAL_ABSENT 为 OK/NONE、detail NULL；RETIRING 为 OK/NONE、detail NULL。
- flags：策略位（IDENTITY_SENSITIVE/PIN_PROVIDER/PIN_BACKEND），broker 加 STABLE_PROXY，backend_visible=1 时加 BACKEND_VISIBLE，发布带 REVALIDATED 时加 REVALIDATED。非身份敏感且非 pin backend 的非可见后端不暴露 backend 字段。
- `resolve_service` 纯单边：不改目录/视图，返回 id/edge_id/edge_gen/round/binding_gen=0，不报告 CYCLE；仅统计 `resolves` 计数。
- 所有查询/变化键/发布/视图均要求非零逻辑 realm；不存在裸名解析入口。realm B 无发布时明确 UNSATISFIED，绝不命中 realm A。

### 2.3 视图、刷新增量与环

- 每 Cell 独立视图（desired/committed/retiring、epoch、round、状态、两条环链）；effected 闭包仅更新目标 Cell 的 desired，committed 仅由 publish_view 原子切换；RETIRING 只在 publish 时由旧 committed 中未匹配新 resolution_id 且携带 provider 引用（provider/provider_gen 非零）的条目进入，retired_dropped 计数无引用丢弃；旧 retiring 永不由 publish 丢弃。retiring 总量硬约束 `max(64, 4*max_edges)`，超限时 publish/refresh 容量拒绝且零变化；`release_retiring` 要求 CLEANUP_VERIFIED 与匹配 binding_gen，一次性，成功才减计数。
- refresh 变化键：5 类（PROTOCOL_DEFINITION/PROTOCOL_INSTANCE/PROVIDER/REALM_MAPPING/TASK_PLAN）。按规范化身份（kind/realm/字符串内容/protocol 版本与哈希/provider+gen/consumer）去重，返回 received/unique/collapsed。种子取自候选边索引（active 边，含等待者）、实际引用索引（committed+retiring 按 provider/backend 及代匹配）、TASK_PLAN 指定 Cell、发布关系（变更 provider/backend 指向的当前发布对应的 key 边与实际引用）。随后沿 provider→consumer 传播（刷新 Cell 作为当前发布的 provider/backend：拉入该 key 所有 active 边及 committed/retiring 中绑定该发布/旧代的消费者；另对 committed/retiring 中 provider/backend 等于该 Cell 的消费者做保守拉入）至不动点去重。REFRESH_ALL 不读变化键，重算所有 active 边消费者及拥有任意视图条目的 Cell。
- 每受影响 Cell 只算一次；未受影响 Cell 保留 desired 条目、desired_round、desired_at。短 `affected[]` 不报错：只截断输出并报告总数（排序后输出）。无匹配时 round=0、不递增全局轮。
- 绑定身份：同一轮新基础解析与上一 desired 条目按 (state, detail, last_error/reason, source, provider_kind, provider+provider_gen, slot_id/epoch, constraint_ref, 协议 id/version/content_hash/interface_hash, required 能力数) 比较；仅 identity-sensitive 或 PIN_BACKEND 边额外比较 backend/backend_gen/backend_visible；flags 视为元数据（稳定代理的 REVALIDATED/BACKEND_VISIBLE 可变化）。相同则保留 resolution_id/binding_gen/resolved_at 并更新轮次与新的后端可见字段；否则分配新 resolution_id 与 edge 单调 binding_gen+1（边槽记录 last_binding_gen）。稳定代理非敏感后端切换因此保持同一绑定；身份敏感/PIN_BACKEND 后端变化推进 binding_gen。
- 等待环：构建图边来自受影响 Cell 的等待 required 边（UNSATISFIED/provider_not_ready 且有候选 provider）与未受影响 Cell 既有 desired 中的等待/CYCLE 边（同样要求消费者 Cell 存活）；可选边不参与。Tarjan SCC 识别所有环内节点并**把环内 Cell 纳入本次受影响闭包并重算**，保证“环上每条边均为 CYCLE”。环内边状态置 CYCLE/deps.cycle、保留候选 provider/gen；具体环链从 Cell 自身出发沿最小 edge_id 顺序 DFS（最长 16）生成：cycle_cells[i] 经 cycle_edge_ids[i] 指向 next；>16 无法闭合时 cycle_len=0 仍为 CYCLE。每视图保存 desired 与 committed 两条环链；get_view 优先 desired 链（desired_status==CYCLE），否则 committed 链；cycle_source 对应 DESIRED/COMMITTED，否则 0。`cycle_detections` 累计最终环 SCC 数。环不自动重试；后续 refresh（新提供者/committed 视图变化）重算。
- 刷新原子性：对整个闭包先算基础解析、环、新条目数组，全部成功后才换入 desired；任何校验/容量/分配失败保留全部原 desired（新建空视图在失败时回滚）。changed_count 比较旧/新 desired 语义（忽略 round/resolved_at）。
- 状态：desired/committed 分别按 CYCLE>CONFLICT>UNRESOLVABLE>UNSATISFIED>SATISFIED 聚合；EMPTY 仅在无 committed 条目且 declared_edges==0；committed 为空且存在声明边 → UNSATISFIED；desired 为空但有 active 边未 refresh → UNSATISFIED（desired_round 0 且 count 0）；desired 聚合 SATISFIED 但 declared_edges>desired_count 时降为 UNSATISFIED（新声明尚未 refresh）。publish 允许发布 UNSATISFIED/CONFLICT/CYCLE，不伪装满足。

### 2.4 publish / actual_refs / 视图查询

- `publish_view`：校验 struct/flags/reserved/out/cell；`expected_epoch` 必须等于当前 epoch（否则 `E_CONSTRAINT_CHANGED/deps.epoch`）；`expected_round` 0 选当前 desired_round，非零不符 → `deps.round`；desired 条目 round 不一致/非法（或 desired 非空而 round=0）→ `E_TYPE_MISMATCH/deps.mixed_round`。`desired_round==committed_round` → 成功 no-op（published=0，epoch 不变，publishes 计数增加，published_epochs 不变）。否则先统计/校验 retired 容量并分配新 committed 与新 retiring，成功后一次性换入并置 epoch+1、committed_round、published_at、committed 环链；旧条目同 resolution_id 保持，其余有 provider 引用者进 retiring（state/ resolution.state=RETIRING、detail/error 清空、保留旧 view_epoch/round/provider 字段），无引用者丢弃。`stats.publishes` 计成功调用（含 no-op），`published_epochs` 只计 epoch 递增。
- `actual_refs`：query 要求 provider 非零且 provider_gen 非零；backend/backend_gen 同时为零或同时非零（否则 args）；对全部视图的 committed 与 retiring 条目按 provider/provider_gen 及可选 backend/gen 匹配返回（RETIRING 的 placement=RETIRING、state=RETIRING；包含未解析但带候选 provider 的旧条目，保守不误清）；realm/service_key 取自 resolution（逻辑域），consumer 为视图 Cell；输出顺序 committed 组在前（按视图槽序），retiring 组随后；短缓冲 E_ARENA_FULL/CAPACITY/deps.list 并报告总数。
- `list_view_entries` kind 仅 DESIRED/COMMITTED/RETIRING；条目导出 kind/state/view_epoch/resolution；短缓冲规则同上。
- `get_view`：无视图 Cell 合成空/未满足信息（declared_edges 动态统计）；返回 epoch/rounds/counts/status/desired_status/环链/时间。

### 2.5 用户扩展宿主（`plugin/dependencies.h`）

- 不新增 hook 位、不修改 meta_loader：宿主通过配置的 resolver 回调（`lv_deps_host_resolve_fn`）获取 ACTIVE `lv_user_plugin_record`、基础插件 desc、可选扩展 desc、instance_state。提供 `lvmps_deps_host_meta_resolver` 组合 `lv_meta_loader_ops.get_user` + `lv_meta_loader_ext_ops.resolve_symbol`（`lvmps_user_plugin_v1`、`lvmps_dependencies_v1`）；符号缺失（E_OUT_OF_SCOPE/MISSING_COVERAGE）视为“无扩展”（注册空声明，不默认放行）。
- 校验失败关闭：记录必须 ACTIVE、load_id/plugin_id/hash/version/hooks 一致；base/ext api_version/struct_size/尾零（未知字段必须 0，允许 ≤256 字节有界追加）/reserved/flags；字符串长度、cap 唯一性与上限、计数上限（每插件 32 声明/32 暴露，宿主 64 扩展可配至 256）；插件内重复角色/key 声明或重复暴露拒绝。补偿适配器要求 OUTBOUND hook（record 与 base 一致）、api/struct 合法、query+compensate 必填、verify 仅 CAP_VERIFY 时有效且必须存在（反之必须 NULL）、caps 保留位=0、max_retries ≤16；任一不满足注册整体拒绝，不注册部分声明/暴露/补偿。
- 注册：深拷贝（内联字符串/能力数组，借用指针稳定）；若配置了 `deps` 服务，将每条声明 1:1 映射为插件 Cell 的 `lv_dep_edge` 并 `declare_edge`；任一失败则按已存 edge_id/gen 逆序 withdraw 回滚并注册失败（失败不回退他人原边）。`exposure_publication` 将暴露声明+权威绑定输入（provider_gen 必填非零、slot、backend/gen/visible、flags/evidence）转为 `announce_provider` 输入，永不自行发明 provider_gen；DIRECT 禁止 backend 字段与 REVALIDATED。`unregister` 在无补偿执行时撤边并移除注册；补偿执行中返回 `E_DRAINING/deps.host.busy`。
- 补偿慢路径：请求校验 bounds/struct/保留位/codec（target/external/idempotency 仅 codec 1 且与长度一致）；无适配器 `E_NOT_READY/deps.host.compensation_unavailable` + outcome/state UNKNOWN；并发/重入在 host 锁外执行回调、以每注册 busy 位拒绝并返回 `deps.host.reentrant`。流程：先 query（query 成功且 state COMPENSATED+evidence → 可选 verify 后 ALREADY_COMPENSATED；COMPENSATED 无证据不报成功且不调用 compensate）；循环 compensate 最多 1+min(适配器 max_retries,16) 次；仅当声明 IDEMPOTENT 或 query 确认 NOT_APPLIED/APPLIED 时重试（无幂等且无 query → 不重试）；COMPENSATED/ALREADY_COMPENSATED 必须有非空 evidence（否则尝试 query 取证据；仍无则 pending/失败）；声明 CAP_VERIFY 时必须 verify 返回 verified=1 且 status OK，否则不得报成功；REFUSED/FAILED 原样透传（残余/拒绝）；非 OK 回调 status 绝不视为完成（即使结果字段声称 COMPENSATED），仅 query 可恢复；耗尽后保留 PENDING/UNKNOWN 责任并返回非 OK（last status 或 E_NOT_READY）。`query_compensation`/`verify_compensation` 独立导出。`host_stats` 提供调用/成功/待定/拒绝/重入等计数。

### 2.6 统计（lv_deps_stats）

- 导出：edges_total/active/withdrawn、providers_current、views；计数器：declarations、withdrawals、provider_announces、provider_withdrawals、backend_switches、resolves、refreshes、changes（received 累计）、changes_collapsed、affected_cells、changed_cells、publishes、published_epochs、retiring_added、retiring_released、cycle_detections（最终环 SCC 累计）、conflict_states/unresolvable_states/unsatisfied_states（新算条目累计）、stale_epoch_rejects、stale_provider_rejects、capacity_rejects、args_rejects。
- 说明：`stale_provider_rejects` 计公告代际不前进/撤回 expected_provider_gen 不符；`cycles` 计数单位是环 SCC；`changes` 用 received 计数（collapsed 另记）。

## 3. 验证与证据

环境：WSL Ubuntu，GCC 11.4.0（`gcc (Ubuntu 11.4.0-1ubuntu1~22.04.5) 11.4.0`），C17，`-Wall -Wextra -Werror -Wswitch-enum -Wshadow -Wstrict-prototypes ...`，构建目录 `/var/tmp/lv-mps-m5deps`，未在 Windows 验收。

### 3.1 已验证（实现侧；非独立验证）

| 项 | 命令/对象 | 结果 |
|---|---|---|
| 库/插件构建 | `make BUILD=/var/tmp/lv-mps-m5deps -j8 v111-build v111-plugins` | 成功；11 kplug + 8 examples 构建（含 `kplug_deps.so`）；日志 `/var/tmp/lv-mps-m5deps-full.log`。`v111-test` 期间构建的测试二进制含全部 M5 fixture `.so` |
| 单元：core | `m5_deps_core_test` | passed=41 failed=0（含配置二次拒绝、协议必需、重复边、缺 provider/optional、公告幂等/冲突/代际、pin/能力/接口/协议冲突、broker backend absent/identity hidden/visibility、realm 隔离、provider_not_ready、withdraw CAS/一次性/追溯、候选索引短缓冲、统计） |
| 单元：refresh | `m5_deps_refresh_test` | passed=54 failed=0（闭包/未受影响保持轮次、committed 冻结、退役 gen1/实际引用含 retiring、cleanup 校验/重放、去重、无匹配 round=0、短 affected、稳定代理、身份敏感、隐藏后端、环链与解除、统计） |
| 单元：views/epoch | `m5_views_epoch_test` | passed=29 failed=0（每 Cell epoch、父子隔离、committed 冻结、epoch/round CAS 零变化、混轮拒绝、epoch2/retiring、no-op、EMPTY vs UNSATISFIED、短 list） |
| 单元：wrapper | `m5_deps_wrapper_test`（真实 loader 装载 `kplug_deps.so`） | passed=8 failed=0（ops 完整性、公告/声明/refresh/view/publish/stats、干净卸载） |
| 单元：extension host | `m5_deps_host_test`（真实 meta_loader + 直接装载 OUTBOUND fixture） | passed=48 failed=0（meta 解析、映射/回滚/注销、暴露发布、plain 无补偿 unavailable、无效扩展/非 ACTIVE 拒绝、补偿 OK/ALREADY/REFUSED/FAILED/PENDING/VERIFY_FAIL/CB_ERROR、busy/reentrant/unregister-while-busy、noout 拒绝、host_stats） |
| 负例 ×4 | `neg_m5_deps_bare_realm`、`neg_m5_deps_stale_provider`、`neg_m5_views_publish_epoch`、`neg_m5_deps_release_unverified` | 各精确返回 exit=1 与 reason 行，零副作用断言通过（满足 runner 首行 directive/末行 LVMPS-NEG-RESULT） |
| 对抗 ×2 | `adv_m5_deps_cross_realm_taint`（12 checks）、`adv_m5_views_concurrent_publish`（4 线程并发 publish，10 checks） | passed；恰一 publish 成功、其余 deps.epoch；跨域不串刷新 |
| 全量 v111 回归（实现侧） | `make BUILD=/var/tmp/lv-mps-m5deps -j8 v111-test` | **未能完成**：测试二进制构建阶段被写区外的 `tests/v111/unit/m6a_effect_flow_test.c` 两处 `-Werror=shadow`（`rr`/`r2` 遮蔽，属于 m6a lane 在途文件）阻断（`make[1]: *** .../m6a_effect_flow_test Error 1`）；与 M5 文件无关，日志 `/var/tmp/lv-mps-m5deps-test.log`。随后用 `make LV_MPS_INTERNAL=1 BUILD=/var/tmp/lv-mps-m5deps ...` 精确构建全部 11 个 M5 测试二进制并实跑：5 unit（41/54/29/8/48 checks，全 PASS）、4 negative（exit=1 且 reason 行匹配）、2 adversarial（12/10 checks，全 PASS）。因此全量回归仍未证实，不得计为通过 |

### 3.2 未执行/未覆盖（不得计为通过）

- **独立验证（M5.V）未做**：以上均实现方自测/预期表；不关闭任何 MPS 或 G 门，不宣称生产可用。MPS-03/09/10/36/37/38 仅得到部分实现侧证据。
- **选择性撤销编排未实现**（`revocation.h` 的 9 个操作无实现、无 `lvmps_revocation_ops_v1`）：按指示另 lane。因此 MPS-09/38 的撤销语义不由此报告覆盖。`deps` 仅提供依赖视图/实际引用/退休清理等支撑能力；未添加撤销最小 assist 或桩接口。
- **持久恢复/快照**（视图/声明/epoch 跨重启、崩溃后旧或新整体）未实现：按契约属于 M6b 集成；本服务为内存权威，进程崩溃未测（并发 CAS 仅线程级对抗）。
- **meta_loader OUTBOUND 装载缺口**：当前 `meta_loader.c meta_validate_desc` 的 supported hook 掩码不含 `LV_PLUGIN_HOOK_OUTBOUND`，因此声明 OUTBOUND（补偿适配器）的用户插件**无法经当前 meta_loader 装载**；补偿 fixture 只能由测试直接 `dlopen`+真实 init+合成 ACTIVE 记录验证宿主逻辑。同时 `lv_meta_loader_ops` 无 instance_state 访问器，宿主 resolver 的 `out_instance_state` 需由集成层提供（meta resolver helper 的 `get_instance_state` 回调可接）。这两项需后续集成任务在 meta_loader（公共头之外/其 lane）补齐或由 lead 调度；不属本 task 写区，未改动。
- **slots/handover → announce_provider 的真实桥接调用**未由本 task 接线（本 task 未改 slots/handover）：宿主提供 `exposure_publication` 构造 `lv_dep_provider_publication`，实际 `announce_provider` 需由宿主/slots 桥接调用；测试直接调用 deps 完成。
- 未做 KPLUG 初始材料组/Stage-0 装配接入、未改 README/harness/contract_check/入口矩阵（公共头/脚本非写区）。
- 未做真实崩溃/断电/跨进程通道下的视图原子性验证；未做性能/N 级增量测量（refresh 为维护路径，闭包扫描复杂度线性于边/视图表，未做规模压测）。

## 4. 关键设计取舍/边界备注

1. `OPTIONAL_ABSENT` 的 `state_detail` 按 views.h 对字段的明确规定为 NULL/OK（deps.h 中 `deps.optional_absent` 作为状态 token 保留未写入 detail；两种表述的取舍已在实现中按“字段规则优先”处理，须在独立验证前由 lead 确认，若需 detail 非空可一行改动但会与 views.h 字段注释冲突）。
2. 撤回边 `edge_gen` 自增（1→2）；`get_edge` 返回 withdrawn 记录（active=0）而非报错，`withdraw_edge` 二次撤回报 `deps.edge_withdrawn`；`list_edges` 包含 withdrawn。候选索引/刷新只看 active。
3. 发布墓碑与 backend 代际历史保存在 key 槽；`get_provider` 仅在 current；撤回不触碰 committed/retiring；重新公告需 provider_gen 严格大于历史（不能复活旧代）。
4. 同一 provider/gen 的 backend 切换：新后端为零时要求 backend/backend_gen 均 0（不要求递增）；非零新后端要求 backend_gen 大于历史且 REVALIDATED+evidence。backend_visible 单独变化（同后端口径）允许且不要求 revalidation flags。
5. `publish_view` 的相同 resolution_id 视为同一绑定保留 committed 新副本；仅旧 committed 中未出现在新 desired 的 resolution_id 才退役或丢弃。
6. refresh 环闭包可能把“因环而受影响”的 Cell 纳入 affected（契约要求环上每条边 CYCLE）；affected 计数包含它们，输出按 Cell id 排序。
7. `actual_refs` 保守包含带候选 provider 的非满足条目及所有 retiring 条目（按 provider/gen 过滤），避免漏掉待清理消费者；代价是极端情况下多保留旧代。
8. 宿主 resolver 属受信集成边界（提供 ACTIVE 记录与 instance_state）；宿主仍校验记录/描述符的身份和一致性，不能以伪造 resolver 作为生产安全边界——生产必须由 meta_loader 集成提供真实 ACTIVE/实例状态。
9. 未实现 revocation 接口/桩；`kernel/revocation.h` 的 ops 符号由后续 lane 负责。`deps` 与其边界（effect.h）未 include/未重新定义，deps 模块不依赖 effect.h。

## 5. 文件/状态

- 未提交、未 push；未改公共头/Makefile/scripts/harness/旧树/external/D13。
- 新文件均在 task-58 写区；依赖自动发现进入 `liblvmps_v111.a` 与 `kplug_deps.so`。
- 下一步：lead 复核 + 独立验证（M5.V：域隔离/无裸名、视图冻结/混轮/子域、退出旧代/迟到初始化、增量闭包精确性/退出引用、身份敏感/稳定代理、环链、跨域补偿失败关闭、并发 CAS/崩溃切面）；后续 lane 做撤销编排与 meta_loader OUTBOUND/instance_state 集成。

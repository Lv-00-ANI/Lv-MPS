# lv-MPS M1.C 内核默认授权最小 / 约束允许视图实施报告（task-24）

| 项 | 内容 |
|---|---|
| 任务 | task-24：M1.C 内核默认授权最小（`kernel/auth.h`）与约束允许视图（`kernel/constraint.h`）及初材包装 `kplug.kernel_auth` / `kplug.constraint` |
| 执行者 | m1-auth（实现 lane） |
| 日期 | 2026-12-18 |
| 状态 | **实现、本 lane 测试与独立探针联调完成；待 lead 最终复跑/冻结**；未 commit、未 push |
| 依据 | AGENTS.md；D13 v1.11 §6.2/§6.3/§6.7/§8.1–8.6/§14/§15/§17/§18/§19；P-013 D1/D3/D4/D6/D7/D9；`audit/implementation/v111-m1-contract-report.md` 与 `v111-m1-contract-review.md`（M1 契约冻结）；架构报告 §3.4/§7/§8/§12/§15/§18；`v111-verification-plan.md` G1–G3/T5 M1；`audit/verification/v111/M1/acceptance-plan.md` 与 O3 |
| 写区 | `src/v111/kernel/auth/**`、`src/v111/kernel/constraint/**`、`src/v111/internal/{auth,constraint}/**`、`src/v111/plugins/initial/kplug_{kernel_auth,constraint}.c`、`tests/v111/unit/m1_{auth,constraint}_*`、`tests/v111/negative/neg_m1_{auth,constraint}_*`、`tests/v111/adversarial/adv_m1_{auth,constraint}_*`、本报告 |
| 未改动 | `include/lvmps/**`（冻结公共头）、`Makefile`、`scripts/**`、`tests/v111/harness/**`、旧 `src/tests/examples`、`external/`、D13/提案正文；未 commit/push/reset/checkout |

## 0 结论摘要

1. **内核默认授权（M1 最小）**：实现 `lv_kernel_auth_ops`（`bind/get_binding/unbind/stats`）与 fast AUTH gate hook。仅接受显式 `LV_AUTH_BINDING_KERNEL_DEFAULT` 绑定到受限任务 Cell（`policy_version/binding_gen/task_gen` 非零；`auth_version` 由服务分配、每次 bind 单调递增）；`USER_PLUGIN` 等非默认 kind 返回 `E_OUT_OF_SCOPE`；缺绑/损坏/版本不符/解绑/实例销毁后一律失败关闭（hook `UNDECIDABLE/AUTH_MISSING` → gate `E_UNJUDGED`，零回调、故障事实由 gate 记录）；`get_binding` 缺绑 `E_NOT_READY` 与显式默认可区分。AUTH hook 不评估允许集合/配额/类型，不修改其他服务。
2. **约束允许视图（M1 最小）**：实现 `compile/install/get_binding/uninstall/stats` 与 fast CHECK gate hook。`compile` 校验格式/尺寸/条目（`view_format=entry_format=1`、`entry_size=sizeof(lv_allow_entry)`、count≤64、flags/reserved/entry 合法），对条目做规范排序后写入实例条目池并发布不可变视图（`view_id/view_version` 非零单调、`content_hash`=对 16 字节格式头+规范条目 20 字节/项的 FNV-1a 64，0 映射为 1）；`install` 绑定到受限任务并赋单调 `view_epoch`、`constraint_version=view_version`、`content_hash`；hook 语义：DENY 优先 / 显式空集 / 超 `max_units` → `PROBLEM/OUT_OF_SCOPE`（gate `E_OUT_OF_SCOPE`）；非空视图缺键 → `UNDECIDABLE/MISSING_COVERAGE`（gate `E_UNJUDGED`）；匹配 allow 且 `reserved_units≤max_units`（0=不限）→ `LEGAL`；请求 `view_epoch/constraint_version` 与已安装绑定不符 → `UNDECIDABLE/VERSION_MISMATCH`（提交点 gate 版本复核返回 `E_CONSTRAINT_CHANGED`）；`target_type=0` / `LVMPS_ALLOW_ANY` 为通配。不固定 grant/ACL/capability/P/T/B/L 结构。
3. **per-instance 状态（按 lead 要求重构）**：两个服务均改为每实例 `calloc` 状态（`ops.ctx==state`、锁、表、计数）；`lv_initial_services` 经包装源导出 ops；包装源每加载映射持有一个实例（`g_*_state/g_*_ops`）；初始化失败/重复实例失败关闭。多实例（不同 .so 路径/映射）互不共享视图、绑定、计数与 hook 状态；已用双实例单测验证隔离与销毁互不影响。
4. **包装与构建**：`kplug_kernel_auth.c` / `kplug_constraint.c` 不链接宿主库，仅导出 `lvmps_kernel_plugin_v1` 与 `lvmps_{kernel_auth,constraint}_ops_v1`（零参函数返回 ops）；descriptor：`plugin_id`/`FNV-1a64` hash/`version=1`/`kind=GENERIC`，deps 分别为 `{kplug.meta_loader}`、`{kplug.base_types,kplug.kernel_auth}`，与 m1-init catalogue 对齐（hash：`0xf04b5d7ad3765230` / `0x4ccdf96f26799ceb`）。缺失 `env->gate/cells` 时 init 失败关闭（loader 记 FAILED、无 ACTIVE）。
5. **测试**：本 lane 交付 23 个测试（6 unit、12 negative、5 adversarial）全部通过；并在此前联调中定位/报告了 type_system flags 取反 bug、P04/P06 探针 bug、P01 meta_loader 单例与 P08 夹具路径问题（均非本 lane 写区，已由对应 lane 修复）。lead 通报最终独立验收 202/202（P04 24/24、P05 23/23）。
6. **范围诚实**：M1 仅受限模式的最小默认授权与允许视图；P/T/B/L 完整模型、用户授权插件绑定、多来源独立授权/委托、非受限授予/恢复、关键绑定持久化、协议 op-kind 键、完整处置/outbox、性能/严格热路径测量均非本 lane M1 范围（M2–M8），未覆盖项见 §7。

## 1 交付文件

| 路径 | 内容 |
|---|---|
| `src/v111/internal/auth/auth_internal.h` | 宿主内部 API：`lvmps_auth_service_create(env,&state,&ops)` / `destroy(state)`、per-instance/token 生命周期说明 |
| `src/v111/kernel/auth/auth_service.c` | AUTH 服务实现：绑定表（256 槽 seqlock+原子字段）、fast AUTH hook、ops、create/destroy、统计 |
| `src/v111/internal/constraint/constraint_internal.h` | 宿主内部 API：`lvmps_constraint_service_create(env,&state,&ops)` / `destroy(state)` |
| `src/v111/kernel/constraint/constraint_service.c` | 约束服务实现：视图表 256/条目池 4096/绑定表 256、规范排序与 FNV-1a 64 内容哈希、fast CHECK hook、ops、create/destroy、统计 |
| `src/v111/plugins/initial/kplug_kernel_auth.c` | 初材包装：descriptor、init/fini、ops 导出（per-mapping 实例） |
| `src/v111/plugins/initial/kplug_constraint.c` | 初材包装：descriptor、init/fini、ops 导出（per-mapping 实例） |
| `src/v111/kernel/auth/README.md`、`src/v111/kernel/constraint/README.md` | lane 状态/职责/限制更新（原骨架占位已替换） |
| `tests/v111/unit/m1_{auth,constraint}_test_util.h` | 仅公共头的测试工具：真实 arena/handle/CellCore/fault/gate/loader，加载真实 `.so` 并 `lvmps_plugin_loader_resolve` 取 ops；含 .so 复制与 `start_path` 供多实例测试 |
| `tests/v111/unit/m1_auth_{service,plugin_wrapper,multi_instance}_test.c` | 授权正例/单测（32/9/14 个断言子项） |
| `tests/v111/unit/m1_constraint_{service,plugin_wrapper,multi_instance}_test.c` | 约束正例/单测（30/9/12 个断言子项） |
| `tests/v111/negative/neg_m1_auth_{missing_binding,stale_binding,user_plugin_kind,rebind_old_version}.c` | 授权负例（4） |
| `tests/v111/negative/neg_m1_constraint_{empty_set,missing_key,deny_entry,max_units,version_mismatch,missing_binding,bad_format,unknown_view}.c` | 约束负例（8） |
| `tests/v111/adversarial/adv_m1_auth_{concurrent_rebind,forged_versions}.c`、`adv_m1_constraint_{concurrent_reinstall,view_immutability,capacity}.c` | 对抗（5） |
| `audit/implementation/v111-m1-auth-report.md` | 本报告 |

未新增/修改公共头、`Makefile`、脚本、harness、旧实现/旧测试、`external/`。

## 2 设计与实现要点

### 2.1 授权服务（`kernel/auth.h`）

- 绑定记录验证：`struct_size==sizeof`、`flags/reserved/reserved2==0`、`kind==LV_AUTH_BINDING_KERNEL_DEFAULT`（否则 `E_OUT_OF_SCOPE`）、`policy_version/binding_gen/task_gen!=0`（否则 `E_INTERNAL`）、任务 Cell id 合法且存在于 `env->cells` 且 `mode==LV_MODE_RESTRICTED`（未知 `E_STALE_HANDLE`；非受限 `E_OUT_OF_SCOPE`；零 id `E_INTERNAL`）。
- `auth_version` 由服务全局（每实例）单调计数器在每次成功 `bind`（含替换）分配并跳过 0；`bind` 支持 `out` 与输入别名（先拷贝输入）。
- 每任务至多一条绑定；替换不增加绑定数；`unbind` 不存在时 `E_NOT_READY`；绑定表满 `E_POOL_FULL/CAPACITY`。
- AUTH hook（`id="kplug.kernel_auth.auth"`、`LV_GATE_HOOK_AUTH`、`FAST`、`version=1`）：actor 无一致快照、绑定缺失/损坏（kind/flags 异常）、`auth_version/binding_gen/task_gen` 任一与请求版本元组不符、实例 inactive/已销毁 → `UNDECIDABLE/LV_REASON_AUTH_MISSING`（status `LV_OK`）；仅完全匹配 → `LEGAL`。不读取允许集合/配额/类型。证据摘要为 `(policy_version,binding_gen,task_gen,auth_version)` 的 FNV-1a 64（仅追溯；提交点版本复核在 gate）。
- 通配/缺绑失败关闭：无绑定/非受限不产生隐式权限；身份、父/子/根任务、kernel 组件名不带来权限（每任务独立绑定）。

### 2.2 约束服务（`kernel/constraint.h`）

- `compile` 校验顺序：结构/尺寸/flags/reserved → count≤64 → format/entry_format/entry_size（不符 `E_TYPE_MISMATCH`）→ entries 非空/条目合法（flags 仅 bit0、reserved=0、effect 为 NONE/STATE/EXTERNAL/ANY；否则 `E_INTERNAL`）。条目按 `(effect_kind,target_type,flags,max_units)` 插入排序得到规范顺序（不丢重复条目；与调用方顺序无关），内容哈希输入 = 16 字节头（view_format/entry_format/entry_size/entry_count 小端）+ 每项 20 字节（effect_kind/target_type/flags/max_units 小端）。`view_id/view_version` 每次 compile 递增（跳过 0），`content_hash` 非零（FNV 结果 0 映射为 1）。
- 视图发布：entry pool 写入 → 视图槽字段写入 → `published=1` release；读侧 acquire 后读取不可变字段/条目；调用方缓冲区在 `compile` 后修改不影响已编译视图（对抗测试验证）。
- `install`：校验任务存在且受限、按 `(view_id,view_version)` 查找已发布视图（未知 `E_OUT_OF_SCOPE`）、分配单调 `view_epoch`、`constraint_version=view_version`；替换同任务旧绑定亦推进 epoch；绑定表满 `E_POOL_FULL/CAPACITY`。`get_binding` 缺失 `E_NOT_READY`；`uninstall` 缺失 `E_NOT_READY`。
- CHECK hook（`id="kplug.constraint.check"`、`LV_GATE_HOOK_CHECK`、`FAST`、`version=1`）：无绑定（或实例 inactive/销毁）→ `UNDECIDABLE/MISSING_COVERAGE`；`view_epoch/constraint_version` 与请求元组不符 → `UNDECIDABLE/VERSION_MISMATCH`；匹配键：DENY 优先、显式空集（entry_count==0 且无匹配 allow）、匹配 allow 但 `reserved_units>max_units`（多个匹配 allow 取非零最小上限）→ `PROBLEM/OUT_OF_SCOPE`；非空视图无匹配键 → `UNDECIDABLE/MISSING_COVERAGE`；否则 `LEGAL`。证据摘要为绑定 `content_hash`。hook 不预留/不修改配额状态（由 gate 提交点完成）。
- 统计：`installed_views` 当前绑定数、`views_compiled`、`checks`（每次 hook 评估）、`allowed/denied/undecidable` 三态计数；`checks == allowed+denied+undecidable`。

### 2.3 并发与热路径

- 视图/条目发布后不可变，hook 读取无锁、无堆分配、无系统调用、O(表长/条目数) 有界。
- 绑定表：每槽 `seq`（偶=稳定、奇=写入中）+ 全部字段为 `_Atomic`；写者在实例互斥锁内写字段并以 release 发布偶 seq；读者 acquire 读 seq、读取快照、acquire fence 后复核 seq；不一致重试至多 64 次，仍不一致则失败关闭（auth→AUTH_MISSING；constraint→MISSING_COVERAGE）。无数据竞争 UB；hook 不取锁。
- 控制面（绑定/解绑/编译/安装/卸载/统计）串行化于每实例 mutex；`get_binding` 在锁内读取以保证与写者一致。
- 热路径未做系统调用/分配计数插桩与性能测量（M8/MPS-17）；本报告不宣称严格热路径或性能数字。

### 2.4 生命周期与 per-instance

- `create(env,&state,&ops)`：校验 env（api/struct_size、gate/cells 非空），`calloc` 状态与 hook token，初始化锁/ops（`ops.ctx==state`）/字段，向 `env->gate` 注册 fast hook（ctx=token）；失败释放全部并失败关闭（无半初始化）。成功置 `token->state=state`、`active=1`。
- `destroy(state)`：置 inactive、清空表/计数、清 `cells`、`token->state=NULL`、销毁锁并释放状态。**token 有意保留不释放**：M1 gate 无 remove-hook API，陈旧 gate 若再调用 hook 必须观察到 inactive 并失败关闭，而非解引用已释放状态（每生命周期仅一次小分配，M1 无长期运行泄漏风险）。调用方在 destroy 后不得再使用旧 ops 指针（`lv_initial_services` 约定插件卸载后失效）；同一实例不允许在未完成/在途准入时销毁（M1 启动失败清理路径在提交/准入前完成）。
- 包装源 per-mapping 单实例：同一 .so 路径的加载映射的第二次 init 返回 `E_NOT_READY`（与 `kplug.type_system` 一致）；不同路径（独立验证夹具复制目录）得到独立映射与独立服务实例，互不干扰（多实例单测）。`g_*_ops` 符号在 init 成功后返回，fini 成功后清空。

## 3 契约/错误映射对照（实现 vs 冻结头）

| 场景 | 头约定 | 实现 |
|---|---|---|
| auth `bind` 非默认 kind | `E_OUT_OF_SCOPE` | 是 |
| auth 零 policy/binding_gen/task_gen、坏 struct_size/flags/reserved | `E_INTERNAL` | 是 |
| auth 未知任务 Cell | `E_STALE_HANDLE` | 是 |
| auth 任务非受限 | `E_OUT_OF_SCOPE` | 是（M1 CellCore 不产生非受限任务，代码防御性检查） |
| auth `get_binding/unbind` 缺失 | `E_NOT_READY` | 是 |
| auth hook 缺绑/脏绑/版本不符 | `UNDECIDABLE/AUTH_MISSING` → gate `E_UNJUDGED` | 是（探针 P05 验证） |
| constraint 不支持 format/entry_size | `E_TYPE_MISMATCH` | 是 |
| constraint count>64、flags/reserved/条目非法、参数空 | `E_INTERNAL` | 是 |
| constraint 未知视图 | `E_OUT_OF_SCOPE` | 是 |
| constraint 未知任务 | `E_STALE_HANDLE` | 是 |
| constraint 非受限任务 | `E_OUT_OF_SCOPE` | 是 |
| constraint `get_binding/uninstall` 缺失 | `E_NOT_READY` | 是 |
| constraint hook：DENY/空集/超 max_units | `PROBLEM/OUT_OF_SCOPE` → gate `E_OUT_OF_SCOPE` | 是（P04/负例） |
| constraint hook：缺键 | `UNDECIDABLE/MISSING_COVERAGE` → gate `E_UNJUDGED` | 是（P04/负例） |
| constraint hook：版本不符 | `UNDECIDABLE/VERSION_MISMATCH`；提交点 gate `E_CONSTRAINT_CHANGED` | 是（P04/负例：两路径均验证） |
| constraint 容量耗尽（头未规定） | 不得静默驱逐/截断 | `E_POOL_FULL/CAPACITY`（视图 256、条目池 4096、绑定 256；对抗 capacity 测试） |

## 4 测试与证据

### 4.1 本 lane 测试（23 个）

单元（真实公共 ABI + 真实 `kplug_*.so` 经 kernel loader 装载 + `lvmps_plugin_loader_resolve`；无私有头/无内部状态读取；测试工具仅 include `include/lvmps/**`）：

| 测试 | 子项 | 覆盖 |
|---|---|---|
| `unit/m1_auth_service_test` | 32/32 PASS | 缺绑拒绝、绑定输入校验与零副作用、显式默认绑定/查询、允许执行一次（回调/效果）、三类版本不符、rebind 单调版本与旧元组拒绝、unbind/重复 unbind、任务隔离与根/他任务无隐式权限、stats 精确、destroy 后陈旧 hook 失败关闭（零回调+故障事实） |
| `unit/m1_auth_plugin_wrapper_test` | 9/9 PASS | descriptor/ops 校验、`resolve` 错误映射（未知符号 `E_OUT_OF_SCOPE`/未知 load id `E_STALE_HANDLE`/空参 `E_INTERNAL`）、卸载后重载为全新生命周期（auth_version 重置为 1）、缺 gate 时 init 失败关闭（FAILED 记录、无 ACTIVE、loader 计数=1） |
| `unit/m1_auth_multi_instance_test` | 14/14 PASS | 两个独立 .so 路径实例：ops/ctx 不同、同数值任务 id 的绑定/统计互不泄漏、A 销毁后 A 陈旧 hook 失败关闭而 B 仍可放行 |
| `unit/m1_constraint_service_test` | 30/30 PASS | compile 全量校验与不发布、身份/规范哈希（乱序同哈希）/版本单调/空视图、install 未知视图与未知任务、epoch 推进、allow/超 max/通配 target/空集/缺键/匹配/DENY 胜/effect 键/ANY 通配、收紧重装旧 epoch 两路径（hook VERSION_MISMATCH 与 gate E_CONSTRAINT_CHANGED）、uninstall 后失败关闭与重装、stats 精确（compiled=10/installed=5/checks=15/allowed=7/denied=4/undec=4） |
| `unit/m1_constraint_plugin_wrapper_test` | 9/9 PASS | descriptor/ops、resolve 错误映射、卸载后重载全新生命周期（view_id/version 重置为 1、无残留绑定）、缺 gate init 失败关闭 |
| `unit/m1_constraint_multi_instance_test` | 12/12 PASS | 两实例同 id 任务、独立视图（A 限 1 单位拒绝 2；B 不限允许 2）、统计隔离、A 销毁后 A 陈旧 hook 失败关闭而 B 仍允许 |

负例（首行 `LVMPS-NEG` 指令；正常退出码=声明 exit=1、输出唯一 `LVMPS-NEG-RESULT`、具名 reason、零回调/零效果、故障事实 +1；超时/信号/启动失败不算拒绝）：

| 测试 | 声明 reason | 实际 |
|---|---|---|
| `neg_m1_auth_missing_binding` | AUTH_MISSING | 缺绑 → `E_UNJUDGED/AUTH_MISSING`，零回调，故障 +1，stats bindings=0/undecidable=1 |
| `neg_m1_auth_stale_binding` | AUTH_MISSING | 绑定 bgen=3、请求/门元组 bgen=4 → 拒绝；绑定记录未被改写 |
| `neg_m1_auth_user_plugin_kind` | E_OUT_OF_SCOPE | `USER_PLUGIN` 被拒且无绑定/无计数副作用 |
| `neg_m1_auth_rebind_old_version` | AUTH_MISSING | rebind 后旧 `auth_version` 元组失败关闭 |
| `neg_m1_constraint_empty_set` | OUT_OF_SCOPE | 空视图 → `E_OUT_OF_SCOPE` |
| `neg_m1_constraint_missing_key` | MISSING_COVERAGE | 非空视图缺键 → `E_UNJUDGED` |
| `neg_m1_constraint_deny_entry` | OUT_OF_SCOPE | ALLOW+DENY 同键 → DENY 胜 |
| `neg_m1_constraint_max_units` | OUT_OF_SCOPE | max=2、reserved=3 拒绝 |
| `neg_m1_constraint_version_mismatch` | VERSION_MISMATCH | 重装后旧 epoch → hook `E_UNJUDGED` |
| `neg_m1_constraint_missing_binding` | MISSING_COVERAGE | uninstall 后请求（gate 元组仍匹配）→ hook 缺绑拒绝 |
| `neg_m1_constraint_bad_format` | E_TYPE_MISMATCH | view_format=99 拒绝且 views_compiled=0 |
| `neg_m1_constraint_unknown_view` | E_OUT_OF_SCOPE | 未知 view 安装拒绝且无绑定 |

对抗（exit 0=未找到反例；每项含失败即非零并打印反例）：

| 测试 | 结果 | 说明 |
|---|---|---|
| `adv_m1_auth_concurrent_rebind` | 7/7 PASS（连续 20 次循环复跑全过） | 4 线程×150 次请求 + 1 写线程持续 rebind（auth_version 单调）+ 更新 gate 元组；结果只允许 OK（恰 1 回调/1 效果）、`E_UNJUDGED/AUTH_MISSING`（零回调）、`E_CONSTRAINT_CHANGED`（零回调）；`attempts=600` 全分类；`allows_delta−ok` 受 `gate_changed` 约束（hook 允许后提交点变化）；undecidable==hook 拒绝数；binds==写次数；故障事实=拒绝数；无坏结果/写失败 |
| `adv_m1_auth_forged_versions` | 10/10 PASS | 单字段伪造 auth_version/binding_gen/task_gen、借用 B 的合法元组、根任务冒用 A 元组 → 全 AUTH_MISSING 零回调+故障；恢复合法元组后 A/B 均放行 |
| `adv_m1_constraint_concurrent_reinstall` | 7/7 PASS（连续 3 次复跑全过） | 4 线程×150 次请求 + 写线程交替重装 allow/deny 视图并更新 gate 元组；结果只允许 OK（allow 视图；恰 1 回调）、DENY 拒绝、`E_CONSTRAINT_CHANGED`、hook `E_UNJUDGED/VERSION_MISMATCH`；无请求在 deny 视图下被允许；`attempts=600` 全分类；allowed/denied/undecidable/checks 与回调、gate_changed 精确对账；故障事实=拒绝数 |
| `adv_m1_constraint_view_immutability` | 9/9 PASS | compile 后篡改调用方条目（max 放宽/DENY 翻转/target 变化）不改变已发布视图：超限仍拒、allow 仍允许、缺省键保持；get_binding hash 不变；重编原条目同 hash、重编被改条目不同 hash |
| `adv_m1_constraint_capacity` | 8/8 PASS | 生命周期 1：64×64 条目填满条目池后第 65 次 compile → `E_POOL_FULL/CAPACITY`、views_compiled=64、既有视图仍安装生效；生命周期 2：256 单条目视图填满视图表后第 257 次 → `E_POOL_FULL/CAPACITY`、views_compiled=256、既有视图仍生效 |

### 4.2 构建与实跑记录（WSL Ubuntu 22.04，GCC 11.4.0，C17）

- 严格编译（`-std=c17 -O2 -g -Wall -Wextra -Werror -Wswitch-enum -Wno-unused-parameter -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wpointer-arith -Wformat=2 -Wundef -D_POSIX_C_SOURCE=200809L -pthread`）：4 个新源 0 警告。
- `make BUILD=/var/tmp/lv-mps-m1-auth v111-build`、`... v111-plugins`：成功；7 个 `kplug_*.so` 与 7 个用户示例 `.so` 构建成功。
- `make check-ascii`：`OK ascii: 71 files`。
- 官方构建目录 `/var/tmp/lv-mps-m1-auth2`（`make BUILD=/var/tmp/lv-mps-m1-auth2 v111-test`）中，本 lane 23 个测试全部 PASS（`unit` 6/6、`negative` 12/12、`adversarial` 5/5，使用 `LVMPS_V111_KPLUG_DIR=/var/tmp/lv-mps-m1-auth2/v111/kplug`）。同次全量运行汇总 `unit:33/37, negative:51/54, adversarial:21/21`；7 个失败均为当时 m1-types 新加测试二进制未产出（`m1_type_*`/`neg_m1_type_*` 编译/并发编辑），不在本 lane 写区；lead 最终复跑以 lead 记录为准。
- 独立探针联调（我手编真实库+7 个真实 `.so` 运行 m1-verifier 探针；非最终验收证据）：
  - `M1-P05`：**23/23 PASS**（显式默认/缺绑区分、缺绑/版本不符失败关闭、单字段校验、rebind 单调、零回调、故障事实、stats）；
  - `M1-P01`：**29/29 PASS**（初材装载/失败清理；配合 m1-init/m1-loop 修复后）；
  - `M1-P04`：20/24，4 个失败均为探针 `invoke_reject` 将 `fbefore` 以第二次 count 覆盖后比较（恒 false）的探针 bug；err/reason/zero 全部正确；已报 m1-verifier（lead 通报最终独立验收 P04 24/24、P04/P05 及其余 P01–P11 共 202/202 通过）。
- 联调中发现并报告（未改他人写区）：
  1. `src/v111/kernel/type/type_system.c:1196` `LV_TYPE_FLAG_RESERVED_MASK` 取反误拒 `BASE_ROOT`（m1-types 已修；修复前所有初材组探针 `fixture_start` 失败）；
  2. `tests/v111/independent/m1/probes/m1_p04_constraint.c` `invoke_reject` `fbefore` 覆盖 bug（已报 m1-verifier，已修）；
  3. `m1_p06_commit.c` `quota_exceeded_rejected` 未设 `req.reserved_units=3` 导致成功 admit 泄漏票据（已报 m1-verifier）；
  4. `m1_p01_initial.c` 多 fixture 第二实例失败源于 meta_loader 单例（m1-loop 已改为 per-env 多实例）与 P08 夹具路径（m1-loop/m1-verifier 处理）。

## 5 复跑命令

```sh
# WSL Ubuntu，仓库根 /mnt/c/Users/xingg/Desktop/lv-MPS；独立 ext4 BUILD
make check-ascii
make -j8 BUILD=/var/tmp/lv-mps-m1-auth v111-build v111-plugins
make BUILD=/var/tmp/lv-mps-m1-auth2 v111-test        # 全量（含本 lane 23 项）
# 仅本 lane 测试（编译后）：
BS=/var/tmp/lv-mps-m1-auth2/v111
LVMPS_V111_KPLUG_DIR=$BS/kplug $BS/tests/unit/m1_auth_service_test
LVMPS_V111_KPLUG_DIR=$BS/kplug $BS/tests/unit/m1_auth_plugin_wrapper_test
LVMPS_V111_KPLUG_DIR=$BS/kplug $BS/tests/unit/m1_auth_multi_instance_test
LVMPS_V111_KPLUG_DIR=$BS/kplug $BS/tests/unit/m1_constraint_service_test
LVMPS_V111_KPLUG_DIR=$BS/kplug $BS/tests/unit/m1_constraint_plugin_wrapper_test
LVMPS_V111_KPLUG_DIR=$BS/kplug $BS/tests/unit/m1_constraint_multi_instance_test
for t in $BS/tests/negative/neg_m1_auth_* $BS/tests/negative/neg_m1_constraint_*; do
  LVMPS_V111_KPLUG_DIR=$BS/kplug "$t"; echo "rc=$? (expect 1)"; done
for t in $BS/tests/adversarial/adv_m1_auth_* $BS/tests/adversarial/adv_m1_constraint_*; do
  LVMPS_V111_KPLUG_DIR=$BS/kplug "$t" || echo "FAIL $t"; done
# 独立验证（m1-verifier 所有）：
python3 tests/v111/independent/m1/scripts/run_all.py --backend real-abi --build-root /var/tmp/lv-mps-m1v
```

## 6 与独立验证的对接/一致性

- 探针口径与实现一致：P04（allow view 语义/版本/DENY/空集/缺键/越界/未知视图/未知任务/缺失绑定/STATE 无处置拒绝）、P05（显式默认 vs 缺绑、版本不符、零回调、故障事实、stats、无隐式权限）。
- 本 lane 单测与对抗使用真实 `.so` + kernel loader + `lvmps_plugin_loader_resolve`，只 include 公共头；不读取实现内部状态、不依赖实现预期表；负例精确断言错误码、`lv_reason`、零回调/零效果、故障事实与退出码。
- P04 的探针 bug 与实现语义无关：修复探针后 P04 24/24（lead 通报）；本 lane 单测独立覆盖相同语义（30 子项）与更多边界（规范乱序哈希、effect 键、空/满容量、并发重装/重绑）。

## 7 限制、未覆盖与风险（显式保留）

1. **M1 范围**：仅受限模式；用户授权插件绑定、多来源独立授权/委托、父级限制、非受限 ModeGrant/恢复、跨对象修改属 M4；完整 P/T/B/L 决策计划编译属 M4；本 lane 最小默认绑定不宣称完整授权模型。
2. **约束视图键**：M1 键为 `(effect_kind,target_type)`；协议 op-kind、路径/区间/额度表达式、完整 P/T/B 合成属 M2/M3/M4。
3. **处置/效果**：STATE/EXTERNAL 仍由 M0 gate 要求 disposal_ref/version/DISPOSAL hook（M1 未接处置绑定，故无处置即拒，P04 验证）；默认处置=阻断+故障事实（gate/fault），用户处置插件/outbox/持久故障属 M6a/M6b。
4. **持久化/恢复**：绑定与视图为内存态（服务生命周期内有效）；关键绑定/视图持久化、恢复同绑定、元进程重建属 M6a/M6b/M6c。服务销毁/进程结束不保留绑定（`get_binding` → `E_NOT_READY`，失败关闭）。
5. **hook 移除与 token**：M1 gate 无 remove-hook API；`destroy` 保留每实例 hook token（约 8–16 字节）并置空指针使陈旧 hook 失败关闭；若 gate 被复用而 boot FAILED，允许调用方仍可观察失败关闭，但按 M1 契约不得提交/继续使用该 boot；token 在进程存活期内不回收（每生命周期一次，M1 次数有界；M6 若引入 hook 移除/代际替换可回收）。
6. **销毁并发**：不支持在在途准入/并发 hook 评估同时 destroy 实例（M1 启动失败清理在准入前；正常关停/提交语义属 M3/M6）。不宣称严格热路径/性能数字（M8/MPS-17）。
7. **容量硬上界**：每实例视图 256、条目池 4096、绑定 256（auth/constraint 各）；耗尽显式 `E_POOL_FULL/CAPACITY`，不驱逐/不截断。若 M1 以上场景需要更大容量，属实现参数调整（契约未规定数值），需同步测试/报告。
8. **内容哈希**：M1 用 FNV-1a 64（非密码学；0 映射 1），与 M0/M1 约定一致；更强内容地址/抗碰撞属 M2 经新格式/版本引入。规范排序为 M1 实现选择（使哈希与调用方顺序无关）；M2 若需保留顺序语义应使用新格式常量，不复用 M1 字段。
9. **单映射单实例**：同一 .so 路径的同一加载映射不允许两个同时活跃实例（第二次 init `E_NOT_READY`，与 type_system 一致）；多实例须不同 .so 路径/映射（独立验证夹具复制目录）。同进程多 host 共享同一路径并发装载未覆盖。
10. **未执行**：性能/分配/系统调用计数、严格热路径（STRICT_HOT）部署、TSan/ASan、长时间稳定性/泄漏统计、非受限与 M4/M6 语义、跨进程；均不计入本 lane 通过。
11. **Kernel 组件授权**：内核默认授权由 `kplug.kernel_auth`（内核材料，随初材装载）承担；用户不可替换（M4 完整模型/管理内核组件语义）。M1 不验证“内核更新走内核路径”（M6c）。

## 8 遗留协作记录

- lead M1 契约冻结：接受 auth/constraint 头与最小语义；本 lane 严格按冻结头实现，未改公共头。
- lead/m1-init 要求 per-instance 重构：已完成（见 §2.4），并向 lead/m1-loop/m1-verifier 通报可复跑；lead 随后复跑 `v111-test` 及独立验证（202/202）。
- 本报告落盘后本 lane 停止新增范围/编辑，等待 lead 最终冻结与集成复跑。

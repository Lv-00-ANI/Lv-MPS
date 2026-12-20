# WP-07 独立 oracle（由契约推导，不引用实现测试/预期表）

来源：P-013 D1；冻结 `include/lvmps/kernel/initial.h`（C6/D-9 清单与快照/核对契约）；`include/lvmps/kernel/plugin.h`（真实 loader 记录/解析/卸载规则）；公共 ops 头；WP-07 任务包。括号内为探针 case 前缀/来源。

## O1 清单声明（P01 `*.identity`、`*.class_flags_ops`、`flags.*`、`artifacts.*`）
- 25 条，id 规范序 1..25，`struct_size==sizeof(lv_kernel_plugin_manifest_entry)`。
- 每条：`plugin_id` 为 `kplug.<name>`，hash 等于独立计算的 FNV-1a 64(plugin_id)，`expected_version==1`，`artifact_name==kplug_<name>.so`；artifact 名唯一。
- 类别：id1..7 INITIAL_ROOT，id8 BOOT_UPDATE，id9..24 KERNEL_PLUGIN，id25 OPTIONAL_VERIFY。
- flags 口径（D-9）：恰 22 条 `REQUIRED|AVAILABLE`（id1..22）；`kplug.resource`(23) 仅 `AVAILABLE` 且非 REQUIRED；`kplug.scheduler`(24) flags=0 仅声明；`kplug.verify_hooks`(25) 仅 OPTIONAL 且非 REQUIRED；无未知/保留 flag 位。
- ops_symbol：有独立公共服务符号的包装器按公共宏映射（含 `decider_cic→LVMPS_DECIDER_CIC_SYMBOL`、`boot_update→LVMPS_UPDATE_OPS_SYMBOL`、`slots_handover→LVMPS_SLOTS_OPS_SYMBOL`、`effects→LVMPS_EFFECT_OPS_SYMBOL`）；diag/scheduler/verify_hooks 为 NULL；bridge 与 bridge_python 均为 `LVMPS_BRIDGE_SYMBOL`；resource 为 `LVMPS_OWNERSHIP_OPS_SYMBOL`。
- `lvmps_kernel_plugin_manifest` 的 NULL out 参数返回 `LV_E_INTERNAL`；有效调用返回 LV_OK/count=25。

## O2 依赖、M1 catalogue 与产物文件（P01 `*.depends_on_order`、`catalog.*`、`artifacts.*`；P04；STATIC）
- 每条 `depends_on`：count>0 时非 NULL；无重复；每个依赖 id 存在于 1..25 且**严格小于自身 id**（声明式先序；不允许自依赖/未来 id/未知 id/0）。
- 前 7 项初始材料依赖集合与 `lvmps_initial_catalog` 返回的 M1 catalogue 完全一致（meta_loader 空；kernel_auth→{1}；type_system→{2}；decider_cic→{3}；base_checkers→{4}；base_types→{5}；constraint→{6,2}）。
- M1 catalogue 语义不变：8 条（id1..8），前 7 条 required=1/available=1；boot_update(8) 仍 required=0/available=0 保留；前 7 条 ops_symbol 与 manifest 一致。
- 产物：id1..23 的 `artifact_name` 在真实 kplug 目录可读存在且目录恰 23 个 `.so`；scheduler/verify_hooks 的 `.so` 不在产品 kplug 目录。

## O3 装载快照是真实 loader 记录（P02 `*.snapshot*`、`capacity.*`；P03/P04）
- `lvmps_kernel_plugin_loaded_snapshot` 枚举全部 used loader 记录（ACTIVE/FAILED/UNLOADED 等；含失败尝试），按 load_id 升序；每条 `struct_size`、`load_id`/`state`/`cell`/`plugin_id`/hash/version/kind/last_error/reason 与 `lvmps_plugin_loader_get(load_id)` 逐字段一致；总记录数等于 `lvmps_plugin_loader_count`。
- 分类：未列入清单或 `plugin_id==NULL` → id=0、flags=UNLISTED、expected_version=0、manifest_matches=0；已列 → id 为清单 id、expected_version=1、ID_MISMATCH（hash 或 kind 不符，kind 仅 decider_cic 期望 DECIDER）、VERSION_MISMATCH（记录 version≠1）、DUPLICATE（该清单 id 的记录数>1，含失败/卸载历史）、manifest_matches 仅当无 mismatch 位；这些位按独立 oracle 复算精确相等。
- 只读：snapshot/check/重复 check 不改变 loader 记录数/内容、不加载/卸载/调用插件回调（以记录/计数前后一致性核验）。
- 容量/参数：`out==NULL,cap==0` 仅计数返回 LV_OK；`out==NULL,cap!=0`、`out_count==NULL`、loader==NULL → LV_E_INTERNAL；cap 不足 → `LV_E_ARENA_FULL/CAPACITY`、填 cap 条、`*out_count`=总数、不越界；exact cap/更大 cap 返回 LV_OK 且不写多余槽位。

## O4 manifest_check 计数合同（P02 `*.manifest_check*`、`*.check*`、`check_args.*`）
- 报告 `manifest_count=25`、`manifest_required=22`、`loaded_count`=全部记录数（含失败/卸载）。
- `matched`=有匹配 ACTIVE 记录的 REQUIRED 条目数；`missing`=REQUIRED 零记录；`not_active`=REQUIRED 有记录但无 ACTIVE；`mismatched`=身份/hash/kind/version 不符的已列记录数；`unlisted`=无清单条目的记录数（含 NULL 身份失败记录）；`duplicate`=每个清单 id 的 record_count−1（**所有**记录，含失败、卸载、重载历史）；`optional_loaded`=OPTIONAL 中匹配 ACTIVE 的条目数。
- `manifest_ok==1` 当且仅当 `missing==not_active==mismatched==unlisted==duplicate==0 && matched==manifest_required`；否则 0，绝不假通过。
- 首次失败优先级与 reason：missing→OUT_OF_SCOPE/MISSING_COVERAGE；not_active→NOT_READY/NOT_READY；mismatched→TYPE_MISMATCH/VERSION_MISMATCH（有 ID_MISMATCH 时 TYPE_MISMATCH）；unlisted→OUT_OF_SCOPE/OUT_OF_SCOPE；duplicate→TYPE_MISMATCH/TYPE_MISMATCH；`first_missing_id/plugin`、`first_unlisted_plugin` 按首条违规填空/NULL；`diag.detail` 在可命名时指向违规 plugin id（NULL 身份为通用非空串）。
- 只读比较：即使 manifest_ok=0，比较完成也返回 LV_OK；重复 check 结果稳定；NULL loader/out 或 out->flags 非零 → LV_E_INTERNAL；out->struct_size=0 可接受并按 sizeof 回填。

## O5 包装器符号/身份/ops 与真实装载（STATIC、P03、P04）
- 9 个新包装器（effects/outbox/faults/store/recovery/artifact/diag/bridge/bridge_python）：真实 `dlopen` 成功；`lvmps_kernel_plugin_v1()` 返回非空描述符：api_version=1、kind=GENERIC、version=1、flags=0、plugin_id/hash 与 oracle 一致、abi 与宿主兼容、required_mechanisms=0、init/fini 非空、build_id 非空。
- 定义导出符号精确集合（`nm -D` 过滤 `lvmps_*`）：每包装器必须含 `lvmps_kernel_plugin_v1` + 其 manifest ops_symbol；effects 额外同导出 `lvmps_revocation_ops_v1`；diag 仅入口（manifest ops_symbol=NULL）；bridge 额外导出 `lvmps_bridge_c_identity_v1`；bridge_python 额外导出 `lvmps_bridge_python_service_v1`；无其他 `lvmps_*` 定义。
- 直接生命周期：init 前各 ops 入口返回 NULL；init(真实 env) 返回 LV_OK/state 非空并发布非空 ops 表（api_version/struct_size 匹配公共头，关键回调非空）；重复 init 返回 `LV_E_NOT_READY` 且 state=NULL；fini 返回 LV_OK 并清空所有 ops 入口（重新为 NULL）；fini 后可再次 init/fini 成功。
- ops 表语义：effects 同时给出合法 `lv_effect_ops` 与 `lv_revocation_ops`；outbox/faults/store/recovery/artifact 各自 api_version/struct_size 与公共头一致且关键入口非空；diag 无公共 ops 符号，以真实 env init 成功为绑定证据；bridge 的 LVMPS_BRIDGE_SYMBOL 表与 c_identity 表均合法且 c_identity 必须 C/FAST、与主表不同指针；bridge_python 的 LVMPS_BRIDGE_SYMBOL 与 python_service 别名同指针、Python/SLOW；bridge 主表在实现中为 Python/SLOW；两包装器同时装载时各自经 per-handle `loader_resolve` 解析、共享符号无抢占，两 Python 表同指针（一语言一桥）。
- 真实 loader 装载 9 新包装器：全部 LV_OK/ACTIVE/非零 Cell/身份匹配；snapshot 记录 manifest_matches=1/flags=0；`loader_resolve(manifest ops_symbol)` 调用得到与直接装载相同的合法 ops 表；effects+revocation 均可解析；bridge+bridge_python 共享 `LVMPS_BRIDGE_SYMBOL` 均解析且卸载其一不影响另一；卸载后旧 load_id `resolve` → LV_E_NOT_READY；bridge 重载新 load_id>旧且 ops 重新合法。
- 旧 14 包装器（id1..13,23）：经真实 loader 全部装载 ACTIVE、非零 Cell、身份/版本/hash 正确、manifest_matches=1/flags=0；每个 manifest ops_symbol 经 `loader_resolve` 得到合法表：meta/kernel_auth/type_system(API 3)/constraint/protocol/lifecycle/slots/deps/control/boot_update(API 2)/ownership 检查 api_version 与 struct_size；decider_cic 检查 lv_decider api/kind=TYPE/id/hash/decide；base_checkers/base_types 检查初始 API 与 install。旧 14 同时装载不得破坏。

## O6 历史、失败与多 loader（P02 相关场景）
- 卸载必需 effects：记录保留为 UNLOADED，check→matched=21、not_active=1、duplicate=0、manifest_ok=0/NOT_READY，diag 命名 kplug.effects。
- 卸载后重载：新增 ACTIVE 记录、新 load_id>旧、两次记录同时存在并均带 DUPLICATE 位；check matched=22、duplicate=1、manifest_ok=0/TYPE_MISMATCH（重复按全部记录历史解释，含 UNLOADED）。
- ACTIVE 时重复装载尝试：loader 拒绝并保留 FAILED 记录（身份已复制）；check matched=22、duplicate=1、不增加 mismatched/unlisted/not_active，manifest_ok=0/TYPE_MISMATCH；证明失败记录计入 duplicate。
- 失败 init 的已列插件（fixture store）：FAILED 记录身份匹配、flags=0、matches=1；check missing=0、not_active=1、matched=21、manifest_ok=0/NOT_READY。
- foreign v2 包装器以 expected_version=0 装入 ACTIVE：记录 version=2、VERSION_MISMATCH、mismatched=1；check matched=21、manifest_ok=0/TYPE_MISMATCH/VERSION_MISMATCH。
- v2 包装器以 expected_version=1 尝试：loader 在 descriptor 校验即拒（早于身份复制），记录 FAILED 且 plugin_id=NULL/version=0 → 计 unlisted，同 id 无记录 → missing=1；check loaded=22、matched=21、missing=1、unlisted=1、mismatched=0、manifest_ok=0/MISSING_COVERAGE。
- kind 不符（期望 DECIDER 得 GENERIC；期望 GENERIC 得 DECIDER）：ACTIVE 记录 flags=ID_MISMATCH、matches=0；check mismatched=1、matched=21、manifest_ok=0/TYPE_MISMATCH/TYPE_MISMATCH。
- 未列 ACTIVE 插件（fixture kplug.unlisted_probe）：snapshot id=0/flags=UNLISTED/expected=0/matches=0；check matched=22、unlisted=1、manifest_ok=0/OUT_OF_SCOPE/OUT_OF_SCOPE，first_unlisted_plugin 指向 loader-owned id，diag 命名。
- NULL 身份（不存在路径 dlopen 失败、USER 角色预拒）：FAILED 记录 plugin_id=NULL、id=0、flags=UNLISTED、matches=0、expected=0；计入 unlisted；作为首条未列时 first_unlisted_plugin=NULL、diag.detail 非空；与 missing 并存时 first_error 取 missing（MISSING_COVERAGE）且 unlisted 仍计数。
- 空 loader：loaded=0、missing=22、matched=0、manifest_ok=0，first_missing_id=1/plugin=kplug.meta_loader/diag 命名；不改变记录数。
- resource（AVAILABLE-only）ACTIVE 额外记录：snapshot id=23/flags=0/matches=1；check 仍 matched=22、不破坏 manifest_ok；不属 matched/optional。
- verify_hooks OPTIONAL fixture ACTIVE：optional_loaded=1、manifest_ok=1、不增加 matched；卸载后 optional_loaded=0、manifest_ok=1、duplicate=0。
- 多 loader：A 满 22/B 空互不影响；A 卸载 effects 不改变 B（B 仍 missing=22/snapshot 0）；两 loader 分区各装 11 个且无重叠，各自 snapshot=11、matched=11、缺失集合按自身记录计算（C 首缺失 id12/kplug.deps，D 首缺失 id1/kplug.meta_loader）；全部卸载后新 loader 满装 22 仍 manifest_ok=1。
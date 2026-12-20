# WP-10 独立 oracle（由契约推导，不引用实现测试/预期表）

每条不变量来自：D13 v1.11 §8.1/8.2/12.1/12.2/12.5/19.2、MPS-34/35/46/28、P-013 D2/D7/D8/D9、冻结 `include/lvmps/kernel/ownership.h`（下称 O.h）及 `initial.h`/`type.h`/`store.h`/`plugin.h`。括号内为对应探针 case 前缀。

## O1 五维可分、每对象每维恰一主（P01 `five.*`）
- 同一 `(object_id=1001, object_generation=7)` 上 RESOURCE/EFFECT/LIFECYCLE/DEFINITION/DOMAIN 可分别由不同所有者（CELL/LOGICAL）各取得一条记录；初始 state=HELD，ownership_generation=1，record_generation=1，record_id 非零唯一。
- `list(object=1001)` 恰 5 条、维度和=0x1F、按 record_id 升序；stats.objects/held=5。
- 一维权利不推出另一维：RESOURCE owner 对 EFFECT 维 `check_write` 必须 `E_OWNER_MISMATCH/OWNER_MISMATCH/ownership.not_owner`。
- 对象代际是键的一部分：generation=8 是未占用的新键。

## O2 单主与无副作用（P01 `single.*`、`derive.existing_child_dual_owner`）
- 已存在键再 acquire/derive（无论同主还是异主）→ `LV_E_OWNER_MISMATCH / OWNER_MISMATCH / ownership.dual_owner`；原记录 owner、record_id、record_generation、ownership_generation 不变。

## O3 取得/派生与代际（P01 `derive.*` 及五大维记录形状）
- acquire 要求 actor 与所建立 owner 身份一致（CELL 需同 cell；LOGICAL/POOL 以 hash 匹配且 cell 规则见 O.h），actor cell 必须在真实 CellCore 中存在；未知 actor cell 失败关闭。
- derive 要求父键已存在、actor 为父当前 owner、`expected_parent_ownership_generation` 等于父当前 ownership_generation、父状态 HELD 或 TRANSFER_PENDING、子键未占用；子记录 ownership_generation 从 1 起、record_generation=1、owner=有效 child_owner（受 O4 约束）。
- 父不存在/过期/非父主分别 `E_STALE_HANDLE/ownership.unknown`、`E_CONSTRAINT_CHANGED/BINDING_STALE/ownership.stale`、`E_OWNER_MISMATCH/OWNER_MISMATCH/ownership.not_owner`。

## O4 类型派生（P01 `type.*`）
- 真实 base 类型 pin（经 type system `verify_type_pin`）规则：
  - 未声明维度 → `E_OUT_OF_SCOPE / MISSING_COVERAGE / ownership.type`。
  - COATTACHED（base.memory LIFECYCLE；base.cpu EFFECT 同理）：同对象代已有其他维度 owner 时，新维度 owner 必须与已确立默认 owner 相同，否则 `E_OUT_OF_SCOPE/OUT_OF_SCOPE/ownership.non_transferable` 且不产生记录；同主 acquire 成功并带 `COATTACHED` flag；derive 强制子 owner=父当前 owner（忽略请求中不同 child_owner），子记录带 COATTACHED flag。
  - SEPARABLE（base.memory RESOURCE）：derive 可给不同 child_owner，并继承父 type_pin。
  - NON_TRANSFERABLE（base.path DEFINITION）：acquire 成功带 NON_TRANSFERABLE flag；`transfer_begin` 与 `END TRANSFER` 均 `E_OUT_OF_SCOPE/OUT_OF_SCOPE/ownership.non_transferable` 且无副作用；`END RELEASE`（无未结义务时）仍允许，进入 ENDED 且 generation+1。
  - pin 内容哈希被篡改/未知 pin → fail closed `E_OUT_OF_SCOPE/MISSING_COVERAGE/ownership.type`。
- 类型服务不可用：打开服务时 `types->verify_type_pin==NULL` 或 `api_version < M2` → `E_NOT_READY/NOT_READY/ownership.type`（out=NULL）；运行期 `verify_type_pin` 报 NOT_READY → 带 pin 的 acquire `E_NOT_READY/NOT_READY/ownership.type`；报不可用于是 `E_OUT_OF_SCOPE/MISSING_COVERAGE/ownership.type`；`type_pin.type_id==0` 不查询类型（机制规则继续适用）。

## O5 check_write / 查询 / 参数（P01 `write.*`、`unknown.*`、`args.*`、`out.*`、`cap.*`、`open.*`）
- 成功仅当 actor 为当前 owner、presented generation==记录 ownership_generation、state∈{HELD, TRANSFER_PENDING}；旧主/非主 → `E_OWNER_MISMATCH/OWNER_MISMATCH/ownership.not_owner`；代际不符 → `E_CONSTRAINT_CHANGED/BINDING_STALE/ownership.stale`；未知键 → `E_STALE_HANDLE/HANDLE_STALE/ownership.unknown`；generation==0/坏参数 → `E_INTERNAL/INTERNAL/ownership.args`。
- `out` 对写操作（acquire/derive/transfer_begin/transfer_confirm/end/obligation_add/obligation_resolve/check_write）可为 NULL；查询必要输出不可为 NULL。
- 未知 key 的 get/list_obligations、未知 transfer_id 的 get_transfer → `E_STALE_HANDLE/HANDLE_STALE/ownership.unknown`。
- 坏 `struct_size`/多 bit 维度/object_id=0/非零 flags → `E_INTERNAL/INTERNAL/ownership.args`。
- 容量：超出 max_objects/max_obligations/max_transfers → `E_POOL_FULL/CAPACITY/ownership.capacity`，rejects/capacity_rejects 计数一致；list 的 cap 不足/ cap=0 out=NULL → `E_ARENA_FULL/CAPACITY/ownership.capacity` 且 `*out_count=总数`。
- open 必填配置缺失/零容量/坏 struct_size 拒绝且 out 不复用垃圾值；缺 verifier fail closed `ownership.type`。

## O6 双确认转移与代际（P02 `xfer.*`）
- begin：仅当前 owner、state=HELD、expected gen 相等、非 NON_TRANSFERABLE、receiver 合法且不等于当前 owner；成功后 transfer=PENDING_RECEIVER、confirmations=1、required_confirmations=2、from=当前 owner、to=receiver、open_obligations_at_begin=开始前 OPEN 数、new_ownership_generation=0；记录 state=TRANSFER_PENDING、pending_transfer_id=tid、owner 与 ownership_generation 不变；此时旧主 `check_write` 仍成功（O.h：TRANSFER_PENDING 旧主仍是 owner）。
- 同键再次 begin（pending 中）→ `E_NOT_READY/NOT_READY/ownership.transfer_state`。
- 单方确认永不生效：发起者冒充 receiver confirm → `E_OWNER_MISMATCH/OWNER_MISMATCH/ownership.not_owner`，记录/转移不变。
- confirm 由 receiver（actor 身份匹配 to）发起，expected gen 不符 → `E_CONSTRAINT_CHANGED/BINDING_STALE/ownership.stale`。
- decline(accept=0) → transfer=CANCELED，记录回 HELD、owner/gen 不变、pending=0；之后对同一 tid confirm → `ownership.transfer_state`。
- accept=1 成功：owner=receiver、ownership_generation=old+1、state=HELD、pending=0、record_generation 增长、transfer=CONFIRMED、confirmations=3、new_ownership_generation=old+1、decided_at 非零。旧主立即失权（check_write/derive 均 not_owner）；新主用旧代际 stale、用新代际成功。
- 未知 transfer_id → `E_STALE_HANDLE/HANDLE_STALE/ownership.unknown`。

## O7 义务、结清/移交与未知效果（P02 `ob.*`）
- 仅当前 owner（或内核集成身份）可 add；非主 `E_OWNER_MISMATCH/OWNER_MISMATCH/ownership.not_owner`；未知 kind → args。
- UNKNOWN_EFFECT add 后：obligation state=OPEN、responsible=当前 owner、obligation_generation=1；记录 obligations_open+1、unknown_effects+1、flags 置 UNKNOWN_OBLIGATIONS|RESPONSIBILITY_RETAINED。PENDING_EFFECT add 只增加 open。
- begin 记录 open 快照；confirm accept=1 要求每个当前 OPEN 义务均被 SETTLE（非空 evidence）或 HANDOVER；缺失/部分 → `E_DRAINING/NOT_READY/ownership.obligations`，原子失败：无一义务状态改变、transfer 仍 pending、owner/gen 不变、记录开放/unknown 计数不变。
- UNKNOWN_EFFECT 的 SETTLE 无证据 → `E_NOT_READY/NOT_READY/ownership.unknown_effect`；HANDOVER 在 confirm 中必须 new_responsible==receiver，否则 `E_OUT_OF_SCOPE/OUT_OF_SCOPE/ownership.unknown_effect`；无证据 → unknown_effect 拒绝。非 unknown 无证据 SETTLE → `E_INTERNAL/INTERNAL/ownership.args`。
- 成功 confirm：HANDOVER 义务 state=HANDED_OVER、responsible=receiver、generation 增长；unknown_effects 不清零；transfer 计数 handed_over/settled/unknown_effects_handed_over 正确；注释 SETTLED 不可变。
- 直接 obligation_resolve：非 owner/非 responsible/非集成 → not_owner；未知 obligation_id → unknown；过期 expected_obligation_generation → stale；SETTLE 要证据；SETTLED 再次 resolve → `E_NOT_READY/NOT_READY/ownership.obligations`。
- O.h：“HANDOVER requires a new responsible owner ... it moves the responsible owner”；对 OPEN 义务 HANDOVER 到与原 responsible 相同的所有者 **不构成新责任主**，须拒绝（G-WP10-1 当前未满足）。
- 已 HANDOVER 的未知效果仅在带外部证据 SETTLE 后才从 unknown_effects 清零，并清对应 flags。

## O8 END 三选一（P02 `end.*`、`pool.*`）
- 仅当前 owner 且 state=HELD、expected gen 相等；未知动作值在产生任何效果前 `E_INTERNAL/INTERNAL/ownership.args`；非主/过期分别 not_owner/stale；pending 中存在转移时 END → `E_NOT_READY/NOT_READY/ownership.transfer_state` 且不变。
- RELEASE：存在 OPEN 义务 → `E_DRAINING/NOT_READY/ownership.obligations` 且不变；无 OPEN 时成功：state=ENDED、ownership_generation+1、flags 含 ENDED、owner 字段保留最后持有者（审计）、pending=0；ENDED 后 `check_write` 即使在当前代际也失败（not_owner），旧代际 stale；再次 END → transfer_state。
- END 后迟到 UNKNOWN_EFFECT：允许登记义务，记录保持 ENDED、unknown_effects/open 计数与 flags 反映责任保留；写权不恢复。
- END TRANSFER：创建与 begin 相同的 pending 两方转移（open 快照、confirmations=1/required=2、from/to/expected gen），**记录 state=ENDING**（O.h：ENDING 不是写权限）→ 旧主 `check_write` 失败；O.h 规定其“follows the confirm rules”：receiver decline → CANCELED + HELD（旧主写权恢复）；receiver accept 仍受义务结清/移交约束，成功 → CONFIRMED、owner=receiver、gen+1、HELD，unknown 保留。
- END POOL：目标是 POOL 且为“活跃池所有者”才允许；活跃定义=被现有记录 owner、转移 from/to 或义务 responsible 引用（O.h/Ownership 报告口径；服务无公开 register_pool）。未见过的池、非 POOL kind 拒绝且不变；通过记录 owner 引用或义务 responsible 引用激活后允许。成功：owner=pool、ownership_generation+1、state=HELD、pending=0；所有 OPEN 义务原子变 HANDED_OVER、responsible=pool、unknown 仍计数/责任保留；旧主立即失权、池主以新代际可写。活跃性是服务实例本地状态。
- NON_TRANSFERABLE 的 END TRANSFER/POOL 拒绝（O4）；END POOL 先于活跃性检查 non_transferable 的具名拒绝见实现，但探针仅对合法可转移记录断言成功路径，对 NON_TRANSFERABLE 记录断言 END TRANSFER 的 non_transferable 与 RELEASE 允许。

## O9 失败关闭、错误映射、故障事实（P01 `fault.*`、P02 错误映射、P03 `fault.*`）
- 带有效 actor 的写操作/check_write 失败向真实 `lv_fault_log` 追加一条不可删事实：subject=actor、op=请求 op、phase=BLOCKED、reason=对应错误、default/actual disposition=BLOCK；失败不改记录/转移/义务/ID。
- 持久化：无 store 时仅允许 required_durability=AT0；AT1+/zero writer id/store 缺失指定接口/AT3/AT4 → `E_NOT_READY/NOT_READY/ownership.store`；store->info effective<required → 拒绝；释放/失败返回非 OK 且不把未提交视图报告为成功。

## O10 持久化与恢复（P03 `persist.*`、`fault.*`）
- 每次成功变更先持久化一个完整事件（store append_log）后提交内存；append 非 LV_OK/非 COMPLETED/未持久/耐久不足/sequence=0 → 内存与返回值不提交成功，named `ownership.store`（容量类映射 capacity/store）。
- 真 store AT2 重开回放：acquire/open unknown obligation/transfer_begin 后关闭（模拟双确认间崩溃）→ 重开记录为 TRANSFER_PENDING、旧主/代际1、pending tid、unknown_effects=1、obligations_open=1；transfer PENDING_RECEIVER confirmations=1/required=2/from/to/expected gen；义务 OPEN/unknown/responsible=旧主。
- 重启后 confirm 成功 → owner=receiver、gen2、unknown_effects=1、义务 HANDED_OVER/receiver；再次重启保持。重启后 SETTLE unknown+END RELEASE → 重启保持 ENDED/gen3/owner=receiver/unknown0/settled1。
- 重启后新 record/obligation/transfer id 严格大于崩溃前已用 id（不复用）；stats 重算一致。
- 故障注入：write_fail → acquire 返回失败、内存 get 失败、stats.objects 不变、重启后不存在；fsync_file_fail（未同步/未知落盘）→ 不返回成功、内存不显示该记录；重启时记录要么不存在要么完整 HELD 旧主 gen1（全有或全无），不出现半记录/成功假象。

## O11 并发线性化（P04 `race.*`）
- 8 线程同键 acquire 仅 1 成功，其余 `OWNER_MISMATCH/ownership.dual_owner`；最终唯一记录与唯一胜者 owner 一致，stats.objects+1、owner_rejects+7。
- 7 线程同代 begin 仅 1 成功（其余 `E_NOT_READY/ownership.transfer_state`）；最终唯一 pending transfer id 等于胜者，owner/gen 不变。
- 6 线程同时 confirm 同一 pending（receiver 身份）仅 1 成功（CONFIRMED/new gen2），其余 transfer_state；最终唯一 owner=receiver、gen2；旧主之后写失败。
- 16 轮 END RELEASE 与迟到 UNKNOWN_EFFECT add 竞争：两线程串行化，仅两种合法交错——add 先：END=E_DRAINING、记录 HELD、obligation OPEN 存在；END 先：END=LV_OK、记录 ENDED、add 仍 LV_OK 保留义务（迟到责任不丢）。每轮 obligation 恰在（count=1、kind=UNKNOWN、unknown_effects=1）；写权仅当 HELD 时通过、ENDED 时失败。两种交错均观测到（8/8）。
- 40 轮 check_write(c1,gen1) 与 receiver confirm 竞争：confirm 返回成功后不得再观察到旧主写成功（以原子标志检测线性化点）；最终旧主必败、新主 gen2 必过。

## O12 kplug.resource 真实插件/清单（P05 `manifest.*`、`kplug.*`）
- `lvmps_kernel_plugin_manifest` 含 LV_INIT_RESOURCE：plugin_id=kplug.resource、hash=FNV1a64("kplug.resource")、expected_version=1、class=KERNEL_PLUGIN、flags=AVAILABLE 且非 REQUIRED/OPTIONAL、artifact_name=kplug_resource.so、ops_symbol=LVMPS_OWNERSHIP_OPS_SYMBOL。
- 真实 `lvmps_plugin_loader_load` 指定 expected_id/hash/version → LV_OK，record ACTIVE、id/hash/version/kind 正确、有合法 Cell；`loaded_snapshot` 能枚举该 load_id：id=RESOURCE、ACTIVE、manifest_matches=1、flags=0、version 匹配。
- loader resolve `lvmps_ownership_ops_v1` → 非空 ops；api_version=1、struct_size=sizeof(lv_ownership_ops)、ctx 非空、16 个函数指针全部非空；解析不存在的符号返回 `E_OUT_OF_SCOPE`。
- 同一 wrapper 映射可开两个独立服务实例（同 key 不同 owner 各自成功、record_id 均 1、互不影响）；关闭其一另一仍可读；获准路径关闭后 unload 成功 → loader record UNLOADED、resolve 返回 `E_NOT_READY`；重新 load 得新 load_id≠旧、ops 可用、服务可 acquire；二次 unload 成功。
- 直接 dlopen 插件：导出 `lvmps_kernel_plugin_v1` 描述符（api/kind GENERIC/version 1/id/hash/abi/build_id 含 ownership/required_mechanisms=0 无依赖）与 ops 符号；init 前 ops 符号返回 NULL；env 依次缺 gate/cells/faults/arena → `LV_E_NOT_READY`、state 置 NULL、ops 符号仍 NULL（缺 gate fail closed）；完整 env init 成功，ops 可用开服务并 acquire，fini 后 ops 符号清空。


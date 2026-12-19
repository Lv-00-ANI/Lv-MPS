# O7 retire / tombstone / 引用保护 / base 不可用户 retire / 不复活（M3-P07，MPS-45）

依据：D13 §9.5、§5.3、§18；kernel/retire.h 头注释与错误表；T5 MPS-45；M3 contract review 裁定 8；m3-lifecycle 对齐回信（base 判定口径/符号归属）。oracle 独立于实现。

## 1 live 引用 guard（kplug.lifecycle 导出 lvmps_retire_guard_ops_v1）

- hold：holder 为有效 Cell（未知 → 拒绝 E_STALE_HANDLE/retire.hold 或 E_INTERNAL）；target kind 1..6 且字段符合 kind；count>=1；成功分配 hold_id，stats.holds/live_holds/live_holders 递增；同 holder+target 可多 hold（记录数相加）或按实现合并（oracle 以 query live_refs 求和为准）。
- query：按 target 匹配（TYPE 精确 id/version/content_hash；CHECKER id/version；PLUGIN 按 load_id 非零或 cell 非零匹配；AUTH/DISPOSAL provider 按 provider 字段+load_id/cell）；返回 live_holds/live_refs/holders/by_kind；未知/无效 target 参数 → E_INTERNAL/retire.args 或 E_OUT_OF_SCOPE；全零查询匹配空集（返回 0，不报错）。
- release：一次性；成功 live_holds/live_refs 递减；重复/未知 hold → E_STALE_HANDLE/retire.hold（stats.stale_rejects 递增）；不误清其他 holder 的 hold。
- 残留 hold 必须阻止 retire/unload（失败关闭），不得静默清除；holder 销毁后未 release 的 hold 仍计（残留阻止）。
- stats 非空且与操作一致；容量 → E_POOL_FULL/retire.capacity。

## 2 type/checker retire（kplug.type_system 导出 lvmps_type_system_retire_ops_v1）

请求必须带 guard（NULL → E_NOT_READY/NOT_READY/retire.guard）；op/actor/evidence 记录；guard 缺失 fail closed。guard 与 type_system 的 ctx 相互独立：retire 请求里的 guard 指针必须与已 configure 的 guard 同实例（探针用同一 ops）。

| 场景 | 期望 |
|---|---|
| 未知 type/checker | E_OUT_OF_SCOPE/MISSING_COVERAGE/retire.unknown（或 E_STALE_HANDLE，按头 retire.unknown 为准） |
| base type（base.memory 等，origin==BASE_ROOT / base 范围） | E_OUT_OF_SCOPE/OUT_OF_SCOPE/retire.kernel_material；无 tombstone；记录不变 |
| base/kernel checker（base.checker.* / BASE_ROOT 绑定） | E_OUT_OF_SCOPE/OUT_OF_SCOPE/retire.kernel_material |
| retire current（REGISTERED）type version | E_NOT_READY/NOT_READY/retire.current；无 tombstone（须先 supersede 新版本） |
| type 有 live refs（guard hold 匹配 id/version/content_hash） | E_DRAINING/NOT_READY/retire.refs；live_refs>0；无 tombstone；get_retire_state retired=0 |
| type 无 live refs 且非 current（SUPERSEDED） | LV_OK；outcome=RETIRED；tombstone=1；get_retire_state retired=1 registered=1 current=0；stats.types_retired++ |
| 已 tombstone 再 retire type/checker | LV_OK；outcome=ALREADY_RETIRED；tombstone=1；无状态变化；stats.already_retired++（幂等） |
| retire checker：被任何未退休 type 注册绑定（含 SUPERSEDED 但未 tombstone 的旧版本） | E_DRAINING/NOT_READY/retire.type_binding；type_bindings>0；无 tombstone。需先 retire 该旧 type 版本，checker 才可 retire |
| retire checker：有 live refs | E_DRAINING/NOT_READY/retire.refs |
| retire checker：无绑定无引用且非 base | LV_OK；outcome=RETIRED；tombstone=1；stats.checkers_retired++ |
| tombstone 后重新 register_type/register_checker 同 (id,version) | 拒绝 E_OUT_OF_SCOPE/OUT_OF_SCOPE/retire.retired（resurrect）；记录不复活；stats.resurrect_rejects++ |
| tombstone 后 verify_type_pin / compile_check_view / 新 pin 使用被退休版本 | 拒绝（retire.retired 或 pin/compile 对应 fail-closed；oracle 以头注 retire.retired 为准并记录实际）；不得返回有效视图/通过 |
| tombstone 后快照导入同 (id,version) | 不复活（不因 import 清除 tombstone；M3 若仅内存，import 后仍拒绝 pin/view/register；M6b 持久 retirement record 另属） |
| 多版本并存 | 退休 v1 不影响 v2/其他版本/其他类型/旧 pin/旧视图（v2 仍可用；v1 历史记录保留可查；旧 pin 在退休前已固定仍可 verify 或按头拒绝——oracle：头称“old pins/views 不受影响”与“tombstone 不得新 pin/编译视图”存在时点差；以退休前已存在 pin 的 verify 与退休后新 pin 区分记录） |

- get_retire_state(target)：返回 kind/retired/registered/current/live_refs/retired_at；未知 → E_OUT_OF_SCOPE/retire.unknown；参数坏 → E_INTERNAL/retire.args。
- stats：retire_calls/types_retired/checkers_retired/already_retired/rejected_refs/rejected_type_bindings/rejected_current/rejected_kernel_material/unknown_targets/resurrect_rejects 非空且与负例对应递增。
- M2 未退休路径不变：正常注册/verify/supersede/快照/视图仍工作（交叉检查）。

## 3 meta_loader 扩展（kplug.meta_loader 导出 lvmps_meta_loader_ext_ops_v1）

- get_hook_ops(load_id, hook_kind)：ACTIVE 用户插件且声明该 hook → 返回非空 ops 指针（AUTH/DISPOSAL/CHECKER）；BUSINESS/META 无 hook ops → E_OUT_OF_SCOPE；未知 load_id → E_STALE_HANDLE；非 ACTIVE → E_NOT_READY；未声明 hook → E_NOT_READY；空参 → E_INTERNAL/retire.args。
- unload_checked(load_id, guard)：guard 为 NULL → E_INTERNAL 或 E_NOT_READY（按头 fail closed 记录）；查询 PLUGIN target（load_id/cell）：有 live hold → E_DRAINING/NOT_READY/retire.refs 且插件保持 ACTIVE（unload 未发生）；无 hold → 走正常 unload，成功后 state=UNLOADED；fini 失败保持可重试、不报已卸载。
- checker 插件：未 retire_checker 成功前 unload_checked 被 type_binding 拒绝（或退款）；retire_checker 成功且无 hold → unload_checked 成功。
- auth/disposal provider：绑定方 hold（AUTH_PROVIDER/DISPOSAL_PROVIDER）存在 → unload_checked 拒绝 E_DRAINING；release 后成功。
- resolve_symbol(load_id, symbol, out, diag)：ACTIVE 插件导出符号 → LV_OK 且指针非空；缺符号 → E_OUT_OF_SCOPE/MISSING_COVERAGE；未知 load_id → E_STALE_HANDLE；非 ACTIVE → E_NOT_READY；空参 → E_INTERNAL；不解释符号（只返回 dlsym 值；探针用自建用户插件导出测试符号验证）。
- base/kernel 材料不可用户 retire/替换：base type/checker retire 被拒；用户不能通过 meta_loader 扩展替换内核材料（无该入口；静态面/观察）。

## 4 对应探针用例（M3-P07）

R1 guard hold/query/release/重复 release/残留 hold 阻止；R2 未知 target/参数/容量错误映射；R3 base type retire 拒（retire.kernel_material）且无 tombstone；R4 base checker retire 拒；R5 current type retire 拒（retire.current）；R6 supersede 后 live hold 拒（retire.refs）；R7 release 后 retire type 成功 tombstone；R8 重复 retire 幂等 ALREADY_RETIRED；R9 tombstone 后 re-register 同键拒（retire.retired）；R10 tombstone 后 verify pin/compile view 拒绝；R11 多版本并存/退休 v1 不影响 v2；R12 checker 被未退休 type 绑定拒（retire.type_binding）；R13 checker 无引用 retire 成功并影响新 type 注册；R14 unload_checked：有 hold 拒且保持 ACTIVE；release 后成功卸载；R15 未引用 checker 插件 retire→unload 成功；R16 get_hook_ops/resolve_symbol 正负例；R17 snapshot 导入不复活（若 M2 snapshot 可用）；R18 stats 计数。

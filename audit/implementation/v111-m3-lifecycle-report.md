# lv-MPS M3.C 生命周期 / TASK / END / retire 守卫实现报告

| 项 | 内容 |
|---|---|
| 任务 | task-40（M3.C 生命周期/任务/END/retire 守卫实现） |
| 日期 | 2026-12-19 |
| 实现 lane | m3-lifecycle |
| 范围 | 生命周期编排（任务子 Cell/TaskPlan、activate、stop/drain/fail/destroy、同代 transfer、两阶段 END、事件/统计）、retire guard、type/checker retire 与 tombstone、kplug.lifecycle 与 kplug.type_system 扩展导出、实现侧 unit/negative/adversarial 测试 |
| 依据 | AGENTS.md、D13 v1.11 §6.3/§6.6/§8.2/§9.3–9.5/§15/§18、P-013、M3 冻结评审（`audit/implementation/v111-m3-contract-review.md`）、`kernel/{lifecycle,retire,cell,gate,fault}.h`、`audit/verification/v111/M3/oracle/O6-lifecycle.md`/`O7-retire.md`、lead 2026-12-19 写区授权与 RESERVED_MASK 指令 |
| 公共头/构建/旧树/external/D13 | 未修改；未提交 |

## 0 结论摘要

- 已实现并落盘：

  1. `kplug.lifecycle`（plugin_id=`kplug.lifecycle`）：生命周期服务 `lvmps_lifecycle_ops_v1` + retire guard `lvmps_retire_guard_ops_v1`；
  2. `kplug.type_system` 可选退休扩展 `lvmps_type_system_retire_ops_v1`，并在 type system 的注册 / pin / 视图编译与重验 / 快照导入路径接入 tombstone 拒绝；
  3. 实现侧测试：unit 4 个、negative 11 个、adversarial 2 个（含测试工具头）。

- 本 lane 测试在独立构建目录 `/var/tmp/lv-mps-m3c` 全部通过：4 个 unit 共 182 项检查、2 个 adversarial 共 36 项检查全 PASS；11 个负例均以约定退出码 1 + 指定 reason + `LVMPS-NEG-RESULT` 正常退出（见 §4）。在私有目录直接跑全量 `_v111_test` 目标：`contract-check 143 PASS`、`headers 41 PASS`、测试 `263/272 PASS`——本 lane 17/17 PASS，M1/M2/M3/M7 已构建测试全 PASS；9 个 FAIL 均为 m4 测试二进制未在当轮构建（`binary missing`），无真实测试失败（§4.4）。
- 构建阻断修复：按 lead 指令修正 `*_RESERVED_MASK` 误用（`(x & ~RESERVED_MASK) != 0` → `(x & RESERVED_MASK) != 0`），补合法/保留位 flags 测试；修复 `lc_op_drain` maybe-uninitialized 与 `retire_guard.c` unused-function 告警后，`make BUILD=/var/tmp/lv-mps-m3c v111-build v111-plugins` 通过（lib + 10 个 kplug，含 `kplug_lifecycle.so`、`kplug_type_system.so`）。
- 与独立验证 lane（m3-verifier）已对齐：drain 的 DRAINED 仅由 in-flight/pending_writes/background 三类决定（children/END/refs 只入 reasons、令 `ready_to_destroy=0` 并在 destroy 阻断）；两条 END 正向路径（先 drain 后 end_begin／先 end_begin 再 drain）均支持；错误映射与事件口径已逐项确认（§2.6/§2.7）。
- 未覆盖/保留项见 §5（M4 独立授权连续性、M6b 持久 retirement record、M6c 内核更新、真实并发压力/TSan、END receiver 存活定义、EFFECTS 转移标志来源等）。

## 1 交付物清单

### 1.1 新增源码

| 文件 | 行数 | 内容 |
|---|---:|---|
| `src/v111/internal/lifecycle/lifecycle_internal.h` | 47 | host 导出给 kplug.lifecycle 的 create/destroy、plugin id/version 常量 |
| `src/v111/internal/lifecycle/lifecycle_state.h` | 264 | 服务内部状态（task/owner/stop/END 表）、共享辅助原型、op 函数原型 |
| `src/v111/kernel/lifecycle/lifecycle_service.c` | 901 | configure、共享原语（children/owner/stop/END 计数、事件填充/锁外派发、probe 调用）、get_info/get_owner/stats、服务创建/销毁 |
| `src/v111/kernel/lifecycle/lifecycle_task.c` | 652 | create_task/get_task/revise_plan/activate |
| `src/v111/kernel/lifecycle/lifecycle_control.c` | 1053 | request_stop（四事实+传播）、drain、fail、destroy、transfer |
| `src/v111/kernel/lifecycle/lifecycle_end.c` | 594 | end_begin/end_finish/get_end（DECLARED→FINALIZING→TERMINAL/FAILED） |
| `src/v111/kernel/lifecycle/retire_guard.c` | 853 | retire guard（hold/release/query/stats/configure） |
| `src/v111/plugins/initial/kplug_lifecycle.c` | 113 | kplug.lifecycle wrapper：导出 `lvmps_lifecycle_ops_v1`、`lvmps_retire_guard_ops_v1` |
| `src/v111/kernel/type/type_retire.c` | 685 | `lvmps_type_system_retire_ops_v1` 实现：retire_type/retire_checker/get_retire_state/stats、tombstone 表与视图失效 |

### 1.2 按 lead 授权修改的既有文件

| 文件 | 修改摘要 |
|---|---|
| `src/v111/kernel/type/type_system.c` | 注册路径 tombstone 拒绝（`retire.retired`，`resurrect_rejects++`）；`verify_type_pin` 拒绝已退休版本；plugin init 初始化 `retire_ops` |
| `src/v111/kernel/type/type_view.c` | `compile_check_view`（两个锁区）拒绝已退休 type；`revalidate_check_views` 将已退休 type 的视图标 INVALID（不再重编译/复活） |
| `src/v111/kernel/type/type_snapshot.c` | `snap_plan_locked` 对快照内 checker/type 记录做 tombstone 检查：被退休版本不得由导入复活（`retire.retired`） |
| `src/v111/internal/type/type_state.h` | 新增 `ts_retired_slot` 表与 retire 计数器、`retire_live_refs` 缓存、`lv_type_retire_ops`、retire 辅助原型 |
| `src/v111/internal/type/type_internal.h` | 声明 `lvmps_type_plugin_retire_ops`、include `kernel/retire.h` |
| `src/v111/plugins/initial/kplug_type_system.c` | 导出 `lvmps_type_system_retire_ops_v1`（入口函数） |

> 其他 type 文件（`type_snapshot.c`/`type_view.c`）的修改是最小 tombstone 钩子（各 1–2 处），已按 lead“除非必要先报”要求在此显式列出原因：`retired (id,version) 不得新 pin/编译视图/由快照导入复活` 必须在 pin/compile/revalidate/import 路径执行，否则语义不成立；未改 M2 公共头/API/快照格式/既有未退休路径语义。

### 1.3 测试与工具

| 文件 | 内容 |
|---|---|
| `tests/v111/unit/m3_lifecycle_test_util.h` | 真实宿主（arena/handle/CellCore/fault/gate）+ 生命周期服务；可编程 probe（含错误、bad struct_size、回调内重入 stats 证明锁外调用）与事件记录 observer |
| `tests/v111/unit/m3_lifecycle_core_test.c` | 57 checks：任务/计划/activate、stop 四事实、drain 三类规则、refs 阻断 destroy、fail/destroy/失败证据、合法/保留 flags、容量、统计、错误映射 |
| `tests/v111/unit/m3_lifecycle_end_transfer_test.c` | 61 checks：END 两阶段两路径、部分/全部/拒绝/残余、幂等与冲突、END≠释放、destroy 与 END 互斥、同代 transfer（含 pending/children/END 显式标志与证据、单主/owner_gen/身份保持） |
| `tests/v111/unit/m3_lifecycle_retire_test.c` | 42 checks：真实 type system+base+CIC+guard；base/current/unknown/refs/无 guard、tombstone 幂等、多版本并存、重注册/pin/compile/快照导入拒绝、checker 绑定与多版本、stats |
| `tests/v111/unit/m3_lifecycle_plugin_wrapper_test.c` | 22 checks：真实 `kplug_lifecycle.so` 经 loader 装载、描述符/符号（入口函数调用）、configure 前 fail-closed、完整 task→stop→drain→destroy、guard hold/query/release、重载新生命周期、缺 gate init fail-closed |
| `tests/v111/negative/neg_m3_lifecycle_*.c`（11 个）+ `neg_m3_lifecycle_retire_util.h` | 精确拒绝 + 侧效果断言（见 §4.3） |
| `tests/v111/adversarial/adv_m3_lifecycle_guard_invariants.c` | 13 checks：guard 参数/容量/重复释放/残留 hold/PLUGIN 查询匹配 provider hold/并发 hold/release 计数 |
| `tests/v111/adversarial/adv_m3_lifecycle_state_invariants.c` | 23 checks：probe/observe 重入证明锁外、重复 probe 谎报不 DRAINED、坏 probe fail-closed、END 冲突调用原子无部分变更、FAILED/TERMINAL 状态机、单主 transfer 拒绝 |

## 2 关键实现与裁定口径

### 2.1 生命周期编排（`kernel/lifecycle.h`）

- **不另造状态机**：所有 Cell 状态迁移调用 `lvmps_cell_core_transition`；未知 Cell 映射 `E_STALE_HANDLE/HANDLE_STALE/lifecycle.unknown`，CellCore 迁移错误按头传播（或映射为 `E_NOT_READY|E_DRAINING|E_DESTROYED + lifecycle.phase`）。
- **任务**：`create_task` 校验 parent 为 READY/RUNNING、受限模式不升级（`E_OUT_OF_SCOPE + MODE_VIOLATION + lifecycle.scope`）、字段/列表/证据/期限合法性；在 parent 下建子 Cell（继承 `image_ref`、独立 `quota_source/quota_units/max_inflight`、独立 effect 域/停止/退役），经 CREATED→LOADING→READY（需 `activate` 才 RUNNING）。`task_set_id` 仅作独立授权/任务集引用记录，不继承父授权。事件 `TASK_CREATED` + `REAUTH_REQUIRED`（`NEW_GENERATION|CHILD`）。
- **activate**：严格 READY→RUNNING；其他状态 `E_NOT_READY/NOT_READY/lifecycle.phase`；事件 `ACTIVATED`。
- **revise_plan**：要求 `LV_TASK_FLAG_DYNAMIC_EXPANSION`、READY/RUNNING、`new_plan_version` 严格更大；只允许增加 service/effect/quota/child；重复/未知 service、保留 effect 位、非本任务直接子 Cell、重复/超额 child、quota 溢出均在变更前拒绝（`E_TYPE_MISMATCH|E_OUT_OF_SCOPE + lifecycle.plan`）；失败无变化；成功写 PLAN_REVISED 事件。API 无“降额/移除”字段，删除/降低限制无法表达（保留位/重复/非子/版本不增等构成非法修订的拒绝面）。
- **stop 四事实**：`request_stop` 对 READY/RUNNING 转 DRAINING 发 `STOP_REQUESTED`+ `ADMISSION_CLOSED`；对 DRAINING/DRAINED 幂等（仅 `STOP_REQUESTED`，累计 cancel/withdraw 事实）；DESTROYED → `E_DESTROYED/lifecycle.phase`，FAILED/CREATED/LOADING → `E_NOT_READY/lifecycle.phase`。`work_stopped` 恒 0；`admission_closed/cancel_requested/completion_withdrawn` 独立记录/返回。`PROPAGATE_CHILDREN` 按“owned children”（`lifecycle_owner == 当前节点`）递归关闭子域，发 `PARENT_STOP|CHILD` 事件（子域 READY/RUNNING→DRAINING；已 DRAINING/DRAINED 仅记录/事件）。`children_stopping` = 被传播后处于 DRAINING 的直属 owned 子域数。
- **drain**：仅 DRAINING→DRAINED 或对 DRAINED 幂等；要求 probe 可用（缺失/失败/坏 struct_size → `E_NOT_READY/E_TYPE_MISMATCH + lifecycle.probe`，或保留 probe 错误 status）；`in_flight=max(CellCore, probe)`、`pending_writes`、`background` **三类全零**才转 DRAINED（m3-verifier 与 lead 对齐裁定，亦为冻结头原文）；`active_children`、`pending_end_items=max(probe, 内部未终态 END 项)`、`refs` 只作报告计数与 reasons 位，不阻断 DRAINED，但令 `ready_to_destroy=0` 并在 destroy 时阻断。未完成返回 `LV_OK + DRAINING + reasons + counts`，不计错误；超时/静默/取消不构成排空。DRAINED 事件仅在真正转换时发一次；`evidence` 优先取 probe 证据，否则取请求证据。
- **fail**：非终止 Cell → FAILED（CellCore 合法边；DESTROYED → `E_DESTROYED`）；FAILED 重复调用幂等（不重复事件/计数）；发 `FAILED` 事件；若配置 `faults`，追加 `EFFECTIVE/TERMINATE` 故障事实（故障日志满不改变 fail 结果，置 `LV_DIAG_FLAG_FAULT_UNRECORDED`）。
- **destroy**：仅 DRAINED 或 FAILED（FAILED 需 settled/takeover evidence，缺失 → `E_DRAINING/NOT_READY/lifecycle.drain`）；probe 必需；有未终态 END 项（PENDING/REFUSED/RESIDUAL）→ `E_DRAINING/NOT_READY/lifecycle.end`；probe 的 pending_writes/background/refs、CellCore in-flight、非终止子 Cell → `E_DRAINING/lifecycle.drain`；随后由 CellCore 迁移 DESTROYED 并传播其错误；DESTROYED 吸收（再 stop → `E_DESTROYED/lifecycle.phase`、再 destroy → `E_DESTROYED/lifecycle.phase`、drain → `E_NOT_READY/lifecycle.phase`）；发 `DESTROYED`（`TERMINAL` 标志）。
- **同代 transfer**：`from_owner` 必须等于当前 owner（否则 `E_OUT_OF_SCOPE/OUT_OF_SCOPE/lifecycle.owner`）；`to_owner` 必须为不同存活 Cell（未知 → `E_STALE_HANDLE/HANDLE_STALE/lifecycle.transfer`；非存活/与 from 相同/与 cell 相同 → `E_OUT_OF_SCOPE/lifecycle.transfer`）；双方 confirm op 与 evidence 必填（缺失 → `E_DRAINING/NOT_READY/lifecycle.transfer`）；若存在 in-flight/pending writes/background/refs → 需 `LV_TRANSFER_PENDING_OBLIGATIONS`，active children → `LV_TRANSFER_CHILDREN`，未终态 END → `LV_TRANSFER_END_ITEMS`，且带任一 LV_TRANSFER_* 标志时需主证据；缺失 → `E_DRAINING/NOT_READY/lifecycle.transfer`（不丢责任、不变更 owner）；probe 已配置但失败 → fail-closed 返回 probe 错误。成功：owner 表更新（previous_owner/owner_gen++/last_op/since），身份/代际/映像不变，无双主；发 `OWNER_TRANSFERRED` + `REAUTH_REQUIRED`（`SAME_GENERATION`，old/new owner 填充）；不触碰槽位/服务权；`LV_TRANSFER_EFFECTS` 接受且要求证据，但本服务无效果台账，故不作为必要标志（见 §5）。新代/新映像由新 Cell 表达（create_task 发 `TASK_CREATED|REAUTH_REQUIRED`）。
- **事件观察**：`observe` 在状态提交并释放服务锁后调用；probe 在锁外调用后重新加锁复核；测试通过回调内重入 `stats()` 验证无锁（若持锁会死锁/超时）。observe 不改变任何判定/状态。

### 2.2 两阶段 END

- `end_begin`：校验 cell 存在且非 DESTROYED（DESTROYED→`E_DESTROYED/lifecycle.phase`；FAILED/CREATED/LOADING→`E_NOT_READY/lifecycle.phase`）；item_count 1..32；每项：`item_id` 非零 END 内唯一、`op` 非零 END 内唯一、恰一动作（RELEASE/TRANSFER/POOL）、保留 flag 拒绝；RELEASE 不得带 receiver/pool 字段；TRANSFER 需不与 cell 相同的存活（READY/RUNNING）receiver + 非零 receiver_confirm_op + receiver evidence；POOL 需非空 pool_key（记录 pool_gen，允许 0）；冲突在产生效果前拒绝（`E_TYPE_MISMATCH|E_OUT_OF_SCOPE + lifecycle.end`，`end_conflicts++`），Cell 状态/END 表无变化。成功：cell READY/RUNNING→DRAINING（已 DRAINING/DRAINED 保持），写 END 意图 `DECLARED`、冻结 items（PENDING），`cleanup_ref=end_id`，不执行资源动作；发 `END_ISSUED`（若发生转换另发 `ADMISSION_CLOSED`）。允许同一 Cell 上有多个 END（`item_id` 仅 END 内唯一；“新 END/pool_gen 独立”）。
- `end_finish`：END 已 TERMINAL 时做幂等/冲突核对（逐项 state/action/op/evidence 相同→LV_OK；不同→冲突），即使 Cell 已 DESTROYED 亦可重放同一结果；非 TERMINAL 时要求 Cell DRAINED（否则 `E_NOT_READY/lifecycle.phase`）。逐项结果校验结构/action/op/item 存在；terminal 态必须与动作一致（RELEASE→RELEASED、TRANSFER→TRANSFERRED、POOL→POOLED）且带终态证据；residual 态 REFUSED/RESIDUAL/PENDING 允许；对已终态/已 residual 项只有完全相同结果才幂等，否则冲突；整个调用在私有副本上处理，任一冲突则本次不落任何部分变更（对抗测试覆盖）；状态机：全终态→TERMINAL（terminal_at 非零、`END_TERMINAL` 且 `TERMINAL` flag、`end_terminals++`）；有 REFUSED/RESIDUAL→FAILED（保留责任，终态记录可查，之后无法转 TERMINAL）；其余有终态→FINALIZING；全 PENDING→DECLARED。END TERMINAL ≠ 释放：Cell 仍 DRAINED，需另调 destroy；未终态 END（含 refused/residual）阻断 destroy。
- `get_end`：未知 end_id → `E_STALE_HANDLE/HANDLE_STALE/lifecycle.unknown`；记录（含 items/计数/cleanup_ref/receiver/pool_key/pool_gen/evidence）保留可查。

### 2.3 retire guard（`retire.h` MPS-45）

- hold：holder 必须是 CellCore 中存在的 Cell（格式坏→`E_INTERNAL/retire.args`；未知→`E_STALE_HANDLE/HANDLE_STALE/retire.hold`）；op/evidence/count>=1 校验；target 按 kind 完整校验（TYPE pin、CHECKER id/hash/version、AUTH/DISPOSAL provider id/hash/version(+load_id/cell)、PROTOCOL_IMPL hash/version/load_id/cell、PLUGIN load_id 或 cell）；id/hash 给零时按 id 计算，给了但不匹配拒绝；容量（max_holds / max_holders）→ `E_POOL_FULL/CAPACITY/retire.capacity`。
- query：按 kind 对“已提供 selector 字段”匹配；TYPE/CHECKER/provider/protocol 支持完整或部分 selector（未提供字段不参与匹配）；PLUGIN 查询匹配 load_id 或 target.cell 相符的**任意 kind** hold（因此 auth/disposal provider hold 会阻断 unload_checked），by_kind 给出各 kind 的 refs 汇总；全零查询返回空集 LV_OK。
- release：一次性；未知/重复/零 id 拒绝（零→`E_INTERNAL/retire.args`；未知/重复→`E_STALE_HANDLE/HANDLE_STALE/retire.hold`，stale_rejects++）；不误清其他 hold；holder 销毁后残留 hold 继续计数（对抗测试覆盖）。
- stats：live_holds/live_holders/holds/releases/rejects/stale_rejects/capacity_rejects。
- 独立实例：guard 与 lifecycle 服务由 wrapper init 各自创建、各自 configure（ctx 独立），retire 请求携带调用方已 configure 的 guard 指针。

### 2.4 type/checker retire 与 tombstone（`kernel/retire.h`；`kplug.type_system` 扩展）

- `retire_type`：未知→`E_OUT_OF_SCOPE/MISSING_COVERAGE/retire.unknown`；base/kernel 材料（origin BASE_ROOT / base catalog / base id）→`E_OUT_OF_SCOPE/OUT_OF_SCOPE/retire.kernel_material`；current（REGISTERED）→`E_NOT_READY/NOT_READY/retire.current`（须先 supersede）；guard 缺失→`E_NOT_READY/NOT_READY/retire.guard`（不调用 guard）；guard 查询 live_refs>0→`E_DRAINING/NOT_READY/retire.refs`（report.live_refs，无 tombstone）；否则写内存 tombstone，`types_retired++`，将匹配该 type 版本的 VALID 视图标 STALE（gate 后续 `E_CONSTRAINT_CHANGED`，不复活）；记录保留供审计。
- `retire_checker`：未知→retire.unknown；base checker（origin/flags/`base.checker.` 前缀）→retire.kernel_material；live refs→`E_DRAINING/retire.refs`；仍被任何**未退休** type 注册绑定（含 SUPERSEDED 未退休）→`E_DRAINING/retire.type_binding`（report.type_bindings）；否则 tombstone，`checkers_retired++`。只匹配精确 (checker_id, version)，其他版本/类型/旧 pin/旧视图不受影响。
- 幂等：已 tombstone 再 retire → `LV_OK + ALREADY_RETIRED + tombstone=1`，不改变状态，`already_retired++`。
- 不可复活：`register_type/register_checker` 同 (id,version) → `E_OUT_OF_SCOPE/OUT_OF_SCOPE/retire.retired` 且 `resurrect_rejects++`（同内容重注册亦拒）；`verify_type_pin` → 同错误；`compile_check_view` → 同错误；`revalidate_check_views` 将已退休 type 视图标 INVALID；`import_snapshot` 含被退休 (id,version) → 同错误（D-4：M3 内存语义；M6b 结构层持久 retirement record 另属）；`get_type` 仍可读历史记录；`get_current_type` 仅当前版本；多版本并存（退休 v1 不影响 v2/pin/view）。
- `get_retire_state`：暴露 kind/retired/registered/current/live_refs/retired_at；`live_refs` 为最近一次 retire 请求从 guard 观测并缓存的数值（guard 无状态查询入口，无法实时回查；初值 0；文档化）；`stats` 暴露全部计数。
- 基线与 M2 兼容：tombsone 检查仅在命中时生效；未退休对象的注册/快照/视图/重验语义不变（M2 测试在共享树中仍由官方 v111-test 复跑）。

### 2.5 ABI / 错误映射 / 入口约定

- 输入结构 `struct_size` 必须等于当前大小；输出结构接受 0 或当前大小；reserved/非零 flags 按头拒绝；`lv_evidence` 校验 kind 闭集、len>0 需 data、reserved=0。
- 详细 token：`lifecycle.{args,unknown,phase,scope,probe,drain,owner,transfer,end,plan,capacity}`、`retire.{args,unknown,hold,refs,type_binding,current,retired,kernel_material,guard,capacity}`（`lifecycle.stop` 当前未使用；stop 非法参数归 `lifecycle.args`，状态违规归 `lifecycle.phase`）。
- 与 oracle/头注释的显式裁定（已与 m3-verifier 对齐并获接受）：

  | 场景 | 实现 |
  |---|---|
  | get_task 非 task Cell | `E_OUT_OF_SCOPE / OUT_OF_SCOPE / lifecycle.phase` |
  | stop on DESTROYED | `E_DESTROYED / NOT_READY / lifecycle.phase` |
  | drain 非 DRAINING | `E_NOT_READY / NOT_READY / lifecycle.phase`（含 FAILED/DESTROYED） |
  | destroy 于 DRAINING 等 | `E_NOT_READY / NOT_READY / lifecycle.phase` |
  | transfer receiver 未知 | `E_STALE_HANDLE / HANDLE_STALE / lifecycle.transfer` |
  | 事件 | create 发 TASK_CREATED+REAUTH_REQUIRED；transfer 发 OWNER_TRANSFERRED+REAUTH_REQUIRED（均 SAME_GENERATION；不发可选的 OWNER_TRANSFER_PENDING，因双确认一次完成、无暴露 pending 态） |
  | 入口符号 | 所有 kplug ops 符号为零参入口函数（M1 约定）：loader resolve 后必须调用再取 ops；本 lane 的 kplug_lifecycle/kplug_type_system 已按此导出，并已提醒 m3-verifier 修正其 `m3_services.c` |

### 2.6 RESERVED_MASK 修正（lead 指令）

- 修复点：`lifecycle_control.c`（stop/transfer flags）、`lifecycle_end.c`（end item flags）、`lifecycle_task.c`（task spec flags），以及同 lane 全部 `*_RESERVED_MASK` 复核：统一为 `(x & *_RESERVED_MASK) != 0` 拒绝保留位。
- 测试：合法 flags 通过（STOP `CANCEL|WITHDRAW_COMPLETION|PROPAGATE_CHILDREN`、TASK `DYNAMIC_EXPANSION|SOLIDIFIED_TEMPLATE`、END item `POOLABLE`、TRANSFER 各有效位）；保留位 `0x80` 分别被 stop/create_task/end_begin/transfer 以 `E_INTERNAL/lifecycle.args` 或 `E_TYPE_MISMATCH/lifecycle.end` 拒绝且无状态变化。

### 2.7 与类型系统/元加载器/其他 lane 的边界

- 不 include M4/M6b 头、不改 M1/M2 冻结头、不改 `kernel/type.h`；retire 通过 `kernel/retire.h` 冻结契约暴露。
- `lvmps_meta_loader_ext_ops_v1`（get_hook_ops/unload_checked/resolve_symbol）由 m3-protocol 在 `kplug.meta_loader` 实现；本 lane 只提供 guard 的 PLUGIN 查询语义（匹配 provider/plugin hold）与 type retire，供其衔接。
- 协议/装配/槽位/交接服务属 m3-protocol/m3-slots；本 lane 仅补充确认：transfer 不触碰 slots（P06 交叉观察服务绑定不变）。

## 3 MPS 覆盖（契约/实现面；不关闭 G 门）

| 要求 | 本 lane 落点 | 仍属他人/后续 |
|---|---|---|
| MPS-01 任务与固化插件共享契约 | task 子 Cell/TaskPlan、独立 task_set_id/quota/effect 域/停止/退役、plan 版本与纯增量修订、activate、stop/END；`SOLIDIFIED_TEMPLATE` flag 接受并记录 | 固化模板注册/实例化、旧授权/额度不继承的执行与证据、真实授权（M1/M4/M5） |
| MPS-10 退出期可追溯 | 排空/END 旧代引用/子域终态不复活、destroy 前未终态 END/子域阻断、retire 引用保护 | D/R/V 视图、服务解析、增量刷新（M5） |
| MPS-11 交接单一准入代 | transfer 单主、同一代身份保持、pending/END/children 显式移交、服务权不随生命周期转移 | 槽位/交接 fence/commit（M3.B）、并发压力（M8） |
| MPS-25/26/27/30 | 生命周期作为 kplug.lifecycle C 插件装载（真实 .so 经 loader）；不新增固定点 | 协议系统/元协议/装配/槽位实现（M3.A/B）、M6c 内核替换 |
| MPS-45 统一生命周期与内核/半内核角色 | 共用 CellCore 八态；retire guard 引用保护；checker/type tombstone；被绑定/引用拒绝；base 材料不可用户 retire；多版本并存；未引用可 unload（配合 meta_loader ext）；tombstone 阻断重注册/pin/compile/import | 卸载受引用插件实跑（m3-protocol `unload_checked`）、内核更新崩溃/回滚与持久 tombstone（M6b/M6c）、跨进程/插桩 |
| MPS-47 交接类型/检查/授权兼容 | 生命周期侧提供同代 transfer/事件/retire 保护与 tombstone 视图失效 | 交接 revalidate/类型/授权服务注入（M3.B/M4） |

## 4 验证证据

环境：WSL Ubuntu（GCC 11.4.0，C17，`-Werror` 全套 flags），仓库根 `/mnt/c/Users/xingg/Desktop/lv-MPS`，独立构建目录 `/var/tmp/lv-mps-m3c`（未使用仓库内构建产物；未提交）。

### 4.1 编译与构建

| 命令 | 结果 |
|---|---|
| 逐文件 `cc <V111_CFLAGS> -fsyntax-only -Iinclude -Isrc/v111 -Iexternal/level-cic-kernel/src <file>`（本 lane 全部新/改 .c） | 全部 0 告警 |
| `make BUILD=/var/tmp/lv-mps-m3c v111-build v111-plugins`（01:57 复核） | **成功**：`liblvmps_v111.a` + 10 个 kplug（含 `kplug_lifecycle.so`、`kplug_type_system.so`）+ 8 个示例 .so；期间修复 `lifecycle_control.c` maybe-uninitialized 与 `retire_guard.c` unused-function |
| 本 lane 测试目标 `make -j4 LV_MPS_INTERNAL=1 BUILD=/var/tmp/lv-mps-m3c <targets>` | unit/negative/adversarial 全部构建成功 |

> 注：构建锁在本 lane 收尾期间被其他 lane 的 `_v111_test`/`_v111_lib` 长时占用，`make v111-test` 多次锁超时（180s）；共享树曾出现其他 lane 的瞬时 WIP 编译错误（如 `binding_codec.c`，随后由对方修复）。本 lane 自身源文件在共享树当前 HEAD 状态下可编过；官方全量 `v111-test` 结果以 lead/m0-contract 统一复跑为准（见 §4.4）。

### 4.2 本 lane 测试（全部通过）

命令：`LVMPS_V111_KPLUG_DIR=/var/tmp/lv-mps-m3c/v111/kplug LVMPS_V111_BUILD_DIR=/var/tmp/lv-mps-m3c/v111` 逐个运行二进制；完整日志 `/tmp/m3c-mylane-tests.log`（WSL 临时路径，可复跑）。

| 套件 | 结果 |
|---|---|
| unit/m3_lifecycle_core_test | `passed=57 failed=0`，exit 0 |
| unit/m3_lifecycle_end_transfer_test | `passed=61 failed=0`，exit 0 |
| unit/m3_lifecycle_retire_test | `passed=42 failed=0`，exit 0 |
| unit/m3_lifecycle_plugin_wrapper_test | `passed=22 failed=0`，exit 0 |
| adversarial/adv_m3_lifecycle_guard_invariants | `passed=13 failed=0`，exit 0 |
| adversarial/adv_m3_lifecycle_state_invariants | `passed=23 failed=0`，exit 0 |

覆盖要点（对应 O6/O7）：任务/计划字段、父状态/CREATED、mode 升级、activate、get_task 非 task、revise 合法/版本不增/重复 service/保留 effect/非子/重复子/无动态标志；stop 四事实、重复 stop、传播子域、合法/保留 flags；drain 三类阻断、refs 不阻断但阻断 destroy、probe 缺失/错误/坏 struct_size、重复 drain；fail 幂等/故障事实、FAILED 缺证据 destroy 拒绝/带证据成功、DESTROYED 吸收；END 两路径（先 drain 后 begin／先 begin 再 drain）、部分/终态/refused/residual、重复幂等/冲突、冲突原子性、END≠释放、未终态 destroy 拒绝、多 END/pool_key/pool_gen；transfer 成功/第二次/错误 owner/未知/自/死 receiver/保留 flag/pending 未带标志与证据/全标志+证据、owner 单主/gen/身份保持/事件；guard 空查询/多持有者/容量/重复释放/残留 hold/holder 销毁/PLUGIN 匹配 provider hold/并发 hold-release；retire base/current/unknown/no-guard/refs/tombstone/幂等/重注册/pin/compile/视图重验/快照不复活/多版本/checker 绑定与 refs/统计。

### 4.3 负例（精确拒绝 + 零侧效果；运行器协议）

每个文件首行 `/* LVMPS-NEG: reason=<R> exit=1 side_effect=0 */`；正常退出、exit=1、stdout 末行 `LVMPS-NEG-RESULT exit=1 reason=<R> side_effect=0`，并内部断言目标状态/副作用未变：

| 文件 | reason | 断言要点 |
|---|---|---|
| neg_m3_lifecycle_mode_escalation | E_OUT_OF_SCOPE | MODE_VIOLATION/lifecycle.scope；无子 Cell/任务创建，parent 仍 RUNNING |
| neg_m3_lifecycle_drain_no_probe | E_NOT_READY | lifecycle.probe；Cell 仍 DRAINING、无 END 项 |
| neg_m3_lifecycle_end_not_drained | E_NOT_READY | lifecycle.phase；END 仍 DECLARED、item 仍 PENDING |
| neg_m3_lifecycle_destroy_pending_end | E_DRAINING | lifecycle.end；Cell 仍 DRAINED、END 仍 DECLARED |
| neg_m3_lifecycle_stop_destroyed | E_DESTROYED | lifecycle.phase；Cell 仍 DESTROYED |
| neg_m3_lifecycle_transfer_unsettled | E_DRAINING | lifecycle.transfer；owner/gen 不变 |
| neg_m3_lifecycle_end_conflict | E_TYPE_MISMATCH | lifecycle.end；Cell 仍 RUNNING、无 END 记录 |
| neg_m3_lifecycle_retire_base | E_OUT_OF_SCOPE | retire.kernel_material；base 仍 current、无 tombstone |
| neg_m3_lifecycle_retire_current | E_NOT_READY | retire.current；仍 current、无 tombstone |
| neg_m3_lifecycle_retire_refs | E_DRAINING | retire.refs；live_refs=2、retired=0 |
| neg_m3_lifecycle_tombstone_resurrect | E_OUT_OF_SCOPE | retire.retired；历史记录仍在、types_retired=1、resurrect_rejects=1 |

实跑：11/11 均 `rc=1` + 约定 result 行（日志见 §4.2 同文件）。

### 4.4 共享树官方入口

- **官方运行器对本 lane 测试的复核**：在独立构建目录已编出本 lane 所有测试二进制后，直接用 `python3 scripts/run-v111-tests.py --suite all --build /var/tmp/lv-mps-m3c/v111 --timeout 60` 运行（不重新编译；日志 `/tmp/m3c-runner.log`）。本 lane 17 项全部 PASS：unit 4/4、negative 11/11（逐项核对约定退出码/reason/side_effect=0）、adversarial 2/2；该次日志中其余 lane 的 FAIL 均为该私有构建目录中“binary missing”（只构建了本 lane 二进制），不是测试失败，也不计为通过。
- **完整 `make v111-test` 的锁竞争**：本 lane 收尾期间构建锁被其他 lane 的 `_v111_harness`/`_v111_lib`/`_v111_test` 长时占用（`[lock] timeout after 180s`，另有排队进程等待 900s 锁），多次尝试未能取得锁；未把超时计为通过。为避免同目录并发写，本 lane 以 `make -j8 LV_MPS_INTERNAL=1 BUILD=/var/tmp/lv-mps-m3c _v111_test` 在私有目录直接执行全量目标（等价于 `v111-test` 内部目标，仅不取构建锁；日志 `/tmp/m3c-internal-test.log`）：
  - `[contract-check] PASS: 143 checks`；`[headers] PASS: 41 public headers`；
  - `[run-v111-tests.py] summary suites=unit:73/73,negative:147/153,adversarial:43/46 total=272 passed=263 failed=9`；
  - 本 lane 17 项全部 PASS（4 unit + 11 negative + 2 adversarial，逐项见日志）；
  - 9 个 FAIL 均为 **m4 测试二进制缺失**（`binary missing`：`neg_m4_*` 6 项、`adv_m4_*` 3 项；这些源文件在本轮 `make` 解析后才落盘/未纳入本次构建），**无任何已构建测试失败**；M1/M2/M3/M7 既有测试（unit 73/73、其余 negative/adversarial）全部 PASS。
  - 因此本 lane 的 type tombstone 钩子未破坏 M2 类型注册/快照/视图/重验测试；完整的官方加锁 `v111-test` 仍以 lead/m0-contract 锁空闲时复跑为准。m3-verifier 的 P06/P07 真实 ABI 签收另行进行。

## 5 未覆盖 / 限制 / 风险（显式保留）

1. **M4 授权连续性**：transfer 仅记录/发事件（REAUTH_REQUIRED），不校验/迁移授权结构；同代独立授权延续、父委托失效、新代重签均由 M4 完成。`lv_task_spec.task_set_id` 仅记录，不授予权利。
2. **效果台账**：生命周期服务没有效果记录表，`LV_TRANSFER_EFFECTS` 只接受并在带该标志时要求证据，不作为必要标志；pending_writes/background/in-flight/refs 归入 `LV_TRANSFER_PENDING_OBLIGATIONS`。真实效果转移属 M4/M6a。
3. **END receiver 存活口径**：实现接受 READY/RUNNING；DRAINING/DRAINED receiver 视为非存活而拒绝（如需“已排空但尚未销毁接管”需契约/裁定明确）。
4. **END 多 END 语义**：允许同一 Cell 多个 END（item_id 仅 END 内唯一）；未跨 END 追踪同一资源持有关系，跨 END 的同一 holding 冲突由调用方/资源层保证（头注释仅要求 END 内唯一）。
5. **get_retire_state.live_refs**：为最近 retire 请求观测到的缓存值（guard 无无状态查询绑定），释放 hold 后不会自动刷新；权威实时值以 guard query/retire report 为准。
6. **旧 pin 语义**：verify_type_pin 对已退休版本一律 `retire.retired`（按头“不得新 pin”与 oracle R10）；无法区分“退休前已存在的 pin 对象”，由于 retire 要求无 live refs，退休后旧实例不应存在。
7. **持久 tombstone**：仅内存；M6b 结构层 retirement record 持久化并在快照导入后应用（D-4）；M3 内存 tombstone 已拒绝导入含被退休版本。M6c 内核更新/回滚路径未实现。
8. **并发与故障**：单元/对抗为单进程确定性 + 小规模并发（guard 并发 hold/release）；未做 TSan/ASan、崩溃/断电/跨进程压力（M8）；`destroy` 的 probe 快照与 CellCore 计数为“probe 后重新加锁复读”的同步边界，未做回调与锁的原子联合采样（受外部回调模型限制）。
9. **容量/上限**：`max_tasks/max_transfers/max_ends` 上限 1024/512/512，guard 4096；stop 记录动态扩容至 4096；超限 fail closed，未做压力耗尽后的回收（服务生命周期内表不回收，任务/END 记录保留供审计；依赖 CellCore 槽位上限自然约束）。
10. **未直接验收**：未跑 `v111-test` 全量（锁竞争）；未运行 m3-verifier P06/P07（对方进行中）；未验证 M6b 持久 retirement record 与 M4 绑定方 hold 实跑；未修改 README/harness/contract_check（lead/task-42 统一整合）。
11. **`LF_TRANSFER_EFFECTS` 与 EFFECTS 证据**：见 2；`lifecycle.stop` token 未使用（stop 非法参数/状态分别归 args/phase）。

## 6 协调记录

- **lead**：批准扩展写区（`type_system.c`/新增 `type_retire.c`/internal type 声明/`kplug_type_system.c`；meta_loader ext 归 m3-protocol）；要求修 RESERVED_MASK、清编译告警、补测试、跑 v111-test 并回报；已回报构建恢复与测试进展（后续以本报告为准）。
- **m3-verifier**：确认 drain 三类裁定、END 两条路径、错误映射/事件口径、retire 口径、base 判定；提醒并获其修正 `m3_services.c` 的 ops 入口函数调用（resolve 后必须 call entry）；P06/P07 已按其口径编写，待真实 ABI 运行结果。
- **m3-protocol**：确认写区互斥（我不改 kplug_meta_loader/meta_loader）；meta_loader ext 归其实现；kplug.lifecycle/kplug.type_system 入口函数约定一致；其构建锁排队与本 lane 独立构建目录互不干扰。
- **m0-contract**：已告知构建恢复与 RESERVED_MASK 修复；后续由 task-42 统一 README/harness/contract_check/全量复跑。
- **m3-slots**：无写区/实现交集；transfer 不动槽位（P06 交叉观察）。

## 7 交付清单（文件）

- 源码：§1.1、§1.2 所列文件。
- 测试：§1.3 所列 6 个可执行测试源 + 2 个测试头 + 11 个负例文件。
- 本报告：`audit/implementation/v111-m3-lifecycle-report.md`。
- 未提交；未改公共头/Makefile/scripts/harness/旧树/external/D13。

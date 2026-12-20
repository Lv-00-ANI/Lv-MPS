# WP-06 独立 oracle（C1 / gate-origin 全字段 fault observer）

来源（按权威顺序）：用户当前任务指令；D13 v1.11 §8.7/§9.5/§10.3/§12.5；P-013 D3/D7；
冻结公共头 `include/lvmps/kernel/fault.h`、`include/lvmps/kernel/gate.h`；
`audit/implementation/v111-m10-decisions.md` L0-M10-02；
`audit/implementation/v111-m10-contract-review.md` D-2/D-3；
`audit/implementation/v111-m10-gap-plan.md` WP-06。
oracle 不取自实现测试/实现的预期表；探针只链接构建产物并从公共 ABI 观察。

## O1 观察者配置与不可变性

- `lv_gate_config.fault_observer` 在 gate create 一次配置；非 NULL 时
  `api_version==LVMPS_FAULT_OBSERVER_API_VERSION(1)`、`struct_size==sizeof(lv_fault_observer)`、
  `observe!=NULL`，否则 create 返回 `LV_E_INTERNAL`、`*out==NULL`、arena 零分配。
- NULL observer 合法 = 显式最小回退。
- 无 setter/remove/disable/suppress/replace API；observer 不是 `lv_gate_hook_kind`；
  create 后改写调用方 observer 结构体、添加用户 hook 都不能抑制/替换 observer。
- 公共头与 `liblvmps_v111.a` 导出符号无 observer/fault 删除/清除/抑制/允许 API。

## O2 失败路径与成功热路径

- 触发事件仅两类：admission 拒绝（phase BLOCKED，containment 已在前：无 ticket、
  无预留、target 不调用）与 UNKNOWN 结算（phase UNKNOWN；in-flight/预留释放、
  ticket SETTLED、责任保留）。成功 admit / finish / invoke 不调用 observer。
- observer 在 gate 锁外、containment 已固定后同步调用；observer 内调用
  `lvmps_gate_stats` 可观察到 rejected=1（拒绝时）或 finished=1/in_flight=0（UNKNOWN 时）。
- 并发证明：observer 回调阻塞期间，另一线程在同一 gate 完成合法 admit+finish；
  回调内看到 `other_done_at_observe=1` 且无超时。
- 成功热路径：有/无 observer 的 N 次 admit+finish，observer 调用=0；clock_gettime、
  pthread_mutex_lock/unlock、malloc/calloc/realloc/free 计数相等（零额外成本）；
  gate 成功路径无 arena 增长、无最小日志写入。
- 一事件一事实：observer 返回 LV_OK 时 gate 不写最小日志；`fault_full_emits++`。

## O3 BLOCKED 全字段事实（observer 收到）

- struct_size=sizeof(lv_fault_fact)、record_version=2、flags=0、reserved*=0；
- phase=BLOCKED、effect_state=NO；
- default_action=actual_action=BLOCK（冻结头 gate-origin 字段口径）、fallback_used=0；
- mode=request.mode（非法/结构拒绝时 RESTRICTED）；
- reason=拒绝原因（闭集）；category 取该 phase 下默认表为 BLOCK 的最佳类别；
  决定 hook 时：CHECK→CHECK_REJECT、AUTH→AUTH_DENY、DISPOSAL→DISPOSAL_PLUGIN_FAILED；
  无决定 hook 且因缺 checker→CHECK_REJECT/reason CHECKER_UNAVAILABLE；
  缺 auth→AUTH_DENY/reason AUTH_MISSING；缺 disposal→DISPOSAL_PLUGIN_FAILED/reason
  DISPOSAL_UNAVAILABLE；mode 违规→MODE_VIOLATION；
  其余结构/版本等拒绝须满足 `default_table(category,mode,BLOCKED)==BLOCK`
  （L0-M10-02 折中，不要求 unavailable 类别名，精确 cause 在 reason/detail）。
- fault_id=related_fault_id=0（由服务赋值）；boot_generation/occurred_at 为 gate
  失败路径单调钟（同一 boot，ns>0）；subject=domain=actor；task=0；
  execution_generation=actor.generation；op=request.op（无效则 0）；commit_ref=0；
  boundary/rule/type/checker/constraint/auth/effect/disposal/outbox/pending refs=0；
  affected_inflight=gate 当时 in_flight；affected_outbox=pending=0；
  disposition_plugin_id_hash/version/path/api = 决定 hook 的 id_hash/version/path/gate hook API
  （无 hook 时全 0）；evidence = 决定 hook 证据的有界拷贝（kind 闭集、len≤256、
  非空 data、reserved=0、digest=FNV，指针不借用调用方）；否则空；
  component_id_hash=FNV(out_diag.component)、component_version=out_diag.component_version；
  detail=既有稳定 location token（非空；detail_hash=FNV；与 out_diag.location 一致）。
- 原 err/diag.status/diag.reason/diag.location 不被 observer 影响；out_diag.flags=0。

## O4 UNKNOWN 全字段事实

- phase=UNKNOWN、reason=UNKNOWN_OUTCOME、category=EFFECT_UNKNOWN、
  effect_state=UNKNOWN、default=actual=PENDING、fallback_used=0、flags=0；
- mode=ticket.mode；subject=domain=actor；task=0；execution_generation=actor.gen；
  op=ticket.op；commit_ref=ticket.ticket_id；
- affected_inflight=结算释放后的 in_flight（仅剩其它在途）；affected_outbox=pending=0；
- evidence=report.evidence 的有界拷贝（kind/version/flags 保留，reserved=0，len≤256，
  data 拷贝，digest=FNV）；disposition_plugin_* 全 0；component/detail 同 O3
  （detail 与 finish 的 out_diag.location 一致）；
- fault_id=related_fault_id=0；boot_generation/occurred_at 在 finish 捕获的钟区间内；
- finish 返回 LV_OK，成功时 diag.flags=0；同 ticket 同 report 幂等且不再次调用
  observer；同 ticket 不同 report 返回 `LV_E_TYPE_MISMATCH/LV_REASON_FINISH_CONFLICT`
  且不调用 observer。

## O5 NULL/失败回退、最小日志与 stats

- NULL observer：最小 M0 记录写入 gate->faults，flags 含
  `LV_FAULT_FLAG_MINIMAL_PROJECTION(bit3=8)` 且无高位保留位；记录 phase/reason/mode/
  subject/op/subject.generation/default_disposition/actual_disposition/commit_ref
  符合事件；diag.flags 含 `LV_DIAG_FLAG_FALLBACK_USED`，不含 `FAULT_UNRECORDED`；
  `fault_minimal_fallbacks++`；不写全字段。
- 非 NULL observer 返回非 LV_OK：同上最小回退，并 `fault_observer_failures++`；
  observer 自己在 out_diag 中声称成功无效；原 err/reason/location 保留。
- observer 恢复后下一事件可全字段成功，不追加最小记录；stats 累计不串。
- 最小日志也满（M0 emit 返回错）：diag.flags 同时含 FALLBACK_USED|FAULT_UNRECORDED；
  `fault_emit_failures++`、`fault_minimal_emit_failures++`；`fault_minimal_fallbacks`
  不增（只计已写的最小记录）；既有最小记录逐字节不变；原拒绝语义/UNKNOWN finish=LV_OK 不变。
- 统计语义：`fault_full_emits` 仅 observer LV_OK；`fault_minimal_fallbacks` 仅实际写入
  的最小记录；`fault_observer_failures` 仅非 NULL observer 返回非 LV_OK
  （沿用 gate.h 字段注释 "observer returned non-LV_OK"；见 V-WP06-01 说明）；
  `fault_minimal_emit_failures` 仅最小写失败；`fault_emit_failures` 仅最小写失败。
- 注：`lv_fault_record.flags` 仅要求 MINIMAL_PROJECTION；FALLBACK_USED 是 `lv_diag.flags`。

## O6 容量预留与真实桥

- 使用内置 `lvmps_faults_ops_v1` 的真实服务与 `lvmps_gate_fault_bridge_open/init/inject`：
  `reserved_facts=R` 预留事实槽 R 与审计槽 2R（每条 full emit 需 DETECTED + 本地报告
  结果两条审计）。普通 `emit`/`append_audit` 上限分别为 `max_facts-R` / `max_audits-2R`，
  满时 `LV_E_ARENA_FULL`（事实满 reason FAULT_LOG_FULL；审计满 reason CAPACITY；
  detail `fault.capacity`）且不得占用预留槽。
- 达到普通上限后，gate-origin emit 仍可用预留槽成功写入完整事实（服务赋 fault_id，
  flags 不含 MINIMAL_PROJECTION，report 状态如实 UNRECORDED，DETECTED +
  REPORT_UNRECORDED 审计，audit sequence 1/2）；预留用尽或审计不足时 full emit 失败，
  bridge observe_failures++、gate observer_failures++ 并显式最小回退，不静默降级。
- 表格默认动作约束：gate-origin 事实必须能被真实 M6a emit 接受
  （default_action 与默认表一致、phase/effect 一致、detail≤256、evidence 合法）。
- 配置失败关闭：
  * `reserved_facts>max_facts` 或 `2*reserved_facts>max_audits` →
    `LV_E_ARENA_FULL/LV_REASON_CAPACITY/fault.capacity`；`open` 失败使 `*out_faults==NULL`、
    bridge 清零；`reserved_facts>0 && reserved_audits<reserved_facts` → `LV_E_INTERNAL/fault.args`；
  * 已追加任何 fact/audit 后配置预留 → `LV_E_NOT_READY/LV_REASON_NOT_READY/fault.not_ready`，
    计数不变，`bridge_init` 同拒绝并清零；
  * 非内置 ops 且 `reserved_facts>0` → `LV_E_INTERNAL/fault.args`；`reserved_facts=0`
    允许并转发 `ops->emit`（原样返回错误并计 observe_failures）；`fact==NULL`/
    NULL bridge/ops 参数失败关闭。
- 独立注入：公共 `lvmps_faults_ops_v1()->emit` 直接在自定义 observer 内调用；无预留时
  第二事件 emit 满 → 显式最小回退；不借内部桥。
- `ingest_minimal` 在最小日志为空时 ingested=0；全字段成功后不产生最小日志；
  最小回退后 import 也绝不覆盖既有全字段事实（按 fault_id 幂等；M0 与服务 id 命名
  空间相互独立，见残余 R-WP06-02）。

## O7 失败判定

任何用例状态非 pass、计数公式/总数不符、编译/启动失败、超时、信号、退出码非 0、
summary 缺失、冻结清单 SHA 不符，均判失败；未执行不计通过。blocked 不算通过。

# O3 — 调用门独立 oracle

- 条款：P-013 D1/D3；架构 §3.4.2、§8.1、§14.1–14.3；D13 §6.3、§16 I-C1；MPS-44/50 的 M0 基础。
- 观察面：gate 端口 + 探针自有回调/外部效果计数 + 故障存储端口 + 公开错误分类。不读门内部票据表。
- 独立状态模型：ticket ∈ {RESERVED, COMMITTED, ABORTED, SETTLED}；begin=决策+预留原子提交；commit 仅 RESERVED→COMMITTED 且恰调用一次回调；abort 仅 RESERVED→ABORTED；settle 仅 COMMITTED→SETTLED；非法转移拒绝且不产生副作用。

不变量（任一时点）：
1. `reserved ≤ quota`；`available = quota - reserved ≥ 0`。
2. 每次成功 commit 的回调调用数恰为 1；拒绝/未判定/失败不调用回调（0）。
3. 拒绝先于效果：拒绝路径 effect 计数与外部文件写入均为 0。
4. 检查+占用同一提交：quota=1、两个并发下均判定 ALLOW 的请求，恰一个 begin 成功，另一个额度类失败；不得出现两次成功/超卖。
5. 回调期间不持门内部锁：回调阻塞时，另一线程的 begin/inflight 查询在界内完成（不超时）。
6. 票据一次性：重复 commit/abort/settle 均被拒；非法转移无回调。
7. 故障满时失败关闭：故障存储满且需记录违规时，begin 返回失败关闭类错误，绝不 ALLOW；无回调、无效果。
8. 判定器 FAIL/不可用：失败关闭，不默认放行。

用例 G1–G12 见 acceptance-plan §4。`ALLOW` 路径：begin 成功、commit 回调=1、effect=1、settle 后 inflight=0。`DENY` → 拒绝类（如 EDENIED）且回调=0；`UNKNOWN` → 未判定类（EUNJUDGED）且与 DENY 可区分；decider 为 NULL/抛错 → 失败关闭。配额不足 → 额度类（ECAPACITY/EBUSY，按公开契约映射）。票据非法/过期 → 失效类（ESTALE/EINVAL）。故障满 → EFULL（或公开的 fail-closed 码；适配层映射需记录）。

无锁回调探测方法：quota=4；线程 T1 begin(cost=1) 后 commit，回调内设置"进入"标志并阻塞等待辅助线程完成一次 begin(cost=1)+settle 或 inflight 查询；辅助线程结果写入共享变量并通知 T1；T1 在超时（默认 2s，可配）内收到通知则通过。若门在 commit 持锁，辅助线程阻塞 → 超时 → 失败。附加：回调内直接重入 begin（quota 足够）须在超时内返回。超时是失败判据，不得当作成功拒绝。

并发屏障：G6 使用自定义屏障使两个 decider 均进入后同时返回 ALLOW；记录实际到达数（须=2）与赢家；若 decider 被实现串行化，屏障设超时（如 500ms）后放行并在 evidence 记录实际到达数，仍按"恰一成功/不超卖"判定；但若因持锁调用 decider 导致超时且可观察，记录为风险/失败（P-013 D1"不在锁内调用任何插件/解释器/桥"）。

变异对照（模型）：`gate_deny_callback`、`gate_unknown_allow`、`gate_double_reserve`、`gate_lock_in_callback`、`gate_ticket_reuse`、`gate_settle_leak`、`gate_fault_missing`、`gate_fault_full_allow`；要求均被检出。

未覆盖：与真实授权/类型/检查/配额/模式绑定的集成（M1+）；跨进程/远程门；回调崩溃/超时后的责任与故障事实（M6a）；性能分位（MPS-17 完整验收）。

## 公共契约对齐（2026-12-18）

真实 ABI（`kernel/gate.h`）为 `lvmps_gate_create` + `add_hook` + `set_versions` + `admit` + `invoke`/`finish` + `stats`，与抽象端口（begin/commit/settle）的映射及必须新增的真实用例：

| 契约点 | 独立判据 | 抽象端口现状 |
|---|---|---|
| 拒绝零回调/零预留 | 失败 admit 或 invoke 失败时 target 不调用；reserved/in_flight 归零 | G2/G3/G4/G10 已覆盖 |
| 检查+占用同提交 | hook 在锁外评估；hook 内调用 `set_versions` 改版本 → 提交点返回 `E_CONSTRAINT_CHANGED`/绑定 stale，且无 ticket/无预留/无回调；quota=1 并发恰一赢家 | G6 覆盖并发超卖；**需增补版本复核用例** |
| 无锁回调 | target 回调期间另一线程 admit/finish 界内完成；hook 回调不在锁内 | G7 覆盖；**需覆盖 hook 内重入/调 set_versions** |
| 票据一次性/幂等 | 同一票据同报告 `finish` 幂等不双释放；不同报告→`E_TYPE_MISMATCH/FINISH_CONFLICT`；未知票→`E_STALE_HANDLE`；`max_tickets` 含 tombstone 满→`LV_E_POOL_FULL` | G8 覆盖单次；**需增补幂等/冲突/tombstone** |
| UNKNOWN | `finish` outcome=UNKNOWN 写 fault(phase UNKNOWN) 并释放预留；不报完成 | 未覆盖，**需增补** |
| 故障事实联动 | 拒绝写 fault(BLOCKED, disposition BLOCK)；日志满时拒绝仍生效 + diag `FAULT_UNRECORDED` + `stats.fault_emit_failures` 增；不因写失败放行 | G11/G12 覆盖 fail-closed 思想；真实记录字段/flag/stats 需按公开 ABI 断言 |
| 严格热路径 | `STRICT_HOT` + slow hook → 拒绝 `E_NOT_READY/SLOW_PATH_DISALLOWED`，不调 slow hook | 未覆盖（M0 可选） |
| 版本/模式/Cell 前置 | 请求版本精确匹配；未安装/不完整→`E_NOT_READY`；非受限能力入受限域→`E_OUT_OF_SCOPE`；deadline 过期/boot gen 不符→`E_LEASE_EXPIRED`；actor 祖先 DRAINING/DESTROYED 拒绝 | 未覆盖（真实门必备） |

适配层应将 `gate_begin` 映射为 `admit`、`gate_commit` 映射为“锁外调用 target + 生成 report”、`gate_settle` 映射为 `finish`；或另写真实用例直接走 `admit/invoke/finish`。不得用端口模型结果替代真实门证据。

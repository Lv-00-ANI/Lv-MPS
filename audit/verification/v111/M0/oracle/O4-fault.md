# O4 — 故障事实独立 oracle

- 条款：P-013 D3/D7；架构 §3.4.2、§10.3；D13 §12.5、I-S2；MPS-52 的 M0 基础。
- 观察面：fault 端口 + 文件重读（flush/destroy/reopen）+ 公开头符号静态检查 + 门联动。不读私有内存布局。
- 独立模型：有界追加日志；容量 C；已成功记录只增不改；满时拒绝新记录（不覆盖最旧/不清空）；无删除/抑制写入口；记录字段：（id, mode, effective, kind, phase, evidence, disposed）。

| 断言 | 预期 |
|---|---|
| 生成/字段 | emit 成功，id 非零，字段逐项回读一致；count 增 1 |
| 满时 | 填满 C 后 emit 返回满类（EFULL）；count=C；既有记录逐字段不变 |
| 不可删/抑制 | 满后重复/新 emit 均失败且 count 不降；重开后仍为 C 条；公开头与库符号无 fault delete/remove/clear/purge/suppress/drop 写入口 |
| 持久化 | flush→destroy→reopen：count/记录/顺序一致；追加保持旧前缀不变（只追加） |
| 小容量 | C=0：emit 拒绝且不崩溃；空 flush 安全 |
| 无效输入 | NULL store/record、超长字段：拒绝或安全截断，无越界/半条记录 |
| 多实例 | 两存储互不影响 |
| 门联动 | DENY/UNKNOWN 生成 1 条生效前故障（effective=0）；ALLOW 不生成；故障满时门失败关闭（G12） |

语义说明：`disposed`/默认处置字段在 M0 可为 0（尚未处置）或默认值；探针只要求字段可读写且原样保留，不要求 M6a 的处置插件联动。`effective=0` 表示生效前阻断；`effective=1` 仅用于"M0 已发生效果后的旁路事件"观察，M0 若未实现该路径则单列未覆盖，不以伪造记录通过。

变异对照（模型）：`fault_full_overwrite`（满时覆盖最旧）、`fault_reopen_lose`（重开丢失）、`fault_shared_state`（实例共享）。另以静态检查确认删除入口缺失；若未来公开头新增删除接口，C4 失败。

未覆盖：断电耐久（仅进程重开/文件重读）、故障风暴限流/预留槽位策略、完整处置插件与报告异步批量/审计面（M6a）、外部上报（outbox）。

## 公共契约对齐（2026-12-18）

- 真实 ABI（`kernel/fault.h`）：`lvmps_fault_log_create(arena, cfg{capacity>=1, reserved<capacity})`；`emit/get/find/count`；**无删除/清空/覆盖 API**；满→`LV_E_ARENA_FULL` + reason `FAULT_LOG_FULL`；evidence ≤ `LVMPS_FAULT_EVIDENCE_MAX`(256B) 拷贝；非法字段/超长→`LV_E_INTERNAL` 且不追加；`get` 越界→`LV_E_OUT_OF_SCOPE`；`find` 不存在→`LV_E_STALE_HANDLE`；`reserved` 槽仅供 `LV_FAULT_FLAG_CRITICAL`；非关键最多用 `C-R` 槽。
- **M0 为 arena 内存日志**；持久化/flush/reopen 属 M6a（`kplug.faults`/存储），**不属于 M0**。原模型 F5“持久化重开”移至未覆盖/M6a；真实 P04 应改为：满时拒绝且不改旧记录、非关键/关键 reserved 槽分配、证据 256B 边界、超长/非法字段拒绝、越界/缺 id 错误、两个独立 arena/日志互不影响、id/boot_generation/occurred_at 由 emit 赋值、重开后不存在（不适用）。
- 模型 F1–F9 中 F5 仅验证抽象端口；真实判据以本注记与 `fault.h` 为准。

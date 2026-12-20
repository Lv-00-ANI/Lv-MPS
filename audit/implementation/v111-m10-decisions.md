# M10 决策记录（C1–C9 / Wave 0）

日期：2026-12-20；依据：`v111-m10-gap-plan.md` §4。以下由 lead 裁定，公共头/契约变更在审核冻结前不得宣称为实现完成；未经用户批准的验收条款修订不生效（C8）。

- **C1**：内核生成事实 + gate-origin 全字段 observer/桥接；最小 fault_log 仅显式 `MINIMAL_PROJECTION` 回退，不允许静默降级；observer 不得被用户插件删除/抑制；成功热路径零额外成本、失败有界、不阻断默认 containment。
- **C2**：装配 stage 8 真实深层核验 type/auth/disposal/mode/binding，可观察具名原因；stage 9 仅发布全部就绪项；删除合成 `auth_version=1`；缺失/版本不符/不可用失败关闭，旧版本保留。
- **C3**：优先受治理的第二合法 registry/快照构造与观察入口，验证首差异正例；不接受仅凭独立模型替代正例，除非用户/所有者书面批准。
- **C4**：扩展 `update.h` A1 请求/结果为真实候选 loader/CellCore/隔离执行器/部署上下文；候选规则 commit 前 `candidate_rules_active=0`；失败保留旧代；结果记录真实启动/预算/失败原因。
- **C5**：新增 `kernel/ownership.h`（或 lead 认可的等价）五维所有权记录/取得/派生/双确认转移/义务结清或移交/END/查询/失败关闭；每对象每维恰一所有者、带代际转移、旧主立即失权、未知效果责任不消失；登记 `kplug.resource`。
- **C6**：补全 kplug.{effects,outbox,faults,store,recovery,artifact,diag,bridge,bridge_python} 包装器与清单/装载记录；resource/scheduler 随 WP-10/后续；保留 P-013 修订记录；不新增固定点/不改变既有供给原语边界。
- **C7**：用现有后置/取消/占用观察面建立独立 A/A′/B/C 对照；类型层通过不等于行为相容；公开面不足先报 lead；无法建立共同依据→无法判定。
- **C8**：保持 D13 §14 严格热路径原义，去除逐 op 锁/堆分配/系统调用；clock_gettime 经 vDSO 无 syscall 属需核查的取钟路径，不要求 0 次取钟；U9 预算/目标硬件仍待用户提供或书面豁免；若不可行由 lead 提 P-014 交用户批准；不得以观测替代 pass。
- **C9**：优先复用 `LVMPS_STORE_FAULT`/`LVMPS_ARTIFACT_FAULT` + 独立存储替身；不足走追加式受治理注入入口；实现测试不作为独立证据。

U1–U10 全部仍未提供；无书面豁免。Wave 0：WP-01/02/03 已在进行，WP-05 新派，WP-04 需用户/lead；Wave 1 契约/实现由 m10-contract 起草后经 lead 冻结。


## L0-M10-02（2026-12-20）gate-origin 事实类别选择

- C1 要求 BLOCKED fact 的 default_action/actual_action=BLOCK；M6a 默认动作表对 CHECKER_UNAVAILABLE/AUTH_UNAVAILABLE 给 FAIL_CLOSED，emit 会拒。裁定：gate-origin 选取表默认=BLOCK 的类别（缺 checker→CHECK_REJECT、缺 auth→AUTH_DENY、disposal→DISPOSAL_PLUGIN_FAILED），精确 cause 由 reason/detail 保留；不得放宽 M6a 默认动作表或改实际动作。独立验证/契约澄清按此口径，MPS-52 仍不整项关闭。

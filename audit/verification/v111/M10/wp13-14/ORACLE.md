# WP-13/14 独立 oracle（O20 / O21 / O24）

本文件只描述**验证方独立 oracle**，不引用实现内部状态、实现预期表或测试期望表。

## O20 嵌套授权 oracle（MPS-20）

记 G_i 为第 i 层委托 grant，parent(G_i)=G_{i-1}，检查前提：
- 包含：ALLOW 条目集合与上限必须被 parent Ct 覆盖（target_type/effect_kind 相同或通配，max_units 0 表示不限；子 0 仅当父 0）；任何 parent DENY 命中子 ALLOW 键即越界；
- 上限：min_nonzero(P.param_limit_units, T.resource_limit_units) 子 ≤ 父；target_instance、p_ref、issuer_cell=parent.subject（且为 subject 的严格祖先）、resource_owner、expiry 不得跨父；
- 判定：有效来源 = 当前 subject 的 active grants ∪ B 绑定的 grant；任何显式 DENY/空 Ct/超 units → PROBLEM/DENIED；否则存在 ALLOW → LEGAL；否则 UNDECIDABLE/AUTH_MISSING（缺键不是全集）；
- 独立来源：issuer=RESOURCE_OWNER/DOMAIN_OWNER 且不受 parent 约束，可覆盖 parent 之外键；但只对 subject 自身有效，父/兄弟绑定必须 E_OUT_OF_SCOPE（不可借用）；
- 撤销：授权被撤销/父链断裂，委托来源 MUST 非 ALLOW；其余独立来源仍可 LEGAL；无法构造的循环（用后代 grant 作为祖先 supersede parent）必须被拒绝，不得接受成环；
- 有界深度（lead 2026-12-20 裁定）：恰好 16 个 PARENT_DELEGATE 跳合法；第 17 跳必须具名拒绝：status=E_DEPTH_EXCEEDED、reason=DEPTH_EXCEEDED、verdict=UNDECIDABLE、action=UNDECIDED、diag.detail=`auth.parent_depth`；若同时存在其他独立 ALLOW 来源仍 LEGAL。

## O21 结构 oracle（MPS-21）

- `layer(u) = 0` 当无出边，否则 `1 + max(layer(v))`（v 遍历 ORCHESTRATES ∪ REFERENCES）；层号只由引用图计算，不由线程/版本/域/优先级决定。
- `atomic(u) = (无 ROOT entry) ∧ (无 ORCHESTRATES 边)`；读引用可让原子变 layer>0，但 atomic 保持 1；flow 有唯一 ROOT、至少一个 ORCHESTRATES 步；ORCHESTRATION face 只能作为 ROOT entry（隐藏第二编排拒绝）；
- 边只能指向目标 PUBLIC DOMAIN face（PRIVATE → unit.private_face；CONTROL → unit.face_kind）；目标单元必须已注册；层号非优先级；
- 版本不可变：同 (id,version) 不同内容拒绝；新版本可改变可见性/条目/根编排，旧版本及其引用保留；
- 深度：LVMPS_UNIT_MAX_LAYER=64；64 层合法、65 层 E_DEPTH_EXCEEDED/DEPTH_EXCEEDED/unit.depth；
- 环：先于层号/可达性检测；E_OUT_OF_SCOPE/unit.cycle、cycle_count>0；按 lead 裁定的追加观察面，报告第一条简单环 `cycle_chain[0..len)`，闭合节点重复在末尾（A,B,A→len=3；A,B,C,A→len=4），>64 个 id（含闭合）时 `cycle_chain_truncated=1` 且仍失败关闭；非环失败 len=0；
- 内容/可达散列由独立探针模型（m3_unit_model，public format）重算并与实现输出比对；不调用实现散列 helper。

## O24 行为可替换性 oracle（MPS-24，C7）

同签名、同类型层（同 protocol id/version/content_hash/interface_hash、槽位绑定成功）只得到**类型层可替换性**，不得到行为相容。

共同观察基（固定消费者、固定协议、固定目标句柄与 gate 版本元组）：
1. **后置**：成功发布后目标状态可观察为已发布（A′: `published=1` 且值等于发布值）；
2. **取消**：取消/NOT_PERFORMED 后 gate 统计 `in_flight/reserved_units`、Cell 信息 `in_flight/reserved_units`、slot binding `lease_count` 必须回到 0（占用归还）；
3. **占用**：上述计数不含残留（`occupancy_leaked=0`）。

判定函数 `oracle(pub_obs, cancel_obs, signature_equal)`：
- 若 `signature_equal=0`（类型层不等）→ UNDETERMINED（不是本 oracle 的行为判定对象）；
- 若缺少任一必需观察（无后置观察、无取消/占用观察、任一 obs 无效、绑定/提供者不一致、协议/内容/接口散列不一致）→ **UNDETERMINED**；
- 否则 `published=1 ∧ cancel_returns_reservation ∧ ¬occupancy_leaked` → COMPATIBLE；否则 **INCOMPATIBLE**（包括 B：成功但未发布；C：取消后占用残留）。

四种实现（同签名/同类型层）：
- A（参考）：发布立即写入目标；取消归还；
- A′（独立两阶段）：暂存→校验→提交；观测与 A 相同（行为相容）；
- B（入队替代已发布）：返回成功但仅入队、目标未发布 → 后置失败 → INCOMPATIBLE；
- C（取消后永久占用）：发布可成功，但取消后仍占租约/占用 → 取消/占用失败 → INCOMPATIBLE。

限制：这是探针 oracle 在固定观察基上的判定；不声称一般意义的行为等价证明，也不构成公共兼容性 API。取消竞态为探针级有界模型；成功后发布前崩溃不在本 oracle 覆盖内（blocked，转 WP-17）。

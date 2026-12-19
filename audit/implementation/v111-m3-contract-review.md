# M3 契约冻结与实施裁定（Lead）

| 项 | 内容 |
|---|---|
| 日期 | 2026-12-19 |
| 审核对象 | M3.1 9 头（`protocol.h`、`kernel/{protocol,assembly,slots,handover,lifecycle,retire}.h`、`plugin/{protocol,meta}.h`）+ M3.2 `kernel/unit.h`（MPS-21）；M4/M6b 头在途不计入本次冻结 |
| 自测 | 10 个 M3 头逐一 C17 -Werror 编译 OK；`M3_UNIT_SELFTEST` 13 checks PASS；`check-headers` 当前树 41 头 PASS；`check-ascii`/`check-doc` OK（m3-contract 实跑） |
| 结论 | **M3 公共头与契约冻结（10 头）**；后续实现按本裁定；README/harness/required/user-surface/contract_check 由 lead 在 M4/M6b 头与 M7 构建稳定后统一整合；未提交。 |

## 1 已接受裁定

1. **头清单**：9 头 + `kernel/unit.h` = 10 个 M3 新头；`lvmps_unit_ops_v1` 归 `kplug.meta_loader` 可选扩展（不新增 kplug/固定点）；`resolve_symbol` 保留在 `lvmps_meta_loader_ext_ops_v1`（M4/M6a 用，不定义 M4 类型）。
2. **MPS-21 模型/规则**：单元 `(unit_id,unit_version)` 不可变内容寻址；face visibility PUBLIC/PRIVATE、kind DOMAIN/ORCHESTRATION/CONTROL；ATOMIC（恰 1 个 PUBLIC DOMAIN 入口、无 ROOT/ORCHESTRATES）、ROOT（恰 1 个 PUBLIC ORCHESTRATION 入口、`rule_id=0`、ORCHESTRATES>=1）、AUX（CONTROL，不决定生命周期）；根唯一/叶无根/空根/根绑 DOMAIN/私有面/CONTROL 引用/原子缺多等规则确认。
3. **rule_id**：单元内唯一 + 根直接编排重复 `rule_id` 步骤拒绝；不要求跨单元全可达集唯一（避免过度约束；如后续需要另立契约）。
4. **引用/层号**：ORCHESTRATES 与 REFERENCES 两类均计入层号/可达集；目标已注册、同 realm、PUBLIC、非 CONTROL；方向/自引用/跨单元环先于层号；`layer=0` 叶、`1+max(target)`；上限 64（接口声明实际用 50）；`>64` → `E_DEPTH_EXCEEDED/DEPTH_EXCEEDED`；`reachable_hash` 按 `(unit_id,unit_version)` 排序口径确认；`expected_reachable_hash` 非零不符→`unit.reachable`。
5. **原子性与引用深度分别计算**：层号不兼优先级/版本/域/授权；散列原子增加只读参数依赖时层号可变化而原子角色不变（A.4 向量）；内部递归另验（自引用按 `unit.cycle`；面内递归由类型/检查器预算/测量界/证明另证）；报告固定置 `LAYER_STRUCTURAL_ONLY`、`INTERNAL_RECURSION_UNCHECKED`、`FACE_BEHAVIOR_NOT_PROVEN`。
6. **行为层验证**：结构层只机械覆盖可判定部分；根不内联领域规则、面孔不复制选择、层号不作优先级由独立 M3 验证/对抗探针承担，不宣称结构层证明行为正确。
7. **装配**：`lv_assembly_request` 本次不追加 units；装配阶段消费 units 如需，另立 L0 变更；MPS-21 通过 `lvmps_unit_ops_v1` 由 meta_loader/M3 实现接线。
8. **MPS-45/D-4**：M3 定义 tombstone/不可复活/历史保留；M6b 结构层版本化 retirement record 在恢复导入快照后应用；M2 快照格式不变；`retire.h` 不定义 M6b 类型；`resolve_symbol` 保留。
9. **其余 M3.1 裁定**：哈希/向量接受（interface/config/content/group）；无语义变化不新哈希、七项语义变化→新 content_hash+UNDECIDABLE、仅能力增加同接口语义→CAPABILITY_ADDED LEGAL；install_meta M3 记录 A0–A3、M6c 执行；caller attestation 接受但须结构校验+记录；回调缺失 fail closed；TRIAL_ONLY M3 仅暴露不宣称强制（M6a/后续）；M4/M6b 不跨 include；可选扩展符号归属按报告。

## 2 集成与冻结后变更

- 当前树 41 头（含 M4/M6b 在途）；待 M4/M6b 头、M7 Python 构建（task-37）完成后，lead 统一：README 头数（M3 36 / 当前树）、`check-headers.sh` required 加 10 M3 头、user-surface 加 `protocol.h`/`plugin/{protocol,meta}.h`、`contract_check` 加 M3 静态断言、harness/入口矩阵；随后全量复跑。
- 冻结后字段/语义变更走显式 L0 变更并通知 m3 实现/验证 lane；不改 M1/M2 冻结头。
- M3 实现 lane 分派：protocol/meta/unit+MPS-21；slots/handover；lifecycle/assembly/retire；独立 M3 验证。
- 本文件与全部 M3 证据未提交；最终统一审核/重构与批准后提交。

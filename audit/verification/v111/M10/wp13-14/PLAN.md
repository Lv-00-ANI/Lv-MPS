# M10 WP-13/14 独立验证计划（MPS-20 / MPS-21 / MPS-24）

- 任务：task-78（M10.WP13-14 独立验证子代理 m10-mps20-24-verifier）
- 写区：`audit/verification/v111/M10/wp13-14/**`、`tests/v111/independent/m10/wp13-14/**`
- 状态：**final6 正式 signoff 已完成（WP-13/14 切片）**；权威 run `20261220-final6-wp1314-signoff-02`（冻结构建 `/var/tmp/lv-mps-lead-final6/v111`，freeze-sha-final6 25/25 匹配）；预检运行不计正式签收。
- 依据：D13 v1.11 §3.2/§3.5/§5.1/§6.5/§6.6/附录 A.4/附录 C MPS-20/21/24；v111-m10-gap-plan WP-13/14；v111-m10-decisions C7 与 lead 2026-12-20 裁定；M9 final-acceptance-report REV1.0（MPS-20/24 uncovered、MPS-21 partial）；P-013。

## 1 范围与不变量

| 要求 | 验收要点（T5 / 附录 C） | 本 WP 独立证据 |
|---|---|---|
| MPS-20 | 递归展开图与各级授权链；孙域越权在授权检查阻断、引用环在结构检查阻断 | 三层域（root→child→grand）+ 独立签发者 + 委托越界/上限/目标/撤销/环尝试/有界深度；结构环见 MPS-21 探针 |
| MPS-21 | 原子性与引用深度分别计算；根编排、直接引用、层号 | 16 面孔混合单元、私有面孔版本变异、移除根编排、深层引用 64/65、A→B→A 与 A→B→C→A 具体链 |
| MPS-24 | 同签名不推出行为可替换；成功后置、取消、占用记录 | 同协议/内容/接口散列的 A/A′/B/C，固定消费者与 C7 共同观察基，oracle 三态 |

验证方不修改实现/公共头/Makefile/scripts/旧树/external/D13；只写本 WP 写区；不提交。实现缺口由 lead 分派（task-79 等）修复后重新冻结、复验。

## 2 独立探针（public ABI only）

| 探针 | 源 | 独立 oracle |
|---|---|---|
| `M10-WP13-AUTH` | `tests/v111/independent/m10/wp13-14/probes/wp13_auth_nested.c` | 逐级包含 E_i ⊆ E_{i-1}∩D_i∩C_i∩T_i、缺键非全集、空集显式拒绝、独立可超父、不可借用、mid-chain 撤销、环尝试拒绝、有界具名深度 |
| `M10-WP13-UNIT` | `tests/v111/independent/m10/wp13-14/probes/wp13_unit_boundary.c` | 独立计算 layer(u)=1+max(layer(v))、atomic=无 ROOT/无 ORCHESTRATES、独立 FNV 内容/可达散列；环链闭合与成员 |
| `M10-WP13-CYCLECHAIN` | `tests/v111/independent/m10/wp13-14/probes/wp13_cycle_chain.c` | 63 节点环（64 ids）不截断闭合；64 节点环（65 ids）len=64、truncated=1、前缀 c00..c63；旧字段/unit.cycle 保留 |
| `M10-WP14-BEHAVIOR` | `tests/v111/independent/m10/wp13-14/probes/wp14_behavior_substitutability.c` | 同一观察基上的后置/取消/占用；缺一项依据→UNDETERMINED；类型层相等单独不判行为 |

夹具复用已有**独立验证方**夹具（`tests/v111/independent/m4/probes/m4_*`、`tests/v111/independent/m3/probes/m3_*`，public headers only，不依赖实现内部状态）；未修改夹具。探针不引用实现方预期表。

## 3 用例映射

### MPS-20（WP-13 AUTH）
- 正例：`pos_nested_within_three_layers_legal`、`pos_independent_exceeds_parent_scope_legal`、`pos_other_root_independent_TT_X_legal`、`boundary_16_parent_delegation_hops_legal`。
- 控件/反例：`neg_child_delegation_scope_exceeds_parent_rejected`、`neg_grandchild_delegation_ceiling_exceeds_parent_rejected`、`neg_grandchild_target_instance_mismatch_rejected`、`neg_grandchild_units_exceed_inherited_ceiling_not_legal`、`neg_missing_key_not_treated_as_universe`、`neg_parent_cannot_borrow_grandchild_independent_grant`、`neg_sibling_cannot_borrow_grandchild_independent_grant`、`neg_empty_ct_is_explicit_deny_not_unlimited`、`neg_delegation_from_revoked_parent_rejected`、`neg_auth_reference_cycle_supersede_rejected`。
- 故障/父级变更/有界：`fault_mid_revoke_child_grant_ok`、`fault_mid_revoke_blocks_delegated_grandchild_A`、`fault_mid_revoke_independent_grandchild_B_still_legal`、`parent_change_supersede_mid_chain_grant_to_v2`、`parent_change_old_pinned_descendant_fails_closed`、`parent_change_reissued_descendant_legal_again`、`boundary_17th_parent_delegation_hop_named_depth_rejected`、`boundary_17_independent_source_allows_despite_depth`、`deep_chain_20_bounded_named_depth_rejection`。

### MPS-21（WP-13 UNIT）
- A.4：`a4_oracle_layers_H2_1_P0_0_F2_2_H1_0`、`a4_H2_add_readonly_ref_registered_atomic`、`a4_F2_orchestrates_H2_order_preserved_registered_flow`。
- 深层引用：`deep_chain_66_registered`、`deep_chain_layer_0_to_64_matches_oracle_atomic_units`、`deep_chain_layer_65_rejected_depth_exceeded`。
- 多面孔/私有面孔：`multi_face_16_faces_root_plus_2_aux_registered`、`multi_face_oracle_layer1_nonatomic`、`atomic_16_faces_with_aux_control_registered_still_atomic`、`private_mutation_X_v2_registered_immutable_version`、`neg_reference_to_new_private_face_rejected_unit_private_face`、`old_reference_to_v1_public_face_still_valid_after_mutation`、`reference_to_v2_public_face2_accepted`。
- 移除根编排：`root_removal_flow_v1_registered`、`neg_flow_root_without_orchestrates_rejected_unit_root_empty`、`neg_root_entry_removed_orchestrates_kept_rejected`、`neg_unbound_orchestration_face_hidden_second_root_rejected`、`root_orchestration_removed_new_version_atomic_registered`、`root_removal_old_flow_v1_retained_v2_atomic_layer0`。
- 引用环：`cycle2_units_registered_locally`、`cycle2_A_to_B_to_A_reported_unit_cycle_bounded`、`cycle2_concrete_chain_A_B_A_observed`、`cycle3_A_to_B_to_C_to_A_reported_unit_cycle_bounded`、`cycle3_concrete_chain_A_B_C_A_observed_closed`；CYCLECHAIN：`cycle63_64_ids_len64_not_truncated_closed_dfs_order`、`cycle64_65_ids_len64_truncated1_prefix_c00_to_c63`。

### MPS-24（WP-14 BEHAVIOR）
- 共同基：`gate_admit_reserves_units_and_inflight_in_gate_and_cell`、`gate_finish_not_performed_returns_all_occupancy`、`type_layer_identical_signature_protocol_for_A_Aprime_B_C`。
- A/A′/B/C：`A_publish_postcondition_published`、`Aprime_publish_postcondition_published`、`B_publish_postcondition_not_published_enqueue_only`、`C_publish_postcondition_published`、`A_cancel_returns_occupancy`、`Aprime_cancel_returns_occupancy`、`B_cancel_returns_occupancy`、`C_cancel_leaves_occupancy_leaked_detected`。
- oracle：`oracle_A_reference_compatible`、`pos_behavior_compatible_A_prime`、`neg_enqueue_as_publish_B_oracle_incompatible`、`neg_permanent_occupancy_C_oracle_incompatible`、`type_layer_pass_alone_not_behavior_verdict_B`、`A_and_Aprime_observations_identical_postcondition_cancel_occupancy`、`oracle_missing_postcondition_basis_undetermined`、`oracle_missing_occupancy_basis_undetermined`、`oracle_no_common_basis_null_undetermined`。
- 真实消费者替换：`real_consumer_A_publishes_observed`、`real_consumer_replacement_A_to_Aprime_same_observation_compatible`、`neg_consumer_diff_after_replacement_Aprime_to_B_detected`、`neg_consumer_cancel_C_occupancy_leak_observed_through_slot`。
- 竞态/崩溃：`cancel_race_bounded_Aprime_outcome_consistent_no_double_claim`（探针级模型，非内核保证）；`fault_crash_after_success_before_publish` 记 blocked（需 M6b 持久存储+崩溃恢复集成，WP-17）。

## 4 运行方式（WSL Ubuntu；私有 BUILD）

```sh
python3 tests/v111/independent/m10/wp13-14/scripts/run_all.py \
  --build-root /var/tmp/lv-mps-m10-wp1314 --run-id <run-id>
```

预检模式下 runner 在私有 BUILD 执行 `make -j8 BUILD=<build-root> v111-build v111-cic v111-plugins`；正式 signoff 模式使用 `--frozen-build <final6>/v111 --freeze-sha <freeze-sha-final6.txt> --probe-out <私有目录> --signoff`，先逐项复核 25 项 SHA-256 再编译/运行 4 个探针；输出 `audit/verification/v111/M10/wp13-14/runs/<run-id>/{result.json,summary.md,freeze-verify.json,probes}`。运行结果以上述文件为准。

## 5 不覆盖/限制（不得冒称）

1. 正式 signoff 需 lead 冻结；预检运行只用于定位缺口。
2. 内部递归终止不在结构分析器证明范围（`LV_UNIT_ANALYSIS_FLAG_INTERNAL_RECURSION_UNCHECKED`）；本 WP 只验跨单元深度 64/65 与有界环拒绝，不宣称证明内部递归终止。
3. auth 层“环”只能通过既有 grant API 的 supersede 尝试构造（API 无任意 parent 写入）；结构环 A→B→A / A→B→C→A 在 unit 服务验证。
4. 父级变更（mid-chain supersede）与 mid-chain 撤销已由 AUTH 探针覆盖；grant 到期（expiry）/响应期限（response_deadline）时点注入与 WP-17 的 life-cycle fault 留给 WP-17。
5. MPS-24 的“成功后发布前崩溃”需持久存储/重启；记 blocked 并转入 WP-17。取消竞态仅探针级有界模型。
6. MPS-24 行为判定是独立探针 oracle 在固定共同观察基上的判定，不是公共 API 或行为等价证明。

## 6 证据诚实性

- 探针 JSON 行输出 case/status；runner 校验 summary/计数公式，编译失败/超时/缺源记 blocked/error，不计通过。
- 未执行、未覆盖、blocked、失败在 result.json/summary.md/README 中逐项列出；不引用旧 309 项或实现自测作为本 WP 证据。

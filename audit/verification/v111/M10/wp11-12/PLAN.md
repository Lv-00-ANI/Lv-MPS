# M10 WP-11/12 独立验证计划与 oracle（MPS-28 / MPS-22）

| 项 | 内容 |
|---|---|
| 任务 | task-77（M10.WP11-12 独立验证子代理 m10-mps28-22-verifier） |
| 日期 | 2026-12-20（Asia/Shanghai） |
| 状态 | **计划/oracle 已建立；预检已执行；正式 signoff 未进行（等 lead 冻结树）** |
| 写区 | `audit/verification/v111/M10/wp11-12/**`、`tests/v111/independent/m10/wp11-12/**`；未修改实现、公共头、Makefile、scripts、旧树、external、D13；未提交 |
| 依据 | AGENTS.md；D13 v1.11 §3.2.3、§4.4、§5.1.3、§5.1.5、§5.1.6、§9、§17.1、§17.4、附录 C MPS-22/MPS-28；T5 `audit/implementation/v111-verification-plan.md` §3.3 MPS-22、§3.4 MPS-28；`audit/implementation/v111-m10-gap-plan.md` WP-11/WP-12；`v111-m10-decisions.md`（C1–C9 与 WP-11/12 无直接契约冻结项） |
| 探针/runner | `tests/v111/independent/m10/wp11-12/`（`probes/`、`scripts/run_all.py`、`config/probes.conf`） |

## 0 lead 裁定与当前状态（2026-12-20）

- **MPS-28：partial（fail G-28-1）**。G-28-1 判为真实缺口必修：派 `m10-task-roles` 在 `lv_task_spec` 末尾追加 `roles`（默认/自动含 `LVMPS_ROLE_TASK`）；`create_task` 传递 roles 到 Cell；任务可承担协议实例角色；roles 仅结构前提、不授予权限。**不要求**新增 in-place 角色变更 API（G-28-2/3 记录为契约澄清，未来需要另行提案）。修复完成前本 plan/oracle 保持不变，不得将 fail 改判通过。
- **MPS-22：partial（blocked G-22-1）**。G-22-1（组退出崩溃/重启）归 WP-17；G-22-2/3 记录 partial：组退出以 `remove_group` 为当前口径，真实 slot/deps 绑定集成归 WP-16。
- task-77 保持 **in_progress**；等待 `m10-task-roles` 修复与 lead 新冻结树通知后，以 `--mode signoff` 新 run-id 正式复跑并签收。预检结果不变。
- **2026-12-20 修复后更新（G-28-1）**：`m10-task-roles`（task-86）已在公共头/实现落盘 `lv_task_spec.roles`、`LVMPS_TASK_SPEC_V1_SIZE=248`、默认/自动 TASK、`create_task` 透传与非法位拒绝。独立探针已更新并按新契约预检：**`20261220-wp1112-postfix-02-ownbuild`（独立全新 BUILD，build_rc=0，lib sha `f4d83e6e…c077`，dirty=True）**：MPS-28 **53/53 pass，0 fail/0 blocked**；MPS-22 仍 26 pass / 0 fail / 1 blocked（G-22-1）。另 `postfix-01-foreignbuild` 用 m10-task-roles 构建的同源库（sha `b04e7e67…ddb3f`）得到相同结论。**当前仍记 MPS-28 partial（修复已独立预检通过，待 lead 冻结树后正式 signoff）；MPS-22 partial（blocked）**；task-77 保持 in_progress。

- **2026-12-20 正式 signoff（final6）完成**：主证据 `20261220-wp1112-signoff-final6-02/`（runner 独立全新 BUILD，`make ... v111-build v111-cic v111-plugins` rc=0；freeze 清单 sha256 `35462cf4…5a3a2e` 的 25 项在冻结文件与新 BUILD 产物上均 25/25 匹配；lib sha `85f461b0…8a3`；23 kplug 全匹配；dirty=True、git HEAD 4963737、diff sha `fbdedc8f…c18`）。结果：**MPS-28（T5 切片）53/53 pass，0 fail/0 blocked；MPS-22 27 cases：26 pass / 0 fail / 1 blocked（G-22-1）**；`signoff_valid=true`、`overall=blocked` 仅因该 blocked。复核 run `...-03-freshprebuilt` 为同清单下的另一独立全新构建（25/25 匹配）并复现相同结果。详见 `SIGNOFF-REPORT.md`。
- 当前状态：**MPS-28 通过本独立 signoff（53/53，final6）；MPS-22 partial（26 pass + 1 blocked，G-22-1 归 WP-17）**；不替代 WP-19 全量/G 门签收。task-77 完成。

## 1 范围与独立性

- 本工作包仅对 **MPS-28**（统一执行域与角色可组合）与 **MPS-22**（模块组不持有成员生命周期）建立独立 oracle、探针与可复跑证据。不关闭任何 MPS 整项或 G1/G2 门，不替代 WP-13/WP-14/WP-16/WP-17/WP-18，也不改变 U1–U10。
- oracle 仅来自 D13/T5 正文、公开头 `include/lvmps/**` 与公开 ABI 可观察事实；不读取实现内部期望表、不调用实现私有符号、不把实现现状当设计权威。探针只包含公开头与自写 probe 头。
- 预检与正式 signoff 分离：预检在**当前工作树**（dirty，并发修改中）上记录快照、命令与结果，仅作缺口/探针自检；正式 signoff 必须在 lead 指定冻结树上以新 run-id 重跑，且记录源码/产物 SHA、环境与全部 expected=checked。
- 所有负例须正常启动、正常退出（约定错误码）、具名原因、零目标副作用（`lvmps_gate_invoke` 目标回调计数为 0）；超时、信号、启动失败不计为成功拒绝。`blocked`（expected=1, checked=0）不计为通过。

## 2 观察面与夹具（只用公开 ABI）

- 夹具 `m10_fx.c`：arena、handle table、CellCore（realm `0x4D313052`）、最小 fault_log、judge、gate（required hooks CHECK|AUTH）、kernel plugin loader、Stage-0 boot + 公开 initial catalog 的真实初始材料组（7 个 kplug）；随后经公开 loader 装载并解析 `kplug.protocol_system`、`kplug.lifecycle`；经 `dlopen` 打开 `kplug.deps` 的公开 ops；经库导出的 `lvmps_faults_ops_v1()`/`lvmps_effect_ops_v1()` 打开 context-local（AT0，无 store）effect 服务。
- 观察：`lv_cell_info`（id/parent/state/roles/children/in_flight）、`lv_task_info`、`lv_lifecycle_info`、`lv_stop_report`、`lv_drain_state`、`lv_protocol_system_*` 记录/统计、`lv_group_member_eval`、`lv_protocol_instance_record`、`lv_effect_domain`/`lv_contribution_record` 计数、`lv_resolution_binding`、gate `lv_finish_report` 与目标回调计数。
- 授权对照：`constraint->compile/install` + `kernel_auth->bind` + `gate_set_versions`（与 M1/M3/M4 公开示例一致）；`type_version=1` 与 base type handle tag（`LV_BASE_TYPE_*`，version 1）用于通过真实 type-system CHECK hook。

## 3 MPS-28 验证矩阵（WP-11，probe `M10-WP11-P01`）

| T5 证据名 | 探针 case（节选） | 判定要点 | 预检状态 |
|---|---|---|---|
| pos_roles_same_cell | `distinct_identity_additive_roles`、`same_impl_declared_for_business_and_composite_cell`、`protocol_instance_role_on_composite_cell`、`task_created_as_child_cell`、`default_task_lacks_protocol_role`、`task_takes_protocol_instance_role`、`legacy_task_spec_defaults_to_task_only`、`child_task_does_not_inherit_parent_roles`、`invalid_task_roles_and_size_rejected_no_side_effect` | 同一实现可在不同 Cell 承担 business/protocol-instance/meta/task；role bits 叠加、Cell 身份区分；任务默认 roles=TASK；显式请求 PROTOCOL_INSTANCE → TASK\|PROTOCOL_INSTANCE 且可 create_instance+publish；旧 struct_size=248 不读 roles 仍默认 TASK；子任务不继承父 roles；非法 roles 位/错误 struct_size → E_INTERNAL/lifecycle.args 且零副作用；roles 不授权 | 修复后 `postfix-02-ownbuild` **全部通过**（修复前 `task_takes_protocol_instance_role` 失败，历史见 `preflight-05-snapshot`） |
| pos_task_inline_boundaries | `task_does_not_inherit_parent_auth`、`task_independent_view_exceeds_parent`、`parent_own_view_allows`、`effect_domains_distinct_with_task_parent_link`、`effect_ledger_independent`、`closing_task_domain_leaves_parent_open`、`stop_closes_task_admission_only`、`parent_admission_survives_task_stop` | 任务不继承父授权；任务自有 allow view 可独立于父（含超出父约束）；独立 effect 域与贡献账；停任务仅关闭其准入 | 通过 |
| ctrl_role_change | `role_bits_stable_across_transition`、`new_identity_not_mutated_role`、`zero_role_bits_with_auth_allowed`、`task_all_roles_with_auth_behaves_as_ordinary_cell` | roles 在状态迁移中不变；角色变化只能由新 Cell 身份表达且沿用同一状态机；roles 不参与 gate 授权判定（全角色任务有正常绑定即如普通 Cell 一样放行） | 通过（另见 G-28-2 对 in-place 角色变更 API 的说明） |
| neg_protocol_as_cell | `definition_creates_no_cell`、`definition_identity_is_not_a_cell`、`instance_with_definition_cell_rejected`、`missing_instance_role_rejected` | 注册协议定义不创建 Cell；定义身份不能当 Cell 查询/创建实例；无 PROTOCOL_INSTANCE 结构前提被拒 | 通过 |
| neg_role_grants | `all_roles_without_auth_denied`、`meta_role_holder_gate_denied`、`governance_actor_field_grants_no_authority`、`stale_control_gen_rejected`、`stale_control_left_no_definition`、`task_all_roles_without_auth_denied` | 全角色位（含全角色任务）但无 auth binding → gate 拒绝且零回调；governance.actor 只是证据，授予不了 gate 权限；过期控制代拒绝且不留记录 | 通过 |
| fault_task_stop | `inflight_admission_held`、`stop_with_inflight_rejects_new_admission`、`inflight_ticket_settles_and_clears`、`drains_after_inflight_settles`、`failed_child_isolated_from_parent`、`ancestor_stop_blocks_child_admission`、`propagated_stop_reaches_child`、`other_root_unaffected_by_parent_stop`、`handover_preserves_identity_owner_changes` | 在途票据存在时停任务：新准入拒、在途票据可结算；子 Cell 失败不连累父；父停止阻断后代准入；PROPAGATE_CHILDREN 传达到子任务；其他根不受影响；显式双方确认交接保持身份并变更 owner | 通过 |

说明：`pos_task_inline_boundaries.task_independent_view_exceeds_parent` 使用 M1 编译 allow view 与 KERNEL_DEFAULT binding 的公开对照；独立授权由另一所有者签发的完整场景归 MPS-33/MPS-40，不在本切片冒称。

## 4 MPS-22 验证矩阵（WP-12，probe `M10-WP12-P01`）

| T5 证据名 | 探针 case（节选） | 判定要点 | 预检状态 |
|---|---|---|---|
| pos_two_groups_shared_instance | `two_published_instances_on_same_impl_cell`、`two_consumers_use_shared_provider`、`same_impl_member_of_both`、`exit_g1_keeps_g2_and_instances`、`rejoin_g1_member_once_g2_stable`、`remove_remaining_group_keeps_instance_and_cell` | 同一实现 X 声明两个协议并同时属于 G1/G2；两个实例发布在 X；两个 deps 消费者解析到 X；G1 退出后 G2 分类/实例/Cell/消费者绑定均继续 | 通过 |
| ctrl_last_user_exit | `last_consumer_withdraw_breaks_resolution`、`instance_withdraw_retire_requires_attestation`、`last_user_exit_enables_group_exit_without_destroy`、`retire_instance_does_not_destroy_cell`、`explicit_cell_destroy_after_all_users_released` | 最后使用者退出（边/提供者撤回）→ 实例 withdraw/retire 需 attestation → 无 published 关系后 remove_group 不再要求 attestation；实例/Cell 仅在显式步骤退役/销毁 | 通过 |
| neg_group_kills_other | `remove_group_with_published_relation_requires_attestation`、`exit_g1_keeps_g2_and_instances` | 有 published 关系而无 attestation 的删组被拒（protocol.relation），且 G2/实例/分类不受影响；组移除不销毁实例 | 通过（见 G-22-3 关于“活跃绑定”仅由调用者 attest 的边界） |
| neg_stale_index | `revoke_impl_updates_both_groups_without_touching_instances`、`rejoin_impl_restores_membership_once`、`removed_group_has_no_stale_rows`、`rejoin_g1_member_once_g2_stable` | 撤销实现声明只更新两组候选且不触碰实例/Cell；重新声明只出现一次；移除 G1 后 classify/evaluate 返回 protocol.unknown，无残留行；stats.groups 递减 | 通过 |
| fault_concurrent_group_exit | `group_exit_race_keeps_g2_service`、`g2_and_instances_alive_after_race`、`crash_restart_persistence` | 8 线程并发（2 remove_group G1 + 2 classify G2 + 2 resolve_service + 2 evaluate_member G2）：恰一移除成功，其余 6 个观察均成功且 G2 仍为 MEMBER；G1 退出与 G2 服务并发安全 | 7 项通过；**`crash_restart_persistence` = blocked（本切片无持久/重启面，见 G-22-1）** |

## 5 预检、正式 signoff 与未覆盖

- 预检 run：修复前见 `PREFLIGHT-REPORT.md` 与 `20261220-wp1112-preflight-05-snapshot/`；修复后独立预检见 `20261220-wp1112-postfix-02-ownbuild/`（独立全新 BUILD；MPS-28 53/53，MPS-22 26 pass+1 blocked）。预检结果均不构成 signoff。
- 正式 signoff 待 lead 冻结树后以新 run-id 复跑（`python3 tests/v111/independent/m10/wp11-12/scripts/run_all.py --mode signoff --run-id <frozen-run-id> --build-root <fresh>`）；冻结树必须 clean，且需 lead 确认冻结 SHA。
- 未覆盖/仅切片：(a) 组退出跨进程崩溃/重启持久化（blocked，归 WP-17/M6b 与 U3 边界）；(b) 真实多进程/隔离下角色与组退出（WP-16/18/U6）；(c) U1–U10 全部未提供，整项/门签收仍受其约束；(d) 本切片不替代 T5 其他 MPS 证据，不关闭 MPS-28/MPS-22 整项。

## 6 复跑

```sh
# 在 WSL（Linux-only 验收环境）中，从仓库根执行：
python3 tests/v111/independent/m10/wp11-12/scripts/run_all.py \
  --mode preflight --run-id <new-run-id> \
  --build-root /var/tmp/lv-mps-m10-wp1112-preflight
```

`scripts/build_probes.sh <repo-root> <lib-build-dir> <probe-out-dir>` 可单独编译探针。runner 每次在全新 `<build-root>/lib` 构建 `v111-build v111-cic v111-plugins`，记录 env/header/lib/kplug SHA 与全部 raw 日志；拒绝覆盖既有 run-id。
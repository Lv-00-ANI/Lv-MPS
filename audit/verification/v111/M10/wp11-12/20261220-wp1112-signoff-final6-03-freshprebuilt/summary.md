# M10 WP-11/12 independent run `20261220-wp1112-signoff-final6-03-freshprebuilt` (signoff)

- overall: **blocked** — formal signoff
- git head: `4963737ba9fff1c252fcb73857815bbb903683f6`, dirty=True, status_count=213, diff_sha256=fbdedc8f43bb3c4fa96dc4ab88f5fbaa901c2f609ff3204908df3614be218c18
- build rc: 0
- freeze manifest: `/mnt/c/Users/xingg/Desktop/lv-MPS/audit/verification/v111/M10/freeze-sha-final6.txt` sha256=35462cf4d7d9d20ccd632fe1bda8d92316a3f1e076cf0e1e17080acecc533a2e
- freeze SHA: frozen artifacts matched True; fresh build matched manifest True (25 items)

## M10-WP11-P01 — MPS-28 unified execution domain and composable roles

- status: **passed**
- counts: {"summary": true, "probe": "M10-WP11-P01", "backend": "real-abi", "expected": 53, "checked": 53, "passes": 53, "failures": 0, "blocked": 0, "total_cases": 53}

| case | status | detail |
|---|---|---|
| `setup.boot_initial_group_committed` | pass | err=0 (LV_OK) detail= |
| `setup.protocol_lifecycle_services` | pass | err=0 (LV_OK) detail= |
| `setup.effect_service_context_local` | pass | err=0 (LV_OK) detail= |
| `setup.role_cells_created` | pass | err=0 |
| `setup.domain_initial_root` | pass | err=0 detail= |
| `setup.definition_registered` | pass | err=0 detail= |
| `pos_roles_same_cell.distinct_identity_additive_roles` | pass | biz=13 shared=14 roles_shared=17 |
| `pos_roles_same_cell.same_impl_declared_for_business_and_composite_cell` | pass | biz_err=0 shared_err=0 |
| `pos_roles_same_cell.protocol_instance_role_on_composite_cell` | pass | create=0 publish=0 state=2 |
| `neg_protocol_as_cell.missing_instance_role_rejected` | pass | err=20 detail=protocol.scope |
| `pos_roles_same_cell.task_created_as_child_cell` | pass | err=0 task_roles=0x2 ti.parent=1295069266/17 parent=1295069266/17 task=18 detail= |
| `pos_task_inline_boundaries.task_activated_child_of_parent` | pass | err=0 state=3 parent_children=1 detail= |
| `pos_roles_same_cell.default_task_lacks_protocol_role` | pass | default_roles=0x2 create_instance_err=20 detail=protocol.scope |
| `pos_roles_same_cell.task_takes_protocol_instance_role` | pass | task_err=0 roles=0x6 activate=0 create=0 publish=0 inst_state=2 detail= |
| `pos_roles_same_cell.legacy_task_spec_defaults_to_task_only` | pass | err=0 roles=0x2 inst_err=20 detail=protocol.scope |
| `pos_roles_same_cell.child_task_does_not_inherit_parent_roles` | pass | err=0 parent_roles=0x17 child_roles=0x2 |
| `pos_roles_same_cell.invalid_task_roles_and_size_rejected_no_side_effect` | pass | unknown_err=255 reason=24 det=lifecycle.args cell_valid=0 size_err=255 size_det=lifecycle.args children 3->3 |
| `ctrl_role_change.role_bits_stable_across_transition` | pass | roles_before=17 after=17 state=4 |
| `ctrl_role_change.new_identity_not_mutated_role` | pass | err=0 new_instance=22 |
| `neg_role_grants.all_roles_without_auth_denied` | pass | err=30 (E_NOT_READY) called=0 detail= |
| `ctrl_role_change.zero_role_bits_with_auth_allowed` | pass | err=0 called=1 reason=0 detail= loc=lvmps_gate_finish dbg_bind=0 bepoch=1 bcv=1 gvep=1 gvcv=1 reqep=1 reqcv=1 |
| `neg_role_grants.governance_actor_field_grants_no_authority` | pass | governance evidence accepted err=0 (authority still requires gate admission) |
| `neg_role_grants.meta_role_holder_gate_denied` | pass | err=30 called=0 |
| `neg_role_grants.stale_control_gen_rejected` | pass | err=20 detail=protocol.control_stale |
| `neg_role_grants.stale_control_left_no_definition` | pass | err=20 |
| `neg_role_grants.task_all_roles_without_auth_denied` | pass | task_err=0 roles=0x3ff gate_err=30 called=0 |
| `ctrl_role_change.task_all_roles_with_auth_behaves_as_ordinary_cell` | pass | bind=0 gate_err=0 called=1 |
| `neg_protocol_as_cell.definition_creates_no_cell` | pass | err=0 roots_before=18 after=18 |
| `neg_protocol_as_cell.definition_identity_is_not_a_cell` | pass | cell_get_err=10 |
| `neg_protocol_as_cell.instance_with_definition_cell_rejected` | pass | err=10 detail=protocol.candidate |
| `pos_task_inline_boundaries.parent_bound` | pass | bind parent err=0 detail= |
| `pos_task_inline_boundaries.task_does_not_inherit_parent_auth` | pass | err=30 (E_NOT_READY) called=0 detail= |
| `pos_task_inline_boundaries.task_independent_view_exceeds_parent` | pass | task_err=0 called=1 parent_over_limit_rejected=1 detail= |
| `pos_task_inline_boundaries.parent_own_view_allows` | pass | err=0 called=1 |
| `pos_task_inline_boundaries.effect_domains_distinct_with_task_parent_link` | pass | err=0 parent_dom=1 task_dom=2 detail= |
| `pos_task_inline_boundaries.effect_ledger_independent` | pass | tmpl=0 begin=0 task_count=1 parent_count=0 detail= |
| `pos_task_inline_boundaries.close_refused_with_unsettled_contribution` | pass | close=30 detail=effect.domain_state state=1 |
| `pos_task_inline_boundaries.closing_task_domain_leaves_parent_open` | pass | de=0 close=0 task_state=3 parent_state=1 |
| `pos_task_inline_boundaries.sibling_created` | pass | err=0 |
| `pos_task_inline_boundaries.task_running_before_stop` | pass | err=0 called=1 |
| `pos_task_inline_boundaries.stop_closes_task_admission_only` | pass | err=0 task_state=4 admission_closed=1 sibling_state=3 detail= |
| `pos_task_inline_boundaries.stopped_task_new_admission_rejected` | pass | err=31 called=0 |
| `pos_task_inline_boundaries.parent_admission_survives_task_stop` | pass | parent_err=0 called=1 sibling_state=3 |
| `ctrl_last_user_exit.task_destroy_is_scoped` | pass | drain_err=0 drain_state=5 destroy_err=0 task_state=6 parent_state=3 |
| `fault_task_stop.inflight_admission_held` | pass | req=0 admit=0 in_flight=1 |
| `fault_task_stop.stop_with_inflight_rejects_new_admission` | pass | stop=0 state=4 closed=1 new=31 called=0 |
| `fault_task_stop.inflight_ticket_settles_and_clears` | pass | finish=0 in_flight=0 detail= |
| `fault_task_stop.drains_after_inflight_settles` | pass | drain=0 state=5 reasons=0 |
| `fault_task_stop.failed_child_isolated_from_parent` | pass | fail=0 child_err=30 child_called=0 parent_err=0 parent_called=1 |
| `fault_task_stop.ancestor_stop_blocks_child_admission` | pass | stop=0 child_err=31 child_called=0 child_state=3 |
| `fault_task_stop.propagated_stop_reaches_child` | pass | stop=0 children_stopping=1 child_state=4 |
| `fault_task_stop.other_root_unaffected_by_parent_stop` | pass | other_state=3 |
| `fault_task_stop.handover_preserves_identity_owner_changes` | pass | err=0 detail= |

## M10-WP12-P01 — MPS-22 module group does not hold member lifecycle

- status: **blocked**
- counts: {"summary": true, "probe": "M10-WP12-P01", "backend": "real-abi", "expected": 27, "checked": 26, "passes": 26, "failures": 0, "blocked": 1, "total_cases": 27}

| case | status | detail |
|---|---|---|
| `setup.boot_initial_group_committed` | pass | err=0 (LV_OK) detail= |
| `setup.protocol_lifecycle_services` | pass | err=0 detail= |
| `setup.cells_created` | pass | err=0 |
| `setup.domain_initial_root` | pass | err=0 detail= |
| `setup.two_definitions_registered` | pass | err=0 detail= |
| `setup.shared_impl_declares_two_protocols` | pass | err=0 impl_count=2 detail= |
| `setup.two_groups_registered` | pass | err=0 g1=756a75fca437c3d1 g2=e46a287786408452 detail= |
| `pos_two_groups_shared_instance.two_published_instances_on_same_impl_cell` | pass | err=0 i1=1 i2=2 |
| `setup.deps_kernel_plugin_opened` | pass | err=0 |
| `pos_two_groups_shared_instance.two_consumers_use_shared_provider` | pass | err=0 s1=2 s2=2 detail= |
| `pos_two_groups_shared_instance.same_impl_member_of_both` | pass | s1=1 s2=1 c1=1 c2=1 errs=0/0/0/0 |
| `pos_two_groups_shared_instance.baseline_counts` | pass | groups=2 impls=1 published=2 |
| `neg_group_kills_other.remove_group_with_published_relation_requires_attestation` | pass | err=30 detail=protocol.relation get=0 inst=2 |
| `neg_stale_index.revoke_impl_updates_both_groups_without_touching_instances` | pass | revoke=0 before=1/1 after=0/0 cell=3 inst=2 |
| `neg_stale_index.rejoin_impl_restores_membership_once` | pass | re=0 classify=0 count=1 |
| `fault_concurrent_group_exit.group_exit_race_keeps_g2_service` | pass | spawned=8 removes_ok=1 others_ok=6 (expect 1 / 6) |
| `fault_concurrent_group_exit.g2_and_instances_alive_after_race` | pass | eval=0 state=1 cell=3 |
| `pos_two_groups_shared_instance.exit_g1_keeps_g2_and_instances` | pass | gone=20 g2=0 member=1 inst=0 cell=3 deps=0 state=2 |
| `neg_stale_index.removed_group_has_no_stale_rows` | pass | classify=20 eval=20 groups=1 detail=protocol.unknown |
| `pos_two_groups_shared_instance.rejoin_g1_member_once_g2_stable` | pass | rejoin=0 c1=1 c2=1 |
| `ctrl_last_user_exit.last_consumer_withdraw_breaks_resolution` | pass | withdraw=0 resolve=0 state=1 |
| `ctrl_last_user_exit.instance_withdraw_retire_requires_attestation` | pass | withdraw=0 retire=0 state=4 |
| `ctrl_last_user_exit.last_user_exit_enables_group_exit_without_destroy` | pass | remove_g2=0 i1_state=2 cell=3 |
| `ctrl_last_user_exit.remove_remaining_group_keeps_instance_and_cell` | pass | remove=0 inst=2 cell=3 |
| `ctrl_last_user_exit.retire_instance_does_not_destroy_cell` | pass | withdraw=0 retire=0 inst=4 cell=3 |
| `ctrl_last_user_exit.explicit_cell_destroy_after_all_users_released` | pass | transition=0 state=6 |
| `fault_concurrent_group_exit.crash_restart_persistence` | blocked | protocol_system has no durable/restart surface in this slice; group exit across process crash/restart requires WP-17/M6b orchestration (not executed, not passed) |


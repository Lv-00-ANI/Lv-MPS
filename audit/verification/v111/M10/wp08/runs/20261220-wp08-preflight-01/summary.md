# M10 WP-08 independent run 20261220-wp08-preflight-01

- backend: **real-abi**
- verdict: **fail**
- source_root: /var/tmp/lv-mps-m10-wp08-src
- repo git: 4963737ba9fff1c252fcb73857815bbb903683f6 dirty=False
- lib sha256: 0bda0bd6334607a01b32383d9ec06948c8f64f0329a2ecedbb17c34c4c3d8f3f
- static surface ok: True

| probe | verdict | expected/checked | pass/fail/blocked | failed or blocked cases |
|---|---|---|---|---|
| M10-WP08-P01 | pass | 28/28 | 28/0/0 |  |
| M10-WP08-P02 | fail | 47/45 | 44/1/2 | auth_corrupt_binding_fail_closed_named; auth_provider_unavailable_fail_closed_named; verify_admission_repeated_300_stays_ready_no_capacity_leak |
| M10-WP08-P03 | fail | 27/27 | 26/1/0 | attempt3_stage8_installs_undone_no_admission_left |
| M10-WP08-P04 | fail | 31/31 | 24/7/0 | lie_auth_not_applicable_required_dimension_all_ready_zero; lie_type_not_applicable_with_declared_pin_all_ready_zero; lie_disposal_not_applicable_with_declared_version_all_ready_zero; lie_mode_not_applicable_required_dimension_all_ready_zero; lie_constraint_not_applicable_required_dimension_all_ready_zero; lie_auth_not_applicable_with_error_status_not_coerced_ready; stage8_lie_type_not_applicable_declared_pin_rejected |
| M10-WP08-P05 | pass | 9/9 | 9/0/0 |  |
| M10-WP08-P06 | pass | 8/8 | 8/0/0 |  |

## compatibility notes (not part of WP-08 verdict)

- m3_independent_p03_unmodified: verdict=fail passes=22 failures=1 raw=raw/M3-INDEPENDENT-P03.log
  - Informational: unmodified old M3 independent probe setup does not install the new D-5 explicit authorization snapshot for its assembly parent Cell, so stage 3 governance observation fails closed (E_NOT_READY/assembly.binding, AUTH missing). Old M3-style requests with the parent auth snapshot installed pass in M10-WP08-P06.
  - failed case stage_executed_in_order: stage=3 err=30 (E_NOT_READY) rec_stage=3 outcome=2 detail=assembly.binding

Evidence is append-only under this run directory; raw logs and binary/SHA data are in result.json and raw/.

# M10 WP-08 independent run 20261220-wp08-precheck-r2-01

- backend: **real-abi**
- verdict: **fail**
- source_root: /var/tmp/lv-mps-m10-wp08-r2-src
- repo git: 4963737ba9fff1c252fcb73857815bbb903683f6 dirty=True
- lib sha256: 815d2f4a922ac3449e5ca8620ff6aec1c95436b4925eb4af8683a5e6b4bec48d
- static surface ok: True

| probe | verdict | expected/checked | pass/fail/blocked | failed or blocked cases |
|---|---|---|---|---|
| M10-WP08-P01 | pass | 28/28 | 28/0/0 |  |
| M10-WP08-P02 | blocked | 47/45 | 45/0/2 | auth_corrupt_binding_fail_closed_named; auth_provider_unavailable_fail_closed_named |
| M10-WP08-P03 | pass | 27/27 | 27/0/0 |  |
| M10-WP08-P04 | fail | 31/31 | 30/1/0 | normalize_undeclared_type_disposal_forced_not_applicable |
| M10-WP08-P05 | fail | 9/9 | 8/1/0 | verify_admission_after_valid_configure_uses_verifier |
| M10-WP08-P06 | pass | 8/8 | 8/0/0 |  |

## compatibility notes (not part of WP-08 verdict)

- m3_independent_p03_unmodified: verdict=fail passes=22 failures=1 raw=raw/M3-INDEPENDENT-P03.log
  - Informational: unmodified old M3 independent probe setup does not install the new D-5 explicit authorization snapshot for its assembly parent Cell, so stage 3 governance observation fails closed (E_NOT_READY/assembly.binding, AUTH missing). Old M3-style requests with the parent auth snapshot installed pass in M10-WP08-P06.
  - failed case stage_executed_in_order: stage=3 err=30 (E_NOT_READY) rec_stage=3 outcome=2 detail=assembly.binding

Evidence is append-only under this run directory; raw logs and binary/SHA data are in result.json and raw/.

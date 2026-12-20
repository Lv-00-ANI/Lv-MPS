# M10 WP-08 independent run 20261220-wp08-signoff-final6-02

- backend: **real-abi**
- verdict: **blocked**
- source_root: /var/tmp/lv-mps-m10-wp08-final6-src2
- repo git: 4963737ba9fff1c252fcb73857815bbb903683f6 dirty=True
- lib sha256: 9c7c927d157dda6b727719d082d1c378c623b24f76f028e9601263acaf00a41b
- static surface ok: True

- freeze verification: False
| probe | verdict | expected/checked | pass/fail/blocked | failed or blocked cases |
|---|---|---|---|---|
| M10-WP08-P01 | pass | 28/28 | 28/0/0 |  |
| M10-WP08-P02 | blocked | 47/45 | 45/0/2 | auth_corrupt_binding_fail_closed_named; auth_provider_unavailable_fail_closed_named |
| M10-WP08-P03 | pass | 27/27 | 27/0/0 |  |
| M10-WP08-P04 | pass | 32/32 | 32/0/0 |  |
| M10-WP08-P05 | pass | 9/9 | 9/0/0 |  |
| M10-WP08-P06 | pass | 8/8 | 8/0/0 |  |

## compatibility notes (not part of WP-08 verdict)

- m3_independent_p03_unmodified: verdict=fail passes=22 failures=1 raw=raw/M3-INDEPENDENT-P03.log
  - Informational: unmodified old M3 independent probe setup does not install the new D-5 explicit authorization snapshot for its assembly parent Cell, so stage 3 governance observation fails closed (E_NOT_READY/assembly.binding, AUTH missing). Old M3-style requests with the parent auth snapshot installed pass in M10-WP08-P06.
  - failed case stage_executed_in_order: stage=3 err=30 (E_NOT_READY) rec_stage=3 outcome=2 detail=assembly.binding

Evidence is append-only under this run directory; raw logs and binary/SHA data are in result.json and raw/.

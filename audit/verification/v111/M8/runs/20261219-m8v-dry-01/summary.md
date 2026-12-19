# M8 run summary 20261219-m8v-dry-01

- backend: real-abi; signoff_acceptance: False; all_pass: False; build_ok: False
- git_head: e1f1a39dc7b5057e27a200eda804ed88c39ea408; tree_hash: 0f02d699068ca2d6; dirty: True
- budget_declared: false (U9) -> MPS-17 observations only, NOT pass; MPS-12/48 not closed

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M8-P01 | fail | 0 | 0 | 0 | 0 | 0 |
| M8-P02 | fail | 0 | 0 | 0 | 0 | 0 |
| M8-P03 | fail | 0 | 0 | 0 | 0 | 0 |
| M8-P04 | fail | 0 | 0 | 0 | 0 | 0 |
| M8-P05 | fail | 0 | 0 | 0 | 0 | 0 |
| M8-P06 | fail | 0 | 0 | 0 | 0 | 0 |
| M8-P07 | fail | 0 | 0 | 0 | 0 | 0 |

## EU
- EU1 real OS isolation admission and actual enforcement (O1): fail
- EU2 untrusted cannot bypass / no silent downgrade / mode-trust axes (O1/O3): fail
- EU3 hot-path runtime cost observation (alloc/syscall/lock/clock/latency) (O2): fail
- EU4 N/10N meta-domain increment and boundary control (MPS-02/17): fail
- EU5 slow path cost / strict-hot / type service slow checker (O2.6): fail
- EU6 observability zero-alloc/disableable/bounded/no decision change (O2.5): fail
- EU7 static reachability and applicability honesty (O2.3/O2.7): fail
- EU8 real multiprocess control vs isolated worker slice (O3.2): fail
- EU9 evidence/dependencies/runner self-test/independence (MPS-18 slice): fail

## MPS slices (M8 only; no MPS item/gate closed)
- MPS-02 meta system does not carry per-task business decisions (M8 slice): fail
- MPS-07 revocation semantics (M8 slice: real isolation as resource-entry fence evidence only): fail
- MPS-12 control process separable from instances (M8 slice): fail
- MPS-17 high-frequency mechanism path has checkable upper bound (observations only; budget undeclared): observations_only (budget undeclared: U9; not pass)
- MPS-48 meta-process rebuild and recovery binding (not covered in M8; M6c P06 blocked): not_executed
- MPS-51 restricted/unrestricted modes and explicit grants (M8 slice: trust/isolation axes): fail

# M8 run summary 20261219-m8v-vm1-signoff-02

- backend: real-abi; signoff_acceptance: True; all_pass: False; build_ok: True
- git_head: e1f1a39dc7b5057e27a200eda804ed88c39ea408; tree_hash: bcb3b96f20d716dc; dirty: True
- budget_declared: false (U9) -> MPS-17 observations only, NOT pass; MPS-12/48 not closed

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M8-P01 | pass | 21 | 21 | 21 | 0 | 0 |
| M8-P02 | pass | 24 | 24 | 24 | 0 | 0 |
| M8-P03 | fail | 19 | 19 | 17 | 2 | 0 |
| M8-P04 | pass | 14 | 14 | 14 | 0 | 0 |
| M8-P05 | pass | 11 | 11 | 11 | 0 | 0 |
| M8-P06 | fail | 10 | 10 | 9 | 1 | 0 |
| M8-P07 | pass | 14 | 14 | 14 | 0 | 0 |

## EU
- EU1 real OS isolation admission and actual enforcement (O1): pass
- EU2 untrusted cannot bypass / no silent downgrade / mode-trust axes (O1/O3): pass
- EU3 hot-path runtime cost observation (alloc/syscall/lock/clock/latency) (O2): fail
- EU4 N/10N meta-domain increment and boundary control (MPS-02/17): pass
- EU5 slow path cost / strict-hot / type service slow checker (O2.6): pass
- EU6 observability zero-alloc/disableable/bounded/no decision change (O2.5): pass
- EU7 static reachability and applicability honesty (O2.3/O2.7): fail
- EU8 real multiprocess control vs isolated worker slice (O3.2): pass
- EU9 evidence/dependencies/runner self-test/independence (MPS-18 slice): pass

## MPS slices (M8 only; no MPS item/gate closed)
- MPS-02 meta system does not carry per-task business decisions (M8 slice): pass
- MPS-07 revocation semantics (M8 slice: real isolation as resource-entry fence evidence only): pass
- MPS-12 control process separable from instances (M8 slice): pass
- MPS-17 high-frequency mechanism path has checkable upper bound (observations only; budget undeclared): observations_only (budget undeclared: U9; not pass)
- MPS-48 meta-process rebuild and recovery binding (not covered in M8; M6c P06 blocked): not_executed
- MPS-51 restricted/unrestricted modes and explicit grants (M8 slice: trust/isolation axes): pass

freeze_sha: all_match=True checked=15 mismatches=0

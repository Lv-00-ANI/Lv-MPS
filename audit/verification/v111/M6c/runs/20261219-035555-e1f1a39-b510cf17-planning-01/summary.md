# M6c run summary 20261219-035555-e1f1a39-b510cf17-planning-01

- backend: planning; acceptance: False; all_pass: False

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M6c-P01 | not_run | 0 | 0 | 0 | 0 | 0 |
| M6c-P02 | not_run | 0 | 0 | 0 | 0 | 0 |
| M6c-P03 | not_run | 0 | 0 | 0 | 0 | 0 |
| M6c-P04 | not_run | 0 | 0 | 0 | 0 | 0 |
| M6c-P05 | not_run | 0 | 0 | 0 | 0 | 0 |
| M6c-P06 | not_run | 0 | 0 | 0 | 0 | 0 |
| M6c-P07 | fail | 10 | 10 | 7 | 3 | 0 |
| M6c-P08 | pass | 10 | 10 | 10 | 0 | 0 |

## EU
- EU1 trust/isolation two axes, no signature verification, actual enforcement: fail
- EU2 xproc channel / SCM_RIGHTS / send != execute: fail
- EU3 remote four states / minimal proof / shm: fail
- EU4 control generation uniqueness / handover 6 / rebuild 6: fail
- EU5 A0-A3 / A2 old contract / no self-approval: fail
- EU6 commit CAS / old retention / rollback new gen / retire hold release: fail
- EU7 compatible bootstrap decided by actual dependencies: fail
- EU8 Stage-0 supervision / unique control gen / restart fence / spawn refusal: fail
- EU9 static surface / independence / no false pass / runner self-test: fail
- EU10 evidence and dependencies (MPS-18/49 slice): fail

## MPS slices (M6c only; no MPS item or G gate is closed)
- MPS-12 control process separable from instances (M6c slice): not_executed
- MPS-19 bootstrap checked by old rules, no self-approval (M6c slice): not_executed
- MPS-31 any compatible version bootstrap (M6c slice): not_executed
- MPS-48 meta-process rebuild and recovery binding (M6c slice): not_executed
- MPS-49 startup order / default fault handling / plugin replace (M6c slice): not_executed
- MPS-51 restricted/unrestricted modes and explicit grants (M6c slice): not_executed

# M6c run summary 20261220-m6cv-p06-dry-02

- backend: real-abi; signoff_acceptance: False; all_pass: False
- git_head: 4963737ba9fff1c252fcb73857815bbb903683f6; tree_hash: e3b0c44298fc1c14; dirty: False

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M6c-P01 | fail | 0 | 0 | 0 | 0 | 0 |
| M6c-P02 | fail | 0 | 0 | 0 | 0 | 0 |
| M6c-P03 | fail | 0 | 0 | 0 | 0 | 0 |
| M6c-P04 | fail | 0 | 0 | 0 | 0 | 0 |
| M6c-P05 | fail | 0 | 0 | 0 | 0 | 0 |
| M6c-P06 | fail | 0 | 0 | 0 | 0 | 0 |
| M6c-P07 | fail | 0 | 0 | 0 | 0 | 0 |
| M6c-P08 | fail | 0 | 0 | 0 | 0 | 0 |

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
- MPS-12 control process separable from instances (M6c slice): fail
- MPS-19 bootstrap checked by old rules, no self-approval (M6c slice): fail
- MPS-31 any compatible version bootstrap (M6c slice): fail
- MPS-48 meta-process rebuild and recovery binding (M6c slice): fail
- MPS-49 startup order / default fault handling / plugin replace (M6c slice): fail
- MPS-51 restricted/unrestricted modes and explicit grants (M6c slice): fail

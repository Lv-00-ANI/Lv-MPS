# M6c run summary 20261220-m6cv-final6-signoff-01

- backend: real-abi; signoff_acceptance: True; all_pass: True
- git_head: 4963737ba9fff1c252fcb73857815bbb903683f6; tree_hash: e3b0c44298fc1c14; dirty: False

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M6c-P01 | pass | 22 | 22 | 22 | 0 | 0 |
| M6c-P02 | pass | 27 | 27 | 27 | 0 | 0 |
| M6c-P03 | pass | 56 | 56 | 56 | 0 | 0 |
| M6c-P04 | pass | 22 | 22 | 22 | 0 | 0 |
| M6c-P05 | pass | 49 | 49 | 49 | 0 | 0 |
| M6c-P06 | pass | 23 | 23 | 23 | 0 | 0 |
| M6c-P07 | pass | 10 | 10 | 10 | 0 | 0 |
| M6c-P08 | pass | 10 | 10 | 10 | 0 | 0 |

## EU
- EU1 trust/isolation two axes, no signature verification, actual enforcement: pass
- EU2 xproc channel / SCM_RIGHTS / send != execute: pass
- EU3 remote four states / minimal proof / shm: pass
- EU4 control generation uniqueness / handover 6 / rebuild 6: pass
- EU5 A0-A3 / A2 old contract / no self-approval: pass
- EU6 commit CAS / old retention / rollback new gen / retire hold release: pass
- EU7 compatible bootstrap decided by actual dependencies: pass
- EU8 Stage-0 supervision / unique control gen / restart fence / spawn refusal: pass
- EU9 static surface / independence / no false pass / runner self-test: pass
- EU10 evidence and dependencies (MPS-18/49 slice): pass

## MPS slices (M6c only; no MPS item or G gate is closed)
- MPS-12 control process separable from instances (M6c slice): pass
- MPS-19 bootstrap checked by old rules, no self-approval (M6c slice): pass
- MPS-31 any compatible version bootstrap (M6c slice): pass
- MPS-48 meta-process rebuild and recovery binding (M6c slice): pass
- MPS-49 startup order / default fault handling / plugin replace (M6c slice): pass
- MPS-51 restricted/unrestricted modes and explicit grants (M6c slice): pass

freeze_sha: all_match=True checked=25 mismatches=0

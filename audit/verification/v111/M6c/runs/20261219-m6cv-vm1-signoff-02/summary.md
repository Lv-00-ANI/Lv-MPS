# M6c run summary 20261219-m6cv-vm1-signoff-02

- backend: real-abi; signoff_acceptance: True; all_pass: True
- git_head: e1f1a39dc7b5057e27a200eda804ed88c39ea408; tree_hash: 96947486546522e5; dirty: True

| probe | verdict | expected | checked | passes | failures | blocked |
|---|---|---|---|---|---|---|
| M6c-P01 | pass | 22 | 22 | 22 | 0 | 0 |
| M6c-P02 | pass | 27 | 27 | 27 | 0 | 0 |
| M6c-P03 | pass | 51 | 51 | 51 | 0 | 0 |
| M6c-P04 | pass | 22 | 22 | 22 | 0 | 0 |
| M6c-P05 | pass | 49 | 49 | 49 | 0 | 0 |
| M6c-P06 | blocked | 1 | 0 | 0 | 0 | 1 |
| M6c-P07 | pass | 10 | 10 | 10 | 0 | 0 |
| M6c-P08 | pass | 10 | 10 | 10 | 0 | 0 |

## EU
- EU1 trust/isolation two axes, no signature verification, actual enforcement: pass
- EU2 xproc channel / SCM_RIGHTS / send != execute: pass
- EU3 remote four states / minimal proof / shm: pass
- EU4 control generation uniqueness / handover 6 / rebuild 6: blocked
- EU5 A0-A3 / A2 old contract / no self-approval: pass
- EU6 commit CAS / old retention / rollback new gen / retire hold release: pass
- EU7 compatible bootstrap decided by actual dependencies: pass
- EU8 Stage-0 supervision / unique control gen / restart fence / spawn refusal: pass
- EU9 static surface / independence / no false pass / runner self-test: pass
- EU10 evidence and dependencies (MPS-18/49 slice): pass

## MPS slices (M6c only; no MPS item or G gate is closed)
- MPS-12 control process separable from instances (M6c slice): blocked
- MPS-19 bootstrap checked by old rules, no self-approval (M6c slice): pass
- MPS-31 any compatible version bootstrap (M6c slice): pass
- MPS-48 meta-process rebuild and recovery binding (M6c slice): blocked
- MPS-49 startup order / default fault handling / plugin replace (M6c slice): pass
- MPS-51 restricted/unrestricted modes and explicit grants (M6c slice): pass

freeze_sha: all_match=True checked=15 mismatches=0

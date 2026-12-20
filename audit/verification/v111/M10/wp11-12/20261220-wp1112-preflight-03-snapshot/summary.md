# M10 WP-11/12 independent run `20261220-wp1112-preflight-03-snapshot` (preflight)

- overall: **failed** (preflight is not signoff)
- git head: `4963737ba9fff1c252fcb73857815bbb903683f6`, dirty=False
- build rc: None

## M10-WP11-P01 — MPS-28 unified execution domain and composable roles

- status: **failed**
- counts: {"summary": true, "probe": "M10-WP11-P01", "backend": "real-abi", "expected": 47, "checked": 47, "passes": 46, "failures": 1, "blocked": 0, "total_cases": 47}

| case | status | detail |
|---|---|---|
| `` | pass | err=0 (LV_OK) detail= |
| `` | pass | err=0 (LV_OK) detail= |
| `` | pass | err=0 (LV_OK) detail= |
| `` | pass | err=0 |
| `` | pass | err=0 detail= |
| `` | pass | err=0 detail= |
| `` | pass | biz=13 shared=14 roles_shared=17 |
| `` | pass | biz_err=0 shared_err=0 |
| `` | pass | create=0 publish=0 state=2 |
| `` | pass | err=20 detail=protocol.scope |
| `` | pass | err=0 task_roles=0x0 ti.parent=1295069266/17 parent=1295069266/17 task=18 detail= |
| `` | pass | err=0 state=3 parent_children=1 detail= |
| `` | fail | GAP: create_instance on lifecycle task rejected err=20 (E_OUT_OF_SCOPE) detail=protocol.scope; task spec carries no roles and no public role-change op |
| `` | pass | roles_before=17 after=17 state=4 |
| `` | pass | err=0 new_instance=19 |
| `` | pass | err=30 (E_NOT_READY) called=0 detail= |
| `` | pass | err=0 called=1 reason=0 detail= loc=lvmps_gate_finish dbg_bind=0 bepoch=1 bcv=1 gvep=1 gvcv=1 reqep=1 reqcv=1 |
| `` | pass | governance evidence accepted err=0 (authority still requires gate admission) |
| `` | pass | err=30 called=0 |
| `` | pass | err=20 detail=protocol.control_stale |
| `` | pass | err=20 |
| `` | pass | err=0 roots_before=18 after=18 |
| `` | pass | cell_get_err=10 |
| `` | pass | err=10 detail=protocol.candidate |
| `` | pass | bind parent err=0 detail= |
| `` | pass | err=30 (E_NOT_READY) called=0 detail= |
| `` | pass | task_err=0 called=1 parent_over_limit_rejected=1 detail= |
| `` | pass | err=0 called=1 |
| `` | pass | err=0 parent_dom=1 task_dom=2 detail= |
| `` | pass | tmpl=0 begin=0 task_count=1 parent_count=0 detail= |
| `` | pass | close=30 detail=effect.domain_state state=1 |
| `` | pass | de=0 close=0 task_state=3 parent_state=1 |
| `` | pass | err=0 |
| `` | pass | err=0 called=1 |
| `` | pass | err=0 task_state=4 admission_closed=1 sibling_state=3 detail= |
| `` | pass | err=31 called=0 |
| `` | pass | parent_err=0 called=1 sibling_state=3 |
| `` | pass | drain_err=0 drain_state=5 destroy_err=0 task_state=6 parent_state=3 |
| `` | pass | req=0 admit=0 in_flight=1 |
| `` | pass | stop=0 state=4 closed=1 new=31 called=0 |
| `` | pass | finish=0 in_flight=0 detail= |
| `` | pass | drain=0 state=5 reasons=0 |
| `` | pass | fail=0 child_err=30 child_called=0 parent_err=0 parent_called=1 |
| `` | pass | stop=0 child_err=31 child_called=0 child_state=3 |
| `` | pass | stop=0 children_stopping=1 child_state=4 |
| `` | pass | other_state=3 |
| `` | pass | err=0 detail= |

## M10-WP12-P01 — MPS-22 module group does not hold member lifecycle

- status: **blocked**
- counts: {"summary": true, "probe": "M10-WP12-P01", "backend": "real-abi", "expected": 27, "checked": 26, "passes": 26, "failures": 0, "blocked": 1, "total_cases": 27}

| case | status | detail |
|---|---|---|
| `` | pass | err=0 (LV_OK) detail= |
| `` | pass | err=0 detail= |
| `` | pass | err=0 |
| `` | pass | err=0 detail= |
| `` | pass | err=0 detail= |
| `` | pass | err=0 impl_count=2 detail= |
| `` | pass | err=0 g1=756a75fca437c3d1 g2=e46a287786408452 detail= |
| `` | pass | err=0 i1=1 i2=2 |
| `` | pass | err=0 |
| `` | pass | err=0 s1=2 s2=2 detail= |
| `` | pass | s1=1 s2=1 c1=1 c2=1 errs=0/0/0/0 |
| `` | pass | groups=2 impls=1 published=2 |
| `` | pass | err=30 detail=protocol.relation get=0 inst=2 |
| `` | pass | revoke=0 before=1/1 after=0/0 cell=3 inst=2 |
| `` | pass | re=0 classify=0 count=1 |
| `` | pass | spawned=8 removes_ok=1 others_ok=6 (expect 1 / 6) |
| `` | pass | eval=0 state=1 cell=3 |
| `` | pass | gone=20 g2=0 member=1 inst=0 cell=3 deps=0 state=2 |
| `` | pass | classify=20 eval=20 groups=1 detail=protocol.unknown |
| `` | pass | rejoin=0 c1=1 c2=1 |
| `` | pass | withdraw=0 resolve=0 state=1 |
| `` | pass | withdraw=0 retire=0 state=4 |
| `` | pass | remove_g2=0 i1_state=2 cell=3 |
| `` | pass | remove=0 inst=2 cell=3 |
| `` | pass | withdraw=0 retire=0 inst=4 cell=3 |
| `` | pass | transition=0 state=6 |
| `` | blocked | protocol_system has no durable/restart surface in this slice; group exit across process crash/restart requires WP-17/M6b orchestration (not executed, not passed) |


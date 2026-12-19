/* LVMPS-NEG: reason=E_CONSTRAINT_CHANGED exit=1 side_effect=0 */
/* M2 negative: after explicit view invalidation the gate rejects with
 * E_CONSTRAINT_CHANGED (VERSION_MISMATCH), invokes zero targets and appends a
 * BLOCKED fault fact. */
#include "unit/m2_type_test_util.h"

#define NEGV_TAG 0x4621u
#define NEGV_ID UINT64_C(0x4621)

int main(void)
{
    m1ty_env e;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record t1;
    lv_check_view_filter f;
    lv_check_view_result vr;
    m1ty_task task;
    m1ty_target_obs tobs;
    lv_gate_request req;
    lv_finish_report rep;
    uint32_t fb = 0u;
    uint32_t fa = 0u;
    lv_err err;
    lv_err e1;
    int ok;

    err = m1ty_env_start(&e, 1, 1);
    if (err != LV_OK) {
        return 2;
    }
    err = m2ty_model("negview", model, sizeof(model), &mlen, &mhash);
    if (err == LV_OK) {
        err = m2ty_add_versioned_pair(&e, NEGV_ID, NEGV_TAG, "negview", 1u,
                                      UINT64_C(0x8888), NULL, model, mlen,
                                      mhash, m1ty_check_legal, NULL, &t1);
    }
    if (err != LV_OK) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = NEGV_ID;
    memset(&vr, 0, sizeof(vr));
    vr.struct_size = (uint32_t)sizeof(vr);
    err = e.ts->invalidate_check_views(e.ts->ctx, &f, LV_REASON_VERSION_MISMATCH,
                                       &vr, &e.diag);
    if (err != LV_OK || vr.invalidated != 1u) {
        m1ty_env_stop(&e);
        return 2;
    }
    memset(&task, 0, sizeof(task));
    memset(&tobs, 0, sizeof(tobs));
    memset(&req, 0, sizeof(req));
    memset(&rep, 0, sizeof(rep));
    err = m1ty_make_task(&e, 64u, 4u, 1u, &task);
    if (err == LV_OK) {
        err = m1ty_fill_request(&e, &task, NEGV_TAG, &req);
    }
    (void)lvmps_fault_count(e.faults, &fb);
    if (err == LV_OK) {
        e1 = lvmps_gate_invoke(e.gate, &req, m1ty_target_count, &tobs, &rep,
                               &e.diag);
    } else {
        e1 = err;
    }
    (void)lvmps_fault_count(e.faults, &fa);
    ok = e1 == LV_E_CONSTRAINT_CHANGED &&
         e.diag.reason == LV_REASON_VERSION_MISMATCH && tobs.calls == 0 &&
         tobs.effects == 0 && rep.outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
         fa == fb + 1u;
    m1ty_env_stop(&e);
    if (!ok) {
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_CONSTRAINT_CHANGED side_effect=0\n");
    return 1;
}

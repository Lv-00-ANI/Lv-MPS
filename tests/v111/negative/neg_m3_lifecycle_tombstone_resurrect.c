/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=1 side_effect=0 */
/* A retired (type_id, version) cannot be resurrected by re-registration;
 * the historical record stays, no new registration appears. */
#include "neg_m3_lifecycle_retire_util.h"

static int reregister(m1ty_env *e, n3r_env *n)
{
    lv_type_record tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.struct_size = (uint32_t)sizeof(tmp);
    return m2ty_add_versioned_pair(e, n->type_id, (uint32_t)n->type_id,
                                   "negret", 1u, 0u, NULL, n->model, n->mlen,
                                   n->mhash, NULL, NULL, &tmp);
}

int main(void)
{
    n3r_env n;
    lv_type_retire_report rep;
    lv_type_retire_stats st;
    lv_type_record hist;
    lv_err err;
    int ok;

    if (n3r_start(&n, UINT64_C(0x5204)) != LV_OK) {
        return 2;
    }
    err = n3r_retire_type(&n, &n.pin1, &rep, 1);
    ok = err == LV_OK && rep.outcome == (uint32_t)LV_RETIRE_OUTCOME_RETIRED;
    if (ok) {
        err = reregister(&n.ty, &n);
        ok = err == LV_E_OUT_OF_SCOPE &&
             n.ty.diag.reason == LV_REASON_OUT_OF_SCOPE &&
             n3r_detail_is(&n.ty, LVMPS_DETAIL_RETIRE_RETIRED);
    }
    if (ok) {
        memset(&hist, 0, sizeof(hist));
        hist.struct_size = (uint32_t)sizeof(hist);
        ok = n.ty.ts->get_type(n.ty.ts->ctx, n.type_id, 1u, &hist,
                               &n.ty.diag) == LV_OK &&
             hist.type_version == 1u;
    }
    if (ok) {
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        ok = n.tr->stats(n.tr->ctx, &st, &n.ty.diag) == LV_OK &&
             st.types_retired == 1u && st.resurrect_rejects == 1u;
    }
    n3r_stop(&n);
    if (!ok) {
        printf("FAIL tombstone resurrection was not rejected\n");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

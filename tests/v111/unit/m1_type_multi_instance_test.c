/* lv-MPS v1.11 unit test (M1.B): independent type-system instances.
 * Two concurrently active instances (as needed by boot-attempt failure
 * injection in one process) keep separate registries and gates, and a
 * stopped instance can be started again. */
#include "unit/m1_type_test_util.h"

int main(void) {
    m1ty_result tc;
    m1ty_env e1;
    m1ty_env e2;
    m1ty_pair p1;
    m1ty_pair p2;
    lv_type_system_stats st;
    lv_err err;
    memset(&tc, 0, sizeof(tc));

    err = m1ty_env_start(&e1, 1, 1);
    m1ty_check(&tc, "instance1_start", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m1_type_multi_instance_test");
    }
    err = m1ty_env_start(&e2, 1, 1);
    m1ty_check(&tc, "instance2_concurrent_start", err == LV_OK &&
                   e2.ts != NULL && e2.ts != e1.ts,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        m1ty_env_stop(&e1);
        return m1ty_finish(&tc, "m1_type_multi_instance_test");
    }

    err = m1ty_add_pair(&e1, UINT64_C(0x3600), 0x3600u, "inst1",
                        m1ty_check_legal, NULL, &p1);
    {
        lv_err e1r = err;
        err = m1ty_add_pair(&e2, UINT64_C(0x3601), 0x3601u, "inst2",
                            m1ty_check_legal, NULL, &p2);
        m1ty_check(&tc, "separate_types_registered_per_instance",
                   e1r == LV_OK && err == LV_OK &&
                       p1.type.type_id == UINT64_C(0x3600) &&
                       p2.type.type_id == UINT64_C(0x3601),
                   "inst1=%s inst2=%s", lvmps_err_name(e1r),
                   lvmps_err_name(err));
    }
    {
        lv_type_record rec;
        lv_err g1;
        lv_err g2;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        g1 = e1.ts->get_type(e1.ts->ctx, UINT64_C(0x3601), 1u, &rec, &e1.diag);
        g2 = e2.ts->get_type(e2.ts->ctx, UINT64_C(0x3600), 1u, &rec, &e2.diag);
        m1ty_check(&tc, "registries_are_isolated",
                   g1 == LV_E_OUT_OF_SCOPE && g2 == LV_E_OUT_OF_SCOPE,
                   "inst1_lookup_inst2=%s inst2_lookup_inst1=%s",
                   lvmps_err_name(g1), lvmps_err_name(g2));
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e1.ts->stats(e1.ts->ctx, &st, &e1.diag);
    {
        lv_type_system_stats st2;
        lv_err ebr;
        memset(&st2, 0, sizeof(st2));
        st2.struct_size = (uint32_t)sizeof(st2);
        ebr = e2.ts->stats(e2.ts->ctx, &st2, &e2.diag);
        m1ty_check(&tc, "per_instance_stats",
                   err == LV_OK && ebr == LV_OK && st.type_count == 12u &&
                       st2.type_count == 12u && st.base_type_count == 11u &&
                       st2.base_type_count == 11u,
                   "inst1_types=%u inst2_types=%u", st.type_count,
                   st2.type_count);
    }

    /* Stop instance 2 only; instance 1 remains sealed and usable. */
    m1ty_env_stop(&e2);
    {
        lv_type_record rec;
        lv_err g;
        memset(&rec, 0, sizeof(rec));
        rec.struct_size = (uint32_t)sizeof(rec);
        g = e1.ts->get_type(e1.ts->ctx, UINT64_C(0x3600), 1u, &rec, &e1.diag);
        m1ty_check(&tc, "stopping_one_instance_keeps_other_usable",
                   g == LV_OK && rec.type_id == UINT64_C(0x3600),
                   "err=%s", lvmps_err_name(g));
    }

    /* Restart a fresh instance in the same process. */
    err = m1ty_env_start(&e2, 1, 1);
    m1ty_check(&tc, "restart_instance_after_stop", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        err = m1ty_add_pair(&e2, UINT64_C(0x3602), 0x3602u, "inst2b",
                            m1ty_check_legal, NULL, &p2);
        m1ty_check(&tc, "restarted_instance_accepts_registration",
                   err == LV_OK, "err=%s", lvmps_err_name(err));
    }

    m1ty_env_stop(&e1);
    m1ty_env_stop(&e2);
    return m1ty_finish(&tc, "m1_type_multi_instance_test");
}

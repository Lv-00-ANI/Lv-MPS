/* LVMPS-NEG: reason=OUT_OF_SCOPE exit=1 side_effect=0 */
/* A3: candidate observations byte-identical to the old product must fail as
 * IDENTICAL (update.a3_copy); candidate stays rejected and no generation is
 * committed. */
#include "unit/m6c_update_test_util.h"
int main(void)
{
    static m6cu_env e; m6cu_flow f; lv_diag d; lv_err err;
    lv_update_a3_request r; lv_update_check_result ck; lv_update_attempt st;
    lv_update_generation active;
    if (!m6cu_env_init(&e, "a3copy")) return 2;
    if (!m6cu_open_update(&e)) return 2;
    if (!m6cu_flow_init(&e, &f)) return 2;
    f.obs[0].candidate_digest = f.surf[0].old_digest;
    f.obs[0].has_candidate_digest = 1u;
    m6cu_make_a3_request(&f, &r);
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->check_a3(e.upd, &r, &ck, &d);
    if (!(err == LV_E_OUT_OF_SCOPE && ck.passed == 0u && d.status == LV_E_OUT_OF_SCOPE &&
          d.reason == LV_REASON_OUT_OF_SCOPE && d.detail != NULL &&
          strcmp(d.detail, "update.a3_copy") == 0)) {
        m6cu_fail("A3 identical must reject update.a3_copy", &d);
        return 2;
    }
    if (lvmps_update_service_ops_v1()->status(e.upd, &st, &d) != LV_OK ||
        st.state != (uint32_t)LV_UPDATE_REJECTED ||
        st.a3_class != (uint32_t)LV_UPDATE_A3_IDENTICAL ||
        st.candidate_rules_active != 0u ||
        st.new_generation != 0u) {
        fprintf(stderr, "unexpected attempt state=%u a3_class=%u\n", st.state, st.a3_class);
        return 2;
    }
    if (lvmps_update_service_ops_v1()->get_active_generation(e.upd, &active, &d) != LV_E_STALE_HANDLE) {
        fprintf(stderr, "no generation may be active after A3 copy rejection\n");
        return 2;
    }
    m6cu_env_fini(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=OUT_OF_SCOPE side_effect=0\n");
    return 1;
}

/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* Negative: no TYPE_BINDING at the anchor blocks recovery (type_binding);
 * types are never run untyped or default-pass. */
#include "unit/m6b_recovery_test_util.h"

int main(void)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_binding_record rec;
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    lv_err err;

    if (!m6brec_start(&e, "negtype", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash)) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_auth_default_record(&e.domain, &rec);
    if (!m6brec_put_binding(&e, &rec)) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_mode_grant_record(&e.domain, &rec);
    if (!m6brec_put_binding(&e, &rec) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = lvmps_recovery_ops_v1()->run(e.rec, &req, &rep, &e.diag);
    if (err != LV_E_NOT_READY || e.diag.reason != LV_REASON_MISSING_COVERAGE ||
        e.diag.detail == NULL ||
        strcmp(e.diag.detail, LVMPS_RECOVERY_DETAIL_TYPE_BINDING) != 0 ||
        rep.state != (uint32_t)LV_RECOVERY_BLOCKED ||
        rep.binding_type_state != (uint32_t)LV_BINDING_STATE_ABSENT ||
        rep.type_bindings_verified != 0u) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

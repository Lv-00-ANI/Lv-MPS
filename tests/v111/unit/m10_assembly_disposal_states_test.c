/* M10 WP-08: real DisposalBinding failure states at stage 8. */
#include "unit/m10_assembly_test_util.h"

static int failures;
static void case_run(const char *name, uint32_t kind, int expired, int revoked,
                     int corrupt, int provider_down, lv_err want_err,
                     lv_reason want_reason, uint32_t want_state) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report rep;
    lv_err err;
    uint64_t id = 0u;
    uint64_t h = 0u;
    if (!m10a_start(&e, 1)) {
        (void)printf("FAIL %s setup\n", name);
        failures++;
        return;
    }
    e.provider_unavailable = provider_down;
    if (m10a_store_add(&e, e.prov0, 1u, kind, expired, revoked, corrupt, &h) ==
        0) {
        (void)printf("FAIL %s store add\n", name);
        failures++;
        m10a_stop(&e);
        return;
    }
    m10a_build(&e, &b, e.prov0);
    b.adm[0].disposal_version = 1u;
    {
        lv_assembly_info info;
        memset(&info, 0, sizeof(info));
        info.struct_size = (uint32_t)sizeof(info);
        if (e.as->begin(e.as->ctx, &b.req, &info, &e.diag) != LV_OK) {
            (void)printf("FAIL %s begin\n", name);
            failures++;
            m10a_stop(&e);
            return;
        }
        id = info.assembly_id;
    }
    if (m10a_advance_all(&e, id, 7u, &sr) != LV_OK) {
        (void)printf("FAIL %s advance7\n", name);
        failures++;
        m10a_stop(&e);
        return;
    }
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    if (err != want_err || sr.reason != (uint32_t)want_reason ||
        e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) != LV_OK ||
        rep.all_ready != 0u ||
        rep.first_failed_dimension != (uint32_t)LV_ASSEMBLY_VERIFY_DISPOSAL ||
        rep.first_status != want_err ||
        rep.first_reason != (uint32_t)want_reason ||
        rep.items[2].state != want_state) {
        (void)printf(
            "FAIL %s err=%u/%u want=%u/%u report=%u/%u dim=%u state=%u/%u\n",
            name, err, sr.reason, want_err, want_reason, rep.first_status,
            rep.first_reason, rep.first_failed_dimension, rep.items[2].state,
            want_state);
        failures++;
    }
    m10a_stop(&e);
}

int main(void) {
    case_run("disposal.corrupt", (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT,
             0, 0, 1, 0, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
             (uint32_t)LV_ASSEMBLY_VERIFY_CORRUPT);
    case_run("disposal.expired", (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT,
             1, 0, 0, 0, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
             (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH);
    case_run("disposal.revoked", (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT,
             0, 1, 0, 0, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
             (uint32_t)LV_ASSEMBLY_VERIFY_MISMATCH);
    case_run("disposal.provider_unavailable",
             (uint32_t)LV_BINDING_DISPOSAL_PLUGIN, 0, 0, 0, 1,
             LV_E_UNJUDGED, LV_REASON_DISPOSAL_UNAVAILABLE,
             (uint32_t)LV_ASSEMBLY_VERIFY_UNAVAILABLE);
    (void)printf("m10_assembly_disposal_states_test: %s failures=%d\n",
                 failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}

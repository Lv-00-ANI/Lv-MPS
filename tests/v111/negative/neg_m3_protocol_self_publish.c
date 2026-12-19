/* LVMPS-NEG: reason=E_OUT_OF_SCOPE exit=12 side_effect=0 */
/* A candidate meta protocol may not validate/approve its own installation:
 * gov.actor == candidate_cell is rejected and no control generation advances. */
#include "unit/m3_protocol_test_util.h"

int main(void) {
    m3p_env e;
    lv_meta_install_spec spec;
    lv_meta_install_record rec;
    lv_protocol_domain_record dom;
    lv_meta_selfcheck_report rep;
    lv_diag diag;
    lv_err err;

    if (!m3p_setup(&e, 1)) {
        return 1;
    }
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.flags = (uint32_t)LV_META_INSTALL_REPLACE;
    spec.realm = M3P_REALM;
    spec.old_control_gen = 1u;
    spec.candidate_cell = e.prov; /* candidate == actor */
    spec.rules_control_gen = 1u;
    spec.kernel_auth_ref = 0x1234ull;
    spec.checks_passed = (uint32_t)LV_BOOT_CHECK_MASK;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.gov = m3p_gov(&e, e.prov);
    memset(&rec, 0, sizeof(rec));
    rec.struct_size = (uint32_t)sizeof(rec);
    lvmps_diag_clear(&diag);
    err = e.ps->install_meta(e.ps->ctx, &spec, &rec, &diag);
    if (err != LV_E_OUT_OF_SCOPE || diag.reason != LV_REASON_OUT_OF_SCOPE ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_SELF_PUBLISH) != 0) {
        (void)fprintf(stderr, "unexpected: %s %s\n", lvmps_err_name(err),
                      diag.detail != NULL ? diag.detail : "");
        return 1;
    }
    memset(&dom, 0, sizeof(dom));
    dom.struct_size = (uint32_t)sizeof(dom);
    lvmps_diag_clear(&diag);
    if (e.ps->get_domain(e.ps->ctx, M3P_REALM, &dom, &diag) != LV_OK ||
        dom.control_gen != 1u || dom.controller.instance != e.root.instance) {
        (void)fprintf(stderr, "controller changed on rejected self-publish\n");
        return 1;
    }
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    lvmps_diag_clear(&diag);
    if (e.ps->selfcheck(e.ps->ctx, M3P_REALM,
                        (uint32_t)LV_META_SELFCHECK_ALL, &rep, &diag) != LV_OK ||
        rep.meta_install_count != 0u) {
        (void)fprintf(stderr, "unexpected meta install record\n");
        return 1;
    }
    m3p_neg_result(12, "E_OUT_OF_SCOPE");
    m3p_teardown(&e);
    return 12;
}

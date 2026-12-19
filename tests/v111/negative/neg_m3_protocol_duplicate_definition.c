/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=11 side_effect=0 */
/* Same (protocol_id, protocol_version) with different canonical content must
 * be rejected; the first definition stays registered unchanged. */
#include "unit/m3_protocol_test_util.h"

int main(void) {
    m3p_env e;
    lv_protocol_method m[LVMPS_PROTOCOL_METHOD_MAX];
    lv_protocol_capability c[LVMPS_PROTOCOL_CAPABILITY_MAX];
    lv_protocol_definition d;
    lv_protocol_record r;
    lv_protocol_record got;
    lv_protocol_governance g;
    lv_protocol_system_stats st;
    lv_diag diag;
    lv_err err;
    uint64_t first_hash;

    if (!m3p_setup(&e, 1)) {
        return 1;
    }
    d = m3p_echo_def(m, c, ".dup");
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    g = m3p_gov(&e, e.root);
    lvmps_diag_clear(&diag);
    err = e.ps->register_definition(e.ps->ctx, &d, &g, &r, &diag);
    if (err != LV_OK) {
        (void)fprintf(stderr, "setup register failed: %s\n", lvmps_err_name(err));
        return 1;
    }
    first_hash = r.content_hash;
    /* same key, one semantic clause differs -> different content */
    d.semantics.timing = "conflicting timing text";
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    g = m3p_gov(&e, e.root);
    lvmps_diag_clear(&diag);
    err = e.ps->register_definition(e.ps->ctx, &d, &g, &r, &diag);
    if (err != LV_E_TYPE_MISMATCH || diag.reason != LV_REASON_VERSION_MISMATCH ||
        diag.detail == NULL ||
        strcmp(diag.detail, LVMPS_DETAIL_PROTOCOL_DUPLICATE) != 0) {
        (void)fprintf(stderr, "unexpected: %s %s\n", lvmps_err_name(err),
                      diag.detail != NULL ? diag.detail : "");
        return 1;
    }
    memset(&got, 0, sizeof(got));
    got.struct_size = (uint32_t)sizeof(got);
    lvmps_diag_clear(&diag);
    if (e.ps->get_definition(e.ps->ctx, d.protocol_id, d.protocol_version, &got,
                             &diag) != LV_OK ||
        got.content_hash != first_hash ||
        strcmp(got.semantics.timing, "idempotent") != 0) {
        (void)fprintf(stderr, "original definition changed\n");
        return 1;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ps->stats(e.ps->ctx, &st, &diag) != LV_OK || st.definitions != 1u) {
        (void)fprintf(stderr, "definition count changed: %llu\n",
                      (unsigned long long)st.definitions);
        return 1;
    }
    m3p_neg_result(11, "E_TYPE_MISMATCH");
    m3p_teardown(&e);
    return 11;
}

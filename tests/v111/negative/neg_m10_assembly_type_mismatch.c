/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=33 side_effect=0 */
/* type_mismatch: assembly stage 8 must fail closed with a named reason and no new view/tuple. */
#include "unit/m10_assembly_test_util.h"

int main(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report rep;
    lv_allow_binding ab;
    lv_gate_versions gv;
    lv_err err;
    uint64_t id = 0u;

    if (!m10a_start(&e, 0)) {
        return 1;
    }
    m10a_build(&e, &b, e.prov0);
    lv_type_pin pin;
    if (m10a_pin_memory(&e, &pin) != LV_OK) {
        return 1;
    }
    pin.content_hash ^= 0x3cu;
    b.adm[0].type_pin = pin;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = e.as->begin(e.as->ctx, &b.req, &info, &e.diag);
    if (err != LV_OK) {
        (void)fprintf(stderr, "begin failed err=%u detail=%s\n", err,
                      e.diag.detail != NULL ? e.diag.detail : "-");
        return 1;
    }
    id = info.assembly_id;
    if (m10a_advance_all(&e, id, 7u, &sr) != LV_OK) {
        (void)fprintf(stderr, "advance to 7 failed: %s %s\n",
                      lvmps_err_name(sr.last_error),
                      sr.diag.detail != NULL ? sr.diag.detail : "-");
        return 1;
    }
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    if (err != LV_E_TYPE_MISMATCH || sr.reason != (uint32_t)LV_REASON_TYPE_MISMATCH ||
        sr.outcome != (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED ||
        sr.diag.detail == NULL ||
        strcmp(sr.diag.detail, LVMPS_DETAIL_ASSEMBLY_BINDING) != 0) {
        (void)fprintf(stderr, "unexpected err=%u reason=%u outcome=%u detail=%s\n",
                      err, sr.reason, sr.outcome,
                      sr.diag.detail != NULL ? sr.diag.detail : "-");
        return 1;
    }
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    if (e.as->get_verification(e.as->ctx, id, &e.prov0, &rep, NULL) != LV_OK ||
        rep.all_ready != 0u ||
        rep.first_failed_dimension != (uint32_t)LV_ASSEMBLY_VERIFY_TYPE ||
        rep.first_status != LV_E_TYPE_MISMATCH ||
        rep.first_reason != (uint32_t)LV_REASON_TYPE_MISMATCH) {
        (void)fprintf(stderr, "bad stored report dim=%u st=%u rs=%u\n",
                      rep.first_failed_dimension, rep.first_status,
                      rep.first_reason);
        return 1;
    }
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    memset(&gv, 0, sizeof(gv));
    if (e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) == LV_OK ||
        lvmps_gate_get_versions(e.ty.gate, &e.prov0, &gv, NULL) == LV_OK) {
        (void)fprintf(stderr, "stage 8 failure left a published view/tuple\n");
        return 1;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    if (e.as->get(e.as->ctx, id, &info, NULL) != LV_OK ||
        info.state != (uint32_t)LV_ASSEMBLY_STATE_ABORTED) {
        (void)fprintf(stderr, "attempt not aborted state=%u\n", info.state);
        return 1;
    }
    m10a_neg_result(33, "E_TYPE_MISMATCH");
    m10a_stop(&e);
    return 33;
}

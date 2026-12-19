/* LVMPS-NEG: reason=E_TYPE_MISMATCH exit=33 side_effect=0 */
/* Stage 3 rejects a definition whose key already exists with different
 * canonical content; the registered definition and prior state are kept. */
#include "unit/m3_assembly_test_util.h"

int main(void) {
    m3a_env e;
    m3a_bundle b;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_diag d;
    lv_err err;
    uint32_t i;

    if (!m3a_setup(&e)) {
        return 1;
    }
    m3a_build(&e, &b, e.prov0, e.prov0, e.prov0);
    b.defs[0].semantics.timing = "conflicting timing text";
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e.as->begin(e.as->ctx, &b.req, &info, &d);
    if (err != LV_OK) {
        (void)fprintf(stderr, "begin failed: %s\n", lvmps_err_name(err));
        return 1;
    }
    for (i = 1u; i <= 2u; ++i) {
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        lvmps_diag_clear(&d);
        err = e.as->advance(e.as->ctx, info.assembly_id, &sr, &d);
        if (err != LV_OK) {
            (void)fprintf(stderr, "stage %u failed: %s\n", i,
                          lvmps_err_name(err));
            return 1;
        }
    }
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    lvmps_diag_clear(&d);
    err = e.as->advance(e.as->ctx, info.assembly_id, &sr, &d);
    if (err != LV_E_TYPE_MISMATCH) {
        (void)fprintf(stderr, "unexpected: %s\n", lvmps_err_name(err));
        return 1;
    }
    if (d.reason != LV_REASON_VERSION_MISMATCH || d.detail == NULL ||
        strcmp(d.detail, LVMPS_DETAIL_PROTOCOL_DUPLICATE) != 0 ||
        sr.outcome != (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED) {
        (void)fprintf(stderr, "unexpected detail: %s outcome=%u\n",
                      d.detail != NULL ? d.detail : "", sr.outcome);
        return 1;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    if (e.as->get(e.as->ctx, sr.assembly_id, &info, &d) != LV_OK ||
        info.state != (uint32_t)LV_ASSEMBLY_STATE_ABORTED) {
        (void)fprintf(stderr, "not ABORTED: state=%u\n", info.state);
        return 1;
    }
    {
        lv_protocol_system_stats ps;
        memset(&ps, 0, sizeof(ps));
        ps.struct_size = (uint32_t)sizeof(ps);
        if (e.ps->stats(e.ps->ctx, &ps, &d) != LV_OK ||
            ps.definitions != 1u || ps.groups != 0u ||
            ps.implementations != 0u) {
            (void)fprintf(stderr,
                          "state changed: defs=%llu groups=%llu impls=%llu\n",
                          (unsigned long long)ps.definitions,
                          (unsigned long long)ps.groups,
                          (unsigned long long)ps.implementations);
            return 1;
        }
    }
    m3a_neg_result(33, "E_TYPE_MISMATCH");
    m3a_teardown(&e);
    return 33;
}

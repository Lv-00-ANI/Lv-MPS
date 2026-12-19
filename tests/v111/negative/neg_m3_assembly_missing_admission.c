/* LVMPS-NEG: reason=E_NOT_READY exit=32 side_effect=0 */
/* Stage 9 refuses to publish an entry whose provider has no admission rule
 * installed by stage 8; nothing is half-published (no PUBLISHED instance). */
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
    /* impl + admission on prov0, entry requires prov1 which has no admission */
    m3a_build(&e, &b, e.prov0, e.prov0, e.prov1);
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    lvmps_diag_clear(&d);
    err = e.as->begin(e.as->ctx, &b.req, &info, &d);
    if (err != LV_OK) {
        (void)fprintf(stderr, "begin failed: %s\n", lvmps_err_name(err));
        return 1;
    }
    for (i = 1u; i <= 8u; ++i) {
        memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr);
        lvmps_diag_clear(&d);
        err = e.as->advance(e.as->ctx, info.assembly_id, &sr, &d);
        if (err != LV_OK) {
            (void)fprintf(stderr, "stage %u failed: %s %s\n", i,
                          lvmps_err_name(err),
                          d.detail != NULL ? d.detail : "");
            return 1;
        }
    }
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    lvmps_diag_clear(&d);
    err = e.as->advance(e.as->ctx, info.assembly_id, &sr, &d);
    if (err != LV_E_NOT_READY || d.reason != LV_REASON_NOT_READY ||
        d.detail == NULL ||
        strcmp(d.detail, LVMPS_DETAIL_ASSEMBLY_RELATION) != 0 ||
        sr.outcome != (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED) {
        (void)fprintf(stderr, "unexpected: %s %s outcome=%u\n",
                      lvmps_err_name(err),
                      d.detail != NULL ? d.detail : "", sr.outcome);
        return 1;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    if (e.as->get(e.as->ctx, sr.assembly_id, &info, &d) != LV_OK ||
        info.state != (uint32_t)LV_ASSEMBLY_STATE_ABORTED ||
        info.residual_items != 0u) {
        (void)fprintf(stderr, "attempt not ABORTED: state=%u\n", info.state);
        return 1;
    }
    {
        lv_protocol_instance_record rows[8];
        size_t cnt = 0u;
        size_t k;
        memset(rows, 0, sizeof(rows));
        if (e.ps->list_instances(e.ps->ctx, M3A_REALM, rows, 8u, &cnt,
                                 &d) != LV_OK) {
            return 1;
        }
        if (cnt != 1u) {
            (void)fprintf(stderr, "unexpected instance count %zu\n", cnt);
            return 1;
        }
        for (k = 0u; k < cnt; ++k) {
            if (rows[k].state !=
                (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED) {
                (void)fprintf(stderr, "half-published instance state=%u\n",
                              rows[k].state);
                return 1;
            }
        }
    }
    m3a_neg_result(32, "E_NOT_READY");
    m3a_teardown(&e);
    return 32;
}

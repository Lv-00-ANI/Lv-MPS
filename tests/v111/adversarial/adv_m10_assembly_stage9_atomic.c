/* M10 WP-08 adversarial: stage 9 is all-or-nothing; one not-ready provider
 * publishes zero entries and reverse-withdraws stage 8. */
#include "unit/m10_assembly_test_util.h"

int main(void) {
    m10a_env e;
    m10a_bundle b;
    lv_assembly_info info;
    lv_assembly_stage_record sr;
    lv_assembly_verify_report r0;
    lv_assembly_verify_report r1;
    lv_allow_binding ab;
    lv_gate_versions gv;
    lv_err err;
    uint64_t id = 0u;
    lv_protocol_instance_record rows[16];
    uint32_t i;
    size_t n = 0u;
    int failed = 0;

    if (!m10a_start(&e, 0)) {
        return 1;
    }
    m10a_build(&e, &b, e.prov1);
    b.req.admission_count = 2u;
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    err = e.as->begin(e.as->ctx, &b.req, &info, &e.diag);
    if (err != LV_OK) {
        (void)printf("FAIL begin err=%u\n", err);
        return 1;
    }
    id = info.assembly_id;
    if (m10a_advance_all(&e, id, 8u, &sr) != LV_OK) {
        (void)printf("FAIL stage 8 err=%u detail=%s\n", sr.last_error,
                     sr.diag.detail != NULL ? sr.diag.detail : "-");
        return 1;
    }
    /* Provider is no longer RUNNING before stage 9: precheck must reject
     * before publishing anything. */
    if (lvmps_cell_core_transition(e.ty.cells, &e.prov1,
                                   (uint32_t)LV_CELL_DRAINING) != LV_OK) {
        (void)printf("FAIL could not change provider state\n");
        return 1;
    }
    memset(&sr, 0, sizeof(sr));
    sr.struct_size = (uint32_t)sizeof(sr);
    err = e.as->advance(e.as->ctx, id, &sr, NULL);
    if (err != LV_E_NOT_READY ||
        sr.reason != (uint32_t)LV_REASON_NOT_READY ||
        sr.outcome != (uint32_t)LV_ASSEMBLY_OUTCOME_FAILED ||
        sr.diag.detail == NULL ||
        strcmp(sr.diag.detail, LVMPS_DETAIL_ASSEMBLY_RELATION) != 0) {
        (void)printf("FAIL stage9 precheck err=%u reason=%u detail=%s\n",
                     err, sr.reason,
                     sr.diag.detail != NULL ? sr.diag.detail : "-");
        failed++;
    }
    memset(rows, 0, sizeof(rows));
    for (i = 0u; i < 16u; ++i) {
        rows[i].struct_size = (uint32_t)sizeof(rows[i]);
    }
    if (e.ps->list_instances(e.ps->ctx, M10A_REALM, rows, 16u, &n, NULL) !=
            LV_OK ||
        n == 0u) {
        (void)printf("FAIL list instances n=%zu\n", n);
        failed++;
    }
    for (i = 0u; i < n && i < 16u; ++i) {
        if (rows[i].state != (uint32_t)LV_PROTOCOL_INSTANCE_CONSTRUCTED) {
            (void)printf("FAIL instance %u state=%u (must stay CONSTRUCTED)\n",
                         i, rows[i].state);
            failed++;
        }
    }
    memset(&ab, 0, sizeof(ab));
    ab.struct_size = (uint32_t)sizeof(ab);
    memset(&gv, 0, sizeof(gv));
    if (e.cops->get_binding(e.cops->ctx, &e.prov0, &ab, NULL) == LV_OK ||
        e.cops->get_binding(e.cops->ctx, &e.prov1, &ab, NULL) == LV_OK ||
        lvmps_gate_get_versions(e.ty.gate, &e.prov0, &gv, NULL) == LV_OK ||
        lvmps_gate_get_versions(e.ty.gate, &e.prov1, &gv, NULL) == LV_OK) {
        (void)printf("FAIL stage8 view/tuple left after stage9 abort\n");
        failed++;
    }
    memset(&r0, 0, sizeof(r0));
    r0.struct_size = (uint32_t)sizeof(r0);
    memset(&r1, 0, sizeof(r1));
    r1.struct_size = (uint32_t)sizeof(r1);
    if (e.as->get_verification(e.as->ctx, id, &e.prov0, &r0, NULL) != LV_OK ||
        r0.all_ready != 1u ||
        e.as->get_verification(e.as->ctx, id, &e.prov1, &r1, NULL) != LV_OK ||
        r1.all_ready != 1u) {
        (void)printf("FAIL verification reports not retained\n");
        failed++;
    }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    if (e.as->get(e.as->ctx, id, &info, NULL) != LV_OK ||
        info.state != (uint32_t)LV_ASSEMBLY_STATE_ABORTED) {
        (void)printf("FAIL assembly state=%u\n", info.state);
        failed++;
    }
    m10a_stop(&e);
    (void)printf("adv_m10_assembly_stage9_atomic: %s failed=%d\n",
                 failed == 0 ? "PASS" : "FAIL", failed);
    return failed == 0 ? 0 : 1;
}

/* LVMPS-NEG: reason=E_NOT_READY exit=1 side_effect=0 */
/* Negative: responsibility handover without receiver acceptance evidence is
 * refused; unconfirmed acceptance is never success and nothing is transferred. */
#include "unit/m6b_recovery_test_util.h"

int main(void)
{
    m6brec_env e;
    lv_recovery_request req;
    lv_recovery_anchor anchor;
    lv_recovery_report rep;
    lv_pending_item in;
    lv_pending_item out[2];
    uint64_t gen = 0u;
    uint64_t hash = 0u;
    uint32_t count = 0u;
    lv_err err;

    memset(&in, 0, sizeof(in));
    if (!m6brec_start(&e, "neghounc", (uint32_t)LV_AT2_MULTI_FILE) ||
        !m6brec_start_target(&e) || !m6brec_publish_snapshot(&e, &gen, &hash) ||
        !m6brec_put_default_bindings(&e) || m6brec_open_rec(&e) != LV_OK) {
        m6brec_stop(&e);
        return 2;
    }
    m6brec_pending_item(&in, 41u, "scope.neg", "res.neg", "disposition:neg", 5u,
                        &e.domain);
    m6brec_request_init(&req, &e, &anchor, gen, hash,
                        (uint32_t)LV_RECOVERY_MODE_CRASH_REBUILD,
                        (uint32_t)LV_AT1_ATOMIC_REPLACE);
    req.pending = &in;
    req.pending_count = 1u;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    err = lvmps_recovery_ops_v1()->run(e.rec, &req, &rep, &e.diag);
    if (err != LV_E_NOT_READY || rep.pending != 1u || rep.skipped != 1u) {
        m6brec_stop(&e);
        return 2;
    }

    {
        lv_recovery_transfer tr;
        lv_recovery_transfer_result tres;
        memset(&tr, 0, sizeof(tr));
        memset(&tres, 0, sizeof(tres));
        tr.struct_size = (uint32_t)sizeof(tr);
        tr.scope = e.domain;
        tr.execution_generation = 1u;
        tr.old_responsible = "old.owner";
        tr.new_responsible = "new.owner";
        tr.old_control_generation = 1u;
        tr.new_control_generation = 2u;
        tr.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
        tres.struct_size = (uint32_t)sizeof(tres);
        err = lvmps_recovery_ops_v1()->transfer(e.rec, &tr, &tres, &e.diag);
        if (err != LV_E_NOT_READY || e.diag.reason != LV_REASON_NOT_READY ||
            e.diag.detail == NULL ||
            strcmp(e.diag.detail, LVMPS_RECOVERY_DETAIL_HANDOVER_UNCONFIRMED) !=
                0 ||
            tres.transferred != 0u || tres.handover_ref != 0u ||
            lvmps_recovery_ops_v1()->list_pending(e.rec, out, 2u, &count,
                                                  &e.diag) != LV_OK ||
            count != 1u || strcmp(out[0].responsible, "old.owner") != 0 ||
            out[0].handover_ref != 0u) {
            m6brec_stop(&e);
            return 2;
        }
    }
    m6brec_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_NOT_READY side_effect=0\n");
    return 1;
}

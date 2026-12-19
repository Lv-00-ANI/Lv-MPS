/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* A transfer with unsettled pending work and no explicit PENDING_OBLIGATIONS
 * flag/evidence is refused; the owner and owner_gen are unchanged. */
#include "unit/m3_lifecycle_test_util.h"

int main(void)
{
    m3l_env e;
    lv_cell_id zero;
    lv_cell_id parent;
    lv_cell_id child;
    lv_cell_id recv;
    lv_transfer_request req;
    lv_owner_record orc;
    lv_op_id op;
    lv_op_id c1;
    lv_op_id c2;
    lv_err err;
    int ok;

    memset(&zero, 0, sizeof(zero));
    if (m3l_start(&e, 1, 0) != LV_OK) {
        return 2;
    }
    if (m3l_make_cell(&e, zero, 1, &parent) != LV_OK ||
        m3l_make_cell(&e, parent, 0, &child) != LV_OK ||
        m3l_make_cell(&e, zero, 1, &recv) != LV_OK) {
        m3l_stop(&e);
        return 2;
    }
    e.probe.pending_writes = 1u;
    (void)m3l_op(&e, &op);
    (void)m3l_op(&e, &c1);
    (void)m3l_op(&e, &c2);
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    req.cell = child;
    req.from_owner = parent;
    req.to_owner = recv;
    req.from_confirm_op = c1;
    req.to_confirm_op = c2;
    req.from_confirm_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.from_confirm_evidence.version = 1u;
    req.to_confirm_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    req.to_confirm_evidence.version = 1u;
    req.op = op;
    req.actor = parent;
    memset(&orc, 0, sizeof(orc));
    orc.struct_size = (uint32_t)sizeof(orc);
    err = e.ops->transfer(e.ops->ctx, &req, &orc, &e.diag);
    ok = err == LV_E_DRAINING && e.diag.reason == LV_REASON_NOT_READY &&
         m3l_detail_is(&e.diag, LVMPS_DETAIL_LIFECYCLE_TRANSFER);
    if (ok) {
        memset(&orc, 0, sizeof(orc));
        orc.struct_size = (uint32_t)sizeof(orc);
        ok = e.ops->get_owner(e.ops->ctx, child, &orc, &e.diag) == LV_OK &&
             m3l_cell_eq(orc.lifecycle_owner, parent) && orc.owner_gen == 0u;
    }
    m3l_stop(&e);
    if (!ok) {
        printf("FAIL unsettled transfer was not rejected: err=%s reason=%s "
               "detail=%s line=%u comp=%s\n", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason),
               e.diag.detail ? e.diag.detail : "?", e.diag.line,
               e.diag.component ? e.diag.component : "?");
        return 2;
    }
    printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
    return 1;
}

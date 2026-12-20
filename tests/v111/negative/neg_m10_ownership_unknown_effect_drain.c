/* LVMPS-NEG: reason=E_DRAINING exit=1 side_effect=0 */
/* M10 WP-10 negative: an open unknown-effect obligation cannot be dropped by
 * END RELEASE or by a two-party transfer confirm without resolution; both
 * reject E_DRAINING / NOT_READY (ownership.obligations) leaving the record,
 * owner, generation, transfer and obligation unchanged; settling an
 * UNKNOWN_EFFECT without evidence rejects E_NOT_READY / ownership.unknown_effect
 * and leaves it OPEN/unknown. */
#include "unit/m10_ownership_test_util.h"

int main(void)
{
    m10o_env e;
    lv_err err;
    lv_cell_id zero;
    lv_cell_id root;
    lv_cell_id c1;
    lv_cell_id c2;
    lv_ownership_owner o1;
    lv_ownership_owner o2;
    lv_ownership_acquire_request areq;
    lv_ownership_obligation_add_request oadd;
    lv_ownership_obligation ob;
    lv_ownership_obligation oa;
    lv_ownership_record rec;
    lv_ownership_transfer treq_out;
    lv_ownership_transfer tr;
    lv_ownership_obligation_resolve_request rreq;
    lv_ownership_end_request ereq;
    lv_ownership_key key;
    lv_ownership_stats st;

    memset(&zero, 0, sizeof(zero));
    if (m10o_start(&e, 1) != LV_OK) {
        return 2;
    }
    if (m10o_add_cell(&e, zero, &root) != LV_OK ||
        m10o_add_cell(&e, root, &c1) != LV_OK ||
        m10o_add_cell(&e, root, &c2) != LV_OK ||
        m10o_open_default(&e) != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    o1 = m10o_owner_cell(c1);
    o2 = m10o_owner_cell(c2);
    memset(&areq, 0, sizeof(areq));
    areq.struct_size = (uint32_t)sizeof(areq);
    (void)m10o_op(&e, &areq.op);
    areq.actor = c1;
    areq.actor_id_hash = m10o_hash_cell(c1);
    areq.object_id = 200u;
    areq.object_generation = 1u;
    areq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    areq.owner = o1;
    if (e.ops->acquire(e.own, &areq, NULL, &e.diag) != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    memset(&oadd, 0, sizeof(oadd));
    oadd.struct_size = (uint32_t)sizeof(oadd);
    (void)m10o_op(&e, &oadd.op);
    oadd.actor = c1;
    oadd.actor_id_hash = m10o_hash_cell(c1);
    oadd.object_id = 200u;
    oadd.object_generation = 1u;
    oadd.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    oadd.kind = (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT;
    oadd.ref = 222u;
    oadd.evidence = m10o_ev("effect-may-have-happened");
    if (e.ops->obligation_add(e.own, &oadd, &ob, &e.diag) != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    memset(&ereq, 0, sizeof(ereq));
    ereq.struct_size = (uint32_t)sizeof(ereq);
    (void)m10o_op(&e, &ereq.op);
    ereq.actor = c1;
    ereq.actor_id_hash = m10o_hash_cell(c1);
    ereq.object_id = 200u;
    ereq.object_generation = 1u;
    ereq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    ereq.action = (uint32_t)LV_OWNERSHIP_END_RELEASE;
    ereq.expected_ownership_generation = 1u;
    err = e.ops->end(e.own, &ereq, NULL, NULL, &e.diag);
    if (err != LV_E_DRAINING || e.diag.reason != LV_REASON_NOT_READY ||
        !M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS)) {
        m10o_stop(&e);
        return 3;
    }
    memset(&tr, 0, sizeof(tr));
    tr.struct_size = 0u;
    {
        lv_ownership_transfer_request tb;
        memset(&tb, 0, sizeof(tb));
        tb.struct_size = (uint32_t)sizeof(tb);
        (void)m10o_op(&e, &tb.op);
        tb.actor = c1;
        tb.actor_id_hash = m10o_hash_cell(c1);
        tb.object_id = 200u;
        tb.object_generation = 1u;
        tb.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        tb.expected_ownership_generation = 1u;
        tb.receiver = o2;
        if (e.ops->transfer_begin(e.own, &tb, &tr, &e.diag) != LV_OK) {
            m10o_stop(&e);
            return 2;
        }
    }
    {
        lv_ownership_transfer_confirm_request cr;
        memset(&cr, 0, sizeof(cr));
        cr.struct_size = (uint32_t)sizeof(cr);
        (void)m10o_op(&e, &cr.op);
        cr.actor = c2;
        cr.actor_id_hash = m10o_hash_cell(c2);
        cr.transfer_id = tr.transfer_id;
        cr.expected_ownership_generation = 1u;
        cr.accept = 1u;
        err = e.ops->transfer_confirm(e.own, &cr, NULL, NULL, &e.diag);
        if (err != LV_E_DRAINING ||
            !M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS)) {
            m10o_stop(&e);
            return 3;
        }
    }
    memset(&rreq, 0, sizeof(rreq));
    rreq.struct_size = (uint32_t)sizeof(rreq);
    (void)m10o_op(&e, &rreq.op);
    rreq.actor = c1;
    rreq.actor_id_hash = m10o_hash_cell(c1);
    rreq.obligation_id = ob.obligation_id;
    rreq.resolution.struct_size = (uint32_t)sizeof(rreq.resolution);
    rreq.resolution.obligation_id = ob.obligation_id;
    rreq.resolution.resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE;
    rreq.resolution.evidence = m10o_ev("");
    err = e.ops->obligation_resolve(e.own, &rreq, NULL, &e.diag);
    if (err != LV_E_NOT_READY ||
        !M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT)) {
        m10o_stop(&e);
        return 3;
    }
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.object_id = 200u;
    key.object_generation = 1u;
    key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    if (e.ops->get(e.own, &key, &rec, &e.diag) != LV_OK ||
        e.ops->get_transfer(e.own, tr.transfer_id, &treq_out, &e.diag) != LV_OK ||
        e.ops->list_obligations(e.own, &key, &oa, 4u, &(uint32_t){0u},
                                &e.diag) != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ops->stats(e.own, &st, &e.diag) != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    if (rec.state != (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING ||
        rec.owner.cell.instance != c1.instance ||
        rec.ownership_generation != 1u || rec.unknown_effects != 1u ||
        rec.obligations_open != 1u ||
        treq_out.state !=
            (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER ||
        oa.obligation_id != ob.obligation_id ||
        oa.state != (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN ||
        oa.kind != (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT ||
        st.unknown_effects != 1u || st.obligations_open != 1u) {
        m10o_stop(&e);
        return 3;
    }
    m10o_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_DRAINING side_effect=0\n");
    return 1;
}

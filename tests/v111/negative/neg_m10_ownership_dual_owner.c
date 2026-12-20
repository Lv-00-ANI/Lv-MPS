/* LVMPS-NEG: reason=E_OWNER_MISMATCH exit=1 side_effect=0 */
/* M10 WP-10 negative: acquiring an already-owned (object, generation,
 * dimension) key is a dual-owner attempt; rejected E_OWNER_MISMATCH /
 * OWNER_MISMATCH (ownership.dual_owner), record unchanged, no second owner,
 * one immutable fault fact appended. */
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
    lv_ownership_record rec;
    lv_ownership_record before;
    lv_ownership_key key;
    lv_ownership_stats st;
    uint32_t f0 = 0u;
    uint32_t f1 = 0u;
    lv_fault_record fr;
    lv_diag fail_diag;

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
    areq.object_id = 100u;
    areq.object_generation = 1u;
    areq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    areq.owner = o1;
    err = e.ops->acquire(e.own, &areq, &before, &e.diag);
    if (err != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    (void)lvmps_fault_count(e.base.faults, &f0);
    areq.actor = c2;
    areq.actor_id_hash = m10o_hash_cell(c2);
    areq.owner = o2;
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    fail_diag = e.diag;
    (void)lvmps_fault_count(e.base.faults, &f1);
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.object_id = 100u;
    key.object_generation = 1u;
    key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    if (e.ops->get(e.own, &key, &rec, &e.diag) != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    if (e.ops->stats(e.own, &st, &e.diag) != LV_OK) {
        m10o_stop(&e);
        return 2;
    }
    if (err != LV_E_OWNER_MISMATCH ||
        fail_diag.reason != LV_REASON_OWNER_MISMATCH ||
        !M10O_DETAIL_IS(fail_diag, LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER) ||
        rec.owner.cell.instance != c1.instance ||
        rec.ownership_generation != 1u ||
        rec.record_generation != before.record_generation ||
        rec.record_id != before.record_id || st.objects != 1u ||
        st.held != 1u || f1 != f0 + 1u ||
        lvmps_fault_find(e.base.faults, f1, &fr) != LV_OK ||
        fr.phase != (uint32_t)LV_FAULT_PHASE_BLOCKED ||
        fr.reason != (uint32_t)LV_REASON_OWNER_MISMATCH) {
        m10o_stop(&e);
        return 3;
    }
    m10o_stop(&e);
    printf("LVMPS-NEG-RESULT exit=1 reason=E_OWNER_MISMATCH side_effect=0\n");
    return 1;
}

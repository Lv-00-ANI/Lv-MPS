/* M10 WP-10 P02: two-party transfer with generations, old owner immediate loss,
 * obligations (settle/handover), unknown-effect responsibility retention,
 * END RELEASE / END TRANSFER / END POOL with active-pool definition.
 * Oracle: ownership.h (frozen C5) + D13 8.1/8.2/19.2. */
#define _POSIX_C_SOURCE 200809L
#include "wp10_helpers.h"
#include <lvmps/kernel/ownership.h>
#include <string.h>

static m10_ctx g;

static int rec(wp10_env *e, lv_ownership *o, uint64_t obj, uint64_t gen, uint32_t dim,
               lv_ownership_record *out, lv_diag *d)
{
    lv_ownership_key k = wp10_key(obj, gen, dim);
    memset(out, 0, sizeof(*out));
    memset(d, 0, sizeof(*d));
    return (int)e->ops->get(o, &k, out, d);
}

static uint32_t tcount(wp10_env *e, lv_ownership *o, uint64_t obj, lv_ownership_transfer *arr, uint32_t cap)
{
    lv_ownership_transfer_filter tf; lv_diag d; uint32_t cnt = 0;
    memset(&tf, 0, sizeof(tf)); tf.struct_size = (uint32_t)sizeof(tf); tf.object_id = obj;
    memset(&d, 0, sizeof(d));
    if (arr != NULL) memset(arr, 0, sizeof(*arr) * cap);
    (void)e->ops->list_transfers(o, &tf, arr, cap, &cnt, &d);
    return cnt;
}

static void transfer_two_party(wp10_env *e)
{
    lv_diag d; lv_op_id op; lv_err rc;
    lv_ownership_record r; lv_ownership_transfer tr, arr[4];
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2);
    lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    uint64_t tid = 0u, tid2 = 0u;
    wp10_op(e, &op);
    memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
      rc = e->ops->acquire(e->own, &ar, &r, &d); }
    m10_check(&g, "xfer.setup_acquire", rc == LV_OK, "rc=%d", (int)rc);
    /* non-owner / stale begin rejected with zero transfer records */
    memset(&d, 0, sizeof(d));
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c2, wp10_hash_cell(e->c2), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u, c1);
      rc = e->ops->transfer_begin(e->own, &tq, &tr, &d); }
    m10_check(&g, "xfer.begin_non_owner_rejected", rc == LV_E_OWNER_MISMATCH &&
              wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d));
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 2u, c2);
      rc = e->ops->transfer_begin(e->own, &tq, &tr, &d); }
    m10_check(&g, "xfer.begin_stale_generation_rejected", rc == LV_E_CONSTRAINT_CHANGED &&
              wp10_diag_is(&d, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_OWNERSHIP_DETAIL_STALE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    m10_check(&g, "xfer.rejected_begins_create_nothing", tcount(e, e->own, 6001u, arr, 4u) == 0u, "count");
    /* valid begin: one-sided, owner and generation unchanged */
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
      rc = e->ops->transfer_begin(e->own, &tq, &tr, &d); }
    tid = tr.transfer_id;
    m10_check(&g, "xfer.begin_pending_receiver_two_confirmations", rc == LV_OK && tid != 0u &&
              tr.state == LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER && tr.confirmations == 1u &&
              tr.required_confirmations == 2u && wp10_owner_eq(&tr.from, &c1) && wp10_owner_eq(&tr.to, &c2) &&
              tr.expected_ownership_generation == 1u && tr.new_ownership_generation == 0u &&
              tr.open_obligations_at_begin == 0u, "rc=%d tid=%llu state=%u conf=%u req=%u", (int)rc,
              (unsigned long long)tid, tr.state, tr.confirmations, tr.required_confirmations);
    m10_check(&g, "xfer.begin_does_not_change_owner", rec(e, e->own, 6001u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d) == LV_OK &&
              r.state == LV_OWNERSHIP_STATE_TRANSFER_PENDING && wp10_owner_eq(&r.owner, &c1) &&
              r.ownership_generation == 1u && r.pending_transfer_id == tid, "state=%u gen=%llu pending=%llu",
              r.state, (unsigned long long)r.ownership_generation, (unsigned long long)r.pending_transfer_id);
    { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
      rc = e->ops->check_write(e->own, &wc, NULL, &d); }
    m10_check(&g, "xfer.pending_old_owner_still_may_write", rc == LV_OK, "rc=%d", (int)rc);
    memset(&d, 0, sizeof(d));
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u, wp10_owner_cell(e->c3));
      rc = e->ops->transfer_begin(e->own, &tq, NULL, &d); }
    m10_check(&g, "xfer.second_begin_while_pending_named", rc == LV_E_NOT_READY &&
              wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    /* one-sided confirmation does not take effect: initiator cannot accept for receiver */
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
    { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c1, wp10_hash_cell(e->c1), tid, 1u, 1u, NULL, 0u);
      rc = e->ops->transfer_confirm(e->own, &cq, &tr, &r, &d); }
    m10_check(&g, "xfer.initiator_cannot_confirm_for_receiver", rc == LV_E_OWNER_MISMATCH &&
              wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER) &&
              rec(e, e->own, 6001u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d) == LV_OK &&
              wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u &&
              r.state == LV_OWNERSHIP_STATE_TRANSFER_PENDING, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d));
    { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 2u, 1u, NULL, 0u);
      rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d); }
    m10_check(&g, "xfer.confirm_stale_generation_named", rc == LV_E_CONSTRAINT_CHANGED &&
              wp10_diag_is(&d, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_OWNERSHIP_DETAIL_STALE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    /* decline cancels, old owner unchanged, terminal state refuses reconfirm */
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr)); memset(&r, 0, sizeof(r));
    { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 0u, NULL, 0u);
      rc = e->ops->transfer_confirm(e->own, &cq, &tr, &r, &d); }
    m10_check(&g, "xfer.decline_cancels_and_keeps_owner", rc == LV_OK &&
              tr.state == LV_OWNERSHIP_TRANSFER_CANCELED && r.state == LV_OWNERSHIP_STATE_HELD &&
              wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u && r.pending_transfer_id == 0u,
              "rc=%d trstate=%u rstate=%u gen=%llu", (int)rc, tr.state, r.state, (unsigned long long)r.ownership_generation);
    memset(&d, 0, sizeof(d));
    { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, NULL, 0u);
      rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d); }
    m10_check(&g, "xfer.reconfirm_canceled_transfer_state", rc == LV_E_NOT_READY &&
              wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
    { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), 9999999u, 1u, 1u, NULL, 0u);
      rc = e->ops->transfer_confirm(e->own, &cq, &tr, NULL, &d); }
    m10_check(&g, "xfer.confirm_unknown_transfer_id", rc == LV_E_STALE_HANDLE &&
              wp10_diag_is(&d, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_OWNERSHIP_DETAIL_UNKNOWN),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    /* second begin confirmed by receiver */
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
      rc = e->ops->transfer_begin(e->own, &tq, &tr, &d); }
    tid2 = tr.transfer_id;
    m10_check(&g, "xfer.second_begin_fresh_id", rc == LV_OK && tid2 != 0u && tid2 != tid, "rc=%d tid2=%llu", (int)rc, (unsigned long long)tid2);
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr)); memset(&r, 0, sizeof(r));
    { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid2, 1u, 1u, NULL, 0u);
      rc = e->ops->transfer_confirm(e->own, &cq, &tr, &r, &d); }
    m10_check(&g, "xfer.confirm_effective_generation_advances", rc == LV_OK &&
              tr.state == LV_OWNERSHIP_TRANSFER_CONFIRMED && tr.confirmations == 3u &&
              tr.required_confirmations == 2u && tr.new_ownership_generation == 2u &&
              r.state == LV_OWNERSHIP_STATE_HELD && wp10_owner_eq(&r.owner, &c2) &&
              r.ownership_generation == 2u && r.record_generation >= 3u && r.pending_transfer_id == 0u &&
              tr.decided_at.ns != 0u, "rc=%d trstate=%u conf=%u gen=%llu ownerhash=%llu", (int)rc, tr.state,
              tr.confirmations, (unsigned long long)r.ownership_generation, (unsigned long long)r.owner.owner_id_hash);
    /* old owner loses immediately; new owner must present the new generation */
    { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
      rc = e->ops->check_write(e->own, &wc, NULL, &d); }
    m10_check(&g, "xfer.old_owner_immediately_lost_write", rc == LV_E_OWNER_MISMATCH &&
              wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    { lv_ownership_write_check wc = wp10_wcheck(op, e->c2, wp10_hash_cell(e->c2), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
      rc = e->ops->check_write(e->own, &wc, NULL, &d); }
    m10_check(&g, "xfer.new_owner_old_generation_stale", rc == LV_E_CONSTRAINT_CHANGED &&
              d.reason == LV_REASON_BINDING_STALE && d.detail && strcmp(d.detail, "ownership.stale") == 0,
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    { lv_ownership_write_check wc = wp10_wcheck(op, e->c2, wp10_hash_cell(e->c2), 6001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 2u); memset(&d, 0, sizeof(d));
      rc = e->ops->check_write(e->own, &wc, NULL, &d); }
    m10_check(&g, "xfer.new_owner_new_generation_ok", rc == LV_OK, "rc=%d", (int)rc);
    memset(&d, 0, sizeof(d));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c1, wp10_hash_cell(e->c1), 6001u, 1u, 1u,
          6099u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
      rc = e->ops->derive(e->own, &dr, NULL, &d); }
    m10_check(&g, "xfer.old_owner_cannot_derive", rc == LV_E_OWNER_MISMATCH && d.detail &&
              strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    m10_check(&g, "xfer.transfer_list_has_decided_entries", tcount(e, e->own, 6001u, arr, 4u) == 2u &&
              arr[0].transfer_id == tid && arr[0].state == LV_OWNERSHIP_TRANSFER_CANCELED &&
              arr[1].transfer_id == tid2 && arr[1].state == LV_OWNERSHIP_TRANSFER_CONFIRMED, "count");
    { lv_ownership_stats st; memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
      memset(&d, 0, sizeof(d)); rc = e->ops->stats(e->own, &st, &d);
      m10_check(&g, "xfer.stats_started_confirmed_declined", rc == LV_OK && st.transfers_started >= 2u &&
                st.transfers_confirmed >= 1u && st.transfers_declined >= 1u, "started=%llu conf=%llu decl=%llu",
                (unsigned long long)st.transfers_started, (unsigned long long)st.transfers_confirmed,
                (unsigned long long)st.transfers_declined); }
}

static void obligations_and_unknown(wp10_env *e)
{
    lv_diag d; lv_op_id op; lv_err rc;
    lv_ownership_record r; lv_ownership_obligation ob1, ob2, oq, oarr[4];
    lv_ownership_transfer tr, arr[2];
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2);
    lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    uint64_t tid = 0u, oid1 = 0u, oid2 = 0u; uint32_t ocount = 0u;
    wp10_op(e, &op);
    memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
      rc = e->ops->acquire(e->own, &ar, &r, &d); }
    m10_check(&g, "ob.setup_acquire", rc == LV_OK, "rc=%d", (int)rc);
    memset(&d, 0, sizeof(d)); memset(&ob1, 0, sizeof(ob1));
    { lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c2, wp10_hash_cell(e->c2), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0x55u);
      rc = e->ops->obligation_add(e->own, &oa, &ob1, &d); }
    m10_check(&g, "ob.non_owner_add_rejected", rc == LV_E_OWNER_MISMATCH &&
              wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d)); memset(&ob1, 0, sizeof(ob1));
    { lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0x55u);
      rc = e->ops->obligation_add(e->own, &oa, &ob1, &d); }
    oid1 = ob1.obligation_id;
    m10_check(&g, "ob.unknown_effect_added_open", rc == LV_OK && oid1 != 0u &&
              ob1.kind == LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT && ob1.state == LV_OWNERSHIP_OBLIGATION_OPEN &&
              wp10_owner_eq(&ob1.responsible, &c1) && ob1.obligation_generation == 1u && ob1.ref == 0x55u,
              "rc=%d id=%llu state=%u", (int)rc, (unsigned long long)oid1, ob1.state);
    memset(&d, 0, sizeof(d)); memset(&ob2, 0, sizeof(ob2));
    { lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_PENDING_EFFECT, 0x56u);
      rc = e->ops->obligation_add(e->own, &oa, &ob2, &d); }
    oid2 = ob2.obligation_id;
    m10_check(&g, "ob.pending_effect_added_open", rc == LV_OK && oid2 != 0u && oid2 != oid1 &&
              ob2.state == LV_OWNERSHIP_OBLIGATION_OPEN, "rc=%d id2=%llu", (int)rc, (unsigned long long)oid2);
    memset(&d, 0, sizeof(d));
    { lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 99u, 1u);
      rc = e->ops->obligation_add(e->own, &oa, NULL, &d); }
    m10_check(&g, "ob.invalid_kind_args", rc == LV_E_INTERNAL && wp10_diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL,
              LVMPS_OWNERSHIP_DETAIL_ARGS), "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    rec(e, e->own, 6002u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
    m10_check(&g, "ob.record_counts_unknown_retained", r.obligations_open == 2u && r.unknown_effects == 1u &&
              (r.flags & LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS) != 0u &&
              (r.flags & LV_OWNERSHIP_FLAG_RESPONSIBILITY_RETAINED) != 0u, "open=%llu unknown=%llu flags=0x%x",
              (unsigned long long)r.obligations_open, (unsigned long long)r.unknown_effects, r.flags);
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
      rc = e->ops->transfer_begin(e->own, &tq, &tr, &d); }
    tid = tr.transfer_id;
    m10_check(&g, "ob.begin_records_open_snapshot", rc == LV_OK && tr.open_obligations_at_begin == 2u,
              "rc=%d snapshot=%llu", (int)rc, (unsigned long long)tr.open_obligations_at_begin);
    /* missing resolutions -> E_DRAINING, transfer stays pending, old owner stays owner */
    memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
    { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, NULL, 0u);
      rc = e->ops->transfer_confirm(e->own, &cq, &tr, &r, &d); }
    m10_check(&g, "ob.confirm_without_resolutions_draining", rc == LV_E_DRAINING &&
              wp10_diag_is(&d, LV_E_DRAINING, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    rec(e, e->own, 6002u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
    m10_check(&g, "ob.draining_no_mutation_old_owner_intact", r.state == LV_OWNERSHIP_STATE_TRANSFER_PENDING &&
              wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u && r.unknown_effects == 1u &&
              r.obligations_open == 2u && r.pending_transfer_id == tid, "state=%u gen=%llu unknown=%llu",
              r.state, (unsigned long long)r.ownership_generation, (unsigned long long)r.unknown_effects);
    /* invalid handover target / missing evidence for unknown effect */
    {
        lv_ownership_resolution rv = wp10_res(oid1, LV_OWNERSHIP_RESOLUTION_HANDOVER, c1, "handover-evid");
        memset(&d, 0, sizeof(d));
        lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, &rv, 1u);
        rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d);
        m10_check(&g, "ob.handover_to_non_receiver_rejected", rc == LV_E_OUT_OF_SCOPE &&
                  wp10_diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        rv = wp10_res(oid1, LV_OWNERSHIP_RESOLUTION_HANDOVER, c2, NULL);
        memset(&d, 0, sizeof(d));
        cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, &rv, 1u);
        rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d);
        m10_check(&g, "ob.handover_without_evidence_rejected", rc == LV_E_NOT_READY &&
                  wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        rv = wp10_res(oid1, LV_OWNERSHIP_RESOLUTION_SETTLE, c2, NULL);
        memset(&d, 0, sizeof(d));
        cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, &rv, 1u);
        rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d);
        m10_check(&g, "ob.unknown_effect_bare_settle_claim_rejected", rc == LV_E_NOT_READY &&
                  d.detail && strcmp(d.detail, "ownership.unknown_effect") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        /* only one of two obligations supplied: still draining, no partial mutation */
        rv = wp10_res(oid1, LV_OWNERSHIP_RESOLUTION_HANDOVER, c2, "handover-to-receiver");
        memset(&d, 0, sizeof(d));
        cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, &rv, 1u);
        rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d);
        m10_check(&g, "ob.partial_resolution_draining_atomic", rc == LV_E_DRAINING && d.detail &&
                  strcmp(d.detail, "ownership.obligations") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        memset(&oq, 0, sizeof(oq)); memset(&d, 0, sizeof(d));
        rc = e->ops->get(e->own, &(lv_ownership_key){ (uint32_t)sizeof(lv_ownership_key), 0, 6002u, 1u, LV_OWNERSHIP_DIM_RESOURCE, 0u }, &r, &d);
        m10_check(&g, "ob.partial_resolution_no_state_change", rc == LV_OK && r.obligations_open == 2u &&
                  r.unknown_effects == 1u && wp10_owner_eq(&r.owner, &c1) && r.state == LV_OWNERSHIP_STATE_TRANSFER_PENDING,
                  "open=%llu unknown=%llu state=%u", (unsigned long long)r.obligations_open,
                  (unsigned long long)r.unknown_effects, r.state);
    }
    /* full confirm: handover unknown effect + settle pending effect */
    {
        lv_ownership_resolution rv[2];
        rv[0] = wp10_res(oid1, LV_OWNERSHIP_RESOLUTION_HANDOVER, c2, "handover-to-receiver");
        rv[1] = wp10_res(oid2, LV_OWNERSHIP_RESOLUTION_SETTLE, c2, "pending-settled-evidence");
        memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr)); memset(&r, 0, sizeof(r));
        lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, rv, 2u);
        rc = e->ops->transfer_confirm(e->own, &cq, &tr, &r, &d);
        m10_check(&g, "ob.confirm_handover_and_settle_atomic", rc == LV_OK &&
                  tr.state == LV_OWNERSHIP_TRANSFER_CONFIRMED && tr.obligations_handed_over == 1u &&
                  tr.obligations_settled == 1u && tr.unknown_effects_handed_over == 1u &&
                  tr.new_ownership_generation == 2u, "rc=%d h=%llu s=%llu uh=%llu", (int)rc,
                  (unsigned long long)tr.obligations_handed_over, (unsigned long long)tr.obligations_settled,
                  (unsigned long long)tr.unknown_effects_handed_over);
        m10_check(&g, "ob.after_confirm_owner_receiver_gen2_unknown_still_counted",
                  r.state == LV_OWNERSHIP_STATE_HELD && wp10_owner_eq(&r.owner, &c2) &&
                  r.ownership_generation == 2u && r.unknown_effects == 1u && r.obligations_open == 0u &&
                  r.obligations_handed_over == 1u && r.obligations_settled == 1u &&
                  (r.flags & LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS) != 0u &&
                  (r.flags & LV_OWNERSHIP_FLAG_RESPONSIBILITY_RETAINED) != 0u,
                  "ownerhash=%llu gen=%llu unknown=%llu open=%llu handed=%llu settled=%llu flags=0x%x",
                  (unsigned long long)r.owner.owner_id_hash, (unsigned long long)r.ownership_generation,
                  (unsigned long long)r.unknown_effects, (unsigned long long)r.obligations_open,
                  (unsigned long long)r.obligations_handed_over, (unsigned long long)r.obligations_settled, r.flags);
        memset(&oarr, 0, sizeof(oarr)); ocount = 0u; memset(&d, 0, sizeof(d));
        { lv_ownership_key k = wp10_key(6002u, 1u, LV_OWNERSHIP_DIM_RESOURCE);
          rc = e->ops->list_obligations(e->own, &k, oarr, 4u, &ocount, &d); }
        m10_check(&g, "ob.list_two_obligations_after_confirm", rc == LV_OK && ocount == 2u &&
                  oarr[0].obligation_id == oid1 && oarr[0].state == LV_OWNERSHIP_OBLIGATION_HANDED_OVER &&
                  wp10_owner_eq(&oarr[0].responsible, &c2) && oarr[0].obligation_generation >= 2u &&
                  oarr[0].evidence.len > 0u && oarr[1].obligation_id == oid2 &&
                  oarr[1].state == LV_OWNERSHIP_OBLIGATION_SETTLED, "rc=%d cnt=%u o1state=%u o2state=%u",
                  (int)rc, ocount, oarr[0].state, oarr[1].state);
    }
    /* old owner loses write immediately; new owner writes; handed-over unknown remains settleable */
    { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
      rc = e->ops->check_write(e->own, &wc, NULL, &d); }
    m10_check(&g, "ob.old_owner_lost_after_confirm", rc == LV_E_OWNER_MISMATCH && d.detail &&
              strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    { lv_ownership_write_check wc = wp10_wcheck(op, e->c2, wp10_hash_cell(e->c2), 6002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, 2u); memset(&d, 0, sizeof(d));
      rc = e->ops->check_write(e->own, &wc, NULL, &d); }
    m10_check(&g, "ob.new_owner_write_ok", rc == LV_OK, "rc=%d", (int)rc);
    /* settle the handed-over unknown effect with external evidence: only now unknown count drops */
    {
        lv_ownership_obligation_resolve_request orq; lv_ownership_resolution rv;
        memset(&oq, 0, sizeof(oq)); rv = wp10_res(oid1, LV_OWNERSHIP_RESOLUTION_SETTLE, c2, NULL);
        memset(&d, 0, sizeof(d)); orq = wp10_oresolve(op, e->c2, wp10_hash_cell(e->c2), oid1, rv);
        rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d);
        m10_check(&g, "ob.settle_handed_over_unknown_requires_evidence", rc == LV_E_NOT_READY &&
                  wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        rv = wp10_res(oid1, LV_OWNERSHIP_RESOLUTION_SETTLE, c2, "external-confirmation-ref");
        rv.expected_obligation_generation = oarr[0].obligation_generation;
        memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
        orq = wp10_oresolve(op, e->c2, wp10_hash_cell(e->c2), oid1, rv);
        rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d);
        m10_check(&g, "ob.settle_handed_over_unknown_with_evidence", rc == LV_OK &&
                  oq.state == LV_OWNERSHIP_OBLIGATION_SETTLED && oq.obligation_generation > oarr[0].obligation_generation &&
                  oq.evidence.len > 0u, "rc=%d state=%u gen=%llu", (int)rc, oq.state,
                  (unsigned long long)oq.obligation_generation);
        rec(e, e->own, 6002u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
        m10_check(&g, "ob.settled_unknown_count_now_zero_flags_clear", r.unknown_effects == 0u &&
                  r.obligations_handed_over == 0u && r.obligations_settled == 2u &&
                  (r.flags & LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS) == 0u &&
                  (r.flags & LV_OWNERSHIP_FLAG_RESPONSIBILITY_RETAINED) == 0u, "unknown=%llu handed=%llu settled=%llu flags=0x%x",
                  (unsigned long long)r.unknown_effects, (unsigned long long)r.obligations_handed_over,
                  (unsigned long long)r.obligations_settled, r.flags);
        memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
        rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d);
        m10_check(&g, "ob.settled_obligation_immutable", rc == LV_E_NOT_READY &&
                  wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    }
    /* non-unknown settlement without evidence -> args; direct handover must move responsible */
    {
        lv_ownership_record r3; lv_ownership_obligation ob3;
        memset(&d, 0, sizeof(d)); memset(&r3, 0, sizeof(r3));
        lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6003u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
        rc = e->ops->acquire(e->own, &ar, &r3, &d);
        memset(&d, 0, sizeof(d)); memset(&ob3, 0, sizeof(ob3));
        lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6003u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_PENDING_EFFECT, 7u);
        rc = e->ops->obligation_add(e->own, &oa, &ob3, &d);
        { lv_ownership_resolution rv = wp10_res(ob3.obligation_id, LV_OWNERSHIP_RESOLUTION_SETTLE, c2, NULL);
          lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c1, wp10_hash_cell(e->c1),
              ob3.obligation_id, rv); memset(&d, 0, sizeof(d));
          rc = e->ops->obligation_resolve(e->own, &orq, NULL, &d); }
        m10_check(&g, "ob.non_unknown_settle_without_evidence_args", rc == LV_E_INTERNAL &&
                  wp10_diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_OWNERSHIP_DETAIL_ARGS),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        { lv_ownership_resolution rv = wp10_res(ob3.obligation_id, LV_OWNERSHIP_RESOLUTION_SETTLE, c2, "evid");
          lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c2, wp10_hash_cell(e->c2),
              ob3.obligation_id, rv); memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
          rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d);
          m10_check(&g, "ob.resolve_non_owner_non_responsible_rejected", rc == LV_E_OWNER_MISMATCH &&
                    wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
                    "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); }
        { lv_ownership_resolution rv = wp10_res(ob3.obligation_id, LV_OWNERSHIP_RESOLUTION_SETTLE, c1, "evid");
          rv.expected_obligation_generation = 9u;
          lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c1, wp10_hash_cell(e->c1),
              ob3.obligation_id, rv); memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
          rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d);
          m10_check(&g, "ob.resolve_stale_expected_obligation_generation", rc == LV_E_CONSTRAINT_CHANGED &&
                    wp10_diag_is(&d, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_OWNERSHIP_DETAIL_STALE),
                    "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); }
        { lv_ownership_resolution rv = wp10_res(9999999u, LV_OWNERSHIP_RESOLUTION_SETTLE, c1, "evid");
          lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c1, wp10_hash_cell(e->c1),
              9999999u, rv); memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
          rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d);
          m10_check(&g, "ob.resolve_unknown_obligation_id", rc == LV_E_STALE_HANDLE &&
                    wp10_diag_is(&d, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_OWNERSHIP_DETAIL_UNKNOWN),
                    "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); }
        { lv_ownership_resolution rv = wp10_res(ob3.obligation_id, LV_OWNERSHIP_RESOLUTION_HANDOVER, c1, "accept-evid");
          lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c1, wp10_hash_cell(e->c1),
              ob3.obligation_id, rv); memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
          rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d); }
        m10_check(&g, "ob.handover_to_same_responsible_rejected_new_owner_required",
                  rc == LV_E_INTERNAL &&
                  wp10_diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_OWNERSHIP_DETAIL_ARGS) &&
                  oq.obligation_id == 0u,
                  "rc=%d status=%d reason=%d detail=%s (expected E_INTERNAL/INTERNAL/ownership.args; no output fill)",
                  (int)rc, (int)d.status, (int)d.reason, d.detail ? d.detail : "NULL");
        {
            lv_ownership_end_request er2 = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6003u, 1u,
                LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_RELEASE, 1u, c1);
            lv_diag dd, dg; lv_ownership_record after; int rc2;
            memset(&dd, 0, sizeof(dd)); memset(&dg, 0, sizeof(dg)); memset(&after, 0, sizeof(after));
            rc2 = (int)e->ops->end(e->own, &er2, NULL, NULL, &dd);
            (void)rec(e, e->own, 6003u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &after, &dg);
            m10_check(&g, "ob.self_handover_must_not_bypass_release_drain",
                      rc2 == LV_E_DRAINING &&
                      wp10_diag_is(&dd, LV_E_DRAINING, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS) &&
                      after.state == LV_OWNERSHIP_STATE_HELD && after.obligations_open == 1u &&
                      after.ownership_generation == 1u && after.unknown_effects == 0u,
                      "after rejected same-responsible HANDOVER: END RELEASE rc=%d detail=%s; record state=%u open=%llu gen=%llu",
                      rc2, dd.detail ? dd.detail : "NULL", after.state,
                      (unsigned long long)after.obligations_open,
                      (unsigned long long)after.ownership_generation);
        }
    }
    (void)arr;
}

static void end_actions(wp10_env *e)
{
    lv_diag d; lv_op_id op; lv_err rc;
    lv_ownership_record r; lv_ownership_transfer tr, arr[2]; lv_ownership_obligation ob, oq;
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2);
    lv_ownership_owner poolA = wp10_owner_pool("resource-pool-A");
    lv_ownership_owner poolB = wp10_owner_pool("resource-pool-B");
    lv_ownership_owner logical = wp10_owner_logical("domain-governance");
    lv_type_pin zp; memset(&zp, 0, sizeof(zp));
    uint64_t tid = 0u, oid = 0u;
    wp10_op(e, &op);
    /* ---- END validation and RELEASE semantics ---- */
    {
        lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
        memset(&d, 0, sizeof(d)); rc = e->ops->acquire(e->own, &ar, &r, &d);
        m10_check(&g, "end.setup_acquire", rc == LV_OK, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d)); memset(&ob, 0, sizeof(ob));
        lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0x77u);
        rc = e->ops->obligation_add(e->own, &oa, &ob, &d);
        memset(&d, 0, sizeof(d));
        lv_ownership_end_request er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_RELEASE, 1u, c1);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        m10_check(&g, "end.release_with_open_obligation_draining", rc == LV_E_DRAINING &&
                  wp10_diag_is(&d, LV_E_DRAINING, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        rec(e, e->own, 6004u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
        m10_check(&g, "end.release_draining_no_mutation", r.state == LV_OWNERSHIP_STATE_HELD &&
                  r.ownership_generation == 1u && r.unknown_effects == 1u && wp10_owner_eq(&r.owner, &c1),
                  "state=%u gen=%llu", r.state, (unsigned long long)r.ownership_generation);
        memset(&d, 0, sizeof(d));
        er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u, LV_OWNERSHIP_DIM_RESOURCE, 99u, 1u, c1);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        m10_check(&g, "end.unknown_action_args_before_effect", rc == LV_E_INTERNAL &&
                  wp10_diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_OWNERSHIP_DETAIL_ARGS),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        memset(&d, 0, sizeof(d));
        er = wp10_end(op, e->c2, wp10_hash_cell(e->c2), 6004u, 1u, LV_OWNERSHIP_DIM_RESOURCE,
            LV_OWNERSHIP_END_RELEASE, 1u, c1);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        m10_check(&g, "end.non_owner_rejected", rc == LV_E_OWNER_MISMATCH && d.detail &&
                  strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u, LV_OWNERSHIP_DIM_RESOURCE,
            LV_OWNERSHIP_END_RELEASE, 2u, c1);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        m10_check(&g, "end.stale_generation_rejected", rc == LV_E_CONSTRAINT_CHANGED &&
                  wp10_diag_is(&d, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_OWNERSHIP_DETAIL_STALE),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        /* direct unknown-effect settle without evidence must be named and stay OPEN */
        { lv_ownership_resolution rv = wp10_res(ob.obligation_id, LV_OWNERSHIP_RESOLUTION_SETTLE, c1, NULL);
          lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c1, wp10_hash_cell(e->c1),
              ob.obligation_id, rv); memset(&d, 0, sizeof(d)); memset(&oq, 0, sizeof(oq));
          rc = e->ops->obligation_resolve(e->own, &orq, &oq, &d);
          m10_check(&g, "ob.direct_unknown_settle_without_evidence_named", rc == LV_E_NOT_READY &&
                    wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT) &&
                    oq.obligation_id == 0u, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL"); }
        /* settle the unknown effect, then RELEASE -> ENDED, last owner retained, write revoked */
        { lv_ownership_resolution rv = wp10_res(ob.obligation_id, LV_OWNERSHIP_RESOLUTION_SETTLE, c1, "settle-evid");
          lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c1, wp10_hash_cell(e->c1),
              ob.obligation_id, rv); memset(&d, 0, sizeof(d));
          rc = e->ops->obligation_resolve(e->own, &orq, NULL, &d); }
        memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
        er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u, LV_OWNERSHIP_DIM_RESOURCE,
            LV_OWNERSHIP_END_RELEASE, 1u, c1);
        rc = e->ops->end(e->own, &er, &r, NULL, &d);
        m10_check(&g, "end.release_success_ended_gen_plus1_last_owner_kept", rc == LV_OK &&
                  r.state == LV_OWNERSHIP_STATE_ENDED && r.ownership_generation == 2u &&
                  (r.flags & LV_OWNERSHIP_FLAG_ENDED) != 0u && wp10_owner_eq(&r.owner, &c1) &&
                  r.pending_transfer_id == 0u && r.obligations_open == 0u && r.unknown_effects == 0u,
                  "rc=%d state=%u gen=%llu flags=0x%x", (int)rc, r.state,
                  (unsigned long long)r.ownership_generation, r.flags);
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 2u); memset(&d, 0, sizeof(d));
          rc = e->ops->check_write(e->own, &wc, NULL, &d); }
        m10_check(&g, "end.ended_write_never_passes_even_at_current_gen", rc == LV_E_OWNER_MISMATCH &&
                  d.detail && strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
          rc = e->ops->check_write(e->own, &wc, NULL, &d); }
        m10_check(&g, "end.ended_old_generation_stale", rc == LV_E_CONSTRAINT_CHANGED && d.detail &&
                  strcmp(d.detail, "ownership.stale") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        memset(&d, 0, sizeof(d));
        er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6004u, 1u, LV_OWNERSHIP_DIM_RESOURCE,
            LV_OWNERSHIP_END_RELEASE, 2u, c1);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        m10_check(&g, "end.second_release_transfer_state", rc == LV_E_NOT_READY && d.detail &&
                  strcmp(d.detail, "ownership.transfer_state") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    }
    /* END while a transfer is pending is refused with transfer_state */
    {
        lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6005u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
        memset(&d, 0, sizeof(d)); rc = e->ops->acquire(e->own, &ar, NULL, &d);
        memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
        lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 6005u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
        rc = e->ops->transfer_begin(e->own, &tq, &tr, &d);
        memset(&d, 0, sizeof(d));
        lv_ownership_end_request er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6005u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_RELEASE, 1u, c1);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        m10_check(&g, "end.release_while_transfer_pending_transfer_state", rc == LV_E_NOT_READY &&
                  wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        rec(e, e->own, 6005u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
        m10_check(&g, "end.release_while_pending_no_mutation", r.state == LV_OWNERSHIP_STATE_TRANSFER_PENDING &&
                  r.pending_transfer_id == tr.transfer_id && r.ownership_generation == 1u, "state=%u", r.state);
    }
    /* late unknown effect after END RELEASE stays recorded under ENDED record (responsibility not lost) */
    {
        lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6040u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
        memset(&d, 0, sizeof(d)); rc = e->ops->acquire(e->own, &ar, NULL, &d);
        memset(&d, 0, sizeof(d));
        lv_ownership_end_request er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6040u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_RELEASE, 1u, c1);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        memset(&d, 0, sizeof(d)); memset(&ob, 0, sizeof(ob));
        lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6040u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0x88u);
        rc = e->ops->obligation_add(e->own, &oa, &ob, &d);
        rec(e, e->own, 6040u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
        m10_check(&g, "end.late_unknown_effect_retained_on_ended_record", rc == LV_OK && ob.obligation_id != 0u &&
                  r.state == LV_OWNERSHIP_STATE_ENDED && r.unknown_effects == 1u && r.obligations_open == 1u &&
                  (r.flags & LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS) != 0u &&
                  ob.responsible.owner_id_hash == wp10_hash_cell(e->c1), "rc=%d state=%u unknown=%llu",
                  (int)rc, r.state, (unsigned long long)r.unknown_effects);
    }
    /* ---- END TRANSFER: END is recorded as intent; ENDING is not a write permission ---- */
    {
        lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6010u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
        memset(&d, 0, sizeof(d)); rc = e->ops->acquire(e->own, &ar, NULL, &d);
        memset(&d, 0, sizeof(d)); memset(&ob, 0, sizeof(ob));
        lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6010u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0x90u);
        rc = e->ops->obligation_add(e->own, &oa, &ob, &d); oid = ob.obligation_id;
        memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr)); memset(&r, 0, sizeof(r));
        lv_ownership_end_request er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6010u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_TRANSFER, 1u, c2);
        rc = e->ops->end(e->own, &er, &r, &tr, &d);
        tid = tr.transfer_id;
        m10_check(&g, "end.transfer_returns_pending_two_party_transfer", rc == LV_OK && tid != 0u &&
                  tr.state == LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER && tr.confirmations == 1u &&
                  tr.required_confirmations == 2u && tr.open_obligations_at_begin == 1u &&
                  wp10_owner_eq(&tr.from, &c1) && wp10_owner_eq(&tr.to, &c2), "rc=%d tid=%llu state=%u",
                  (int)rc, (unsigned long long)tid, tr.state);
        m10_check(&g, "end.transfer_record_ending_owner_generation_unchanged", r.state == LV_OWNERSHIP_STATE_ENDING &&
                  wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u && r.pending_transfer_id == tid,
                  "state=%u gen=%llu", r.state, (unsigned long long)r.ownership_generation);
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6010u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
          rc = e->ops->check_write(e->own, &wc, NULL, &d); }
        m10_check(&g, "end.ending_is_not_a_write_permission", rc == LV_E_OWNER_MISMATCH && d.detail &&
                  strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        /* decline END TRANSFER returns HELD with restored write */
        memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr)); memset(&r, 0, sizeof(r));
        { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 0u, NULL, 0u);
          rc = e->ops->transfer_confirm(e->own, &cq, &tr, &r, &d); }
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6010u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u); lv_diag d2; memset(&d2, 0, sizeof(d2));
          int rc2 = (int)e->ops->check_write(e->own, &wc, NULL, &d2);
          m10_check(&g, "end.transfer_decline_restores_held_old_owner_write", rc == LV_OK &&
                    tr.state == LV_OWNERSHIP_TRANSFER_CANCELED && r.state == LV_OWNERSHIP_STATE_HELD &&
                    wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u && rc2 == LV_OK,
                    "rc=%d rstate=%u rc2=%d", (int)rc, r.state, rc2); }
        /* END TRANSFER again, then confirm with handover succeeds; ENDING accessible to confirm */
        memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
        er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6010u, 1u, LV_OWNERSHIP_DIM_RESOURCE,
            LV_OWNERSHIP_END_TRANSFER, 1u, c2);
        rc = e->ops->end(e->own, &er, &r, &tr, &d); tid = tr.transfer_id;
        m10_check(&g, "end.transfer_second_begin_ok", rc == LV_OK && tid != 0u, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        { lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, NULL, 0u);
          rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d); }
        m10_check(&g, "end.transfer_confirm_without_resolution_draining_ending_kept", rc == LV_E_DRAINING,
                  "rc=%d", (int)rc);
        rec(e, e->own, 6010u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
        m10_check(&g, "end.transfer_draining_still_ending", r.state == LV_OWNERSHIP_STATE_ENDING &&
                  r.pending_transfer_id == tid && wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u,
                  "state=%u", r.state);
        memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr)); memset(&r, 0, sizeof(r));
        { lv_ownership_resolution rv = wp10_res(oid, LV_OWNERSHIP_RESOLUTION_HANDOVER, c2, "end-transfer-handover");
          lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op, e->c2, wp10_hash_cell(e->c2), tid, 1u, 1u, &rv, 1u);
          rc = e->ops->transfer_confirm(e->own, &cq, &tr, &r, &d); }
        m10_check(&g, "end.transfer_confirm_effective_gen2_unknown_retained", rc == LV_OK &&
                  tr.state == LV_OWNERSHIP_TRANSFER_CONFIRMED && tr.new_ownership_generation == 2u &&
                  r.state == LV_OWNERSHIP_STATE_HELD && wp10_owner_eq(&r.owner, &c2) &&
                  r.ownership_generation == 2u && r.unknown_effects == 1u &&
                  tr.unknown_effects_handed_over == 1u, "rc=%d state=%u gen=%llu unknown=%llu", (int)rc,
                  r.state, (unsigned long long)r.ownership_generation, (unsigned long long)r.unknown_effects);
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6010u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
          rc = e->ops->check_write(e->own, &wc, NULL, &d); }
        m10_check(&g, "end.transfer_old_owner_lost", rc == LV_E_OWNER_MISMATCH, "rc=%d", (int)rc);
    }
    /* ---- END POOL: active pool definitions and obligation handover ---- */
    {
        lv_ownership *own2 = NULL;
        lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6020u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
        memset(&d, 0, sizeof(d)); rc = e->ops->acquire(e->own, &ar, NULL, &d);
        memset(&d, 0, sizeof(d));
        lv_ownership_end_request er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6020u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_POOL, 1u, poolA);
        rc = e->ops->end(e->own, &er, NULL, NULL, &d);
        m10_check(&g, "pool.unseen_pool_is_not_active_rejected", rc == LV_E_OWNER_MISMATCH &&
                  wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        rec(e, e->own, 6020u, 1u, LV_OWNERSHIP_DIM_RESOURCE, &r, &d);
        m10_check(&g, "pool.reject_unseen_no_mutation", r.state == LV_OWNERSHIP_STATE_HELD &&
                  wp10_owner_eq(&r.owner, &c1) && r.ownership_generation == 1u, "state=%u", r.state);
        /* make poolA active through an existing record owned by the pool */
        { lv_ownership_acquire_request pa = wp10_acq(op, e->c1, poolA.owner_id_hash, 6021u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, poolA, zp);
          memset(&d, 0, sizeof(d));
          rc = e->ops->acquire(e->own, &pa, NULL, &d);
          m10_check(&g, "pool.pool_owner_record_acquire_activates_pool", rc == LV_OK, "rc=%d detail=%s",
                    (int)rc, d.detail ? d.detail : "NULL"); }
        /* add unknown + other obligations to 6020, then END POOL atomically hands them over */
        { lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6020u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 0xA1u);
          memset(&d, 0, sizeof(d)); rc = e->ops->obligation_add(e->own, &oa, NULL, &d);
          oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6020u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_OTHER, 0xA2u);
          rc = e->ops->obligation_add(e->own, &oa, NULL, &d); }
        memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
        er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6020u, 1u, LV_OWNERSHIP_DIM_RESOURCE,
            LV_OWNERSHIP_END_POOL, 1u, poolA);
        rc = e->ops->end(e->own, &er, &r, NULL, &d);
        m10_check(&g, "pool.end_pool_active_takes_over_gen2_obligations_handed", rc == LV_OK &&
                  r.state == LV_OWNERSHIP_STATE_HELD && wp10_owner_eq(&r.owner, &poolA) &&
                  r.ownership_generation == 2u && r.obligations_open == 0u && r.obligations_handed_over == 2u &&
                  r.unknown_effects == 1u && (r.flags & LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS) != 0u &&
                  (r.flags & LV_OWNERSHIP_FLAG_RESPONSIBILITY_RETAINED) != 0u, "rc=%d state=%u gen=%llu handed=%llu unknown=%llu",
                  (int)rc, r.state, (unsigned long long)r.ownership_generation,
                  (unsigned long long)r.obligations_handed_over, (unsigned long long)r.unknown_effects);
        { lv_ownership_obligation oarr[4]; uint32_t cnt = 0u; lv_ownership_key k = wp10_key(6020u, 1u, LV_OWNERSHIP_DIM_RESOURCE);
          memset(&d, 0, sizeof(d)); memset(oarr, 0, sizeof(oarr));
          rc = e->ops->list_obligations(e->own, &k, oarr, 4u, &cnt, &d);
          m10_check(&g, "pool.handed_obligations_responsible_is_pool_and_unknown_stays", rc == LV_OK && cnt == 2u &&
                    oarr[0].state == LV_OWNERSHIP_OBLIGATION_HANDED_OVER && wp10_owner_eq(&oarr[0].responsible, &poolA) &&
                    oarr[0].kind == LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT && oarr[1].state == LV_OWNERSHIP_OBLIGATION_HANDED_OVER &&
                    wp10_owner_eq(&oarr[1].responsible, &poolA), "rc=%d cnt=%u", (int)rc, cnt); }
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, wp10_hash_cell(e->c1), 6020u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 1u); memset(&d, 0, sizeof(d));
          rc = e->ops->check_write(e->own, &wc, NULL, &d); }
        m10_check(&g, "pool.old_owner_lost_after_end_pool", rc == LV_E_OWNER_MISMATCH && d.detail &&
                  strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d", (int)rc);
        { lv_ownership_write_check wc = wp10_wcheck(op, e->c1, poolA.owner_id_hash, 6020u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, 2u); memset(&d, 0, sizeof(d));
          rc = e->ops->check_write(e->own, &wc, NULL, &d); }
        m10_check(&g, "pool.pool_owner_write_ok_at_gen2", rc == LV_OK, "rc=%d", (int)rc);
        /* non-POOL logical target is not an END POOL target */
        { int rc2; lv_ownership_end_request bad = wp10_end(op, e->c1, poolA.owner_id_hash, 6020u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_POOL, 2u, logical);
          memset(&d, 0, sizeof(d)); rc2 = (int)e->ops->end(e->own, &bad, NULL, NULL, &d);
          m10_check(&g, "pool.logical_target_not_pool_rejected", rc2 != LV_OK, "rc=%d", rc2); }
        /* poolB becomes active only through an obligation responsible reference */
        { lv_ownership_record r2; lv_ownership_obligation ob2;
          lv_ownership_acquire_request a2 = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 6022u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
          memset(&d, 0, sizeof(d)); memset(&r2, 0, sizeof(r2));
          rc = e->ops->acquire(e->own, &a2, &r2, &d);
          memset(&d, 0, sizeof(d)); memset(&ob2, 0, sizeof(ob2));
          lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 6022u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_OTHER, 0xB1u);
          rc = e->ops->obligation_add(e->own, &oa, &ob2, &d);
          { lv_ownership_resolution rv = wp10_res(ob2.obligation_id, LV_OWNERSHIP_RESOLUTION_HANDOVER, poolB, "poolB-accept");
            lv_ownership_obligation_resolve_request orq = wp10_oresolve(op, e->c1, wp10_hash_cell(e->c1),
                ob2.obligation_id, rv); memset(&d, 0, sizeof(d));
            rc = e->ops->obligation_resolve(e->own, &orq, NULL, &d);
            m10_check(&g, "pool.handover_responsible_reference_creates_active_pool", rc == LV_OK, "rc=%d detail=%s",
                      (int)rc, d.detail ? d.detail : "NULL"); }
          memset(&d, 0, sizeof(d)); memset(&r2, 0, sizeof(r2));
          lv_ownership_end_request er2 = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6022u, 1u,
              LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_POOL, 1u, poolB);
          rc = e->ops->end(e->own, &er2, &r2, NULL, &d);
          m10_check(&g, "pool.active_via_obligation_responsible_end_pool_ok", rc == LV_OK &&
                    wp10_owner_eq(&r2.owner, &poolB) && r2.ownership_generation == 2u &&
                    r2.obligations_handed_over == 1u && r2.obligations_open == 0u, "rc=%d gen=%llu handed=%llu",
                    (int)rc, (unsigned long long)r2.ownership_generation, (unsigned long long)r2.obligations_handed_over);
        }
        /* activity is per service state: a fresh service must not consider poolA active */
        memset(&d, 0, sizeof(d));
        rc = wp10_open_own(e, 8u, 8u, 8u, NULL, NULL, (uint32_t)LV_AT0_CONTEXT, 0u, NULL, &own2, &d);
        if (rc == LV_OK && own2 != NULL) {
            lv_ownership_record r3; lv_ownership_acquire_request a3 = wp10_acq(op, e->c1, wp10_hash_cell(e->c1),
                6030u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c1, zp);
            memset(&d, 0, sizeof(d)); memset(&r3, 0, sizeof(r3));
            rc = e->ops->acquire(own2, &a3, &r3, &d);
            memset(&d, 0, sizeof(d));
            lv_ownership_end_request er3 = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 6030u, 1u,
                LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_END_POOL, 1u, poolA);
            rc = e->ops->end(own2, &er3, NULL, NULL, &d);
            m10_check(&g, "pool.activity_is_local_to_service_instance", rc == LV_E_OWNER_MISMATCH &&
                      d.detail && strcmp(d.detail, "ownership.not_owner") == 0, "rc=%d detail=%s", (int)rc,
                      d.detail ? d.detail : "NULL");
            (void)e->ops->close(own2, &d);
        } else {
            m10_check(&g, "pool.second_service_open", 0, "rc=%d", (int)rc);
        }
    }
    (void)arr; (void)tid;
}

int main(void)
{
    wp10_env e; lv_err err;
    m10_init(&g, "M10-WP10-P02", "real-abi");
    err = wp10_env_start(&e, 1);
    if (err != LV_OK) { m10_blocked(&g, "environment.start", "wp10_env_start rc=%d", (int)err); return m10_finish(&g); }
    transfer_two_party(&e);
    obligations_and_unknown(&e);
    end_actions(&e);
    wp10_env_stop(&e);
    return m10_finish(&g);
}

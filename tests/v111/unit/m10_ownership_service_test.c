/* M10 WP-10 ownership service unit test (real type system / CellCore / gate /
 * fault log; AT0 context-local service, no store).
 *
 * Covers: five separable ownership dimensions with independent owners and
 * independent write rights; acquire/derive; single owner (no dual owner);
 * generation/identity write guard; two-party transfer begin -> confirm with
 * generation bump, stale/old-owner rejection, decline, obligations settled or
 * handed over, unknown-effect responsibility retained and never dropped;
 * END RELEASE / TRANSFER / POOL; list/get/transfer/obligation queries and
 * capacity semantics; stats; real fault facts on rejection; invalid args.
 */
#include "unit/m10_ownership_test_util.h"

static lv_ownership_acquire_request mk_acq(m10o_env *e, lv_ownership_owner owner,
                                           lv_cell_id actor, uint64_t ahash,
                                           uint64_t oid, uint64_t ogen,
                                           uint32_t dim, lv_type_pin pin)
{
    lv_ownership_acquire_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    (void)m10o_op(e, &req.op);
    req.actor = actor;
    req.actor_id_hash = ahash;
    req.object_id = oid;
    req.object_generation = ogen;
    req.dimension = dim;
    req.owner = owner;
    req.type_pin = pin;
    return req;
}

static lv_ownership_transfer_request mk_tbegin(m10o_env *e,
                                               lv_ownership_owner receiver,
                                               lv_cell_id actor,
                                               uint64_t ahash, uint64_t oid,
                                               uint64_t ogen, uint32_t dim,
                                               uint64_t expected_gen)
{
    lv_ownership_transfer_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    (void)m10o_op(e, &req.op);
    req.actor = actor;
    req.actor_id_hash = ahash;
    req.object_id = oid;
    req.object_generation = ogen;
    req.dimension = dim;
    req.expected_ownership_generation = expected_gen;
    req.receiver = receiver;
    return req;
}

static lv_ownership_obligation_add_request mk_add(m10o_env *e,
                                                  lv_cell_id actor,
                                                  uint64_t ahash, uint64_t oid,
                                                  uint64_t ogen, uint32_t dim,
                                                  uint32_t kind, uint64_t ref)
{
    lv_ownership_obligation_add_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    (void)m10o_op(e, &req.op);
    req.actor = actor;
    req.actor_id_hash = ahash;
    req.object_id = oid;
    req.object_generation = ogen;
    req.dimension = dim;
    req.kind = kind;
    req.ref = ref;
    req.evidence = m10o_ev("obligation-evidence");
    return req;
}

static lv_ownership_end_request mk_end(m10o_env *e, lv_cell_id actor,
                                       uint64_t ahash, uint64_t oid,
                                       uint64_t ogen, uint32_t dim,
                                       uint32_t action, uint64_t expected_gen,
                                       lv_ownership_owner target)
{
    lv_ownership_end_request req;
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    (void)m10o_op(e, &req.op);
    req.actor = actor;
    req.actor_id_hash = ahash;
    req.object_id = oid;
    req.object_generation = ogen;
    req.dimension = dim;
    req.action = action;
    req.expected_ownership_generation = expected_gen;
    req.target = target;
    return req;
}

static lv_ownership_write_check mk_cw(m10o_env *e, lv_cell_id actor,
                                      uint64_t ahash, uint64_t oid,
                                      uint64_t ogen, uint32_t dim,
                                      uint64_t gen)
{
    lv_ownership_write_check chk;
    memset(&chk, 0, sizeof(chk));
    chk.struct_size = (uint32_t)sizeof(chk);
    (void)m10o_op(e, &chk.op);
    chk.actor = actor;
    chk.actor_id_hash = ahash;
    chk.object_id = oid;
    chk.object_generation = ogen;
    chk.dimension = dim;
    chk.ownership_generation = gen;
    return chk;
}

int main(void)
{
    m10o_result r;
    m10o_env e;
    lv_err err;
    lv_cell_id zero;
    lv_cell_id root;
    lv_cell_id c1;
    lv_cell_id c2;
    lv_cell_id c3;
    lv_ownership_owner o1;
    lv_ownership_owner o2;
    lv_ownership_owner o3;
    lv_ownership_owner ol;
    lv_ownership_owner od;
    lv_ownership_owner opool;
    uint64_t h1;
    uint64_t h2;
    uint64_t h3;
    lv_ownership_record rec;
    lv_ownership_record rec2;
    lv_ownership_record rec3;
    lv_ownership_transfer tr;
    lv_ownership_transfer tr2;
    lv_ownership_obligation ob;
    lv_ownership_obligation ob2;
    lv_ownership_obligation obs[2];
    lv_ownership_stats st;
    lv_ownership_acquire_request areq;
    lv_ownership_derive_request dreq;
    lv_ownership_transfer_request treq;
    lv_ownership_transfer_confirm_request creq;
    lv_ownership_resolution res[2];
    lv_ownership_end_request ereq;
    lv_ownership_write_check cw;
    lv_ownership_obligation_add_request areq2;
    lv_ownership_obligation_resolve_request rreq;
    lv_ownership_key key;
    lv_ownership_filter filter;
    lv_ownership_transfer_filter tfilter;
    lv_type_pin zp;
    uint32_t n = 0u;
    uint32_t fault_before = 0u;
    uint32_t fault_after = 0u;
    lv_fault_record fr;

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));
    memset(&zp, 0, sizeof(zp));

    err = m10o_start(&e, 1);
    m10o_check(&r, "start_real_type_env_and_ownership_ops",
               err == LV_OK && e.ops != NULL && e.own_state != NULL &&
                   e.ops->api_version == LVMPS_OWNERSHIP_API_VERSION &&
                   e.ops->struct_size == (uint32_t)sizeof(lv_ownership_ops),
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m10o_finish(&r, "m10_ownership_service_test");
    }
    err = m10o_add_cell(&e, zero, &root);
    if (err == LV_OK) {
        err = m10o_add_cell(&e, root, &c1);
    }
    if (err == LV_OK) {
        err = m10o_add_cell(&e, root, &c2);
    }
    if (err == LV_OK) {
        err = m10o_add_cell(&e, root, &c3);
    }
    m10o_check(&r, "real_cells_created", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = m10o_open_default(&e);
    m10o_check(&r, "open_default_at0_service", err == LV_OK && e.own != NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_service_test");
    }
    o1 = m10o_owner_cell(c1);
    o2 = m10o_owner_cell(c2);
    o3 = m10o_owner_cell(c3);
    ol = m10o_owner_logical("domain-authority");
    od = m10o_owner_logical("definition-authority");
    opool = m10o_owner_pool("pool-1");
    h1 = m10o_hash_cell(c1);
    h2 = m10o_hash_cell(c2);
    h3 = m10o_hash_cell(c3);

    /* ---- five separable dimensions with different owners ---- */
    areq = mk_acq(&e, o1, c1, h1, 100u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
    m10o_check(&r, "acquire_resource_c1",
               err == LV_OK && rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                   rec.owner.kind == (uint32_t)LV_OWNERSHIP_OWNER_CELL &&
                   rec.owner.cell.instance == c1.instance &&
                   rec.ownership_generation == 1u && rec.record_id != 0u,
               "err=%s state=%u gen=%llu", lvmps_err_name(err), rec.state,
               (unsigned long long)rec.ownership_generation);
    areq = mk_acq(&e, o2, c2, h2, 100u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_EFFECT, zp);
    err = e.ops->acquire(e.own, &areq, &rec2, &e.diag);
    m10o_check(&r, "acquire_effect_c2",
               err == LV_OK && rec2.owner.cell.instance == c2.instance &&
                   rec2.record_id > rec.record_id,
               "err=%s", lvmps_err_name(err));
    areq = mk_acq(&e, o3, c3, h3, 100u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_LIFECYCLE, zp);
    err = e.ops->acquire(e.own, &areq, &rec3, &e.diag);
    m10o_check(&r, "acquire_lifecycle_c3", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    areq = mk_acq(&e, ol, c1, ol.owner_id_hash, 100u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_DOMAIN, zp);
    err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
    m10o_check(&r, "acquire_domain_logical_actor_c1",
               err == LV_OK &&
                   rec.owner.kind == (uint32_t)LV_OWNERSHIP_OWNER_LOGICAL &&
                   rec.owner.owner_id_hash == ol.owner_id_hash &&
                   m10o_cell_zero(rec.owner.cell),
               "err=%s", lvmps_err_name(err));
    areq = mk_acq(&e, od, c2, od.owner_id_hash, 100u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_DEFINITION, zp);
    err = e.ops->acquire(e.own, &areq, &rec2, &e.diag);
    m10o_check(&r, "acquire_definition_logical_actor_c2", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.own, &st, &e.diag);
    m10o_check(&r, "five_records_five_owners_held",
               err == LV_OK && st.objects == 5u && st.held == 5u &&
                   st.transfer_pending == 0u && st.ended == 0u,
               "err=%s objects=%llu held=%llu", lvmps_err_name(err),
               (unsigned long long)st.objects,
               (unsigned long long)st.held);

    /* ---- independent write rights per dimension ---- */
    cw = mk_cw(&e, c1, h1, 100u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, &rec, &e.diag);
    m10o_check(&r, "check_write_owner_ok", err == LV_OK &&
                   rec.owner.cell.instance == c1.instance,
               "err=%s", lvmps_err_name(err));
    cw = mk_cw(&e, c2, h2, 100u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "check_write_non_owner_rejected",
               err == LV_E_OWNER_MISMATCH &&
                   e.diag.reason == LV_REASON_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    cw = mk_cw(&e, c1, h1, 100u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 2u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "check_write_stale_generation",
               err == LV_E_CONSTRAINT_CHANGED &&
                   e.diag.reason == LV_REASON_BINDING_STALE &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_STALE),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    cw = mk_cw(&e, c1, h1, 100u, 1u, (uint32_t)LV_OWNERSHIP_DIM_EFFECT, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "dimension_right_not_implied",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
               "err=%s", lvmps_err_name(err));
    cw = mk_cw(&e, c1, h1, 999u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "check_write_unknown_key",
               err == LV_E_STALE_HANDLE &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_UNKNOWN),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    /* ---- dual owner rejected with no mutation and a real fault fact ---- */
    (void)lvmps_fault_count(e.base.faults, &fault_before);
    areq = mk_acq(&e, o2, c2, h2, 100u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "acquire_owned_key_dual_owner",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    (void)lvmps_fault_count(e.base.faults, &fault_after);
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.object_id = 100u;
    key.object_generation = 1u;
    key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    m10o_check(&r, "dual_owner_leaves_record_unchanged",
               err == LV_OK && rec.owner.cell.instance == c1.instance &&
                   rec.record_generation == 1u,
               "err=%s rg=%llu", lvmps_err_name(err),
               (unsigned long long)rec.record_generation);
    m10o_check(&r, "rejected_acquire_records_real_fault_fact",
               fault_after == fault_before + 1u &&
                   lvmps_fault_find(e.base.faults, fault_after, &fr) == LV_OK &&
                   fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                   fr.reason == (uint32_t)LV_REASON_OWNER_MISMATCH &&
                   fr.subject.instance == c2.instance,
               "before=%u after=%u", fault_before, fault_after);

    /* ---- derive ---- */
    memset(&dreq, 0, sizeof(dreq));
    dreq.struct_size = (uint32_t)sizeof(dreq);
    (void)m10o_op(&e, &dreq.op);
    dreq.actor = c1;
    dreq.actor_id_hash = h1;
    dreq.parent_object_id = 100u;
    dreq.parent_object_generation = 1u;
    dreq.expected_parent_ownership_generation = 1u;
    dreq.child_object_id = 200u;
    dreq.child_object_generation = 1u;
    dreq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    dreq.child_owner = o1;
    err = e.ops->derive(e.own, &dreq, &rec, &e.diag);
    m10o_check(&r, "derive_child_owner_generation_one",
               err == LV_OK && rec.object_id == 200u &&
                   rec.ownership_generation == 1u &&
                   rec.owner.cell.instance == c1.instance,
               "err=%s", lvmps_err_name(err));
    dreq.child_object_id = 201u;
    dreq.child_owner = o3;
    dreq.expected_parent_ownership_generation = 2u;
    err = e.ops->derive(e.own, &dreq, NULL, &e.diag);
    m10o_check(&r, "derive_stale_parent_generation",
               err == LV_E_CONSTRAINT_CHANGED &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_STALE),
               "err=%s", lvmps_err_name(err));
    dreq.expected_parent_ownership_generation = 1u;
    dreq.child_object_id = 200u;
    dreq.child_owner = o1;
    err = e.ops->derive(e.own, &dreq, NULL, &e.diag);
    m10o_check(&r, "derive_owned_child_dual_owner",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER),
               "err=%s", lvmps_err_name(err));
    dreq.child_object_id = 201u;
    dreq.actor = c2;
    dreq.actor_id_hash = h2;
    err = e.ops->derive(e.own, &dreq, NULL, &e.diag);
    m10o_check(&r, "derive_non_owner_rejected",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
               "err=%s", lvmps_err_name(err));
    dreq.actor = c1;
    dreq.actor_id_hash = h1;
    dreq.child_owner = o3;
    err = e.ops->derive(e.own, &dreq, &rec, &e.diag);
    m10o_check(&r, "derive_separated_child_owner",
               err == LV_OK && rec.owner.cell.instance == c3.instance,
               "err=%s", lvmps_err_name(err));

    /* ---- obligations + two-party transfer ---- */
    areq = mk_acq(&e, o1, c1, h1, 300u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
    m10o_check(&r, "acquire_transfer_object", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    areq2 = mk_add(&e, c1, h1, 300u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_PENDING_EFFECT, 11u);
    err = e.ops->obligation_add(e.own, &areq2, &ob, &e.diag);
    m10o_check(&r, "obligation_add_pending_effect",
               err == LV_OK && ob.obligation_id != 0u &&
                   ob.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN &&
                   ob.responsible.cell.instance == c1.instance &&
                   ob.obligation_generation == 1u,
               "err=%s id=%llu", lvmps_err_name(err),
               (unsigned long long)ob.obligation_id);
    areq2 = mk_add(&e, c1, h1, 300u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 22u);
    err = e.ops->obligation_add(e.own, &areq2, &ob2, &e.diag);
    m10o_check(&r, "obligation_add_unknown_effect",
               err == LV_OK && ob2.obligation_id > ob.obligation_id &&
                   ob2.kind ==
                       (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT,
               "err=%s", lvmps_err_name(err));
    areq2 = mk_add(&e, c2, h2, 300u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_OTHER, 33u);
    err = e.ops->obligation_add(e.own, &areq2, NULL, &e.diag);
    m10o_check(&r, "obligation_add_non_owner_rejected",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
               "err=%s", lvmps_err_name(err));

    treq = mk_tbegin(&e, o2, c1, h1, 300u, 1u,
                     (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->transfer_begin(e.own, &treq, &tr, &e.diag);
    m10o_check(&r, "transfer_begin_pending_receiver",
               err == LV_OK &&
                   tr.state ==
                       (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER &&
                   tr.confirmations == 1u && tr.required_confirmations == 2u &&
                   tr.open_obligations_at_begin == 2u &&
                   tr.expected_ownership_generation == 1u &&
                   tr.new_ownership_generation == 0u,
               "err=%s state=%u open=%llu", lvmps_err_name(err), tr.state,
               (unsigned long long)tr.open_obligations_at_begin);
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    key.object_id = 300u;
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    m10o_check(&r, "pending_transfer_keeps_old_owner",
               err == LV_OK &&
                   rec.state ==
                       (uint32_t)LV_OWNERSHIP_STATE_TRANSFER_PENDING &&
                   rec.owner.cell.instance == c1.instance &&
                   rec.ownership_generation == 1u &&
                   rec.pending_transfer_id == tr.transfer_id,
               "err=%s state=%u gen=%llu", lvmps_err_name(err), rec.state,
               (unsigned long long)rec.ownership_generation);
    cw = mk_cw(&e, c1, h1, 300u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "pending_transfer_old_owner_can_still_write",
               err == LV_OK, "err=%s", lvmps_err_name(err));
    treq = mk_tbegin(&e, o3, c1, h1, 300u, 1u,
                     (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->transfer_begin(e.own, &treq, NULL, &e.diag);
    m10o_check(&r, "second_transfer_while_pending_rejected",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    memset(&creq, 0, sizeof(creq));
    creq.struct_size = (uint32_t)sizeof(creq);
    (void)m10o_op(&e, &creq.op);
    creq.actor = c3;
    creq.actor_id_hash = h3;
    creq.transfer_id = tr.transfer_id;
    creq.expected_ownership_generation = 1u;
    creq.accept = 1u;
    err = e.ops->transfer_confirm(e.own, &creq, NULL, NULL, &e.diag);
    m10o_check(&r, "confirm_by_non_receiver_rejected",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
               "err=%s", lvmps_err_name(err));
    creq.actor = c2;
    creq.actor_id_hash = h2;
    creq.accept = 1u;
    err = e.ops->transfer_confirm(e.own, &creq, NULL, NULL, &e.diag);
    m10o_check(&r, "confirm_without_obligation_resolutions_drains",
               err == LV_E_DRAINING &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    err = e.ops->get_transfer(e.own, tr.transfer_id, &tr2, &e.diag);
    m10o_check(&r, "draining_rejection_leaves_pending_unchanged",
               err == LV_OK &&
                   tr2.state ==
                       (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER,
               "err=%s", lvmps_err_name(err));

    memset(res, 0, sizeof(res));
    res[0].struct_size = (uint32_t)sizeof(res[0]);
    res[0].obligation_id = ob.obligation_id;
    res[0].resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE;
    res[0].evidence = m10o_ev("external-effect-confirmed");
    res[1].struct_size = (uint32_t)sizeof(res[1]);
    res[1].obligation_id = ob2.obligation_id;
    res[1].resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE;
    res[1].evidence = m10o_ev("");
    creq.resolution_count = 2u;
    creq.resolutions = res;
    err = e.ops->transfer_confirm(e.own, &creq, NULL, NULL, &e.diag);
    m10o_check(&r, "unknown_effect_settle_without_evidence_rejected",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    res[1].resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_HANDOVER;
    res[1].new_responsible = o2;
    res[1].evidence = m10o_ev("receiver-accepts-unknown");
    err = e.ops->transfer_confirm(e.own, &creq, &tr2, &rec3, &e.diag);
    m10o_check(&r, "confirm_with_settle_and_handover_succeeds",
               err == LV_OK && tr2.state ==
                       (uint32_t)LV_OWNERSHIP_TRANSFER_CONFIRMED &&
                   tr2.confirmations == 3u && tr2.new_ownership_generation == 2u &&
                   tr2.obligations_settled == 1u &&
                   tr2.obligations_handed_over == 1u &&
                   tr2.unknown_effects_handed_over == 1u,
               "err=%s state=%u conf=%u settled=%llu handed=%llu", lvmps_err_name(err),
               tr2.state, tr2.confirmations,
               (unsigned long long)tr2.obligations_settled,
               (unsigned long long)tr2.obligations_handed_over);
    m10o_check(&r, "confirm_transfers_owner_and_generation",
               rec3.owner.cell.instance == c2.instance &&
                   rec3.ownership_generation == 2u &&
                   rec3.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                   rec3.pending_transfer_id == 0u &&
                   rec3.obligations_open == 0u &&
                   rec3.obligations_settled == 1u &&
                   rec3.obligations_handed_over == 1u &&
                   rec3.unknown_effects == 1u &&
                   (rec3.flags &
                    (uint32_t)LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS) != 0u &&
                   (rec3.flags &
                    (uint32_t)LV_OWNERSHIP_FLAG_RESPONSIBILITY_RETAINED) != 0u,
               "owner=%llu gen=%llu state=%u open=%llu settled=%llu handed=%llu unknown=%llu flags=%u",
               (unsigned long long)rec3.owner.cell.instance,
               (unsigned long long)rec3.ownership_generation, rec3.state,
               (unsigned long long)rec3.obligations_open,
               (unsigned long long)rec3.obligations_settled,
               (unsigned long long)rec3.obligations_handed_over,
               (unsigned long long)rec3.unknown_effects, rec3.flags);
    err = e.ops->list_obligations(e.own, &key, &ob, 1u, &n, &e.diag);
    m10o_check(&r, "list_obligations_small_cap_arena_full_with_total",
               err == LV_E_ARENA_FULL && n == 2u &&
                   ob.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED,
               "err=%s n=%u state=%u", lvmps_err_name(err), n, ob.state);
    err = e.ops->list_obligations(e.own, &key, &ob, 0u, &n, &e.diag);
    m10o_check(&r, "list_obligations_zero_cap_reports_total",
               err == LV_E_ARENA_FULL && n == 2u, "err=%s n=%u",
               lvmps_err_name(err), n);
    err = e.ops->list_obligations(e.own, &key, obs, 2u, &n, &e.diag);
    m10o_check(&r, "list_obligations_reports_handed_over_unknown",
               err == LV_OK && n == 2u &&
                   obs[0].state == (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED &&
                   obs[1].state ==
                       (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER,
               "err=%s n=%u state0=%u state1=%u", lvmps_err_name(err), n,
               obs[0].state, obs[1].state);
    ob2 = obs[1];
    m10o_check(&r, "unknown_effect_responsibility_moved_not_dropped",
               err == LV_OK && n == 2u &&
                   ob2.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER &&
                   ob2.responsible.cell.instance == c2.instance &&
                   ob2.kind ==
                       (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT,
               "err=%s n=%u state=%u", lvmps_err_name(err), n, ob2.state);

    cw = mk_cw(&e, c1, h1, 300u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "old_owner_immediately_loses_write",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    cw = mk_cw(&e, c2, h2, 300u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "new_owner_old_generation_stale",
               err == LV_E_CONSTRAINT_CHANGED &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_STALE),
               "err=%s", lvmps_err_name(err));
    cw = mk_cw(&e, c2, h2, 300u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 2u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "new_owner_current_generation_ok", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    areq2 = mk_add(&e, c1, h1, 300u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_OTHER, 44u);
    err = e.ops->obligation_add(e.own, &areq2, NULL, &e.diag);
    m10o_check(&r, "old_owner_cannot_add_obligation_after_confirm",
               err == LV_E_OWNER_MISMATCH, "err=%s", lvmps_err_name(err));

    /* resolve the handed-over unknown effect with evidence */
    memset(&rreq, 0, sizeof(rreq));
    rreq.struct_size = (uint32_t)sizeof(rreq);
    (void)m10o_op(&e, &rreq.op);
    rreq.actor = c2;
    rreq.actor_id_hash = h2;
    rreq.obligation_id = ob2.obligation_id;
    rreq.resolution.struct_size = (uint32_t)sizeof(rreq.resolution);
    rreq.resolution.obligation_id = ob2.obligation_id;
    rreq.resolution.resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE;
    rreq.resolution.evidence = m10o_ev("external-truth-confirmed");
    err = e.ops->obligation_resolve(e.own, &rreq, &ob, &e.diag);
    m10o_check(&r, "handed_over_unknown_can_be_settled_with_evidence",
               err == LV_OK &&
                   ob.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_SETTLED &&
                   ob.obligation_generation == 3u,
               "err=%s state=%u gen=%llu", lvmps_err_name(err), ob.state,
               (unsigned long long)ob.obligation_generation);
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    m10o_check(&r, "settled_unknown_clears_unknown_count",
               err == LV_OK && rec.unknown_effects == 0u &&
                   (rec.flags &
                    (uint32_t)LV_OWNERSHIP_FLAG_UNKNOWN_OBLIGATIONS) == 0u &&
                   rec.obligations_settled == 2u,
               "err=%s unknown=%llu flags=%u", lvmps_err_name(err),
               (unsigned long long)rec.unknown_effects, rec.flags);
    err = e.ops->obligation_resolve(e.own, &rreq, NULL, &e.diag);
    m10o_check(&r, "settled_obligation_immutable",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    /* ---- G-WP10-1 regression: HANDOVER must name a NEW responsible owner;
     * self-handover must be rejected and must not clear obligations_open or
     * let END RELEASE bypass draining. ---- */
    areq = mk_acq(&e, o1, c1, h1, 310u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    areq2 = mk_add(&e, c1, h1, 310u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_PENDING_EFFECT, 88u);
    err = err == LV_OK ? e.ops->obligation_add(e.own, &areq2, &ob, &e.diag)
                       : err;
    m10o_check(&r, "self_handover_setup",
               err == LV_OK &&
                   ob.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN,
               "err=%s", lvmps_err_name(err));
    memset(&rreq, 0, sizeof(rreq));
    rreq.struct_size = (uint32_t)sizeof(rreq);
    (void)m10o_op(&e, &rreq.op);
    rreq.actor = c1;
    rreq.actor_id_hash = h1;
    rreq.obligation_id = ob.obligation_id;
    rreq.resolution.struct_size = (uint32_t)sizeof(rreq.resolution);
    rreq.resolution.obligation_id = ob.obligation_id;
    rreq.resolution.resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_HANDOVER;
    rreq.resolution.new_responsible = o1; /* same as current responsible */
    rreq.resolution.evidence = m10o_ev("accept-evid");
    err = e.ops->obligation_resolve(e.own, &rreq, &ob2, &e.diag);
    m10o_check(&r, "handover_to_same_responsible_rejected_new_owner_required",
               err == LV_E_INTERNAL &&
                   e.diag.reason == LV_REASON_INTERNAL &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_ARGS),
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason),
               e.diag.detail != NULL ? e.diag.detail : "?");
    memset(&key, 0, sizeof(key));
    key.struct_size = (uint32_t)sizeof(key);
    key.object_id = 310u;
    key.object_generation = 1u;
    key.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    err = err == LV_OK ? e.ops->list_obligations(e.own, &key, &ob2, 4u, &n,
                                                 &e.diag)
                       : err;
    m10o_check(&r, "self_handover_leaves_obligation_open_and_responsible",
               err == LV_OK && n == 1u &&
                   ob2.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_OPEN &&
                   ob2.responsible.cell.instance == c1.instance &&
                   ob2.obligation_generation == 1u &&
                   rec.obligations_open == 1u &&
                   rec.obligations_handed_over == 0u &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD,
               "n=%u state=%u gen=%llu open=%llu handed=%llu", n, ob2.state,
               (unsigned long long)ob2.obligation_generation,
               (unsigned long long)rec.obligations_open,
               (unsigned long long)rec.obligations_handed_over);
    ereq = mk_end(&e, c1, h1, 310u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                  (uint32_t)LV_OWNERSHIP_END_RELEASE, 1u, o1);
    err = e.ops->end(e.own, &ereq, &rec, NULL, &e.diag);
    m10o_check(&r, "self_handover_must_not_bypass_release_drain",
               err == LV_E_DRAINING &&
                   e.diag.reason == LV_REASON_NOT_READY &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason),
               e.diag.detail != NULL ? e.diag.detail : "?");
    err = e.ops->get(e.own, &key, &rec, &e.diag);
    m10o_check(&r, "self_handover_release_attempt_leaves_record_held",
               err == LV_OK &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                   rec.ownership_generation == 1u &&
                   rec.obligations_open == 1u,
               "err=%s state=%u gen=%llu open=%llu", lvmps_err_name(err),
               rec.state, (unsigned long long)rec.ownership_generation,
               (unsigned long long)rec.obligations_open);
    /* handing the same OPEN obligation to a different owner still works */
    rreq.resolution.new_responsible = o2;
    err = e.ops->obligation_resolve(e.own, &rreq, &ob2, &e.diag);
    m10o_check(&r, "handover_to_different_responsible_still_allowed",
               err == LV_OK &&
                   ob2.state == (uint32_t)LV_OWNERSHIP_OBLIGATION_HANDED_OVER &&
                   ob2.responsible.cell.instance == c2.instance,
               "err=%s state=%u", lvmps_err_name(err), ob2.state);

    /* ---- decline keeps old owner ---- */
    areq = mk_acq(&e, o1, c1, h1, 301u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    treq = mk_tbegin(&e, o2, c1, h1, 301u, 1u,
                     (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = err == LV_OK ? e.ops->transfer_begin(e.own, &treq, &tr, &e.diag) : err;
    creq = (lv_ownership_transfer_confirm_request){0};
    creq.struct_size = (uint32_t)sizeof(creq);
    (void)m10o_op(&e, &creq.op);
    creq.actor = c2;
    creq.actor_id_hash = h2;
    creq.transfer_id = tr.transfer_id;
    creq.expected_ownership_generation = 1u;
    creq.accept = 0u;
    err = e.ops->transfer_confirm(e.own, &creq, &tr2, &rec, &e.diag);
    m10o_check(&r, "decline_cancels_and_keeps_old_owner",
               err == LV_OK &&
                   tr2.state == (uint32_t)LV_OWNERSHIP_TRANSFER_CANCELED &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                   rec.owner.cell.instance == c1.instance &&
                   rec.ownership_generation == 1u &&
                   rec.pending_transfer_id == 0u,
               "err=%s state=%u recstate=%u", lvmps_err_name(err), tr2.state,
               rec.state);
    cw = mk_cw(&e, c1, h1, 301u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "decline_keeps_old_owner_writable", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    err = e.ops->transfer_confirm(e.own, &creq, NULL, NULL, &e.diag);
    m10o_check(&r, "confirm_after_decline_transfer_state",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE),
               "err=%s", lvmps_err_name(err));

    /* obligation added while transfer is pending must also be resolved */
    areq = mk_acq(&e, o1, c1, h1, 302u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    treq = mk_tbegin(&e, o2, c1, h1, 302u, 1u,
                     (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = err == LV_OK ? e.ops->transfer_begin(e.own, &treq, &tr, &e.diag) : err;
    areq2 = mk_add(&e, c1, h1, 302u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_OTHER, 55u);
    err = err == LV_OK ? e.ops->obligation_add(e.own, &areq2, &ob, &e.diag) : err;
    m10o_check(&r, "obligation_add_while_pending_allowed_for_owner",
               err == LV_OK && ob.obligation_id != 0u,
               "err=%s", lvmps_err_name(err));
    memset(&creq, 0, sizeof(creq));
    creq.struct_size = (uint32_t)sizeof(creq);
    (void)m10o_op(&e, &creq.op);
    creq.actor = c2;
    creq.actor_id_hash = h2;
    creq.transfer_id = tr.transfer_id;
    creq.expected_ownership_generation = 1u;
    creq.accept = 1u;
    err = e.ops->transfer_confirm(e.own, &creq, NULL, NULL, &e.diag);
    m10o_check(&r, "confirm_requires_late_open_obligation_resolution",
               err == LV_E_DRAINING &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
               "err=%s", lvmps_err_name(err));
    memset(res, 0, sizeof(res));
    res[0].struct_size = (uint32_t)sizeof(res[0]);
    res[0].obligation_id = ob.obligation_id;
    res[0].resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_HANDOVER;
    res[0].new_responsible = o2;
    res[0].evidence = m10o_ev("receiver-handover-evidence");
    creq.resolution_count = 1u;
    creq.resolutions = res;
    err = e.ops->transfer_confirm(e.own, &creq, &tr2, &rec, &e.diag);
    m10o_check(&r, "late_obligation_handover_then_confirm",
               err == LV_OK &&
                   rec.owner.cell.instance == c2.instance &&
                   rec.obligations_handed_over == 1u &&
                   tr2.obligations_handed_over == 1u,
               "err=%s", lvmps_err_name(err));

    /* ---- END RELEASE / TRANSFER / POOL ---- */
    areq = mk_acq(&e, o1, c1, h1, 400u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    areq2 = mk_add(&e, c1, h1, 400u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 66u);
    err = err == LV_OK ? e.ops->obligation_add(e.own, &areq2, &ob, &e.diag) : err;
    ereq = mk_end(&e, c1, h1, 400u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                  (uint32_t)LV_OWNERSHIP_END_RELEASE, 1u, o1);
    err = e.ops->end(e.own, &ereq, &rec, NULL, &e.diag);
    m10o_check(&r, "end_release_with_open_unknown_drains",
               err == LV_E_DRAINING &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS),
               "err=%s", lvmps_err_name(err));
    memset(&rreq, 0, sizeof(rreq));
    rreq.struct_size = (uint32_t)sizeof(rreq);
    (void)m10o_op(&e, &rreq.op);
    rreq.actor = c1;
    rreq.actor_id_hash = h1;
    rreq.obligation_id = ob.obligation_id;
    rreq.resolution.struct_size = (uint32_t)sizeof(rreq.resolution);
    rreq.resolution.obligation_id = ob.obligation_id;
    rreq.resolution.resolution = (uint32_t)LV_OWNERSHIP_RESOLUTION_SETTLE;
    rreq.resolution.evidence = m10o_ev("effect-reconciled");
    err = e.ops->obligation_resolve(e.own, &rreq, NULL, &e.diag);
    err = err == LV_OK ? e.ops->end(e.own, &ereq, &rec, NULL, &e.diag) : err;
    m10o_check(&r, "end_release_after_settlement_ends_permanently",
               err == LV_OK &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_ENDED &&
                   rec.ownership_generation == 2u &&
                   (rec.flags & (uint32_t)LV_OWNERSHIP_FLAG_ENDED) != 0u,
               "err=%s state=%u gen=%llu flags=%u", lvmps_err_name(err),
               rec.state, (unsigned long long)rec.ownership_generation,
               rec.flags);
    cw = mk_cw(&e, c1, h1, 400u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 2u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "ended_record_never_passes_check_write",
               err == LV_E_OWNER_MISMATCH &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
               "err=%s", lvmps_err_name(err));
    ereq.expected_ownership_generation = 2u;
    err = e.ops->end(e.own, &ereq, NULL, NULL, &e.diag);
    m10o_check(&r, "end_on_ended_record_rejected",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_TRANSFER_STATE),
               "err=%s", lvmps_err_name(err));

    areq = mk_acq(&e, o1, c1, h1, 401u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    ereq = mk_end(&e, c1, h1, 401u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                  (uint32_t)LV_OWNERSHIP_END_TRANSFER, 1u, o2);
    err = err == LV_OK ? e.ops->end(e.own, &ereq, &rec, &tr, &e.diag) : err;
    m10o_check(&r, "end_transfer_returns_pending_ending_record",
               err == LV_OK &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_ENDING &&
                   tr.state ==
                       (uint32_t)LV_OWNERSHIP_TRANSFER_PENDING_RECEIVER &&
                   tr.from.cell.instance == c1.instance &&
                   tr.to.cell.instance == c2.instance,
               "err=%s recstate=%u trstate=%u", lvmps_err_name(err), rec.state,
               tr.state);
    cw = mk_cw(&e, c1, h1, 401u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "ending_record_is_not_a_write_permission",
               err == LV_E_OWNER_MISMATCH, "err=%s", lvmps_err_name(err));
    memset(&creq, 0, sizeof(creq));
    creq.struct_size = (uint32_t)sizeof(creq);
    (void)m10o_op(&e, &creq.op);
    creq.actor = c2;
    creq.actor_id_hash = h2;
    creq.transfer_id = tr.transfer_id;
    creq.expected_ownership_generation = 1u;
    creq.accept = 1u;
    err = e.ops->transfer_confirm(e.own, &creq, &tr2, &rec, &e.diag);
    m10o_check(&r, "end_transfer_confirm_moves_owner_for_three_way_end",
               err == LV_OK &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                   rec.owner.cell.instance == c2.instance &&
                   rec.ownership_generation == 2u &&
                   rec.pending_transfer_id == 0u,
               "err=%s state=%u", lvmps_err_name(err), rec.state);
    cw = mk_cw(&e, c2, h2, 401u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 2u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "end_transfer_receiver_gains_write", err == LV_OK,
               "err=%s", lvmps_err_name(err));

    /* END POOL: register an active POOL owner by acquiring as it, then hand
     * over an object with an open unknown effect. */
    areq = mk_acq(&e, opool, c3, opool.owner_id_hash, 499u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "pool_owner_active_by_acquire",
               err == LV_OK, "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    areq = mk_acq(&e, o1, c1, h1, 501u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
    err = err == LV_OK ? e.ops->acquire(e.own, &areq, NULL, &e.diag) : err;
    areq2 = mk_add(&e, c1, h1, 501u, 1u,
                   (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                   (uint32_t)LV_OWNERSHIP_OBLIGATION_UNKNOWN_EFFECT, 77u);
    err = err == LV_OK ? e.ops->obligation_add(e.own, &areq2, &ob, &e.diag) : err;
    ereq = mk_end(&e, c1, h1, 501u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                  (uint32_t)LV_OWNERSHIP_END_POOL, 1u, opool);
    err = err == LV_OK ? e.ops->end(e.own, &ereq, &rec, NULL, &e.diag) : err;
    m10o_check(&r, "end_pool_takes_owner_generation_and_keeps_unknown",
               err == LV_OK &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_HELD &&
                   rec.owner.kind == (uint32_t)LV_OWNERSHIP_OWNER_POOL &&
                   rec.owner.owner_id_hash == opool.owner_id_hash &&
                   rec.ownership_generation == 2u &&
                   rec.obligations_open == 0u &&
                   rec.obligations_handed_over == 1u &&
                   rec.unknown_effects == 1u,
               "err=%s dst=%s state=%u kind=%u gen=%llu open=%llu handed=%llu unknown=%llu",
               lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?", rec.state,
               rec.owner.kind,
               (unsigned long long)rec.ownership_generation,
               (unsigned long long)rec.obligations_open,
               (unsigned long long)rec.obligations_handed_over,
               (unsigned long long)rec.unknown_effects);
    cw = mk_cw(&e, c1, h1, 501u, 1u, (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 1u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "end_pool_old_owner_loses_write",
               err == LV_E_OWNER_MISMATCH, "err=%s", lvmps_err_name(err));
    cw = mk_cw(&e, c3, opool.owner_id_hash, 501u, 1u,
               (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 2u);
    err = e.ops->check_write(e.own, &cw, NULL, &e.diag);
    m10o_check(&r, "end_pool_pool_owner_can_write", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    ereq = mk_end(&e, c1, h1, 501u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE,
                  (uint32_t)LV_OWNERSHIP_END_POOL, 1u,
                  m10o_owner_logical("inactive-pool"));
    err = e.ops->end(e.own, &ereq, NULL, NULL, &e.diag);
    m10o_check(&r, "end_pool_inactive_or_non_pool_rejected",
               err == LV_E_OWNER_MISMATCH || err == LV_E_NOT_READY,
               "err=%s", lvmps_err_name(err));
    ereq = mk_end(&e, c1, h1, 501u, 1u,
                  (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, 99u, 1u, opool);
    err = e.ops->end(e.own, &ereq, NULL, NULL, &e.diag);
    m10o_check(&r, "end_unknown_action_args",
               err == LV_E_INTERNAL &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_ARGS),
               "err=%s", lvmps_err_name(err));

    /* ---- queries / filters / stats / args ---- */
    memset(&filter, 0, sizeof(filter));
    filter.struct_size = (uint32_t)sizeof(filter);
    filter.object_id = 100u;
    err = e.ops->list(e.own, &filter, &rec, 2u, &n, &e.diag);
    m10o_check(&r, "list_filter_object_cap_too_small_total",
               err == LV_E_ARENA_FULL && n == 5u,
               "err=%s n=%u", lvmps_err_name(err), n);
    err = e.ops->list(e.own, &filter, &rec, 8u, &n, &e.diag);
    m10o_check(&r, "list_filter_object_full", err == LV_OK && n == 5u,
               "err=%s n=%u", lvmps_err_name(err), n);
    filter.owner = o2;
    filter.dimension = (uint32_t)LV_OWNERSHIP_DIM_EFFECT;
    err = e.ops->list(e.own, &filter, &rec, 8u, &n, &e.diag);
    m10o_check(&r, "list_filter_owner_and_dimension",
               err == LV_OK && n == 1u &&
                   rec.owner.cell.instance == c2.instance &&
                   rec.dimension == (uint32_t)LV_OWNERSHIP_DIM_EFFECT,
               "err=%s n=%u", lvmps_err_name(err), n);
    memset(&tfilter, 0, sizeof(tfilter));
    tfilter.struct_size = (uint32_t)sizeof(tfilter);
    tfilter.object_id = 300u;
    err = e.ops->list_transfers(e.own, &tfilter, &tr2, 8u, &n, &e.diag);
    m10o_check(&r, "list_transfers_filter_object",
               err == LV_OK && n == 1u &&
                   tr2.state == (uint32_t)LV_OWNERSHIP_TRANSFER_CONFIRMED,
               "err=%s n=%u state=%u", lvmps_err_name(err), n, tr2.state);
    tfilter.object_id = 0u;
    tfilter.state = (uint32_t)LV_OWNERSHIP_TRANSFER_CANCELED;
    err = e.ops->list_transfers(e.own, &tfilter, &tr2, 8u, &n, &e.diag);
    m10o_check(&r, "list_transfers_filter_state",
               err == LV_OK && n == 1u &&
                   tr2.object_id == 301u,
               "err=%s n=%u oid=%llu", lvmps_err_name(err), n,
               (unsigned long long)tr2.object_id);
    err = e.ops->get_transfer(e.own, 99999u, &tr2, &e.diag);
    m10o_check(&r, "get_transfer_unknown",
               err == LV_E_STALE_HANDLE &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_UNKNOWN),
               "err=%s", lvmps_err_name(err));
    memset(&st, 0, sizeof(st));
    st.struct_size = (uint32_t)sizeof(st);
    err = e.ops->stats(e.own, &st, &e.diag);
    m10o_check(&r, "stats_consistent",
               err == LV_OK && st.objects >= 8u && st.objects ==
                       st.held + st.transfer_pending + st.ended + st.isolated &&
                   st.transfers_started >= 4u && st.transfers_confirmed >= 3u &&
                   st.transfers_declined >= 1u && st.end_actions >= 3u &&
                   st.rejects > 0u && st.owner_rejects > 0u &&
                   st.stale_rejects > 0u,
               "err=%s objects=%llu held=%llu pending=%llu ended=%llu started=%llu confirmed=%llu declined=%llu end=%llu rejects=%llu ownerR=%llu staleR=%llu",
               lvmps_err_name(err), (unsigned long long)st.objects,
               (unsigned long long)st.held,
               (unsigned long long)st.transfer_pending,
               (unsigned long long)st.ended,
               (unsigned long long)st.transfers_started,
               (unsigned long long)st.transfers_confirmed,
               (unsigned long long)st.transfers_declined,
               (unsigned long long)st.end_actions,
               (unsigned long long)st.rejects,
               (unsigned long long)st.owner_rejects,
               (unsigned long long)st.stale_rejects);
    areq.struct_size = 0u;
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "bad_request_args_internal_args",
               err == LV_E_INTERNAL &&
                   e.diag.reason == LV_REASON_INTERNAL &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_ARGS),
               "err=%s reason=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason));
    err = e.ops->get(e.own, NULL, &rec, &e.diag);
    m10o_check(&r, "get_null_key_args",
               err == LV_E_INTERNAL &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_ARGS),
               "err=%s", lvmps_err_name(err));

    m10o_stop(&e);
    return m10o_finish(&r, "m10_ownership_service_test");
}

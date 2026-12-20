/* M10 WP-10 ownership service type/capacity test.
 *
 * Real type system integration: TypePin verification + declared dimensions,
 * COATTACHED (cannot acquire/derive away from the object's established
 * owner), SEPARABLE derive, NON_TRANSFERABLE (transfer/END TRANSFER/POOL
 * rejected; END RELEASE allowed), missing/unknown/mismatched pin fail closed
 * with ownership.type, unavailable type service fails closed. Also capacity
 * exhaustion on records/obligations/transfers and open config validation.
 */
#include "unit/m10_ownership_test_util.h"

static lv_err fake_verify_not_ready(void *ctx, const lv_type_pin *pin,
                                    lv_type_record *out, lv_diag *diag)
{
    (void)ctx;
    (void)pin;
    (void)out;
    (void)diag;
    return LV_E_NOT_READY;
}

static lv_ownership_acquire_request q_acq(m10o_env *e, lv_ownership_owner owner,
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
    lv_ownership_owner opool;
    uint64_t h1;
    uint64_t h2;
    lv_type_record memrec;
    lv_type_record urec;
    lv_type_pin p_mem;
    lv_type_pin p_user;
    lv_type_pin badpin;
    lv_type_pin zp;
    uint32_t dim_flags[5];
    lv_ownership_record rec;
    lv_ownership_record rec2;
    lv_ownership_acquire_request areq;
    lv_ownership_derive_request dreq;
    lv_ownership_transfer_request treq;
    lv_ownership_end_request ereq;
    lv_ownership_transfer tr;
    lv_type_system_ops fake_types;
    lv_ownership *small = NULL;
    lv_ownership_config scfg;
    lv_ownership_obligation_add_request oadd;
    lv_ownership_obligation ob;

    memset(&r, 0, sizeof(r));
    memset(&zero, 0, sizeof(zero));
    memset(&zp, 0, sizeof(zp));
    err = m10o_start(&e, 1);
    m10o_check(&r, "start_env", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m10o_finish(&r, "m10_ownership_type_test");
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
    err = err == LV_OK ? m10o_open_default(&e) : err;
    m10o_check(&r, "cells_and_service", err == LV_OK, "err=%s detail=%s",
               lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_type_test");
    }
    o1 = m10o_owner_cell(c1);
    o2 = m10o_owner_cell(c2);
    opool = m10o_owner_pool("type-pool");
    h1 = m10o_hash_cell(c1);
    h2 = m10o_hash_cell(c2);

    /* ---- real base type record + pin ---- */
    memset(&memrec, 0, sizeof(memrec));
    memrec.struct_size = (uint32_t)sizeof(memrec);
    err = e.base.ts->get_current_type(e.base.ts->ctx,
                                      (uint64_t)LV_BASE_TYPE_MEMORY, &memrec,
                                      &e.diag);
    m10o_check(&r, "real_base_memory_type_record",
               err == LV_OK && memrec.content_hash != 0u &&
                   (memrec.ownership.dimensions &
                    (uint32_t)LV_OWNERSHIP_DIM_RESOURCE) != 0u &&
                   (memrec.ownership.dimensions &
                    (uint32_t)LV_OWNERSHIP_DIM_DOMAIN) == 0u,
               "err=%s dims=%u", lvmps_err_name(err),
               memrec.ownership.dimensions);
    p_mem = m10o_pin(&memrec);
    areq = q_acq(&e, o1, c1, h1, 100u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, p_mem);
    err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
    m10o_check(&r, "acquire_with_real_pin_declared_dimension",
               err == LV_OK && rec.type_pin.type_id == memrec.type_id &&
                   rec.type_pin.content_hash == memrec.content_hash,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    areq = q_acq(&e, o1, c1, h1, 100u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_DOMAIN, p_mem);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "pin_dimension_not_declared_missing_coverage",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_MISSING_COVERAGE &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_TYPE),
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason),
               e.diag.detail != NULL ? e.diag.detail : "?");
    badpin = p_mem;
    badpin.type_id += UINT64_C(1000000);
    areq = q_acq(&e, o1, c1, h1, 101u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, badpin);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "unknown_pin_fails_closed_type",
               (err == LV_E_OUT_OF_SCOPE || err == LV_E_NOT_READY) &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_TYPE),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    badpin = p_mem;
    badpin.content_hash ^= 0x55u;
    areq = q_acq(&e, o1, c1, h1, 102u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, badpin);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "pin_hash_mismatch_fails_closed_type",
               (err == LV_E_OUT_OF_SCOPE || err == LV_E_NOT_READY) &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_TYPE),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    /* ---- user type with explicit per-dimension flags ---- */
    dim_flags[0] = (uint32_t)LV_OWNERSHIP_DIM_FLAG_SEPARABLE;
    dim_flags[1] = (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED;
    dim_flags[2] = (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE;
    dim_flags[3] = (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE;
    dim_flags[4] = (uint32_t)LV_OWNERSHIP_DIM_FLAG_COATTACHED |
                   (uint32_t)LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE;
    err = m10o_register_type(&e, UINT64_C(0x3001), 0x3101u, "ownpolicy",
                             dim_flags, &urec);
    m10o_check(&r, "register_real_user_type_with_custom_flags", err == LV_OK &&
                   urec.content_hash != 0u,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    p_user = m10o_pin(&urec);
    areq = q_acq(&e, o1, c1, h1, 600u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, p_user);
    err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
    m10o_check(&r, "typed_acquire_separable_resource", err == LV_OK,
               "err=%s", lvmps_err_name(err));
    areq = q_acq(&e, o2, c2, h2, 600u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_EFFECT, p_user);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "coattached_acquire_away_from_default_owner_rejected",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE),
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason),
               e.diag.detail != NULL ? e.diag.detail : "?");
    areq = q_acq(&e, o1, c1, h1, 600u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_EFFECT, p_user);
    err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
    m10o_check(&r, "coattached_acquire_with_default_owner_ok",
               err == LV_OK &&
                   (rec.flags & (uint32_t)LV_OWNERSHIP_FLAG_COATTACHED) != 0u,
               "err=%s flags=%u", lvmps_err_name(err), rec.flags);
    areq = q_acq(&e, o1, c1, h1, 600u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_LIFECYCLE, p_user);
    err = e.ops->acquire(e.own, &areq, &rec2, &e.diag);
    m10o_check(&r, "non_transferable_flag_recorded",
               err == LV_OK &&
                   (rec2.flags &
                    (uint32_t)LV_OWNERSHIP_FLAG_NON_TRANSFERABLE) != 0u,
               "err=%s flags=%u", lvmps_err_name(err), rec2.flags);
    treq.struct_size = (uint32_t)sizeof(treq);
    memset(&treq, 0, sizeof(treq));
    treq.struct_size = (uint32_t)sizeof(treq);
    (void)m10o_op(&e, &treq.op);
    treq.actor = c1;
    treq.actor_id_hash = h1;
    treq.object_id = 600u;
    treq.object_generation = 1u;
    treq.dimension = (uint32_t)LV_OWNERSHIP_DIM_LIFECYCLE;
    treq.expected_ownership_generation = 1u;
    treq.receiver = o2;
    err = e.ops->transfer_begin(e.own, &treq, NULL, &e.diag);
    m10o_check(&r, "non_transferable_transfer_begin_rejected",
               err == LV_E_OUT_OF_SCOPE &&
                   e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE),
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason),
               e.diag.detail != NULL ? e.diag.detail : "?");
    memset(&ereq, 0, sizeof(ereq));
    ereq.struct_size = (uint32_t)sizeof(ereq);
    (void)m10o_op(&e, &ereq.op);
    ereq.actor = c1;
    ereq.actor_id_hash = h1;
    ereq.object_id = 600u;
    ereq.object_generation = 1u;
    ereq.dimension = (uint32_t)LV_OWNERSHIP_DIM_LIFECYCLE;
    ereq.action = (uint32_t)LV_OWNERSHIP_END_TRANSFER;
    ereq.expected_ownership_generation = 1u;
    ereq.target = o2;
    err = e.ops->end(e.own, &ereq, NULL, NULL, &e.diag);
    m10o_check(&r, "non_transferable_end_transfer_rejected",
               err == LV_E_OUT_OF_SCOPE &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE),
               "err=%s", lvmps_err_name(err));
    ereq.action = (uint32_t)LV_OWNERSHIP_END_POOL;
    ereq.target = opool;
    err = e.ops->end(e.own, &ereq, NULL, NULL, &e.diag);
    m10o_check(&r, "non_transferable_end_pool_rejected",
               err == LV_E_OUT_OF_SCOPE &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    ereq.action = (uint32_t)LV_OWNERSHIP_END_RELEASE;
    err = e.ops->end(e.own, &ereq, &rec, NULL, &e.diag);
    m10o_check(&r, "non_transferable_end_release_allowed",
               err == LV_OK &&
                   rec.state == (uint32_t)LV_OWNERSHIP_STATE_ENDED,
               "err=%s", lvmps_err_name(err));

    /* ---- derive under type rules ---- */
    memset(&dreq, 0, sizeof(dreq));
    dreq.struct_size = (uint32_t)sizeof(dreq);
    (void)m10o_op(&e, &dreq.op);
    dreq.actor = c1;
    dreq.actor_id_hash = h1;
    dreq.parent_object_id = 600u;
    dreq.parent_object_generation = 1u;
    dreq.expected_parent_ownership_generation = 1u;
    dreq.child_object_id = 610u;
    dreq.child_object_generation = 1u;
    dreq.dimension = (uint32_t)LV_OWNERSHIP_DIM_EFFECT;
    dreq.child_owner = o2;
    dreq.type_pin = p_user;
    err = e.ops->derive(e.own, &dreq, &rec, &e.diag);
    m10o_check(&r, "coattached_derive_forces_parent_owner",
               err == LV_OK && rec.owner.cell.instance == c1.instance &&
                   (rec.flags & (uint32_t)LV_OWNERSHIP_FLAG_COATTACHED) != 0u,
               "err=%s owner=%llu flags=%u", lvmps_err_name(err),
               (unsigned long long)rec.owner.cell.instance, rec.flags);
    areq = q_acq(&e, o1, c1, h1, 620u, 1u,
                 (uint32_t)LV_OWNERSHIP_DIM_LIFECYCLE, p_user);
    err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
    m10o_check(&r, "typed_acquire_non_transferable_lifecycle_parent",
               err == LV_OK, "err=%s", lvmps_err_name(err));
    dreq.parent_object_id = 620u;
    dreq.parent_object_generation = 1u;
    dreq.expected_parent_ownership_generation = 1u;
    dreq.child_object_id = 611u;
    dreq.dimension = (uint32_t)LV_OWNERSHIP_DIM_LIFECYCLE;
    dreq.child_owner = o2;
    err = e.ops->derive(e.own, &dreq, NULL, &e.diag);
    m10o_check(&r, "non_separable_non_coattached_derive_away_rejected",
               err == LV_E_OUT_OF_SCOPE &&
                   M10O_DETAIL_IS(e.diag,
                                  LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE),
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    dreq.child_owner = o1;
    err = e.ops->derive(e.own, &dreq, &rec, &e.diag);
    m10o_check(&r, "derive_same_owner_allowed_even_if_not_separable",
               err == LV_OK && rec.owner.cell.instance == c1.instance,
               "err=%s", lvmps_err_name(err));
    dreq.parent_object_id = 600u;
    dreq.expected_parent_ownership_generation = 1u;
    dreq.child_object_id = 612u;
    dreq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
    dreq.child_owner = o2;
    err = e.ops->derive(e.own, &dreq, &rec, &e.diag);
    m10o_check(&r, "separable_resource_derive_to_new_owner",
               err == LV_OK && rec.owner.cell.instance == c2.instance,
               "err=%s", lvmps_err_name(err));

    /* ---- type service unavailable / runtime failure fail closed ---- */
    err = e.ops->close(e.own, &e.diag);
    e.own = NULL;
    memset(&fake_types, 0, sizeof(fake_types));
    fake_types.api_version = LVMPS_TYPE_SYSTEM_API_VERSION;
    fake_types.struct_size = (uint32_t)sizeof(fake_types);
    err = m10o_open_ex(&e, 8u, 8u, 8u, NULL, NULL,
                       (uint32_t)LV_AT0_CONTEXT, 0u, &fake_types);
    m10o_check(&r, "open_without_verify_type_pin_fails_closed_type",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_TYPE) &&
                   e.own == NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    fake_types.verify_type_pin = fake_verify_not_ready;
    err = m10o_open_ex(&e, 8u, 8u, 8u, NULL, NULL,
                       (uint32_t)LV_AT0_CONTEXT, 0u, &fake_types);
    m10o_check(&r, "open_with_failing_type_service_ok", err == LV_OK,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");
    if (err == LV_OK) {
        areq = q_acq(&e, o1, c1, h1, 700u, 1u,
                     (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, p_mem);
        err = e.ops->acquire(e.own, &areq, NULL, &e.diag);
        m10o_check(&r, "runtime_type_unavailable_fails_closed",
                   err == LV_E_NOT_READY &&
                       M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_TYPE),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "?");
        areq = q_acq(&e, o1, c1, h1, 701u, 1u,
                     (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
        err = e.ops->acquire(e.own, &areq, &rec, &e.diag);
        m10o_check(&r, "zero_pin_does_not_consult_unavailable_type_service",
                   err == LV_OK, "err=%s", lvmps_err_name(err));
        (void)e.ops->close(e.own, &e.diag);
        e.own = NULL;
    }
    err = m10o_open_default(&e);
    m10o_check(&r, "reopen_default_service", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err != LV_OK) {
        m10o_stop(&e);
        return m10o_finish(&r, "m10_ownership_type_test");
    }

    /* ---- capacity exhaustion ---- */
    (void)e.ops->close(e.own, &e.diag);
    e.own = NULL;
    memset(&scfg, 0, sizeof(scfg));
    scfg.struct_size = (uint32_t)sizeof(scfg);
    scfg.arena = e.base.arena;
    scfg.cells = e.base.cells;
    scfg.gate = e.base.gate;
    scfg.faults = e.base.faults;
    scfg.types = e.base.ts;
    scfg.max_objects = 4u;
    scfg.max_obligations = 2u;
    scfg.max_transfers = 1u;
    scfg.clock = m10o_clock;
    err = e.ops->open(e.ops->ctx, &scfg, &small, &e.diag);
    m10o_check(&r, "open_small_capacity_service", err == LV_OK && small != NULL,
               "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        uint32_t i;
        for (i = 0u; i < 4u; ++i) {
            areq = q_acq(&e, o1, c1, h1, 800u + i, 1u,
                         (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
            err = e.ops->acquire(small, &areq, &rec, &e.diag);
            if (err != LV_OK) {
                break;
            }
        }
        m10o_check(&r, "four_records_fill_capacity", i == 4u && err == LV_OK,
                   "i=%u err=%s", i, lvmps_err_name(err));
        areq = q_acq(&e, o1, c1, h1, 804u, 1u,
                     (uint32_t)LV_OWNERSHIP_DIM_RESOURCE, zp);
        err = e.ops->acquire(small, &areq, NULL, &e.diag);
        m10o_check(&r, "record_capacity_exhausted_named",
                   err == LV_E_POOL_FULL &&
                       e.diag.reason == LV_REASON_CAPACITY &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_CAPACITY),
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason),
                   e.diag.detail != NULL ? e.diag.detail : "?");
        memset(&oadd, 0, sizeof(oadd));
        oadd.struct_size = (uint32_t)sizeof(oadd);
        (void)m10o_op(&e, &oadd.op);
        oadd.actor = c1;
        oadd.actor_id_hash = h1;
        oadd.object_id = 800u;
        oadd.object_generation = 1u;
        oadd.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        oadd.kind = (uint32_t)LV_OWNERSHIP_OBLIGATION_OTHER;
        err = e.ops->obligation_add(small, &oadd, &ob, &e.diag);
        oadd.ref = 1u;
        if (err == LV_OK) {
            err = e.ops->obligation_add(small, &oadd, &ob, &e.diag);
        }
        m10o_check(&r, "two_obligations_fill_capacity", err == LV_OK,
                   "err=%s", lvmps_err_name(err));
        oadd.ref = 2u;
        err = e.ops->obligation_add(small, &oadd, NULL, &e.diag);
        m10o_check(&r, "obligation_capacity_exhausted_named",
                   err == LV_E_POOL_FULL &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_CAPACITY),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "?");
        memset(&treq, 0, sizeof(treq));
        treq.struct_size = (uint32_t)sizeof(treq);
        (void)m10o_op(&e, &treq.op);
        treq.actor = c1;
        treq.actor_id_hash = h1;
        treq.object_id = 801u;
        treq.object_generation = 1u;
        treq.dimension = (uint32_t)LV_OWNERSHIP_DIM_RESOURCE;
        treq.expected_ownership_generation = 1u;
        treq.receiver = o2;
        err = e.ops->transfer_begin(small, &treq, &tr, &e.diag);
        if (err == LV_OK) {
            treq.object_id = 802u;
            err = e.ops->transfer_begin(small, &treq, NULL, &e.diag);
        }
        m10o_check(&r, "transfer_capacity_exhausted_named",
                   err == LV_E_POOL_FULL &&
                       M10O_DETAIL_IS(e.diag,
                                      LVMPS_OWNERSHIP_DETAIL_CAPACITY),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail != NULL ? e.diag.detail : "?");
        (void)e.ops->close(small, &e.diag);
    }

    /* ---- open config validation (bad args / store rules) ---- */
    err = e.ops->open(e.ops->ctx, NULL, &e.own, &e.diag);
    m10o_check(&r, "open_null_config_args",
               err == LV_E_INTERNAL &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_ARGS),
               "err=%s", lvmps_err_name(err));
    err = m10o_open_ex(&e, 4u, 4u, 4u, NULL, NULL,
                       (uint32_t)LV_AT1_ATOMIC_REPLACE, 0u, NULL);
    m10o_check(&r, "open_store_missing_with_durability_required_fails",
               err == LV_E_NOT_READY &&
                   M10O_DETAIL_IS(e.diag, LVMPS_OWNERSHIP_DETAIL_STORE) &&
                   e.own == NULL,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail != NULL ? e.diag.detail : "?");

    m10o_stop(&e);
    return m10o_finish(&r, "m10_ownership_type_test");
}

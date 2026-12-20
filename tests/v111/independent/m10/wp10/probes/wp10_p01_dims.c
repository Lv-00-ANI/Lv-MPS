/* M10 WP-10 P01: five-dimension single-owner records, acquire/derive,
 * type-derived COATTACHED/NON_TRANSFERABLE rules, check_write, queries,
 * capacity, failure mapping, fault facts, out=NULL optionality.
 * Independent oracle: include/lvmps/kernel/ownership.h (frozen C5) + D13
 * 8.1/8.2/19.2. No implementation tests/tables reused. */
#define _POSIX_C_SOURCE 200809L
#include "wp10_helpers.h"
#include <lvmps/kernel/ownership.h>
#include <stdlib.h>
#include <string.h>

static m10_ctx g;

static void dim_surface(void)
{
    m10_check(&g, "abi.api_version", LVMPS_OWNERSHIP_API_VERSION == 1u, "v=%u", LVMPS_OWNERSHIP_API_VERSION);
    m10_check(&g, "abi.symbol", strcmp(LVMPS_OWNERSHIP_OPS_SYMBOL, "lvmps_ownership_ops_v1") == 0, "sym=%s", LVMPS_OWNERSHIP_OPS_SYMBOL);
    m10_check(&g, "abi.detail_tokens", strcmp(LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER, "ownership.dual_owner") == 0 &&
              strcmp(LVMPS_OWNERSHIP_DETAIL_STALE, "ownership.stale") == 0 &&
              strcmp(LVMPS_OWNERSHIP_DETAIL_OBLIGATIONS, "ownership.obligations") == 0 &&
              strcmp(LVMPS_OWNERSHIP_DETAIL_UNKNOWN_EFFECT, "ownership.unknown_effect") == 0 &&
              strcmp(LVMPS_OWNERSHIP_DETAIL_TYPE, "ownership.type") == 0 &&
              strcmp(LVMPS_OWNERSHIP_DETAIL_STORE, "ownership.store") == 0, "tokens");
    m10_check(&g, "abi.dimension_bits", LV_OWNERSHIP_DIM_RESOURCE == 1u && LV_OWNERSHIP_DIM_EFFECT == 2u &&
              LV_OWNERSHIP_DIM_LIFECYCLE == 4u && LV_OWNERSHIP_DIM_DEFINITION == 8u &&
              LV_OWNERSHIP_DIM_DOMAIN == 16u && LV_OWNERSHIP_DIM_MASK == 0x1Fu, "mask=0x%x", LV_OWNERSHIP_DIM_MASK);
    m10_check(&g, "abi.end_actions_three", LV_OWNERSHIP_END_RELEASE == 1u &&
              LV_OWNERSHIP_END_TRANSFER == 2u && LV_OWNERSHIP_END_POOL == 3u, "3 actions");
}

static void five_dims_and_single_owner(wp10_env *e)
{
    lv_diag d; lv_op_id op; lv_err rc;
    lv_ownership_record r[5], q;
    lv_ownership_owner o[5];
    lv_cell_id ghost;
    uint32_t dims[5] = { LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_DIM_EFFECT,
                         LV_OWNERSHIP_DIM_LIFECYCLE, LV_OWNERSHIP_DIM_DEFINITION,
                         LV_OWNERSHIP_DIM_DOMAIN };
    uint64_t ids[5]; int i, ok = 1;
    lv_type_pin zero_pin; memset(&zero_pin, 0, sizeof(zero_pin));
    lv_ownership_owner o_resource = wp10_owner_cell(e->c1);
    lv_ownership_owner o_other = wp10_owner_cell(e->c2);
    lv_ownership_owner o_effect = wp10_owner_cell(e->c2);
    lv_ownership_owner o_life = wp10_owner_cell(e->c3);
    lv_ownership_owner o_def = wp10_owner_logical("definition-authority");
    lv_ownership_owner o_dom = wp10_owner_logical("domain-governance");
    o[0]=o_resource; o[1]=o_effect; o[2]=o_life; o[3]=o_def; o[4]=o_dom;
    for (i = 0; i < 5; i++) {
        memset(&r[i], 0, sizeof(r[i])); r[i].struct_size = (uint32_t)sizeof(r[i]);
        memset(&d, 0, sizeof(d));
        rc = wp10_op(e, &op);
        if (rc != LV_OK) { m10_check(&g, "op.id", 0, "gate op id rc=%d", (int)rc); return; }
        {
            lv_cell_id actor = i == 0 ? e->c1 : (i == 1 ? e->c2 : (i == 2 ? e->c3 : e->c1));
            uint64_t ahash = (i == 3 || i == 4) ? o[i].owner_id_hash : wp10_hash_cell(actor);
            lv_ownership_acquire_request ar = wp10_acq(op, actor, ahash,
                1001u, 7u, dims[i], o[i], zero_pin);
            rc = e->ops->acquire(e->own, &ar, &r[i], &d);
        }
        ok = ok && rc == LV_OK;
        if (rc != LV_OK) {
            char ds[192]; wp10_diag_str(&d, ds, sizeof(ds));
            m10_check(&g, "five.acquire_dim", 0, "dim=%u rc=%d %s", dims[i], (int)rc, ds);
        }
    }
    m10_check(&g, "five.five_distinct_dim_owners", ok && !wp10_owner_eq(&o[0], &o[1]) &&
              !wp10_owner_eq(&o[0], &o[2]) && !wp10_owner_eq(&o[3], &o[4]), "five owners");
    ok = 1;
    for (i = 0; i < 5; i++) {
        if (r[i].record_id == 0u || r[i].ownership_generation != 1u || r[i].record_generation != 1u ||
            r[i].state != (uint32_t)LV_OWNERSHIP_STATE_HELD ||
            r[i].object_id != 1001u || r[i].object_generation != 7u ||
            r[i].dimension != dims[i] || r[i].owner.kind != o[i].kind ||
            r[i].owner.owner_id_hash != o[i].owner_id_hash || !wp10_owner_eq(&r[i].owner, &o[i]) ||
            r[i].struct_size != (uint32_t)sizeof(r[i])) ok = 0;
        ids[i] = r[i].record_id;
    }
    m10_check(&g, "five.record_shape_halo", ok, "id0=%llu id4=%llu", (unsigned long long)ids[0], (unsigned long long)ids[4]);
    m10_check(&g, "five.record_ids_unique_nonzero", ids[0] && ids[1] != ids[0] && ids[2] != ids[1] &&
              ids[3] != ids[2] && ids[4] != ids[3] && ids[0] != ids[4], "ids");
    {
        lv_ownership_filter f; lv_ownership_record arr[8]; uint32_t cnt = 0; uint32_t seen = 0;
        memset(&f, 0, sizeof(f)); f.struct_size = (uint32_t)sizeof(f); f.object_id = 1001u;
        memset(arr, 0, sizeof(arr)); memset(&d, 0, sizeof(d));
        rc = e->ops->list(e->own, &f, arr, 8u, &cnt, &d);
        for (i = 0; i < (int)cnt && i < 8; i++) seen |= arr[i].dimension;
        m10_check(&g, "five.list_returns_exactly_five_dims", rc == LV_OK && cnt == 5u && seen == 0x1Fu,
                  "rc=%d cnt=%u seen=0x%x", (int)rc, cnt, seen);
        for (i = 1; i < (int)cnt && i < 8; i++) if (arr[i].record_id <= arr[i-1].record_id) ok = 0;
        m10_check(&g, "five.list_sorted_ascending_id", ok, "sorted");
        memset(arr, 0, sizeof(arr)); cnt = 0; memset(&d, 0, sizeof(d));
        rc = e->ops->list(e->own, &f, arr, 1u, &cnt, &d);
        m10_check(&g, "five.list_short_cap_fail_named", rc == LV_E_ARENA_FULL && cnt == 5u &&
                  wp10_diag_is(&d, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_OWNERSHIP_DETAIL_CAPACITY),
                  "rc=%d cnt=%u detail=%s", (int)rc, cnt, d.detail ? d.detail : "NULL");
        cnt = 0; memset(&d, 0, sizeof(d));
        rc = e->ops->list(e->own, &f, NULL, 0u, &cnt, &d);
        m10_check(&g, "five.list_cap0_total_only", rc == LV_E_ARENA_FULL && cnt == 5u, "rc=%d cnt=%u", (int)rc, cnt);
    }
    {
        lv_ownership_stats st; memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        memset(&d, 0, sizeof(d)); rc = e->ops->stats(e->own, &st, &d);
        m10_check(&g, "five.stats_reflect_five_held_records", rc == LV_OK && st.objects == 5u && st.held == 5u &&
                  st.transfer_pending == 0u && st.ended == 0u && st.unknown_effects == 0u,
                  "objects=%llu held=%llu rejects=%llu", (unsigned long long)st.objects,
                  (unsigned long long)st.held, (unsigned long long)st.rejects);
    }
    /* second acquire of the same key: even the same owner is dual-owner */
    for (i = 0; i < 2; i++) {
        lv_op_id op2; wp10_op(e, &op2); memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
        {
            lv_ownership_acquire_request ar = wp10_acq(op2, i == 0 ? e->c2 : e->c1,
                i == 0 ? wp10_hash_cell(e->c2) : wp10_hash_cell(e->c1),
                1001u, 7u, LV_OWNERSHIP_DIM_RESOURCE, o_other, zero_pin);
            rc = e->ops->acquire(e->own, &ar, &q, &d);
        }
        m10_check(&g, i == 0 ? "single.dual_owner_other_actor" : "single.dual_owner_same_actor",
                  rc == LV_E_OWNER_MISMATCH && wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
                      LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER), "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    }
    memset(&q, 0, sizeof(q)); memset(&d, 0, sizeof(d));
    { lv_ownership_key k = wp10_key(1001u, 7u, LV_OWNERSHIP_DIM_RESOURCE); rc = e->ops->get(e->own, &k, &q, &d); }
    m10_check(&g, "single.rejected_acquire_no_mutation", rc == LV_OK && q.owner.owner_id_hash == o_resource.owner_id_hash &&
              q.record_id == ids[0] && q.record_generation == 1u && q.ownership_generation == 1u,
              "ownerhash=%llu recgen=%llu", (unsigned long long)q.owner.owner_id_hash, (unsigned long long)q.record_generation);
    /* generation is part of the key: a new object generation can be owned separately */
    {
        lv_op_id op2; wp10_op(e, &op2); memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
        lv_ownership_acquire_request ar = wp10_acq(op2, e->c2, wp10_hash_cell(e->c2),
            1001u, 8u, LV_OWNERSHIP_DIM_RESOURCE, o_other, zero_pin);
        rc = e->ops->acquire(e->own, &ar, &q, &d);
        m10_check(&g, "five.new_object_generation_is_new_key", rc == LV_OK && q.object_generation == 8u &&
                  wp10_owner_eq(&q.owner, &o_other) && q.ownership_generation == 1u,
                  "rc=%d gen=%llu", (int)rc, (unsigned long long)q.object_generation);
    }
    /* unknown object / key mapping */
    memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
    { lv_ownership_key k = wp10_key(999999u, 1u, LV_OWNERSHIP_DIM_RESOURCE); rc = e->ops->get(e->own, &k, &q, &d); }
    m10_check(&g, "unknown.get", rc == LV_E_STALE_HANDLE && wp10_diag_is(&d, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
              LVMPS_OWNERSHIP_DETAIL_UNKNOWN), "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d));
    { lv_ownership_obligation oo[2]; uint32_t cnt=0; lv_ownership_key k = wp10_key(999999u, 1u, LV_OWNERSHIP_DIM_RESOURCE);
      rc = e->ops->list_obligations(e->own, &k, oo, 2u, &cnt, &d); }
    m10_check(&g, "unknown.list_obligations", rc == LV_E_STALE_HANDLE && d.detail && strcmp(d.detail, "ownership.unknown") == 0,
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d)); { lv_ownership_transfer tq; memset(&tq, 0, sizeof(tq));
    rc = e->ops->get_transfer(e->own, 424242u, &tq, &d); }
    m10_check(&g, "unknown.get_transfer", rc == LV_E_STALE_HANDLE && d.reason == LV_REASON_HANDLE_STALE &&
              d.detail && strcmp(d.detail, "ownership.unknown") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    /* bad args mapping: multi-bit dim, zero object, bad struct_size, unknown actor cell */
    {
        lv_op_id op2; wp10_op(e, &op2); memset(&d, 0, sizeof(d));
        lv_ownership_acquire_request ar = wp10_acq(op2, e->c1, wp10_hash_cell(e->c1), 1001u, 9u,
            LV_OWNERSHIP_DIM_RESOURCE | LV_OWNERSHIP_DIM_EFFECT, o_resource, zero_pin);
        rc = e->ops->acquire(e->own, &ar, NULL, &d);
        m10_check(&g, "args.multi_bit_dim", rc == LV_E_INTERNAL && wp10_diag_is(&d, LV_E_INTERNAL, LV_REASON_INTERNAL,
                  LVMPS_OWNERSHIP_DETAIL_ARGS), "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        memset(&d, 0, sizeof(d));
        ar = wp10_acq(op2, e->c1, wp10_hash_cell(e->c1), 0u, 9u, LV_OWNERSHIP_DIM_RESOURCE, o_resource, zero_pin);
        rc = e->ops->acquire(e->own, &ar, NULL, &d);
        m10_check(&g, "args.zero_object", rc == LV_E_INTERNAL && d.reason == LV_REASON_INTERNAL &&
                  d.detail && strcmp(d.detail, "ownership.args") == 0, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        ar = wp10_acq(op2, e->c1, wp10_hash_cell(e->c1), 1001u, 9u, LV_OWNERSHIP_DIM_RESOURCE, o_resource, zero_pin);
        ar.struct_size = (uint32_t)sizeof(ar) - 4u;
        rc = e->ops->acquire(e->own, &ar, NULL, &d);
        m10_check(&g, "args.struct_size", rc == LV_E_INTERNAL && d.reason == LV_REASON_INTERNAL &&
                  d.detail && strcmp(d.detail, "ownership.args") == 0, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        ar = wp10_acq(op2, e->c1, wp10_hash_cell(e->c1), 1001u, 9u, LV_OWNERSHIP_DIM_RESOURCE, o_resource, zero_pin);
        ar.flags = 1u;
        rc = e->ops->acquire(e->own, &ar, NULL, &d);
        m10_check(&g, "args.nonzero_flags", rc == LV_E_INTERNAL && d.detail && strcmp(d.detail, "ownership.args") == 0, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        memset(&ghost, 0, sizeof(ghost)); ghost.realm = M10_FX_REALM; ghost.instance = 999999u; ghost.generation = 1u;
        ar = wp10_acq(op2, ghost, 0x12345u, 1001u, 9u, LV_OWNERSHIP_DIM_RESOURCE, o_resource, zero_pin);
        rc = e->ops->acquire(e->own, &ar, NULL, &d);
        m10_check(&g, "args.unknown_actor_cell_fail_closed", rc != LV_OK, "rc=%d", (int)rc);
    }
    /* cross-dimension right is not implied */
    {
        lv_op_id op2; wp10_op(e, &op2); memset(&d, 0, sizeof(d));
        lv_ownership_write_check wc = wp10_wcheck(op2, e->c1, wp10_hash_cell(e->c1), 1001u, 7u,
            LV_OWNERSHIP_DIM_EFFECT, 1u);
        rc = e->ops->check_write(e->own, &wc, NULL, &d);
        m10_check(&g, "five.resource_owner_has_no_effect_right", rc == LV_E_OWNER_MISMATCH &&
                  wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    }
    /* check_write mapping */
    {
        lv_op_id op2; lv_ownership_record out;
        wp10_op(e, &op2); memset(&d, 0, sizeof(d)); memset(&out, 0, sizeof(out));
        lv_ownership_write_check wc = wp10_wcheck(op2, e->c1, wp10_hash_cell(e->c1), 1001u, 7u,
            LV_OWNERSHIP_DIM_RESOURCE, 1u);
        rc = e->ops->check_write(e->own, &wc, &out, &d);
        m10_check(&g, "write.owner_current_gen_ok", rc == LV_OK && out.state == LV_OWNERSHIP_STATE_HELD &&
                  wp10_owner_eq(&out.owner, &o_resource), "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        wc = wp10_wcheck(op2, e->c1, wp10_hash_cell(e->c1), 1001u, 7u, LV_OWNERSHIP_DIM_RESOURCE, 1u);
        wc.ownership_generation = 2u;
        rc = e->ops->check_write(e->own, &wc, NULL, &d);
        m10_check(&g, "write.stale_generation_named", rc == LV_E_CONSTRAINT_CHANGED &&
                  wp10_diag_is(&d, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_OWNERSHIP_DETAIL_STALE),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        memset(&d, 0, sizeof(d));
        wc = wp10_wcheck(op2, e->c2, wp10_hash_cell(e->c2), 1001u, 7u, LV_OWNERSHIP_DIM_RESOURCE, 1u);
        rc = e->ops->check_write(e->own, &wc, NULL, &d);
        m10_check(&g, "write.non_owner_named", rc == LV_E_OWNER_MISMATCH &&
                  wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        memset(&d, 0, sizeof(d));
        wc = wp10_wcheck(op2, e->c1, wp10_hash_cell(e->c1), 1001u, 7u, LV_OWNERSHIP_DIM_RESOURCE, 0u);
        rc = e->ops->check_write(e->own, &wc, NULL, &d);
        m10_check(&g, "write.zero_generation_args", rc == LV_E_INTERNAL && d.detail &&
                  strcmp(d.detail, "ownership.args") == 0, "rc=%d", (int)rc);
    }
    /* out=NULL optionality across write operations */
    {
        lv_op_id op2; lv_ownership_record outr; lv_ownership_transfer tr;
        wp10_op(e, &op2); memset(&d, 0, sizeof(d));
        lv_ownership_acquire_request ar = wp10_acq(op2, e->c1, wp10_hash_cell(e->c1), 4001u, 1u,
            LV_OWNERSHIP_DIM_DOMAIN, o_dom, zero_pin);
        ar.actor_id_hash = o_dom.owner_id_hash;
        rc = e->ops->acquire(e->own, &ar, NULL, &d);
        m10_check(&g, "out.null_acquire_ok", rc == LV_OK, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        lv_ownership_transfer_request tq = wp10_tbegin(op2, e->c1, o_dom.owner_id_hash, 4001u, 1u,
            LV_OWNERSHIP_DIM_DOMAIN, 1u, o_other);
        rc = e->ops->transfer_begin(e->own, &tq, NULL, &d);
        m10_check(&g, "out.null_transfer_begin_ok", rc == LV_OK, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        memset(&tr, 0, sizeof(tr)); memset(&d, 0, sizeof(d));
        lv_ownership_transfer_filter tf; memset(&tf, 0, sizeof(tf)); tf.struct_size = (uint32_t)sizeof(tf);
        tf.object_id = 4001u; { uint32_t cnt = 0; rc = e->ops->list_transfers(e->own, &tf, &tr, 1u, &cnt, &d); }
        uint64_t tid = tr.transfer_id;
        memset(&d, 0, sizeof(d));
        lv_ownership_transfer_confirm_request cq = wp10_tconfirm(op2, e->c2, wp10_hash_cell(e->c2),
            tid, 1u, 1u, NULL, 0u);
        rc = e->ops->transfer_confirm(e->own, &cq, NULL, NULL, &d);
        m10_check(&g, "out.null_confirm_ok", rc == LV_OK, "rc=%d tid=%llu detail=%s", (int)rc,
                  (unsigned long long)tid, d.detail ? d.detail : "NULL");
        memset(&outr, 0, sizeof(outr)); memset(&d, 0, sizeof(d));
        lv_ownership_key k = wp10_key(4001u, 1u, LV_OWNERSHIP_DIM_DOMAIN);
        rc = e->ops->get(e->own, &k, &outr, &d);
        m10_check(&g, "out.null_confirm_changed_owner_gen2", rc == LV_OK && outr.ownership_generation == 2u &&
                  wp10_owner_eq(&outr.owner, &o_other), "gen=%llu", (unsigned long long)outr.ownership_generation);
    }
    /* fault fact generated by the rejection */
    {
        uint32_t before = 0, after = 0; lv_fault_record fr; lv_op_id op2;
        (void)lvmps_fault_count(e->fx.faults, &before);
        wp10_op(e, &op2); memset(&d, 0, sizeof(d));
        lv_ownership_acquire_request ar = wp10_acq(op2, e->c2, wp10_hash_cell(e->c2), 1001u, 7u,
            LV_OWNERSHIP_DIM_RESOURCE, o_other, zero_pin);
        rc = e->ops->acquire(e->own, &ar, NULL, &d);
        (void)lvmps_fault_count(e->fx.faults, &after);
        memset(&fr, 0, sizeof(fr));
        if (after > before) (void)lvmps_fault_get(e->fx.faults, after - 1u, &fr);
        m10_check(&g, "fault.rejection_emits_blocked_fact", rc == LV_E_OWNER_MISMATCH && after == before + 1u &&
                  fr.subject.realm == e->c2.realm && fr.subject.instance == e->c2.instance &&
                  fr.phase == (uint32_t)LV_FAULT_PHASE_BLOCKED &&
                  fr.reason == (uint32_t)LV_REASON_OWNER_MISMATCH &&
                  fr.default_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK &&
                  fr.actual_disposition == (uint32_t)LV_FAULT_DISPOSITION_BLOCK &&
                  fr.op.sequence == op2.sequence, "before=%u after=%u phase=%u reason=%u", before, after,
                  fr.phase, fr.reason);
    }
}

static void derive_and_type(wp10_env *e)
{
    lv_diag d; lv_op_id op; lv_err rc; lv_ownership_record r, c, q;
    lv_type_pin zero_pin, mempin, pathpin; lv_type_record memrec, pathrec;
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2), c3 = wp10_owner_cell(e->c3);
    memset(&zero_pin, 0, sizeof(zero_pin));
    wp10_op(e, &op); memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 2001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, zero_pin);
      rc = e->ops->acquire(e->own, &ar, &r, &d); }
    m10_check(&g, "derive.parent_acquire", rc == LV_OK, "rc=%d", (int)rc);
    memset(&d, 0, sizeof(d)); memset(&c, 0, sizeof(c));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c1, wp10_hash_cell(e->c1), 2001u, 1u, 1u,
          2002u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c2, zero_pin);
      rc = e->ops->derive(e->own, &dr, &c, &d); }
    m10_check(&g, "derive.child_owned_gen1", rc == LV_OK && c.record_id != 0u && c.record_id != r.record_id &&
              wp10_owner_eq(&c.owner, &c2) && c.ownership_generation == 1u && c.record_generation == 1u &&
              c.object_id == 2002u && c.object_generation == 1u, "rc=%d ownerhash=%llu gen=%llu", (int)rc,
              (unsigned long long)c.owner.owner_id_hash, (unsigned long long)c.ownership_generation);
    memset(&d, 0, sizeof(d));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c1, wp10_hash_cell(e->c1), 2001u, 1u, 1u,
          2003u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c2, zero_pin);
      dr.expected_parent_ownership_generation = 2u;
      rc = e->ops->derive(e->own, &dr, &q, &d); }
    m10_check(&g, "derive.stale_parent_generation", rc == LV_E_CONSTRAINT_CHANGED &&
              wp10_diag_is(&d, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_OWNERSHIP_DETAIL_STALE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c2, wp10_hash_cell(e->c2), 2001u, 1u, 1u,
          2003u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c2, zero_pin);
      rc = e->ops->derive(e->own, &dr, &q, &d); }
    m10_check(&g, "derive.non_parent_owner_rejected", rc == LV_E_OWNER_MISMATCH &&
              wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_NOT_OWNER),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c1, wp10_hash_cell(e->c1), 2001u, 1u, 1u,
          2002u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c2, zero_pin);
      rc = e->ops->derive(e->own, &dr, &q, &d); }
    m10_check(&g, "derive.existing_child_dual_owner", rc == LV_E_OWNER_MISMATCH &&
              wp10_diag_is(&d, LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH, LVMPS_OWNERSHIP_DETAIL_DUAL_OWNER),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c1, wp10_hash_cell(e->c1), 99999u, 1u, 1u,
          2004u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c2, zero_pin);
      rc = e->ops->derive(e->own, &dr, &q, &d); }
    m10_check(&g, "derive.unknown_parent", rc == LV_E_STALE_HANDLE && d.detail &&
              strcmp(d.detail, "ownership.unknown") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");

    /* real type-derived declarations from the bootstrapped type system (base.memory) */
    rc = wp10_base_pin(e, 0x1001u, &mempin, &memrec);
    m10_check(&g, "type.base_memory_pin_resolved", rc == LV_OK && mempin.type_id == 0x1001u &&
              mempin.content_hash != 0u && mempin.type_version != 0u &&
              (memrec.ownership.dimensions & LV_OWNERSHIP_DIM_RESOURCE) != 0u &&
              (memrec.ownership.dimensions & LV_OWNERSHIP_DIM_LIFECYCLE) != 0u &&
              (memrec.ownership.dimensions & LV_OWNERSHIP_DIM_EFFECT) == 0u, "rc=%d dims=0x%x", (int)rc,
              memrec.ownership.dimensions);
    if (rc != LV_OK) return;
    memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3001u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, mempin);
      rc = e->ops->acquire(e->own, &ar, &r, &d); }
    m10_check(&g, "type.memory_resource_acquire_with_pin", rc == LV_OK && r.type_pin.type_id == 0x1001u &&
              r.type_pin.content_hash == mempin.content_hash &&
              (r.flags & LV_OWNERSHIP_FLAG_COATTACHED) == 0u &&
              (r.flags & LV_OWNERSHIP_FLAG_NON_TRANSFERABLE) == 0u, "rc=%d flags=0x%x", (int)rc, r.flags);
    memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c2, wp10_hash_cell(e->c2), 3001u, 1u,
          LV_OWNERSHIP_DIM_LIFECYCLE, c2, mempin);
      rc = e->ops->acquire(e->own, &ar, &q, &d); }
    m10_check(&g, "type.coattached_lifecycle_other_owner_rejected", rc == LV_E_OUT_OF_SCOPE &&
              wp10_diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    { lv_ownership_key k = wp10_key(3001u, 1u, LV_OWNERSHIP_DIM_LIFECYCLE); memset(&q, 0, sizeof(q));
      rc = e->ops->get(e->own, &k, &q, &d); }
    m10_check(&g, "type.coattached_reject_no_record", rc == LV_E_STALE_HANDLE, "get rc=%d", (int)rc);
    memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3001u, 1u,
          LV_OWNERSHIP_DIM_LIFECYCLE, c1, mempin);
      rc = e->ops->acquire(e->own, &ar, &q, &d); }
    m10_check(&g, "type.coattached_lifecycle_same_owner_ok_flag", rc == LV_OK &&
              (q.flags & LV_OWNERSHIP_FLAG_COATTACHED) != 0u && wp10_owner_eq(&q.owner, &c1),
              "rc=%d flags=0x%x", (int)rc, q.flags);
    memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3001u, 1u,
          LV_OWNERSHIP_DIM_EFFECT, c1, mempin);
      rc = e->ops->acquire(e->own, &ar, &q, &d); }
    m10_check(&g, "type.undeclared_dimension_rejected", rc == LV_E_OUT_OF_SCOPE &&
              wp10_diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, LVMPS_OWNERSHIP_DETAIL_TYPE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
    { lv_type_pin badpin = mempin; badpin.content_hash ^= 1u;
      lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3002u, 1u,
          LV_OWNERSHIP_DIM_RESOURCE, c1, badpin);
      rc = e->ops->acquire(e->own, &ar, &q, &d); }
    m10_check(&g, "type.tampered_pin_fail_closed", rc == LV_E_OUT_OF_SCOPE &&
              wp10_diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, LVMPS_OWNERSHIP_DETAIL_TYPE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    /* derive inherits the parent pin; SEPARABLE resource may move to a different child owner */
    memset(&d, 0, sizeof(d)); memset(&c, 0, sizeof(c));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c1, wp10_hash_cell(e->c1), 3001u, 1u, 1u,
          3005u, 1u, LV_OWNERSHIP_DIM_RESOURCE, c2, zero_pin);
      rc = e->ops->derive(e->own, &dr, &c, &d); }
    m10_check(&g, "type.separable_derive_other_owner_inherits_pin", rc == LV_OK &&
              wp10_owner_eq(&c.owner, &c2) && c.type_pin.type_id == 0x1001u &&
              c.type_pin.content_hash == mempin.content_hash &&
              (c.flags & LV_OWNERSHIP_FLAG_COATTACHED) == 0u, "rc=%d ownerhash=%llu pin=%llu flags=0x%x",
              (int)rc, (unsigned long long)c.owner.owner_id_hash, (unsigned long long)c.type_pin.type_id, c.flags);
    memset(&d, 0, sizeof(d)); memset(&c, 0, sizeof(c));
    { lv_ownership_derive_request dr = wp10_derive(op, e->c1, wp10_hash_cell(e->c1), 3001u, 1u, 1u,
          3006u, 1u, LV_OWNERSHIP_DIM_LIFECYCLE, c2, zero_pin);
      rc = e->ops->derive(e->own, &dr, &c, &d); }
    m10_check(&g, "type.coattached_derive_forces_parent_owner", rc == LV_OK &&
              wp10_owner_eq(&c.owner, &c1) && (c.flags & LV_OWNERSHIP_FLAG_COATTACHED) != 0u,
              "rc=%d owner_is_c1=%d flags=0x%x", (int)rc, wp10_owner_eq(&c.owner, &c1), c.flags);
    /* base.path: DEFINITION is NON_TRANSFERABLE; RELEASE remains possible */
    rc = wp10_base_pin(e, 0x1004u, &pathpin, &pathrec);
    m10_check(&g, "type.base_path_pin_resolved", rc == LV_OK && pathpin.type_id == 0x1004u &&
              (pathrec.ownership.dimensions & LV_OWNERSHIP_DIM_DEFINITION) != 0u, "rc=%d", (int)rc);
    memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
    { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3003u, 1u,
          LV_OWNERSHIP_DIM_DEFINITION, c1, pathpin);
      rc = e->ops->acquire(e->own, &ar, &r, &d); }
    m10_check(&g, "type.non_transferable_acquire_flag", rc == LV_OK &&
              (r.flags & LV_OWNERSHIP_FLAG_NON_TRANSFERABLE) != 0u, "rc=%d flags=0x%x", (int)rc, r.flags);
    memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
    { lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 3003u, 1u,
          LV_OWNERSHIP_DIM_DEFINITION, 1u, c2);
      rc = e->ops->transfer_begin(e->own, &tq, NULL, &d); }
    m10_check(&g, "type.non_transferable_begin_rejected", rc == LV_E_OUT_OF_SCOPE &&
              wp10_diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_OWNERSHIP_DETAIL_NON_TRANSFERABLE),
              "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    memset(&d, 0, sizeof(d));
    { lv_ownership_end_request er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 3003u, 1u,
          LV_OWNERSHIP_DIM_DEFINITION, LV_OWNERSHIP_END_TRANSFER, 1u, c2);
      rc = e->ops->end(e->own, &er, &q, NULL, &d); }
    m10_check(&g, "type.non_transferable_end_transfer_rejected", rc == LV_E_OUT_OF_SCOPE &&
              d.detail && strcmp(d.detail, "ownership.non_transferable") == 0, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    { lv_ownership_key k = wp10_key(3003u, 1u, LV_OWNERSHIP_DIM_DEFINITION); memset(&q, 0, sizeof(q));
      rc = e->ops->get(e->own, &k, &q, &d); }
    m10_check(&g, "type.non_transferable_reject_unchanged", rc == LV_OK && q.state == LV_OWNERSHIP_STATE_HELD &&
              q.ownership_generation == 1u && wp10_owner_eq(&q.owner, &c1), "state=%u gen=%llu", q.state,
              (unsigned long long)q.ownership_generation);
    memset(&d, 0, sizeof(d)); memset(&q, 0, sizeof(q));
    { lv_ownership_end_request er = wp10_end(op, e->c1, wp10_hash_cell(e->c1), 3003u, 1u,
          LV_OWNERSHIP_DIM_DEFINITION, LV_OWNERSHIP_END_RELEASE, 1u, c1);
      rc = e->ops->end(e->own, &er, &q, NULL, &d); }
    m10_check(&g, "type.non_transferable_release_still_allowed", rc == LV_OK &&
              q.state == LV_OWNERSHIP_STATE_ENDED && q.ownership_generation == 2u &&
              (q.flags & LV_OWNERSHIP_FLAG_ENDED) != 0u && wp10_owner_eq(&q.owner, &c1),
              "rc=%d state=%u gen=%llu", (int)rc, q.state, (unsigned long long)q.ownership_generation);

    /* type service unavailable -> fail closed with ownership.type */
    {
        lv_type_system_ops bad; lv_ownership *o2 = NULL;
        bad = *e->fx.services.type_system; bad.verify_type_pin = wp10_verify_not_ready;
        memset(&d, 0, sizeof(d));
        rc = wp10_open_own(e, 8u, 8u, 8u, NULL, NULL, (uint32_t)LV_AT0_CONTEXT, 0u, &bad, &o2, &d);
        m10_check(&g, "type.open_with_unavailable_verifier_ok", rc == LV_OK && o2 != NULL, "rc=%d", (int)rc);
        if (o2 != NULL) {
            lv_ownership_record rr; uint64_t s1 = 0;
            memset(&d, 0, sizeof(d)); memset(&rr, 0, sizeof(rr));
            { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3101u, 1u,
                  LV_OWNERSHIP_DIM_RESOURCE, c1, mempin);
              s1 = op.sequence; rc = e->ops->acquire(o2, &ar, &rr, &d); }
            m10_check(&g, "type.verify_unavailable_fails_closed", rc == LV_E_NOT_READY &&
                      wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_TYPE),
                      "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
            memset(&d, 0, sizeof(d));
            { lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3102u, 1u,
                  LV_OWNERSHIP_DIM_RESOURCE, c1, zero_pin);
              rc = e->ops->acquire(o2, &ar, &rr, &d); }
            m10_check(&g, "type.zero_pin_does_not_consult_type", rc == LV_OK, "rc=%d (opseq=%llu)", (int)rc,
                      (unsigned long long)s1);
            (void)e->ops->close(o2, &d);
        }
        bad = *e->fx.services.type_system; bad.verify_type_pin = wp10_verify_unavailable;
        o2 = NULL; memset(&d, 0, sizeof(d));
        rc = wp10_open_own(e, 8u, 8u, 8u, NULL, NULL, (uint32_t)LV_AT0_CONTEXT, 0u, &bad, &o2, &d);
        if (rc == LV_OK && o2 != NULL) {
            lv_ownership_record rr; memset(&d, 0, sizeof(d)); memset(&rr, 0, sizeof(rr));
            lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), 3103u, 1u,
                LV_OWNERSHIP_DIM_RESOURCE, c1, mempin);
            rc = e->ops->acquire(o2, &ar, &rr, &d);
            m10_check(&g, "type.unknown_pin_maps_out_of_scope_missing_coverage", rc == LV_E_OUT_OF_SCOPE &&
                      wp10_diag_is(&d, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, LVMPS_OWNERSHIP_DETAIL_TYPE),
                      "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
            (void)e->ops->close(o2, &d);
        } else {
            m10_check(&g, "type.unknown_pin_open", 0, "open rc=%d", (int)rc);
        }
        {
            lv_ownership *o3 = NULL; lv_type_system_ops old = *e->fx.services.type_system;
            old.api_version = 1u; memset(&d, 0, sizeof(d));
            rc = wp10_open_own(e, 8u, 8u, 8u, NULL, NULL, (uint32_t)LV_AT0_CONTEXT, 0u, &old, &o3, &d);
            m10_check(&g, "type.old_api_version_open_fails_closed", rc == LV_E_NOT_READY && o3 == NULL &&
                      wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_TYPE),
                      "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        }
    }
    (void)c3;
}

static void capacity_and_open_args(wp10_env *e)
{
    lv_ownership *o = NULL; lv_diag d; lv_err rc; lv_op_id op;
    lv_ownership_record r; lv_ownership_transfer tr; lv_ownership_obligation ob;
    lv_ownership_owner c1 = wp10_owner_cell(e->c1), c2 = wp10_owner_cell(e->c2);
    lv_type_pin zero_pin; lv_ownership_config cfg;
    memset(&zero_pin, 0, sizeof(zero_pin));
    wp10_op(e, &op);
    memset(&d, 0, sizeof(d));
    rc = wp10_open_own(e, 2u, 2u, 1u, NULL, NULL, (uint32_t)LV_AT0_CONTEXT, 0u, NULL, &o, &d);
    m10_check(&g, "cap.small_service_open", rc == LV_OK && o != NULL, "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    if (o == NULL) return;
    {
        uint64_t objs[3] = { 5001u, 5002u, 5003u }; int i;
        for (i = 0; i < 2; i++) {
            memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
            lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), objs[i], 1u,
                LV_OWNERSHIP_DIM_RESOURCE, c1, zero_pin);
            rc = e->ops->acquire(o, &ar, &r, &d);
            if (rc != LV_OK) m10_check(&g, "cap.acquire_within", 0, "i=%d rc=%d", i, (int)rc);
        }
        memset(&d, 0, sizeof(d)); memset(&r, 0, sizeof(r));
        lv_ownership_acquire_request ar = wp10_acq(op, e->c1, wp10_hash_cell(e->c1), objs[2], 1u,
            LV_OWNERSHIP_DIM_RESOURCE, c1, zero_pin);
        rc = e->ops->acquire(o, &ar, &r, &d);
        m10_check(&g, "cap.objects_exhausted_named", rc == LV_E_POOL_FULL &&
                  wp10_diag_is(&d, LV_E_POOL_FULL, LV_REASON_CAPACITY, LVMPS_OWNERSHIP_DETAIL_CAPACITY),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    }
    {
        int i; lv_ownership_obligation oo;
        for (i = 0; i < 2; i++) {
            memset(&d, 0, sizeof(d)); memset(&oo, 0, sizeof(oo));
            lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 5001u, 1u,
                LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_OTHER, 10u + (uint64_t)i);
            rc = e->ops->obligation_add(o, &oa, &oo, &d);
            if (rc != LV_OK) m10_check(&g, "cap.ob_add_within", 0, "i=%d rc=%d", i, (int)rc);
        }
        memset(&d, 0, sizeof(d)); memset(&oo, 0, sizeof(oo));
        lv_ownership_obligation_add_request oa = wp10_oadd(op, e->c1, wp10_hash_cell(e->c1), 5001u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, LV_OWNERSHIP_OBLIGATION_OTHER, 99u);
        rc = e->ops->obligation_add(o, &oa, &oo, &d);
        m10_check(&g, "cap.obligations_exhausted_named", rc == LV_E_POOL_FULL &&
                  wp10_diag_is(&d, LV_E_POOL_FULL, LV_REASON_CAPACITY, LVMPS_OWNERSHIP_DETAIL_CAPACITY),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    }
    {
        memset(&d, 0, sizeof(d)); memset(&tr, 0, sizeof(tr));
        lv_ownership_transfer_request tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 5002u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
        rc = e->ops->transfer_begin(o, &tq, &tr, &d);
        m10_check(&g, "cap.transfer_within", rc == LV_OK && tr.transfer_id != 0u, "rc=%d", (int)rc);
        memset(&d, 0, sizeof(d));
        tq = wp10_tbegin(op, e->c1, wp10_hash_cell(e->c1), 5001u, 1u,
            LV_OWNERSHIP_DIM_RESOURCE, 1u, c2);
        rc = e->ops->transfer_begin(o, &tq, NULL, &d);
        m10_check(&g, "cap.transfers_exhausted_named", rc == LV_E_POOL_FULL &&
                  wp10_diag_is(&d, LV_E_POOL_FULL, LV_REASON_CAPACITY, LVMPS_OWNERSHIP_DETAIL_CAPACITY),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
    }
    {
        lv_ownership_stats st; memset(&st, 0, sizeof(st)); st.struct_size = (uint32_t)sizeof(st);
        memset(&d, 0, sizeof(d)); rc = e->ops->stats(o, &st, &d);
        m10_check(&g, "cap.stats_counts_and_capacity_rejects", rc == LV_OK && st.objects == 2u &&
                  st.transfers_started == 1u && st.capacity_rejects == 3u && st.rejects == 3u &&
                  st.obligations_open == 2u, "objects=%llu started=%llu caprej=%llu rej=%llu",
                  (unsigned long long)st.objects, (unsigned long long)st.transfers_started,
                  (unsigned long long)st.capacity_rejects, (unsigned long long)st.rejects);
    }
    (void)e->ops->close(o, &d);
    /* open() argument validation: all required pointers; fail closed */
    {
        lv_ownership *badout = (lv_ownership *)(uintptr_t)0x1; lv_type_system_ops ts;
        memset(&cfg, 0, sizeof(cfg)); cfg.struct_size = (uint32_t)sizeof(cfg);
        cfg.arena = e->fx.arena; cfg.cells = e->fx.cells; cfg.gate = NULL; cfg.faults = e->fx.faults;
        cfg.types = e->fx.services.type_system; cfg.required_durability = LV_AT0_CONTEXT;
        cfg.max_objects = 4u; cfg.max_obligations = 4u; cfg.max_transfers = 4u; cfg.clock = wp10_clock;
        memset(&d, 0, sizeof(d)); rc = e->ops->open(e->ops->ctx, &cfg, &badout, &d);
        m10_check(&g, "open.missing_gate_rejected", rc == LV_E_INTERNAL && badout == NULL, "rc=%d", (int)rc);
        cfg.gate = e->fx.gate; cfg.types = NULL; badout = (lv_ownership *)(uintptr_t)0x1; memset(&d, 0, sizeof(d));
        rc = e->ops->open(e->ops->ctx, &cfg, &badout, &d);
        m10_check(&g, "open.missing_types_rejected", rc == LV_E_INTERNAL && badout == NULL, "rc=%d", (int)rc);
        ts = *e->fx.services.type_system; ts.verify_type_pin = NULL; cfg.types = &ts;
        badout = (lv_ownership *)(uintptr_t)0x1; memset(&d, 0, sizeof(d));
        rc = e->ops->open(e->ops->ctx, &cfg, &badout, &d);
        m10_check(&g, "open.missing_verifier_fail_closed", rc == LV_E_NOT_READY && badout == NULL &&
                  wp10_diag_is(&d, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_OWNERSHIP_DETAIL_TYPE),
                  "rc=%d detail=%s", (int)rc, d.detail ? d.detail : "NULL");
        cfg.types = e->fx.services.type_system; cfg.max_objects = 0u;
        badout = (lv_ownership *)(uintptr_t)0x1; memset(&d, 0, sizeof(d));
        rc = e->ops->open(e->ops->ctx, &cfg, &badout, &d);
        m10_check(&g, "open.zero_capacity_rejected", rc == LV_E_INTERNAL && badout == NULL, "rc=%d", (int)rc);
        cfg.max_objects = 4u; cfg.struct_size = 4u; badout = (lv_ownership *)(uintptr_t)0x1; memset(&d, 0, sizeof(d));
        rc = e->ops->open(e->ops->ctx, &cfg, &badout, &d);
        m10_check(&g, "open.bad_struct_size_rejected", rc == LV_E_INTERNAL && badout == NULL, "rc=%d", (int)rc);
    }
    (void)ob;
}

int main(void)
{
    wp10_env e; lv_err err; char ds[192];
    m10_init(&g, "M10-WP10-P01", "real-abi");
    err = wp10_env_start(&e, 1);
    if (err != LV_OK) {
        m10_blocked(&g, "environment.start", "wp10_env_start rc=%d", (int)err);
        return m10_finish(&g);
    }
    if (e.ops == NULL || e.ops->api_version != LVMPS_OWNERSHIP_API_VERSION ||
        e.ops->struct_size != (uint32_t)sizeof(lv_ownership_ops) || e.ops->ctx == NULL) {
        m10_check(&g, "plugin.ops_surface", 0, "ops=%p api=%u size=%u", (const void *)e.ops,
                  e.ops ? e.ops->api_version : 0u, e.ops ? e.ops->struct_size : 0u);
    } else {
        m10_check(&g, "plugin.ops_surface", e.ops->open && e.ops->close && e.ops->acquire && e.ops->derive &&
                  e.ops->transfer_begin && e.ops->transfer_confirm && e.ops->end && e.ops->check_write &&
                  e.ops->obligation_add && e.ops->obligation_resolve && e.ops->get && e.ops->list &&
                  e.ops->get_transfer && e.ops->list_transfers && e.ops->list_obligations && e.ops->stats,
                  "16 ops non-NULL");
    }
    dim_surface();
    five_dims_and_single_owner(&e);
    derive_and_type(&e);
    capacity_and_open_args(&e);
    wp10_env_stop(&e);
    (void)ds;
    return m10_finish(&g);
}

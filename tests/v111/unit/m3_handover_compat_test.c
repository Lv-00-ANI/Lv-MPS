/* M3.B handover unit: compatibility paths. A governed CONTROLLED_UPDATE may
 * change type pins / auth / constraint / disposal versions / mode while the
 * old instance keeps its old pins in the record and the candidate serves the
 * new ones. A DEFINITION_ADDITIVE handover may change the definition content
 * while the required interface stays identical. A stable broker may be the
 * handover candidate (TRIAL_ONLY candidate bindings resolve to the broker
 * current backend; identity-sensitive leases pin that backend).
 */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id olda;
    lv_cell_id canda;
    lv_cell_id oldb;
    lv_cell_id candb;
    lv_cell_id oldc;
    lv_cell_id broker;
    lv_cell_id backend;
    lv_cell_id consumer;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_slot_binding fb;
    lv_slot_lease l;
    lv_handover_prepare p;
    lv_handover_info info;
    lv_handover_info info2;
    lv_broker_backend_record br;
    lv_broker_current cur;
    lv_broker_select_request sel;
    lv_slot_acquire_request aq;
    uint64_t slot_a = 0u;
    uint64_t slot_b = 0u;
    uint64_t slot_c = 0u;
    uint64_t ha;
    uint64_t hb;
    uint64_t hc;

    memset(&r, 0, sizeof(r));
    memset(&b, 0, sizeof(b));
    memset(&fb, 0, sizeof(fb));
    memset(&info, 0, sizeof(info));
    memset(&info2, 0, sizeof(info2));
    memset(&cur, 0, sizeof(cur));
    memset(&br, 0, sizeof(br));
    err = m3sh_start(&e, 8u, 16u, 8u, 8u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "m3_handover_compat_test");
    }
    err = m3sh_make_cell(&e, &olda);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &canda);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &oldb);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &candb);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &oldc);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &broker);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &backend);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &consumer);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* ---- A: CONTROLLED_UPDATE with changed bindings ---- */
    err = m3sh_setup_direct(&e, "svc.compat.ctl", olda, &slot_a, &b);
    if (err == LV_OK) {
        memset(&p, 0, sizeof(p));
        m3sh_fill_prepare(&b, &p, canda, (uint32_t)LV_PROVIDER_DIRECT,
                          (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                          m3sh_ctl(m3sh_op(70u), controller));
        p.compat.flags |= (uint32_t)LV_HANDOVER_COMPAT_CONTROLLED_UPDATE;
        p.compat.new_type_pin.type_id = 0x102u;
        p.compat.new_type_pin.type_version = 2u;
        p.compat.new_type_pin.content_hash = UINT64_C(0xBEEF);
        p.compat.new_auth_version = 21u;
        p.compat.new_constraint_version = 22u;
        p.compat.new_disposal_version = 23u;
        p.compat.new_mode = (uint32_t)LV_MODE_UNRESTRICTED;
        p.compat.controlled_update_op = m3sh_op(900u);
        p.compat.controlled_update_evidence = m3sh_ev(UINT64_C(0xC07));
        memset(&info, 0, sizeof(info));
        err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
    }
    ha = info.handover_id;
    m3sh_check(&r, "controlled_prepare",
               err == LV_OK && ha != 0u &&
                   info.compat.old_type_pin.type_id == 0x101u &&
                   info.compat.new_type_pin.type_id == 0x102u &&
                   info.compat.old_auth_version == 11u &&
                   info.compat.new_auth_version == 21u &&
                   info.compat.old_mode ==
                       (uint32_t)LV_MODE_RESTRICTED &&
                   info.compat.new_mode == (uint32_t)LV_MODE_UNRESTRICTED &&
                   info.compat.controlled_update_op.sequence == 900u,
               "err=%s id=%llu new_type=%llu", lvmps_err_name(err),
               (unsigned long long)ha,
               (unsigned long long)info.compat.new_type_pin.type_id);
    if (err == LV_OK) {
        err = m3sh_drain(&e, ha, m3sh_op(71u), controller, &info);
    }
    if (err == LV_OK) {
        err = m3sh_fence(&e, ha, m3sh_op(72u), controller, &info);
    }
    if (err == LV_OK) {
        err = m3sh_commit(&e, ha, m3sh_op(73u), controller, &info);
    }
    if (err == LV_OK) {
        err = m3sh_retire(&e, ha, m3sh_op(74u), controller, &info2);
    }
    m3sh_check(&r, "controlled_handover_completes",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
                   info2.phase == (uint32_t)LV_HANDOVER_PHASE_RETIRED,
               "err=%s phase=%u retire=%u", lvmps_err_name(err), info.phase,
               info2.phase);
    memset(&fb, 0, sizeof(fb));
    err = e.slots->get_binding(e.slots->ctx, slot_a, &fb, &e.diag);
    m3sh_check(&r, "controlled_binding_new_provider",
               err == LV_OK && fb.binding_gen == 2u &&
                   m3sh_cell_eq(fb.provider, canda) && fb.binding_flags == 0u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)fb.binding_gen);

    /* ---- B: DEFINITION_ADDITIVE (same interface, new content/version) ---- */
    err = m3sh_setup_direct(&e, "svc.compat.add", oldb, &slot_b, &b);
    if (err == LV_OK) {
        memset(&p, 0, sizeof(p));
        m3sh_fill_prepare(&b, &p, candb, (uint32_t)LV_PROVIDER_DIRECT,
                          (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                          m3sh_ctl(m3sh_op(80u), controller));
        p.compat.flags |= (uint32_t)LV_HANDOVER_COMPAT_DEFINITION_ADDITIVE;
        p.compat.new_protocol_version = 2u;
        p.compat.new_protocol_content_hash = UINT64_C(0x9999AAAA);
        p.compat.definition_additive_evidence = m3sh_ev(UINT64_C(0xADD));
        memset(&info, 0, sizeof(info));
        err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
    }
    hb = info.handover_id;
    m3sh_check(&r, "additive_prepare",
               err == LV_OK && hb != 0u &&
                   info.compat.old_protocol_content_hash ==
                       M3SH_PROTO_CONTENT &&
                   info.compat.new_protocol_content_hash ==
                       UINT64_C(0x9999AAAA) &&
                   info.compat.old_protocol_interface_hash ==
                       info.compat.new_protocol_interface_hash,
               "err=%s id=%llu", lvmps_err_name(err),
               (unsigned long long)hb);
    if (err == LV_OK) {
        err = m3sh_drain(&e, hb, m3sh_op(81u), controller, &info);
    }
    if (err == LV_OK) {
        err = m3sh_fence(&e, hb, m3sh_op(82u), controller, &info);
    }
    if (err == LV_OK) {
        err = m3sh_commit(&e, hb, m3sh_op(83u), controller, &info);
    }
    m3sh_check(&r, "additive_handover_fenced",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED &&
                   info.new_binding_gen == 2u,
               "err=%s phase=%u newgen=%llu", lvmps_err_name(err), info.phase,
               (unsigned long long)info.new_binding_gen);
    memset(&fb, 0, sizeof(fb));
    err = e.slots->get_binding(e.slots->ctx, slot_b, &fb, &e.diag);
    m3sh_check(&r, "additive_binding_new_identity",
               err == LV_OK && fb.binding_gen == 2u &&
                   fb.protocol_version == 2u &&
                   fb.content_hash == UINT64_C(0x9999AAAA) &&
                   fb.interface_hash == M3SH_PROTO_INTERFACE &&
                   m3sh_cell_eq(fb.provider, candb),
               "err=%s gen=%llu pv=%llu ch=%llx", lvmps_err_name(err),
               (unsigned long long)fb.binding_gen,
               (unsigned long long)fb.protocol_version,
               (unsigned long long)fb.content_hash);
    {
        lv_slot_lease st;
        memset(&st, 0, sizeof(st));
        err = m3sh_acquire(&e, slot_b, consumer, 0u, 1u, 0u, &st);
        m3sh_check(&r, "additive_old_gen_stale",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.reason == LV_REASON_BINDING_STALE,
                   "err=%s", lvmps_err_name(err));
    }
    memset(&aq, 0, sizeof(aq));
    aq.struct_size = (uint32_t)sizeof(aq);
    aq.slot_id = slot_b;
    aq.consumer = consumer;
    aq.expected_binding_gen = 2u;
    aq.expected_content_hash = M3SH_PROTO_CONTENT;
    memset(&l, 0, sizeof(l));
    err = e.slots->acquire(e.slots->ctx, &aq, &l, &e.diag);
    m3sh_check(&r, "additive_old_content_hash_rejected",
               err == LV_E_TYPE_MISMATCH && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_PROTOCOL) == 0 &&
                   l.lease_id == 0u,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    aq.expected_content_hash = UINT64_C(0x9999AAAA);
    memset(&l, 0, sizeof(l));
    err = e.slots->acquire(e.slots->ctx, &aq, &l, &e.diag);
    m3sh_check(&r, "additive_new_content_hash_ok",
               err == LV_OK && l.content_hash == UINT64_C(0x9999AAAA) &&
                   l.binding_gen == 2u,
               "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        (void)e.slots->release(e.slots->ctx, &l, &e.diag);
    }

    /* ---- C: handover candidate is a stable broker ---- */
    err = m3sh_setup_direct(&e, "svc.compat.broker", oldc, &slot_c, &b);
    if (err == LV_OK) {
        memset(&br, 0, sizeof(br));
        {
            lv_broker_backend_spec bs;
            memset(&bs, 0, sizeof(bs));
            bs.struct_size = (uint32_t)sizeof(bs);
            bs.broker = broker;
            bs.backend = backend;
            bs.protocol_version = M3SH_PROTO_VERSION;
            bs.content_hash = M3SH_PROTO_CONTENT;
            bs.weight = 1u;
            bs.op = m3sh_op(85u);
            bs.actor = broker;
            err = e.slots->broker_add_backend(e.slots->ctx, &bs, &br,
                                              &e.diag);
        }
        memset(&sel, 0, sizeof(sel));
        sel.struct_size = (uint32_t)sizeof(sel);
        sel.broker = broker;
        sel.backend = backend;
        sel.protocol_version = M3SH_PROTO_VERSION;
        sel.content_hash = M3SH_PROTO_CONTENT;
        sel.op = m3sh_op(86u);
        sel.actor = broker;
        memset(&cur, 0, sizeof(cur));
        if (err == LV_OK) {
            err = e.slots->broker_select(e.slots->ctx, &sel, &cur, &e.diag);
        }
    }
    m3sh_check(&r, "broker_ready",
               err == LV_OK && cur.state == 1u && cur.backend_gen == 2u,
               "err=%s bgen=%llu", lvmps_err_name(err),
               (unsigned long long)cur.backend_gen);
    if (err == LV_OK) {
        memset(&p, 0, sizeof(p));
        m3sh_fill_prepare(&b, &p, broker, (uint32_t)LV_PROVIDER_BROKER,
                          (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS,
                          m3sh_ctl(m3sh_op(90u), controller));
        memset(&info, 0, sizeof(info));
        err = e.handover->prepare(e.handover->ctx, &p, &info, &e.diag);
    }
    hc = info.handover_id;
    m3sh_check(&r, "broker_candidate_prepare",
               err == LV_OK && hc != 0u &&
                   info.new_provider_kind == (uint32_t)LV_PROVIDER_BROKER,
               "err=%s id=%llu", lvmps_err_name(err),
               (unsigned long long)hc);
    if (err == LV_OK) {
        err = m3sh_drain(&e, hc, m3sh_op(91u), controller, &info);
    }
    if (err == LV_OK) {
        err = m3sh_fence(&e, hc, m3sh_op(92u), controller, &info);
    }
    m3sh_check(&r, "broker_candidate_fenced",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_FENCED,
               "err=%s phase=%u", lvmps_err_name(err), info.phase);
    memset(&l, 0, sizeof(l));
    err = m3sh_acquire(&e, slot_c, consumer,
                       (uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE, 2u, 0u,
                       &l);
    m3sh_check(&r, "broker_candidate_trial_lease",
               err == LV_OK && l.binding_gen == 2u &&
                   l.provider_kind == (uint32_t)LV_PROVIDER_BROKER &&
                   m3sh_cell_eq(l.provider, broker) &&
                   m3sh_cell_eq(l.backend, backend) &&
                   l.backend_gen == 2u &&
                   l.binding_flags ==
                       (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY,
               "err=%s backend_gen=%llu flags=%u", lvmps_err_name(err),
               (unsigned long long)l.backend_gen, l.binding_flags);
    if (err == LV_OK) {
        err = e.slots->release(e.slots->ctx, &l, &e.diag);
    }
    m3sh_check(&r, "broker_trial_lease_released", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    if (err == LV_OK) {
        err = m3sh_commit(&e, hc, m3sh_op(93u), controller, &info);
    }
    m3sh_check(&r, "broker_candidate_committed",
               err == LV_OK &&
                   info.phase == (uint32_t)LV_HANDOVER_PHASE_COMMITTED,
               "err=%s phase=%u", lvmps_err_name(err), info.phase);
    memset(&fb, 0, sizeof(fb));
    err = e.slots->get_binding(e.slots->ctx, slot_c, &fb, &e.diag);
    m3sh_check(&r, "broker_binding",
               err == LV_OK && fb.binding_gen == 2u &&
                   fb.provider_kind == (uint32_t)LV_PROVIDER_BROKER &&
                   m3sh_cell_eq(fb.provider, broker) &&
                   fb.binding_flags == 0u,
               "err=%s kind=%u gen=%llu", lvmps_err_name(err),
               fb.provider_kind, (unsigned long long)fb.binding_gen);
    m3sh_stop(&e);
    return m3sh_finish(&r, "m3_handover_compat_test");
}

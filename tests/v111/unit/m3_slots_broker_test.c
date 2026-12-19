/* M3.B slots unit: stable broker, backend generations and identity-sensitive
 * acquire. Backend changes advance backend_gen without changing binding_gen;
 * identity-sensitive (or required_backend_gen) leases pin the backend and
 * prevent its removal until released; removing the current backend closes
 * admission (E_NOT_READY) until a new one is selected.
 */
#include "unit/m3_slots_test_util.h"

static lv_err add_backend(m3sh_env *e, lv_cell_id broker, lv_cell_id backend,
                          uint64_t weight, lv_broker_backend_record *rec) {
    lv_broker_backend_spec s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.broker = broker;
    s.backend = backend;
    s.protocol_version = M3SH_PROTO_VERSION;
    s.content_hash = M3SH_PROTO_CONTENT;
    s.weight = weight;
    s.op = m3sh_op(100u + weight);
    s.actor = broker;
    return e->slots->broker_add_backend(e->slots->ctx, &s, rec, &e->diag);
}

static lv_err select_backend(m3sh_env *e, lv_cell_id broker, lv_cell_id backend,
                             lv_broker_current *cur) {
    lv_broker_select_request s;
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    s.broker = broker;
    s.backend = backend;
    s.protocol_version = M3SH_PROTO_VERSION;
    s.content_hash = M3SH_PROTO_CONTENT;
    s.op = m3sh_op(200u);
    s.actor = broker;
    return e->slots->broker_select(e->slots->ctx, &s, cur, &e->diag);
}

static lv_err remove_backend(m3sh_env *e, lv_cell_id broker, lv_cell_id backend) {
    lv_broker_remove_request r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.broker = broker;
    r.backend = backend;
    r.protocol_version = M3SH_PROTO_VERSION;
    r.content_hash = M3SH_PROTO_CONTENT;
    r.op = m3sh_op(300u);
    r.actor = broker;
    return e->slots->broker_remove_backend(e->slots->ctx, &r, &e->diag);
}

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id broker;
    lv_cell_id ba;
    lv_cell_id bb;
    lv_cell_id consumer;
    lv_cell_id controller;
    lv_slot_binding b;
    lv_slot_binding curbind;
    lv_slot_lease l;
    lv_slot_lease l2;
    lv_slot_lease l3;
    lv_broker_backend_record rec;
    lv_broker_current cur;
    lv_broker_current cur2;
    lv_broker_backend_record list[4];
    lv_slots_stats st;
    uint64_t slot_id = 0u;
    uint64_t gen_after_a;
    uint64_t gen_after_b;
    size_t count = 0u;

    memset(&r, 0, sizeof(r));
    memset(&b, 0, sizeof(b));
    memset(&curbind, 0, sizeof(curbind));
    memset(&cur, 0, sizeof(cur));
    memset(&cur2, 0, sizeof(cur2));
    memset(&st, 0, sizeof(st));
    err = m3sh_start(&e, 8u, 16u, 8u, 8u);
    m3sh_check(&r, "start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "m3_slots_broker_test");
    }
    err = m3sh_make_cell(&e, &broker);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &ba);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &bb);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &consumer);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &controller);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));

    err = m3sh_setup_direct(&e, "svc.broker", broker, &slot_id, &b);
    m3sh_check(&r, "setup_broker_slot",
               err == LV_OK &&
                   b.provider_kind == (uint32_t)LV_PROVIDER_DIRECT &&
                   m3sh_cell_eq(b.provider, broker),
               "err=%s", lvmps_err_name(err));
    /* Rebind freshly: unbind the direct binding and bind the broker as BROKER. */
    {
        lv_slot_unbind_request ub;
        lv_slot_binding ub_out;
        memset(&ub, 0, sizeof(ub));
        memset(&ub_out, 0, sizeof(ub_out));
        ub.struct_size = (uint32_t)sizeof(ub);
        ub.slot_id = slot_id;
        ub.op = m3sh_op(2u);
        ub.actor = controller;
        err = e.slots->unbind(e.slots->ctx, &ub, &ub_out, &e.diag);
        m3sh_check(&r, "unbind_for_broker_rebind", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        memset(&b, 0, sizeof(b));
        err = m3sh_bind(&e, slot_id, broker, (uint32_t)LV_PROVIDER_BROKER,
                        (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, 1u,
                        m3sh_op(3u), &b);
        m3sh_check(&r, "bind_broker",
                   err == LV_OK &&
                       b.provider_kind == (uint32_t)LV_PROVIDER_BROKER &&
                       b.binding_gen == 2u && b.slot_epoch == 2u &&
                       m3sh_cell_eq(b.provider, broker),
                   "err=%s kind=%u gen=%llu", lvmps_err_name(err),
                   b.provider_kind, (unsigned long long)b.binding_gen);
    }
    memset(&l, 0, sizeof(l));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 0u, &l);
    m3sh_check(&r, "acquire_no_backend_not_ready",
               err == LV_E_NOT_READY && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BROKER) == 0 &&
                   l.lease_id == 0u,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    memset(&cur, 0, sizeof(cur));
    err = e.slots->broker_get_current(e.slots->ctx, broker, M3SH_PROTO_VERSION,
                                      M3SH_PROTO_CONTENT, &cur, &e.diag);
    m3sh_check(&r, "get_current_none_not_ready",
               err == LV_E_NOT_READY && cur.state == 0u,
               "err=%s state=%u", lvmps_err_name(err), cur.state);

    memset(&rec, 0, sizeof(rec));
    err = add_backend(&e, broker, ba, 1u, &rec);
    m3sh_check(&r, "add_backend_a",
               err == LV_OK && rec.backend_gen == 1u && rec.weight == 1u &&
                   rec.pinned_leases == 0u &&
                   m3sh_cell_eq(rec.backend, ba),
               "err=%s bgen=%llu", lvmps_err_name(err),
               (unsigned long long)rec.backend_gen);
    memset(&rec, 0, sizeof(rec));
    err = add_backend(&e, broker, bb, 2u, &rec);
    m3sh_check(&r, "add_backend_b", err == LV_OK && rec.backend_gen == 2u,
               "err=%s bgen=%llu", lvmps_err_name(err),
               (unsigned long long)rec.backend_gen);
    memset(&rec, 0, sizeof(rec));
    err = add_backend(&e, broker, bb, 2u, &rec);
    m3sh_check(&r, "duplicate_backend_rejected",
               err == LV_E_TYPE_MISMATCH && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BROKER) == 0,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    memset(list, 0, sizeof(list));
    count = 0u;
    err = e.slots->broker_list_backends(e.slots->ctx, broker,
                                        M3SH_PROTO_CONTENT, list, 4u, &count,
                                        &e.diag);
    m3sh_check(&r, "list_backends",
               err == LV_OK && count == 2u && list[0].pinned_leases == 0u &&
                   list[1].pinned_leases == 0u,
               "err=%s count=%zu", lvmps_err_name(err), count);
    /* Adding does not select: still no current backend. */
    memset(&l, 0, sizeof(l));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 0u, &l);
    m3sh_check(&r, "add_does_not_select",
               err == LV_E_NOT_READY && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BROKER) == 0,
               "err=%s", lvmps_err_name(err));

    memset(&cur, 0, sizeof(cur));
    err = select_backend(&e, broker, ba, &cur);
    gen_after_a = cur.backend_gen;
    m3sh_check(&r, "select_a",
               err == LV_OK && cur.state == 1u &&
                   m3sh_cell_eq(cur.backend, ba) && gen_after_a == 3u &&
                   m3sh_cell_eq(cur.broker, broker),
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)gen_after_a);
    memset(&cur, 0, sizeof(cur));
    err = select_backend(&e, broker, bb, &cur);
    gen_after_b = cur.backend_gen;
    m3sh_check(&r, "select_b",
               err == LV_OK && m3sh_cell_eq(cur.backend, bb) &&
                   gen_after_b == 4u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)gen_after_b);
    memset(&cur, 0, sizeof(cur));
    err = select_backend(&e, broker, ba, &cur);
    m3sh_check(&r, "select_a_again",
               err == LV_OK && m3sh_cell_eq(cur.backend, ba) &&
                   cur.backend_gen == 5u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)cur.backend_gen);
    memset(&curbind, 0, sizeof(curbind));
    err = e.slots->get_binding(e.slots->ctx, slot_id, &curbind, &e.diag);
    m3sh_check(&r, "backend_change_keeps_binding_gen",
               err == LV_OK && curbind.binding_gen == 2u &&
                   m3sh_cell_eq(curbind.provider, broker),
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)curbind.binding_gen);

    /* Non-identity-sensitive consumer: no backend pinned in the lease. */
    memset(&l, 0, sizeof(l));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 0u, &l);
    m3sh_check(&r, "acquire_stable_proxy",
               err == LV_OK && l.binding_gen == 2u && l.backend.realm == 0u &&
                   l.backend_gen == 0u && l.provider_kind ==
                       (uint32_t)LV_PROVIDER_BROKER,
               "err=%s gen=%llu backend=%llu", lvmps_err_name(err),
               (unsigned long long)l.binding_gen,
               (unsigned long long)l.backend_gen);
    /* Identity-sensitive consumer pins backend A at group gen 5. */
    memset(&l2, 0, sizeof(l2));
    err = m3sh_acquire(&e, slot_id, consumer,
                       (uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE, 0u, 0u,
                       &l2);
    m3sh_check(&r, "acquire_identity_sensitive_pins_backend",
               err == LV_OK && l2.binding_gen == 2u &&
                   m3sh_cell_eq(l2.backend, ba) && l2.backend_gen == 5u &&
                   (l2.flags & (uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE) != 0u,
               "err=%s backend_gen=%llu", lvmps_err_name(err),
               (unsigned long long)l2.backend_gen);
    memset(list, 0, sizeof(list));
    count = 0u;
    err = e.slots->broker_list_backends(e.slots->ctx, broker,
                                        M3SH_PROTO_CONTENT, list, 4u, &count,
                                        &e.diag);
    m3sh_check(&r, "pinned_lease_counted",
               err == LV_OK && count == 2u && list[0].pinned_leases == 1u &&
                   list[1].pinned_leases == 0u,
               "err=%s a_pinned=%llu", lvmps_err_name(err),
               (unsigned long long)list[0].pinned_leases);
    err = remove_backend(&e, broker, ba);
    m3sh_check(&r, "remove_pinned_backend_rejected",
               err == LV_E_DRAINING && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BROKER) == 0,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    /* Switch current backend while the pinned lease is live; binding_gen still
     * unchanged, old lease still pinned to A. */
    memset(&cur, 0, sizeof(cur));
    err = select_backend(&e, broker, bb, &cur);
    m3sh_check(&r, "select_b_during_pin",
               err == LV_OK && m3sh_cell_eq(cur.backend, bb) &&
                   cur.backend_gen == 6u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)cur.backend_gen);
    memset(&curbind, 0, sizeof(curbind));
    err = e.slots->get_binding(e.slots->ctx, slot_id, &curbind, &e.diag);
    m3sh_check(&r, "binding_gen_stable_after_switch",
               err == LV_OK && curbind.binding_gen == 2u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)curbind.binding_gen);
    /* required_backend_gen mismatch and match. */
    memset(&l3, 0, sizeof(l3));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 5u, &l3);
    m3sh_check(&r, "required_backend_gen_stale_rejected",
               err == LV_E_STALE_HANDLE &&
                   e.diag.reason == LV_REASON_BINDING_STALE &&
                   e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BROKER) == 0,
               "err=%s reason=%s", lvmps_err_name(err),
               lvmps_reason_name(e.diag.reason));
    memset(&l3, 0, sizeof(l3));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 6u, &l3);
    m3sh_check(&r, "required_backend_gen_pins_current",
               err == LV_OK && m3sh_cell_eq(l3.backend, bb) &&
                   l3.backend_gen == 6u,
               "err=%s bgen=%llu", lvmps_err_name(err),
               (unsigned long long)l3.backend_gen);
    /* A's pinned lease still blocks removal even though A is not current. */
    err = remove_backend(&e, broker, ba);
    m3sh_check(&r, "remove_noncurrent_pinned_still_rejected",
               err == LV_E_DRAINING, "err=%s", lvmps_err_name(err));
    err = e.slots->release(e.slots->ctx, &l2, &e.diag);
    m3sh_check(&r, "release_pinned_a", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = remove_backend(&e, broker, ba);
    m3sh_check(&r, "remove_a_after_release", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    memset(&cur2, 0, sizeof(cur2));
    err = e.slots->broker_get_current(e.slots->ctx, broker,
                                      M3SH_PROTO_VERSION, M3SH_PROTO_CONTENT,
                                      &cur2, &e.diag);
    m3sh_check(&r, "current_b_intact_after_remove_a",
               err == LV_OK && m3sh_cell_eq(cur2.backend, bb) &&
                   cur2.backend_gen == 7u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)cur2.backend_gen);
    /* l3 pinned B: removing current B is rejected until l3 is released. */
    err = remove_backend(&e, broker, bb);
    m3sh_check(&r, "remove_current_pinned_rejected",
               err == LV_E_DRAINING, "err=%s", lvmps_err_name(err));
    err = e.slots->release(e.slots->ctx, &l3, &e.diag);
    m3sh_check(&r, "release_pinned_b", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    err = remove_backend(&e, broker, bb);
    m3sh_check(&r, "remove_current_b_after_release", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    memset(&cur2, 0, sizeof(cur2));
    err = e.slots->broker_get_current(e.slots->ctx, broker,
                                      M3SH_PROTO_VERSION, M3SH_PROTO_CONTENT,
                                      &cur2, &e.diag);
    m3sh_check(&r, "current_cleared_after_remove",
               err == LV_E_NOT_READY && cur2.state == 0u,
               "err=%s state=%u", lvmps_err_name(err), cur2.state);
    memset(&l, 0, sizeof(l));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 0u, &l);
    m3sh_check(&r, "acquire_after_remove_current_not_ready",
               err == LV_E_NOT_READY && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BROKER) == 0,
               "err=%s", lvmps_err_name(err));
    /* A fresh backend can be added and selected; existing slot stays BOUND. */
    memset(&rec, 0, sizeof(rec));
    err = add_backend(&e, broker, ba, 3u, &rec);
    m3sh_check(&r, "readd_a", err == LV_OK && rec.backend_gen == 9u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)rec.backend_gen);
    memset(&cur, 0, sizeof(cur));
    err = select_backend(&e, broker, ba, &cur);
    m3sh_check(&r, "select_a_after_readd",
               err == LV_OK && cur.backend_gen == 10u,
               "err=%s gen=%llu", lvmps_err_name(err),
               (unsigned long long)cur.backend_gen);
    memset(&l, 0, sizeof(l));
    err = m3sh_acquire(&e, slot_id, consumer,
                       (uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE, 0u, 0u,
                       &l);
    m3sh_check(&r, "acquire_after_readd",
               err == LV_OK && m3sh_cell_eq(l.backend, ba) &&
                   l.backend_gen == 10u && l.binding_gen == 2u,
               "err=%s", lvmps_err_name(err));
    if (err == LV_OK) {
        (void)e.slots->release(e.slots->ctx, &l, &e.diag);
    }
    (void)e.slots->release(e.slots->ctx, &l2, &e.diag); /* already released */
    memset(&st, 0, sizeof(st));
    err = e.slots->stats(e.slots->ctx, &st, &e.diag);
    m3sh_check(&r, "stats",
               err == LV_OK && st.backend_adds == 3u &&
                   st.backend_removes == 2u && st.backend_switches == 5u &&
                   st.slots == 1u && st.bound_slots == 1u &&
                   st.stale_binding_rejects >= 1u,
               "err=%s adds=%llu removes=%llu switches=%llu stale=%llu",
               lvmps_err_name(err), (unsigned long long)st.backend_adds,
               (unsigned long long)st.backend_removes,
               (unsigned long long)st.backend_switches,
               (unsigned long long)st.stale_binding_rejects);
    m3sh_stop(&e);
    return m3sh_finish(&r, "m3_slots_broker_test");
}

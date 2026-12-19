/* M3.B slots unit: lifecycle (EMPTY -> BOUND -> UNBOUND -> reuse), binding
 * generations, slot_epoch reuse, leases (not tickets), stale-generation
 * rejection, resolve/list and duplicate handling. Public ABI only; real
 * kplug_slots_handover.so loaded through the kernel plugin loader.
 */
#include "unit/m3_slots_test_util.h"

int main(void) {
    m3sh_env e;
    m3sh_result r;
    lv_err err;
    lv_cell_id provider;
    lv_cell_id consumer;
    lv_cell_id other;
    lv_slot_binding b;
    lv_slot_info si;
    lv_slot_lease l1;
    lv_slot_lease l2;
    lv_slots_stats st;
    memset(&b, 0, sizeof(b));
    memset(&st, 0, sizeof(st));
    uint64_t slot_id = 0u;
    size_t count = 0u;
    int ok;

    memset(&r, 0, sizeof(r));
    err = m3sh_start(&e, 8u, 16u, 8u, 8u);
    m3sh_check(&r, "start", err == LV_OK && e.slots != NULL &&
                                e.handover != NULL,
               "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m3sh_finish(&r, "m3_slots_lifecycle_test");
    }
    err = m3sh_make_cell(&e, &provider);
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &consumer);
    }
    if (err == LV_OK) {
        err = m3sh_make_cell(&e, &other);
    }
    m3sh_check(&r, "cells", err == LV_OK, "err=%s", lvmps_err_name(err));

    err = m3sh_create_slot(&e, "svc.lifecycle", "m3.demo", &slot_id);
    m3sh_check(&r, "create_slot",
               err == LV_OK && slot_id != 0u &&
                   e.slots->stats != NULL,
               "err=%s id=%llu", lvmps_err_name(err),
               (unsigned long long)slot_id);
    {
        lv_slot_spec dup;
        uint64_t id2 = 0u;
        memset(&dup, 0, sizeof(dup));
        dup.struct_size = (uint32_t)sizeof(dup);
        dup.realm = M3SH_REALM;
        dup.service_key = "svc.lifecycle";
        dup.protocol_id = "m3.demo";
        err = e.slots->create_slot(e.slots->ctx, &dup, &id2, &e.diag);
        m3sh_check(&r, "duplicate_rejected",
                   err == LV_E_TYPE_MISMATCH && id2 == 0u &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_DUPLICATE) == 0,
                   "err=%s id=%llu detail=%s", lvmps_err_name(err),
                   (unsigned long long)id2,
                   e.diag.detail ? e.diag.detail : "?");
    }

    memset(&si, 0, sizeof(si));
    err = e.slots->get_slot(e.slots->ctx, slot_id, &si, &e.diag);
    m3sh_check(&r, "empty_state",
               err == LV_OK && si.state == (uint32_t)LV_SLOT_STATE_EMPTY &&
                   si.slot_epoch == 1u && si.binding_gen == 0u &&
                   si.provider_kind == 0u &&
                   strcmp(si.service_key, "svc.lifecycle") == 0 &&
                   strcmp(si.protocol_id, "m3.demo") == 0,
               "err=%s state=%u epoch=%llu gen=%llu", lvmps_err_name(err),
               si.state, (unsigned long long)si.slot_epoch,
               (unsigned long long)si.binding_gen);
    {
        lv_slot_binding rb;
        memset(&rb, 0, sizeof(rb));
        err = e.slots->resolve(e.slots->ctx, M3SH_REALM, "svc.lifecycle", &rb,
                               &e.diag);
        m3sh_check(&r, "resolve_empty_not_ready",
                   err == LV_E_NOT_READY && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_STATE) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }

    err = m3sh_bind(&e, slot_id, provider, (uint32_t)LV_PROVIDER_DIRECT,
                    (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS, 0u, m3sh_op(10u),
                    &b);
    m3sh_check(&r, "bind_first",
               err == LV_OK && b.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                   b.binding_gen == 1u && b.slot_epoch == 1u &&
                   b.provider_kind == (uint32_t)LV_PROVIDER_DIRECT &&
                   m3sh_cell_eq(b.provider, provider) && b.lease_count == 0u &&
                   b.binding_flags == 0u &&
                   b.content_hash == M3SH_PROTO_CONTENT &&
                   b.interface_hash == M3SH_PROTO_INTERFACE,
               "err=%s gen=%llu epoch=%llu", lvmps_err_name(err),
               (unsigned long long)b.binding_gen,
               (unsigned long long)b.slot_epoch);
    {
        lv_slot_binding rb;
        memset(&rb, 0, sizeof(rb));
        err = e.slots->resolve(e.slots->ctx, M3SH_REALM, "svc.lifecycle", &rb,
                               &e.diag);
        m3sh_check(&r, "resolve_bound",
                   err == LV_OK && rb.binding_gen == 1u &&
                       m3sh_cell_eq(rb.provider, provider),
                   "err=%s", lvmps_err_name(err));
        memset(&rb, 0, sizeof(rb));
        err = e.slots->resolve(e.slots->ctx, M3SH_REALM ^ 0x55u,
                               "svc.lifecycle", &rb, &e.diag);
        m3sh_check(&r, "resolve_cross_realm_rejected",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_UNKNOWN) == 0,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
    }
    {
        lv_slot_bind_spec again;
        memset(&again, 0, sizeof(again));
        again.struct_size = (uint32_t)sizeof(again);
        again.slot_id = slot_id;
        again.provider = other;
        again.provider_kind = (uint32_t)LV_PROVIDER_DIRECT;
        again.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        again.protocol_version = 1u;
        again.content_hash = 2u;
        again.interface_hash = 3u;
        memset(&b, 0, sizeof(b));
        err = e.slots->bind(e.slots->ctx, &again, &b, &e.diag);
        m3sh_check(&r, "bind_on_bound_rejected",
                   err == LV_E_DRAINING && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_STATE) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }

    memset(&l1, 0, sizeof(l1));
    memset(&l2, 0, sizeof(l2));
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 1u, 0u, &l1);
    m3sh_check(&r, "acquire_1",
               err == LV_OK && l1.lease_id != 0u &&
                   l1.binding_gen == 1u && l1.slot_epoch == 1u &&
                   l1.provider_kind == (uint32_t)LV_PROVIDER_DIRECT &&
                   m3sh_cell_eq(l1.provider, provider) &&
                   m3sh_cell_eq(l1.consumer, consumer) &&
                   l1.backend.realm == 0u && l1.backend_gen == 0u &&
                   l1.binding_flags == 0u &&
                   l1.op.sequence == 0u,
               "err=%s lid=%llu gen=%llu", lvmps_err_name(err),
               (unsigned long long)l1.lease_id,
               (unsigned long long)l1.binding_gen);
    err = m3sh_acquire(&e, slot_id, consumer, 0u, 0u, 0u, &l2);
    m3sh_check(&r, "acquire_2", err == LV_OK && l2.lease_id != l1.lease_id,
               "err=%s", lvmps_err_name(err));
    memset(&si, 0, sizeof(si));
    (void)e.slots->get_slot(e.slots->ctx, slot_id, &si, &e.diag);
    memset(&b, 0, sizeof(b));
    (void)e.slots->get_binding(e.slots->ctx, slot_id, &b, &e.diag);
    m3sh_check(&r, "lease_count_two",
               si.lease_count == 2u && b.lease_count == 2u,
               "slot=%llu bind=%llu", (unsigned long long)si.lease_count,
               (unsigned long long)b.lease_count);
    {
        lv_slot_unbind_request ub;
        memset(&ub, 0, sizeof(ub));
        ub.struct_size = (uint32_t)sizeof(ub);
        ub.slot_id = slot_id;
        ub.op = m3sh_op(11u);
        ub.actor = other;
        err = e.slots->unbind(e.slots->ctx, &ub, &b, &e.diag);
        m3sh_check(&r, "unbind_live_lease_rejected",
                   err == LV_E_DRAINING && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_LEASE) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    err = e.slots->release(e.slots->ctx, &l1, &e.diag);
    m3sh_check(&r, "release_1", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = e.slots->release(e.slots->ctx, &l1, &e.diag);
    m3sh_check(&r, "double_release_rejected",
               err == LV_E_STALE_HANDLE && e.diag.detail != NULL &&
                   strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_LEASE) == 0,
               "err=%s detail=%s", lvmps_err_name(err),
               e.diag.detail ? e.diag.detail : "?");
    err = e.slots->release(e.slots->ctx, &l2, &e.diag);
    m3sh_check(&r, "release_2", err == LV_OK, "err=%s", lvmps_err_name(err));
    err = e.slots->stats(e.slots->ctx, &st, &e.diag);
    m3sh_check(&r, "stats_after_release",
               err == LV_OK && st.slots == 1u && st.bound_slots == 1u &&
                   st.acquires == 2u && st.releases == 2u &&
                   st.double_release_rejects >= 1u,
               "err=%s slots=%u acquires=%llu releases=%llu double=%llu",
               lvmps_err_name(err), st.slots,
               (unsigned long long)st.acquires,
               (unsigned long long)st.releases,
               (unsigned long long)st.double_release_rejects);

    {
        lv_slot_unbind_request ub;
        memset(&ub, 0, sizeof(ub));
        ub.struct_size = (uint32_t)sizeof(ub);
        ub.slot_id = slot_id;
        ub.expected_binding_gen = 1u;
        ub.op = m3sh_op(12u);
        ub.actor = other;
        memset(&b, 0, sizeof(b));
        err = e.slots->unbind(e.slots->ctx, &ub, &b, &e.diag);
        m3sh_check(&r, "unbind_ok",
                   err == LV_OK && b.state == (uint32_t)LV_SLOT_STATE_UNBOUND &&
                       b.provider_kind == 0u && b.provider.realm == 0u &&
                       b.binding_gen == 1u,
                   "err=%s state=%u kind=%u gen=%llu", lvmps_err_name(err),
                   b.state, b.provider_kind,
                   (unsigned long long)b.binding_gen);
    }
    {
        lv_slot_binding rb;
        memset(&rb, 0, sizeof(rb));
        err = e.slots->resolve(e.slots->ctx, M3SH_REALM, "svc.lifecycle", &rb,
                               &e.diag);
        m3sh_check(&r, "resolve_unbound_not_ready",
                   err == LV_E_NOT_READY && e.diag.reason == LV_REASON_NOT_READY,
                   "err=%s", lvmps_err_name(err));
    }
    {
        lv_slot_bind_spec bs;
        memset(&bs, 0, sizeof(bs));
        bs.struct_size = (uint32_t)sizeof(bs);
        bs.slot_id = slot_id;
        bs.provider = other;
        bs.provider_kind = (uint32_t)LV_PROVIDER_DIRECT;
        bs.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        bs.protocol_version = 1u;
        bs.content_hash = 2u;
        bs.interface_hash = 3u;
        bs.expected_slot_epoch = 1u;
        bs.op = m3sh_op(13u);
        memset(&b, 0, sizeof(b));
        err = e.slots->bind(e.slots->ctx, &bs, &b, &e.diag);
        m3sh_check(&r, "reuse_ok",
                   err == LV_OK &&
                       b.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                       b.slot_epoch == 2u && b.binding_gen == 2u &&
                       m3sh_cell_eq(b.provider, other),
                   "err=%s epoch=%llu gen=%llu", lvmps_err_name(err),
                   (unsigned long long)b.slot_epoch,
                   (unsigned long long)b.binding_gen);
    }
    {
        lv_slot_lease oldlease;
        memset(&oldlease, 0, sizeof(oldlease));
        err = m3sh_acquire(&e, slot_id, consumer, 0u, 1u, 0u, &oldlease);
        m3sh_check(&r, "stale_gen_acquire_rejected",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.reason == LV_REASON_BINDING_STALE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BINDING) == 0 &&
                       oldlease.lease_id == 0u,
                   "err=%s lid=%llu", lvmps_err_name(err),
                   (unsigned long long)oldlease.lease_id);
        err = m3sh_acquire(&e, slot_id, consumer, 0u, 2u, 0u, &oldlease);
        m3sh_check(&r, "current_gen_acquire_ok",
                   err == LV_OK && oldlease.binding_gen == 2u,
                   "err=%s", lvmps_err_name(err));
        if (err == LV_OK) {
            (void)e.slots->release(e.slots->ctx, &oldlease, &e.diag);
        }
    }
    {
        lv_slot_unbind_request ub;
        lv_slot_bind_spec bs;
        memset(&ub, 0, sizeof(ub));
        ub.struct_size = (uint32_t)sizeof(ub);
        ub.slot_id = slot_id;
        ub.op = m3sh_op(14u);
        ub.actor = other;
        memset(&b, 0, sizeof(b));
        err = e.slots->unbind(e.slots->ctx, &ub, &b, &e.diag);
        m3sh_check(&r, "unbind_second_ok",
                   err == LV_OK &&
                       b.state == (uint32_t)LV_SLOT_STATE_UNBOUND &&
                       b.slot_epoch == 2u && b.binding_gen == 2u,
                   "err=%s epoch=%llu gen=%llu", lvmps_err_name(err),
                   (unsigned long long)b.slot_epoch,
                   (unsigned long long)b.binding_gen);
        memset(&bs, 0, sizeof(bs));
        bs.struct_size = (uint32_t)sizeof(bs);
        bs.slot_id = slot_id;
        bs.provider = provider;
        bs.provider_kind = (uint32_t)LV_PROVIDER_DIRECT;
        bs.handover_class = (uint32_t)LV_PROTOCOL_HANDOVER_STATELESS;
        bs.protocol_version = 1u;
        bs.content_hash = 2u;
        bs.interface_hash = 3u;
        bs.expected_slot_epoch = 1u;
        bs.op = m3sh_op(15u);
        memset(&b, 0, sizeof(b));
        err = e.slots->bind(e.slots->ctx, &bs, &b, &e.diag);
        m3sh_check(&r, "reuse_stale_epoch_rejected",
                   err == LV_E_STALE_HANDLE &&
                       e.diag.reason == LV_REASON_BINDING_STALE &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_BINDING) == 0,
                   "err=%s reason=%s", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason));
        bs.expected_slot_epoch = 2u;
        bs.op = m3sh_op(16u);
        memset(&b, 0, sizeof(b));
        err = e.slots->bind(e.slots->ctx, &bs, &b, &e.diag);
        m3sh_check(&r, "reuse_second_ok",
                   err == LV_OK &&
                       b.state == (uint32_t)LV_SLOT_STATE_BOUND &&
                       b.slot_epoch == 3u && b.binding_gen == 3u &&
                       m3sh_cell_eq(b.provider, provider),
                   "err=%s epoch=%llu gen=%llu", lvmps_err_name(err),
                   (unsigned long long)b.slot_epoch,
                   (unsigned long long)b.binding_gen);
    }
    {
        lv_slot_info list[4];
        memset(list, 0, sizeof(list));
        err = e.slots->list_slots(e.slots->ctx, M3SH_REALM, list, 4u, &count,
                                  &e.diag);
        m3sh_check(&r, "list_ok",
                   err == LV_OK && count == 1u &&
                       list[0].slot_id == slot_id &&
                       list[0].slot_epoch == 3u && list[0].binding_gen == 3u,
                   "err=%s count=%zu", lvmps_err_name(err), count);
        count = 0u;
        memset(&list[0], 0, sizeof(list[0]));
        err = e.slots->list_slots(e.slots->ctx, M3SH_REALM, list, 0u, &count,
                                  &e.diag);
        m3sh_check(&r, "list_short_capacity",
                   err == LV_E_ARENA_FULL && count == 1u &&
                       e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_CAPACITY) == 0,
                   "err=%s count=%zu", lvmps_err_name(err), count);
        err = e.slots->list_slots(e.slots->ctx, 0u, list, 4u, &count, &e.diag);
        m3sh_check(&r, "list_all_realms", err == LV_OK && count == 1u,
                   "err=%s count=%zu", lvmps_err_name(err), count);
    }
    {
        lv_slot_info unknown;
        memset(&unknown, 0, sizeof(unknown));
        err = e.slots->get_slot(e.slots->ctx, 999u, &unknown, &e.diag);
        m3sh_check(&r, "get_unknown_slot",
                   err == LV_E_STALE_HANDLE && e.diag.detail != NULL &&
                       strcmp(e.diag.detail, LVMPS_DETAIL_SLOT_UNKNOWN) == 0,
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "?");
    }
    memset(&st, 0, sizeof(st));
    err = e.slots->stats(e.slots->ctx, &st, &e.diag);
    ok = err == LV_OK && st.slots == 1u && st.bound_slots == 1u &&
         st.unbinds == 2u && st.binds == 3u &&
         st.stale_binding_rejects >= 2u && st.state_rejects >= 3u;
    m3sh_check(&r, "stats_final", ok,
               "err=%s binds=%llu unbinds=%llu stale=%llu state=%llu",
               lvmps_err_name(err), (unsigned long long)st.binds,
               (unsigned long long)st.unbinds,
               (unsigned long long)st.stale_binding_rejects,
               (unsigned long long)st.state_rejects);
    m3sh_stop(&e);
    return m3sh_finish(&r, "m3_slots_lifecycle_test");
}

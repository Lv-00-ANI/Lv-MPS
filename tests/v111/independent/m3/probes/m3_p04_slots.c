/* M3-P04 slots five states / lease / stable broker / identity-sensitive
 * (EU4; MPS-10/11/25/26). Independent public-ABI probe. Oracle: O4, D13
 * 10.1/10.3/10.5, frozen public headers.
 */
#include "m3_build.h"

#include <stdio.h>
#include <string.h>

static m3_fixture g_fx;
static m3_services g_svc;
static lv_cell_id g_prov1, g_prov2, g_consumer, g_broker, g_backend1, g_backend2, g_actor;
static uint64_t g_slot1, g_slot2;
static lv_diag *g_diagp;

static int rej(lv_err err, lv_reason rs, lv_err e, lv_reason r) {
    return err == e && (r == LV_REASON_NONE || rs == r);
}
static int tok(const lv_diag *d, const char *t) {
    return d->detail != NULL && strncmp(d->detail, t, strlen(t)) == 0;
}
static lv_op_id op(void) {
    lv_op_id o;
    m3_op(&g_fx, &o);
    return o;
}

static lv_err create_slot(const char *key, const char *proto, uint64_t *out) {
    lv_slot_spec ss;
    memset(g_diagp, 0, sizeof(*g_diagp));
    m3_slot_spec_init(&ss, M3_FX_REALM, key, proto);
    return g_svc.slots->create_slot(g_svc.slots->ctx, &ss, out, g_diagp);
}
static lv_err bind_slot(uint64_t slot, lv_cell_id prov, uint32_t kind,
                        uint64_t expected_epoch, lv_slot_binding *out) {
    lv_slot_bind_spec bs;
    memset(g_diagp, 0, sizeof(*g_diagp));
    m3_slot_bind_init(&bs, slot, prov, kind, LV_PROTOCOL_HANDOVER_STATELESS, 1u,
                      0x1111ull, 0x2222ull, expected_epoch, op(), g_actor);
    memset(out, 0, sizeof(*out));
    return g_svc.slots->bind(g_svc.slots->ctx, &bs, out, g_diagp);
}
static lv_err acquire(uint64_t slot, uint64_t expected_gen, uint64_t expect_hash,
                      lv_cell_id required_prov, uint32_t flags,
                      uint64_t required_backend_gen, lv_slot_lease *out) {
    lv_slot_acquire_request r;
    memset(g_diagp, 0, sizeof(*g_diagp));
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.flags = flags;
    r.slot_id = slot;
    r.consumer = g_consumer;
    r.expected_binding_gen = expected_gen;
    r.required_provider = required_prov;
    r.expected_content_hash = expect_hash;
    r.required_backend_gen = required_backend_gen;
    memset(out, 0, sizeof(*out));
    return g_svc.slots->acquire(g_svc.slots->ctx, &r, out, g_diagp);
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    lv_slot_binding b;
    lv_slot_lease l1, l2, l3;
    lv_slot_info si;
    m3_init(&ctx, "M3-P04", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
    g_diagp = &diag;
    lvmps_diag_clear(&diag);

    err = m3_fx_start(&g_fx, m3_plugin_dir(), &diag);
    m3_check(&ctx, "boot_initial_group_committed", err == LV_OK, "start err=%u (%s) %s",
             err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    err = m3_svc_load(&g_fx, &g_svc, &diag);
    m3_check(&ctx, "m3_kernel_plugins_loaded_and_ops_resolved", err == LV_OK,
             "load err=%u (%s) %s", err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) {
        m3_blocked(&ctx, "m3_services_available", "M3 ops not available: %s",
                   diag.detail ? diag.detail : "unknown");
        return m3_finish(&ctx);
    }
    err = m3_svc_cfg_slots(&g_svc, &diag);
    m3_check(&ctx, "slots_configured", err == LV_OK, "cfg err=%u (%s) %s", err,
             lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_prov1);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_prov2);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_consumer);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_broker);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_backend1);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_backend2);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 4u, 1000u, &g_actor);
    m3_check(&ctx, "probe_cells_created", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* ---- S1: create slot, initial state EMPTY, lookups ---- */
    err = create_slot("m3v.svc.direct", "m3v.p04.proto", &g_slot1);
    rs = diag.reason;
    m3_check(&ctx, "slot_created_empty", err == LV_OK && g_slot1 != 0u,
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    memset(&si, 0, sizeof(si));
    err = g_svc.slots->get_slot(g_svc.slots->ctx, g_slot1, &si, &diag);
    m3_check(&ctx, "fresh_slot_state_empty_zero_binding_gen",
             err == LV_OK && si.state == LV_SLOT_STATE_EMPTY && si.binding_gen == 0u &&
             si.slot_epoch != 0u && si.realm == M3_FX_REALM,
             "err=%u state=%u gen=%llu epoch=%llu", err, si.state,
             (unsigned long long)si.binding_gen, (unsigned long long)si.slot_epoch);
    memset(&b, 0, sizeof(b));
    err = g_svc.slots->get_binding(g_svc.slots->ctx, g_slot1, &b, &diag);
    m3_check(&ctx, "get_binding_on_empty_slot_ok_state_reported",
             err == LV_OK && b.state == LV_SLOT_STATE_EMPTY, "err=%u state=%u", err, b.state);
    memset(&b, 0, sizeof(b));
    err = g_svc.slots->resolve(g_svc.slots->ctx, M3_FX_REALM, "m3v.svc.direct", &b, &diag);
    rs = diag.reason;
    m3_check(&ctx, "resolve_on_empty_slot_rejected_not_ready",
             rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "slot.state"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    err = acquire(g_slot1, 0u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l1);
    rs = diag.reason;
    m3_check(&ctx, "acquire_on_empty_slot_rejected_not_ready",
             rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "slot.state"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    /* duplicate slot */
    {
        uint64_t dup = 0;
        err = create_slot("m3v.svc.direct", "m3v.p04.proto", &dup);
        rs = diag.reason;
        m3_check(&ctx, "duplicate_slot_realm_key_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH) &&
                 tok(&diag, "slot.duplicate"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }
    /* unknown resolve by realm/key */
    memset(&b, 0, sizeof(b));
    err = g_svc.slots->resolve(g_svc.slots->ctx, M3_FX_REALM, "m3v.nosuch", &b, &diag);
    rs = diag.reason;
    m3_check(&ctx, "resolve_unknown_key_rejected",
             rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
             tok(&diag, "slot.unknown"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");

    /* ---- S2: bind, resolve, acquire, stale checks ---- */
    memset(&b, 0, sizeof(b));
    err = bind_slot(g_slot1, g_prov1, LV_PROVIDER_DIRECT, 0u, &b);
    rs = diag.reason;
    m3_check(&ctx, "direct_bind_publishes_bound_binding_gen_1",
             err == LV_OK && b.state == LV_SLOT_STATE_BOUND &&
             b.binding_gen == 1u && b.provider.instance == g_prov1.instance &&
             b.provider_kind == LV_PROVIDER_DIRECT,
             "err=%u (%s) reason=%d state=%u gen=%llu provider=%llu detail=%s", err,
             lvmps_err_name(err), (int)rs, b.state, (unsigned long long)b.binding_gen,
             (unsigned long long)b.provider.instance, diag.detail ? diag.detail : "");
    memset(&b, 0, sizeof(b));
    err = g_svc.slots->resolve(g_svc.slots->ctx, M3_FX_REALM, "m3v.svc.direct", &b, &diag);
    m3_check(&ctx, "resolve_by_realm_key_returns_bound_provider",
             err == LV_OK && b.state == LV_SLOT_STATE_BOUND &&
             b.provider.instance == g_prov1.instance && b.binding_gen == 1u,
             "err=%u state=%u provider=%llu", err, b.state,
             (unsigned long long)b.provider.instance);
    /* bind on BOUND rejected */
    {
        lv_slot_binding b2;
        err = bind_slot(g_slot1, g_prov2, LV_PROVIDER_DIRECT, 0u, &b2);
        rs = diag.reason;
        m3_check(&ctx, "bind_on_bound_slot_rejected_draining",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) && tok(&diag, "slot.state"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }
    memset(&l1, 0, sizeof(l1));
    err = acquire(g_slot1, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l1);
    rs = diag.reason;
    m3_check(&ctx, "acquire_returns_lease_pinned_to_binding_gen",
             err == LV_OK && l1.binding_gen == 1u && l1.provider.instance == g_prov1.instance &&
             l1.consumer.instance == g_consumer.instance && l1.lease_id != 0u &&
             l1.backend.instance == 0u && l1.backend_gen == 0u,
             "err=%u (%s) reason=%d gen=%llu lease=%llu detail=%s", err,
             lvmps_err_name(err), (int)rs, (unsigned long long)l1.binding_gen,
             (unsigned long long)l1.lease_id, diag.detail ? diag.detail : "");
    memset(&b, 0, sizeof(b));
    err = g_svc.slots->get_binding(g_svc.slots->ctx, g_slot1, &b, &diag);
    m3_check(&ctx, "binding_lease_count_reflects_live_lease", err == LV_OK && b.lease_count == 1u,
             "err=%u leases=%llu", err, (unsigned long long)b.lease_count);
    /* stale expected binding gen */
    err = acquire(g_slot1, 99u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l2);
    rs = diag.reason;
    m3_check(&ctx, "acquire_stale_expected_binding_gen_rejected",
             rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE) &&
             tok(&diag, "slot.binding"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    /* expected content hash mismatch */
    err = acquire(g_slot1, 1u, 0xdeadbeefull, (lv_cell_id){0, 0, 0}, 0u, 0u, &l2);
    rs = diag.reason;
    m3_check(&ctx, "acquire_expected_content_hash_mismatch_rejected",
             rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_NONE) && tok(&diag, "slot.protocol"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    /* required provider mismatch */
    err = acquire(g_slot1, 1u, 0u, g_prov2, 0u, 0u, &l2);
    rs = diag.reason;
    m3_check(&ctx, "acquire_required_provider_mismatch_rejected",
             rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_NONE) && tok(&diag, "slot.provider"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    /* unknown slot acquire */
    err = acquire(0xFEEDFACEull, 0u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l2);
    rs = diag.reason;
    m3_check(&ctx, "acquire_unknown_slot_rejected",
             rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_NONE) && tok(&diag, "slot.unknown"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");

    /* ---- S3: lease release semantics, unbind with live lease, epoch reuse ---- */
    memset(&l2, 0, sizeof(l2));
    err = acquire(g_slot1, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l2);
    m3_check(&ctx, "second_lease_acquired", err == LV_OK && l2.lease_id != l1.lease_id,
             "err=%u", err);
    err = g_svc.slots->release(g_svc.slots->ctx, &l1, &diag);
    m3_check(&ctx, "lease_release_ok", err == LV_OK, "err=%u", err);
    err = g_svc.slots->release(g_svc.slots->ctx, &l1, &diag);
    rs = diag.reason;
    m3_check(&ctx, "duplicate_lease_release_rejected",
             rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_NONE) && tok(&diag, "slot.lease"),
             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
             diag.detail ? diag.detail : "");
    /* unbind with live lease l2 rejected */
    {
        lv_slot_unbind_request ub;
        memset(&ub, 0, sizeof(ub));
        ub.struct_size = (uint32_t)sizeof(ub);
        ub.slot_id = g_slot1;
        ub.expected_binding_gen = 1u;
        ub.op = op();
        ub.actor = g_actor;
        ub.evidence = m3_evidence();
        memset(&b, 0, sizeof(b));
        err = g_svc.slots->unbind(g_svc.slots->ctx, &ub, &b, &diag);
        rs = diag.reason;
        m3_check(&ctx, "unbind_with_live_lease_rejected_draining",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) && tok(&diag, "slot.lease"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        err = g_svc.slots->release(g_svc.slots->ctx, &l2, &diag);
        m3_check(&ctx, "remaining_lease_released", err == LV_OK, "err=%u", err);
        /* stale expected binding gen on unbind */
        ub.expected_binding_gen = 9u;
        err = g_svc.slots->unbind(g_svc.slots->ctx, &ub, &b, &diag);
        rs = diag.reason;
        m3_check(&ctx, "unbind_stale_expected_gen_rejected",
                 rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE) &&
                 tok(&diag, "slot.binding"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* valid unbind */
        ub.expected_binding_gen = 1u;
        memset(&b, 0, sizeof(b));
        err = g_svc.slots->unbind(g_svc.slots->ctx, &ub, &b, &diag);
        rs = diag.reason;
        m3_check(&ctx, "unbind_after_leases_zero_unbound",
                 err == LV_OK && b.state == LV_SLOT_STATE_UNBOUND,
                 "err=%u (%s) reason=%d state=%u detail=%s", err, lvmps_err_name(err),
                 (int)rs, b.state, diag.detail ? diag.detail : "");
    }
    /* resolve on UNBOUND rejected; old binding_gen acquire rejected */
    memset(&b, 0, sizeof(b));
    err = g_svc.slots->resolve(g_svc.slots->ctx, M3_FX_REALM, "m3v.svc.direct", &b, &diag);
    m3_check(&ctx, "resolve_on_unbound_slot_rejected_not_ready",
             err == LV_E_NOT_READY && tok(&diag, "slot.state"),
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    err = acquire(g_slot1, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l3);
    m3_check(&ctx, "acquire_old_binding_gen_after_unbind_rejected",
             err == LV_E_NOT_READY && tok(&diag, "slot.state"),
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    /* stale expected epoch on rebind, then valid rebind advances epoch and gen */
    {
        lv_slot_binding b2;
        uint64_t old_epoch = 0;
        memset(&si, 0, sizeof(si));
        g_svc.slots->get_slot(g_svc.slots->ctx, g_slot1, &si, &diag);
        old_epoch = si.slot_epoch;
        err = bind_slot(g_slot1, g_prov2, LV_PROVIDER_DIRECT, 99u, &b2);
        rs = diag.reason;
        m3_check(&ctx, "rebind_stale_expected_epoch_rejected",
                 rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE) &&
                 tok(&diag, "slot.binding"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        memset(&b2, 0, sizeof(b2));
        err = bind_slot(g_slot1, g_prov2, LV_PROVIDER_DIRECT, old_epoch, &b2);
        m3_check(&ctx, "rebind_advances_slot_epoch_and_binding_gen",
                 err == LV_OK && b2.slot_epoch > old_epoch && b2.binding_gen == 2u &&
                 b2.provider.instance == g_prov2.instance && b2.state == LV_SLOT_STATE_BOUND,
                 "err=%u (%s) epoch=%llu (was %llu) gen=%llu provider=%llu", err,
                 lvmps_err_name(err), (unsigned long long)b2.slot_epoch,
                 (unsigned long long)old_epoch, (unsigned long long)b2.binding_gen,
                 (unsigned long long)b2.provider.instance);
        /* acquire with old gen=1 rejected; current gen=2 ok */
        err = acquire(g_slot1, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l3);
        m3_check(&ctx, "acquire_previous_binding_gen_rejected",
                 err == LV_E_STALE_HANDLE && tok(&diag, "slot.binding"), "err=%u", err);
        memset(&l3, 0, sizeof(l3));
        err = acquire(g_slot1, 2u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l3);
        m3_check(&ctx, "acquire_new_binding_gen_ok", err == LV_OK && l3.binding_gen == 2u,
                 "err=%u gen=%llu", err, (unsigned long long)l3.binding_gen);
        g_svc.slots->release(g_svc.slots->ctx, &l3, &diag);
    }
    /* cross-realm resolve: same key in another realm is not returned */
    memset(&b, 0, sizeof(b));
    err = g_svc.slots->resolve(g_svc.slots->ctx, 0x4D335202ull, "m3v.svc.direct", &b, &diag);
    m3_check(&ctx, "resolve_in_other_realm_does_not_match",
             err == LV_E_OUT_OF_SCOPE && tok(&diag, "slot.unknown"),
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");

    /* ---- S4: stable broker backends, backend_gen vs binding_gen, identity sensitivity ---- */
    {
        lv_broker_backend_spec bs;
        lv_broker_backend_record br;
        lv_broker_select_request sel;
        lv_broker_current cur;
        lv_broker_remove_request rm;
        uint64_t bg1 = 0, bg2 = 0, bg3 = 0;
        err = create_slot("m3v.svc.broker", "m3v.p04.proto", &g_slot2);
        m3_check(&ctx, "broker_slot_created", err == LV_OK, "err=%u", err);
        memset(&b, 0, sizeof(b));
        err = bind_slot(g_slot2, g_broker, LV_PROVIDER_BROKER, 0u, &b);
        m3_check(&ctx, "broker_slot_bound_binding_gen_1",
                 err == LV_OK && b.provider_kind == LV_PROVIDER_BROKER &&
                 b.binding_gen == 1u, "err=%u kind=%u gen=%llu", err, b.provider_kind,
                 (unsigned long long)b.binding_gen);
        memset(&l1, 0, sizeof(l1));
        err = acquire(g_slot2, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l1);
        rs = diag.reason;
        m3_check(&ctx, "acquire_broker_without_current_backend_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "slot.broker"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* add backend1 (not current yet) */
        memset(&bs, 0, sizeof(bs));
        bs.struct_size = (uint32_t)sizeof(bs);
        bs.broker = g_broker; bs.backend = g_backend1;
        bs.protocol_version = 1u; bs.content_hash = 0x1111ull;
        bs.op = op(); bs.actor = g_actor; bs.evidence = m3_evidence();
        memset(&br, 0, sizeof(br));
        err = g_svc.slots->broker_add_backend(g_svc.slots->ctx, &bs, &br, &diag);
        bg1 = br.backend_gen;
        m3_check(&ctx, "broker_add_backend_registers_not_current",
                 err == LV_OK && bg1 >= 1u, "err=%u (%s) gen=%llu detail=%s", err,
                 lvmps_err_name(err), (unsigned long long)bg1,
                 diag.detail ? diag.detail : "");
        /* duplicate add rejected */
        err = g_svc.slots->broker_add_backend(g_svc.slots->ctx, &bs, &br, &diag);
        rs = diag.reason;
        m3_check(&ctx, "broker_duplicate_backend_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH) &&
                 tok(&diag, "slot.broker"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* still no current */
        err = acquire(g_slot2, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l1);
        m3_check(&ctx, "acquire_broker_after_add_without_select_rejected",
                 err == LV_E_NOT_READY && tok(&diag, "slot.broker"), "err=%u", err);
        /* select backend1 -> current */
        memset(&sel, 0, sizeof(sel));
        sel.struct_size = (uint32_t)sizeof(sel);
        sel.broker = g_broker; sel.protocol_version = 1u; sel.content_hash = 0x1111ull;
        sel.backend = g_backend1; sel.op = op(); sel.actor = g_actor; sel.evidence = m3_evidence();
        memset(&cur, 0, sizeof(cur));
        err = g_svc.slots->broker_select(g_svc.slots->ctx, &sel, &cur, &diag);
        bg2 = cur.backend_gen;
        m3_check(&ctx, "broker_select_sets_current_and_advances_backend_gen",
                 err == LV_OK && cur.state == 1u &&
                 cur.backend.instance == g_backend1.instance && bg2 > bg1,
                 "err=%u state=%u backend=%llu gen=%llu (was %llu)", err, cur.state,
                 (unsigned long long)cur.backend.instance,
                 (unsigned long long)bg2, (unsigned long long)bg1);
        /* non-sensitive acquire: backend hidden, binding_gen unchanged */
        memset(&l1, 0, sizeof(l1));
        err = acquire(g_slot2, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, 0u, &l1);
        m3_check(&ctx, "nonsensitive_acquire_hides_backend_keeps_binding_gen",
                 err == LV_OK && l1.binding_gen == 1u && l1.provider.instance == g_broker.instance &&
                 l1.backend.instance == 0u && l1.backend_gen == 0u,
                 "err=%u binding_gen=%llu backend=%llu backend_gen=%llu", err,
                 (unsigned long long)l1.binding_gen,
                 (unsigned long long)l1.backend.instance,
                 (unsigned long long)l1.backend_gen);
        /* identity-sensitive acquire pins backend */
        memset(&l2, 0, sizeof(l2));
        err = acquire(g_slot2, 1u, 0u, (lv_cell_id){0, 0, 0}, LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE,
                      0u, &l2);
        m3_check(&ctx, "identity_sensitive_acquire_pins_backend_and_backend_gen",
                 err == LV_OK && l2.backend.instance == g_backend1.instance &&
                 l2.backend_gen == bg2 && l2.binding_gen == 1u,
                 "err=%u backend=%llu backend_gen=%llu (want %llu) binding_gen=%llu", err,
                 (unsigned long long)l2.backend.instance,
                 (unsigned long long)l2.backend_gen, (unsigned long long)bg2,
                 (unsigned long long)l2.binding_gen);
        /* add backend2 -> backend_gen advances, binding_gen unchanged */
        memset(&bs, 0, sizeof(bs));
        bs.struct_size = (uint32_t)sizeof(bs);
        bs.broker = g_broker; bs.backend = g_backend2;
        bs.protocol_version = 1u; bs.content_hash = 0x1111ull;
        bs.op = op(); bs.actor = g_actor; bs.evidence = m3_evidence();
        memset(&br, 0, sizeof(br));
        err = g_svc.slots->broker_add_backend(g_svc.slots->ctx, &bs, &br, &diag);
        bg3 = br.backend_gen;
        memset(&b, 0, sizeof(b));
        g_svc.slots->get_binding(g_svc.slots->ctx, g_slot2, &b, &diag);
        m3_check(&ctx, "broker_backend_add_advances_backend_gen_not_binding_gen",
                 err == LV_OK && bg3 > bg2 && b.binding_gen == 1u,
                 "err=%u backend_gen=%llu (was %llu) binding_gen=%llu", err,
                 (unsigned long long)bg3, (unsigned long long)bg2,
                 (unsigned long long)b.binding_gen);
        /* select backend2 -> backend_gen advances; identity consumer sees new backend */
        memset(&sel, 0, sizeof(sel));
        sel.struct_size = (uint32_t)sizeof(sel);
        sel.broker = g_broker; sel.protocol_version = 1u; sel.content_hash = 0x1111ull;
        sel.backend = g_backend2; sel.op = op(); sel.actor = g_actor; sel.evidence = m3_evidence();
        memset(&cur, 0, sizeof(cur));
        err = g_svc.slots->broker_select(g_svc.slots->ctx, &sel, &cur, &diag);
        uint64_t bg4 = cur.backend_gen;
        memset(&l3, 0, sizeof(l3));
        err = acquire(g_slot2, 1u, 0u, (lv_cell_id){0, 0, 0}, LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE,
                      0u, &l3);
        m3_check(&ctx, "identity_sensitive_acquire_observes_backend_switch",
                 err == LV_OK && bg4 > bg3 && l3.backend.instance == g_backend2.instance &&
                 l3.backend_gen == bg4, "err=%u bg4=%llu backend=%llu", err,
                 (unsigned long long)bg4, (unsigned long long)l3.backend.instance);
        /* old identity lease still pinned to backend1; removing pinned backend rejected */
        memset(&rm, 0, sizeof(rm));
        rm.struct_size = (uint32_t)sizeof(rm);
        rm.broker = g_broker; rm.protocol_version = 1u; rm.content_hash = 0x1111ull;
        rm.backend = g_backend1; rm.op = op(); rm.actor = g_actor; rm.evidence = m3_evidence();
        err = g_svc.slots->broker_remove_backend(g_svc.slots->ctx, &rm, &diag);
        rs = diag.reason;
        m3_check(&ctx, "broker_remove_backend_pinned_by_lease_rejected",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) && tok(&diag, "slot.broker"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        err = g_svc.slots->release(g_svc.slots->ctx, &l2, &diag);
        m3_check(&ctx, "old_identity_lease_released", err == LV_OK, "err=%u", err);
        err = g_svc.slots->broker_remove_backend(g_svc.slots->ctx, &rm, &diag);
        rs = diag.reason;
        m3_check(&ctx, "broker_remove_backend_after_unpin_succeeds",
                 err == LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
        /* required_backend_gen mismatch (old gen) rejected */
        err = acquire(g_slot2, 1u, 0u, (lv_cell_id){0, 0, 0}, 0u, bg4 + 100u, &l1);
        rs = diag.reason;
        m3_check(&ctx, "acquire_required_backend_gen_mismatch_rejected",
                 rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE) &&
                 tok(&diag, "slot.broker"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* cleanup leases */
        g_svc.slots->release(g_svc.slots->ctx, &l1, &diag);
        g_svc.slots->release(g_svc.slots->ctx, &l3, &diag);
        /* stale backend remove unknown */
        rm.backend = g_backend1;
        err = g_svc.slots->broker_remove_backend(g_svc.slots->ctx, &rm, &diag);
        m3_check(&ctx, "broker_remove_unknown_backend_rejected",
                 err == LV_E_STALE_HANDLE && tok(&diag, "slot.broker"), "err=%u", err);
    }

    /* ---- S5: list and stats ---- */
    {
        lv_slot_info rows[8];
        size_t cnt = 0;
        lv_slots_stats st;
        memset(rows, 0, sizeof(rows));
        err = g_svc.slots->list_slots(g_svc.slots->ctx, M3_FX_REALM, rows, 8u, &cnt, &diag);
        m3_check(&ctx, "list_slots_returns_created_slots", err == LV_OK && cnt == 2u,
                 "err=%u count=%zu", err, cnt);
        memset(rows, 0, sizeof(rows));
        err = g_svc.slots->list_slots(g_svc.slots->ctx, M3_FX_REALM, rows, 1u, &cnt, &diag);
        m3_check(&ctx, "list_slots_short_buffer_arena_full_with_total",
                 err == LV_E_ARENA_FULL && cnt == 2u, "err=%u count=%zu", err, cnt);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.slots->stats(g_svc.slots->ctx, &st, &diag);
        m3_check(&ctx, "slots_stats_nonzero_and_reject_counters",
                 err == LV_OK && st.slots == 2u && st.binds >= 3u && st.acquires >= 5u &&
                 st.releases >= 4u && st.double_release_rejects >= 1u &&
                 st.stale_binding_rejects >= 3u && st.state_rejects >= 1u &&
                 st.backend_adds >= 2u && st.backend_switches >= 2u,
                 "err=%u slots=%u binds=%llu acq=%llu rel=%llu dbl=%llu stale=%llu state=%llu badd=%llu bsw=%llu",
                 err, st.slots, (unsigned long long)st.binds,
                 (unsigned long long)st.acquires, (unsigned long long)st.releases,
                 (unsigned long long)st.double_release_rejects,
                 (unsigned long long)st.stale_binding_rejects, (unsigned long long)st.state_rejects,
                 (unsigned long long)st.backend_adds, (unsigned long long)st.backend_switches);
    }
    /* args errors */
    {
        uint64_t id = 0;
        err = create_slot("", "m3v.p04.proto", &id);
        m3_check(&ctx, "create_slot_empty_key_rejected",
                 err == LV_E_INTERNAL && tok(&diag, "slot.args"), "err=%u (%s) detail=%s",
                 err, lvmps_err_name(err), diag.detail ? diag.detail : "");
    }
    return m3_finish(&ctx);
}

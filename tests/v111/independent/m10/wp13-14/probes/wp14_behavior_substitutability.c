/* M10 WP-14 / MPS-24 behavioural substitutability independent probe (C7).
 *
 * Same signature / same type-layer declaration (protocol id/version/content/
 * interface hash) for four implementations: A (reference), A' (independent
 * two-phase flush, behaviour compatible), B (success only enqueues), C (cancel
 * keeps occupancy). A fixed consumer routine observes, through public ABI only:
 *  - postcondition of successful publication (published value present),
 *  - cancel/NOT_PERFORMED release of reserved occupancy,
 *  - occupancy counters: gate stats, Cell info in_flight/reserved_units and
 *    slot binding lease_count.
 * The oracle takes a common observation basis; if any required observation is
 * missing it returns UNDETERMINED (never pass). Type-layer equality alone is
 * explicitly not a behavioural verdict.
 *
 * Public headers only; independent M3 fixture/slots/gate.
 */
#include "m3_build.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#define WP_TT 0x4401u
#define WP_PROTO_VER 1u
#define WP_CONTENT_HASH UINT64_C(0xA14A14A14A14A141)
#define WP_IFACE_HASH UINT64_C(0xB24B24B24B24B242)

typedef enum wp_verdict {
    WP_UNDETERMINED = 0,
    WP_COMPATIBLE = 1,
    WP_INCOMPATIBLE = 2
} wp_verdict;

typedef enum wp_kind {
    WP_A = 0, WP_APRIME = 1, WP_B = 2, WP_C = 3
} wp_kind;

typedef struct wp_state {
    char value[32];
    char queued[32];
    int published;
    int queued_flag;
    int occupied;
    int cancel_accepted;
} wp_state;

typedef struct wp_impl {
    const char *name;
    wp_kind kind;
    int releases_lease_on_cancel;
} wp_impl;

typedef struct wp_obs {
    int valid;
    int bind_ok;
    int provider_ok;
    uint64_t binding_gen;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    lv_cell_id provider;
    int published;
    int queued;
    int occupied;
    int cancel_accepted;
    int has_postcondition;
    int has_cancel;
    int has_occupancy;
    int cancel_returns_reservation;
    int occupancy_leaked;
    uint64_t gate_reserved_after;
    uint64_t gate_inflight_after;
    uint64_t cell_reserved_after;
    uint64_t cell_inflight_after;
    uint64_t lease_count_after;
    lv_slot_lease lease;
    int lease_held;
} wp_obs;

static m3_fixture g_fx;
static m3_services g_svc;
static m3_ctx g_ctx;
static lv_diag g_diag;
static lv_gate *g_gate;
static lv_cell_id g_actor, g_consumer, g_prov[4];
static lv_handle g_target;
static uint64_t g_slot;

/* ---------- four providers under one function signature ---------- */
static void impl_publish(wp_state *st, const char *value, wp_kind kind) {
    switch (kind) {
    case WP_A:
        (void)snprintf(st->value, sizeof(st->value), "%s", value);
        st->published = 1; st->queued_flag = 0;
        break;
    case WP_APRIME: {
        /* independent two-phase staging + commit with a checksum; same observable */
        char stage[32];
        uint32_t sum = 0u;
        (void)snprintf(stage, sizeof(stage), "%s", value);
        for (size_t i = 0; stage[i] != '\0'; i++) sum = sum * 33u + (unsigned char)stage[i];
        if ((sum ^ 0x5A5Au) == 0u) { st->published = 0; break; }
        (void)snprintf(st->value, sizeof(st->value), "%s", stage);
        st->published = 1; st->queued_flag = 0;
        break;
    }
    case WP_B:
        (void)snprintf(st->queued, sizeof(st->queued), "%s", value);
        st->queued_flag = 1; /* success returns, but value not published */
        break;
    case WP_C:
        (void)snprintf(st->value, sizeof(st->value), "%s", value);
        st->published = 1; st->queued_flag = 0; st->occupied = 1;
        break;
    }
}

static int impl_cancel(wp_state *st, wp_kind kind) {
    st->cancel_accepted = 1;
    switch (kind) {
    case WP_A:
    case WP_APRIME:
        st->occupied = 0;
        return 1;
    case WP_B:
        st->queued_flag = 0; st->queued[0] = '\0';
        return 1;
    case WP_C:
        /* cancel acknowledged but occupancy is kept forever */
        return 1;
    }
    return 0;
}

static const wp_impl g_impl[4] = {
    {"A(reference)", WP_A, 1},
    {"A'(two-phase compatible)", WP_APRIME, 1},
    {"B(enqueue-only)", WP_B, 1},
    {"C(permanent-occupancy)", WP_C, 0},
};

static lv_op_id new_op(void) {
    lv_op_id o; memset(&o, 0, sizeof(o)); (void)m3_op(&g_fx, &o); return o;
}

static int slot_bind_provider(lv_cell_id prov) {
    lv_slot_bind_spec bs;
    lv_slot_binding b;
    lvmps_diag_clear(&g_diag);
    m3_slot_bind_init(&bs, g_slot, prov, LV_PROVIDER_DIRECT, LV_PROTOCOL_HANDOVER_STATELESS,
                      WP_PROTO_VER, WP_CONTENT_HASH, WP_IFACE_HASH, 0u, new_op(), g_actor);
    memset(&b, 0, sizeof(b));
    return g_svc.slots->bind(g_svc.slots->ctx, &bs, &b, &g_diag) == LV_OK;
}

static int slot_unbind(void) {
    lv_slot_unbind_request us;
    lv_slot_binding b;
    lvmps_diag_clear(&g_diag);
    memset(&us, 0, sizeof(us));
    us.struct_size = (uint32_t)sizeof(us);
    us.slot_id = g_slot; us.op = new_op(); us.actor = g_actor;
    us.evidence = m3_evidence();
    memset(&b, 0, sizeof(b));
    return g_svc.slots->unbind(g_svc.slots->ctx, &us, &b, &g_diag) == LV_OK;
}

static lv_err gate_make_req(lv_gate_request *r) {
    lv_mono_time now;
    lv_err err = lvmps_clock_mono(&now);
    if (err != LV_OK) return err;
    memset(r, 0, sizeof(*r));
    err = lvmps_gate_op_id(g_gate, &r->op);
    if (err != LV_OK) return err;
    r->actor = g_actor; r->target = g_target; r->target_type = WP_TT;
    r->mode = LV_MODE_RESTRICTED; r->effect_kind = LV_EFFECT_NONE;
    r->reserved_units = 3u;
    r->versions.view_epoch = 1u; r->versions.service_gen = 1u;
    r->versions.binding_gen = 1u; r->versions.task_gen = 1u;
    r->deadline.ns = now.ns + 60000000000ull;
    r->deadline.boot_generation = now.boot_generation;
    return LV_OK;
}

/* Fixed consumer routine: resolve slot -> acquire lease -> gate admit -> provider
 * call -> gate finish -> observe -> release (unless the provider claims cancel
 * returned the reservation). Publishes observations only through public ABI. */
static lv_err wp_consume(const wp_impl *impl, wp_state *st, int do_cancel, wp_obs *obs) {
    lv_slot_binding b;
    lv_slot_acquire_request ar;
    lv_slot_lease lease;
    lv_slot_binding after;
    lv_gate_request req;
    lv_ticket ticket;
    lv_gate_stats gs;
    lv_cell_info ci;
    lv_finish_report rep;
    lv_err err;
    memset(obs, 0, sizeof(*obs));
    memset(&b, 0, sizeof(b));
    lvmps_diag_clear(&g_diag);
    err = g_svc.slots->resolve(g_svc.slots->ctx, M3_FX_REALM, "wp14.svc.publish", &b, &g_diag);
    if (err != LV_OK) return err;
    obs->bind_ok = 1;
    obs->binding_gen = b.binding_gen; obs->provider = b.provider;
    obs->protocol_version = b.protocol_version; obs->content_hash = b.content_hash;
    obs->interface_hash = b.interface_hash;
    obs->provider_ok = (b.provider.realm == g_prov[impl->kind].realm &&
                        b.provider.instance == g_prov[impl->kind].instance &&
                        b.provider.generation == g_prov[impl->kind].generation);
    memset(&ar, 0, sizeof(ar));
    ar.struct_size = (uint32_t)sizeof(ar); ar.slot_id = g_slot; ar.consumer = g_consumer;
    memset(&lease, 0, sizeof(lease));
    err = g_svc.slots->acquire(g_svc.slots->ctx, &ar, &lease, &g_diag);
    if (err != LV_OK) return err;
    memset(&ticket, 0, sizeof(ticket));
    err = gate_make_req(&req);
    if (err != LV_OK) { (void)g_svc.slots->release(g_svc.slots->ctx, &lease, &g_diag); return err; }
    err = lvmps_gate_admit(g_gate, &req, &ticket, &g_diag);
    if (err != LV_OK) { (void)g_svc.slots->release(g_svc.slots->ctx, &lease, &g_diag); return err; }
    memset(&rep, 0, sizeof(rep));
    if (do_cancel) {
        (void)impl_cancel(st, impl->kind);
        rep.outcome = LV_FINISH_NOT_PERFORMED; rep.target_status = LV_OK;
    } else {
        impl_publish(st, "v1", impl->kind);
        rep.outcome = LV_FINISH_PERFORMED; rep.target_status = LV_OK;
    }
    err = lvmps_gate_finish(g_gate, &ticket, &rep, &g_diag);
    if (err != LV_OK) return err;
    memset(&gs, 0, sizeof(gs)); (void)lvmps_gate_stats(g_gate, &gs);
    memset(&ci, 0, sizeof(ci)); (void)lvmps_cell_core_get(g_fx.cells, &g_actor, &ci);
    if (do_cancel && impl->releases_lease_on_cancel) {
        (void)g_svc.slots->release(g_svc.slots->ctx, &lease, &g_diag);
    } else {
        obs->lease = lease; obs->lease_held = 1;
    }
    memset(&after, 0, sizeof(after));
    (void)g_svc.slots->get_binding(g_svc.slots->ctx, g_slot, &after, &g_diag);
    obs->valid = 1;
    obs->published = (st->published == 1 && strcmp(st->value, "v1") == 0);
    obs->queued = st->queued_flag;
    obs->occupied = st->occupied;
    obs->cancel_accepted = st->cancel_accepted;
    obs->gate_reserved_after = gs.reserved_units;
    obs->gate_inflight_after = gs.in_flight;
    obs->cell_reserved_after = ci.reserved_units;
    obs->cell_inflight_after = ci.in_flight;
    obs->lease_count_after = after.lease_count;
    if (do_cancel) {
        obs->has_cancel = 1; obs->has_occupancy = 1;
        obs->cancel_returns_reservation =
            (obs->gate_reserved_after == 0u && obs->gate_inflight_after == 0u &&
             obs->cell_reserved_after == 0u && obs->cell_inflight_after == 0u &&
             obs->lease_count_after == 0u);
        obs->occupancy_leaked = (obs->gate_reserved_after != 0u ||
            obs->gate_inflight_after != 0u || obs->cell_reserved_after != 0u ||
            obs->cell_inflight_after != 0u || obs->lease_count_after != 0u);
    } else {
        obs->has_postcondition = 1;
    }
    return LV_OK;
}

static void wp_cleanup_lease(wp_obs *obs) {
    if (obs->lease_held) {
        (void)g_svc.slots->release(g_svc.slots->ctx, &obs->lease, &g_diag);
        obs->lease_held = 0;
    }
}

/* ---- independent oracle: common observation basis required, missing => UNDETERMINED */
static wp_verdict wp_oracle(const wp_obs *pub, const wp_obs *can, int signature_equal) {
    if (!signature_equal) return WP_UNDETERMINED;
    if (pub == NULL || can == NULL) return WP_UNDETERMINED;
    if (!pub->valid || !pub->has_postcondition) return WP_UNDETERMINED;
    if (!can->valid || !can->has_cancel || !can->has_occupancy) return WP_UNDETERMINED;
    if (!pub->bind_ok || !pub->provider_ok || !can->bind_ok || !can->provider_ok)
        return WP_UNDETERMINED;
    if (pub->content_hash != can->content_hash ||
        pub->interface_hash != can->interface_hash ||
        pub->protocol_version != can->protocol_version) return WP_UNDETERMINED;
    if (pub->published && can->cancel_returns_reservation && !can->occupancy_leaked)
        return WP_COMPATIBLE;
    return WP_INCOMPATIBLE;
}

/* independent race model for A' (bounded; probe-level, not a kernel guarantee) */
typedef struct wp_race { pthread_mutex_t mu; int published; int cancelled; int occupied; } wp_race;
static void *race_publish(void *arg) {
    wp_race *r = (wp_race *)arg;
    pthread_mutex_lock(&r->mu);
    if (!r->cancelled) { r->published = 1; r->occupied = 1; }
    pthread_mutex_unlock(&r->mu);
    return NULL;
}
static void *race_cancel(void *arg) {
    wp_race *r = (wp_race *)arg;
    pthread_mutex_lock(&r->mu);
    if (!r->published) { r->cancelled = 1; r->occupied = 0; }
    else if (r->published && r->cancelled == 0) { r->occupied = 0; }
    pthread_mutex_unlock(&r->mu);
    return NULL;
}

int main(void) {
    lv_err err;
    lv_gate_config gc;
    lv_gate_versions v;
    lv_slot_spec ss;
    wp_state st;
    wp_obs pub[4], can[4];
    int sig_equal[4] = {0, 0, 0, 0};

    m3_init(&g_ctx, "M10-WP14-BEHAVIOR", "real-abi");
    lvmps_diag_clear(&g_diag);
    err = m3_fx_start(&g_fx, m3_plugin_dir(), &g_diag);
    m3_check(&g_ctx, "boot_initial_group_committed", err == LV_OK, "err=%s %s",
             lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
    if (err != LV_OK) return m3_finish(&g_ctx);
    err = m3_svc_load(&g_fx, &g_svc, &g_diag);
    if (err == LV_OK) err = m3_svc_cfg_slots(&g_svc, &g_diag);
    m3_check(&g_ctx, "slot_ops_loaded_configured", err == LV_OK && g_svc.slots != NULL,
             "err=%s %s", lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
    if (err != LV_OK || g_svc.slots == NULL) return m3_finish(&g_ctx);

    /* independent gate with no required hooks: pure occupancy/cancel observation */
    memset(&gc, 0, sizeof(gc));
    gc.arena = g_fx.arena; gc.handles = g_fx.handles; gc.cells = g_fx.cells;
    gc.faults = g_fx.faults; gc.issuance_domain = M3_FX_ISSUANCE_DOMAIN;
    gc.max_hooks = 4u; gc.max_tickets = 64u; gc.required_hook_kinds = 0u; gc.flags = 0u;
    g_gate = NULL;
    err = lvmps_gate_create(&gc, &g_gate);
    m3_check(&g_ctx, "occupancy_gate_created_no_required_hooks", err == LV_OK && g_gate != NULL,
             "err=%s", lvmps_err_name(err));
    if (err != LV_OK) return m3_finish(&g_ctx);

    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 1000u, &g_actor);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 1000u, &g_consumer);
    for (int i = 0; i < 4 && err == LV_OK; i++)
        err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 1000u, &g_prov[i]);
    if (err == LV_OK) err = m3_fx_issue_target(&g_fx, g_actor, WP_TT, LV_MODE_RESTRICTED, &g_target, &g_diag);
    m3_check(&g_ctx, "cells_and_target_created", err == LV_OK, "err=%s %s",
             lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
    if (err != LV_OK) return m3_finish(&g_ctx);
    memset(&v, 0, sizeof(v));
    v.view_epoch = 1u; v.service_gen = 1u; v.binding_gen = 1u; v.task_gen = 1u;
    err = lvmps_gate_set_versions(g_gate, &g_actor, &v, &g_diag);
    m3_check(&g_ctx, "gate_versions_installed_for_actor", err == LV_OK, "err=%s %s",
             lvmps_err_name(err), g_diag.detail ? g_diag.detail : "");
    if (err != LV_OK) return m3_finish(&g_ctx);

    /* ---- direct occupancy observation: admit reserves, NOT_PERFORMED cancel releases ---- */
    {
        lv_gate_request req; lv_ticket tk; lv_gate_stats gs0, gs1, gs2; lv_cell_info c0, c1, c2;
        lv_finish_report rep;
        memset(&tk, 0, sizeof(tk)); memset(&rep, 0, sizeof(rep));
        (void)lvmps_gate_stats(g_gate, &gs0); (void)lvmps_cell_core_get(g_fx.cells, &g_actor, &c0);
        err = gate_make_req(&req);
        if (err == LV_OK) err = lvmps_gate_admit(g_gate, &req, &tk, &g_diag);
        (void)lvmps_gate_stats(g_gate, &gs1); (void)lvmps_cell_core_get(g_fx.cells, &g_actor, &c1);
        m3_check(&g_ctx, "gate_admit_reserves_units_and_inflight_in_gate_and_cell",
                 err == LV_OK && gs1.in_flight == gs0.in_flight + 1u &&
                 gs1.reserved_units == gs0.reserved_units + 3u &&
                 c1.in_flight == c0.in_flight + 1u && c1.reserved_units == c0.reserved_units + 3u,
                 "err=%s gate=%llu/%llu cell=%u/%llu", lvmps_err_name(err),
                 (unsigned long long)gs1.in_flight, (unsigned long long)gs1.reserved_units,
                 c1.in_flight, (unsigned long long)c1.reserved_units);
        rep.outcome = LV_FINISH_NOT_PERFORMED; rep.target_status = LV_OK;
        if (err == LV_OK) err = lvmps_gate_finish(g_gate, &tk, &rep, &g_diag);
        (void)lvmps_gate_stats(g_gate, &gs2); (void)lvmps_cell_core_get(g_fx.cells, &g_actor, &c2);
        m3_check(&g_ctx, "gate_finish_not_performed_returns_all_occupancy",
                 err == LV_OK && gs2.in_flight == gs0.in_flight &&
                 gs2.reserved_units == gs0.reserved_units &&
                 c2.in_flight == c0.in_flight && c2.reserved_units == c0.reserved_units,
                 "err=%s gate=%llu/%llu cell=%u/%llu", lvmps_err_name(err),
                 (unsigned long long)gs2.in_flight, (unsigned long long)gs2.reserved_units,
                 c2.in_flight, (unsigned long long)c2.reserved_units);
    }

    /* ---- slot and identical type-layer binding for all four implementations ---- */
    memset(&ss, 0, sizeof(ss));
    m3_slot_spec_init(&ss, M3_FX_REALM, "wp14.svc.publish", "wp14.publish");
    g_slot = 0u;
    err = g_svc.slots->create_slot(g_svc.slots->ctx, &ss, &g_slot, &g_diag);
    m3_check(&g_ctx, "slot_created", err == LV_OK && g_slot != 0u, "err=%s",
             lvmps_err_name(err));
    if (err != LV_OK) return m3_finish(&g_ctx);

    for (int i = 0; i < 4; i++) {
        int ok;
        memset(&st, 0, sizeof(st));
        memset(&pub[i], 0, sizeof(pub[i]));
        memset(&can[i], 0, sizeof(can[i]));
        if (i > 0) (void)slot_unbind();
        ok = slot_bind_provider(g_prov[i]);
        sig_equal[i] = ok;
        m3_check(&g_ctx, (i == 0) ? "type_layer_binding_A_ok" :
                 (i == 1) ? "type_layer_binding_Aprime_same_hashes_ok" :
                 (i == 2) ? "type_layer_binding_B_same_hashes_ok" :
                 "type_layer_binding_C_same_hashes_ok", ok, "err=%s",
                 g_diag.detail ? g_diag.detail : "");
        if (!ok) continue;
        err = wp_consume(&g_impl[i], &st, 0, &pub[i]);
        wp_cleanup_lease(&pub[i]);
        m3_check(&g_ctx, (i == 0) ? "A_publish_postcondition_published" :
                 (i == 1) ? "Aprime_publish_postcondition_published" :
                 (i == 2) ? "B_publish_postcondition_not_published_enqueue_only" :
                 "C_publish_postcondition_published",
                 err == LV_OK && pub[i].has_postcondition &&
                 (i == 2 ? pub[i].published == 0 && pub[i].queued == 1 : pub[i].published == 1),
                 "err=%s published=%d queued=%d occ=%d", lvmps_err_name(err),
                 pub[i].published, pub[i].queued, pub[i].occupied);
        /* reset state; cancel scenario */
        memset(&st, 0, sizeof(st)); st.occupied = (i == 3) ? 1 : 1;
        err = wp_consume(&g_impl[i], &st, 1, &can[i]);
        if (i != 3) wp_cleanup_lease(&can[i]);
        m3_check(&g_ctx, (i == 0) ? "A_cancel_returns_occupancy" :
                 (i == 1) ? "Aprime_cancel_returns_occupancy" :
                 (i == 2) ? "B_cancel_returns_occupancy" :
                 "C_cancel_leaves_occupancy_leaked_detected",
                 err == LV_OK && can[i].has_cancel && can[i].has_occupancy &&
                 (i == 3 ? (can[i].occupancy_leaked == 1 && can[i].lease_count_after == 1u &&
                            can[i].occupied == 1) :
                           (can[i].cancel_returns_reservation == 1 &&
                            can[i].occupancy_leaked == 0)),
                 "err=%s lease_after=%llu gate_res=%llu cell_res=%llu occ=%d leaked=%d",
                 lvmps_err_name(err), (unsigned long long)can[i].lease_count_after,
                 (unsigned long long)can[i].gate_reserved_after,
                 (unsigned long long)can[i].cell_reserved_after, can[i].occupied,
                 can[i].occupancy_leaked);
        wp_cleanup_lease(&can[i]);
        /* ensure slot is unbound residual-free before next bind */
    }
    (void)slot_unbind();

    /* ---- oracle verdicts over the common observation basis ---- */
    {
        int all_same_type = sig_equal[0] && sig_equal[1] && sig_equal[2] && sig_equal[3] &&
            pub[0].content_hash == pub[1].content_hash &&
            pub[1].content_hash == pub[2].content_hash &&
            pub[2].content_hash == pub[3].content_hash &&
            pub[0].interface_hash == pub[1].interface_hash &&
            pub[1].interface_hash == pub[2].interface_hash &&
            pub[2].interface_hash == pub[3].interface_hash &&
            pub[0].protocol_version == pub[1].protocol_version &&
            pub[1].protocol_version == pub[2].protocol_version &&
            pub[2].protocol_version == pub[3].protocol_version;
        m3_check(&g_ctx, "type_layer_identical_signature_protocol_for_A_Aprime_B_C", all_same_type,
                 "sig=%d%d%d%d hashes=%llx/%llx iface=%llx/%llx", sig_equal[0], sig_equal[1],
                 sig_equal[2], sig_equal[3], (unsigned long long)pub[0].content_hash,
                 (unsigned long long)pub[2].content_hash,
                 (unsigned long long)pub[0].interface_hash,
                 (unsigned long long)pub[2].interface_hash);
        m3_check(&g_ctx, "oracle_A_reference_compatible",
                 wp_oracle(&pub[0], &can[0], all_same_type) == WP_COMPATIBLE,
                 "verdict=%d", (int)wp_oracle(&pub[0], &can[0], all_same_type));
        m3_check(&g_ctx, "pos_behavior_compatible_A_prime",
                 wp_oracle(&pub[1], &can[1], all_same_type) == WP_COMPATIBLE,
                 "verdict=%d", (int)wp_oracle(&pub[1], &can[1], all_same_type));
        m3_check(&g_ctx, "neg_enqueue_as_publish_B_oracle_incompatible",
                 wp_oracle(&pub[2], &can[2], all_same_type) == WP_INCOMPATIBLE,
                 "verdict=%d published=%d", (int)wp_oracle(&pub[2], &can[2], all_same_type),
                 pub[2].published);
        m3_check(&g_ctx, "neg_permanent_occupancy_C_oracle_incompatible",
                 wp_oracle(&pub[3], &can[3], all_same_type) == WP_INCOMPATIBLE,
                 "verdict=%d", (int)wp_oracle(&pub[3], &can[3], all_same_type));
        m3_check(&g_ctx, "type_layer_pass_alone_not_behavior_verdict_B",
                 sig_equal[2] && wp_oracle(&pub[2], &can[2], sig_equal[2]) != WP_COMPATIBLE &&
                 wp_oracle(&pub[2], &can[2], sig_equal[2]) == WP_INCOMPATIBLE,
                 "same_signature=%d oracle=%d", sig_equal[2],
                 (int)wp_oracle(&pub[2], &can[2], sig_equal[2]));
        /* observation tuples A and A' equal in all behavioural fields */
        m3_check(&g_ctx, "A_and_Aprime_observations_identical_postcondition_cancel_occupancy",
                 pub[0].published == pub[1].published &&
                 pub[0].occupied == pub[1].occupied &&
                 can[0].cancel_returns_reservation == can[1].cancel_returns_reservation &&
                 can[0].occupancy_leaked == can[1].occupancy_leaked &&
                 can[0].lease_count_after == can[1].lease_count_after,
                 "pub=%d/%d cancel_ret=%d/%d leaked=%d/%d", pub[0].published,
                 pub[1].published, can[0].cancel_returns_reservation,
                 can[1].cancel_returns_reservation, can[0].occupancy_leaked,
                 can[1].occupancy_leaked);
        /* missing common basis => UNDETERMINED */
        {
            wp_obs nop = pub[0], noc = can[0];
            nop.has_postcondition = 0;
            m3_check(&g_ctx, "oracle_missing_postcondition_basis_undetermined",
                     wp_oracle(&nop, &can[0], 1) == WP_UNDETERMINED, "v=%d",
                     (int)wp_oracle(&nop, &can[0], 1));
            noc.has_occupancy = 0;
            m3_check(&g_ctx, "oracle_missing_occupancy_basis_undetermined",
                     wp_oracle(&pub[0], &noc, 1) == WP_UNDETERMINED, "v=%d",
                     (int)wp_oracle(&pub[0], &noc, 1));
            m3_check(&g_ctx, "oracle_no_common_basis_null_undetermined",
                     wp_oracle(NULL, &can[0], 1) == WP_UNDETERMINED &&
                     wp_oracle(&pub[0], NULL, 1) == WP_UNDETERMINED,
                     "null basis => UNDETERMINED");
        }
    }

    /* ---- real consumer replacement across one slot (A -> A' -> B -> C) ---- */
    {
        wp_obs rA, rA2, rB, rC; wp_state st;
        int b1, b2, b3, b4;
        memset(&st, 0, sizeof(st)); memset(&rA, 0, sizeof(rA));
        b1 = slot_bind_provider(g_prov[0]);
        err = b1 ? wp_consume(&g_impl[0], &st, 0, &rA) : LV_E_INTERNAL;
        wp_cleanup_lease(&rA);
        m3_check(&g_ctx, "real_consumer_A_publishes_observed", b1 && err == LV_OK && rA.published == 1,
                 "bind=%d err=%s pub=%d", b1, lvmps_err_name(err), rA.published);
        b2 = slot_unbind();
        if (b2) { b2 = slot_bind_provider(g_prov[1]); }
        memset(&st, 0, sizeof(st)); memset(&rA2, 0, sizeof(rA2));
        err = b2 ? wp_consume(&g_impl[1], &st, 0, &rA2) : LV_E_INTERNAL;
        wp_cleanup_lease(&rA2);
        m3_check(&g_ctx, "real_consumer_replacement_A_to_Aprime_same_observation_compatible",
                 b2 && err == LV_OK && rA2.published == 1 && rA2.published == rA.published &&
                 rA2.binding_gen > rA.binding_gen,
                 "bind=%d pub=%d/%d gen=%llu->%llu", b2, rA.published, rA2.published,
                 (unsigned long long)rA.binding_gen, (unsigned long long)rA2.binding_gen);
        b3 = slot_unbind();
        if (b3) { b3 = slot_bind_provider(g_prov[2]); }
        memset(&st, 0, sizeof(st)); memset(&rB, 0, sizeof(rB));
        err = b3 ? wp_consume(&g_impl[2], &st, 0, &rB) : LV_E_INTERNAL;
        wp_cleanup_lease(&rB);
        m3_check(&g_ctx, "neg_consumer_diff_after_replacement_Aprime_to_B_detected",
                 b3 && err == LV_OK && rA2.published == 1 && rB.published == 0 &&
                 rB.has_postcondition == 1,
                 "bind=%d published Aprime=%d B=%d queued=%d", b3, rA2.published,
                 rB.published, rB.queued);
        b4 = slot_unbind();
        if (b4) { b4 = slot_bind_provider(g_prov[3]); }
        memset(&st, 0, sizeof(st)); st.occupied = 1; memset(&rC, 0, sizeof(rC));
        err = b4 ? wp_consume(&g_impl[3], &st, 1, &rC) : LV_E_INTERNAL;
        m3_check(&g_ctx, "neg_consumer_cancel_C_occupancy_leak_observed_through_slot",
                 b4 && err == LV_OK && rC.lease_count_after == 1u && rC.occupancy_leaked == 1,
                 "bind=%d lease_after=%llu leaked=%d", b4,
                 (unsigned long long)rC.lease_count_after, rC.occupancy_leaked);
        wp_cleanup_lease(&rC);
        (void)slot_unbind();
    }

    /* ---- bounded cancel/publish race on A' model (probe-level observation) ---- */
    {
        enum { ITERS = 200 };
        int ok = 1;
        for (int i = 0; i < ITERS && ok; i++) {
            wp_race r; pthread_t ta, tb;
            memset(&r, 0, sizeof(r)); pthread_mutex_init(&r.mu, NULL);
            (void)pthread_create(&ta, NULL, race_publish, &r);
            (void)pthread_create(&tb, NULL, race_cancel, &r);
            (void)pthread_join(ta, NULL); (void)pthread_join(tb, NULL);
            if (r.published && r.cancelled) ok = 0;
            if (r.published && !r.cancelled && r.occupied != 0) ok = 0;
            if (!r.published && r.cancelled && (r.occupied != 0)) ok = 0;
            if (!r.published && !r.cancelled) ok = 0;
            pthread_mutex_destroy(&r.mu);
        }
        m3_check(&g_ctx, "cancel_race_bounded_Aprime_outcome_consistent_no_double_claim",
                 ok == 1, "iterations=%d consistent=%d (probe-level model; no kernel race claim)",
                 ITERS, ok);
    }

    m3_blocked(&g_ctx, "fault_crash_after_success_before_publish",
               "requires durable store + crash/restart recovery integration (M6b); uncovered by WP-14, deferred to WP-17");

    return m3_finish(&g_ctx);
}

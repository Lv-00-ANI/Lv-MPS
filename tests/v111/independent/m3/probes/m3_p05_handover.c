/* M3-P05 handover: prepare/drain/fence/commit/abort/retire, revalidation,
 * compatibility (ordinary vs controlled), state export/restore, residual /
 * isolated (EU5; MPS-11/47/10). Independent public-ABI probe. Oracle: O5.
 */
#include "m3_build.h"

#include <stdio.h>
#include <string.h>

#define M3_HO_SLOT_CONTENT 0x1111ull
#define M3_HO_SLOT_IFACE 0x2222ull

static m3_fixture g_fx;
static m3_services g_svc;
static lv_cell_id g_oldp, g_cand, g_consumer, g_actor, g_ctrl;
static uint64_t g_slot, g_slot2, g_slot3, g_slot_ser;

typedef struct ho_state {
    int reval_calls[6];
    int reval_mode; /* 0 LEGAL, 1 PROBLEM, 2 UNDECIDABLE, 3 error */
    int probe_calls;
    uint64_t old_inflight, old_pending, old_bg;
    uint64_t new_inflight, new_pending, new_bg;
    int probe_fail;
    int export_calls, restore_calls;
    uint64_t baseline_value;
    uint64_t restored_value;
    int restore_fail;
    int export_fail;
} ho_state;
static ho_state g_ho;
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
static lv_err cb_revalidate(void *ctx, const lv_handover_info *info,
                            const lv_handover_compat *compat, uint32_t point,
                            lv_hook_decision *out) {
    ho_state *s = (ho_state *)ctx;
    (void)info; (void)compat;
    if (point < 6u) s->reval_calls[point]++;
    memset(out, 0, sizeof(*out));
    if (s->reval_mode == 3) return LV_E_UNJUDGED;
    if (s->reval_mode == 1) { out->verdict = LV_TRI_PROBLEM; out->status = LV_OK; out->reason = LV_REASON_NONE; return LV_OK; }
    if (s->reval_mode == 2) { out->verdict = LV_TRI_UNDECIDABLE; out->status = LV_OK; out->reason = LV_REASON_UNDECIDABLE; return LV_OK; }
    out->verdict = LV_TRI_LEGAL; out->status = LV_OK; out->reason = LV_REASON_NONE;
    return LV_OK;
}
static lv_err cb_probe(void *ctx, const lv_handover_info *info,
                       lv_handover_counts *out) {
    ho_state *s = (ho_state *)ctx;
    (void)info;
    s->probe_calls++;
    if (s->probe_fail) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->old_in_flight = s->old_inflight;
    out->old_pending_writes = s->old_pending;
    out->old_background = s->old_bg;
    out->new_in_flight = s->new_inflight;
    out->new_pending_writes = s->new_pending;
    out->new_background = s->new_bg;
    return LV_OK;
}
static lv_err cb_export(void *ctx, const lv_handover_info *info,
                        lv_bytes_out *out, lv_diag *diag) {
    ho_state *s = (ho_state *)ctx;
    (void)info; (void)diag;
    s->export_calls++;
    if (s->export_fail) return LV_E_INTERNAL;
    if (out == NULL) return LV_E_INTERNAL;
    if (out->buf == NULL || out->cap < 8u) {
        out->len = 8u;
        return LV_E_ARENA_FULL;
    }
    for (int i = 0; i < 8; i++) out->buf[i] = (uint8_t)((s->baseline_value >> (8 * i)) & 0xffu);
    out->len = 8u;
    return LV_OK;
}
static lv_err cb_restore(void *ctx, const lv_handover_info *info,
                         lv_bytes_in state, lv_diag *diag) {
    ho_state *s = (ho_state *)ctx;
    (void)info; (void)diag;
    s->restore_calls++;
    if (s->restore_fail) return LV_E_INTERNAL;
    if (state.ptr == NULL || state.len != 8u) return LV_E_INTERNAL;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= ((uint64_t)state.ptr[i]) << (8 * i);
    s->restored_value = v;
    return LV_OK;
}
static void hook_config(void) {
    memset(&g_ho, 0, sizeof(g_ho));
    g_ho.baseline_value = 0xABCDEF0123456789ull;
    m3_ho_hooks h;
    memset(&h, 0, sizeof(h));
    h.revalidate = cb_revalidate; h.revalidate_ctx = &g_ho;
    h.probe = cb_probe; h.probe_ctx = &g_ho;
    h.state_export = cb_export; h.state_restore = cb_restore; h.state_ctx = &g_ho;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    lv_err err = m3_svc_cfg_handover(&g_svc, &h, &d);
    (void)err;
}

static lv_handover_compat compat_default(void) {
    lv_handover_compat c;
    m3_handover_compat_init(&c, LV_MODE_RESTRICTED, LV_MODE_RESTRICTED,
                            LV_PROTOCOL_HANDOVER_STATELESS, LV_PROTOCOL_HANDOVER_STATELESS,
                            1u, 1u, 1u, 1u, 0u, 0u, 1u, 1u,
                            M3_HO_SLOT_CONTENT, M3_HO_SLOT_CONTENT,
                            M3_HO_SLOT_IFACE, M3_HO_SLOT_IFACE);
    return c;
}

static lv_err ho_prepare(uint64_t slot, uint64_t expected_gen, lv_cell_id cand,
                         uint32_t hclass, const lv_handover_compat *compat,
                         const lv_handover_baseline_decl *base,
                         lv_op_id ctl_op, lv_handover_info *out,
                         lv_diag *diag) {
    lv_handover_prepare spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.slot_id = slot;
    spec.expected_binding_gen = expected_gen;
    spec.candidate = cand;
    spec.candidate_kind = LV_PROVIDER_DIRECT;
    spec.handover_class = hclass;
    spec.compat = *compat;
    spec.baseline = *base;
    m3_handover_ctl_init(&spec.control, ctl_op, g_actor, 1u, 1u);
    spec.candidate_evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.handover->prepare(g_svc.handover->ctx, &spec, out, diag);
}
static lv_err ho_drain(uint64_t hid, lv_op_id ctl_op, lv_handover_info *out, lv_diag *diag) {
    lv_handover_control c;
    m3_handover_ctl_init(&c, ctl_op, g_actor, 1u, 1u);
    memset(out, 0, sizeof(*out));
    return g_svc.handover->drain(g_svc.handover->ctx, hid, &c, out, diag);
}
static lv_err ho_fence(uint64_t hid, lv_op_id ctl_op, lv_handover_info *out, lv_diag *diag) {
    lv_handover_fence f;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    m3_handover_ctl_init(&f.control, ctl_op, g_actor, 1u, 1u);
    f.takeover_evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.handover->fence(g_svc.handover->ctx, hid, &f, out, diag);
}
static lv_err ho_commit(uint64_t hid, lv_op_id ctl_op, lv_handover_info *out, lv_diag *diag) {
    lv_handover_commit c;
    memset(&c, 0, sizeof(c));
    c.struct_size = (uint32_t)sizeof(c);
    m3_handover_ctl_init(&c.control, ctl_op, g_actor, 1u, 1u);
    c.decision_op = op();
    c.decision_evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.handover->commit(g_svc.handover->ctx, hid, &c, out, diag);
}
static lv_err ho_abort(uint64_t hid, lv_op_id ctl_op, lv_evidence stopped,
                       lv_handover_info *out, lv_diag *diag) {
    lv_handover_abort a;
    memset(&a, 0, sizeof(a));
    a.struct_size = (uint32_t)sizeof(a);
    m3_handover_ctl_init(&a.control, ctl_op, g_actor, 1u, 1u);
    a.reason = LV_REASON_NONE;
    a.candidate_stopped_evidence = stopped;
    a.cleanup_evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.handover->abort(g_svc.handover->ctx, hid, &a, out, diag);
}
static lv_err ho_retire(uint64_t hid, lv_op_id ctl_op, lv_handover_info *out, lv_diag *diag) {
    lv_handover_retire r;
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    m3_handover_ctl_init(&r.control, ctl_op, g_actor, 1u, 1u);
    r.cleanup_evidence = m3_evidence();
    memset(out, 0, sizeof(*out));
    return g_svc.handover->retire(g_svc.handover->ctx, hid, &r, out, diag);
}

static lv_err mk_slot(const char *key, const char *proto, uint64_t hclass,
                      lv_cell_id prov, uint64_t *out_slot) {
    lv_slot_spec ss;
    lv_slot_bind_spec bs;
    lv_slot_binding sb;
    memset(g_diagp, 0, sizeof(*g_diagp));
    m3_slot_spec_init(&ss, M3_FX_REALM, key, proto);
    lv_err err = g_svc.slots->create_slot(g_svc.slots->ctx, &ss, out_slot, g_diagp);
    if (err != LV_OK) return err;
    m3_slot_bind_init(&bs, *out_slot, prov, LV_PROVIDER_DIRECT, hclass, 1u,
                      M3_HO_SLOT_CONTENT, M3_HO_SLOT_IFACE, 0u, op(), g_actor);
    memset(&sb, 0, sizeof(sb));
    return g_svc.slots->bind(g_svc.slots->ctx, &bs, &sb, g_diagp);
}
static lv_err acquire_lease(uint64_t slot, uint64_t gen, lv_slot_lease *out) {
    lv_slot_acquire_request r;
    memset(g_diagp, 0, sizeof(*g_diagp));
    memset(&r, 0, sizeof(r));
    r.struct_size = (uint32_t)sizeof(r);
    r.slot_id = slot;
    r.consumer = g_consumer;
    r.expected_binding_gen = gen;
    memset(out, 0, sizeof(*out));
    return g_svc.slots->acquire(g_svc.slots->ctx, &r, out, g_diagp);
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    lv_handover_info info;
    lv_handover_baseline_decl base;
    lv_handover_compat compat;
    lv_slot_lease lease, lease2;
    lv_slot_binding sb;
    m3_init(&ctx, "M3-P05", "real-abi");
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
    m3_check(&ctx, "slots_configured", err == LV_OK, "err=%u", err);
    if (err == LV_OK) {
        hook_config();
        m3_check(&ctx, "handover_configured_with_hooks", g_svc.ho_cfg == 1,
                 "ho_cfg=%d", g_svc.ho_cfg);
    }
    if (err != LV_OK || g_svc.ho_cfg != 1) {
        m3_blocked(&ctx, "handover_configured", "handover configure failed");
        return m3_finish(&ctx);
    }

    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_oldp);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_cand);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_consumer);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_actor);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_ctrl);
    m3_check(&ctx, "probe_cells_created", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    err = mk_slot("m3v.ho.svc", "m3v.ho.proto", LV_PROTOCOL_HANDOVER_STATELESS, g_oldp, &g_slot);
    m3_check(&ctx, "handover_slot_bound_gen1", err == LV_OK && g_slot != 0u, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* ---- compatibility negatives before the happy path ---- */
    m3_baseline_decl_init(&base, 0u, LVMPS_HANDOVER_DIGEST_NONE, 0u, "none");
    {
        /* ordinary type pin change rejected */
        compat = compat_default();
        lv_type_pin pin;
        memset(&pin, 0, sizeof(pin));
        pin.struct_size = (uint32_t)sizeof(pin);
        pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
        pin.type_id = LV_BASE_TYPE_MEMORY; pin.type_version = 1u; pin.content_hash = 0x5555ull;
        compat.new_type_pin = pin;
        g_ho.reval_mode = 0;
        err = ho_prepare(g_slot, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "ordinary_handover_type_pin_change_rejected",
                 rej(err, rs, LV_E_TYPE_MISMATCH, LV_REASON_NONE) && tok(&diag, "handover.compat"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* ordinary auth version change rejected */
        compat = compat_default();
        compat.new_auth_version = 2u;
        err = ho_prepare(g_slot, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "ordinary_handover_auth_version_change_rejected",
                 rej(err, rs, LV_E_CONSTRAINT_CHANGED, LV_REASON_NONE) && tok(&diag, "handover.compat"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* ordinary mode change rejected */
        compat = compat_default();
        compat.new_mode = LV_MODE_UNRESTRICTED;
        err = ho_prepare(g_slot, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "ordinary_handover_mode_change_rejected",
                 err != LV_OK && tok(&diag, "handover.compat"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* interface change rejected even with CONTROLLED_UPDATE */
        compat = compat_default();
        compat.flags = LV_HANDOVER_COMPAT_CONTROLLED_UPDATE;
        compat.new_protocol_interface_hash = 0x9999ull;
        compat.controlled_update_op = op();
        compat.controlled_update_evidence = m3_evidence();
        err = ho_prepare(g_slot, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "interface_hash_change_rejected_even_controlled",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_NONE) && tok(&diag, "handover.compat"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* UNKNOWN handover class rejected */
        compat = compat_default();
        compat.new_handover_class = LV_PROTOCOL_HANDOVER_UNKNOWN;
        err = ho_prepare(g_slot, 1u, g_cand, LV_PROTOCOL_HANDOVER_UNKNOWN, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "unknown_handover_class_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "handover.class"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* candidate == old provider rejected */
        compat = compat_default();
        err = ho_prepare(g_slot, 1u, g_oldp, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        m3_check(&ctx, "candidate_same_as_old_provider_rejected", err != LV_OK,
                 "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        /* stale expected binding gen rejected */
        err = ho_prepare(g_slot, 9u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "prepare_stale_expected_binding_gen_rejected",
                 err == LV_E_STALE_HANDLE && tok(&diag, "handover.slot") &&
                 (rs == LV_REASON_BINDING_STALE || rs == LV_REASON_NONE),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* revalidate PROBLEM fails closed, slot stays BOUND gen1 */
        compat = compat_default();
        g_ho.reval_mode = 1;
        err = ho_prepare(g_slot, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "prepare_revalidate_problem_fails_closed",
                 err != LV_OK && tok(&diag, "handover.revalidate"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        memset(&sb, 0, sizeof(sb));
        err = g_svc.slots->get_binding(g_svc.slots->ctx, g_slot, &sb, &diag);
        m3_check(&ctx, "failed_prepare_leaves_slot_bound_old_gen",
                 err == LV_OK && sb.state == LV_SLOT_STATE_BOUND && sb.binding_gen == 1u &&
                 sb.provider.instance == g_oldp.instance,
                 "err=%u state=%u gen=%llu provider=%llu", err, sb.state,
                 (unsigned long long)sb.binding_gen, (unsigned long long)sb.provider.instance);
        g_ho.reval_mode = 0;
    }

    /* ---- happy path: STATELESS full commit with lease-driven drain ---- */
    memset(&lease, 0, sizeof(lease));
    err = acquire_lease(g_slot, 1u, &lease);
    m3_check(&ctx, "old_lease_acquired_before_prepare", err == LV_OK, "err=%u", err);
    compat = compat_default();
    memset(&info, 0, sizeof(info));
    g_ho.reval_calls[LV_HANDOVER_POINT_PREPARE] = 0;
    err = ho_prepare(g_slot, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
    rs = diag.reason;
    m3_check(&ctx, "prepare_enters_draining_closes_admission",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINING &&
             info.handover_id != 0u && info.old_binding_gen == 1u && info.new_binding_gen == 0u &&
             g_ho.reval_calls[LV_HANDOVER_POINT_PREPARE] == 1,
             "err=%u (%s) reason=%d phase=%u hid=%llu reval_prepare=%d detail=%s", err,
             lvmps_err_name(err), (int)rs, info.phase, (unsigned long long)info.handover_id,
             g_ho.reval_calls[LV_HANDOVER_POINT_PREPARE], diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    uint64_t hid = info.handover_id;
    /* DRAINING rejects new acquire and resolve */
    {
        lv_slot_lease lx;
        err = acquire_lease(g_slot, 0u, &lx);
        rs = diag.reason;
        m3_check(&ctx, "draining_slot_rejects_new_acquire",
                 err == LV_E_DRAINING && tok(&diag, "slot.state"), "err=%u (%s) detail=%s",
                 err, lvmps_err_name(err), diag.detail ? diag.detail : "");
        memset(&sb, 0, sizeof(sb));
        err = g_svc.slots->resolve(g_svc.slots->ctx, M3_FX_REALM, "m3v.ho.svc", &sb, &diag);
        m3_check(&ctx, "draining_slot_rejects_resolve",
                 err == LV_E_DRAINING && tok(&diag, "slot.state"), "err=%u", err);
    }
    /* drain: lease live => not drained */
    memset(&info, 0, sizeof(info));
    err = ho_drain(hid, op(), &info, &diag);
    m3_check(&ctx, "drain_with_live_lease_stays_draining_with_counts",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINING &&
             info.last_counts.old_in_flight >= 1u,
             "err=%u phase=%u old_in_flight=%llu", err, info.phase,
             (unsigned long long)info.last_counts.old_in_flight);
    err = g_svc.slots->release(g_svc.slots->ctx, &lease, &diag);
    m3_check(&ctx, "lease_released_for_drain", err == LV_OK, "err=%u", err);
    /* probe old pending writes non-zero => still draining */
    g_ho.old_pending = 2u;
    memset(&info, 0, sizeof(info));
    err = ho_drain(hid, op(), &info, &diag);
    m3_check(&ctx, "drain_with_probe_pending_writes_stays_draining",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINING &&
             info.last_counts.old_pending_writes == 2u,
             "err=%u phase=%u pending=%llu", err, info.phase,
             (unsigned long long)info.last_counts.old_pending_writes);
    g_ho.old_pending = 0u;
    g_ho.old_bg = 1u;
    memset(&info, 0, sizeof(info));
    err = ho_drain(hid, op(), &info, &diag);
    m3_check(&ctx, "drain_with_probe_background_stays_draining",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINING, "err=%u phase=%u", err, info.phase);
    g_ho.old_bg = 0u;
    memset(&info, 0, sizeof(info));
    err = ho_drain(hid, op(), &info, &diag);
    m3_check(&ctx, "drain_all_old_work_zero_reaches_drained",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINED &&
             info.last_counts.old_in_flight == 0u && info.last_counts.old_pending_writes == 0u &&
             info.last_counts.old_background == 0u,
             "err=%u phase=%u", err, info.phase);
    /* fence: atomic publish, gen+1, TRIAL_ONLY */
    g_ho.reval_calls[LV_HANDOVER_POINT_FENCE] = 0;
    memset(&info, 0, sizeof(info));
    err = ho_fence(hid, op(), &info, &diag);
    rs = diag.reason;
    m3_check(&ctx, "fence_publishes_candidate_trial_only_new_binding_gen",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_FENCED &&
             info.new_binding_gen == 2u && g_ho.reval_calls[LV_HANDOVER_POINT_FENCE] == 1,
             "err=%u (%s) reason=%d phase=%u new_gen=%llu reval_fence=%d detail=%s", err,
             lvmps_err_name(err), (int)rs, info.phase,
             (unsigned long long)info.new_binding_gen,
             g_ho.reval_calls[LV_HANDOVER_POINT_FENCE], diag.detail ? diag.detail : "");
    memset(&sb, 0, sizeof(sb));
    g_svc.slots->get_binding(g_svc.slots->ctx, g_slot, &sb, &diag);
    m3_check(&ctx, "fenced_slot_bound_candidate_trial_only",
             sb.state == LV_SLOT_STATE_BOUND && sb.provider.instance == g_cand.instance &&
             sb.binding_gen == 2u && (sb.binding_flags & LV_SLOT_BINDING_FLAG_TRIAL_ONLY) != 0u,
             "state=%u provider=%llu gen=%llu flags=%u", sb.state,
             (unsigned long long)sb.provider.instance, (unsigned long long)sb.binding_gen,
             sb.binding_flags);
    {
        lv_slot_lease lx;
        err = acquire_lease(g_slot, 1u, &lx);
        rs = diag.reason;
        m3_check(&ctx, "fenced_old_binding_gen_acquire_rejected",
                 rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE) &&
                 tok(&diag, "slot.binding"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        memset(&lx, 0, sizeof(lx));
        err = acquire_lease(g_slot, 2u, &lx);
        m3_check(&ctx, "fenced_new_binding_gen_acquire_ok_trial_flag",
                 err == LV_OK && lx.binding_gen == 2u &&
                 (lx.binding_flags & LV_SLOT_BINDING_FLAG_TRIAL_ONLY) != 0u,
                 "err=%u gen=%llu flags=%u", err, (unsigned long long)lx.binding_gen,
                 lx.binding_flags);
        g_svc.slots->release(g_svc.slots->ctx, &lx, &diag);
    }
    /* commit: revalidate called, TRIAL_ONLY cleared */
    g_ho.reval_calls[LV_HANDOVER_POINT_COMMIT] = 0;
    memset(&info, 0, sizeof(info));
    err = ho_commit(hid, op(), &info, &diag);
    rs = diag.reason;
    m3_check(&ctx, "commit_clears_trial_only_calls_revalidate",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_COMMITTED &&
             g_ho.reval_calls[LV_HANDOVER_POINT_COMMIT] == 1,
             "err=%u (%s) reason=%d phase=%u reval_commit=%d detail=%s", err,
             lvmps_err_name(err), (int)rs, info.phase,
             g_ho.reval_calls[LV_HANDOVER_POINT_COMMIT], diag.detail ? diag.detail : "");
    memset(&sb, 0, sizeof(sb));
    g_svc.slots->get_binding(g_svc.slots->ctx, g_slot, &sb, &diag);
    m3_check(&ctx, "committed_slot_clears_trial_only",
             (sb.binding_flags & LV_SLOT_BINDING_FLAG_TRIAL_ONLY) == 0u && sb.binding_gen == 2u,
             "flags=%u gen=%llu", sb.binding_flags, (unsigned long long)sb.binding_gen);
    {
        lv_slot_lease lx;
        err = acquire_lease(g_slot, 2u, &lx);
        m3_check(&ctx, "committed_new_binding_gen_acquire_without_trial_flag",
                 err == LV_OK && (lx.binding_flags & LV_SLOT_BINDING_FLAG_TRIAL_ONLY) == 0u,
                 "err=%u flags=%u", err, lx.binding_flags);
        g_svc.slots->release(g_svc.slots->ctx, &lx, &diag);
    }
    /* abort after commit rejected */
    {
        memset(&info, 0, sizeof(info));
        err = ho_abort(hid, op(), m3_evidence(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "abort_after_commit_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "handover.phase"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }
    /* retire: residual pending first (probe old work non-zero) */
    g_ho.old_pending = 1u;
    memset(&info, 0, sizeof(info));
    err = ho_retire(hid, op(), &info, &diag);
    rs = diag.reason;
    m3_check(&ctx, "retire_with_old_residual_keeps_committed_and_flags_pending",
             rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) &&
             tok(&diag, "handover.retire") &&
             info.phase == LV_HANDOVER_PHASE_COMMITTED &&
             info.retire_pending == 1u && info.residual_items > 0u && info.cleanup_ref != 0u,
             "err=%u (%s) reason=%d phase=%u pending=%u residual=%llu cleanup=%llu detail=%s",
             err, lvmps_err_name(err), (int)rs, info.phase, info.retire_pending,
             (unsigned long long)info.residual_items,
             (unsigned long long)info.cleanup_ref, diag.detail ? diag.detail : "");
    g_ho.old_pending = 0u;
    memset(&info, 0, sizeof(info));
    err = ho_retire(hid, op(), &info, &diag);
    rs = diag.reason;
    m3_check(&ctx, "retire_after_residual_cleared_reaches_retired",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_RETIRED &&
             g_ho.reval_calls[LV_HANDOVER_POINT_RETIRE] == 0,
             "err=%u (%s) reason=%d phase=%u reval_retire=%d detail=%s", err,
             lvmps_err_name(err), (int)rs, info.phase,
             g_ho.reval_calls[LV_HANDOVER_POINT_RETIRE], diag.detail ? diag.detail : "");

    /* ---- handover 2: fence/commit revalidation failures fail closed ---- */
    compat = compat_default();
    memset(&info, 0, sizeof(info));
    err = ho_prepare(g_slot, 2u, g_oldp, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
    m3_check(&ctx, "second_handover_prepared_from_gen2", err == LV_OK, "err=%u (%s)", err,
             lvmps_err_name(err));
    if (err != LV_OK) return m3_finish(&ctx);
    hid = info.handover_id;
    memset(&info, 0, sizeof(info));
    err = ho_drain(hid, op(), &info, &diag);
    m3_check(&ctx, "second_handover_drained", err == LV_OK &&
             info.phase == LV_HANDOVER_PHASE_DRAINED, "err=%u phase=%u", err, info.phase);
    g_ho.reval_mode = 1;
    memset(&info, 0, sizeof(info));
    err = ho_fence(hid, op(), &info, &diag);
    rs = diag.reason;
    {
        lv_handover_info cur;
        lv_diag gd;
        memset(&cur, 0, sizeof(cur));
        memset(&gd, 0, sizeof(gd));
        lv_err ge = g_svc.handover->get(g_svc.handover->ctx, hid, &cur, &gd);
        m3_check(&ctx, "fence_revalidate_problem_fails_closed_stays_drained",
                 err != LV_OK && ge == LV_OK && cur.phase == LV_HANDOVER_PHASE_DRAINED &&
                 tok(&diag, "handover.revalidate"),
                 "err=%u (%s) reason=%d phase=%u ge=%u detail=%s", err, lvmps_err_name(err),
                 (int)rs, cur.phase, ge, diag.detail ? diag.detail : "");
    }
    memset(&sb, 0, sizeof(sb));
    g_svc.slots->get_binding(g_svc.slots->ctx, g_slot, &sb, &diag);
    m3_check(&ctx, "failed_fence_keeps_old_binding", sb.binding_gen == 2u &&
             sb.provider.instance == g_cand.instance, "gen=%llu provider=%llu",
             (unsigned long long)sb.binding_gen, (unsigned long long)sb.provider.instance);
    g_ho.reval_mode = 0;
    memset(&info, 0, sizeof(info));
    err = ho_fence(hid, op(), &info, &diag);
    m3_check(&ctx, "fence_after_revalidate_legal_fenced", err == LV_OK &&
             info.phase == LV_HANDOVER_PHASE_FENCED && info.new_binding_gen == 3u,
             "err=%u phase=%u new_gen=%llu", err, info.phase,
             (unsigned long long)info.new_binding_gen);
    g_ho.reval_mode = 2;
    memset(&info, 0, sizeof(info));
    err = ho_commit(hid, op(), &info, &diag);
    rs = diag.reason;
    {
        lv_handover_info cur;
        lv_diag gd;
        memset(&cur, 0, sizeof(cur));
        memset(&gd, 0, sizeof(gd));
        lv_err ge = g_svc.handover->get(g_svc.handover->ctx, hid, &cur, &gd);
        m3_check(&ctx, "commit_revalidate_undecidable_fails_closed_stays_fenced",
                 err != LV_OK && ge == LV_OK && cur.phase == LV_HANDOVER_PHASE_FENCED &&
                 tok(&diag, "handover.revalidate"),
                 "err=%u (%s) reason=%d phase=%u ge=%u detail=%s", err, lvmps_err_name(err),
                 (int)rs, cur.phase, ge, diag.detail ? diag.detail : "");
    }
    g_ho.reval_mode = 0;
    memset(&info, 0, sizeof(info));
    err = ho_commit(hid, op(), &info, &diag);
    m3_check(&ctx, "commit_after_revalidate_legal_committed", err == LV_OK &&
             info.phase == LV_HANDOVER_PHASE_COMMITTED, "err=%u phase=%u", err, info.phase);
    memset(&info, 0, sizeof(info));
    err = ho_retire(hid, op(), &info, &diag);
    m3_check(&ctx, "second_handover_retired", err == LV_OK &&
             info.phase == LV_HANDOVER_PHASE_RETIRED, "err=%u phase=%u", err, info.phase);

    /* ---- handover 3: abort at FENCED (candidate still busy -> drain error; then restore with new gen) ---- */
    compat = compat_default();
    memset(&info, 0, sizeof(info));
    err = ho_prepare(g_slot, 3u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
    m3_check(&ctx, "abort_fenced_handover_prepared", err == LV_OK, "err=%u (%s)", err,
             lvmps_err_name(err));
    if (err != LV_OK) return m3_finish(&ctx);
    hid = info.handover_id;
    memset(&info, 0, sizeof(info));
    err = ho_drain(hid, op(), &info, &diag);
    if (err == LV_OK) err = ho_fence(hid, op(), &info, &diag);
    m3_check(&ctx, "abort_fenced_handover_fenced_gen4",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_FENCED &&
             info.new_binding_gen == 4u, "err=%u phase=%u new_gen=%llu", err, info.phase,
             (unsigned long long)info.new_binding_gen);
    {
        lv_slot_lease lx;
        err = acquire_lease(g_slot, 4u, &lx);
        m3_check(&ctx, "candidate_lease_acquired_at_fenced", err == LV_OK && lx.binding_gen == 4u,
                 "err=%u", err);
        g_ho.reval_calls[LV_HANDOVER_POINT_ABORT] = 0;
        memset(&info, 0, sizeof(info));
        err = ho_abort(hid, op(), m3_evidence(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "abort_at_fenced_with_candidate_lease_rejected_draining",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NONE) && tok(&diag, "handover.drain"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        g_svc.slots->release(g_svc.slots->ctx, &lx, &diag);
        memset(&info, 0, sizeof(info));
        err = ho_abort(hid, op(), m3_evidence(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "abort_at_fenced_restores_old_at_new_binding_gen",
                 err == LV_OK && info.phase == LV_HANDOVER_PHASE_ABORTED &&
                 info.restored_binding_gen == 5u && info.new_binding_gen == 4u &&
                 g_ho.reval_calls[LV_HANDOVER_POINT_ABORT] == 1,
                 "err=%u (%s) reason=%d phase=%u restored_gen=%llu new_gen=%llu reval_abort=%d detail=%s",
                 err, lvmps_err_name(err), (int)rs, info.phase,
                 (unsigned long long)info.restored_binding_gen,
                 (unsigned long long)info.new_binding_gen,
                 g_ho.reval_calls[LV_HANDOVER_POINT_ABORT],
                 diag.detail ? diag.detail : "");
        memset(&sb, 0, sizeof(sb));
        g_svc.slots->get_binding(g_svc.slots->ctx, g_slot, &sb, &diag);
        m3_check(&ctx, "abort_at_fenced_slot_bound_old_provider_gen5",
                 sb.state == LV_SLOT_STATE_BOUND && sb.provider.instance == g_oldp.instance &&
                 sb.binding_gen == 5u,
                 "state=%u provider=%llu gen=%llu", sb.state,
                 (unsigned long long)sb.provider.instance, (unsigned long long)sb.binding_gen);
        /* old (candidate) gen4 acquire rejected; restored gen5 acquire ok */
        err = acquire_lease(g_slot, 4u, &lease2);
        m3_check(&ctx, "aborted_candidate_gen4_acquire_rejected",
                 err == LV_E_STALE_HANDLE && tok(&diag, "slot.binding"), "err=%u", err);
        memset(&lease2, 0, sizeof(lease2));
        err = acquire_lease(g_slot, 5u, &lease2);
        m3_check(&ctx, "restored_old_gen5_acquire_ok", err == LV_OK && lease2.binding_gen == 5u,
                 "err=%u", err);
        g_svc.slots->release(g_svc.slots->ctx, &lease2, &diag);
    }

    /* ---- handover 4: abort at DRAINED (before fence) restores gen+1 ---- */
    compat = compat_default();
    memset(&info, 0, sizeof(info));
    err = ho_prepare(g_slot, 5u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
    if (err == LV_OK) hid = info.handover_id;
    m3_check(&ctx, "pre_fence_abort_prepared", err == LV_OK, "err=%u", err);
    memset(&info, 0, sizeof(info));
    if (err == LV_OK) err = ho_drain(hid, op(), &info, &diag);
    m3_check(&ctx, "pre_fence_abort_drained", err == LV_OK &&
             info.phase == LV_HANDOVER_PHASE_DRAINED, "err=%u phase=%u", err, info.phase);
    memset(&info, 0, sizeof(info));
    if (err == LV_OK) err = ho_abort(hid, op(), (lv_evidence){0}, &info, &diag);
    m3_check(&ctx, "abort_at_drained_restores_old_at_gen6_without_fence",
             err == LV_OK && info.phase == LV_HANDOVER_PHASE_ABORTED &&
             info.restored_binding_gen == 6u && info.new_binding_gen == 0u,
             "err=%u (%s) phase=%u restored=%llu new_gen=%llu", err,
             lvmps_err_name(err), info.phase,
             (unsigned long long)info.restored_binding_gen,
             (unsigned long long)info.new_binding_gen);

    /* ---- handover 5: abort restore/revalidate failure -> ISOLATED, no new rights ---- */
    compat = compat_default();
    memset(&info, 0, sizeof(info));
    err = ho_prepare(g_slot, 6u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
    if (err == LV_OK) hid = info.handover_id;
    memset(&info, 0, sizeof(info));
    if (err == LV_OK) err = ho_drain(hid, op(), &info, &diag);
    if (err == LV_OK) err = ho_fence(hid, op(), &info, &diag);
    m3_check(&ctx, "isolated_case_fenced_gen7", err == LV_OK &&
             info.phase == LV_HANDOVER_PHASE_FENCED && info.new_binding_gen == 7u,
             "err=%u phase=%u", err, info.phase);
    g_ho.reval_mode = 1;
    memset(&info, 0, sizeof(info));
    if (err == LV_OK) err = ho_abort(hid, op(), m3_evidence(), &info, &diag);
    rs = diag.reason;
    m3_check(&ctx, "abort_revalidate_failure_reports_isolated_not_aborted",
             err != LV_OK && info.phase == LV_HANDOVER_PHASE_ISOLATED &&
             tok(&diag, "handover.abort") &&
             info.last_revalidate.verdict != LV_TRI_LEGAL,
             "err=%u (%s) reason=%d phase=%u lr_verdict=%d detail=%s", err,
             lvmps_err_name(err), (int)rs, info.phase, (int)info.last_revalidate.verdict,
             diag.detail ? diag.detail : "");
    memset(&sb, 0, sizeof(sb));
    g_svc.slots->get_binding(g_svc.slots->ctx, g_slot, &sb, &diag);
    m3_check(&ctx, "isolated_slot_stops_accepting_new_rights",
             sb.state != LV_SLOT_STATE_BOUND,
             "slot_state=%u", sb.state);
    g_ho.reval_mode = 0;

    /* ---- handover 6 (new slot): controlled update allowed, DEFINITION_ADDITIVE, REINIT_ONLY ack, SERIALIZABLE state hooks ---- */
    err = mk_slot("m3v.ho.svc2", "m3v.ho.proto", LV_PROTOCOL_HANDOVER_STATELESS, g_oldp, &g_slot2);
    m3_check(&ctx, "second_slot_bound", err == LV_OK, "err=%u", err);
    if (err == LV_OK) {
        /* controlled update: type pin change allowed with governed op+evidence */
        compat = compat_default();
        lv_type_pin pin;
        memset(&pin, 0, sizeof(pin));
        pin.struct_size = (uint32_t)sizeof(pin);
        pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
        pin.type_id = LV_BASE_TYPE_MEMORY; pin.type_version = 1u; pin.content_hash = 0x5555ull;
        compat.new_type_pin = pin;
        compat.flags = LV_HANDOVER_COMPAT_CONTROLLED_UPDATE;
        compat.controlled_update_op = op();
        compat.controlled_update_evidence = m3_evidence();
        memset(&info, 0, sizeof(info));
        err = ho_prepare(g_slot2, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "controlled_update_type_pin_change_prepare_allowed",
                 err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINING,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        if (err == LV_OK) {
            uint64_t ctl_hid = info.handover_id;
            memset(&info, 0, sizeof(info));
            err = ho_abort(ctl_hid, op(), (lv_evidence){0}, &info, &diag);
        }
        /* controlled update with type pin change but missing governed op -> rejected */
        compat.flags = LV_HANDOVER_COMPAT_CONTROLLED_UPDATE;
        memset(&compat.controlled_update_op, 0, sizeof(compat.controlled_update_op));
        memset(&compat.controlled_update_evidence, 0, sizeof(compat.controlled_update_evidence));
        memset(&info, 0, sizeof(info));
        err = ho_prepare(g_slot2, 2u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        m3_check(&ctx, "controlled_update_missing_op_or_evidence_rejected",
                 err != LV_OK && tok(&diag, "handover.control"),
                 "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        /* DEFINITION_ADDITIVE: content change with evidence allowed */
        compat = compat_default();
        compat.flags = LV_HANDOVER_COMPAT_DEFINITION_ADDITIVE;
        compat.new_protocol_content_hash = 0x3333ull;
        compat.new_protocol_version = 2u;
        compat.definition_additive_evidence = m3_evidence();
        memset(&info, 0, sizeof(info));
        err = ho_prepare(g_slot2, 2u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "definition_additive_with_evidence_prepare_allowed",
                 err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINING,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        if (err == LV_OK) {
            uint64_t add_hid = info.handover_id;
            memset(&info, 0, sizeof(info));
            err = ho_abort(add_hid, op(), (lv_evidence){0}, &info, &diag);
        }
        /* content change without evidence rejected */
        compat = compat_default();
        compat.new_protocol_content_hash = 0x3333ull;
        compat.new_protocol_version = 2u;
        memset(&info, 0, sizeof(info));
        err = ho_prepare(g_slot2, 3u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        m3_check(&ctx, "content_change_without_additive_evidence_rejected",
                 err != LV_OK, "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                 diag.detail ? diag.detail : "");
        /* REINIT_ONLY without STATE_LOSS_ACK rejected; with ack allowed.
         * prepare.handover_class is the slot's current (old) class; the new class
         * is carried by compat.new_handover_class. */
        compat = compat_default();
        compat.old_handover_class = LV_PROTOCOL_HANDOVER_STATELESS;
        compat.new_handover_class = LV_PROTOCOL_HANDOVER_REINIT_ONLY;
        memset(&info, 0, sizeof(info));
        err = ho_prepare(g_slot2, 3u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "reinit_only_without_state_loss_ack_rejected",
                 err != LV_OK && tok(&diag, "handover.compat"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        compat.flags = LV_HANDOVER_COMPAT_STATE_LOSS_ACK;
        memset(&info, 0, sizeof(info));
        err = ho_prepare(g_slot2, 3u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, op(), &info, &diag);
        rs = diag.reason;
        m3_check(&ctx, "reinit_only_with_state_loss_ack_prepare_allowed",
                 err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINING,
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        if (err == LV_OK) {
            uint64_t re_hid = info.handover_id;
            memset(&info, 0, sizeof(info));
            err = ho_abort(re_hid, op(), (lv_evidence){0}, &info, &diag);
        }
    }

    /* ---- SERIALIZABLE: state_export at drain, export_baseline, state_restore at fence ---- */
    {
        lv_handover_baseline_decl sbase;
        m3_baseline_decl_init(&sbase, 1u, LVMPS_HANDOVER_DIGEST_FNV1A64,
                              LV_HANDOVER_BASELINE_STATE, "none");
        err = mk_slot("m3v.ho.ser", "m3v.ho.proto", LV_PROTOCOL_HANDOVER_SERIALIZABLE, g_oldp, &g_slot_ser);
        m3_check(&ctx, "serializable_slot_bound", err == LV_OK, "err=%u", err);
        if (err == LV_OK) {
            lv_handover_compat sc;
            m3_handover_compat_init(&sc, LV_MODE_RESTRICTED, LV_MODE_RESTRICTED,
                                    LV_PROTOCOL_HANDOVER_SERIALIZABLE, LV_PROTOCOL_HANDOVER_SERIALIZABLE,
                                    1u, 1u, 1u, 1u, 0u, 0u, 1u, 1u,
                                    M3_HO_SLOT_CONTENT, M3_HO_SLOT_CONTENT,
                                    M3_HO_SLOT_IFACE, M3_HO_SLOT_IFACE);
            int ec0 = g_ho.export_calls, rc0 = g_ho.restore_calls;
            memset(&info, 0, sizeof(info));
            err = ho_prepare(g_slot_ser, 1u, g_cand, LV_PROTOCOL_HANDOVER_SERIALIZABLE, &sc, &sbase, op(), &info, &diag);
            m3_check(&ctx, "serializable_prepare_ok", err == LV_OK, "err=%u (%s) detail=%s",
                     err, lvmps_err_name(err), diag.detail ? diag.detail : "");
            if (err == LV_OK) {
                uint64_t shid = info.handover_id;
                memset(&info, 0, sizeof(info));
                err = ho_drain(shid, op(), &info, &diag);
                /* export uses lv_bytes_out two-phase (size query + fetch): >= 1 call */
                m3_check(&ctx, "serializable_drain_calls_export_and_freezes_baseline",
                         err == LV_OK && info.phase == LV_HANDOVER_PHASE_DRAINED &&
                         g_ho.export_calls > ec0 && info.baseline_len == 8u,
                         "err=%u phase=%u export_calls=%d baseline_len=%llu", err,
                         info.phase, g_ho.export_calls,
                         (unsigned long long)info.baseline_len);
                /* export_baseline: query + fetch + digest */
                lv_bytes_out bo;
                uint8_t buf[16];
                memset(&bo, 0, sizeof(bo));
                bo.buf = NULL; bo.cap = 0u;
                lv_err e1 = g_svc.handover->export_baseline(g_svc.handover->ctx, shid, &bo, &diag);
                int qok = (e1 == LV_E_ARENA_FULL && bo.len == 8u);
                memset(buf, 0, sizeof(buf));
                bo.buf = buf; bo.cap = sizeof(buf); bo.len = 0u;
                lv_err e2 = g_svc.handover->export_baseline(g_svc.handover->ctx, shid, &bo, &diag);
                uint64_t got = 0;
                for (int i = 0; i < 8 && i < (int)bo.len; i++) got |= ((uint64_t)buf[i]) << (8 * i);
                m3_check(&ctx, "export_baseline_query_then_bytes_match_frozen_state",
                         qok && e2 == LV_OK && bo.len == 8u &&
                         got == g_ho.baseline_value,
                         "qok=%d e1=%u e2=%u len=%zu got=%llx want=%llx", qok, e1, e2,
                         bo.len, (unsigned long long)got,
                         (unsigned long long)g_ho.baseline_value);
                memset(&info, 0, sizeof(info));
                err = ho_fence(shid, op(), &info, &diag);
                m3_check(&ctx, "serializable_fence_calls_restore",
                         err == LV_OK && info.phase == LV_HANDOVER_PHASE_FENCED &&
                         g_ho.restore_calls == rc0 + 1 &&
                         g_ho.restored_value == g_ho.baseline_value,
                         "err=%u phase=%u restore_calls=%d restored=%llx", err,
                         info.phase, g_ho.restore_calls,
                         (unsigned long long)g_ho.restored_value);
                memset(&info, 0, sizeof(info));
                err = ho_commit(shid, op(), &info, &diag);
                if (err == LV_OK) err = ho_retire(shid, op(), &info, &diag);
                m3_check(&ctx, "serializable_commit_and_retire_ok",
                         err == LV_OK && info.phase == LV_HANDOVER_PHASE_RETIRED,
                         "err=%u phase=%u", err, info.phase);
            }
        }
    }

    /* ---- idempotent same control op on a step ---- */
    {
        err = mk_slot("m3v.ho.svc3", "m3v.ho.proto", LV_PROTOCOL_HANDOVER_STATELESS, g_oldp, &g_slot3);
        m3_check(&ctx, "third_slot_bound", err == LV_OK, "err=%u", err);
        if (err == LV_OK) {
            lv_op_id prep_op = op();
            lv_op_id drain_op = op();
            lv_handover_info i1, i2;
            compat = compat_default();
            memset(&i1, 0, sizeof(i1));
            err = ho_prepare(g_slot3, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, prep_op, &i1, &diag);
            m3_check(&ctx, "idempotency_prepare_ok", err == LV_OK, "err=%u", err);
            if (err == LV_OK) {
                uint64_t ih = i1.handover_id;
                memset(&i2, 0, sizeof(i2));
                lv_err e2 = ho_prepare(g_slot3, 1u, g_cand, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, prep_op, &i2, &diag);
                m3_check(&ctx, "prepare_replay_same_op_returns_existing_handover",
                         e2 == LV_OK && i2.handover_id == ih,
                         "e2=%u id=%llu want=%llu", e2, (unsigned long long)i2.handover_id,
                         (unsigned long long)ih);
                memset(&i1, 0, sizeof(i1));
                e2 = ho_drain(ih, drain_op, &i1, &diag);
                lv_err e3 = ho_drain(ih, drain_op, &i1, &diag);
                m3_check(&ctx, "drain_replay_same_op_idempotent_no_duplicate_state",
                         e2 == LV_OK && e3 == LV_OK && i1.phase == LV_HANDOVER_PHASE_DRAINED,
                         "e2=%u e3=%u phase=%u", e2, e3, i1.phase);
                /* same op for different candidate rejected */
                lv_handover_info i3;
                memset(&i3, 0, sizeof(i3));
                e2 = ho_prepare(g_slot3, 1u, g_oldp, LV_PROTOCOL_HANDOVER_STATELESS, &compat, &base, prep_op, &i3, &diag);
                m3_check(&ctx, "same_control_op_different_candidate_rejected",
                         e2 != LV_OK && tok(&diag, "handover.control"),
                         "err=%u (%s) detail=%s", e2, lvmps_err_name(e2),
                         diag.detail ? diag.detail : "");
            }
        }
    }

    /* ---- stats ---- */
    {
        lv_handover_stats st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.handover->stats(g_svc.handover->ctx, &st, &diag);
        m3_check(&ctx, "handover_stats_nonzero_and_reject_counters",
                 err == LV_OK && st.prepared >= 8u && st.drained >= 6u &&
                 st.fenced_total >= 4u && st.committed_total >= 2u &&
                 st.retired_total >= 2u && st.aborted_total >= 4u &&
                 st.isolated_total >= 1u && st.revalidate_rejects >= 3u &&
                 st.prepare_rejects >= 1u,
                 "err=%u prepared=%llu drained=%llu fenced=%llu committed=%llu retired=%llu aborted=%llu isolated=%llu reval_rej=%llu prep_rej=%llu",
                 err, (unsigned long long)st.prepared, (unsigned long long)st.drained,
                 (unsigned long long)st.fenced_total, (unsigned long long)st.committed_total,
                 (unsigned long long)st.retired_total, (unsigned long long)st.aborted_total,
                 (unsigned long long)st.isolated_total,
                 (unsigned long long)st.revalidate_rejects,
                 (unsigned long long)st.prepare_rejects);
    }

    return m3_finish(&ctx);
}

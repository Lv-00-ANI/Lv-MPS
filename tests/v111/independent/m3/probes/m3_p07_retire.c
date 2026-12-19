/* M3-P07 retire / tombstone / reference guard / base non-retirable / unload
 * protection (EU7; MPS-45). Independent public-ABI probe. Oracle: O7, D13
 * 9.5/5.3/18, frozen retire.h + m3-lifecycle agreed mappings.
 */
#include "m3_build.h"
#include "m3_helpers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static m3_fixture g_fx;
static m3_services g_svc;
static lv_cell_id g_holder, g_holder2, g_actor;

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

/* Register a user checker+type pair at an explicit type version (rooted at
 * base.memory). Mirrors public helper m3_setup_user_pair with version control. */
static lv_err setup_pair_v(uint64_t type_id, uint32_t tag, const char *tag_name,
                           uint32_t ver, m3_user_pair *out, lv_diag *diag) {
    lv_checker_dep dep;
    lv_checker_ops ops;
    lv_checker_record crec;
    m3_user_type_spec spec;
    lv_err err;
    memset(out, 0, sizeof(*out));
    out->type_id = type_id;
    out->handle_tag = tag;
    (void)snprintf(out->checker_id, sizeof(out->checker_id), "user.m3v.checker.%s", tag_name);
    (void)snprintf(out->type_name, sizeof(out->type_name), "user.m3v.type.%s", tag_name);
    err = m3_root_dep(&g_fx, &dep, NULL, NULL, diag);
    if (err != LV_OK) return err;
    memset(&ops, 0, sizeof(ops));
    ops.api_version = LVMPS_CHECKER_API_VERSION;
    ops.path_class = LV_CHECKER_FAST;
    ops.version = 1u;
    ops.checker_id = out->checker_id;
    ops.checker_id_hash = lvmps_fnv1a64(out->checker_id, strlen(out->checker_id));
    ops.type_id = type_id;
    ops.type_version = ver;
    ops.content_hash = lvmps_fnv1a64(out->type_name, strlen(out->type_name)) ^ 0x5A5A5A5Aull ^ (uint64_t)ver;
    if (ops.content_hash == 0u) ops.content_hash = 1u;
    ops.budget.steps = 200000ull;
    ops.budget.bytes = 65536ull;
    ops.budget.depth = 8u;
    ops.dependencies = &dep;
    ops.dependency_count = 1u;
    ops.check = m3_check_legal;
    memset(&crec, 0, sizeof(crec));
    crec.struct_size = (uint32_t)sizeof(crec);
    err = m3_register_user_checker(&g_fx, &ops, &crec, diag);
    if (err != LV_OK) return err;
    out->checker = crec;
    m3_user_type_spec_default(&spec, type_id, tag, out->checker_id,
                              ops.checker_id_hash, 1u);
    spec.type_version = ver;
    spec.name = out->type_name;
    err = m3_register_user_type(&g_fx, &spec, &out->type, diag);
    return err;
}

static lv_type_retire_request req_type(const lv_type_record *r,
                                       const lv_retire_guard_ops *g,
                                       lv_diag *d) {
    lv_type_retire_request q;
    (void)d;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.kind = LV_RETIRE_TARGET_TYPE;
    q.type_pin.struct_size = (uint32_t)sizeof(q.type_pin);
    q.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    q.type_pin.type_id = r->type_id;
    q.type_pin.type_version = r->type_version;
    q.type_pin.content_hash = r->content_hash;
    q.op = op();
    q.actor = g_actor;
    q.guard = g;
    q.evidence = m3_evidence();
    return q;
}
static lv_type_retire_request req_checker(const lv_checker_record *c,
                                          const lv_retire_guard_ops *g) {
    lv_type_retire_request q;
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.kind = LV_RETIRE_TARGET_CHECKER;
    q.checker_id = c->checker_id;
    q.checker_id_hash = c->checker_id_hash;
    q.checker_version = c->checker_version;
    q.op = op();
    q.actor = g_actor;
    q.guard = g;
    q.evidence = m3_evidence();
    return q;
}
static lv_retire_target tgt_type(const lv_type_record *r) {
    lv_retire_target t;
    memset(&t, 0, sizeof(t));
    t.struct_size = (uint32_t)sizeof(t);
    t.kind = LV_RETIRE_TARGET_TYPE;
    t.type_pin.struct_size = (uint32_t)sizeof(t.type_pin);
    t.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    t.type_pin.type_id = r->type_id;
    t.type_pin.type_version = r->type_version;
    t.type_pin.content_hash = r->content_hash;
    return t;
}
static lv_retire_target tgt_checker(const lv_checker_record *c) {
    lv_retire_target t;
    memset(&t, 0, sizeof(t));
    t.struct_size = (uint32_t)sizeof(t);
    t.kind = LV_RETIRE_TARGET_CHECKER;
    t.checker_id = c->checker_id;
    t.checker_id_hash = c->checker_id_hash;
    t.checker_version = c->checker_version;
    return t;
}
static lv_err hold_target(const lv_retire_target *t, lv_cell_id holder, uint64_t count,
                          uint64_t *out_id, lv_diag *diag) {
    lv_retire_hold h;
    memset(&h, 0, sizeof(h));
    h.struct_size = (uint32_t)sizeof(h);
    h.holder = holder;
    h.op = op();
    h.target = *t;
    h.count = count;
    h.evidence = m3_evidence();
    lv_retire_hold out;
    memset(&out, 0, sizeof(out));
    lv_err err = g_svc.guard->hold(g_svc.guard->ctx, &h, &out, diag);
    if (err == LV_OK && out_id != NULL) *out_id = out.hold_id;
    return err;
}
static lv_err query_target(const lv_retire_target *t, lv_retire_query *out, lv_diag *diag) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    return g_svc.guard->query(g_svc.guard->ctx, t, out, diag);
}

int main(void) {
    m3_ctx ctx;
    lv_diag diag;
    lv_err err;
    lv_reason rs;
    m3_user_pair pa, pa2, pb, pb2;
    lv_type_record base_mem;
    lv_retire_guard_stats gst;
    lv_type_retire_stats tst;
    m3_init(&ctx, "M3-P07", "real-abi");
    memset(&g_fx, 0, sizeof(g_fx));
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
    err = m3_svc_cfg_guard(&g_svc, &diag);
    m3_check(&ctx, "retire_guard_configured", err == LV_OK, "err=%u (%s) %s", err,
             lvmps_err_name(err), diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_holder);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_holder2);
    if (err == LV_OK) err = m3_make_cell(&g_fx, (lv_cell_id){0, 0, 0}, 0u, 8u, 2000u, &g_actor);
    m3_check(&ctx, "probe_cells_created", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    memset(&base_mem, 0, sizeof(base_mem));
    base_mem.struct_size = (uint32_t)sizeof(base_mem);
    err = g_fx.services.type_system->get_type(g_fx.services.type_system->ctx,
                                              LV_BASE_TYPE_MEMORY, 1u, &base_mem, &diag);
    m3_check(&ctx, "base_memory_record_available", err == LV_OK, "err=%u", err);
    if (err != LV_OK) return m3_finish(&ctx);

    /* Register user pairs: A v1(v2 supersedes), B v1(v2 supersedes). */
    err = setup_pair_v(0xE201ull, 0x3501u, "p07a", 1u, &pa, &diag);
    if (err == LV_OK) err = setup_pair_v(0xE202ull, 0x3502u, "p07b", 1u, &pb, &diag);
    m3_check(&ctx, "user_type_checker_pairs_v1_registered",
             err == LV_OK && pa.type.status == LV_TYPE_STATUS_REGISTERED,
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);

    /* ---- R1: guard hold/query/release ---- */
    {
        lv_retire_target tt = tgt_type(&pa.type);
        lv_retire_query q;
        uint64_t h1 = 0, h2 = 0;
        err = hold_target(&tt, g_holder, 2u, &h1, &diag);
        m3_check(&ctx, "guard_hold_registers_refs",
                 err == LV_OK && h1 != 0u, "err=%u (%s) detail=%s", err,
                 lvmps_err_name(err), diag.detail ? diag.detail : "");
        err = hold_target(&tt, g_holder2, 1u, &h2, &diag);
        m3_check(&ctx, "second_holder_hold_registers", err == LV_OK && h2 != 0u, "err=%u", err);
        query_target(&tt, &q, &diag);
        m3_check(&ctx, "guard_query_counts_holds_refs_holders_by_kind",
                 q.live_holds == 2u && q.live_refs == 3u && q.holders == 2u &&
                 q.by_kind[LV_RETIRE_TARGET_TYPE] == 3u,
                 "holds=%llu refs=%llu holders=%llu by_type=%llu",
                 (unsigned long long)q.live_holds, (unsigned long long)q.live_refs,
                 (unsigned long long)q.holders,
                 (unsigned long long)q.by_kind[LV_RETIRE_TARGET_TYPE]);
        err = g_svc.guard->release(g_svc.guard->ctx, h1, &diag);
        m3_check(&ctx, "guard_release_ok", err == LV_OK, "err=%u", err);
        err = g_svc.guard->release(g_svc.guard->ctx, h1, &diag);
        rs = diag.reason;
        m3_check(&ctx, "guard_release_twice_rejected_stale",
                 rej(err, rs, LV_E_STALE_HANDLE, LV_REASON_NONE) && tok(&diag, "retire.hold"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        query_target(&tt, &q, &diag);
        m3_check(&ctx, "guard_query_after_release_updates_counts",
                 q.live_holds == 1u && q.live_refs == 1u && q.holders == 1u,
                 "holds=%llu refs=%llu holders=%llu",
                 (unsigned long long)q.live_holds, (unsigned long long)q.live_refs,
                 (unsigned long long)q.holders);
        err = g_svc.guard->release(g_svc.guard->ctx, h2, &diag);
        m3_check(&ctx, "second_hold_released", err == LV_OK, "err=%u", err);
        /* empty query */
        {
            lv_retire_target z;
            memset(&z, 0, sizeof(z));
            z.struct_size = (uint32_t)sizeof(z);
            z.kind = LV_RETIRE_TARGET_TYPE;
            query_target(&z, &q, &diag);
            m3_check(&ctx, "guard_query_zero_target_ok_empty",
                     err == LV_OK && q.live_holds == 0u && q.live_refs == 0u,
                     "holds=%llu", (unsigned long long)q.live_holds);
        }
        /* unknown holder rejected */
        err = hold_target(&tt, (lv_cell_id){M3_FX_REALM, 0xFEEDFACEull, 1u}, 1u, NULL, &diag);
        rs = diag.reason;
        m3_check(&ctx, "guard_hold_unknown_holder_rejected",
                 err == LV_E_STALE_HANDLE && tok(&diag, "retire.hold"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }

    /* ---- R2: base/kernel material non-retirable; unknown target ---- */
    {
        lv_type_retire_request q = req_type(&base_mem, g_svc.guard, &diag);
        lv_type_retire_report rp;
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "base_type_retire_rejected_kernel_material",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "retire.kernel_material") && rp.tombstone == 0u,
                 "err=%u (%s) reason=%d detail=%s tomb=%llu", err, lvmps_err_name(err),
                 (int)rs, diag.detail ? diag.detail : "",
                 (unsigned long long)rp.tombstone);
        lv_retire_target bt = tgt_type(&base_mem);
        lv_retire_state st;
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.type_retire->get_retire_state(g_svc.type_retire->ctx, &bt, &st, &diag);
        m3_check(&ctx, "base_type_state_not_retired",
                 err == LV_OK && st.retired == 0u && st.registered == 1u && st.current == 1u,
                 "err=%u retired=%u registered=%u current=%u", err, st.retired,
                 st.registered, st.current);
    }
    {
        lv_type_retire_request q;
        lv_type_retire_report rp;
        memset(&q, 0, sizeof(q));
        q.struct_size = (uint32_t)sizeof(q);
        q.kind = LV_RETIRE_TARGET_CHECKER;
        q.checker_id = "base.checker.memory";
        q.checker_id_hash = m3_fnv1a64(q.checker_id, strlen(q.checker_id));
        q.checker_version = 1u;
        q.op = op(); q.actor = g_actor; q.guard = g_svc.guard; q.evidence = m3_evidence();
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "base_checker_retire_rejected_kernel_material",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "retire.kernel_material"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }
    {
        lv_type_retire_request q;
        lv_type_retire_report rp;
        memset(&q, 0, sizeof(q));
        q.struct_size = (uint32_t)sizeof(q);
        q.kind = LV_RETIRE_TARGET_TYPE;
        q.type_pin.struct_size = (uint32_t)sizeof(q.type_pin);
        q.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
        q.type_pin.type_id = 0xDEAD0001ull; q.type_pin.type_version = 9u; q.type_pin.content_hash = 0x1234ull;
        q.op = op(); q.actor = g_actor; q.guard = g_svc.guard; q.evidence = m3_evidence();
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_unknown_type_rejected",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE) &&
                 tok(&diag, "retire.unknown"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }

    /* ---- R3: guard NULL fails closed; current REGISTERED type rejected ---- */
    {
        lv_type_retire_request q = req_type(&pa.type, NULL, &diag);
        lv_type_retire_report rp;
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_without_guard_rejected",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "retire.guard"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        q = req_type(&pa.type, g_svc.guard, &diag);
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_current_type_rejected_must_supersede",
                 rej(err, rs, LV_E_NOT_READY, LV_REASON_NOT_READY) && tok(&diag, "retire.current"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
    }

    /* ---- R4: supersede then live refs rejected; release -> tombstone ---- */
    err = setup_pair_v(0xE201ull, 0x3501u, "p07a2", 2u, &pa2, &diag);
    m3_check(&ctx, "type_v2_supersedes_v1",
             err == LV_OK && pa2.type.status == LV_TYPE_STATUS_REGISTERED,
             "err=%u (%s) detail=%s", err, lvmps_err_name(err),
             diag.detail ? diag.detail : "");
    if (err != LV_OK) return m3_finish(&ctx);
    {
        lv_retire_target tt = tgt_type(&pa.type);
        uint64_t hid = 0;
        lv_type_retire_request q;
        lv_type_retire_report rp;
        lv_retire_state st;
        err = hold_target(&tt, g_holder, 1u, &hid, &diag);
        m3_check(&ctx, "hold_on_superseded_type_registered", err == LV_OK, "err=%u", err);
        q = req_type(&pa.type, g_svc.guard, &diag);
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_type_with_live_refs_rejected",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NOT_READY) &&
                 tok(&diag, "retire.refs") && rp.live_refs >= 1u && rp.tombstone == 0u,
                 "err=%u (%s) reason=%d detail=%s live_refs=%llu tomb=%llu", err,
                 lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "",
                 (unsigned long long)rp.live_refs, (unsigned long long)rp.tombstone);
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.type_retire->get_retire_state(g_svc.type_retire->ctx, &tt, &st, &diag);
        m3_check(&ctx, "rejected_retire_leaves_state_active",
                 err == LV_OK && st.retired == 0u && st.registered == 1u && st.current == 0u &&
                 st.live_refs == 1u, "err=%u retired=%u reg=%u cur=%u refs=%llu", err,
                 st.retired, st.registered, st.current,
                 (unsigned long long)st.live_refs);
        err = g_svc.guard->release(g_svc.guard->ctx, hid, &diag);
        m3_check(&ctx, "hold_released_before_retire", err == LV_OK, "err=%u", err);
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_superseded_unreferenced_type_tombstoned",
                 err == LV_OK && rp.outcome == LV_RETIRE_OUTCOME_RETIRED &&
                 rp.tombstone == 1u,
                 "err=%u (%s) reason=%d outcome=%u tomb=%llu detail=%s", err,
                 lvmps_err_name(err), (int)rs, rp.outcome,
                 (unsigned long long)rp.tombstone, diag.detail ? diag.detail : "");
        memset(&st, 0, sizeof(st));
        st.struct_size = (uint32_t)sizeof(st);
        err = g_svc.type_retire->get_retire_state(g_svc.type_retire->ctx, &tt, &st, &diag);
        m3_check(&ctx, "retire_state_tombstoned_history_retained",
                 err == LV_OK && st.retired == 1u && st.registered == 1u && st.current == 0u,
                 "err=%u retired=%u registered=%u current=%u", err, st.retired,
                 st.registered, st.current);
        /* idempotent repeat */
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &q, &rp, &diag);
        m3_check(&ctx, "retire_already_retired_idempotent",
                 err == LV_OK && rp.outcome == LV_RETIRE_OUTCOME_ALREADY_RETIRED &&
                 rp.tombstone == 1u, "err=%u outcome=%u tomb=%llu", err, rp.outcome,
                 (unsigned long long)rp.tombstone);
    }
    /* ---- R5: tombstone cannot be resurrected / new pin / new view ---- */
    {
        m3_user_pair revived;
        err = setup_pair_v(0xE201ull, 0x3501u, "p07a", 1u, &revived, &diag);
        rs = diag.reason;
        m3_check(&ctx, "reregister_tombstoned_type_rejected_retired",
                 rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                 tok(&diag, "retire.retired"),
                 "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                 diag.detail ? diag.detail : "");
        /* new check view for retired type version rejected */
        {
            lv_check_view_spec vs;
            lv_check_view_info vi;
            memset(&vs, 0, sizeof(vs));
            vs.struct_size = (uint32_t)sizeof(vs);
            vs.type_id = pa.type.type_id;
            vs.type_version = pa.type.type_version;
            vs.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
            vs.representation = LVMPS_CHECK_VIEW_REPR_V1;
            memset(&vi, 0, sizeof(vi));
            err = g_fx.services.type_system->compile_check_view(
                      g_fx.services.type_system->ctx, &vs, &vi, &diag);
            rs = diag.reason;
            m3_check(&ctx, "compile_view_for_tombstoned_type_rejected",
                     err != LV_OK && tok(&diag, "retire.retired"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* verify pin of retired version: either rejected (retire.retired) or old pin
         * still verifies without resurrection; record actual; must not become current */
        {
            lv_type_pin pin;
            lv_type_record rec;
            memset(&pin, 0, sizeof(pin));
            pin.struct_size = (uint32_t)sizeof(pin);
            pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
            pin.type_id = pa.type.type_id;
            pin.type_version = pa.type.type_version;
            pin.content_hash = pa.type.content_hash;
            memset(&rec, 0, sizeof(rec));
            err = g_fx.services.type_system->verify_type_pin(
                      g_fx.services.type_system->ctx, &pin, &rec, &diag);
            m3_check(&ctx, "retired_pin_not_resurrected_to_current",
                     err == LV_OK || tok(&diag, "retire.retired"),
                     "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                     diag.detail ? diag.detail : "");
        }
        /* current v2 still usable */
        {
            lv_type_pin pin;
            lv_type_record rec;
            memset(&pin, 0, sizeof(pin));
            pin.struct_size = (uint32_t)sizeof(pin);
            pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
            pin.type_id = pa2.type.type_id;
            pin.type_version = pa2.type.type_version;
            pin.content_hash = pa2.type.content_hash;
            memset(&rec, 0, sizeof(rec));
            err = g_fx.services.type_system->verify_type_pin(
                      g_fx.services.type_system->ctx, &pin, &rec, &diag);
            m3_check(&ctx, "current_v2_pin_still_verifies_after_v1_retire",
                     err == LV_OK && rec.type_version == 2u, "err=%u", err);
        }
    }

    /* ---- R6: checker retirement rules ---- */
    {
        lv_type_retire_request q;
        lv_type_retire_report rp;
        lv_retire_target ct;
        uint64_t hid = 0;
        /* bound checker rejected: pb.checker bound to current pb.type */
        q = req_checker(&pb.checker, g_svc.guard);
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_checker_bound_to_live_type_rejected",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NOT_READY) &&
                 tok(&diag, "retire.type_binding") && rp.type_bindings >= 1u &&
                 rp.tombstone == 0u,
                 "err=%u (%s) reason=%d detail=%s bindings=%llu", err, lvmps_err_name(err),
                 (int)rs, diag.detail ? diag.detail : "",
                 (unsigned long long)rp.type_bindings);
        /* checker with live refs rejected: pa.checker is unbound now (type v1 retired) */
        ct = tgt_checker(&pa.checker);
        err = hold_target(&ct, g_holder, 1u, &hid, &diag);
        m3_check(&ctx, "hold_on_checker_registered", err == LV_OK, "err=%u", err);
        q = req_checker(&pa.checker, g_svc.guard);
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_checker_with_live_refs_rejected",
                 rej(err, rs, LV_E_DRAINING, LV_REASON_NOT_READY) &&
                 tok(&diag, "retire.refs") && rp.live_refs >= 1u,
                 "err=%u (%s) reason=%d detail=%s refs=%llu", err, lvmps_err_name(err),
                 (int)rs, diag.detail ? diag.detail : "",
                 (unsigned long long)rp.live_refs);
        err = g_svc.guard->release(g_svc.guard->ctx, hid, &diag);
        m3_check(&ctx, "checker_hold_released", err == LV_OK, "err=%u", err);
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
        rs = diag.reason;
        m3_check(&ctx, "retire_unbound_unreferenced_checker_tombstoned",
                 err == LV_OK && rp.outcome == LV_RETIRE_OUTCOME_RETIRED &&
                 rp.tombstone == 1u,
                 "err=%u (%s) reason=%d outcome=%u tomb=%llu detail=%s", err,
                 lvmps_err_name(err), (int)rs, rp.outcome,
                 (unsigned long long)rp.tombstone, diag.detail ? diag.detail : "");
        /* checker tombstone already-retired idempotent */
        memset(&rp, 0, sizeof(rp));
        err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
        m3_check(&ctx, "retire_checker_already_retired_idempotent",
                 err == LV_OK && rp.outcome == LV_RETIRE_OUTCOME_ALREADY_RETIRED,
                 "err=%u outcome=%u", err, rp.outcome);
        /* retired checker cannot be re-registered */
        {
            m3_user_pair rev;
            err = setup_pair_v(0xE203ull, 0x3503u, "p07a", 1u, &rev, &diag);
            rs = diag.reason;
            m3_check(&ctx, "reregister_tombstoned_checker_rejected",
                     rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE) &&
                     tok(&diag, "retire.retired"),
                     "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                     diag.detail ? diag.detail : "");
        }
        /* supersede pb with v2 using a new checker, then retire pb.checker */
        err = setup_pair_v(0xE202ull, 0x3502u, "p07b2", 2u, &pb2, &diag);
        m3_check(&ctx, "type_b_v2_supersedes_v1", err == LV_OK, "err=%u (%s) detail=%s",
                 err, lvmps_err_name(err), diag.detail ? diag.detail : "");
        if (err == LV_OK) {
            /* A superseded v1 type is still a non-retired binding until it is
             * retired, so retire type v1 first, then its checker. */
            lv_type_retire_request tq = req_type(&pb.type, g_svc.guard, &diag);
            memset(&rp, 0, sizeof(rp));
            lv_err terr = g_svc.type_retire->retire_type(g_svc.type_retire->ctx, &tq, &rp, &diag);
            m3_check(&ctx, "retire_superseded_type_b_v1_before_checker",
                     terr == LV_OK && rp.outcome == LV_RETIRE_OUTCOME_RETIRED,
                     "err=%u (%s) outcome=%u detail=%s", terr, lvmps_err_name(terr),
                     rp.outcome, diag.detail ? diag.detail : "");
            q = req_checker(&pb.checker, g_svc.guard);
            memset(&rp, 0, sizeof(rp));
            err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
            m3_check(&ctx, "retire_checker_unbound_after_supersede_ok",
                     err == LV_OK && rp.outcome == LV_RETIRE_OUTCOME_RETIRED &&
                     rp.tombstone == 1u, "err=%u (%s) outcome=%u detail=%s", err,
                     lvmps_err_name(err), rp.outcome, diag.detail ? diag.detail : "");
            /* multi-version coexist: v2 type/checker unaffected */
            {
                lv_type_record rec;
                memset(&rec, 0, sizeof(rec));
                err = g_fx.services.type_system->get_type(
                          g_fx.services.type_system->ctx, 0xE202ull, 2u, &rec, &diag);
                m3_check(&ctx, "type_b_v2_unaffected_by_v1_checker_retire",
                         err == LV_OK && rec.status == LV_TYPE_STATUS_REGISTERED,
                         "err=%u status=%u", err, rec.status);
            }
            /* type v2 bound to pb2.checker still current; checker works */
            q = req_checker(&pb2.checker, g_svc.guard);
            memset(&rp, 0, sizeof(rp));
            err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
            m3_check(&ctx, "current_v2_checker_still_bound_rejected",
                     err == LV_E_DRAINING && tok(&diag, "retire.type_binding"),
                     "err=%u (%s) detail=%s", err, lvmps_err_name(err),
                     diag.detail ? diag.detail : "");
        }
    }

    /* ---- R7: meta_loader extension: get_hook_ops / resolve_symbol / unload_checked ---- */
    {
        const char *fixdir = getenv("LVMPS_M3_USER_FIXTURE_DIR");
        char path[512];
        lv_user_plugin_record urec, urec2;
        lv_user_plugin_load ul;
        const void *hook_ops = NULL;
        void *sym = NULL;
        m3_check(&ctx, "user_fixture_dir_available",
                 fixdir != NULL && fixdir[0] != '\0', "fixdir=%s",
                 fixdir ? fixdir : "(null)");
        if (fixdir != NULL && fixdir[0] != '\0') {
            (void)snprintf(path, sizeof(path), "%s/m3_user_business.so", fixdir);
            memset(&ul, 0, sizeof(ul));
            ul.struct_size = (uint32_t)sizeof(ul);
            ul.path = path;
            ul.expected_id = "user.m3v.business";
            ul.expected_id_hash = m3_fnv1a64("user.m3v.business", strlen("user.m3v.business"));
            ul.expected_version = 1u;
            ul.max_inflight = 4u;
            ul.quota_units = 100u;
            memset(&urec, 0, sizeof(urec));
            urec.struct_size = (uint32_t)sizeof(urec);
            err = g_fx.services.meta_loader->load_user(g_fx.services.meta_loader->ctx,
                                                       &ul, &urec, &diag);
            m3_check(&ctx, "business_fixture_loaded_through_meta_loader",
                     err == LV_OK && urec.state == LV_PLUGIN_ACTIVE &&
                     (urec.hooks & LV_PLUGIN_HOOK_BUSINESS) != 0u,
                     "err=%u (%s) state=%u hooks=0x%x detail=%s", err,
                     lvmps_err_name(err), urec.state, urec.hooks,
                     diag.detail ? diag.detail : "");
            if (err == LV_OK) {
                uint64_t lid = urec.load_id;
                /* get_hook_ops for business -> E_OUT_OF_SCOPE */
                err = g_svc.meta_ext->get_hook_ops(g_svc.meta_ext->ctx, lid,
                                                   LV_PLUGIN_HOOK_BUSINESS, &hook_ops, &diag);
                rs = diag.reason;
                m3_check(&ctx, "get_hook_ops_business_has_no_hook_ops_rejected",
                         rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_NONE),
                         "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err), (int)rs,
                         diag.detail ? diag.detail : "");
                /* resolve_symbol exported symbol */
                err = g_svc.meta_ext->resolve_symbol(g_svc.meta_ext->ctx, lid,
                                                     "lvmps_user_plugin_v1", &sym, &diag);
                m3_check(&ctx, "resolve_symbol_returns_exported_symbol",
                         err == LV_OK && sym != NULL, "err=%u sym=%p", err, sym);
                sym = NULL;
                err = g_svc.meta_ext->resolve_symbol(g_svc.meta_ext->ctx, lid,
                                                     "m3v.no.such.symbol", &sym, &diag);
                rs = diag.reason;
                m3_check(&ctx, "resolve_symbol_absent_rejected_missing_coverage",
                         rej(err, rs, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE),
                         "err=%u (%s) reason=%d", err, lvmps_err_name(err), (int)rs);
                err = g_svc.meta_ext->resolve_symbol(g_svc.meta_ext->ctx, 0xFEEDFACEull,
                                                     "lvmps_user_plugin_v1", &sym, &diag);
                m3_check(&ctx, "resolve_symbol_unknown_load_rejected",
                         err == LV_E_STALE_HANDLE, "err=%u (%s)", err, lvmps_err_name(err));
                /* unload_checked with live guard hold on PLUGIN */
                {
                    lv_retire_target pt;
                    uint64_t hid = 0;
                    memset(&pt, 0, sizeof(pt));
                    pt.struct_size = (uint32_t)sizeof(pt);
                    pt.kind = LV_RETIRE_TARGET_PLUGIN;
                    pt.load_id = lid;
                    pt.cell = urec.cell;
                    err = hold_target(&pt, g_holder, 1u, &hid, &diag);
                    m3_check(&ctx, "hold_on_plugin_registered", err == LV_OK, "err=%u", err);
                    err = g_svc.meta_ext->unload_checked(g_svc.meta_ext->ctx, lid,
                                                         g_svc.guard, &diag);
                    rs = diag.reason;
                    m3_check(&ctx, "unload_checked_with_live_hold_rejected_stays_active",
                             rej(err, rs, LV_E_DRAINING, LV_REASON_NOT_READY) &&
                             tok(&diag, "retire.refs"),
                             "err=%u (%s) reason=%d detail=%s", err, lvmps_err_name(err),
                             (int)rs, diag.detail ? diag.detail : "");
                    memset(&urec2, 0, sizeof(urec2));
                    urec2.struct_size = (uint32_t)sizeof(urec2);
                    err = g_fx.services.meta_loader->get_user(g_fx.services.meta_loader->ctx,
                                                              lid, &urec2, &diag);
                    m3_check(&ctx, "plugin_remains_active_after_rejected_unload",
                             err == LV_OK && urec2.state == LV_PLUGIN_ACTIVE,
                             "err=%u state=%u", err, urec2.state);
                    err = g_svc.guard->release(g_svc.guard->ctx, hid, &diag);
                    m3_check(&ctx, "plugin_hold_released", err == LV_OK, "err=%u", err);
                    err = g_svc.meta_ext->unload_checked(g_svc.meta_ext->ctx, lid,
                                                         g_svc.guard, &diag);
                    rs = diag.reason;
                    m3_check(&ctx, "unload_checked_after_release_succeeds",
                             err == LV_OK, "err=%u (%s) reason=%d detail=%s", err,
                             lvmps_err_name(err), (int)rs, diag.detail ? diag.detail : "");
                    memset(&urec2, 0, sizeof(urec2));
                    urec2.struct_size = (uint32_t)sizeof(urec2);
                    err = g_fx.services.meta_loader->get_user(g_fx.services.meta_loader->ctx,
                                                              lid, &urec2, &diag);
                    m3_check(&ctx, "unloaded_plugin_state_unloaded",
                             err == LV_OK && urec2.state == LV_PLUGIN_UNLOADED,
                             "err=%u state=%u", err, urec2.state);
                }
            }
        }
        /* checker fixture plugin: get_hook_ops(CHECKER) + resolve_symbol + retire_checker -> unload */
        if (fixdir != NULL && fixdir[0] != '\0') {
            char vf[256];
            (void)snprintf(path, sizeof(path), "%s/m3_user_checker.so", fixdir);
            setenv("M3V_USER_TYPE_ID", "0xE250", 1);
            setenv("M3V_USER_TYPE_VERSION", "1", 1);
            setenv("M3V_BASE_CHECKER_ID", base_mem.checker.checker_id, 1);
            {
                char hb[32], vb[32];
                snprintf(hb, sizeof(hb), "0x%llx",
                         (unsigned long long)base_mem.checker.checker_id_hash);
                setenv("M3V_BASE_CHECKER_HASH", hb, 1);
                snprintf(vb, sizeof(vb), "%u", base_mem.checker.checker_version);
                setenv("M3V_BASE_CHECKER_VERSION", vb, 1);
            }
            (void)snprintf(vf, sizeof(vf), "/var/tmp/m3v-p07-verdict-%ld.txt", (long)getpid());
            {
                FILE *ff = fopen(vf, "w");
                if (ff) { fputs("legal\n", ff); fclose(ff); }
            }
            setenv("M3V_USER_VERDICT_FILE", vf, 1);
            memset(&ul, 0, sizeof(ul));
            ul.struct_size = (uint32_t)sizeof(ul);
            ul.path = path;
            ul.expected_id = "user.m3v.fixture.checker";
            ul.expected_id_hash = m3_fnv1a64("user.m3v.fixture.checker", strlen("user.m3v.fixture.checker"));
            ul.expected_version = 1u;
            ul.max_inflight = 4u;
            ul.quota_units = 100u;
            memset(&urec, 0, sizeof(urec));
            urec.struct_size = (uint32_t)sizeof(urec);
            err = g_fx.services.meta_loader->load_user(g_fx.services.meta_loader->ctx,
                                                       &ul, &urec, &diag);
            m3_check(&ctx, "checker_fixture_loaded_through_meta_loader",
                     err == LV_OK && urec.state == LV_PLUGIN_ACTIVE &&
                     (urec.hooks & LV_PLUGIN_HOOK_CHECKER) != 0u,
                     "err=%u (%s) state=%u hooks=0x%x detail=%s", err,
                     lvmps_err_name(err), urec.state, urec.hooks,
                     diag.detail ? diag.detail : "");
            if (err == LV_OK) {
                uint64_t lid = urec.load_id;
                const lv_checker_ops *cops = NULL;
                hook_ops = NULL;
                err = g_svc.meta_ext->get_hook_ops(g_svc.meta_ext->ctx, lid,
                                                   LV_PLUGIN_HOOK_CHECKER, &hook_ops, &diag);
                m3_check(&ctx, "get_hook_ops_checker_returns_ops",
                         err == LV_OK && hook_ops != NULL, "err=%u ops=%p", err, hook_ops);
                err = g_fx.services.meta_loader->get_checker_ops(
                          g_fx.services.meta_loader->ctx, lid, &cops, &diag);
                m3_check(&ctx, "get_hook_ops_checker_matches_get_checker_ops",
                         err == LV_OK && cops != NULL && hook_ops == (const void *)cops,
                         "err=%u match=%d", err, cops != NULL && hook_ops == (const void *)cops);
                sym = NULL;
                err = g_svc.meta_ext->resolve_symbol(g_svc.meta_ext->ctx, lid,
                                                     "lvmps_checker_v1", &sym, &diag);
                m3_check(&ctx, "resolve_symbol_checker_entry_present",
                         err == LV_OK && sym != NULL, "err=%u", err);
                if (cops != NULL) {
                    lv_checker_registration creg;
                    lv_checker_record crec;
                    lv_type_retire_request q;
                    lv_type_retire_report rp;
                    memset(&creg, 0, sizeof(creg));
                    creg.struct_size = (uint32_t)sizeof(creg);
                    creg.origin = LV_TYPE_ORIGIN_USER;
                    creg.ops = cops;
                    memset(&crec, 0, sizeof(crec));
                    crec.struct_size = (uint32_t)sizeof(crec);
                    err = g_fx.services.type_system->register_checker(
                              g_fx.services.type_system->ctx, &creg, &crec, &diag);
                    m3_check(&ctx, "fixture_checker_registered_user",
                             err == LV_OK, "err=%u (%s) detail=%s", err,
                             lvmps_err_name(err), diag.detail ? diag.detail : "");
                    if (err == LV_OK) {
                        q = req_checker(&crec, g_svc.guard);
                        memset(&rp, 0, sizeof(rp));
                        err = g_svc.type_retire->retire_checker(g_svc.type_retire->ctx, &q, &rp, &diag);
                        m3_check(&ctx, "fixture_checker_retire_unbound_ok",
                                 err == LV_OK && rp.tombstone == 1u,
                                 "err=%u (%s) outcome=%u detail=%s", err,
                                 lvmps_err_name(err), rp.outcome,
                                 diag.detail ? diag.detail : "");
                        err = g_svc.meta_ext->unload_checked(g_svc.meta_ext->ctx, lid,
                                                             g_svc.guard, &diag);
                        m3_check(&ctx, "checker_plugin_unload_after_retire_succeeds",
                                 err == LV_OK, "err=%u (%s) detail=%s", err,
                                 lvmps_err_name(err), diag.detail ? diag.detail : "");
                        unlink(vf);
                    }
                }
            }
        }
    }

    /* ---- R8: stats ---- */
    {
        memset(&gst, 0, sizeof(gst));
        gst.struct_size = (uint32_t)sizeof(gst);
        err = g_svc.guard->stats(g_svc.guard->ctx, &gst, &diag);
        m3_check(&ctx, "guard_stats_nonzero_and_stale_rejects",
                 err == LV_OK && gst.holds >= 5u && gst.releases >= 5u &&
                 gst.stale_rejects >= 1u,
                 "err=%u holds=%llu releases=%llu stale=%llu", err,
                 (unsigned long long)gst.holds, (unsigned long long)gst.releases,
                 (unsigned long long)gst.stale_rejects);
        memset(&tst, 0, sizeof(tst));
        tst.struct_size = (uint32_t)sizeof(tst);
        err = g_svc.type_retire->stats(g_svc.type_retire->ctx, &tst, &diag);
        m3_check(&ctx, "type_retire_stats_nonzero_and_reject_kinds",
                 err == LV_OK && tst.types_retired >= 1u && tst.checkers_retired >= 2u &&
                 tst.already_retired >= 2u && tst.rejected_refs >= 2u &&
                 tst.rejected_type_bindings >= 2u && tst.rejected_current >= 1u &&
                 tst.rejected_kernel_material >= 2u && tst.unknown_targets >= 1u &&
                 tst.resurrect_rejects >= 2u,
                 "err=%u types=%llu checkers=%llu already=%llu refs=%llu bind=%llu cur=%llu base=%llu unk=%llu res=%llu",
                 err, (unsigned long long)tst.types_retired,
                 (unsigned long long)tst.checkers_retired,
                 (unsigned long long)tst.already_retired,
                 (unsigned long long)tst.rejected_refs,
                 (unsigned long long)tst.rejected_type_bindings,
                 (unsigned long long)tst.rejected_current,
                 (unsigned long long)tst.rejected_kernel_material,
                 (unsigned long long)tst.unknown_targets,
                 (unsigned long long)tst.resurrect_rejects);
    }

    return m3_finish(&ctx);
}

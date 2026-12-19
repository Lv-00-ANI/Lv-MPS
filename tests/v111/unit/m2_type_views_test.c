/* M2 type-system unit test: compiled check views, invalidation, revalidation,
 * cache hit/miss, CIC evidence change, gate rejection and old-version pinning.
 *
 * Uses the real type system + real gate + real CIC decider (plus a wrapper
 * decider that only overrides the evidence triple to simulate a CIC/decider
 * configuration change). */
#include "unit/m2_type_test_util.h"

#define VIEW_TAG_NAME "views"
#define VIEW_TYPE_ID UINT64_C(0x4301)
#define VIEW_TAG 0x4301u
#define VIEW_CK_HASH_V1 UINT64_C(0xA1A2A3A4A5A6A7A8)
#define VIEW_CK_HASH_V2 UINT64_C(0xB1B2B3B4B5B6B7B8)

static int fault_count(m1ty_env *e, uint32_t *out)
{
    return lvmps_fault_count(e->faults, out) == LV_OK;
}

static lv_err invoke(m1ty_env *e, const m1ty_task *task, uint32_t tag,
                     m1ty_target_obs *tobs, lv_diag *diag)
{
    lv_gate_request req;
    lv_finish_report rep;
    lv_err err;
    memset(&req, 0, sizeof(req));
    memset(&rep, 0, sizeof(rep));
    err = m1ty_fill_request(e, task, tag, &req);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_gate_invoke(e->gate, &req, m1ty_target_count, tobs, &rep,
                             diag);
}

static lv_check_view_info view_of_type(m1ty_env *e, uint64_t type_id,
                                       uint64_t ver, lv_err *out_err)
{
    lv_check_view_filter f;
    lv_check_view_info vi;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = type_id;
    f.type_version = ver;
    memset(&vi, 0, sizeof(vi));
    vi.struct_size = (uint32_t)sizeof(vi);
    *out_err = e->ts->get_check_view(e->ts->ctx, &f, &vi, &e->diag);
    return vi;
}

int main(void)
{
    m1ty_result tc;
    m1ty_env e;
    uint8_t model[4096];
    size_t mlen = 0u;
    uint64_t mhash = 0u;
    lv_type_record t1;
    lv_type_record t2;
    lv_check_view_stats vs;
    lv_check_view_info v1;
    lv_check_view_info v1b;
    lv_check_view_info vi;
    lv_check_view_filter f;
    lv_check_view_spec spec;
    lv_check_view_result vr;
    lv_err err;
    uint64_t epoch0;
    uint64_t view1_id;

    memset(&tc, 0, sizeof(tc));
    memset(&e, 0, sizeof(e));
    memset(&vs, 0, sizeof(vs));
    memset(&v1, 0, sizeof(v1));
    memset(&v1b, 0, sizeof(v1b));
    memset(&t1, 0, sizeof(t1));
    memset(&t2, 0, sizeof(t2));

    err = m1ty_env_start(&e, 1, 1);
    m1ty_check(&tc, "env_start", err == LV_OK, "err=%s", lvmps_err_name(err));
    if (err != LV_OK) {
        return m1ty_finish(&tc, "m2_type_views_test");
    }
    err = m2ty_model(VIEW_TAG_NAME, model, sizeof(model), &mlen, &mhash);
    m1ty_check(&tc, "model_built", err == LV_OK, "err=%s", lvmps_err_name(err));

    /* A. registration compiles one valid view per base type. */
    memset(&vs, 0, sizeof(vs));
    vs.struct_size = (uint32_t)sizeof(vs);
    err = e.ts->check_view_stats(e.ts->ctx, &vs, &e.diag);
    m1ty_check(&tc, "base_views_compiled",
               err == LV_OK && vs.view_count == 11u && vs.valid_views == 11u &&
                   vs.stale_views == 0u && vs.invalid_views == 0u &&
                   vs.compiles == 11u && vs.view_epoch == 11u,
               "err=%s views=%u valid=%u compiles=%llu epoch=%llu",
               lvmps_err_name(err), vs.view_count, vs.valid_views,
               (unsigned long long)vs.compiles,
               (unsigned long long)vs.view_epoch);
    epoch0 = vs.view_epoch;

    /* B. compile base.memory: hit, canonical view content; get by id/type. */
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.type_id = LV_BASE_TYPE_MEMORY;
    spec.type_version = 1u;
    spec.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
    spec.representation = LVMPS_CHECK_VIEW_REPR_V1;
    memset(&v1, 0, sizeof(v1));
    v1.struct_size = (uint32_t)sizeof(v1);
    err = e.ts->compile_check_view(e.ts->ctx, &spec, &v1, &e.diag);
    m1ty_check(&tc, "compile_base_hit",
               err == LV_OK &&
                   v1.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                   v1.type_id == LV_BASE_TYPE_MEMORY && v1.view_epoch == 1u &&
                   v1.cic_evidence_kind == (uint32_t)LV_EVIDENCE_CIC &&
                   v1.cic_evidence_version ==
                       (uint32_t)LVMPS_CIC_EVIDENCE_VERSION &&
                   strcmp(v1.checker_id, LVMPS_BASE_CHECKER_MEMORY_ID) == 0 &&
                   v1.closure_count == 1u && v1.root_depth == 0u &&
                   v1.root_type_id == LV_BASE_TYPE_MEMORY,
               "err=%s view=%llu state=%u epoch=%llu ev=%u chk=%s",
               lvmps_err_name(err), (unsigned long long)v1.view_id, v1.state,
               (unsigned long long)v1.view_epoch, v1.cic_evidence_version,
               v1.checker_id ? v1.checker_id : "-");
    memset(&vs, 0, sizeof(vs));
    vs.struct_size = (uint32_t)sizeof(vs);
    (void)e.ts->check_view_stats(e.ts->ctx, &vs, &e.diag);
    m1ty_check(&tc, "compile_hit_counted", vs.compile_hits == 1u &&
                                                vs.compiles == 11u,
               "hits=%llu compiles=%llu", (unsigned long long)vs.compile_hits,
               (unsigned long long)vs.compiles);
    {
        lv_check_view_info got;
        memset(&f, 0, sizeof(f));
        f.struct_size = (uint32_t)sizeof(f);
        f.view_id = v1.view_id;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        err = e.ts->get_check_view(e.ts->ctx, &f, &got, &e.diag);
        m1ty_check(&tc, "get_view_by_id",
                   err == LV_OK && got.view_id == v1.view_id &&
                       got.content_hash == v1.content_hash,
                   "err=%s", lvmps_err_name(err));
        memset(&f, 0, sizeof(f));
        f.struct_size = (uint32_t)sizeof(f);
        f.type_id = LV_BASE_TYPE_MEMORY;
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        err = e.ts->get_check_view(e.ts->ctx, &f, &got, &e.diag);
        m1ty_check(&tc, "get_view_by_type_default_current",
                   err == LV_OK && got.view_id == v1.view_id,
                   "err=%s", lvmps_err_name(err));
        /* unknown / bad spec */
        memset(&spec, 0, sizeof(spec));
        spec.struct_size = (uint32_t)sizeof(spec);
        spec.type_id = UINT64_C(0x4999);
        spec.type_version = 1u;
        spec.view_format = LVMPS_CHECK_VIEW_FORMAT_V1;
        spec.representation = LVMPS_CHECK_VIEW_REPR_V1;
        err = e.ts->compile_check_view(e.ts->ctx, &spec, &got, &e.diag);
        m1ty_check(&tc, "compile_unknown_type_named",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_MISSING_COVERAGE &&
                       M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_VIEW_UNKNOWN),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "");
        spec.type_id = LV_BASE_TYPE_MEMORY;
        spec.view_format = 99u;
        err = e.ts->compile_check_view(e.ts->ctx, &spec, &got, &e.diag);
        m1ty_check(&tc, "compile_bad_format_named",
                   err == LV_E_TYPE_MISMATCH &&
                       e.diag.reason == LV_REASON_VERSION_MISMATCH &&
                       M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_VIEW_ARGS),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "");
        memset(&f, 0, sizeof(f));
        f.struct_size = (uint32_t)sizeof(f);
        f.view_id = UINT64_C(0xDEAD);
        memset(&got, 0, sizeof(got));
        got.struct_size = (uint32_t)sizeof(got);
        err = e.ts->get_check_view(e.ts->ctx, &f, &got, &e.diag);
        m1ty_check(&tc, "get_view_unknown_named",
                   err == LV_E_OUT_OF_SCOPE &&
                       M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_VIEW_UNKNOWN),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "");
    }

    /* C. user type v1: view compiled, gate passes once. */
    err = m2ty_add_versioned_pair(&e, VIEW_TYPE_ID, VIEW_TAG, VIEW_TAG_NAME, 1u,
                                  VIEW_CK_HASH_V1, NULL, model, mlen, mhash,
                                  m1ty_check_legal, NULL, &t1);
    m1ty_check(&tc, "register_v1", err == LV_OK, "err=%s", lvmps_err_name(err));
    memset(&vs, 0, sizeof(vs));
    vs.struct_size = (uint32_t)sizeof(vs);
    (void)e.ts->check_view_stats(e.ts->ctx, &vs, &e.diag);
    m1ty_check(&tc, "v1_view_valid",
               vs.view_count == 12u && vs.valid_views == 12u &&
                   vs.compiles == 12u && vs.view_epoch == epoch0 + 1u,
               "views=%u valid=%u epoch=%llu", vs.view_count, vs.valid_views,
               (unsigned long long)vs.view_epoch);
    v1 = view_of_type(&e, VIEW_TYPE_ID, 1u, &err);
    m1ty_check(&tc, "v1_view_fields",
               err == LV_OK && v1.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                   v1.type_id == VIEW_TYPE_ID && v1.type_version == 1u &&
                   v1.closure_count == 2u && v1.root_depth == 1u &&
                   v1.root_type_id == LV_BASE_TYPE_MEMORY &&
                   v1.budget.steps == 200000u && v1.model_content_hash == mhash &&
                   v1.type_content_hash == t1.content_hash,
               "err=%s closure=%u depth=%u", lvmps_err_name(err),
               v1.closure_count, v1.root_depth);
    view1_id = v1.view_id;
    {
        m1ty_task task;
        m1ty_target_obs tobs;
        memset(&task, 0, sizeof(task));
        memset(&tobs, 0, sizeof(tobs));
        err = m1ty_make_task(&e, 64u, 4u, 1u, &task);
        if (err == LV_OK) {
            err = invoke(&e, &task, VIEW_TAG, &tobs, &e.diag);
        }
        m1ty_check(&tc, "gate_valid_view_passes",
                   err == LV_OK && tobs.calls == 1 && tobs.effects == 1,
                   "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
    }

    /* D. explicit invalidation -> STALE -> gate E_CONSTRAINT_CHANGED. */
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = VIEW_TYPE_ID;
    memset(&vr, 0, sizeof(vr));
    vr.struct_size = (uint32_t)sizeof(vr);
    err = e.ts->invalidate_check_views(e.ts->ctx, &f, LV_REASON_VERSION_MISMATCH,
                                       &vr, &e.diag);
    m1ty_check(&tc, "invalidate_v1",
               err == LV_OK && vr.matched == 1u && vr.invalidated == 1u &&
                   vr.view_epoch == epoch0 + 2u,
               "err=%s matched=%u inv=%u epoch=%llu", lvmps_err_name(err),
               vr.matched, vr.invalidated, (unsigned long long)vr.view_epoch);
    v1b = view_of_type(&e, VIEW_TYPE_ID, 1u, &err);
    m1ty_check(&tc, "v1_view_stale",
               err == LV_OK && v1b.view_id == view1_id &&
                   v1b.state == (uint32_t)LV_CHECK_VIEW_STALE &&
                   v1b.stale_reason == (uint32_t)LV_REASON_VERSION_MISMATCH &&
                   v1b.content_hash == v1.content_hash,
               "err=%s state=%u reason=%u", lvmps_err_name(err), v1b.state,
               v1b.stale_reason);
    {
        m1ty_task task;
        m1ty_target_obs tobs;
        uint32_t fb = 0u;
        uint32_t fa = 0u;
        memset(&task, 0, sizeof(task));
        memset(&tobs, 0, sizeof(tobs));
        err = m1ty_make_task(&e, 64u, 4u, 1u, &task);
        (void)fault_count(&e, &fb);
        if (err == LV_OK) {
            err = invoke(&e, &task, VIEW_TAG, &tobs, &e.diag);
        }
        (void)fault_count(&e, &fa);
        m1ty_check(&tc, "gate_stale_view_rejected",
                   err == LV_E_CONSTRAINT_CHANGED &&
                       e.diag.reason == LV_REASON_VERSION_MISMATCH &&
                       tobs.calls == 0 && fa == fb + 1u,
                   "err=%s reason=%s calls=%d faults=%u->%u",
                   lvmps_err_name(err), lvmps_reason_name(e.diag.reason),
                   tobs.calls, fb, fa);
    }

    /* E. revalidate: STALE -> recompiled new VALID view; gate passes again. */
    memset(&vr, 0, sizeof(vr));
    vr.struct_size = (uint32_t)sizeof(vr);
    err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
    m1ty_check(&tc, "revalidate_recompiles",
               err == LV_OK && vr.matched == 1u && vr.recompiled == 1u &&
                   vr.still_valid == 0u && vr.failed == 0u &&
                   vr.invalidated == 0u && vr.view_epoch == epoch0 + 3u,
               "err=%s matched=%u recompiled=%u still=%u failed=%u epoch=%llu",
               lvmps_err_name(err), vr.matched, vr.recompiled, vr.still_valid,
               vr.failed, (unsigned long long)vr.view_epoch);
    v1 = view_of_type(&e, VIEW_TYPE_ID, 1u, &err);
    m1ty_check(&tc, "recompiled_view_fields",
               err == LV_OK && v1.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                   v1.view_id > view1_id &&
                   v1.content_hash == v1b.content_hash,
               "err=%s id=%llu state=%u chash=%llx", lvmps_err_name(err),
               (unsigned long long)v1.view_id, v1.state,
               (unsigned long long)v1.content_hash);
    view1_id = v1.view_id;
    {
        lv_check_view_filter oldf;
        lv_check_view_info old;
        memset(&oldf, 0, sizeof(oldf));
        oldf.struct_size = (uint32_t)sizeof(oldf);
        oldf.view_id = v1b.view_id;
        memset(&old, 0, sizeof(old));
        old.struct_size = (uint32_t)sizeof(old);
        err = e.ts->get_check_view(e.ts->ctx, &oldf, &old, &e.diag);
        m1ty_check(&tc, "old_view_remains_stale_immutable",
                   err == LV_OK &&
                       old.state == (uint32_t)LV_CHECK_VIEW_STALE &&
                       old.content_hash == v1b.content_hash &&
                       old.stale_reason == (uint32_t)LV_REASON_VERSION_MISMATCH,
                   "err=%s state=%u", lvmps_err_name(err), old.state);
    }
    {
        m1ty_task task;
        m1ty_target_obs tobs;
        memset(&task, 0, sizeof(task));
        memset(&tobs, 0, sizeof(tobs));
        err = m1ty_make_task(&e, 64u, 4u, 1u, &task);
        if (err == LV_OK) {
            err = invoke(&e, &task, VIEW_TAG, &tobs, &e.diag);
        }
        m1ty_check(&tc, "gate_new_view_passes",
                   err == LV_OK && tobs.calls == 1,
                   "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
    }
    memset(&vr, 0, sizeof(vr));
    vr.struct_size = (uint32_t)sizeof(vr);
    err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
    m1ty_check(&tc, "revalidate_still_valid",
               err == LV_OK && vr.matched == 1u && vr.still_valid == 1u &&
                   vr.recompiled == 0u && vr.failed == 0u &&
                   vr.view_epoch == epoch0 + 3u,
               "err=%s matched=%u still=%u recompiled=%u epoch=%llu",
               lvmps_err_name(err), vr.matched, vr.still_valid, vr.recompiled,
               (unsigned long long)vr.view_epoch);

    /* F. new type version: old v1 view stays VALID and pinned (old checker
     *    legal), v2 uses its own checker (PROBLEM). */
    err = m2ty_add_versioned_pair(&e, VIEW_TYPE_ID, VIEW_TAG, VIEW_TAG_NAME, 2u,
                                  VIEW_CK_HASH_V2, NULL, model, mlen, mhash,
                                  m1ty_check_problem, NULL, &t2);
    m1ty_check(&tc, "register_v2", err == LV_OK, "err=%s", lvmps_err_name(err));
    v1 = view_of_type(&e, VIEW_TYPE_ID, 1u, &err);
    m1ty_check(&tc, "v1_view_survives_new_version",
               err == LV_OK && v1.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                   v1.view_id == view1_id,
               "err=%s state=%u id=%llu", lvmps_err_name(err), v1.state,
               (unsigned long long)v1.view_id);
    {
        m1ty_task t_old;
        m1ty_task t_new;
        m1ty_target_obs tobs;
        memset(&t_old, 0, sizeof(t_old));
        memset(&t_new, 0, sizeof(t_new));
        memset(&tobs, 0, sizeof(tobs));
        err = m1ty_make_task(&e, 64u, 4u, 1u, &t_old);
        if (err == LV_OK) {
            err = m1ty_make_task(&e, 64u, 4u, 2u, &t_new);
        }
        if (err == LV_OK) {
            err = invoke(&e, &t_old, VIEW_TAG, &tobs, &e.diag);
        }
        m1ty_check(&tc, "gate_old_version_still_legal",
                   err == LV_OK && tobs.calls == 1,
                   "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
        memset(&tobs, 0, sizeof(tobs));
        err = invoke(&e, &t_new, VIEW_TAG, &tobs, &e.diag);
        m1ty_check(&tc, "gate_new_version_uses_new_checker",
                   err == LV_E_OUT_OF_SCOPE &&
                       e.diag.reason == LV_REASON_OUT_OF_SCOPE &&
                       tobs.calls == 0,
                   "err=%s reason=%s calls=%d", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason), tobs.calls);
    }
    /* Invalidate only v2; v1 stays valid and usable. */
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = VIEW_TYPE_ID;
    f.type_version = 2u;
    memset(&vr, 0, sizeof(vr));
    vr.struct_size = (uint32_t)sizeof(vr);
    err = e.ts->invalidate_check_views(e.ts->ctx, &f, LV_REASON_VERSION_MISMATCH,
                                       &vr, &e.diag);
    m1ty_check(&tc, "invalidate_only_v2",
               err == LV_OK && vr.matched == 1u && vr.invalidated == 1u,
               "err=%s matched=%u inv=%u", lvmps_err_name(err), vr.matched,
               vr.invalidated);
    {
        m1ty_task t_old;
        m1ty_target_obs tobs;
        memset(&t_old, 0, sizeof(t_old));
        memset(&tobs, 0, sizeof(tobs));
        err = m1ty_make_task(&e, 64u, 4u, 1u, &t_old);
        if (err == LV_OK) {
            err = invoke(&e, &t_old, VIEW_TAG, &tobs, &e.diag);
        }
        m1ty_check(&tc, "v1_unaffected_by_v2_invalidation",
                   err == LV_OK && tobs.calls == 1,
                   "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
    }

    /* G. missing decider during revalidate -> INVALID with precise status. */
    {
        lv_diag jd;
        memset(&jd, 0, sizeof(jd));
        (void)lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &jd);
    }
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.type_id = VIEW_TYPE_ID;
    memset(&vr, 0, sizeof(vr));
    vr.struct_size = (uint32_t)sizeof(vr);
    err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
    m1ty_check(&tc, "revalidate_no_decider_invalid",
               err == LV_OK && vr.matched == 2u && vr.failed == 2u &&
                   vr.invalidated == 2u && vr.recompiled == 0u &&
                   vr.still_valid == 0u &&
                   vr.last_error == LV_E_UNJUDGED &&
                   vr.last_reason == (uint32_t)LV_REASON_CHECKER_UNAVAILABLE,
               "err=%s matched=%u failed=%u inv=%u last=%s/%s",
               lvmps_err_name(err), vr.matched, vr.failed, vr.invalidated,
               lvmps_err_name(vr.last_error),
               lvmps_reason_name((lv_reason)vr.last_reason));
    vi = view_of_type(&e, VIEW_TYPE_ID, 1u, &err);
    m1ty_check(&tc, "v1_view_invalid",
               err == LV_OK && vi.state == (uint32_t)LV_CHECK_VIEW_INVALID,
               "err=%s state=%u", lvmps_err_name(err), vi.state);
    {
        m1ty_task task;
        m1ty_target_obs tobs;
        memset(&task, 0, sizeof(task));
        memset(&tobs, 0, sizeof(tobs));
        err = m1ty_make_task(&e, 64u, 4u, 1u, &task);
        if (err == LV_OK) {
            err = invoke(&e, &task, VIEW_TAG, &tobs, &e.diag);
        }
        m1ty_check(&tc, "gate_invalid_view_precise_rejection",
                   err == LV_E_UNJUDGED &&
                       e.diag.reason == LV_REASON_CHECKER_UNAVAILABLE &&
                       tobs.calls == 0,
                   "err=%s reason=%s calls=%d", lvmps_err_name(err),
                   lvmps_reason_name(e.diag.reason), tobs.calls);
    }
    /* Rebind the real decider: revalidate recompiles both views. */
    err = lvmps_judge_bind(e.judge, lvmps_cic_decider_view(&e.decider),
                           &e.diag);
    m1ty_check(&tc, "rebind_real_decider", err == LV_OK, "err=%s",
               lvmps_err_name(err));
    memset(&vr, 0, sizeof(vr));
    vr.struct_size = (uint32_t)sizeof(vr);
    err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
    m1ty_check(&tc, "revalidate_after_rebind_recompiles",
               err == LV_OK && vr.matched == 2u && vr.recompiled == 2u &&
                   vr.failed == 0u && vr.still_valid == 0u,
               "err=%s matched=%u recompiled=%u failed=%u", lvmps_err_name(err),
               vr.matched, vr.recompiled, vr.failed);
    {
        m1ty_task t_old;
        m1ty_target_obs tobs;
        memset(&t_old, 0, sizeof(t_old));
        memset(&tobs, 0, sizeof(tobs));
        err = m1ty_make_task(&e, 64u, 4u, 1u, &t_old);
        if (err == LV_OK) {
            err = invoke(&e, &t_old, VIEW_TAG, &tobs, &e.diag);
        }
        m1ty_check(&tc, "gate_after_rebind_passes",
                   err == LV_OK && tobs.calls == 1,
                   "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
    }

    /* H. CIC evidence version change (wrapper decider) -> revalidate
     *    recompiles and binds the new evidence triple. */
    {
        m2ty_ev_decider wrap;
        lv_diag jd;
        const lv_decider *inner = lvmps_cic_decider_view(&e.decider);
        memset(&jd, 0, sizeof(jd));
        m2ty_ev_decider_init(&wrap, inner);
        wrap.override_evidence = 1;
        wrap.version = 3u;
        wrap.digest = UINT64_C(0xC0FFEE1234567890);
        (void)lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &jd);
        err = lvmps_judge_bind(e.judge, &wrap.decider, &jd);
        m1ty_check(&tc, "bind_evidence_wrapper", err == LV_OK, "err=%s",
                   lvmps_err_name(err));
        if (err == LV_OK) {
            lv_check_view_info before_v;
            memset(&f, 0, sizeof(f));
            f.struct_size = (uint32_t)sizeof(f);
            f.type_id = VIEW_TYPE_ID;
            before_v = view_of_type(&e, VIEW_TYPE_ID, 1u, &err);
            m1ty_check(&tc, "evidence_before_is_v2",
                       err == LV_OK &&
                           before_v.cic_evidence_version ==
                               (uint32_t)LVMPS_CIC_EVIDENCE_VERSION,
                       "err=%s ev=%u", lvmps_err_name(err),
                       before_v.cic_evidence_version);
            memset(&vr, 0, sizeof(vr));
            vr.struct_size = (uint32_t)sizeof(vr);
            err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
            m1ty_check(&tc, "evidence_change_recompiles",
                       err == LV_OK && vr.matched == 2u &&
                           vr.recompiled == 2u && vr.still_valid == 0u &&
                           vr.failed == 0u,
                       "err=%s matched=%u recompiled=%u", lvmps_err_name(err),
                       vr.matched, vr.recompiled);
            {
                lv_check_view_filter oldf;
                lv_check_view_info oldv;
                memset(&oldf, 0, sizeof(oldf));
                oldf.struct_size = (uint32_t)sizeof(oldf);
                oldf.view_id = before_v.view_id;
                memset(&oldv, 0, sizeof(oldv));
                oldv.struct_size = (uint32_t)sizeof(oldv);
                err = e.ts->get_check_view(e.ts->ctx, &oldf, &oldv, &e.diag);
                m1ty_check(&tc, "evidence_old_view_stale",
                           err == LV_OK &&
                               oldv.state == (uint32_t)LV_CHECK_VIEW_STALE,
                           "err=%s state=%u", lvmps_err_name(err), oldv.state);
            }
            vi = view_of_type(&e, VIEW_TYPE_ID, 1u, &err);
            m1ty_check(&tc, "evidence_new_view_bound",
                       err == LV_OK &&
                           vi.state == (uint32_t)LV_CHECK_VIEW_VALID &&
                           vi.view_id > before_v.view_id &&
                           vi.cic_evidence_version == 3u &&
                           vi.cic_evidence_digest ==
                               UINT64_C(0xC0FFEE1234567890) &&
                           vi.content_hash != before_v.content_hash,
                       "err=%s ev=%u digest=%llx changed=%d",
                       lvmps_err_name(err), vi.cic_evidence_version,
                       (unsigned long long)vi.cic_evidence_digest,
                       vi.content_hash != before_v.content_hash);
            {
                m1ty_task task;
                m1ty_target_obs tobs;
                memset(&task, 0, sizeof(task));
                memset(&tobs, 0, sizeof(tobs));
                err = m1ty_make_task(&e, 64u, 4u, 1u, &task);
                if (err == LV_OK) {
                    err = invoke(&e, &task, VIEW_TAG, &tobs, &e.diag);
                }
                m1ty_check(&tc, "gate_after_evidence_recompile",
                           err == LV_OK && tobs.calls == 1,
                           "err=%s calls=%d", lvmps_err_name(err), tobs.calls);
            }
            memset(&vr, 0, sizeof(vr));
            vr.struct_size = (uint32_t)sizeof(vr);
            err = e.ts->revalidate_check_views(e.ts->ctx, &f, &vr, &e.diag);
            m1ty_check(&tc, "evidence_revalidate_stable",
                       err == LV_OK && vr.still_valid == 2u &&
                           vr.recompiled == 0u,
                       "err=%s still=%u recompiled=%u", lvmps_err_name(err),
                       vr.still_valid, vr.recompiled);
        }
        (void)lvmps_judge_unbind(e.judge, (uint32_t)LV_JUDGE_TYPE, &jd);
        (void)lvmps_judge_bind(e.judge, inner, &jd);
    }

    /* I. stats and selector edge cases. */
    memset(&vs, 0, sizeof(vs));
    vs.struct_size = (uint32_t)sizeof(vs);
    err = e.ts->check_view_stats(e.ts->ctx, &vs, &e.diag);
    m1ty_check(&tc, "view_stats_consistent",
               err == LV_OK && vs.view_count == 18u && vs.valid_views == 13u &&
                   vs.stale_views == 3u && vs.invalid_views == 2u &&
                   vs.compiles == 18u && vs.invalidations == 4u &&
                   vs.revalidations == 10u && vs.revalidate_ok == 3u &&
                   vs.recompiled == 5u && vs.state_rejects == 2u,
               "err=%s views=%u valid=%u stale=%u invalid=%u compiles=%llu inv=%llu reval=%llu ok=%llu rec=%llu rej=%llu",
               lvmps_err_name(err), vs.view_count, vs.valid_views,
               vs.stale_views, vs.invalid_views,
               (unsigned long long)vs.compiles,
               (unsigned long long)vs.invalidations,
               (unsigned long long)vs.revalidations,
               (unsigned long long)vs.revalidate_ok,
               (unsigned long long)vs.recompiled,
               (unsigned long long)vs.state_rejects);
    {
        /* invalidate/revalidate with no match -> OK, matched=0; bad args. */
        lv_check_view_filter nf;
        memset(&nf, 0, sizeof(nf));
        nf.struct_size = (uint32_t)sizeof(nf);
        nf.type_id = UINT64_C(0x4999);
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        err = e.ts->invalidate_check_views(e.ts->ctx, &nf,
                                           LV_REASON_VERSION_MISMATCH, &vr,
                                           &e.diag);
        m1ty_check(&tc, "invalidate_no_match_ok",
                   err == LV_OK && vr.matched == 0u && vr.invalidated == 0u,
                   "err=%s matched=%u", lvmps_err_name(err), vr.matched);
        memset(&vr, 0, sizeof(vr));
        vr.struct_size = (uint32_t)sizeof(vr);
        err = e.ts->revalidate_check_views(e.ts->ctx, &nf, &vr, &e.diag);
        m1ty_check(&tc, "revalidate_no_match_ok",
                   err == LV_OK && vr.matched == 0u,
                   "err=%s matched=%u", lvmps_err_name(err), vr.matched);
        err = e.ts->invalidate_check_views(e.ts->ctx, &nf, LV_REASON_NONE, &vr,
                                           &e.diag);
        m1ty_check(&tc, "invalidate_bad_reason_named",
                   err == LV_E_INTERNAL && M2TY_DETAIL_IS(e.diag, LVMPS_DETAIL_VIEW_ARGS),
                   "err=%s detail=%s", lvmps_err_name(err),
                   e.diag.detail ? e.diag.detail : "");
    }

    m1ty_env_stop(&e);
    return m1ty_finish(&tc, "m2_type_views_test");
}

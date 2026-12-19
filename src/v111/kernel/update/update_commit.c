/* lv-MPS v1.11 update commit, reverse-commit rollback and old-gen release. */
#include "internal/update/update_internal.h"
#include "internal/store/git_extra_internal.h"
#include <lvmps/abi.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int cm_gov_ok(const lv_update_governance *g)
{
    return g != NULL && g->struct_size == (uint32_t)sizeof(*g) && g->flags == 0u &&
           lvmps_op_id_valid(g->op) && lvmps_cell_id_valid(g->actor) &&
           g->auth_version != 0u && g->control_gen != 0u &&
           upd_evidence_shape_ok(&g->evidence);
}

static upd_gen *cm_view_gen(upd_state_view *v, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < v->count; ++i) if (v->gens[i].pub.generation == id) return &v->gens[i];
    return NULL;
}

static uint32_t cm_retained_count(const upd_state_view *v)
{
    uint32_t i, n = 0u;
    for (i = 0u; i < v->count; ++i) {
        if (v->gens[i].pub.state == (uint32_t)LV_UPDATE_GEN_RETAINED ||
            v->gens[i].pub.state == (uint32_t)LV_UPDATE_GEN_ROLLED_BACK) n += 1u;
    }
    return n;
}

static void cm_merge_revisions(lv_update *u, upd_state_view *v)
{
    uint32_t i, j;
    for (i = 0u; i < v->count; ++i) {
        for (j = 0u; j < u->gen_count; ++j) {
            if (u->gens[j].pub.generation == v->gens[i].pub.generation) {
                v->gens[i].persisted_rev = u->gens[j].persisted_rev;
                break;
            }
        }
    }
}

static void cm_adopt_view(lv_update *u, upd_state_view *v)
{
    uint32_t i;
    for (i = 0u; i < u->gen_count; ++i) upd_gen_free(&u->gens[i]);
    free(u->gens);
    u->gens = v->gens; u->gen_count = v->count; u->gen_cap = v->count;
    u->active_generation = v->active_generation;
    v->gens = NULL; v->count = 0u; v->tip_commit = v->tip_commit; /* caller frees tip via view */
}

static void cm_fill_evidence(lv_evidence *e, const char *seed)
{
    memset(e, 0, sizeof(*e));
    e->kind = (uint32_t)LV_EVIDENCE_VERDICT;
    e->version = 1u;
    e->digest = seed != NULL ? lvmps_fnv1a64(seed, strlen(seed)) : 0u;
}

static lv_err cm_fail_attempt(lv_update *u, upd_attempt *a, lv_err err,
                              lv_reason reason, const char *detail,
                              lv_update_commit_result *out, lv_diag *diag)
{
    lv_mono_time now; lv_err perr;
    a->pub.state = (uint32_t)LV_UPDATE_FAILED;
    a->pub.last_error = err; a->pub.reason = (uint32_t)reason;
    (void)upd_set_detail(a, detail);
    (void)upd_attempt_add_item(a, 0u, 0u, "commit failed", detail, detail);
    if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
    perr = upd_attempt_persist(u, a, diag);
    if (out != NULL) {
        memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
        out->state = a->pub.state; out->attempt_id = a->pub.attempt_id;
        out->old_generation = a->pub.old_generation;
        out->checks_passed = a->pub.checks_passed; out->checks_failed = a->pub.checks_failed;
        out->evidence = a->pub.evidence;
    }
    if (perr != LV_OK) return perr;
    (void)diag;
    return err;
}

static lv_err cm_unknown(lv_update *u, upd_attempt *a, lv_update_commit_result *out,
                         lv_diag *diag)
{
    lv_mono_time now; lv_err perr; lv_diag ld;
    a->pub.state = (uint32_t)LV_UPDATE_COMMITTING;
    a->pub.candidate_rules_active = 0u;
    a->pub.active_generation_after = 0u;
    if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
    lvmps_diag_clear(&ld);
    perr = upd_attempt_persist(u, a, &ld);
    if (out != NULL) {
        memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
        out->flags = LV_UPDATE_COMMIT_FLAG_COMMIT_UNKNOWN;
        out->state = (uint32_t)LV_UPDATE_COMMITTING;
        out->attempt_id = a->pub.attempt_id;
        out->old_generation = a->pub.old_generation;
        out->new_generation = a->pub.new_generation;
        out->checks_passed = a->pub.checks_passed; out->checks_failed = a->pub.checks_failed;
        out->candidate_rules_active = 0u;
        out->old_generation_retained = 0u;
        out->evidence = a->pub.evidence;
    }
    (void)perr;
    return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN);
}

static lv_err cm_fill_commit_result(lv_update *u, upd_attempt *a, lv_update_commit_result *out)
{
    upd_gen *g = upd_find_gen(u, a->pub.new_generation);
    if (g == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    out->flags = LV_UPDATE_COMMIT_FLAG_OLD_RETAINED | LV_UPDATE_COMMIT_FLAG_RULES_EFFECTIVE;
    out->state = a->pub.state;
    out->checks_passed = a->pub.checks_passed; out->checks_failed = a->pub.checks_failed;
    out->attempt_id = a->pub.attempt_id;
    out->old_generation = a->pub.old_generation;
    out->new_generation = a->pub.new_generation;
    out->rules_effective_generation = a->pub.new_generation;
    out->commit_ref = g->s_commit_ref;
    out->image_commit = g->s_image_commit;
    out->candidate_rules_active = a->pub.candidate_rules_active;
    out->old_generation_retained = a->pub.old_generation_retained;
    out->committed_at = g->pub.committed_at;
    out->evidence = g->evidence;
    out->reserved = 0u;
    return LV_OK;
}

/* Complete a COMMITTING attempt by inspecting the authoritative git state. */
lv_err upd_finalize_committing(lv_update *u, upd_attempt *a, lv_diag *diag)
{
    upd_state_view fresh; lv_err err; upd_gen *ng; uint32_t i;
    if (a == NULL || a->pub.state != (uint32_t)LV_UPDATE_COMMITTING) return LV_OK;
    memset(&fresh, 0, sizeof(fresh));
    err = upd_git_snapshot(u, &fresh, diag);
    if (err != LV_OK) { upd_state_view_free(&fresh); return err; }
    cm_merge_revisions(u, &fresh);
    ng = (a->pub.new_generation != 0u) ? cm_view_gen(&fresh, a->pub.new_generation) : NULL;
    if (ng == NULL || fresh.active_generation != a->pub.new_generation ||
        ng->pub.state != (uint32_t)LV_UPDATE_GEN_ACTIVE) {
        upd_state_view_free(&fresh);
        a->pub.state = (uint32_t)LV_UPDATE_FAILED;
        a->pub.last_error = LV_E_NOT_READY; a->pub.reason = (uint32_t)LV_REASON_NOT_READY;
        (void)upd_set_detail(a, LVMPS_UPDATE_DETAIL_STAGE);
        (void)upd_attempt_persist(u, a, diag);
        return LV_OK;
    }
    if (a->pub.commit_ref == NULL || a->pub.commit_ref[0] == 0) {
        free(a->s_commit_ref); a->s_commit_ref = upd_strdup(ng->s_commit_ref);
        if (a->s_commit_ref == NULL) { upd_state_view_free(&fresh); return LV_E_ARENA_FULL; }
        upd_attempt_sync_pub(a);
    }
    /* Publish the new generation record if it is not guarded by the same in-memory rev. */
    if (ng->persisted_rev == 0u) {
        lv_diag pd; lvmps_diag_clear(&pd);
        err = upd_gen_persist(u, ng, &pd);
        if (err != LV_OK && ng->persisted_rev == 0u) {
            /* A prior identical rev0 publish is idempotent; on any other failure stay unknown. */
            upd_state_view_free(&fresh);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN);
        }
    }
    /* Old generation state must be RETAINED; publish if needed. */
    if (a->pub.old_generation != 0u) {
        upd_gen *og = cm_view_gen(&fresh, a->pub.old_generation);
        if (og == NULL || og->pub.state != (uint32_t)LV_UPDATE_GEN_RETAINED) {
            upd_state_view_free(&fresh);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN);
        }
        if (og->persisted_rev == 0u) {
            lv_diag pd; lvmps_diag_clear(&pd);
            err = upd_gen_persist(u, og, &pd);
            if (err != LV_OK && og->persisted_rev == 0u) {
                /* idempotent existing record with same content succeeds; otherwise unknown */
                upd_state_view_free(&fresh);
                return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN);
            }
        }
    }
    cm_adopt_view(u, &fresh);
    upd_state_view_free(&fresh);
    (void)i;
    a->pub.state = (uint32_t)LV_UPDATE_COMMITTED;
    a->pub.candidate_rules_active = 1u;
    a->pub.old_generation_retained = a->pub.old_generation != 0u ? 1u : 0u;
    a->pub.active_generation_after = a->pub.new_generation;
    a->pub.last_error = LV_OK; a->pub.reason = (uint32_t)LV_REASON_NONE;
    (void)upd_set_detail(a, NULL);
    {
        lv_mono_time now;
        if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
    }
    err = upd_attempt_persist(u, a, diag);
    if (err != LV_OK) return err;
    return LV_OK;
}

lv_err upd_commit_impl(lv_update *u, const lv_update_commit_request *req,
                       lv_update_commit_result *out, lv_diag *diag)
{
    upd_attempt *a; lv_err err; upd_state_view fresh; upd_gen *og = NULL;
    upd_gen ng; uint8_t *state_bytes = NULL; size_t state_len = 0u;
    char *commit_hex = NULL; char msg[256]; uint64_t new_id = 0u;
    uint32_t i; int committed = 0;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->reserved2 != 0u || !cm_gov_ok(&req->gov) ||
        !upd_evidence_present(&req->decision_evidence) ||
        !upd_evidence_shape_ok(&req->decision_evidence) ||
        req->required_durability < (uint32_t)LV_AT2_MULTI_FILE ||
        req->required_durability > (uint32_t)LV_AT4_CROSS_REPO) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    a = upd_find_attempt(u, req->attempt_id);
    if (a == NULL) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_UPDATE_DETAIL_UNKNOWN); }
    if (a->pub.state == (uint32_t)LV_UPDATE_COMMITTING) {
        (void)upd_finalize_committing(u, a, diag);
        if (a->pub.state == (uint32_t)LV_UPDATE_COMMITTED) {
            lv_err rr = cm_fill_commit_result(u, a, out);
            (void)pthread_mutex_unlock(&u->lock);
            return rr == LV_OK ? upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_STAGE) : rr;
        }
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN);
    }
    if (a->pub.state != (uint32_t)LV_UPDATE_CHECKED) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_CHECK_ORDER);
    }
    if ((a->pub.checks_passed & LV_BOOT_CHECK_MASK) != LV_BOOT_CHECK_MASK || a->pub.checks_failed != 0u) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_CHECK_ORDER);
    }
    if (a->pub.compat_class != (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH, LVMPS_UPDATE_DETAIL_COMPAT);
    }
    if (a->pub.a3_class != (uint32_t)LV_UPDATE_A3_SUBSTANTIVE) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3);
    }
    if (a->pub.candidate_rules_active != 0u) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH, LVMPS_UPDATE_DETAIL_CANDIDATE_RULES_ACTIVE);
    }
    if (req->expected_old_generation != a->pub.old_generation) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_STAGE);
    }
    if (req->expected_old_rule_generation != a->pub.old_rule_generation) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
    }
    if (req->expected_old_kernel_auth_ref != a->pub.old_kernel_auth_ref) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISMATCH);
    }
    memset(&fresh, 0, sizeof(fresh));
    err = upd_git_snapshot(u, &fresh, diag);
    if (err != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return err; }
    if (fresh.active_generation != req->expected_old_generation ||
        fresh.active_generation != a->pub.old_generation) {
        upd_gen *ag = cm_view_gen(&fresh, fresh.active_generation);
        lv_err ce;
        if (ag != NULL && upd_rules_match_candidate(&a->new_rules, &ag->rules)) {
            ce = upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH, LVMPS_UPDATE_DETAIL_CANDIDATE_RULES_ACTIVE);
        } else {
            ce = upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
        }
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return ce;
    }
    if (fresh.active_generation != 0u) {
        og = cm_view_gen(&fresh, fresh.active_generation);
        if (og == NULL || !upd_rule_ref_shape_ok(&og->rules)) {
            upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_RECORD_MISSING);
        }
        if (og->rules.kernel_auth_ref != a->pub.old_kernel_auth_ref ||
            og->rules.kernel_auth_binding_hash != u->active_rules.kernel_auth_binding_hash ||
            og->rules.kernel_auth_ref != u->active_rules.kernel_auth_ref) {
            upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISMATCH);
        }
        if (og->rules.rule_generation != a->pub.old_rule_generation ||
            og->rules.rules_content_hash != a->old_rules_content_hash) {
            upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
        }
    }
    {
        int present = 0;
        err = upd_check_kernel_auth_current(u, &u->active_kernel_auth, diag, &present);
        if (err != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return err; }
    }
    if (a->pub.old_generation != 0u && cm_retained_count(&fresh) + 1u > u->cfg.max_retained_generations) {
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_CAPACITY);
    }
    for (i = 0u; i < fresh.count; ++i) {
        if (fresh.gens[i].pub.generation > new_id) new_id = fresh.gens[i].pub.generation;
    }
    new_id += 1u;
    if (new_id == 0u) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_CAPACITY); }
    cm_merge_revisions(u, &fresh);
    memset(&ng, 0, sizeof(ng));
    ng.pub.struct_size = (uint32_t)sizeof(ng.pub);
    ng.pub.state = (uint32_t)LV_UPDATE_GEN_ACTIVE;
    ng.pub.flags = LV_UPDATE_GEN_FLAG_RULES_EFFECTIVE |
                   (a->pub.old_generation != 0u ? LV_UPDATE_GEN_FLAG_OLD_RETAINED : 0u) |
                   (a->pub.old_generation == 0u ? LV_UPDATE_GEN_FLAG_INITIAL_ROOT : 0u);
    ng.pub.generation = new_id;
    ng.pub.previous_generation = a->pub.old_generation;
    ng.pub.rollback_of_generation = 0u;
    ng.s_image_commit = upd_strdup(a->s_new_image_commit);
    ng.pub.artifact_set_digest = a->artifact_set_digest;
    ng.pub.can_serve_independently = 0u;
    ng.pub.responsibilities_complete = 0u;
    ng.pub.old_generation_retained = a->pub.old_generation != 0u ? 1u : 0u;
    if (upd_rule_ref_copy(&a->new_rules, &ng.rules) != LV_OK || ng.s_image_commit == NULL) {
        upd_gen_free(&ng); upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS);
    }
    if (upd_clock(u, &ng.pub.committed_at) != LV_OK) {
        upd_gen_free(&ng); upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_STAGE);
    }
    {
        char seed[256];
        (void)snprintf(seed, sizeof(seed), "%016llx:%s", (unsigned long long)new_id, a->s_new_image_commit);
        cm_fill_evidence(&ng.evidence, seed);
        ng.pub.evidence = ng.evidence;
    }
    ng.s_commit_ref = NULL; /* unknown until commit */
    upd_gen_sync_pub(&ng);
    if (a->pub.old_generation != 0u) {
        if (og == NULL) { upd_gen_free(&ng); upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
        og->pub.state = (uint32_t)LV_UPDATE_GEN_RETAINED;
        og->pub.flags |= LV_UPDATE_GEN_FLAG_OLD_RETAINED;
        og->pub.old_generation_retained = 1u;
    }
    {
        upd_gen *ngs = (upd_gen *)realloc(fresh.gens, (size_t)(fresh.count + 1u) * sizeof(*ngs));
        if (ngs == NULL) { upd_gen_free(&ng); upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_CAPACITY); }
        fresh.gens = ngs; fresh.gens[fresh.count] = ng; fresh.count += 1u;
    }
    fresh.active_generation = new_id;
    err = upd_state_encode(&fresh, &state_bytes, &state_len);
    if (err != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_STAGE); }
    (void)snprintf(msg, sizeof(msg), "update: commit generation %llu (from %llu) image %.16s",
                   (unsigned long long)new_id, (unsigned long long)a->pub.old_generation, a->s_new_image_commit);
    {
        lv_err gerr = upd_git_commit_state(u, &fresh, state_bytes, state_len, msg, &commit_hex, diag);
        free(state_bytes);
        if (gerr != LV_OK) {
            /* If the ref moved under us another writer won the CAS: never publish. */
            upd_state_view_free(&fresh);
            if (a->pub.new_generation == 0u) {
                lv_err fe = cm_fail_attempt(u, a, gerr, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_STAGE, out, diag);
                (void)pthread_mutex_unlock(&u->lock); return fe;
            }
            (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, gerr, upd_reason_for_err(gerr), LVMPS_UPDATE_DETAIL_STAGE);
        }
    }
    /* The authoritative commit exists from here on. */
    fresh.gens[fresh.count - 1u].s_commit_ref = commit_hex;
    upd_gen_sync_pub(&fresh.gens[fresh.count - 1u]);
    commit_hex = NULL;
    cm_adopt_view(u, &fresh);
    upd_state_view_free(&fresh);
    a->pub.new_generation = new_id;
    free(a->s_commit_ref);
    a->s_commit_ref = upd_strdup(upd_find_gen(u, new_id)->s_commit_ref != NULL ? upd_find_gen(u, new_id)->s_commit_ref : "");
    if (a->s_commit_ref == NULL) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN); }
    upd_attempt_sync_pub(a);
    a->pub.state = (uint32_t)LV_UPDATE_COMMITTING;
    a->pub.candidate_rules_active = 0u;
    a->pub.active_generation_after = 0u;
    { lv_mono_time now; if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now; }
    {
        lv_diag pd; lv_err pe; lvmps_diag_clear(&pd);
        pe = upd_attempt_persist(u, a, &pd);
        if (pe != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return cm_unknown(u, a, out, diag); }
    }
    if (new_id > 0u) {
        upd_gen *ngp = upd_find_gen(u, new_id);
        upd_gen *ogp = a->pub.old_generation != 0u ? upd_find_gen(u, a->pub.old_generation) : NULL;
        if (ogp != NULL && upd_gen_persist(u, ogp, diag) != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return cm_unknown(u, a, out, diag); }
        if (ngp != NULL && upd_gen_persist(u, ngp, diag) != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return cm_unknown(u, a, out, diag); }
    }
    {
        lv_diag fd; lv_err fe; lvmps_diag_clear(&fd);
        a->pub.state = (uint32_t)LV_UPDATE_COMMITTED;
        a->pub.candidate_rules_active = 1u;
        a->pub.old_generation_retained = a->pub.old_generation != 0u ? 1u : 0u;
        a->pub.active_generation_after = new_id;
        a->pub.last_error = LV_OK; a->pub.reason = (uint32_t)LV_REASON_NONE;
        (void)upd_set_detail(a, NULL);
        { lv_mono_time now; if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now; }
        (void)upd_attempt_add_item(a, 0u, 1u, "generation committed", a->s_commit_ref, NULL);
        fe = upd_attempt_persist(u, a, &fd);
        if (fe != LV_OK) { committed = 1; (void)pthread_mutex_unlock(&u->lock); return cm_unknown(u, a, out, diag); }
    }
    committed = 1;
    err = cm_fill_commit_result(u, a, out);
    (void)committed;
    (void)pthread_mutex_unlock(&u->lock);
    if (err != LV_OK) return err;
    upd_diag_ok(diag, NULL);
    return LV_OK;
}
/* ------------------------------------------------------- reverse commit */

static int cm_sorted_has(char **paths, size_t n, const char *p)
{
    size_t lo = 0u, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        int c = strcmp(paths[mid], p);
        if (c == 0) return 1;
        if (c < 0) lo = mid + 1u; else hi = mid;
    }
    return 0;
}

static lv_err cm_git_blob(const char *repo, const char *commit, const char *path,
                          uint8_t **out, size_t *out_len, int *missing, lv_diag *diag)
{
    lv_bytes_out bo; lv_diag ld; lv_err err; uint8_t *buf;
    *out = NULL; *out_len = 0u; *missing = 0;
    memset(&bo, 0, sizeof(bo)); lvmps_diag_clear(&ld);
    err = lvmps_git_read_file(repo, commit, path, &bo, &ld);
    if (err == LV_E_STALE_HANDLE) { *missing = 1; return LV_OK; }
    if (err == LV_OK && bo.len == 0u) { *out = (uint8_t *)calloc(1u, 1u); if (*out == NULL) return LV_E_ARENA_FULL; return LV_OK; }
    if (err != LV_E_ARENA_FULL) return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK);
    if (bo.len > (size_t)LVMPS_UPDATE_RECORD_MAX_BYTES * 32u) return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ROLLBACK);
    buf = (uint8_t *)malloc(bo.len == 0u ? 1u : bo.len);
    if (buf == NULL) return LV_E_ARENA_FULL;
    bo.buf = buf; bo.cap = bo.len; bo.len = 0u; lvmps_diag_clear(&ld);
    err = lvmps_git_read_file(repo, commit, path, &bo, &ld);
    if (err != LV_OK) { free(buf); return upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK); }
    *out = buf; *out_len = bo.len; return LV_OK;
}

static lv_err cm_reverse_commit(lv_update *u, const char *tip_commit,
                               const char *target_commit,
                               const uint8_t *state_bytes, size_t state_len,
                               const char *message, char **out_commit,
                               lv_diag *diag)
{
    char **cur = NULL, **tgt = NULL; size_t ncur = 0u, ntgt = 0u;
    lv_git_file_change *changes = NULL;
    uint8_t **bufs = NULL; size_t *blens = NULL;
    size_t ci = 0u, i; lv_diag ld; lv_err err;
    lv_git_commit_request cr; lv_git_commit_result res; lv_git_identity ident;
    if (out_commit != NULL) *out_commit = NULL;
    lvmps_diag_clear(&ld);
    err = lvmps_git_internal_list_paths(u->kernel_repo_path, tip_commit, NULL, &cur, &ncur, &ld);
    if (err != LV_OK) return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK);
    lvmps_diag_clear(&ld);
    err = lvmps_git_internal_list_paths(u->kernel_repo_path, target_commit, NULL, &tgt, &ntgt, &ld);
    if (err != LV_OK) { lvmps_git_internal_free_paths(cur, ncur); return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK); }
    if (ncur + ntgt + 1u > LVMPS_GIT_FILE_MAX) {
        lvmps_git_internal_free_paths(cur, ncur); lvmps_git_internal_free_paths(tgt, ntgt);
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_ROLLBACK);
    }
    changes = (lv_git_file_change *)calloc(ncur + ntgt + 1u, sizeof(*changes));
    bufs = (uint8_t **)calloc(ncur + ntgt + 1u, sizeof(*bufs));
    blens = (size_t *)calloc(ncur + ntgt + 1u, sizeof(*blens));
    if (changes == NULL || bufs == NULL || blens == NULL) { err = LV_E_ARENA_FULL; goto cleanup; }
    for (i = 0u; i < ntgt; ++i) {
        uint8_t *tb = NULL, *cb = NULL; size_t tl = 0u, cl = 0u; int miss = 0, cmiss = 0;
        if (strcmp(tgt[i], LVMPS_UPDATE_STATE_PATH) == 0) continue;
        err = cm_git_blob(u->kernel_repo_path, target_commit, tgt[i], &tb, &tl, &miss, diag);
        if (err != LV_OK) goto cleanup;
        if (miss) { err = LV_E_STALE_HANDLE; goto cleanup; }
        if (cm_sorted_has(cur, ncur, tgt[i])) {
            err = cm_git_blob(u->kernel_repo_path, tip_commit, tgt[i], &cb, &cl, &cmiss, diag);
            if (err != LV_OK) { free(tb); goto cleanup; }
            if (!cmiss && cl == tl && (tl == 0u || memcmp(cb, tb, tl) == 0)) {
                free(tb); free(cb); continue;
            }
            free(cb);
        }
        changes[ci].struct_size = (uint32_t)sizeof(changes[ci]);
        changes[ci].flags = 0u; changes[ci].path = tgt[i];
        changes[ci].data.ptr = tb; changes[ci].data.len = tl;
        bufs[ci] = tb; blens[ci] = tl; ci += 1u;
    }
    for (i = 0u; i < ncur; ++i) {
        if (strcmp(cur[i], LVMPS_UPDATE_STATE_PATH) == 0) continue;
        if (cm_sorted_has(tgt, ntgt, cur[i])) continue;
        changes[ci].struct_size = (uint32_t)sizeof(changes[ci]);
        changes[ci].flags = LV_GIT_FILE_FLAG_DELETE; changes[ci].path = cur[i];
        changes[ci].data.ptr = NULL; changes[ci].data.len = 0u; ci += 1u;
    }
    changes[ci].struct_size = (uint32_t)sizeof(changes[ci]);
    changes[ci].flags = 0u; changes[ci].path = LVMPS_UPDATE_STATE_PATH;
    changes[ci].data.ptr = state_bytes; changes[ci].data.len = state_len; ci += 1u;
    upd_fill_identity(&ident);
    memset(&cr, 0, sizeof(cr)); memset(&res, 0, sizeof(res));
    cr.struct_size = (uint32_t)sizeof(cr); cr.repo_path = u->kernel_repo_path;
    cr.ref = u->kernel_ref; cr.expected_old = tip_commit; cr.parent = NULL;
    cr.message = message; cr.author = ident; cr.committer = ident;
    cr.changes = changes; cr.change_count = (uint32_t)ci;
    lvmps_diag_clear(&ld);
    err = lvmps_git_commit(u->kernel_repo_path, &cr, &res, &ld);
    if (err != LV_OK) { err = upd_diag_fail(diag, err, ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK); goto cleanup; }
    if (out_commit != NULL) {
        *out_commit = upd_strdup(res.commit.hex);
        if (*out_commit == NULL) { err = LV_E_ARENA_FULL; goto cleanup; }
    }
    err = LV_OK;
cleanup:
    if (bufs != NULL) for (i = 0u; i < ncur + ntgt + 1u && bufs[i] != NULL; ++i) free(bufs[i]);
    free(bufs); free(blens); free(changes);
    lvmps_git_internal_free_paths(cur, ncur); lvmps_git_internal_free_paths(tgt, ntgt);
    if (err != LV_OK && diag != NULL && diag->detail == NULL) upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK);
    return err;
}

/* -------------------------------------------------------------- rollback */

lv_err upd_rollback_impl(lv_update *u, const lv_update_rollback_request *req,
                         lv_update_rollback_result *out, lv_diag *diag)
{
    upd_state_view fresh; lv_err err; upd_gen *fromg = NULL, *tg = NULL;
    upd_gen ng; uint64_t new_id = 0u; uint8_t *state_bytes = NULL; size_t state_len = 0u;
    char *commit_hex = NULL; char msg[256]; uint32_t i;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->reserved2 != 0u || !cm_gov_ok(&req->gov) ||
        req->from_generation == 0u || req->to_generation == 0u ||
        req->from_generation == req->to_generation ||
        !upd_evidence_present(&req->decision_evidence) ||
        !upd_evidence_shape_ok(&req->decision_evidence) ||
        req->required_durability < (uint32_t)LV_AT2_MULTI_FILE ||
        req->required_durability > (uint32_t)LV_AT4_CROSS_REPO) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    memset(&fresh, 0, sizeof(fresh));
    err = upd_git_snapshot(u, &fresh, diag);
    if (err != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return err; }
    if (fresh.active_generation != req->from_generation) {
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_ROLLBACK);
    }
    fromg = cm_view_gen(&fresh, req->from_generation);
    tg = cm_view_gen(&fresh, req->to_generation);
    if (fromg == NULL || tg == NULL ||
        (tg->pub.state != (uint32_t)LV_UPDATE_GEN_RETAINED &&
         tg->pub.state != (uint32_t)LV_UPDATE_GEN_ROLLED_BACK) ||
        tg->s_commit_ref == NULL || tg->s_commit_ref[0] == 0 ||
        tg->s_image_commit == NULL) {
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_ROLLBACK);
    }
    if (cm_retained_count(&fresh) + 1u > u->cfg.max_retained_generations) {
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_CAPACITY);
    }
    for (i = 0u; i < fresh.count; ++i) if (fresh.gens[i].pub.generation > new_id) new_id = fresh.gens[i].pub.generation;
    new_id += 1u;
    cm_merge_revisions(u, &fresh);
    memset(&ng, 0, sizeof(ng));
    ng.pub.struct_size = (uint32_t)sizeof(ng.pub);
    ng.pub.state = (uint32_t)LV_UPDATE_GEN_ACTIVE;
    ng.pub.flags = LV_UPDATE_GEN_FLAG_ROLLBACK | LV_UPDATE_GEN_FLAG_REVERSE_COMMIT |
                   LV_UPDATE_GEN_FLAG_RULES_EFFECTIVE | LV_UPDATE_GEN_FLAG_OLD_RETAINED;
    ng.pub.generation = new_id; ng.pub.previous_generation = req->from_generation;
    ng.pub.rollback_of_generation = req->to_generation;
    ng.s_image_commit = upd_strdup(tg->s_image_commit);
    ng.pub.artifact_set_digest = tg->pub.artifact_set_digest;
    ng.pub.old_generation_retained = 1u;
    if (upd_rule_ref_copy(&tg->rules, &ng.rules) != LV_OK || ng.s_image_commit == NULL) {
        upd_gen_free(&ng); upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ROLLBACK);
    }
    if (upd_clock(u, &ng.pub.committed_at) != LV_OK) {
        upd_gen_free(&ng); upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ROLLBACK);
    }
    { char seed[256]; (void)snprintf(seed, sizeof(seed), "rollback:%016llx:%016llx:%016llx", (unsigned long long)new_id, (unsigned long long)req->from_generation, (unsigned long long)req->to_generation); cm_fill_evidence(&ng.evidence, seed); }
    upd_gen_sync_pub(&ng);
    fromg->pub.state = (uint32_t)LV_UPDATE_GEN_ROLLED_BACK;
    {
        upd_gen *ngs = (upd_gen *)realloc(fresh.gens, (size_t)(fresh.count + 1u) * sizeof(*ngs));
        if (ngs == NULL) { upd_gen_free(&ng); upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ROLLBACK); }
        fresh.gens = ngs; fresh.gens[fresh.count] = ng; fresh.count += 1u;
    }
    fresh.active_generation = new_id;
    err = upd_state_encode(&fresh, &state_bytes, &state_len);
    if (err != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK); }
    (void)snprintf(msg, sizeof(msg), "update: rollback generation %llu to %llu as new generation %llu (reverse commit)",
                   (unsigned long long)req->from_generation, (unsigned long long)req->to_generation, (unsigned long long)new_id);
    err = cm_reverse_commit(u, fresh.tip_commit, tg->s_commit_ref, state_bytes, state_len, msg, &commit_hex, diag);
    free(state_bytes);
    if (err != LV_OK) {
        lv_err oe = upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_ROLLBACK);
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return oe;
    }
    fresh.gens[fresh.count - 1u].s_commit_ref = commit_hex;
    upd_gen_sync_pub(&fresh.gens[fresh.count - 1u]);
    cm_adopt_view(u, &fresh);
    upd_state_view_free(&fresh);
    {
        upd_gen *ngp = upd_find_gen(u, new_id); upd_gen *fgp = upd_find_gen(u, req->from_generation);
        if (ngp == NULL || fgp == NULL || upd_gen_persist(u, fgp, diag) != LV_OK ||
            upd_gen_persist(u, ngp, diag) != LV_OK) {
            (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN);
        }
    }
    {
        upd_attempt *ia = NULL; uint32_t ai; lv_mono_time now;
        for (ai = 0u; ai < u->attempt_count; ++ai) {
            if (u->attempts[ai].pub.new_generation == req->from_generation) ia = &u->attempts[ai];
        }
        if (ia != NULL) {
            ia->pub.state = (uint32_t)LV_UPDATE_ROLLED_BACK;
            ia->pub.active_generation_after = new_id;
            if (upd_clock(u, &now) == LV_OK) ia->pub.updated_at = now;
            (void)upd_attempt_add_item(ia, 0u, 2u, "rollback reverse commit", upd_find_gen(u, new_id)->s_commit_ref, NULL);
            if (upd_attempt_persist(u, ia, diag) != LV_OK) {
                (void)pthread_mutex_unlock(&u->lock);
                return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN);
            }
        }
    }
    {
        upd_gen *ngp = upd_find_gen(u, new_id);
        memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
        out->flags = LV_UPDATE_ROLLBACK_FLAG_REVERSE_COMMIT | LV_UPDATE_ROLLBACK_FLAG_HISTORY_PRESERVED;
        out->state = (uint32_t)LV_UPDATE_ROLLED_BACK;
        out->from_generation = req->from_generation; out->to_generation = req->to_generation;
        out->new_generation = new_id; out->rules_effective_generation = new_id;
        out->commit_ref = ngp->s_commit_ref; out->image_commit = ngp->s_image_commit;
        out->old_generation_retained = 1u; out->history_rewritten = 0u;
        out->committed_at = ngp->pub.committed_at; out->evidence = ngp->evidence;
    }
    (void)pthread_mutex_unlock(&u->lock);
    upd_diag_ok(diag, NULL);
    return LV_OK;
}
/* --------------------------------------------------------------- release */

static int cm_retire_query_live(lv_update *u, const lv_retire_target *t, uint64_t *live)
{
    lv_retire_query q; lv_diag ld; lv_err err;
    if (u->retire == NULL || u->retire->query == NULL) return 0;
    memset(&q, 0, sizeof(q)); q.struct_size = (uint32_t)sizeof(q);
    lvmps_diag_clear(&ld);
    err = u->retire->query(u->retire->ctx, t, &q, &ld);
    if (err != LV_OK) { *live = *live + 1u; return 1; }
    *live += q.live_holds + q.live_refs;
    return q.live_holds != 0u || q.live_refs != 0u;
}

static uint64_t cm_old_refs_live(lv_update *u, const upd_gen *g)
{
    uint64_t live = 0u; lv_retire_target t;
    if (u->retire == NULL) return 0u;
    memset(&t, 0, sizeof(t)); t.struct_size = (uint32_t)sizeof(t);
    t.kind = (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER;
    t.provider_id = "kplug.kernel_auth";
    t.provider_id_hash = (uint64_t)LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    t.provider_version = (uint32_t)g->rules.kernel_auth_provider_version;
    (void)cm_retire_query_live(u, &t, &live);
    memset(&t, 0, sizeof(t)); t.struct_size = (uint32_t)sizeof(t);
    t.kind = (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER;
    t.provider_id_hash = g->rules.kernel_auth_ref;
    if (t.provider_id_hash != 0u) (void)cm_retire_query_live(u, &t, &live);
    memset(&t, 0, sizeof(t)); t.struct_size = (uint32_t)sizeof(t);
    t.kind = (uint32_t)LV_RETIRE_TARGET_AUTH_PROVIDER;
    t.provider_id_hash = g->rules.kernel_auth_binding_hash;
    if (t.provider_id_hash != 0u && t.provider_id_hash != g->rules.kernel_auth_ref) (void)cm_retire_query_live(u, &t, &live);
    memset(&t, 0, sizeof(t)); t.struct_size = (uint32_t)sizeof(t);
    t.kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    t.type_pin.struct_size = (uint32_t)sizeof(t.type_pin);
    t.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    t.type_pin.content_hash = g->rules.base_types_hash;
    (void)cm_retire_query_live(u, &t, &live);
    memset(&t, 0, sizeof(t)); t.struct_size = (uint32_t)sizeof(t);
    t.kind = (uint32_t)LV_RETIRE_TARGET_TYPE;
    t.type_pin.struct_size = (uint32_t)sizeof(t.type_pin);
    t.type_pin.format = LVMPS_TYPE_PIN_FORMAT_V1;
    t.type_pin.content_hash = g->rules.base_checkers_hash;
    (void)cm_retire_query_live(u, &t, &live);
    memset(&t, 0, sizeof(t)); t.struct_size = (uint32_t)sizeof(t);
    t.kind = (uint32_t)LV_RETIRE_TARGET_CHECKER;
    t.checker_id_hash = g->rules.base_checkers_hash;
    (void)cm_retire_query_live(u, &t, &live);
    return live;
}

lv_err upd_release_impl(lv_update *u, const lv_update_release_request *req,
                        lv_update_release_result *out, lv_diag *diag)
{
    upd_state_view fresh; lv_err err; upd_gen *tg, *ag; uint64_t live;
    uint8_t *state_bytes = NULL; size_t state_len = 0u; char *commit_hex = NULL;
    char msg[200]; lv_mono_time now;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->reserved2 != 0u || !cm_gov_ok(&req->gov) ||
        req->generation == 0u || req->active_generation == 0u ||
        !upd_evidence_present(&req->serves_independently_evidence) ||
        !upd_evidence_present(&req->responsibilities_complete_evidence) ||
        !upd_evidence_shape_ok(&req->serves_independently_evidence) ||
        !upd_evidence_shape_ok(&req->responsibilities_complete_evidence) ||
        req->required_durability < (uint32_t)LV_AT2_MULTI_FILE ||
        req->required_durability > (uint32_t)LV_AT4_CROSS_REPO) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    memset(&fresh, 0, sizeof(fresh));
    err = upd_git_snapshot(u, &fresh, diag);
    if (err != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return err; }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    out->generation = req->generation; out->active_generation = req->active_generation;
    out->history_retained = 1u;
    if (fresh.active_generation != req->active_generation) {
        out->flags = LV_UPDATE_RELEASE_FLAG_RETENTION_BLOCKED;
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RELEASE_BLOCKED);
    }
    tg = cm_view_gen(&fresh, req->generation);
    ag = cm_view_gen(&fresh, req->active_generation);
    if (tg == NULL || ag == NULL || req->generation == req->active_generation ||
        (tg->pub.state != (uint32_t)LV_UPDATE_GEN_RETAINED &&
         tg->pub.state != (uint32_t)LV_UPDATE_GEN_ROLLED_BACK)) {
        out->flags = LV_UPDATE_RELEASE_FLAG_RETENTION_BLOCKED;
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_OLD_RELEASE_BLOCKED);
    }
    /* The release request carries the active generation's independent-service
     * and responsibilities-complete evidence. Both must be explicit. */
    ag->pub.can_serve_independently = 1u;
    ag->pub.responsibilities_complete = 1u;
    live = cm_old_refs_live(u, tg);
    if (live != 0u) {
        out->flags = LV_UPDATE_RELEASE_FLAG_RETENTION_BLOCKED;
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_OLD_REFS_LIVE);
    }
    if (upd_clock(u, &now) != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_OLD_RELEASE_BLOCKED); }
    if (cm_retained_count(&fresh) == 0u) {
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_OLD_RELEASE_BLOCKED);
    }
    tg->pub.state = (uint32_t)LV_UPDATE_GEN_RETIRED;
    tg->pub.released_at = now;
    cm_merge_revisions(u, &fresh);
    err = upd_state_encode(&fresh, &state_bytes, &state_len);
    if (err != LV_OK) { upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_OLD_RELEASE_BLOCKED); }
    (void)snprintf(msg, sizeof(msg), "update: release retained generation %llu (active %llu)",
                   (unsigned long long)req->generation, (unsigned long long)req->active_generation);
    err = upd_git_commit_state(u, &fresh, state_bytes, state_len, msg, &commit_hex, diag);
    free(state_bytes);
    if (err != LV_OK) {
        upd_state_view_free(&fresh); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, err, upd_reason_for_err(err), LVMPS_UPDATE_DETAIL_DURABILITY);
    }
    free(commit_hex);
    cm_adopt_view(u, &fresh);
    upd_state_view_free(&fresh);
    {
        upd_gen *gg = upd_find_gen(u, req->generation); upd_gen *aa = upd_find_gen(u, req->active_generation);
        if (gg == NULL || aa == NULL || upd_gen_persist(u, gg, diag) != LV_OK ||
            upd_gen_persist(u, aa, diag) != LV_OK) {
            (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME, LVMPS_UPDATE_DETAIL_DURABILITY);
        }
        out->flags = LV_UPDATE_RELEASE_FLAG_RETIRED;
        out->released = 1u; out->released_at = gg->pub.released_at;
        cm_fill_evidence(&out->evidence, "released");
    }
    (void)pthread_mutex_unlock(&u->lock);
    upd_diag_ok(diag, NULL);
    return LV_OK;
}

/* lv-MPS v1.11 update stage and pre-commit abort. */
#include "internal/update/update_internal.h"
#include <lvmps/abi.h>
#include <stdlib.h>
#include <string.h>

static int upd_gov_ok(const lv_update_governance *g)
{
    return g != NULL && g->struct_size == (uint32_t)sizeof(*g) && g->flags == 0u &&
           lvmps_op_id_valid(g->op) && lvmps_cell_id_valid(g->actor) &&
           g->auth_version != 0u && g->control_gen != 0u &&
           upd_evidence_shape_ok(&g->evidence);
}

static int upd_stage_path_ok(const lv_update *u, const char *p)
{
    const char *q;
    if (!upd_str_nonempty(p) || strlen(p) > 1024u) return 0;
    if (strcmp(p, u->kernel_repo_path) == 0) return 0;
    if (u->structure_repo_path != NULL && strcmp(p, u->structure_repo_path) == 0) return 0;
    for (q = p; *q != 0; ++q) {
        if (*q == '\n' || *q == '\r' || *q == '\0') return 0;
    }
    return 1;
}

lv_err upd_stage_impl(lv_update *u, const lv_update_stage_request *req,
                      lv_update_attempt *out, lv_diag *diag)
{
    const lv_update_candidate *cand;
    upd_attempt a; uint64_t adig = 0u; lv_err err; lv_mono_time now;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->reserved != 0u || req->reserved2 != 0u ||
        req->candidate == NULL || !upd_gov_ok(&req->gov)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    cand = req->candidate;
    if (cand->struct_size != (uint32_t)sizeof(*cand) ||
        (cand->flags & ~LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP) != 0u ||
        cand->reserved != 0u || cand->image == NULL || cand->initial_plan == NULL ||
        cand->deployment == NULL || !upd_str_nonempty(cand->image->commit) ||
        !upd_str_bounded(cand->image->commit, 128u) ||
        !upd_evidence_shape_ok(&cand->evidence) ||
        !upd_rule_ref_shape_ok(&cand->new_rules)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    if (u->attempt_count >= 64u) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_CAPACITY);
    }
    err = upd_validate_active_authority(u, diag);
    if (err != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return err; }
    if (!upd_stage_path_ok(u, cand->staging_path)) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_UPDATE_DETAIL_STAGE);
    }
    if (u->active_generation == 0u &&
        (cand->flags & LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP) == 0u) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_STAGE);
    }
    if (u->active_generation != 0u &&
        (cand->flags & LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP) != 0u) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_STAGE);
    }
    if (cand->new_rules.rule_generation <= u->active_rules.rule_generation) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH, LVMPS_UPDATE_DETAIL_SELF_APPROVAL);
    }
    err = upd_artifact_set_digest(cand->image, &adig);
    if (err != LV_OK || adig == 0u) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_UPDATE_DETAIL_STAGE);
    }
    memset(&a, 0, sizeof(a));
    a.has_candidate = 1u;
    a.candidate_flags = cand->flags;
    a.artifact_set_digest = adig;
    a.old_rules_content_hash = u->active_rules.rules_content_hash;
    err = upd_image_copy(cand->image, &a.cand_image);
    if (err == LV_OK) err = upd_plan_copy(cand->initial_plan, &a.cand_plan);
    if (err == LV_OK) err = upd_deployment_copy(cand->deployment, &a.cand_deployment);
    if (err == LV_OK) err = upd_rule_ref_copy(&cand->new_rules, &a.new_rules);
    if (err == LV_OK) err = upd_rule_ref_copy(&u->active_rules, &a.old_rules);
    if (err != LV_OK) { upd_attempt_free(&a); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS); }
    a.s_old_image_commit = upd_strdup(u->active_generation != 0u
        ? (upd_find_gen(u, u->active_generation) != NULL ? upd_find_gen(u, u->active_generation)->s_image_commit : u->active_rules.image_commit)
        : u->active_rules.image_commit);
    a.s_new_image_commit = upd_strdup(cand->image->commit);
    a.s_staging_path = upd_strdup(cand->staging_path);
    a.s_deployment_id = upd_strdup(cand->deployment->deployment_id);
    a.s_old_rules_ref = upd_strdup(u->active_rules.rules_ref);
    a.s_new_rules_ref = upd_strdup(cand->new_rules.rules_ref);
    a.s_environment = upd_strdup("lvmps-v111;update-record-v1;store=structure;git=kernel-repo");
    if (a.s_old_image_commit == NULL || a.s_new_image_commit == NULL ||
        a.s_staging_path == NULL || a.s_old_rules_ref == NULL ||
        a.s_new_rules_ref == NULL || a.s_environment == NULL ||
        (cand->deployment->deployment_id != NULL && a.s_deployment_id == NULL)) {
        upd_attempt_free(&a); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS);
    }
    if (upd_clock(u, &now) != LV_OK) { upd_attempt_free(&a); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_STAGE); }
    a.pub.struct_size = (uint32_t)sizeof(a.pub);
    a.pub.attempt_id = u->next_attempt_id;
    a.pub.flags = 0u; a.pub.state = (uint32_t)LV_UPDATE_STAGED;
    a.pub.checks_passed = 0u; a.pub.checks_failed = 0u; a.pub.checks_run = 0u;
    a.pub.old_generation = u->active_generation;
    a.pub.new_generation = 0u;
    a.pub.old_rule_generation = u->active_rules.rule_generation;
    a.pub.new_rule_generation = cand->new_rules.rule_generation;
    a.pub.old_kernel_auth_ref = u->active_rules.kernel_auth_ref;
    a.pub.new_kernel_auth_ref = cand->new_rules.kernel_auth_ref;
    a.pub.compat_class = (uint32_t)LV_UPDATE_COMPAT_NONE;
    a.pub.a3_class = (uint32_t)LV_UPDATE_A3_NONE;
    a.pub.a2_contract_hash = u->active_a2.contract_hash;
    a.pub.candidate_rules_active = 0u;
    a.pub.old_generation_retained = u->active_generation != 0u ? 1u : 0u;
    a.pub.active_generation_after = u->active_generation;
    a.pub.last_error = LV_OK; a.pub.reason = (uint32_t)LV_REASON_NONE;
    a.pub.created_at = now; a.pub.updated_at = now;
    upd_attempt_sync_pub(&a);
    (void)upd_attempt_add_item(&a, 0u, 2u, "stage candidate", cand->staging_path, NULL);
    (void)upd_attempt_add_item(&a, 0u, 2u, "old/current rules", u->active_rules.rules_ref, NULL);
    (void)upd_attempt_add_item(&a, 0u, 2u, "old/current kernel auth", NULL, LVMPS_KERNEL_AUTH_PROVIDER_ID);
    (void)upd_attempt_add_item(&a, 0u, 2u, "candidate new rules (not active)", cand->new_rules.rules_ref, NULL);
    (void)upd_attempt_add_item(&a, 0u, 2u, "candidate deployment", cand->deployment->deployment_id, NULL);
    err = upd_attempt_persist(u, &a, diag);
    if (err != LV_OK) { upd_attempt_free(&a); (void)pthread_mutex_unlock(&u->lock); return err; }
    if (u->attempt_count == u->attempt_cap) {
        uint32_t ncap = u->attempt_cap == 0u ? 8u : u->attempt_cap * 2u;
        upd_attempt *na = (upd_attempt *)realloc(u->attempts, (size_t)ncap * sizeof(*na));
        if (na == NULL) { upd_attempt_free(&a); (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_CAPACITY); }
        u->attempts = na; u->attempt_cap = ncap;
    }
    u->attempts[u->attempt_count++] = a;
    u->next_attempt_id += 1u;
    *out = u->attempts[u->attempt_count - 1u].pub; out->struct_size = (uint32_t)sizeof(*out);
    (void)pthread_mutex_unlock(&u->lock);
    upd_diag_ok(diag, NULL);
    return LV_OK;
}

lv_err upd_abort_impl(lv_update *u, const lv_update_abort_request *req,
                      lv_update_abort_result *out, lv_diag *diag)
{
    upd_attempt *a; lv_err err; lv_mono_time now; upd_state_view view;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u || req->reserved != 0u ||
        req->reserved2 != 0u || !upd_gov_ok(&req->gov) || req->attempt_id == 0u ||
        !upd_evidence_present(&req->candidate_stopped_evidence) ||
        !upd_evidence_shape_ok(&req->candidate_stopped_evidence) ||
        !upd_str_bounded(req->reason_text, LVMPS_UPDATE_TEXT_MAX) ||
        req->required_durability < (uint32_t)LV_AT2_MULTI_FILE ||
        req->required_durability > (uint32_t)LV_AT4_CROSS_REPO) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    a = upd_find_attempt(u, req->attempt_id);
    if (a == NULL) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_UPDATE_DETAIL_UNKNOWN); }
    if (a->pub.state == (uint32_t)LV_UPDATE_COMMITTED ||
        a->pub.state == (uint32_t)LV_UPDATE_COMMITTING ||
        a->pub.state == (uint32_t)LV_UPDATE_ROLLED_BACK) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_ABORT_AFTER_COMMIT);
    }
    if (req->expected_old_generation != a->pub.old_generation ||
        req->expected_old_generation != u->active_generation) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_STAGE);
    }
    memset(&view, 0, sizeof(view));
    err = upd_git_snapshot(u, &view, diag);
    if (err != LV_OK) { upd_state_view_free(&view); (void)pthread_mutex_unlock(&u->lock); return err; }
    if (view.active_generation != req->expected_old_generation) {
        upd_state_view_free(&view); (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_STAGE);
    }
    upd_state_view_free(&view);
    if (a->pub.state == (uint32_t)LV_UPDATE_ABORTED) {
        memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
        out->state = (uint32_t)LV_UPDATE_ABORTED; out->attempt_id = a->pub.attempt_id;
        out->active_generation = u->active_generation;
        out->candidate_rules_active = 0u;
        out->old_generation_retained = a->pub.old_generation_retained;
        out->evidence = req->candidate_stopped_evidence;
        (void)pthread_mutex_unlock(&u->lock); upd_diag_ok(diag, NULL); return LV_OK;
    }
    if (a->pub.state != (uint32_t)LV_UPDATE_STAGED &&
        a->pub.state != (uint32_t)LV_UPDATE_CHECKING &&
        a->pub.state != (uint32_t)LV_UPDATE_CHECKED) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_STAGE);
    }
    free(a->s_withdraw_reason);
    a->s_withdraw_reason = upd_strdup(req->reason_text != NULL ? req->reason_text : "withdrawn");
    if (a->s_withdraw_reason == NULL) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS); }
    a->pub.state = (uint32_t)LV_UPDATE_ABORTED;
    a->pub.last_error = LV_OK; a->pub.reason = (uint32_t)LV_REASON_NONE;
    (void)upd_set_detail(a, NULL);
    a->pub.candidate_rules_active = 0u;
    a->pub.active_generation_after = u->active_generation;
    a->pub.old_generation_retained = a->pub.old_generation != 0u ? 1u : 0u;
    if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
    (void)upd_attempt_add_item(a, 0u, 2u, "candidate arrested before commit", a->s_staging_path, a->s_withdraw_reason);
    err = upd_attempt_persist(u, a, diag);
    if (err != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return err; }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_UPDATE_ABORTED; out->attempt_id = a->pub.attempt_id;
    out->active_generation = u->active_generation; out->candidate_rules_active = 0u;
    out->old_generation_retained = a->pub.old_generation_retained;
    out->evidence = req->candidate_stopped_evidence;
    (void)pthread_mutex_unlock(&u->lock);
    upd_diag_ok(diag, NULL); return LV_OK;
}

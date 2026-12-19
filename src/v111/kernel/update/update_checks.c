/* lv-MPS v1.11 update checks: shared validation, A0 and A1. */
#include "internal/update/update_internal.h"
#include <lvmps/abi.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/trust.h>
#include "internal/boot/boot_internal.h"
#include <stdlib.h>
#include <string.h>

int upd_rule_ref_shape_ok(const lv_update_rule_ref *r)
{
    if (r == NULL || r->struct_size != (uint32_t)sizeof(*r) || r->flags != 0u ||
        r->reserved != 0u || r->rule_generation == 0u) return 0;
    if (!upd_str_nonempty(r->image_commit) || !upd_str_nonempty(r->rules_ref)) return 0;
    if (!upd_str_bounded(r->image_commit, LVMPS_UPDATE_REF_MAX) ||
        !upd_str_bounded(r->rules_ref, LVMPS_UPDATE_REF_MAX)) return 0;
    if (r->rules_content_hash == 0u || r->kernel_auth_ref == 0u ||
        r->kernel_auth_binding_hash == 0u || r->base_types_hash == 0u ||
        r->base_checkers_hash == 0u) return 0;
    return 1;
}

static int upd_digest_valid(const lv_digest *d)
{
    uint32_t i; int nonzero = 0;
    if (d == NULL || d->algorithm != LVMPS_DIGEST_SHA256 || d->reserved != 0u) return 0;
    for (i = 0u; i < 32u; ++i) if (d->bytes[i] != 0u) nonzero = 1;
    return nonzero;
}

static int upd_digest_eq(const lv_digest *a, const lv_digest *b)
{
    return a->algorithm == b->algorithm && a->reserved == b->reserved &&
           memcmp(a->bytes, b->bytes, 32u) == 0;
}

int upd_rules_match_candidate(const lv_update_rule_ref *cand, const lv_update_rule_ref *cur)
{
    if (cand == NULL || cur == NULL) return 0;
    return cand->rule_generation == cur->rule_generation ||
           (cand->rules_content_hash != 0u &&
            cand->rules_content_hash == cur->rules_content_hash);
}

lv_err upd_validate_active_authority(lv_update *u, lv_diag *diag)
{
    uint32_t i; uint64_t hash = 0u; lv_err err; int present = 0;
    upd_state_view view;
    if (!upd_rule_ref_shape_ok(&u->active_rules)) {
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_RULES_MISSING);
    }
    if (u->active_a2.struct_size != (uint32_t)sizeof(u->active_a2) ||
        u->active_a2.flags != 0u || u->active_a2.reserved != 0u ||
        u->active_a2.item_count == 0u ||
        u->active_a2.item_count > LVMPS_UPDATE_MAX_A2_ITEMS ||
        u->active_a2.items == NULL || u->active_a2.contract_hash == 0u) {
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_RULES_MISSING);
    }
    for (i = 0u; i < u->active_a2.item_count; ++i) {
        const lv_update_a2_item *it = &u->active_a2.items[i];
        if (it->struct_size != (uint32_t)sizeof(*it) || it->kind < 1u || it->kind > 6u ||
            it->required > 1u || it->reserved != 0u || it->reserved2 != 0u ||
            !upd_str_nonempty(it->item_id) || !upd_str_nonempty(it->expectation) ||
            !upd_str_bounded(it->item_id, LVMPS_UPDATE_REF_MAX) ||
            !upd_str_bounded(it->expectation, LVMPS_UPDATE_TEXT_MAX) ||
            !upd_str_bounded(it->expected_ref, LVMPS_UPDATE_REF_MAX) ||
            it->has_expected_digest > 1u ||
            (it->has_expected_digest && !upd_digest_valid(&it->expected_digest)) ||
            !upd_evidence_shape_ok(&it->rule_evidence)) {
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_RULES_MISSING);
        }
    }
    err = upd_a2_contract_hash(&u->active_a2, &hash);
    if (err != LV_OK || hash != u->active_a2.contract_hash) {
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
    }
    if (u->active_a2.rule_generation != u->active_rules.rule_generation) {
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
    }
    if (!upd_kernel_auth_record_ok(u, &u->active_kernel_auth, NULL)) {
        lv_mono_time now;
        if (upd_clock(u, &now) != LV_OK || !upd_kernel_auth_record_ok(u, &u->active_kernel_auth, &now)) {
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING);
        }
    }
    if (u->active_rules.kernel_auth_binding_hash != u->active_kernel_auth.content_hash) {
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISMATCH);
    }
    if (u->active_rules.kernel_auth_provider_version != 0u &&
        u->active_rules.kernel_auth_provider_version != u->active_kernel_auth.u.auth.provider_version) {
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISMATCH);
    }
    err = upd_check_kernel_auth_current(u, &u->active_kernel_auth, diag, &present);
    if (err != LV_OK) return err;
    (void)present;
    memset(&view, 0, sizeof(view));
    err = upd_git_snapshot(u, &view, diag);
    if (err != LV_OK) { upd_state_view_free(&view); return err; }
    if (view.active_generation != u->active_generation) {
        upd_state_view_free(&view);
        return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
    }
    if (view.active_generation != 0u) {
        upd_gen *g = NULL;
        for (i = 0u; i < view.count; ++i) if (view.gens[i].pub.generation == view.active_generation) g = &view.gens[i];
        if (g == NULL || !upd_rule_ref_shape_ok(&g->rules)) {
            upd_state_view_free(&view);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_RECORD_MISSING);
        }
        if (g->rules.kernel_auth_ref != u->active_rules.kernel_auth_ref ||
            g->rules.kernel_auth_binding_hash != u->active_rules.kernel_auth_binding_hash) {
            upd_state_view_free(&view);
            return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISMATCH);
        }
        if (g->rules.rule_generation != u->active_rules.rule_generation ||
            g->rules.rules_content_hash != u->active_rules.rules_content_hash) {
            upd_state_view_free(&view);
            return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
        }
        if (u->active_generation != 0u && u->active_generation == view.active_generation) {
            upd_gen *memg = upd_find_gen(u, u->active_generation);
            if (memg == NULL || memg->pub.state != (uint32_t)LV_UPDATE_GEN_ACTIVE) {
                upd_state_view_free(&view);
                return upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH);
            }
        }
    }
    upd_state_view_free(&view);
    return LV_OK;
}

/* Validate initial plan shape/references and dependency order. boot_update is a
 * valid catalogue id for an M6c candidate (7 required + optional boot_update). */
lv_err upd_plan_validate(const lv_program_image *image, const lv_initial_plan *plan,
                         int require_required, lv_diag *diag)
{
    uint32_t i, j; uint32_t seen_mask = 0u;
    static const uint32_t req_mask = 0x7Fu;
    static const uint32_t dep_bits[8] = {0u, 0u, 1u << 0, 1u << 1, 1u << 2, 1u << 3, 1u << 4, (1u << 1) | (1u << 2) | (1u << 5)};
    if (image == NULL || plan == NULL || plan->struct_size != (uint32_t)sizeof(*plan) ||
        plan->flags != 0u || plan->reserved != 0u || plan->entries == NULL ||
        plan->entry_count == 0u || plan->entry_count > 16u) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    for (i = 0u; i < plan->entry_count; ++i) {
        const lv_initial_material_entry *e = &plan->entries[i];
        uint32_t k; int found = 0;
        if (e->flags != 0u || e->id < 1u || e->id > 8u ||
            !upd_str_nonempty(e->artifact) || !upd_str_nonempty(e->path) ||
            !upd_str_bounded(e->artifact, 256u) || !upd_str_bounded(e->path, 1024u)) {
            return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_UPDATE_DETAIL_A0);
        }
        if ((seen_mask & (1u << (e->id - 1u))) != 0u) {
            return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_UPDATE_DETAIL_A0);
        }
        if ((seen_mask & dep_bits[e->id - 1u]) != dep_bits[e->id - 1u]) {
            return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_UPDATE_DETAIL_A0);
        }
        for (k = 0u; k < image->artifact_count; ++k) {
            if (image->artifacts[k].name != NULL && strcmp(image->artifacts[k].name, e->artifact) == 0) found = 1;
        }
        if (!found) return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A0);
        seen_mask |= 1u << (e->id - 1u);
    }
    (void)j;
    if (require_required && (seen_mask & req_mask) != req_mask) {
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A0);
    }
    return LV_OK;
}

static int upd_deployment_matches_image(const lv_deployment_record *d,
                                        const lv_program_image *img)
{
    uint32_t i, j;
    if (d == NULL || img == NULL) return 0;
    if (!upd_str_nonempty(d->image_commit) || strcmp(d->image_commit, img->commit) != 0) return 0;
    if (d->artifact_count != img->artifact_count) return 0;
    for (i = 0u; i < d->artifact_count; ++i) {
        int found = 0;
        for (j = 0u; j < img->artifact_count; ++j) {
            if (d->artifacts[i].name != NULL && img->artifacts[j].name != NULL &&
                strcmp(d->artifacts[i].name, img->artifacts[j].name) == 0) {
                if (!upd_digest_eq(&d->artifacts[i].digest, &img->artifacts[j].digest)) return 0;
                found = 1; break;
            }
        }
        if (!found) return 0;
    }
    if ((img->flags & LV_IMAGE_FLAG_DEV_UNSIGNED) != 0u) {
        if ((d->flags & LV_DEPLOY_FLAG_DEV_UNSIGNED) == 0u) return 0;
        if ((d->flags & LV_DEPLOY_FLAG_RELEASE_SIGNED) != 0u) return 0;
        if (d->signature_policy != (uint32_t)LV_SIGNATURE_POLICY_NONE) return 0;
        if (upd_str_nonempty(d->signature_ref)) return 0;
    } else if ((img->flags & LV_IMAGE_FLAG_RELEASE_SIGNED) != 0u) {
        if ((d->flags & LV_DEPLOY_FLAG_RELEASE_SIGNED) == 0u) return 0;
        if ((d->flags & LV_DEPLOY_FLAG_DEV_UNSIGNED) != 0u) return 0;
        if (!upd_str_nonempty(img->manifest_root)) return 0;
        if (upd_str_nonempty(d->image_manifest_root) && strcmp(d->image_manifest_root, img->manifest_root) != 0) return 0;
        if (upd_str_nonempty(d->signature_ref) && (!upd_str_nonempty(img->signature_ref) || strcmp(d->signature_ref, img->signature_ref) != 0)) return 0;
        if (!upd_str_nonempty(img->signature_ref)) return 0;
    } else return 0;
    return 1;
}

void upd_check_result_fill(lv_update *u, upd_attempt *a,
                                  lv_update_check_result *out,
                                  uint32_t criterion, int passed, lv_err err,
                                  lv_reason reason, const char *detail,
                                  lv_diag *diag, uint32_t compared,
                                  uint32_t differing, uint64_t steps,
                                  uint64_t bytes)
{
    lv_mono_time now;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->criterion = criterion; out->passed = passed ? 1u : 0u;
    out->checks_passed = a->pub.checks_passed; out->checks_failed = a->pub.checks_failed;
    out->verdict = passed ? LV_TRI_LEGAL : (err == LV_E_UNJUDGED ? LV_TRI_UNDECIDABLE : LV_TRI_PROBLEM);
    out->status = err; out->reason = reason;
    out->validated_rule_generation = a->pub.old_rule_generation;
    out->validated_kernel_auth_ref = a->pub.old_kernel_auth_ref;
    out->validated_rules_content_hash = a->old_rules_content_hash;
    out->candidate_rules_active = 0u;
    out->old_generation_retained = a->pub.old_generation_retained;
    out->compared_count = compared; out->differing_count = differing;
    out->budget_used_steps = steps; out->budget_used_bytes = bytes;
    out->first_failure = passed ? NULL : detail; out->detail = passed ? NULL : detail;
    if (diag != NULL) out->diag = *diag; else lvmps_diag_clear(&out->diag);
    if (upd_clock(u, &now) == LV_OK) out->checked_at = now;
}

int upd_set_detail(upd_attempt *a, const char *detail)
{
    char *copy = upd_strdup(detail);
    if (detail != NULL && copy == NULL) return 0;
    free(a->s_detail); a->s_detail = copy; upd_attempt_sync_pub(a);
    return 1;
}

lv_err upd_check_enter(lv_update *u, uint64_t attempt_id,
                              uint32_t criterion, upd_attempt **out,
                              lv_diag *diag)
{
    upd_attempt *a = upd_find_attempt(u, attempt_id);
    uint32_t need = 0u;
    if (a == NULL) {
        return upd_diag_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE, LVMPS_UPDATE_DETAIL_UNKNOWN);
    }
    if (criterion == (uint32_t)LV_BOOT_CHECK_A1) need = LV_BOOT_CHECK_A0;
    else if (criterion == (uint32_t)LV_BOOT_CHECK_A2) need = LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1;
    else if (criterion == (uint32_t)LV_BOOT_CHECK_A3) need = LV_BOOT_CHECK_A0 | LV_BOOT_CHECK_A1 | LV_BOOT_CHECK_A2;
    if (a->pub.state != (uint32_t)LV_UPDATE_STAGED && a->pub.state != (uint32_t)LV_UPDATE_CHECKING) {
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_CHECK_ORDER);
    }
    if (need != 0u && (a->pub.checks_passed & need) != need) {
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, LVMPS_UPDATE_DETAIL_CHECK_ORDER);
    }
    *out = a;
    return LV_OK;
}

void upd_attempt_state_sync(upd_attempt *a)
{
    if (a->pub.state != (uint32_t)LV_UPDATE_STAGED &&
        a->pub.state != (uint32_t)LV_UPDATE_CHECKING &&
        a->pub.state != (uint32_t)LV_UPDATE_CHECKED) return;
    if (a->pub.checks_failed != 0u) {
        a->pub.state = (uint32_t)LV_UPDATE_REJECTED;
    } else if ((a->pub.checks_passed & LV_BOOT_CHECK_MASK) == LV_BOOT_CHECK_MASK &&
               a->pub.compat_class == (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE) {
        a->pub.state = (uint32_t)LV_UPDATE_CHECKED;
    } else if (a->pub.checks_passed != 0u || a->pub.checks_run != 0u ||
               a->pub.compat_class != (uint32_t)LV_UPDATE_COMPAT_NONE) {
        a->pub.state = (uint32_t)LV_UPDATE_CHECKING;
    } else {
        a->pub.state = (uint32_t)LV_UPDATE_STAGED;
    }
}

lv_err upd_check_record_failure(lv_update *u, upd_attempt *a,
                                       uint32_t criterion, lv_err err,
                                       lv_reason reason, const char *detail,
                                       lv_diag *diag, lv_update_check_result *out,
                                       uint32_t compared, uint32_t differing,
                                       uint64_t steps, uint64_t bytes)
{
    lv_mono_time now; lv_err perr;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err; diag->reason = reason;
        diag->component = LVMPS_UPDATE_COMPONENT;
        diag->component_version = LVMPS_UPDATE_COMPONENT_VERSION;
        diag->detail = detail;
    }
    a->pub.checks_failed |= criterion;
    a->pub.last_error = err; a->pub.reason = (uint32_t)reason;
    (void)upd_set_detail(a, detail);
    a->pub.state = (uint32_t)LV_UPDATE_REJECTED;
    (void)upd_attempt_add_item(a, criterion, 0u, "check", detail, detail);
    if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
    perr = upd_attempt_persist(u, a, diag);
    upd_check_result_fill(u, a, out, criterion, 0, err, reason, detail, diag,
                          compared, differing, steps, bytes);
    if (perr != LV_OK) return perr;
    return err;
}

lv_err upd_check_record_pass(lv_update *u, upd_attempt *a,
                                    uint32_t criterion, lv_update_check_result *out,
                                    lv_diag *diag, uint32_t compared,
                                    uint32_t differing, uint64_t steps,
                                    uint64_t bytes, const char *name,
                                    const char *ref)
{
    lv_mono_time now; lv_err perr;
    a->pub.checks_passed |= criterion;
    a->pub.checks_run |= criterion;
    a->pub.last_error = LV_OK; a->pub.reason = (uint32_t)LV_REASON_NONE;
    (void)upd_set_detail(a, NULL);
    upd_attempt_state_sync(a);
    (void)upd_attempt_add_item(a, criterion, 1u, name, ref, NULL);
    if (upd_clock(u, &now) == LV_OK) a->pub.updated_at = now;
    perr = upd_attempt_persist(u, a, diag);
    upd_check_result_fill(u, a, out, criterion, 1, LV_OK, LV_REASON_NONE, NULL,
                          diag, compared, differing, steps, bytes);
    return perr;
}

/* ---------------------------------------------------------------------- A0 */

lv_err upd_check_a0_impl(lv_update *u, const lv_update_a0_request *req,
                         lv_update_check_result *out, lv_diag *diag)
{
    upd_attempt *a = NULL;
    lv_diag ld; lv_err err; lv_err cerr = LV_OK; lv_reason creason = LV_REASON_NONE;
    const char *cdetail = NULL;
    const lv_program_image *img;
    lv_deployment_decision dec;
    lv_image_artifact_result ares;
    upd_state_view fresh; int have_fresh = 0;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) ||
        (req->flags & ~LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS) != 0u ||
        (req->required_mechanisms_mask != 0u &&
         (req->required_mechanisms_mask & ~LVMPS_UPDATE_SUPPORTED_MECHANISMS) != 0u) ||
        (req->staging_isolation != NULL &&
         (req->staging_isolation->struct_size != (uint32_t)sizeof(*req->staging_isolation) ||
          (req->staging_isolation->flags & ~LV_ISOLATION_APPLIED_FLAG_RESERVED_MASK) != 0u))) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    err = upd_check_enter(u, req->attempt_id, LV_BOOT_CHECK_A0, &a, diag);
    if (err != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return err; }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    if (!a->has_candidate) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_RECORD_MISSING);
    }
    img = &a->cand_image;
    memset(&ld, 0, sizeof(ld));
    err = lvmps_boot_image_check_base(img, img->commit, &ld);
    if (err != LV_OK) { cerr = err; creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err); cdetail = LVMPS_UPDATE_DETAIL_A0; }
    if (cerr == LV_OK) {
        err = lvmps_boot_image_check_artifacts(img, &ld);
        if (err != LV_OK) { cerr = err; creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err); cdetail = LVMPS_UPDATE_DETAIL_A0; }
    }
    if (cerr == LV_OK) {
        lvmps_diag_clear(&ld);
        err = upd_plan_validate(img, &a->cand_plan, 0, &ld);
        if (err != LV_OK) { cerr = err; creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err); cdetail = LVMPS_UPDATE_DETAIL_A0; }
    }
    if (cerr == LV_OK) {
        if (!upd_deployment_matches_image(&a->cand_deployment, img)) {
            cerr = LV_E_OUT_OF_SCOPE; creason = LV_REASON_MODE_VIOLATION; cdetail = LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED;
        }
    }
    if (cerr == LV_OK) {
        lvmps_diag_clear(&ld);
        err = lvmps_deployment_validate(&a->cand_deployment, &ld);
        if (err != LV_OK) { cerr = LV_E_OUT_OF_SCOPE; creason = ld.reason != LV_REASON_NONE ? ld.reason : LV_REASON_MISSING_COVERAGE; cdetail = LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED; }
    }
    if (cerr == LV_OK) {
        memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
        lvmps_diag_clear(&ld);
        err = lvmps_deployment_check(&a->cand_deployment, &u->operator_anchor,
                                     req->staging_isolation, &dec, &ld);
        if (err != LV_OK) {
            cerr = LV_E_OUT_OF_SCOPE; creason = LV_REASON_MISSING_COVERAGE; cdetail = LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED;
        } else if (dec.decision != (uint32_t)LV_DEPLOY_DECISION_ADMIT ||
                   dec.lower_layer_signature_verified != 0u) {
            cerr = LV_E_OUT_OF_SCOPE;
            creason = dec.reason != LV_REASON_NONE ? dec.reason : LV_REASON_MODE_VIOLATION;
            cdetail = LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED;
        }
    }
    if (cerr == LV_OK && ((req->flags & LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS) != 0u ||
                          (img->flags & LV_IMAGE_FLAG_RELEASE_SIGNED) != 0u)) {
        memset(&ares, 0, sizeof(ares)); ares.struct_size = (uint32_t)sizeof(ares);
        lvmps_diag_clear(&ld);
        err = u->artifacts->verify_image_artifacts(u->artifacts->ctx, img, &ares, &ld);
        if (err != LV_OK || (ares.flags & LV_IMAGE_ARTIFACT_RESULT_FLAG_VERIFIED) == 0u ||
            ares.matched != img->artifact_count || ares.missing != 0u || ares.mismatched != 0u) {
            cerr = err != LV_OK ? err : LV_E_NOT_READY;
            creason = (ld.reason != LV_REASON_NONE) ? ld.reason : LV_REASON_MISSING_COVERAGE;
            cdetail = LVMPS_UPDATE_DETAIL_A0;
        }
    }
    if (cerr == LV_OK) {
        memset(&fresh, 0, sizeof(fresh));
        err = upd_git_snapshot(u, &fresh, &ld);
        if (err != LV_OK) { cerr = err; creason = upd_reason_for_err(err); cdetail = LVMPS_UPDATE_DETAIL_A0; }
        else {
            have_fresh = 1;
            if (fresh.active_generation != a->pub.old_generation) {
                upd_gen *ng = NULL; uint32_t fi;
                for (fi = 0u; fi < fresh.count; ++fi) if (fresh.gens[fi].pub.generation == fresh.active_generation) ng = &fresh.gens[fi];
                if (ng != NULL && upd_rules_match_candidate(&a->new_rules, &ng->rules)) {
                    cerr = LV_E_OUT_OF_SCOPE; creason = LV_REASON_OWNER_MISMATCH; cdetail = LVMPS_UPDATE_DETAIL_CANDIDATE_RULES_ACTIVE;
                } else {
                    cerr = LV_E_CONSTRAINT_CHANGED; creason = LV_REASON_BINDING_STALE; cdetail = LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH;
                }
            }
        }
    }
    if (have_fresh) upd_state_view_free(&fresh);
    if (cerr != LV_OK) {
        lv_err rerr;
        lv_diag fd; lvmps_diag_clear(&fd);
        fd.status = cerr; fd.reason = creason;
        rerr = upd_check_record_failure(u, a, LV_BOOT_CHECK_A0, cerr, creason,
                                        cdetail != NULL ? cdetail : LVMPS_UPDATE_DETAIL_A0,
                                        &fd, out, 0u, 0u, 0u, 0u);
        if (diag != NULL) *diag = fd;
        (void)pthread_mutex_unlock(&u->lock);
        return rerr;
    }
    {
        lv_err rerr;
        (void)upd_attempt_add_item(a, LV_BOOT_CHECK_A0, 1u, "A0 loadable", img->commit, NULL);
        rerr = upd_check_record_pass(u, a, LV_BOOT_CHECK_A0, out, diag,
                                     img->artifact_count, 0u, 0u, 0u,
                                     "A0 loadable", img->commit);
        (void)pthread_mutex_unlock(&u->lock);
        if (rerr != LV_OK) return rerr;
        upd_diag_ok(diag, NULL);
        return LV_OK;
    }
}

/* ---------------------------------------------------------------------- A1 */

#define UPD_A1_MAX_STEPS (1024u * 1024u)
#define UPD_A1_MAX_BYTES (1024u * 1024u * 1024u)
#define UPD_A1_MAX_DEPTH 64u

lv_err upd_check_a1_impl(lv_update *u, const lv_update_a1_request *req,
                         lv_update_check_result *out, lv_diag *diag)
{
    upd_attempt *a = NULL; lv_err err; lv_err cerr = LV_OK; lv_reason creason = LV_REASON_NONE;
    const char *cdetail = NULL; lv_diag ld;
    uint64_t steps = 0u, bytes = 0u; uint32_t depth = 1u, i;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        !upd_str_nonempty(req->staging_path)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    err = upd_check_enter(u, req->attempt_id, LV_BOOT_CHECK_A1, &a, diag);
    if (err != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return err; }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    if (!a->has_candidate) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
    if (a->s_staging_path == NULL || strcmp(a->s_staging_path, req->staging_path) != 0 ||
        strcmp(req->staging_path, u->kernel_repo_path) == 0 ||
        (u->structure_repo_path != NULL && strcmp(req->staging_path, u->structure_repo_path) == 0)) {
        cerr = LV_E_OUT_OF_SCOPE; creason = LV_REASON_OUT_OF_SCOPE; cdetail = LVMPS_UPDATE_DETAIL_A1;
    }
    if (cerr == LV_OK && (req->budget_steps == 0u || req->budget_bytes == 0u || req->budget_depth == 0u ||
                          req->budget_steps > UPD_A1_MAX_STEPS || req->budget_bytes > UPD_A1_MAX_BYTES ||
                          req->budget_depth > UPD_A1_MAX_DEPTH)) {
        cerr = LV_E_NOT_READY; creason = LV_REASON_BUDGET_EXHAUSTED; cdetail = LVMPS_UPDATE_DETAIL_A1_BUDGET;
    }
    if (cerr == LV_OK) {
        lvmps_diag_clear(&ld);
        err = lvmps_boot_image_check_base(&a->cand_image, a->cand_image.commit, &ld);
        if (err != LV_OK) { cerr = err; creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err); cdetail = LVMPS_UPDATE_DETAIL_A1; }
    }
    if (cerr == LV_OK) {
        lvmps_diag_clear(&ld);
        err = upd_plan_validate(&a->cand_image, &a->cand_plan, 1, &ld);
        if (err != LV_OK) { cerr = err; creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err); cdetail = LVMPS_UPDATE_DETAIL_A1; }
    }
    if (cerr == LV_OK) {
        lvmps_diag_clear(&ld);
        err = lvmps_boot_image_check_artifacts(&a->cand_image, &ld);
        if (err != LV_OK) { cerr = err; creason = ld.reason != LV_REASON_NONE ? ld.reason : upd_reason_for_err(err); cdetail = LVMPS_UPDATE_DETAIL_A1; }
    }
    if (cerr == LV_OK) {
        steps = 4u + (uint64_t)a->cand_plan.entry_count + (uint64_t)a->cand_image.artifact_count;
        bytes = strlen(a->s_staging_path) + strlen(a->s_new_image_commit);
        if (a->cand_image.manifest_root != NULL) bytes += strlen(a->cand_image.manifest_root);
        if (a->cand_image.compat_manifest != NULL) bytes += strlen(a->cand_image.compat_manifest);
        if (a->cand_image.signature_ref != NULL) bytes += strlen(a->cand_image.signature_ref);
        for (i = 0u; i < a->cand_image.artifact_count; ++i) {
            if (a->cand_image.artifacts[i].name != NULL) bytes += strlen(a->cand_image.artifacts[i].name);
        }
        for (i = 0u; i < a->cand_plan.entry_count; ++i) {
            if (a->cand_plan.entries[i].artifact != NULL) bytes += strlen(a->cand_plan.entries[i].artifact);
            if (a->cand_plan.entries[i].path != NULL) bytes += strlen(a->cand_plan.entries[i].path);
        }
        if (steps > req->budget_steps || bytes > req->budget_bytes ||
            (uint64_t)depth > req->budget_depth) {
            cerr = LV_E_NOT_READY; creason = LV_REASON_BUDGET_EXHAUSTED; cdetail = LVMPS_UPDATE_DETAIL_A1_BUDGET;
        }
    }
    if (cerr != LV_OK) {
        lv_err rerr; lv_diag fd; lvmps_diag_clear(&fd);
        fd.status = cerr; fd.reason = creason;
        rerr = upd_check_record_failure(u, a, LV_BOOT_CHECK_A1, cerr, creason,
                                        cdetail != NULL ? cdetail : LVMPS_UPDATE_DETAIL_A1,
                                        &fd, out, (uint32_t)a->cand_plan.entry_count, 0u,
                                        steps, bytes);
        if (diag != NULL) *diag = fd;
        (void)pthread_mutex_unlock(&u->lock);
        return rerr;
    }
    {
        lv_err rerr;
        (void)upd_attempt_add_item(a, LV_BOOT_CHECK_A1, 1u, "A1 bounded self-check",
                                   a->s_staging_path, NULL);
        rerr = upd_check_record_pass(u, a, LV_BOOT_CHECK_A1, out, diag,
                                     (uint32_t)a->cand_plan.entry_count, 0u, steps, bytes,
                                     "A1 bounded self-check", a->s_staging_path);
        (void)pthread_mutex_unlock(&u->lock);
        if (rerr != LV_OK) return rerr;
        upd_diag_ok(diag, NULL);
        return LV_OK;
    }
}

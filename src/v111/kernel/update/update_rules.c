/* lv-MPS v1.11 update checks: A2 product contract, A3 non-copy, compatibility. */
#include "internal/update/update_internal.h"
#include <lvmps/abi.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/boot.h>
#include <stdlib.h>
#include <string.h>

static int rul_digest_valid(const lv_digest *d)
{
    uint32_t i; int nz = 0;
    if (d == NULL || d->algorithm != LVMPS_DIGEST_SHA256 || d->reserved != 0u) return 0;
    for (i = 0u; i < 32u; ++i) if (d->bytes[i] != 0u) nz = 1;
    return nz;
}
static int rul_digest_eq(const lv_digest *a, const lv_digest *b)
{
    return a->algorithm == b->algorithm && a->reserved == b->reserved &&
           memcmp(a->bytes, b->bytes, 32u) == 0;
}

int upd_validate_contract_shape(const lv_update_a2_contract *c, lv_diag *diag)
{
    uint32_t i, j; uint64_t h = 0u;
    if (c == NULL || c->struct_size != (uint32_t)sizeof(*c) || c->flags != 0u ||
        c->rule_generation == 0u || c->contract_hash == 0u || c->reserved != 0u ||
        c->items == NULL || c->item_count == 0u ||
        c->item_count > LVMPS_UPDATE_MAX_A2_ITEMS || !upd_evidence_shape_ok(&c->evidence)) {
        upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_A2);
        return 0;
    }
    for (i = 0u; i < c->item_count; ++i) {
        const lv_update_a2_item *it = &c->items[i];
        if (it->struct_size != (uint32_t)sizeof(*it) || it->kind < 1u || it->kind > 6u ||
            it->required > 1u || it->reserved != 0u || it->reserved2 != 0u ||
            !upd_str_nonempty(it->item_id) || !upd_str_nonempty(it->expectation) ||
            !upd_str_bounded(it->item_id, LVMPS_UPDATE_REF_MAX) ||
            !upd_str_bounded(it->expectation, LVMPS_UPDATE_TEXT_MAX) ||
            !upd_str_bounded(it->expected_ref, LVMPS_UPDATE_REF_MAX) ||
            it->has_expected_digest > 1u ||
            (it->has_expected_digest && !rul_digest_valid(&it->expected_digest)) ||
            !upd_evidence_shape_ok(&it->rule_evidence)) {
            upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_A2);
            return 0;
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(c->items[j].item_id, it->item_id) == 0) {
                upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_A2);
                return 0;
            }
        }
    }
    if (upd_a2_contract_hash(c, &h) != LV_OK || h == 0u || h != c->contract_hash) {
        upd_diag_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE, LVMPS_UPDATE_DETAIL_A2);
        return 0;
    }
    return 1;
}

static int rul_product_shape(const lv_update_product *p, lv_diag *diag)
{
    uint32_t i, j;
    if (p == NULL || p->struct_size != (uint32_t)sizeof(*p) || p->flags != 0u ||
        p->reserved != 0u || !upd_str_nonempty(p->image_commit) ||
        !upd_str_bounded(p->image_commit, LVMPS_UPDATE_REF_MAX) ||
        !upd_str_nonempty(p->artifact_set_ref) || p->artifact_set_digest == 0u ||
        !upd_str_nonempty(p->declaration_ref) || p->declaration_digest == 0u ||
        !upd_str_bounded(p->artifact_set_ref, LVMPS_UPDATE_REF_MAX) ||
        !upd_str_bounded(p->declaration_ref, LVMPS_UPDATE_REF_MAX) ||
        !upd_evidence_shape_ok(&p->evidence) ||
        (p->item_count > 0u && p->items == NULL)) {
        upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_A2);
        return 0;
    }
    for (i = 0u; i < p->item_count; ++i) {
        const lv_update_product_item *it = &p->items[i];
        if (it->struct_size != (uint32_t)sizeof(*it) || it->kind < 1u || it->kind > 6u ||
            it->reserved != 0u || it->reserved2 != 0u || it->reserved3 != 0u ||
            !upd_str_nonempty(it->item_id) || !upd_str_nonempty(it->actual_ref) ||
            !upd_str_bounded(it->item_id, LVMPS_UPDATE_REF_MAX) ||
            !upd_str_bounded(it->actual_ref, LVMPS_UPDATE_REF_MAX) ||
            !upd_str_bounded(it->budget_kind, LVMPS_UPDATE_REF_MAX) ||
            !upd_str_bounded(it->permissions, LVMPS_UPDATE_TEXT_MAX) ||
            !upd_str_bounded(it->observation_ref, LVMPS_UPDATE_REF_MAX) ||
            it->has_actual_digest > 1u ||
            (it->has_actual_digest && !rul_digest_valid(&it->actual_digest)) ||
            !upd_evidence_shape_ok(&it->evidence)) {
            upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_A2_ITEM);
            return 0;
        }
        for (j = 0u; j < i; ++j) {
            if (strcmp(p->items[j].item_id, it->item_id) == 0) {
                upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_A2_ITEM);
                return 0;
            }
        }
    }
    return 1;
}

int upd_validate_product_shape(const lv_update_product *p, lv_diag *diag)
{
    return rul_product_shape(p, diag);
}

static lv_err a2_fail_attempt(lv_update *u, upd_attempt *a, lv_err err,
                              lv_reason reason, const char *detail,
                              lv_update_check_result *out, uint32_t compared,
                              uint32_t differing, lv_diag *diag)
{
    lv_diag fd; lvmps_diag_clear(&fd);
    fd.status = err; fd.reason = reason;
    return upd_check_record_failure(u, a, LV_BOOT_CHECK_A2, err, reason, detail,
                                    &fd, out, compared, differing, 0u, 0u);
}

/* ---------------------------------------------------------------------- A2 */

lv_err upd_check_a2_impl(lv_update *u, const lv_update_a2_request *req,
                         lv_update_check_result *out, lv_diag *diag)
{
    upd_attempt *a = NULL; lv_err err; lv_diag ld;
    const lv_update_a2_contract *c; const lv_update_product *p;
    uint64_t adig = 0u;
    lv_update_a2_item_result *res = NULL;
    uint32_t i, fail_count = 0u, undec_count = 0u;
    lv_err ferr = LV_OK; lv_reason freason = LV_REASON_NONE; const char *fdetail = NULL;
    int first_required_fail_set = 0;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) || req->flags != 0u ||
        req->contract == NULL || req->product == NULL ||
        (req->out_items == NULL && req->out_item_cap != 0u)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    err = upd_check_enter(u, req->attempt_id, LV_BOOT_CHECK_A2, &a, diag);
    if (err != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return err; }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    if (!a->has_candidate) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
    c = req->contract; p = req->product;
    /* The vetted old-rule contract is captured before staging. A candidate or
     * caller-supplied contract that differs (even with a different hash) is
     * self-approval and is rejected before item evaluation. */
    if (c->struct_size != (uint32_t)sizeof(*c) ||
        c->rule_generation != a->pub.old_rule_generation ||
        c->contract_hash != a->pub.a2_contract_hash ||
        !upd_a2_contract_equal(c, &u->active_a2)) {
        err = LV_E_OUT_OF_SCOPE;
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, err, LV_REASON_OWNER_MISMATCH, LVMPS_UPDATE_DETAIL_SELF_APPROVAL);
    }
    if (!upd_validate_contract_shape(c, &ld)) {
        err = LV_E_NOT_READY; (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, err, LV_REASON_UNDECIDABLE, LVMPS_UPDATE_DETAIL_A2);
    }
    if (!rul_product_shape(p, &ld)) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_UPDATE_DETAIL_A2_ITEM);
    }
    if (strcmp(p->image_commit, a->s_new_image_commit) != 0) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, LVMPS_UPDATE_DETAIL_A2_ITEM);
    }
    if (upd_artifact_set_digest(&a->cand_image, &adig) != LV_OK || adig == 0u ||
        adig != p->artifact_set_digest) {
        err = a2_fail_attempt(u, a, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                              LVMPS_UPDATE_DETAIL_A2_ITEM, out, c->item_count, 0u, &ld);
        if (diag != NULL) *diag = ld;
        (void)pthread_mutex_unlock(&u->lock); return err;
    }
    res = (lv_update_a2_item_result *)calloc(c->item_count, sizeof(*res));
    if (res == NULL) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_ARGS); }
    for (i = 0u; i < c->item_count; ++i) {
        const lv_update_a2_item *ci = &c->items[i];
        const lv_update_product_item *pi = NULL;
        uint32_t j; int found = 0; int outcome = 0; lv_err ierr = LV_OK;
        lv_reason ireason = LV_REASON_NONE; const char *idetail = NULL;
        res[i].struct_size = (uint32_t)sizeof(res[i]);
        res[i].kind = ci->kind; res[i].item_id = ci->item_id;
        for (j = 0u; j < p->item_count; ++j) {
            if (strcmp(p->items[j].item_id, ci->item_id) == 0) { pi = &p->items[j]; found = 1; break; }
        }
        if (!found) {
            if (ci->required) {
                outcome = (uint32_t)LV_UPDATE_A2_OUTCOME_FAIL;
                ierr = LV_E_NOT_READY; ireason = LV_REASON_MISSING_COVERAGE; idetail = LVMPS_UPDATE_DETAIL_A2_MISSING;
            } else {
                outcome = (uint32_t)LV_UPDATE_A2_OUTCOME_PASS;
            }
        } else {
            int hard_fail = 0; int undec = 0;
            if (pi->kind != ci->kind) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
            if (!hard_fail && upd_str_nonempty(ci->expected_ref) &&
                strcmp(pi->actual_ref, ci->expected_ref) != 0) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
            if (!hard_fail && ci->has_expected_digest) {
                if (!pi->has_actual_digest) { undec = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
                else if (!rul_digest_eq(&ci->expected_digest, &pi->actual_digest)) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
            }
            if (!hard_fail && !undec && !upd_str_nonempty(ci->expected_ref) && !ci->has_expected_digest) {
                switch (ci->kind) {
                case LV_UPDATE_A2_MANIFEST:
                    if (!upd_str_nonempty(p->declaration_ref)) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
                    break;
                case LV_UPDATE_A2_TYPE_PROTOCOL:
                    if (!upd_str_nonempty(p->type_manifest_ref) || !upd_str_nonempty(p->protocol_manifest_ref)) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
                    break;
                case LV_UPDATE_A2_BUDGET:
                    if (pi->budget_units == 0u || !upd_str_nonempty(pi->budget_kind)) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
                    break;
                case LV_UPDATE_A2_BEHAVIOR:
                    if (!upd_str_nonempty(pi->observation_ref)) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
                    break;
                case LV_UPDATE_A2_INSTALL:
                    if (!upd_str_nonempty(pi->permissions)) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
                    break;
                case LV_UPDATE_A2_CUSTOM:
                    if (!pi->has_actual_digest && !upd_evidence_present(&pi->evidence)) { hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; }
                    break;
                default: hard_fail = 1; idetail = LVMPS_UPDATE_DETAIL_A2_ITEM; break;
                }
            }
            if (undec) { outcome = (uint32_t)LV_UPDATE_A2_OUTCOME_UNDECIDABLE; ierr = LV_E_UNJUDGED; ireason = LV_REASON_UNDECIDABLE; }
            else if (hard_fail) { outcome = (uint32_t)LV_UPDATE_A2_OUTCOME_FAIL; ierr = LV_E_OUT_OF_SCOPE; ireason = LV_REASON_OUT_OF_SCOPE; }
            else { outcome = (uint32_t)LV_UPDATE_A2_OUTCOME_PASS; }
        }
        res[i].outcome = outcome; res[i].status = ierr; res[i].reason = ireason;
        res[i].detail = idetail;
        if (outcome != (uint32_t)LV_UPDATE_A2_OUTCOME_PASS) {
            fail_count += 1u;
            if (outcome == (uint32_t)LV_UPDATE_A2_OUTCOME_UNDECIDABLE) undec_count += 1u;
            if (ci->required && !first_required_fail_set) {
                first_required_fail_set = 1; ferr = ierr; freason = ireason;
                fdetail = idetail != NULL ? idetail : LVMPS_UPDATE_DETAIL_A2_ITEM;
            }
        }
    }
    if (req->out_item_count != NULL) *req->out_item_count = c->item_count;
    if (req->out_items != NULL) {
        uint32_t capn = req->out_item_cap < c->item_count ? req->out_item_cap : c->item_count;
        for (i = 0u; i < capn; ++i) req->out_items[i] = res[i];
    }
    if (first_required_fail_set) {
        uint32_t uc = c->item_count;
        lv_err rerr;
        if (out->struct_size == 0u) out->struct_size = (uint32_t)sizeof(*out);
        rerr = a2_fail_attempt(u, a, ferr, freason, fdetail, out, uc, fail_count, diag);
        free(res); (void)pthread_mutex_unlock(&u->lock);
        if (rerr == ferr) upd_diag_ok(diag, NULL);
        if (diag != NULL) {
            diag->status = ferr; diag->reason = freason; diag->detail = fdetail;
            diag->component = LVMPS_UPDATE_COMPONENT; diag->component_version = LVMPS_UPDATE_COMPONENT_VERSION;
        }
        return rerr;
    }
    {
        lv_err rerr;
        (void)upd_attempt_add_item(a, LV_BOOT_CHECK_A2, 1u, "A2 old-rule contract",
                                   c->contract_hash != 0u ? "contract" : NULL, NULL);
        rerr = upd_check_record_pass(u, a, LV_BOOT_CHECK_A2, out, diag,
                                     c->item_count, 0u, 0u, 0u, "A2 old-rule contract", "contract");
        free(res); (void)pthread_mutex_unlock(&u->lock);
        if (rerr != LV_OK) return rerr;
        if (req->out_items != NULL && req->out_item_cap < c->item_count) {
            upd_diag_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY, LVMPS_UPDATE_DETAIL_CAPACITY);
            return LV_E_ARENA_FULL;
        }
        upd_diag_ok(diag, NULL);
        return LV_OK;
    }
}

/* ---------------------------------------------------------------------- A3 */

static lv_err a3_fail_attempt(lv_update *u, upd_attempt *a, uint32_t a3class,
                              lv_err err, lv_reason reason, const char *detail,
                              lv_update_check_result *out, uint32_t compared,
                              uint32_t differing)
{
    lv_diag fd;
    a->pub.a3_class = a3class;
    lvmps_diag_clear(&fd); fd.status = err; fd.reason = reason;
    return upd_check_record_failure(u, a, LV_BOOT_CHECK_A3, err, reason, detail,
                                    &fd, out, compared, differing, 0u, 0u);
}

lv_err upd_check_a3_impl(lv_update *u, const lv_update_a3_request *req,
                         lv_update_check_result *out, lv_diag *diag)
{
    upd_attempt *a = NULL; lv_err err;
    const lv_update_a3_basis *b; const lv_update_product *p;
    uint64_t adig = 0u;
    uint32_t i, j, compared = 0u, differing = 0u;
    int substantive = 0, metadata_diff = 0, undec = 0, hard = 0;
    const char *hard_detail = NULL;
    if (diag != NULL) lvmps_diag_clear(diag);
    if (u == NULL || req == NULL || out == NULL ||
        req->struct_size != (uint32_t)sizeof(*req) ||
        (req->flags & ~LV_UPDATE_CHECK_FLAG_VERIFY_OLD_PRODUCT) != 0u ||
        req->basis == NULL || req->product == NULL ||
        (req->candidate_surface_count > 0u && req->candidate_surfaces == NULL)) {
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    (void)pthread_mutex_lock(&u->lock);
    err = upd_check_enter(u, req->attempt_id, LV_BOOT_CHECK_A3, &a, diag);
    if (err != LV_OK) { (void)pthread_mutex_unlock(&u->lock); return err; }
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out);
    if (!a->has_candidate) { (void)pthread_mutex_unlock(&u->lock); return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_RECORD_MISSING); }
    b = req->basis; p = req->product;
    if (b->struct_size != (uint32_t)sizeof(*b) || b->flags != 0u || b->reserved != 0u ||
        b->reserved2 != 0u || !upd_str_nonempty(b->old_image_commit) ||
        !upd_str_bounded(b->old_image_commit, LVMPS_UPDATE_REF_MAX) ||
        !upd_str_bounded(b->old_declaration_ref, LVMPS_UPDATE_REF_MAX) ||
        b->surface_count == 0u || b->surface_count > LVMPS_UPDATE_MAX_A3_SURFACES ||
        b->surfaces == NULL || !upd_evidence_shape_ok(&b->evidence)) {
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, LVMPS_UPDATE_DETAIL_ARGS);
    }
    if (b->old_product_verified != 1u) {
        err = a3_fail_attempt(u, a, (uint32_t)LV_UPDATE_A3_UNDECIDABLE, LV_E_UNJUDGED,
                              LV_REASON_UNDECIDABLE, LVMPS_UPDATE_DETAIL_A3_UNDECIDABLE, out, 0u, 0u);
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_UNJUDGED, LV_REASON_UNDECIDABLE, LVMPS_UPDATE_DETAIL_A3_UNDECIDABLE);
    }
    if (b->old_generation != a->pub.old_generation) {
        (void)a3_fail_attempt(u, a, (uint32_t)LV_UPDATE_A3_UNDECIDABLE, LV_E_NOT_READY,
                              LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH, out, 0u, 0u);
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH);
    }
    if (a->pub.old_generation == 0u) {
        if ((a->candidate_flags & LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP) == 0u ||
            b->old_generation != 0u || strcmp(b->old_image_commit, u->active_rules.image_commit) != 0) {
            (void)a3_fail_attempt(u, a, (uint32_t)LV_UPDATE_A3_UNDECIDABLE, LV_E_NOT_READY,
                                  LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH, out, 0u, 0u);
            (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH);
        }
    } else {
        upd_gen *og = upd_find_gen(u, a->pub.old_generation);
        if (og == NULL || strcmp(b->old_image_commit, og->pub.image_commit) != 0 ||
            (og->pub.artifact_set_digest != 0u && b->old_artifact_set_digest != og->pub.artifact_set_digest) ||
            (b->old_artifact_set_digest == 0u && og->pub.artifact_set_digest != 0u)) {
            (void)a3_fail_attempt(u, a, (uint32_t)LV_UPDATE_A3_UNDECIDABLE, LV_E_NOT_READY,
                                  LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH, out, 0u, 0u);
            (void)pthread_mutex_unlock(&u->lock);
            return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH);
        }
    }
    if (p->struct_size != (uint32_t)sizeof(*p) || p->flags != 0u || p->reserved != 0u ||
        !upd_str_nonempty(p->image_commit) || strcmp(p->image_commit, a->s_new_image_commit) != 0 ||
        !upd_str_nonempty(p->declaration_ref) || p->declaration_digest == 0u ||
        upd_artifact_set_digest(&a->cand_image, &adig) != LV_OK || adig == 0u ||
        adig != p->artifact_set_digest) {
        (void)a3_fail_attempt(u, a, (uint32_t)LV_UPDATE_A3_UNDECIDABLE, LV_E_NOT_READY,
                              LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH, out, 0u, 0u);
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, LV_E_NOT_READY, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH);
    }
    /* Validate candidate observations shape (all supplied entries; extras later ignored). */
    for (j = 0u; j < req->candidate_surface_count; ++j) {
        const lv_update_a3_observation *o = &req->candidate_surfaces[j];
        if (o->struct_size != (uint32_t)sizeof(*o) || o->kind < 1u || o->kind > 10u ||
            o->reserved != 0u || o->reserved2 != 0u || o->reserved3 != 0u || o->reserved4 != 0u ||
            !upd_str_nonempty(o->name) || !upd_str_nonempty(o->candidate_ref) ||
            !upd_str_bounded(o->name, LVMPS_UPDATE_REF_MAX) ||
            !upd_str_bounded(o->candidate_ref, LVMPS_UPDATE_REF_MAX) ||
            o->has_candidate_digest > 1u ||
            (o->has_candidate_digest && !rul_digest_valid(&o->candidate_digest)) ||
            !upd_evidence_shape_ok(&o->evidence)) {
            undec = 1;
        }
    }
    /* Validate basis surfaces. */
    for (i = 0u; i < b->surface_count && !hard; ++i) {
        const lv_update_a3_surface *s = &b->surfaces[i];
        int is_version;
        const lv_update_a3_observation *found = NULL; uint32_t found_count = 0u;
        if (s->struct_size != (uint32_t)sizeof(*s) || s->kind < 1u || s->kind > 10u ||
            s->version_metadata > 1u || s->reserved != 0u || s->reserved2 != 0u ||
            s->reserved3 != 0u || !upd_str_nonempty(s->name) || !upd_str_nonempty(s->old_ref) ||
            !upd_str_bounded(s->name, LVMPS_UPDATE_REF_MAX) ||
            !upd_str_bounded(s->old_ref, LVMPS_UPDATE_REF_MAX) ||
            s->has_old_digest > 1u ||
            (s->has_old_digest && !rul_digest_valid(&s->old_digest)) ||
            !upd_evidence_shape_ok(&s->evidence)) {
            hard = 1; hard_detail = LVMPS_UPDATE_DETAIL_A3_MISMATCH; break;
        }
        for (j = 0u; j < i; ++j) {
            if (b->surfaces[j].kind == s->kind && strcmp(b->surfaces[j].name, s->name) == 0) {
                undec = 1; break;
            }
        }
        is_version = s->version_metadata != 0u || s->kind == (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
        if (!is_version && s->has_old_digest == 0u) { undec = 1; continue; }
        for (j = 0u; j < req->candidate_surface_count; ++j) {
            const lv_update_a3_observation *o = &req->candidate_surfaces[j];
            if (o->kind == s->kind && strcmp(o->name, s->name) == 0) { found = o; found_count += 1u; }
        }
        if (found_count > 1u) { undec = 1; continue; }
        compared += 1u;
        if (is_version) {
            if (found != NULL) {
                if (strcmp(found->candidate_ref, s->old_ref) != 0) metadata_diff = 1;
                if (found->has_candidate_digest && s->has_old_digest &&
                    !rul_digest_eq(&found->candidate_digest, &s->old_digest)) metadata_diff = 1;
            }
            continue;
        }
        if (found == NULL || found->has_candidate_digest == 0u) {
            undec = 1; continue;
        }
        if (!rul_digest_eq(&found->candidate_digest, &s->old_digest)) {
            substantive = 1; differing += 1u;
        }
    }
    if (hard) {
        err = a3_fail_attempt(u, a, (uint32_t)LV_UPDATE_A3_UNDECIDABLE, LV_E_NOT_READY,
                              LV_REASON_MISSING_COVERAGE, hard_detail != NULL ? hard_detail : LVMPS_UPDATE_DETAIL_A3_MISMATCH,
                              out, compared, differing);
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, err, LV_REASON_MISSING_COVERAGE, LVMPS_UPDATE_DETAIL_A3_MISMATCH);
    }
    if (undec) {
        err = a3_fail_attempt(u, a, (uint32_t)LV_UPDATE_A3_UNDECIDABLE, LV_E_UNJUDGED,
                              LV_REASON_UNDECIDABLE, LVMPS_UPDATE_DETAIL_A3_UNDECIDABLE, out, compared, differing);
        (void)pthread_mutex_unlock(&u->lock);
        return upd_diag_fail(diag, err == LV_E_UNJUDGED ? LV_E_UNJUDGED : err, LV_REASON_UNDECIDABLE, LVMPS_UPDATE_DETAIL_A3_UNDECIDABLE);
    }
    if (!substantive) {
        uint32_t cls = metadata_diff ? (uint32_t)LV_UPDATE_A3_VERSION_ONLY : (uint32_t)LV_UPDATE_A3_IDENTICAL;
        const char *det = metadata_diff ? LVMPS_UPDATE_DETAIL_A3_VERSION_ONLY : LVMPS_UPDATE_DETAIL_A3_COPY;
        lv_err rerr = a3_fail_attempt(u, a, cls, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, det, out, compared, differing);
        (void)pthread_mutex_unlock(&u->lock);
        upd_diag_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, det);
        return rerr;
    }
    {
        lv_err rerr;
        a->pub.a3_class = (uint32_t)LV_UPDATE_A3_SUBSTANTIVE;
        (void)upd_attempt_add_item(a, LV_BOOT_CHECK_A3, 1u, "A3 substantive difference", "basis", NULL);
        rerr = upd_check_record_pass(u, a, LV_BOOT_CHECK_A3, out, diag, compared, differing, 0u, 0u,
                                     "A3 substantive difference", "basis");
        (void)pthread_mutex_unlock(&u->lock);
        if (rerr != LV_OK) return rerr;
        upd_diag_ok(diag, NULL);
        return LV_OK;
    }
}

/* lv-MPS v1.11 update helpers: diagnostics, owned records, evidence. */
#include "internal/update/update_internal.h"
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/retire.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

lv_err upd_diag_fail(lv_diag *diag, lv_err err, lv_reason reason,
                     const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = LVMPS_UPDATE_COMPONENT;
        diag->component_version = LVMPS_UPDATE_COMPONENT_VERSION;
        diag->detail = detail;
    }
    return err;
}

void upd_diag_ok(lv_diag *diag, const char *detail)
{
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->component = LVMPS_UPDATE_COMPONENT;
        diag->component_version = LVMPS_UPDATE_COMPONENT_VERSION;
        diag->detail = detail;
    }
}

lv_reason upd_reason_for_err(lv_err err)
{
    switch (err) {
    case LV_OK: return LV_REASON_NONE;
    case LV_E_STALE_HANDLE: return LV_REASON_HANDLE_STALE;
    case LV_E_TYPE_MISMATCH: return LV_REASON_TYPE_MISMATCH;
    case LV_E_OWNER_MISMATCH: return LV_REASON_OWNER_MISMATCH;
    case LV_E_OUT_OF_SCOPE: return LV_REASON_OUT_OF_SCOPE;
    case LV_E_UNJUDGED: return LV_REASON_UNDECIDABLE;
    case LV_E_CONSTRAINT_CHANGED: return LV_REASON_CONSTRAINT_CHANGED;
    case LV_E_LEASE_EXPIRED: return LV_REASON_LEASE_EXPIRED;
    case LV_E_NOT_READY: return LV_REASON_NOT_READY;
    case LV_E_POOL_FULL: return LV_REASON_CAPACITY;
    case LV_E_ARENA_FULL: return LV_REASON_CAPACITY;
    case LV_E_DEPTH_EXCEEDED: return LV_REASON_DEPTH_EXCEEDED;
    case LV_E_INTERNAL:
    default: return LV_REASON_INTERNAL;
    }
}

char *upd_strdup(const char *s)
{
    size_t n;
    char *d;
    if (s == NULL) {
        return NULL;
    }
    n = strlen(s);
    d = (char *)malloc(n + 1u);
    if (d == NULL) {
        return NULL;
    }
    memcpy(d, s, n + 1u);
    return d;
}

char *upd_strndup(const char *s, size_t n)
{
    char *d;
    if (s == NULL) {
        return NULL;
    }
    d = (char *)malloc(n + 1u);
    if (d == NULL) {
        return NULL;
    }
    memcpy(d, s, n);
    d[n] = 0;
    return d;
}

char *upd_ownf(const char *fmt, ...)
{
    va_list ap;
    va_list ap2;
    int need;
    char *buf;
    if (fmt == NULL) {
        return NULL;
    }
    va_start(ap, fmt);
    va_copy(ap2, ap);
    need = vsnprintf(NULL, 0u, fmt, ap);
    va_end(ap);
    if (need < 0) {
        va_end(ap2);
        return NULL;
    }
    buf = (char *)malloc((size_t)need + 1u);
    if (buf == NULL) {
        va_end(ap2);
        return NULL;
    }
    (void)vsnprintf(buf, (size_t)need + 1u, fmt, ap2);
    va_end(ap2);
    return buf;
}

int upd_str_nonempty(const char *s)
{
    return s != NULL && s[0] != 0;
}

int upd_str_bounded(const char *s, size_t max)
{
    size_t n;
    if (s == NULL) {
        return 1;
    }
    n = strlen(s);
    return n <= max;
}

int upd_evidence_shape_ok(const lv_evidence *e)
{
    if (e == NULL) {
        return 0;
    }
    if (e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    return 1;
}

int upd_evidence_present(const lv_evidence *e)
{
    if (!upd_evidence_shape_ok(e)) {
        return 0;
    }
    return e->kind != (uint32_t)LV_EVIDENCE_NONE || e->len > 0u ||
           e->digest != 0u;
}

lv_err upd_evidence_copy(const lv_evidence *src, lv_evidence *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_OK;
    }
    *dst = *src;
    dst->data = NULL;
    if (src->len > 0u) {
        uint8_t *d;
        if (src->data == NULL) {
            return LV_E_INTERNAL;
        }
        d = (uint8_t *)malloc(src->len);
        if (d == NULL) {
            return LV_E_ARENA_FULL;
        }
        memcpy(d, src->data, src->len);
        dst->data = d;
    }
    return LV_OK;
}

void upd_evidence_free(lv_evidence *e)
{
    if (e == NULL) {
        return;
    }
    free((void *)e->data);
    memset(e, 0, sizeof(*e));
}

lv_err upd_rule_ref_copy(const lv_update_rule_ref *src, lv_update_rule_ref *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    *dst = *src;
    dst->image_commit = upd_strdup(src->image_commit);
    dst->rules_ref = upd_strdup(src->rules_ref);
    if ((src->image_commit != NULL && dst->image_commit == NULL) ||
        (src->rules_ref != NULL && dst->rules_ref == NULL)) {
        upd_rule_ref_free(dst);
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

void upd_rule_ref_free(lv_update_rule_ref *r)
{
    if (r == NULL) {
        return;
    }
    free((void *)r->image_commit);
    free((void *)r->rules_ref);
    memset(r, 0, sizeof(*r));
}

lv_err upd_contract_copy(const lv_update_a2_contract *src,
                         lv_update_a2_contract *dst)
{
    uint32_t i;
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    *dst = *src;
    dst->items = NULL;
    if (src->item_count > 0u && src->items != NULL) {
        lv_update_a2_item *items = (lv_update_a2_item *)calloc(
            src->item_count, sizeof(*items));
        if (items == NULL) {
            return LV_E_ARENA_FULL;
        }
        dst->items = items;
        for (i = 0u; i < src->item_count; ++i) {
            items[i] = src->items[i];
            items[i].item_id = upd_strdup(src->items[i].item_id);
            items[i].expectation = upd_strdup(src->items[i].expectation);
            items[i].expected_ref = upd_strdup(src->items[i].expected_ref);
            if (upd_evidence_copy(&src->items[i].rule_evidence,
                                  &items[i].rule_evidence) != LV_OK) {
                dst->item_count = i + 1u;
                upd_contract_free(dst);
                return LV_E_ARENA_FULL;
            }
            if ((src->items[i].item_id != NULL && items[i].item_id == NULL) ||
                (src->items[i].expectation != NULL &&
                 items[i].expectation == NULL) ||
                (src->items[i].expected_ref != NULL &&
                 items[i].expected_ref == NULL)) {
                dst->item_count = i + 1u;
                upd_contract_free(dst);
                return LV_E_ARENA_FULL;
            }
        }
    }
    if (upd_evidence_copy(&src->evidence, &dst->evidence) != LV_OK) {
        upd_contract_free(dst);
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

void upd_contract_free(lv_update_a2_contract *c)
{
    uint32_t i;
    if (c == NULL) {
        return;
    }
    if (c->items != NULL) {
        for (i = 0u; i < c->item_count; ++i) {
            free((void *)c->items[i].item_id);
            free((void *)c->items[i].expectation);
            free((void *)c->items[i].expected_ref);
            upd_evidence_free((lv_evidence *)&c->items[i].rule_evidence);
        }
        free((void *)c->items);
    }
    upd_evidence_free(&c->evidence);
    memset(c, 0, sizeof(*c));
}

lv_err upd_anchor_copy(const lv_trust_anchor *src, lv_trust_anchor *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    *dst = *src;
    dst->anchor_id = upd_strdup(src->anchor_id);
    dst->operator_id = upd_strdup(src->operator_id);
    dst->key_ref = upd_strdup(src->key_ref);
    dst->policy_ref = upd_strdup(src->policy_ref);
    dst->scope = upd_strdup(src->scope);
    if (upd_evidence_copy(&src->evidence, &dst->evidence) != LV_OK) {
        upd_anchor_free(dst);
        return LV_E_ARENA_FULL;
    }
    if ((src->anchor_id != NULL && dst->anchor_id == NULL) ||
        (src->operator_id != NULL && dst->operator_id == NULL) ||
        (src->key_ref != NULL && dst->key_ref == NULL) ||
        (src->policy_ref != NULL && dst->policy_ref == NULL) ||
        (src->scope != NULL && dst->scope == NULL)) {
        upd_anchor_free(dst);
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

void upd_anchor_free(lv_trust_anchor *a)
{
    if (a == NULL) {
        return;
    }
    free((void *)a->anchor_id);
    free((void *)a->operator_id);
    free((void *)a->key_ref);
    free((void *)a->policy_ref);
    free((void *)a->scope);
    upd_evidence_free(&a->evidence);
    memset(a, 0, sizeof(*a));
}

lv_err upd_binding_copy(const lv_binding_record *src, lv_binding_record *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    *dst = *src;
    if (src->kind == (uint32_t)LV_BINDING_KIND_AUTH_BINDING) {
        lv_evidence ev;
        memset(&ev, 0, sizeof(ev));
        if (upd_evidence_copy(&src->u.auth.authority_proof, &ev) != LV_OK) {
            return LV_E_ARENA_FULL;
        }
        dst->u.auth.authority_proof = ev;
    }
    return LV_OK;
}

void upd_binding_free(lv_binding_record *b)
{
    if (b == NULL) {
        return;
    }
    if (b->kind == (uint32_t)LV_BINDING_KIND_AUTH_BINDING) {
        upd_evidence_free(&b->u.auth.authority_proof);
    }
    memset(b, 0, sizeof(*b));
}

lv_err upd_image_copy(const lv_program_image *src, lv_program_image *dst)
{
    uint32_t i;
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    *dst = *src;
    dst->repo = upd_strdup(src->repo);
    dst->commit = upd_strdup(src->commit);
    dst->manifest_root = upd_strdup(src->manifest_root);
    dst->compat_manifest = upd_strdup(src->compat_manifest);
    dst->signature_ref = upd_strdup(src->signature_ref);
    dst->artifacts = NULL;
    if (src->artifact_count > 0u && src->artifacts != NULL) {
        lv_artifact *arts = (lv_artifact *)calloc(src->artifact_count,
                                                  sizeof(*arts));
        if (arts == NULL) {
            upd_image_free(dst);
            return LV_E_ARENA_FULL;
        }
        dst->artifacts = arts;
        for (i = 0u; i < src->artifact_count; ++i) {
            arts[i] = src->artifacts[i];
            arts[i].name = upd_strdup(src->artifacts[i].name);
            if (src->artifacts[i].name != NULL && arts[i].name == NULL) {
                upd_image_free(dst);
                return LV_E_ARENA_FULL;
            }
        }
    }
    if ((src->repo != NULL && dst->repo == NULL) ||
        (src->commit != NULL && dst->commit == NULL) ||
        (src->manifest_root != NULL && dst->manifest_root == NULL) ||
        (src->compat_manifest != NULL && dst->compat_manifest == NULL) ||
        (src->signature_ref != NULL && dst->signature_ref == NULL)) {
        upd_image_free(dst);
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

void upd_image_free(lv_program_image *im)
{
    uint32_t i;
    if (im == NULL) {
        return;
    }
    free((void *)im->repo);
    free((void *)im->commit);
    free((void *)im->manifest_root);
    free((void *)im->compat_manifest);
    free((void *)im->signature_ref);
    if (im->artifacts != NULL) {
        for (i = 0u; i < im->artifact_count; ++i) {
            free((void *)im->artifacts[i].name);
        }
        free((void *)im->artifacts);
    }
    memset(im, 0, sizeof(*im));
}

lv_err upd_plan_copy(const lv_initial_plan *src, lv_initial_plan *dst)
{
    uint32_t i;
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    *dst = *src;
    dst->entries = NULL;
    if (src->entry_count > 0u && src->entries != NULL) {
        lv_initial_material_entry *es = (lv_initial_material_entry *)calloc(
            src->entry_count, sizeof(*es));
        if (es == NULL) {
            return LV_E_ARENA_FULL;
        }
        dst->entries = es;
        for (i = 0u; i < src->entry_count; ++i) {
            es[i] = src->entries[i];
            es[i].artifact = upd_strdup(src->entries[i].artifact);
            es[i].path = upd_strdup(src->entries[i].path);
            if ((src->entries[i].artifact != NULL && es[i].artifact == NULL) ||
                (src->entries[i].path != NULL && es[i].path == NULL)) {
                upd_plan_free(dst);
                return LV_E_ARENA_FULL;
            }
        }
    }
    return LV_OK;
}

void upd_plan_free(lv_initial_plan *p)
{
    uint32_t i;
    if (p == NULL) {
        return;
    }
    if (p->entries != NULL) {
        for (i = 0u; i < p->entry_count; ++i) {
            free((void *)p->entries[i].artifact);
            free((void *)p->entries[i].path);
        }
        free((void *)p->entries);
    }
    memset(p, 0, sizeof(*p));
}

lv_err upd_deployment_copy(const lv_deployment_record *src,
                           lv_deployment_record *dst)
{
    uint32_t i;
    memset(dst, 0, sizeof(*dst));
    if (src == NULL) {
        return LV_E_INTERNAL;
    }
    *dst = *src;
    dst->deployment_id = upd_strdup(src->deployment_id);
    dst->operator_id = upd_strdup(src->operator_id);
    dst->trust_anchor_ref = upd_strdup(src->trust_anchor_ref);
    dst->image_commit = upd_strdup(src->image_commit);
    dst->image_manifest_root = upd_strdup(src->image_manifest_root);
    dst->signature_ref = upd_strdup(src->signature_ref);
    dst->bridge_ref = upd_strdup(src->bridge_ref);
    dst->failure_conditions = upd_strdup(src->failure_conditions);
    dst->verification_responsibility =
        upd_strdup(src->verification_responsibility);
    dst->artifacts = NULL;
    dst->os_permissions = NULL;
    dst->resource_entries = NULL;
    dst->external_deps = NULL;
    if ((src->deployment_id != NULL && dst->deployment_id == NULL) ||
        (src->operator_id != NULL && dst->operator_id == NULL) ||
        (src->trust_anchor_ref != NULL && dst->trust_anchor_ref == NULL) ||
        (src->image_commit != NULL && dst->image_commit == NULL) ||
        (src->image_manifest_root != NULL && dst->image_manifest_root == NULL) ||
        (src->signature_ref != NULL && dst->signature_ref == NULL) ||
        (src->bridge_ref != NULL && dst->bridge_ref == NULL) ||
        (src->failure_conditions != NULL && dst->failure_conditions == NULL) ||
        (src->verification_responsibility != NULL &&
         dst->verification_responsibility == NULL)) {
        upd_deployment_free(dst);
        return LV_E_ARENA_FULL;
    }
    if (src->artifact_count > 0u && src->artifacts != NULL) {
        lv_artifact *arts = (lv_artifact *)calloc(src->artifact_count,
                                                  sizeof(*arts));
        if (arts == NULL) {
            upd_deployment_free(dst);
            return LV_E_ARENA_FULL;
        }
        dst->artifacts = arts;
        for (i = 0u; i < src->artifact_count; ++i) {
            arts[i] = src->artifacts[i];
            arts[i].name = upd_strdup(src->artifacts[i].name);
            if (src->artifacts[i].name != NULL && arts[i].name == NULL) {
                upd_deployment_free(dst);
                return LV_E_ARENA_FULL;
            }
        }
    }
    if (src->os_permissions != NULL) {
        lv_os_permission_profile *op =
            (lv_os_permission_profile *)calloc(1u, sizeof(*op));
        if (op == NULL) {
            upd_deployment_free(dst);
            return LV_E_ARENA_FULL;
        }
        *op = *src->os_permissions;
        op->seccomp_profile_ref =
            upd_strdup(src->os_permissions->seccomp_profile_ref);
        op->read_only_paths = upd_strdup(src->os_permissions->read_only_paths);
        memset(&op->evidence, 0, sizeof(op->evidence));
        dst->os_permissions = op;
        if (upd_evidence_copy(&src->os_permissions->evidence,
                              &op->evidence) != LV_OK) {
            upd_deployment_free(dst);
            return LV_E_ARENA_FULL;
        }
    }
    if (src->resource_entry_count > 0u && src->resource_entries != NULL) {
        lv_resource_entry_decl *res = (lv_resource_entry_decl *)calloc(
            src->resource_entry_count, sizeof(*res));
        if (res == NULL) {
            upd_deployment_free(dst);
            return LV_E_ARENA_FULL;
        }
        dst->resource_entries = res;
        for (i = 0u; i < src->resource_entry_count; ++i) {
            res[i] = src->resource_entries[i];
            res[i].entry_ref = upd_strdup(src->resource_entries[i].entry_ref);
            memset(&res[i].evidence, 0, sizeof(res[i].evidence));
            if ((src->resource_entries[i].entry_ref != NULL &&
                 res[i].entry_ref == NULL) ||
                upd_evidence_copy(&src->resource_entries[i].evidence,
                                  &res[i].evidence) != LV_OK) {
                upd_deployment_free(dst);
                return LV_E_ARENA_FULL;
            }
        }
    }
    if (src->external_dep_count > 0u && src->external_deps != NULL) {
        lv_external_dependency_decl *deps = (lv_external_dependency_decl *)calloc(
            src->external_dep_count, sizeof(*deps));
        if (deps == NULL) {
            upd_deployment_free(dst);
            return LV_E_ARENA_FULL;
        }
        dst->external_deps = deps;
        for (i = 0u; i < src->external_dep_count; ++i) {
            deps[i] = src->external_deps[i];
            deps[i].identity = upd_strdup(src->external_deps[i].identity);
            deps[i].version = upd_strdup(src->external_deps[i].version);
            deps[i].contract_ref = upd_strdup(src->external_deps[i].contract_ref);
            deps[i].evidence_ref = upd_strdup(src->external_deps[i].evidence_ref);
            if ((src->external_deps[i].identity != NULL &&
                 deps[i].identity == NULL) ||
                (src->external_deps[i].version != NULL &&
                 deps[i].version == NULL) ||
                (src->external_deps[i].contract_ref != NULL &&
                 deps[i].contract_ref == NULL) ||
                (src->external_deps[i].evidence_ref != NULL &&
                 deps[i].evidence_ref == NULL)) {
                upd_deployment_free(dst);
                return LV_E_ARENA_FULL;
            }
        }
    }
    memset(&dst->verification_evidence, 0, sizeof(dst->verification_evidence));
    memset(&dst->evidence, 0, sizeof(dst->evidence));
    if (upd_evidence_copy(&src->verification_evidence,
                          &dst->verification_evidence) != LV_OK ||
        upd_evidence_copy(&src->evidence, &dst->evidence) != LV_OK) {
        upd_deployment_free(dst);
        return LV_E_ARENA_FULL;
    }
    return LV_OK;
}

void upd_deployment_free(lv_deployment_record *d)
{
    uint32_t i;
    if (d == NULL) {
        return;
    }
    free((void *)d->deployment_id);
    free((void *)d->operator_id);
    free((void *)d->trust_anchor_ref);
    free((void *)d->image_commit);
    free((void *)d->image_manifest_root);
    free((void *)d->signature_ref);
    free((void *)d->bridge_ref);
    free((void *)d->failure_conditions);
    free((void *)d->verification_responsibility);
    if (d->artifacts != NULL) {
        for (i = 0u; i < d->artifact_count; ++i) {
            free((void *)d->artifacts[i].name);
        }
        free((void *)d->artifacts);
    }
    if (d->os_permissions != NULL) {
        free((void *)d->os_permissions->seccomp_profile_ref);
        free((void *)d->os_permissions->read_only_paths);
        upd_evidence_free((lv_evidence *)&d->os_permissions->evidence);
        free((void *)d->os_permissions);
    }
    if (d->resource_entries != NULL) {
        for (i = 0u; i < d->resource_entry_count; ++i) {
            free((void *)d->resource_entries[i].entry_ref);
            upd_evidence_free((lv_evidence *)&d->resource_entries[i].evidence);
        }
        free((void *)d->resource_entries);
    }
    if (d->external_deps != NULL) {
        for (i = 0u; i < d->external_dep_count; ++i) {
            free((void *)d->external_deps[i].identity);
            free((void *)d->external_deps[i].version);
            free((void *)d->external_deps[i].contract_ref);
            free((void *)d->external_deps[i].evidence_ref);
        }
        free((void *)d->external_deps);
    }
    upd_evidence_free(&d->verification_evidence);
    upd_evidence_free(&d->evidence);
    memset(d, 0, sizeof(*d));
}

void upd_attempt_sync_pub(upd_attempt *a)
{
    a->pub.old_image_commit = a->s_old_image_commit;
    a->pub.new_image_commit = a->s_new_image_commit;
    a->pub.candidate_staging_path = a->s_staging_path;
    a->pub.deployment_id = a->s_deployment_id;
    a->pub.commit_ref = a->s_commit_ref;
    a->pub.detail = a->s_detail;
}

void upd_gen_sync_pub(upd_gen *g)
{
    g->pub.image_commit = g->s_image_commit;
    g->pub.commit_ref = g->s_commit_ref;
    g->pub.rules = g->rules;
    g->pub.evidence = g->evidence;
}

void upd_attempt_free(upd_attempt *a)
{
    uint32_t i;
    if (a == NULL) {
        return;
    }
    upd_rule_ref_free(&a->new_rules);
    upd_rule_ref_free(&a->old_rules);
    free(a->s_old_image_commit);
    free(a->s_new_image_commit);
    free(a->s_staging_path);
    free(a->s_deployment_id);
    free(a->s_commit_ref);
    free(a->s_detail);
    free(a->s_old_rules_ref);
    free(a->s_new_rules_ref);
    free(a->s_environment);
    free(a->s_withdraw_reason);
    if (a->items != NULL) {
        for (i = 0u; i < a->item_count; ++i) {
            free(a->items[i].name);
            free(a->items[i].ref);
            free(a->items[i].detail);
            free(a->items[i].ev_data);
        }
        free(a->items);
    }
    if (a->has_candidate) {
        upd_image_free(&a->cand_image);
        upd_plan_free(&a->cand_plan);
        upd_deployment_free(&a->cand_deployment);
    }
    memset(a, 0, sizeof(*a));
}

void upd_gen_free(upd_gen *g)
{
    if (g == NULL) {
        return;
    }
    upd_rule_ref_free(&g->rules);
    free(g->s_image_commit);
    free(g->s_commit_ref);
    free(g->ev_data);
    memset(g, 0, sizeof(*g));
}

void upd_gen_move(upd_gen *dst, upd_gen *src)
{
    *dst = *src;
    memset(src, 0, sizeof(*src));
}

lv_err upd_gen_clone(const upd_gen *src, upd_gen *dst)
{
    memset(dst, 0, sizeof(*dst));
    dst->pub = src->pub;
    dst->persisted_rev = src->persisted_rev;
    if (upd_rule_ref_copy(&src->rules, &dst->rules) != LV_OK) {
        upd_gen_free(dst);
        return LV_E_ARENA_FULL;
    }
    dst->s_image_commit = upd_strdup(src->s_image_commit);
    dst->s_commit_ref = upd_strdup(src->s_commit_ref);
    if ((src->s_image_commit != NULL && dst->s_image_commit == NULL) ||
        (src->s_commit_ref != NULL && dst->s_commit_ref == NULL)) {
        upd_gen_free(dst);
        return LV_E_ARENA_FULL;
    }
    if (src->ev_len > 0u) {
        dst->ev_data = (uint8_t *)malloc(src->ev_len);
        if (dst->ev_data == NULL) {
            upd_gen_free(dst);
            return LV_E_ARENA_FULL;
        }
        memcpy(dst->ev_data, src->ev_data, src->ev_len);
        dst->ev_len = src->ev_len;
    }
    dst->evidence = src->evidence;
    dst->evidence.data = dst->ev_data;
    upd_gen_sync_pub(dst);
    return LV_OK;
}

lv_err upd_attempt_clone_snapshot(const upd_attempt *src, upd_attempt *dst)
{
    uint32_t i;
    memset(dst, 0, sizeof(*dst));
    dst->pub = src->pub;
    dst->old_rules_content_hash = src->old_rules_content_hash;
    dst->artifact_set_digest = src->artifact_set_digest;
    dst->candidate_flags = src->candidate_flags;
    dst->persisted_rev = src->persisted_rev;
    if (upd_rule_ref_copy(&src->new_rules, &dst->new_rules) != LV_OK ||
        upd_rule_ref_copy(&src->old_rules, &dst->old_rules) != LV_OK) {
        upd_attempt_free(dst);
        return LV_E_ARENA_FULL;
    }
    dst->s_old_image_commit = upd_strdup(src->s_old_image_commit);
    dst->s_new_image_commit = upd_strdup(src->s_new_image_commit);
    dst->s_staging_path = upd_strdup(src->s_staging_path);
    dst->s_deployment_id = upd_strdup(src->s_deployment_id);
    dst->s_commit_ref = upd_strdup(src->s_commit_ref);
    dst->s_detail = upd_strdup(src->s_detail);
    dst->s_old_rules_ref = upd_strdup(src->s_old_rules_ref);
    dst->s_new_rules_ref = upd_strdup(src->s_new_rules_ref);
    dst->s_environment = upd_strdup(src->s_environment);
    dst->s_withdraw_reason = upd_strdup(src->s_withdraw_reason);
    if (src->item_count > 0u) {
        dst->items = (upd_evidence_item *)calloc(src->item_count,
                                                 sizeof(*dst->items));
        if (dst->items == NULL) {
            upd_attempt_free(dst);
            return LV_E_ARENA_FULL;
        }
        dst->item_cap = src->item_count;
        for (i = 0u; i < src->item_count; ++i) {
            dst->items[i] = src->items[i];
            dst->items[i].name = upd_strdup(src->items[i].name);
            dst->items[i].ref = upd_strdup(src->items[i].ref);
            dst->items[i].detail = upd_strdup(src->items[i].detail);
            dst->items[i].ev_data = NULL;
            dst->items[i].evidence.data = NULL;
            if (src->items[i].ev_len > 0u) {
                dst->items[i].ev_data = (uint8_t *)malloc(src->items[i].ev_len);
                if (dst->items[i].ev_data == NULL) {
                    dst->item_count = i + 1u;
                    upd_attempt_free(dst);
                    return LV_E_ARENA_FULL;
                }
                memcpy(dst->items[i].ev_data, src->items[i].ev_data,
                       src->items[i].ev_len);
                dst->items[i].evidence.data = dst->items[i].ev_data;
            }
            dst->item_count = i + 1u;
        }
    }
    upd_attempt_sync_pub(dst);
    return LV_OK;
}

void upd_state_view_free(upd_state_view *v)
{
    uint32_t i;
    if (v == NULL) {
        return;
    }
    if (v->gens != NULL) {
        for (i = 0u; i < v->count; ++i) {
            upd_gen_free(&v->gens[i]);
        }
        free(v->gens);
    }
    free(v->tip_commit);
    memset(v, 0, sizeof(*v));
}

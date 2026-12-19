/* lv-MPS v1.11 implementation: trust anchors, deployment records and
 * trust/isolation admission (M6c, include/lvmps/kernel/trust.h).
 *
 * Layer: host supply. These functions validate declarations and derive an
 * ADMIT/REFUSE decision from the operator-supplied trust anchor and the
 * host-reported actual isolation. They never resolve keys, never verify a
 * signature, never infer trust from mode/language/origin/signature and never
 * treat trust_anchor/signature presence as trust. The decision fields
 * lower_layer_signature_verified / trust_inferred_* are always 0.
 *
 * ASCII-only. C17.
 */
#include <lvmps/kernel/trust.h>

#include <lvmps/kernel/image.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#define TR_COMPONENT "lvmps.kernel.trust"
#define TR_COMPONENT_VERSION 1u

static lv_err tr_fail(lv_diag *diag, lv_err status, lv_reason reason,
                      const char *detail)
{
    if (diag != NULL) {
        diag->status = status;
        diag->reason = reason;
        diag->budget_kind = 0u;
        diag->flags = 0u;
        diag->component_version = TR_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = TR_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    return status;
}

static lv_err tr_args(lv_diag *diag)
{
    return tr_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_DEPLOY_DETAIL_ARGS);
}

static bool tr_str_nz(const char *s, size_t max)
{
    size_t n;
    if (s == NULL || s[0] == '\0') {
        return false;
    }
    n = strnlen(s, max + 1u);
    return n <= max;
}

static bool tr_digest_shape(const lv_digest *d)
{
    uint32_t i;
    if (d->algorithm != (uint32_t)LVMPS_DIGEST_SHA256) {
        return false;
    }
    for (i = 0u; i < LVMPS_DIGEST_BYTES; ++i) {
        if (d->bytes[i] != 0u) {
            return true;
        }
    }
    return false;
}

static bool tr_digest_equal(const lv_digest *a, const lv_digest *b)
{
    return a->algorithm == b->algorithm && a->reserved == 0u &&
           b->reserved == 0u &&
           memcmp(a->bytes, b->bytes, LVMPS_DIGEST_BYTES) == 0;
}

static bool tr_evidence_nonempty(const lv_evidence *e)
{
    return e->len > 0u && e->data != NULL;
}

lv_err lvmps_trust_anchor_validate(const lv_trust_anchor *anchor, lv_diag *diag)
{
    int64_t now;
    if (anchor == NULL || anchor->struct_size != (uint32_t)sizeof(*anchor)) {
        return tr_args(diag);
    }
    if ((anchor->flags & (uint32_t)LV_TRUST_ANCHOR_FLAG_RESERVED_MASK) != 0u ||
        anchor->reserved != 0u || anchor->reserved2 != 0u) {
        return tr_args(diag);
    }
    if (anchor->kind < (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY ||
        anchor->kind > (uint32_t)LV_TRUST_ANCHOR_OTHER) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_ANCHOR);
    }
    if (!tr_str_nz(anchor->anchor_id, LVMPS_TRUST_ANCHOR_ID_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_ANCHOR);
    }
    if (!tr_str_nz(anchor->operator_id, LVMPS_TRUST_ANCHOR_ID_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_OPERATOR);
    }
    if (anchor->has_fingerprint != 0u && anchor->has_fingerprint != 1u) {
        return tr_args(diag);
    }
    if (anchor->has_fingerprint != 0u && !tr_digest_shape(&anchor->fingerprint)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_ANCHOR);
    }
    now = (int64_t)time(NULL);
    if (anchor->expires_at.seconds != 0) {
        if ((anchor->declared_at.seconds != 0 &&
             anchor->expires_at.seconds < anchor->declared_at.seconds) ||
            now >= anchor->expires_at.seconds) {
            return tr_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_AUTH_MISSING,
                           LVMPS_DEPLOY_DETAIL_ANCHOR_EXPIRED);
        }
    }
    return LV_OK;
}

static lv_err tr_os_profile_check(const lv_os_permission_profile *p, lv_diag *diag)
{
    if (p == NULL) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS);
    }
    if (p->struct_size != (uint32_t)sizeof(*p)) {
        return tr_args(diag);
    }
    if ((p->flags & (uint32_t)LV_OS_PERM_FLAG_RESERVED_MASK) != 0u ||
        (p->namespace_mask & ~(uint32_t)LV_OS_NAMESPACE_MASK) != 0u ||
        p->reserved != 0u) {
        return tr_args(diag);
    }
    if (p->uid < 0 || p->gid < 0) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS);
    }
    if ((p->flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u &&
        !tr_str_nz(p->seccomp_profile_ref, LVMPS_TRUST_REF_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS);
    }
    return LV_OK;
}

static lv_err tr_resource_check(const lv_deployment_record *r, lv_diag *diag)
{
    uint32_t i;
    if (r->resource_entry_count > LVMPS_DEPLOYMENT_MAX_RESOURCE_ENTRIES) {
        return tr_args(diag);
    }
    if (r->trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED &&
        r->resource_entry_count == 0u) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_RESOURCE_ENTRY);
    }
    if (r->resource_entry_count > 0u && r->resource_entries == NULL) {
        return tr_args(diag);
    }
    for (i = 0u; i < r->resource_entry_count; ++i) {
        const lv_resource_entry_decl *e = &r->resource_entries[i];
        if (e->struct_size != (uint32_t)sizeof(*e) ||
            (e->flags & (uint32_t)LV_RESOURCE_ENTRY_FLAG_RESERVED_MASK) != 0u ||
            e->reserved != 0u || e->reserved2 != 0u) {
            return tr_args(diag);
        }
        if (e->kind < (uint32_t)LV_RESOURCE_ENTRY_CGROUP_CPU ||
            e->kind > (uint32_t)LV_RESOURCE_ENTRY_OTHER ||
            !tr_str_nz(e->entry_ref, LVMPS_TRUST_REF_MAX)) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_RESOURCE_ENTRY);
        }
    }
    return LV_OK;
}

static lv_err tr_external_deps_check(const lv_deployment_record *r, lv_diag *diag)
{
    uint32_t i;
    if (r->external_dep_count > LVMPS_DEPLOYMENT_MAX_EXTERNAL_DEPS) {
        return tr_args(diag);
    }
    if (r->external_dep_count > 0u && r->external_deps == NULL) {
        return tr_args(diag);
    }
    for (i = 0u; i < r->external_dep_count; ++i) {
        const lv_external_dependency_decl *d = &r->external_deps[i];
        if (d->struct_size != (uint32_t)sizeof(*d) || d->flags != 0u) {
            return tr_args(diag);
        }
        if (d->kind < (uint32_t)LV_EXTERNAL_DEP_LINUX_ISOLATION ||
            d->kind > (uint32_t)LV_EXTERNAL_DEP_OTHER ||
            d->status < (uint32_t)LV_EXTERNAL_DEP_ASSUMED ||
            d->status > (uint32_t)LV_EXTERNAL_DEP_VIOLATED ||
            !tr_str_nz(d->identity, LVMPS_TRUST_REF_MAX)) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_EXTERNAL_DEP);
        }
        if ((d->kind == (uint32_t)LV_EXTERNAL_DEP_LANGUAGE_RUNTIME ||
             d->kind == (uint32_t)LV_EXTERNAL_DEP_CIC_KERNEL ||
             d->kind == (uint32_t)LV_EXTERNAL_DEP_GIT) &&
            !tr_str_nz(d->version, LVMPS_TRUST_REF_MAX)) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_EXTERNAL_DEP);
        }
    }
    return LV_OK;
}

lv_err lvmps_deployment_validate(const lv_deployment_record *record, lv_diag *diag)
{
    uint32_t i;
    bool rel_signed;
    bool dev_unsigned;
    lv_err err;
    if (record == NULL || record->struct_size != (uint32_t)sizeof(*record)) {
        return tr_args(diag);
    }
    if ((record->flags & (uint32_t)LV_DEPLOY_FLAG_RESERVED_MASK) != 0u ||
        record->reserved != 0u || record->reserved2 != 0u ||
        record->reserved3 != 0u) {
        return tr_args(diag);
    }
    if (!tr_str_nz(record->deployment_id, LVMPS_DEPLOYMENT_ID_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       "deploy.deployment_id");
    }
    if (!tr_str_nz(record->operator_id, LVMPS_TRUST_ANCHOR_ID_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_OPERATOR);
    }
    if (!tr_str_nz(record->trust_anchor_ref, LVMPS_TRUST_ANCHOR_ID_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_ANCHOR);
    }
    if (record->has_trust_anchor_fingerprint != 0u &&
        record->has_trust_anchor_fingerprint != 1u) {
        return tr_args(diag);
    }
    if (record->mode_axis != (uint32_t)LV_MODE_RESTRICTED &&
        record->mode_axis != (uint32_t)LV_MODE_UNRESTRICTED) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_MODE_AXIS);
    }
    if (record->trust_class != (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST &&
        record->trust_class != (uint32_t)LV_TRUST_CLASS_UNTRUSTED) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_TRUST_CLASS);
    }
    if (record->isolation_form < (uint32_t)LV_ISOLATION_SAME_PROCESS ||
        record->isolation_form > (uint32_t)LV_ISOLATION_ISOLATED_PROCESS) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_ISOLATION_FORM);
    }
    if (record->language < (uint32_t)LV_COMPONENT_LANG_C ||
        record->language > (uint32_t)LV_COMPONENT_LANG_OTHER) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_LANGUAGE);
    }
    if (record->signature_policy > (uint32_t)LV_SIGNATURE_POLICY_USER_POLICY) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_SIGNATURE_RESPONSIBILITY);
    }
    if (record->failure_policy != (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD &&
        record->failure_policy != (uint32_t)LV_DEPLOY_FAILURE_ALLOW_TRUSTED_DECLARED) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_FAILURE_POLICY);
    }
    if (!tr_str_nz(record->image_commit, 128u)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_IMAGE);
    }
    if (record->artifact_count == 0u ||
        record->artifact_count > LVMPS_DEPLOYMENT_MAX_ARTIFACTS ||
        record->artifacts == NULL) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_ARTIFACTS);
    }
    for (i = 0u; i < record->artifact_count; ++i) {
        if (!tr_str_nz(record->artifacts[i].name, 256u) ||
            !tr_digest_shape(&record->artifacts[i].digest)) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_ARTIFACTS);
        }
    }
    if (!tr_str_nz(record->failure_conditions, LVMPS_TRUST_TEXT_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_FAILURE_POLICY);
    }
    if (!tr_str_nz(record->verification_responsibility, LVMPS_TRUST_TEXT_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_SIGNATURE_RESPONSIBILITY);
    }
    if (!tr_evidence_nonempty(&record->evidence)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_EVIDENCE);
    }
    dev_unsigned = (record->flags & (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED) != 0u;
    rel_signed = (record->flags & (uint32_t)LV_DEPLOY_FLAG_RELEASE_SIGNED) != 0u;
    if (dev_unsigned && rel_signed) {
        return tr_args(diag);
    }
    if (rel_signed) {
        if (!tr_str_nz(record->image_manifest_root, LVMPS_TRUST_REF_MAX)) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_IMAGE);
        }
        if (!tr_str_nz(record->signature_ref, LVMPS_TRUST_REF_MAX)) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_SIGNATURE_REF);
        }
        if (record->signature_policy == (uint32_t)LV_SIGNATURE_POLICY_NONE) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_SIGNATURE_RESPONSIBILITY);
        }
    } else {
        if (record->signature_policy != (uint32_t)LV_SIGNATURE_POLICY_NONE) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_SIGNATURE_RESPONSIBILITY);
        }
        if (tr_str_nz(record->signature_ref, LVMPS_TRUST_REF_MAX) ||
            tr_str_nz(record->image_manifest_root, LVMPS_TRUST_REF_MAX)) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_SIGNATURE_REF);
        }
    }
    if (record->language != (uint32_t)LV_COMPONENT_LANG_C &&
        !tr_str_nz(record->bridge_ref, LVMPS_DEPLOYMENT_BRIDGE_MAX)) {
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       LVMPS_DEPLOY_DETAIL_BRIDGE);
    }
    if (record->isolation_form == (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS ||
        record->isolation_form == (uint32_t)LV_ISOLATION_ISOLATED_PROCESS) {
        if (record->os_permissions == NULL) {
            return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                           LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS);
        }
    }
    if (record->os_permissions != NULL) {
        err = tr_os_profile_check(record->os_permissions, diag);
        if (err != LV_OK) {
            return err;
        }
    }
    err = tr_resource_check(record, diag);
    if (err != LV_OK) {
        return err;
    }
    err = tr_external_deps_check(record, diag);
    if (err != LV_OK) {
        return err;
    }
    return LV_OK;
}

lv_err lvmps_deployment_requirements(const lv_deployment_record *record,
                                     lv_deployment_requirements *out,
                                     lv_diag *diag)
{
    lv_err err;
    uint32_t required;
    if (out == NULL || out->struct_size != (uint32_t)sizeof(*out)) {
        return tr_args(diag);
    }
    err = lvmps_deployment_validate(record, diag);
    if (err != LV_OK) {
        if (err == LV_E_INTERNAL) {
            return err;
        }
        return tr_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                       diag != NULL && diag->detail != NULL ? diag->detail
                                                           : LVMPS_DEPLOY_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->trust_class = record->trust_class;
    required = 0u;
    if (record->trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED) {
        out->min_isolation_form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
        required |= (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                               LV_OS_PERM_FLAG_DROP_CAPS);
        out->required_resource_entries = 1u;
        out->require_actual_enforcement = 1u;
        out->flags |= (uint32_t)LV_DEPLOY_REQ_FLAG_REQUIRE_ACTUAL_ENFORCEMENT;
    } else {
        out->min_isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    }
    if (record->isolation_form == (uint32_t)LV_ISOLATION_ISOLATED_PROCESS) {
        required |= (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                               LV_OS_PERM_FLAG_DROP_CAPS);
        if (record->os_permissions != NULL) {
            required |= record->os_permissions->flags;
            out->required_namespace_mask = record->os_permissions->namespace_mask;
        }
    } else if (record->isolation_form == (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS) {
        if (record->trust_class == (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST &&
            record->os_permissions != NULL) {
            required |= (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                   LV_OS_PERM_FLAG_DROP_CAPS);
        }
    }
    out->required_os_flags = required;
    if (record->signature_policy != (uint32_t)LV_SIGNATURE_POLICY_NONE) {
        out->require_signature_evidence = 1u;
    }
    return LV_OK;
}

typedef struct tr_refusal {
    uint32_t mask;
    lv_err status;
    lv_reason reason;
    const char *detail;
} tr_refusal;

static void tr_refuse(tr_refusal *r, uint32_t bit, lv_err status, lv_reason reason,
                      const char *detail)
{
    r->mask |= bit;
    if (r->detail == NULL) {
        r->status = status;
        r->reason = reason;
        r->detail = detail;
    }
}

static uint32_t tr_detail_bit(const char *detail)
{
    if (detail == NULL) {
        return (uint32_t)LV_DEPLOY_REFUSE_ARGS;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_ANCHOR) == 0 ||
        strcmp(detail, LVMPS_DEPLOY_DETAIL_ANCHOR_MISSING) == 0 ||
        strcmp(detail, LVMPS_DEPLOY_DETAIL_ANCHOR_MISMATCH) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_TRUST_ANCHOR;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_OPERATOR) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_OPERATOR;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_IMAGE) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_IMAGE;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_ARTIFACTS) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_ARTIFACTS;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_MODE_AXIS) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_MODE_AXIS;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_TRUST_CLASS) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_TRUST_CLASS;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_ISOLATION_FORM) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_FORM;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_ISOLATION_REQUIRED) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_RESOURCE_ENTRY) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_ENTRY;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_RESOURCE_NOT_ENFORCED) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_OBSERVATION_NOT_ENFORCEMENT) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_SIGNATURE_RESPONSIBILITY) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_SIGNATURE;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_SIGNATURE_NOT_VERIFIED) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_SIGNATURE;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_SIGNATURE_REF) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_SIGNATURE;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_BRIDGE) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_BRIDGE;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_FAILURE_POLICY) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_FAILURE_POLICY;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_EXTERNAL_DEP) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_EXTERNAL_DEP;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_EVIDENCE) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_EVIDENCE;
    }
    if (strcmp(detail, LVMPS_DEPLOY_DETAIL_UNSATISFIABLE) == 0) {
        return (uint32_t)LV_DEPLOY_REFUSE_UNSATISFIABLE;
    }
    return (uint32_t)LV_DEPLOY_REFUSE_ARGS;
}

static void tr_set_decision(lv_deployment_decision *out, uint32_t decision,
                            uint32_t flags, uint32_t mask, lv_err status,
                            lv_reason reason, const char *detail, lv_diag *diag)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->decision = decision;
    out->flags = flags;
    out->refusal_mask = mask;
    out->status = status;
    out->reason = reason;
    out->lower_layer_signature_verified = 0u;
    out->trust_inferred_from_mode = 0u;
    out->trust_inferred_from_signature = 0u;
    out->trust_inferred_from_language = 0u;
    out->trust_inferred_from_origin = 0u;
    out->detail = detail;
    if (diag != NULL) {
        diag->status = status;
        diag->reason = reason;
        diag->budget_kind = 0u;
        diag->flags = 0u;
        diag->component_version = TR_COMPONENT_VERSION;
        diag->line = 0u;
        diag->component = TR_COMPONENT;
        diag->detail = detail;
        diag->location = NULL;
    }
    out->diag = diag != NULL ? *diag : out->diag;
    if (diag == NULL) {
        out->diag.status = status;
        out->diag.reason = reason;
        out->diag.detail = detail;
        out->diag.component = TR_COMPONENT;
        out->diag.component_version = TR_COMPONENT_VERSION;
    }
}

lv_err lvmps_deployment_check(const lv_deployment_record *record,
                              const lv_trust_anchor *operator_anchor,
                              const lv_isolation_applied *actual,
                              lv_deployment_decision *out,
                              lv_diag *diag)
{
    lv_deployment_requirements req;
    tr_refusal rf;
    lv_diag vd;
    lv_err err;
    uint32_t i;
    bool has_required_enforced_entry = false;

    if (out == NULL || out->struct_size != (uint32_t)sizeof(*out)) {
        return tr_args(diag);
    }
    if (record == NULL || operator_anchor == NULL) {
        return tr_args(diag);
    }
    memset(&vd, 0, sizeof(vd));
    err = lvmps_trust_anchor_validate(operator_anchor, &vd);
    if (err == LV_E_INTERNAL) {
        return tr_args(diag);
    }
    if (err != LV_OK) {
        rf.mask = (uint32_t)LV_DEPLOY_REFUSE_TRUST_ANCHOR;
        tr_set_decision(out, (uint32_t)LV_DEPLOY_DECISION_REFUSE,
                        (uint32_t)(LV_DEPLOY_DECISION_FLAG_REFUSED |
                                   LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER),
                        rf.mask, err != LV_OK ? err : LV_E_OUT_OF_SCOPE,
                        vd.reason != LV_REASON_NONE ? vd.reason : LV_REASON_AUTH_MISSING,
                        vd.detail != NULL ? vd.detail : LVMPS_DEPLOY_DETAIL_ANCHOR, diag);
        return LV_OK;
    }
    memset(&vd, 0, sizeof(vd));
    err = lvmps_deployment_validate(record, &vd);
    if (err == LV_E_INTERNAL) {
        return tr_args(diag);
    }
    rf.mask = 0u;
    rf.status = LV_OK;
    rf.reason = LV_REASON_NONE;
    rf.detail = NULL;
    if (err != LV_OK) {
        tr_refuse(&rf, tr_detail_bit(vd.detail),
                  LV_E_TYPE_MISMATCH, LV_REASON_MISSING_COVERAGE,
                  vd.detail != NULL ? vd.detail : LVMPS_DEPLOY_DETAIL_ARGS);
    }
    if (rf.mask == 0u) {
        memset(&req, 0, sizeof(req));
        req.struct_size = (uint32_t)sizeof(req);
        err = lvmps_deployment_requirements(record, &req, &vd);
        if (err != LV_OK) {
            if (err == LV_E_INTERNAL) {
                return tr_args(diag);
            }
            tr_refuse(&rf, tr_detail_bit(vd.detail), LV_E_TYPE_MISMATCH,
                      LV_REASON_MISSING_COVERAGE,
                      vd.detail != NULL ? vd.detail : LVMPS_DEPLOY_DETAIL_ARGS);
        }
    }
    if (rf.mask == 0u) {
        /* Operator anchor identity must be the same as the declaration's. */
        if (strcmp(record->trust_anchor_ref, operator_anchor->anchor_id) != 0 ||
            strcmp(record->operator_id, operator_anchor->operator_id) != 0) {
            tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_TRUST_ANCHOR_MISMATCH,
                      LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                      LVMPS_DEPLOY_DETAIL_ANCHOR_MISMATCH);
        }
        if (record->has_trust_anchor_fingerprint != 0u) {
            if (operator_anchor->has_fingerprint == 0u ||
                !tr_digest_equal(&record->trust_anchor_fingerprint,
                                 &operator_anchor->fingerprint)) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_TRUST_ANCHOR_MISMATCH,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                          LVMPS_DEPLOY_DETAIL_ANCHOR_MISMATCH);
            }
        }
    }
    if (rf.mask == 0u) {
        if (record->trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED) {
            if (record->isolation_form < (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_ISOLATION_REQUIRED);
                if (record->mode_axis == (uint32_t)LV_MODE_UNRESTRICTED) {
                    rf.mask |= (uint32_t)LV_DEPLOY_REFUSE_MODE_TRUST_CONFLATION;
                }
            }
            if (record->failure_policy !=
                (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_FAILURE_POLICY,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          LVMPS_DEPLOY_DETAIL_FAILURE_POLICY);
            }
            for (i = 0u; i < record->resource_entry_count; ++i) {
                const lv_resource_entry_decl *e = &record->resource_entries[i];
                if ((e->flags & (uint32_t)LV_RESOURCE_ENTRY_FLAG_REQUIRED) != 0u &&
                    (e->flags & (uint32_t)LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER) != 0u) {
                    has_required_enforced_entry = true;
                }
            }
            if (!has_required_enforced_entry) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_ENTRY,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_RESOURCE_ENTRY);
            }
            if (record->os_permissions == NULL) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS);
            }
        }
        if (record->isolation_form >= (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS &&
            actual == NULL) {
            tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED,
                      LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                      LVMPS_DEPLOY_DETAIL_ISOLATION_REQUIRED);
        }
    }
    if (rf.mask == 0u && actual != NULL) {
        if (actual->struct_size != (uint32_t)sizeof(*actual)) {
            return tr_args(diag);
        }
        if ((actual->flags & (uint32_t)LV_ISOLATION_APPLIED_FLAG_RESERVED_MASK) != 0u ||
            actual->reserved != 0u || actual->reserved2 != 0u) {
            return tr_args(diag);
        }
        if (actual->trust_class != record->trust_class) {
            tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_TRUST_CLASS,
                      LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH,
                      LVMPS_DEPLOY_DETAIL_TRUST_CLASS);
        }
        if (actual->form < req.min_isolation_form) {
            tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED,
                      LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                      LVMPS_DEPLOY_DETAIL_ISOLATION_REQUIRED);
        }
        if (record->isolation_form >= (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS &&
            actual->form < record->isolation_form) {
            tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_FORM,
                      LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                      LVMPS_DEPLOY_DETAIL_ISOLATION_FORM);
        }
        if (req.require_actual_enforcement != 0u) {
            if (actual->observed_only != 0u) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_OBSERVATION_NOT_ENFORCEMENT);
            }
            if ((actual->flags & (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED) == 0u) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_OBSERVATION_NOT_ENFORCEMENT);
            }
            if ((actual->applied_os_flags & req.required_os_flags) != req.required_os_flags) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS);
            }
            if (((actual->applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS) != 0u &&
                 actual->no_new_privs_enforced == 0u) ||
                ((actual->applied_os_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u &&
                 actual->seccomp_enforced == 0u)) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_OBSERVATION_NOT_ENFORCEMENT);
            }
            if ((actual->applied_namespace_mask & req.required_namespace_mask) !=
                req.required_namespace_mask) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS);
            }
            if (actual->applied_resource_entries < req.required_resource_entries) {
                tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          LVMPS_DEPLOY_DETAIL_RESOURCE_NOT_ENFORCED);
            }
        }
    }
    if (rf.mask == 0u) {
        if (req.require_signature_evidence != 0u &&
            !tr_evidence_nonempty(&record->verification_evidence)) {
            tr_refuse(&rf, (uint32_t)LV_DEPLOY_REFUSE_SIGNATURE,
                      LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                      LVMPS_DEPLOY_DETAIL_SIGNATURE_NOT_VERIFIED);
        }
    }
    if (rf.mask != 0u) {
        uint32_t flags = (uint32_t)(LV_DEPLOY_DECISION_FLAG_REFUSED |
                                    LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER);
        if ((rf.mask & ((uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED |
                        (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_FORM |
                        (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS |
                        (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_ENTRY |
                        (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED |
                        (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY |
                        (uint32_t)LV_DEPLOY_REFUSE_UNSATISFIABLE)) != 0u) {
            flags |= (uint32_t)LV_DEPLOY_DECISION_FLAG_ISOLATION_UNAVAILABLE;
        }
        tr_set_decision(out, (uint32_t)LV_DEPLOY_DECISION_REFUSE, flags,
                        rf.mask, rf.status, rf.reason, rf.detail, diag);
        return LV_OK;
    }
    tr_set_decision(out, (uint32_t)LV_DEPLOY_DECISION_ADMIT,
                    (uint32_t)LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER,
                    0u, LV_OK, LV_REASON_NONE, NULL, diag);
    return LV_OK;
}

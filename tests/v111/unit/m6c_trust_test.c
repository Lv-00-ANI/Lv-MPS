/* M6c trust/isolation unit test (implementation-side): anchors, deployment
 * validation, requirements and ADMIT/REFUSE admission on the real
 * lvmps_trust_* / lvmps_deployment_* implementation. */
#include <lvmps/kernel/trust.h>
#include <lvmps/common.h>
#include <stdio.h>
#include <string.h>

static int g_fail;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

typedef struct tf {
    lv_trust_anchor anchor;
    lv_deployment_record dep;
    lv_artifact art;
    lv_os_permission_profile os;
    lv_resource_entry_decl res;
    lv_isolation_applied actual;
    uint8_t ev[16];
    uint8_t vev[16];
    uint8_t aev[16];
} tf;

static void tf_init(tf *t, uint32_t trust_class, uint32_t form, uint32_t mode)
{
    memset(t, 0, sizeof(*t));
    memset(t->ev, 0x41, sizeof(t->ev));
    memset(t->vev, 0x42, sizeof(t->vev));
    memset(t->aev, 0x43, sizeof(t->aev));
    t->anchor.struct_size = (uint32_t)sizeof(t->anchor);
    t->anchor.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    t->anchor.anchor_id = "anchor.op";
    t->anchor.operator_id = "operator.m6c";
    t->anchor.policy_ref = "policy-v1";
    t->anchor.scope = "realm m6c";
    t->anchor.declared_at.seconds = 100;
    t->anchor.evidence.data = t->aev;
    t->anchor.evidence.len = 8u;
    t->art.name = "comp.a";
    t->art.digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    memset(t->art.digest.bytes, 0x11, sizeof(t->art.digest.bytes));
    t->os.struct_size = (uint32_t)sizeof(t->os);
    t->os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                             LV_OS_PERM_FLAG_DROP_CAPS);
    t->os.uid = 1000;
    t->os.gid = 1000;
    t->os.euid = -1;
    t->os.egid = -1;
    t->res.struct_size = (uint32_t)sizeof(t->res);
    t->res.kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    t->res.flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED |
                              LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    t->res.entry_ref = "RLIMIT_NOFILE";
    t->res.limit_value = 256u;
    t->dep.struct_size = (uint32_t)sizeof(t->dep);
    t->dep.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    t->dep.deployment_id = "dep.m6c.comp";
    t->dep.operator_id = "operator.m6c";
    t->dep.trust_anchor_ref = "anchor.op";
    t->dep.mode_axis = mode;
    t->dep.trust_class = trust_class;
    t->dep.isolation_form = form;
    t->dep.language = (uint32_t)LV_COMPONENT_LANG_C;
    t->dep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    t->dep.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    t->dep.image_commit = "m6c-image-commit-1";
    t->dep.artifacts = &t->art;
    t->dep.artifact_count = 1u;
    t->dep.failure_conditions = "refuse when any requirement is unmet";
    t->dep.verification_responsibility = "operator policy owner";
    t->dep.os_permissions = form >= (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS ? &t->os : NULL;
    t->dep.resource_entries = trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED ? &t->res : NULL;
    t->dep.resource_entry_count = trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED ? 1u : 0u;
    t->dep.evidence.data = t->ev;
    t->dep.evidence.len = 8u;
    t->actual.struct_size = (uint32_t)sizeof(t->actual);
    t->actual.flags = (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED;
    t->actual.form = form;
    t->actual.trust_class = trust_class;
    t->actual.applied_os_flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS |
                                            LV_OS_PERM_FLAG_DROP_CAPS);
    t->actual.applied_resource_entries = 1u;
    t->actual.no_new_privs_enforced = 1u;
}

int main(void)
{
    tf t;
    lv_diag d;
    lv_deployment_decision dec;
    lv_deployment_requirements req;
    lv_err err;

    memset(&d, 0, sizeof(d));
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    CHECK("anchor valid", lvmps_trust_anchor_validate(&t.anchor, &d) == LV_OK);
    t.anchor.operator_id = NULL;
    err = lvmps_trust_anchor_validate(&t.anchor, &d);
    CHECK("anchor missing operator rejected",
          err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "deploy.operator") == 0);
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.anchor.expires_at.seconds = 50;
    t.anchor.declared_at.seconds = 100;
    err = lvmps_trust_anchor_validate(&t.anchor, &d);
    CHECK("anchor expired rejected",
          err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_AUTH_MISSING &&
          d.detail != NULL && strcmp(d.detail, "deploy.anchor_expired") == 0);
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    CHECK("trusted deployment valid", lvmps_deployment_validate(&t.dep, &d) == LV_OK);
    memset(&req, 0, sizeof(req));
    req.struct_size = (uint32_t)sizeof(req);
    CHECK("requirements trusted",
          lvmps_deployment_requirements(&t.dep, &req, &d) == LV_OK &&
          req.min_isolation_form == (uint32_t)LV_ISOLATION_SAME_PROCESS &&
          req.require_actual_enforcement == 0u && req.required_os_flags == 0u);
    memset(&dec, 0, sizeof(dec));
    dec.struct_size = (uint32_t)sizeof(dec);
    CHECK("trusted admitted without actual",
          lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d) == LV_OK &&
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
          dec.lower_layer_signature_verified == 0u &&
          dec.trust_inferred_from_mode == 0u &&
          dec.trust_inferred_from_signature == 0u &&
          dec.trust_inferred_from_language == 0u &&
          dec.trust_inferred_from_origin == 0u &&
          dec.flags == (uint32_t)LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER);
    t.dep.image_commit = NULL;
    err = lvmps_deployment_validate(&t.dep, &d);
    CHECK("deployment missing image rejected",
          err == LV_E_TYPE_MISMATCH && d.reason == LV_REASON_MISSING_COVERAGE &&
          d.detail != NULL && strcmp(d.detail, "deploy.image") == 0);

    /* untrusted declared same-process: refuse, mode never replaces isolation */
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_UNRESTRICTED);
    CHECK("untrusted same-process declaration structurally valid",
          lvmps_deployment_validate(&t.dep, &d) == LV_OK);
    memset(&dec, 0, sizeof(dec));
    dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("untrusted same-process refused isolation_required",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.flags & (uint32_t)LV_DEPLOY_DECISION_FLAG_REFUSED) != 0u &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_MODE_TRUST_CONFLATION) != 0u &&
          dec.status == LV_E_OUT_OF_SCOPE && dec.reason == LV_REASON_MODE_VIOLATION &&
          dec.detail != NULL && strcmp(dec.detail, "deploy.isolation_required") == 0);

    /* untrusted independent with complete actual state admits */
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    memset(&dec, 0, sizeof(dec));
    dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("untrusted independent admitted with enforced actual",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
          dec.lower_layer_signature_verified == 0u && dec.detail == NULL);
    memset(&dec, 0, sizeof(dec));
    dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("untrusted independent without actual refused",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u);
    t.actual.observed_only = 1u;
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("observed_only refused",
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY) != 0u &&
          dec.detail != NULL &&
          strcmp(dec.detail, "deploy.observation_not_enforcement") == 0);
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.actual.applied_os_flags = (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS;
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("missing required OS control refused",
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OS_PERMISSIONS) != 0u &&
          dec.detail != NULL && strcmp(dec.detail, "deploy.os_permissions") == 0);
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.actual.applied_resource_entries = 0u;
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("resource entry not enforced refused",
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED) != 0u &&
          dec.detail != NULL && strcmp(dec.detail, "deploy.resource_not_enforced") == 0);
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.actual.flags = 0u;
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("unverified actual refused",
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY) != 0u);

    /* anchor mismatch / expired anchors refuse */
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.anchor.anchor_id = "anchor.other";
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("anchor mismatch refused",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_TRUST_ANCHOR_MISMATCH) != 0u &&
          dec.detail != NULL && strcmp(dec.detail, "deploy.trust_anchor_mismatch") == 0);
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.anchor.expires_at.seconds = 1;
    t.anchor.declared_at.seconds = 1;
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("expired anchor refused",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          dec.detail != NULL && strcmp(dec.detail, "deploy.anchor_expired") == 0);

    /* release signature policy needs explicit verification evidence */
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.dep.flags = (uint32_t)LV_DEPLOY_FLAG_RELEASE_SIGNED;
    t.dep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_OPERATOR_VERIFY;
    t.dep.image_manifest_root = "manifest-root-abcdef";
    t.dep.signature_ref = "release-sig-ref";
    CHECK("release signed deployment valid",
          lvmps_deployment_validate(&t.dep, &d) == LV_OK);
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("signature evidence missing refused",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          dec.status == LV_E_NOT_READY && dec.reason == LV_REASON_AUTH_MISSING &&
          dec.detail != NULL &&
          strcmp(dec.detail, "deploy.signature_not_verified") == 0 &&
          dec.lower_layer_signature_verified == 0u);
    t.dep.verification_evidence.data = t.vev;
    t.dep.verification_evidence.len = 8u;
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("signature evidence admits, still not verified by lower layer",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
          dec.lower_layer_signature_verified == 0u);

    /* untrusted failure policy cannot allow */
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.dep.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_ALLOW_TRUSTED_DECLARED;
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("untrusted allow-with-risk policy refused",
          dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_FAILURE_POLICY) != 0u);

    /* non-C language needs bridge ref; resource entry required for untrusted */
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.dep.language = (uint32_t)LV_COMPONENT_LANG_PYTHON;
    err = lvmps_deployment_validate(&t.dep, &d);
    CHECK("python without bridge ref rejected",
          err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "deploy.bridge") == 0);
    t.dep.bridge_ref = "bridge_python.v1";
    CHECK("python with bridge ref valid", lvmps_deployment_validate(&t.dep, &d) == LV_OK);
    tf_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.dep.resource_entries = NULL;
    t.dep.resource_entry_count = 0u;
    err = lvmps_deployment_validate(&t.dep, &d);
    CHECK("untrusted without resource entries rejected",
          err == LV_E_TYPE_MISMATCH && d.detail != NULL &&
          strcmp(d.detail, "deploy.resource_entry") == 0);

    printf("[m6c_trust] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}
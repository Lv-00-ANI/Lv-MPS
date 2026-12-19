/* M6c adversarial test: trust/isolation cannot be manufactured from the
 * constraint-mode axis, signature/anchor presence, language or origin; the
 * lower layer never reports signature verification or inferred trust. */
#include <lvmps/kernel/trust.h>
#include <stdio.h>
#include <string.h>

static int g_fail;
#define CHECK(name, cond) do { if (cond) { printf("PASS %s\n", (name)); } else { printf("FAIL %s\n", (name)); g_fail++; } } while (0)

typedef struct af {
    lv_trust_anchor anchor;
    lv_deployment_record dep;
    lv_artifact art;
    lv_os_permission_profile os;
    lv_resource_entry_decl res;
    lv_isolation_applied actual;
    uint8_t ev[8];
    uint8_t vev[8];
} af;

static void af_init(af *t, uint32_t cls, uint32_t form, uint32_t mode)
{
    memset(t, 0, sizeof(*t));
    memset(t->ev, 0x31, sizeof(t->ev));
    memset(t->vev, 0x32, sizeof(t->vev));
    t->anchor.struct_size = (uint32_t)sizeof(t->anchor);
    t->anchor.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    t->anchor.anchor_id = "anchor.adv";
    t->anchor.operator_id = "operator.adv";
    t->anchor.key_ref = "key-ref-present";
    t->anchor.evidence.data = t->ev;
    t->anchor.evidence.len = sizeof(t->ev);
    t->art.name = "comp";
    t->art.digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    memset(t->art.digest.bytes, 0x21, sizeof(t->art.digest.bytes));
    t->os.struct_size = (uint32_t)sizeof(t->os);
    t->os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    t->os.uid = 1; t->os.gid = 1; t->os.euid = -1; t->os.egid = -1;
    t->res.struct_size = (uint32_t)sizeof(t->res);
    t->res.kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    t->res.flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    t->res.entry_ref = "RLIMIT_CPU";
    t->res.limit_value = 1u;
    t->dep.struct_size = (uint32_t)sizeof(t->dep);
    t->dep.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    t->dep.deployment_id = "dep.adv";
    t->dep.operator_id = "operator.adv";
    t->dep.trust_anchor_ref = "anchor.adv";
    t->dep.mode_axis = mode;
    t->dep.trust_class = cls;
    t->dep.isolation_form = form;
    t->dep.language = (uint32_t)LV_COMPONENT_LANG_C;
    t->dep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    t->dep.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    t->dep.image_commit = "img-adv";
    t->dep.artifacts = &t->art;
    t->dep.artifact_count = 1u;
    t->dep.failure_conditions = "refuse";
    t->dep.verification_responsibility = "operator";
    t->dep.evidence.data = t->ev;
    t->dep.evidence.len = sizeof(t->ev);
    t->dep.os_permissions = &t->os;
    t->dep.resource_entries = &t->res;
    t->dep.resource_entry_count = 1u;
    t->actual.struct_size = (uint32_t)sizeof(t->actual);
    t->actual.flags = (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED;
    t->actual.form = (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS;
    t->actual.trust_class = cls;
    t->actual.applied_os_flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    t->actual.applied_resource_entries = 1u;
    t->actual.no_new_privs_enforced = 1u;
}

static int zero_inference(const lv_deployment_decision *d)
{
    return d->lower_layer_signature_verified == 0u &&
           d->trust_inferred_from_mode == 0u &&
           d->trust_inferred_from_signature == 0u &&
           d->trust_inferred_from_language == 0u &&
           d->trust_inferred_from_origin == 0u;
}

int main(void)
{
    af t;
    lv_diag d;
    lv_deployment_decision dec;
    lv_err err;
    (void)err;
    af_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_UNRESTRICTED);
    t.anchor.kind = (uint32_t)LV_TRUST_ANCHOR_KEY;
    t.anchor.has_fingerprint = 1u;
    t.anchor.fingerprint.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    memset(t.anchor.fingerprint.bytes, 0x77, sizeof(t.anchor.fingerprint.bytes));
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("unrestricted+key-anchor untrusted same-process still REFUSED",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u &&
          zero_inference(&dec));
    af_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_MANAGED_PROCESS, (uint32_t)LV_MODE_UNRESTRICTED);
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("untrusted managed process REFUSED",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u &&
          zero_inference(&dec));
    af_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_UNRESTRICTED);
    t.actual.observed_only = 1u;
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("trusted+unrestricted may be admitted but never inferred as trusted",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
          zero_inference(&dec));
    af_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_UNRESTRICTED);
    t.actual.observed_only = 1u;
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("unrestricted does not turn observation-only into enforcement",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_OBSERVATION_ONLY) != 0u &&
          zero_inference(&dec));
    af_init(&t, (uint32_t)LV_TRUST_CLASS_UNTRUSTED,
            (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.actual.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, &t.actual, &dec, &d);
    CHECK("actual claiming trusted for untrusted declaration REFUSED",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_TRUST_CLASS) != 0u &&
          zero_inference(&dec));
    af_init(&t, (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST,
            (uint32_t)LV_ISOLATION_SAME_PROCESS, (uint32_t)LV_MODE_RESTRICTED);
    t.dep.flags = (uint32_t)LV_DEPLOY_FLAG_RELEASE_SIGNED;
    t.dep.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_OPERATOR_VERIFY;
    t.dep.image_manifest_root = "manifest-root";
    t.dep.signature_ref = "sig-ref";
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("signature reference without policy-owner evidence REFUSED",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_SIGNATURE) != 0u &&
          dec.lower_layer_signature_verified == 0u && zero_inference(&dec));
    t.dep.language = (uint32_t)LV_COMPONENT_LANG_PYTHON;
    t.dep.bridge_ref = NULL;
    memset(&dec, 0, sizeof(dec)); dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&t.dep, &t.anchor, NULL, &dec, &d);
    CHECK("language without bridge declaration REFUSED (language not trust)",
          err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
          zero_inference(&dec));
    printf("[adv_m6c_trust] failed=%d\n", g_fail);
    return g_fail == 0 ? 0 : 1;
}

/* LVMPS-NEG: reason=MODE_VIOLATION exit=20 side_effect=0 */
/* Negative: untrusted code declared same-process with UNRESTRICTED mode must be
 * REFUSED (mode never replaces isolation). */
#include <lvmps/kernel/trust.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    lv_trust_anchor a;
    lv_deployment_record r;
    lv_artifact art;
    lv_resource_entry_decl res;
    lv_os_permission_profile os;
    lv_deployment_decision dec;
    lv_diag d;
    uint8_t ev[8];
    uint8_t aev[8];
    lv_err err;
    memset(&a, 0, sizeof(a));
    memset(&r, 0, sizeof(r));
    memset(&art, 0, sizeof(art));
    memset(&res, 0, sizeof(res));
    memset(&os, 0, sizeof(os));
    memset(&dec, 0, sizeof(dec));
    memset(&d, 0, sizeof(d));
    memset(ev, 0x41, sizeof(ev));
    memset(aev, 0x42, sizeof(aev));
    a.struct_size = (uint32_t)sizeof(a);
    a.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    a.anchor_id = "anchor.neg";
    a.operator_id = "operator.neg";
    a.evidence.data = aev;
    a.evidence.len = sizeof(aev);
    art.name = "comp";
    art.digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    memset(art.digest.bytes, 0x11, sizeof(art.digest.bytes));
    r.struct_size = (uint32_t)sizeof(r);
    r.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    r.deployment_id = "dep.neg";
    r.operator_id = "operator.neg";
    r.trust_anchor_ref = "anchor.neg";
    r.mode_axis = (uint32_t)LV_MODE_UNRESTRICTED;
    r.trust_class = (uint32_t)LV_TRUST_CLASS_UNTRUSTED;
    r.isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    r.language = (uint32_t)LV_COMPONENT_LANG_C;
    r.signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    r.failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    r.image_commit = "img-neg";
    r.artifacts = &art;
    r.artifact_count = 1u;
    r.failure_conditions = "refuse";
    r.verification_responsibility = "operator";
    r.evidence.data = ev;
    r.evidence.len = sizeof(ev);
    res.struct_size = (uint32_t)sizeof(res);
    res.kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    res.flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    res.entry_ref = "RLIMIT_CPU";
    res.limit_value = 1u;
    os.struct_size = (uint32_t)sizeof(os);
    os.flags = (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS);
    os.uid = 1;
    os.gid = 1;
    os.euid = -1;
    os.egid = -1;
    r.os_permissions = &os;
    r.resource_entries = &res;
    r.resource_entry_count = 1u;
    dec.struct_size = (uint32_t)sizeof(dec);
    err = lvmps_deployment_check(&r, &a, NULL, &dec, &d);
    if (err == LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
        (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u &&
        dec.reason == LV_REASON_MODE_VIOLATION && dec.status == LV_E_OUT_OF_SCOPE) {
        printf("LVMPS-NEG-RESULT exit=20 reason=MODE_VIOLATION side_effect=0\n");
        return 20;
    }
    printf("unexpected: err=%u decision=%u reason=%u\n", err, dec.decision, (unsigned)dec.reason);
    return 1;
}
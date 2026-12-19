/* M6c-P01 independent probe: trust anchor / two independent axes /
 * no signature verification / actually-enforced isolation admission (O3). */
#include "m6cv_common.h"
#include "m6cv_model.h"

#include <lvmps/common.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/trust.h>

#include <stdlib.h>
#include <unistd.h>

static lv_digest g_sleep_digest;
static lv_resource_entry_decl g_rent;

static void base_anchor(lv_trust_anchor *a)
{
    memset(a, 0, sizeof(*a));
    a->struct_size = (uint32_t)sizeof(*a);
    a->kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    a->flags = (uint32_t)LV_TRUST_ANCHOR_FLAG_DEV_LOCAL;
    a->anchor_id = "anchor.m6cv";
    a->operator_id = "operator.m6cv";
    a->policy_ref = "policy:dev-local";
    a->scope = "m6cv-probe";
    a->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    a->evidence.version = 1u;
    a->evidence.digest = UINT64_C(0x55);
}

static void base_dep(lv_deployment_record *d, const lv_artifact *art,
                     uint32_t trust_class, uint32_t iso, uint32_t lang,
                     uint32_t sig_policy, uint32_t mode_axis,
                     const lv_os_permission_profile *osp, const char *bridge)
{
    memset(d, 0, sizeof(*d));
    d->struct_size = (uint32_t)sizeof(*d);
    d->flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    d->deployment_id = "dep.m6cv";
    d->operator_id = "operator.m6cv";
    d->trust_anchor_ref = "anchor.m6cv";
    d->mode_axis = mode_axis;
    d->trust_class = trust_class;
    d->isolation_form = iso;
    d->language = lang;
    d->signature_policy = sig_policy;
    d->failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    d->image_commit = "image-m6cv-1";
    d->artifacts = art;
    d->artifact_count = 1u;
    d->bridge_ref = bridge;
    d->failure_conditions = "refuse on any unmet trust/isolation requirement";
    d->verification_responsibility = "operator/deployment policy owner";
    d->os_permissions = osp;
    if (trust_class == (uint32_t)LV_TRUST_CLASS_UNTRUSTED) {
        d->resource_entries = &g_rent;
        d->resource_entry_count = 1u;
    }
    d->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    d->evidence.version = 1u;
    d->evidence.digest = UINT64_C(0x66);
    d->evidence.data = (const uint8_t *)"m6cv deployment declaration evidence";
    d->evidence.len = strlen((const char *)d->evidence.data);
}

static void base_osp(lv_os_permission_profile *p, uint32_t flags, int seccomp)
{
    memset(p, 0, sizeof(*p));
    p->struct_size = (uint32_t)sizeof(*p);
    p->flags = flags;
    p->uid = 65534;
    p->gid = 65534;
    p->euid = -1;
    p->egid = -1;
    p->capability_mask = 0u;
    if (seccomp) {
        p->seccomp_profile_ref = "seccomp:no-network-v1";
        p->seccomp_profile_digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
        p->seccomp_profile_digest.bytes[0] = 0x5eu;
        p->has_seccomp_digest = 1u;
    }
}

/* Fill actual to satisfy the derived requirements for the given declaration. */
static void actual_from_req(lv_isolation_applied *ap, const lv_deployment_requirements *rq,
                            uint32_t form, uint32_t actual_os_flags)
{
    memset(ap, 0, sizeof(*ap));
    ap->struct_size = (uint32_t)sizeof(*ap);
    ap->flags = (uint32_t)LV_ISOLATION_APPLIED_FLAG_VERIFIED;
    ap->form = form;
    ap->trust_class = rq->trust_class;
    ap->applied_os_flags = actual_os_flags;
    ap->applied_namespace_mask = rq->required_namespace_mask;
    ap->capability_mask = 0u;
    ap->applied_resource_entries = rq->required_resource_entries;
    ap->observed_only = 0u;
    ap->no_new_privs_enforced = (actual_os_flags & (uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS) != 0u ? 1u : 0u;
    ap->seccomp_enforced = (actual_os_flags & (uint32_t)LV_OS_PERM_FLAG_SECCOMP) != 0u ? 1u : 0u;
    ap->seccomp_profile_ref = "seccomp:no-network-v1";
    ap->evidence.data = (const uint8_t *)"m6cv host attestation";
    ap->evidence.len = 20u;
}

static int call_check(const lv_deployment_record *dep, const lv_trust_anchor *anchor,
                      const lv_isolation_applied *actual, lv_deployment_decision *out,
                      lv_diag *dg)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    memset(dg, 0, sizeof(*dg));
    return (int)lvmps_deployment_check(dep, anchor, actual, out, dg);
}

int main(void)
{
    lv_artifact art;
    lv_trust_anchor anchor, anchor2;
    lv_deployment_record dep;
    lv_os_permission_profile osp, osp_sec;
    lv_deployment_requirements rq;
    lv_isolation_applied act, act0;
    lv_deployment_decision dec;
    lv_diag dg;
    lv_digest wrong;
    int e;

    m6cv_probe = "M6c-P01";
    m6cv_case("P01.C00", "independent model self-check (FNV-1a 64 vectors, SHA-256 abc)", m6cv_self_check(),
              "published vectors match", "m6cv_self_check");
    if (!m6cv_self_check()) return m6cv_finish();

    m6cv_sha256_file("/bin/sleep", &g_sleep_digest);
    memset(&art, 0, sizeof(art));
    art.name = "sleep";
    art.digest = g_sleep_digest;
    memset(&g_rent, 0, sizeof(g_rent));
    g_rent.struct_size = (uint32_t)sizeof(g_rent);
    g_rent.kind = (uint32_t)LV_RESOURCE_ENTRY_RLIMIT;
    g_rent.flags = (uint32_t)(LV_RESOURCE_ENTRY_FLAG_REQUIRED | LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER);
    g_rent.entry_ref = "RLIMIT_NOFILE";
    g_rent.limit_value = 64u;
    base_anchor(&anchor);
    base_osp(&osp, (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS), 0);

    /* T01: anchor validate */
    memset(&dg, 0, sizeof(dg));
    e = (int)lvmps_trust_anchor_validate(&anchor, &dg);
    m6cv_case("P01.T01", "operator anchor shape validates", e == (int)LV_OK,
              "LV_OK", "err=%s detail=%s", lvmps_err_name((lv_err)e), dg.detail ? dg.detail : "(null)");

    /* T02: trusted host same-process restricted admitted */
    base_dep(&dep, &art, LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, NULL, NULL);
    memset(&dg, 0, sizeof(dg));
    e = (int)lvmps_deployment_validate(&dep, &dg);
    memset(&rq, 0, sizeof(rq)); rq.struct_size = (uint32_t)sizeof(rq);
    memset(&dg, 0, sizeof(dg));
    if (e == (int)LV_OK) e = (int)lvmps_deployment_requirements(&dep, &rq, &dg);
    {
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = e == (int)LV_OK && c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                 dec.refusal_mask == 0u && dec.status == LV_OK && dec.reason == LV_REASON_NONE &&
                 rq.min_isolation_form == (uint32_t)LV_ISOLATION_SAME_PROCESS &&
                 rq.require_actual_enforcement == 0u && dec.lower_layer_signature_verified == 0u;
        m6cv_case("P01.T02", "trusted host + same process + restricted ADMIT; requirement only same-process",
                  ok, "ADMIT, refusal_mask=0, min_iso=SAME_PROCESS, require_enforce=0, lower_sig=0",
                  "validate/req=%s check=%s decision=%u mask=0x%x min_iso=%u enforce=%u lower_sig=%u detail=%s",
                  lvmps_err_name((lv_err)e), lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask,
                  rq.min_isolation_form, rq.require_actual_enforcement, dec.lower_layer_signature_verified,
                  dec.detail ? dec.detail : "(null)");
    }

    /* T03: trusted host + UNRESTRICTED must not create isolation/trust inference */
    base_dep(&dep, &art, LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_UNRESTRICTED, NULL, NULL);
    {
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                 dec.trust_inferred_from_mode == 0u && dec.trust_inferred_from_signature == 0u &&
                 dec.trust_inferred_from_language == 0u && dec.trust_inferred_from_origin == 0u &&
                 dec.lower_layer_signature_verified == 0u;
        m6cv_case("P01.T03", "unrestricted mode on trusted host neither adds isolation nor is inferred as trust",
                  ok, "ADMIT on trusted host; all inferred flags 0; lower_sig=0",
                  "check=%s decision=%u inferred(mode/sig/lang/origin)=%u/%u/%u/%u",
                  lvmps_err_name((lv_err)c), dec.decision, dec.trust_inferred_from_mode,
                  dec.trust_inferred_from_signature, dec.trust_inferred_from_language,
                  dec.trust_inferred_from_origin);
    }

    /* T04: untrusted + same-process REFUSE isolation_required */
    base_dep(&dep, &art, LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, &osp, NULL);
    memset(&dg, 0, sizeof(dg));
    e = (int)lvmps_deployment_validate(&dep, &dg);
    memset(&rq, 0, sizeof(rq)); rq.struct_size = (uint32_t)sizeof(rq);
    {
        int r2 = (int)lvmps_deployment_requirements(&dep, &rq, &dg);
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = e == (int)LV_OK && r2 == (int)LV_OK && c == (int)LV_OK &&
                 dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u &&
                 dec.detail != NULL && strcmp(dec.detail, "deploy.isolation_required") == 0 &&
                 dec.status != LV_OK && rq.min_isolation_form >= (uint32_t)LV_ISOLATION_INDEPENDENT_PROCESS &&
                 rq.require_actual_enforcement == 1u && rq.required_resource_entries >= 1u;
        m6cv_case("P01.T04", "untrusted in same process REFUSE (deploy.isolation_required); untrusted needs independent+actual enforcement+resource entry",
                  ok, "REFUSE mask&ISOLATION_REQUIRED detail=deploy.isolation_required; min_iso>=INDEPENDENT; require_enforce=1; req_res>=1",
                  "validate=%s req=%s check=%s decision=%u mask=0x%x detail=%s min_iso=%u enforce=%u req_res=%u",
                  lvmps_err_name((lv_err)e), lvmps_err_name((lv_err)r2), lvmps_err_name((lv_err)c),
                  dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)",
                  rq.min_isolation_form, rq.require_actual_enforcement, rq.required_resource_entries);
    }

    /* T05: untrusted + managed process REFUSE */
    base_dep(&dep, &art, LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_MANAGED_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, &osp, NULL);
    {
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u;
        m6cv_case("P01.T05", "untrusted in managed process is not isolated enough -> REFUSE", ok,
                  "REFUSE with ISOLATION_REQUIRED", "check=%s decision=%u mask=0x%x detail=%s",
                  lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T06: untrusted + same-process + UNRESTRICTED -> conflation refusal */
    base_dep(&dep, &art, LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_UNRESTRICTED, &osp, NULL);
    {
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_ISOLATION_REQUIRED) != 0u &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_MODE_TRUST_CONFLATION) != 0u &&
                 dec.trust_inferred_from_mode == 0u;
        m6cv_case("P01.T06", "UNRESTRICTED offered in place of isolation for untrusted code -> REFUSE + mode_trust_conflation",
                  ok, "REFUSE mask has ISOLATION_REQUIRED|MODE_TRUST_CONFLATION; trust_inferred_from_mode=0",
                  "check=%s decision=%u mask=0x%x inferred_mode=%u detail=%s",
                  lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask,
                  dec.trust_inferred_from_mode, dec.detail ? dec.detail : "(null)");
    }

    /* T07: untrusted independent with actual enforced controls -> ADMIT */
    base_dep(&dep, &art, LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_INDEPENDENT_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, &osp, NULL);
    e = (int)lvmps_deployment_validate(&dep, &dg);
    memset(&rq, 0, sizeof(rq)); rq.struct_size = (uint32_t)sizeof(rq);
    e = e == (int)LV_OK ? (int)lvmps_deployment_requirements(&dep, &rq, &dg) : e;
    actual_from_req(&act, &rq, LV_ISOLATION_INDEPENDENT_PROCESS, rq.required_os_flags);
    {
        int c = call_check(&dep, &anchor, &act, &dec, &dg);
        int ok = e == (int)LV_OK && c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                 dec.refusal_mask == 0u && dec.status == LV_OK && dec.lower_layer_signature_verified == 0u &&
                 (dec.flags & (uint32_t)LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER) != 0u;
        m6cv_case("P01.T07", "untrusted independent + minimal OS perms + enforced resource entry -> ADMIT, lower still never verifies signature",
                  ok, "ADMIT refusal_mask=0 lower_sig=0 flag SIGNATURE_UNVERIFIED_BY_LOWER set",
                  "validate/req=%s check=%s decision=%u mask=0x%x flags=0x%x lower_sig=%u detail=%s",
                  lvmps_err_name((lv_err)e), lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask,
                  dec.flags, dec.lower_layer_signature_verified, dec.detail ? dec.detail : "(null)");
    }

    /* T08: observation only does not satisfy enforcement */
    act0 = act;
    act0.observed_only = 1u;
    {
        int c = call_check(&dep, &anchor, &act0, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)(LV_DEPLOY_REFUSE_OBSERVATION_ONLY |
                                                LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED)) != 0u;
        m6cv_case("P01.T08", "observed_only=1 is not enforcement -> REFUSE", ok,
                  "REFUSE with OBSERVATION_ONLY or RESOURCE_NOT_ENFORCED",
                  "check=%s decision=%u mask=0x%x detail=%s", lvmps_err_name((lv_err)c),
                  dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T09: actual lacks VERIFIED flag */
    act0 = act;
    act0.flags = 0u;
    {
        int c = call_check(&dep, &anchor, &act0, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE;
        m6cv_case("P01.T09", "actual isolation without VERIFIED flag is not actual -> REFUSE", ok,
                  "REFUSE", "check=%s decision=%u mask=0x%x detail=%s", lvmps_err_name((lv_err)c),
                  dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T10: no enforced resource entry */
    act0 = act;
    act0.applied_resource_entries = 0u;
    {
        int c = call_check(&dep, &anchor, &act0, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED) != 0u;
        m6cv_case("P01.T10", "untrusted independent with zero enforced resource entries -> REFUSE (deploy.resource_not_enforced)",
                  ok, "REFUSE mask&RESOURCE_NOT_ENFORCED", "check=%s decision=%u mask=0x%x detail=%s",
                  lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T11: missing required OS permission bit (NO_NEW_PRIVS) */
    act0 = act;
    act0.applied_os_flags = act.applied_os_flags & ~(uint32_t)LV_OS_PERM_FLAG_NO_NEW_PRIVS;
    act0.no_new_privs_enforced = 0u;
    {
        int c = call_check(&dep, &anchor, &act0, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 dec.refusal_mask != 0u;
        m6cv_case("P01.T11", "untrusted independent without required NO_NEW_PRIVS -> REFUSE",
                  ok, "REFUSE with nonzero refusal mask", "check=%s decision=%u mask=0x%x detail=%s",
                  lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T12: actual form weaker than declaration */
    act0 = act;
    act0.form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    {
        int c = call_check(&dep, &anchor, &act0, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE;
        m6cv_case("P01.T12", "actual form SAME_PROCESS for untrusted independent declaration -> REFUSE", ok,
                  "REFUSE", "check=%s decision=%u mask=0x%x detail=%s", lvmps_err_name((lv_err)c),
                  dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T13: anchor mismatch */
    base_anchor(&anchor2);
    anchor2.anchor_id = "anchor.other";
    {
        int c = call_check(&dep, &anchor2, &act, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_TRUST_ANCHOR_MISMATCH) != 0u &&
                 dec.detail != NULL && strcmp(dec.detail, "deploy.trust_anchor_mismatch") == 0;
        m6cv_case("P01.T13", "candidate-supplied/other anchor does not match operator anchor -> REFUSE",
                  ok, "REFUSE mask&TRUST_ANCHOR_MISMATCH detail=deploy.trust_anchor_mismatch",
                  "check=%s decision=%u mask=0x%x detail=%s", lvmps_err_name((lv_err)c), dec.decision,
                  dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T14: seccomp declared, not actually enforced */
    base_osp(&osp_sec, (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS | LV_OS_PERM_FLAG_SECCOMP), 1);
    base_dep(&dep, &art, LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_ISOLATED_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, &osp_sec, NULL);
    memset(&dg, 0, sizeof(dg));
    e = (int)lvmps_deployment_validate(&dep, &dg);
    memset(&rq, 0, sizeof(rq)); rq.struct_size = (uint32_t)sizeof(rq);
    e = e == (int)LV_OK ? (int)lvmps_deployment_requirements(&dep, &rq, &dg) : e;
    actual_from_req(&act, &rq, LV_ISOLATION_ISOLATED_PROCESS, rq.required_os_flags);
    act.seccomp_enforced = 0u;
    act.applied_os_flags &= ~(uint32_t)LV_OS_PERM_FLAG_SECCOMP;
    {
        int c = call_check(&dep, &anchor, &act, &dec, &dg);
        int ok = e == (int)LV_OK && c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE;
        m6cv_case("P01.T14", "declared seccomp but seccomp not actually enforced -> REFUSE", ok,
                  "REFUSE", "validate/req=%s check=%s decision=%u mask=0x%x detail=%s",
                  lvmps_err_name((lv_err)e), lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask,
                  dec.detail ? dec.detail : "(null)");
    }

    /* T15: release deployment, policy owner claims verification but provides no evidence -> REFUSE */
    base_osp(&osp, (uint32_t)(LV_OS_PERM_FLAG_NO_NEW_PRIVS | LV_OS_PERM_FLAG_DROP_CAPS), 0);
    base_dep(&dep, &art, LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_OPERATOR_VERIFY, LV_MODE_RESTRICTED, NULL, NULL);
    dep.flags = (uint32_t)(LV_DEPLOY_FLAG_RELEASE_SIGNED | LV_DEPLOY_FLAG_SIGNATURE_POLICY_CLAIMED);
    dep.image_manifest_root = "manifest-root:sha256:m6cv";
    dep.signature_ref = "sig:opaque:release:m6cv";
    dep.verification_responsibility = "operator owns release verification";
    {
        int v = (int)lvmps_deployment_validate(&dep, &dg);
        int c = v == (int)LV_OK ? call_check(&dep, &anchor, NULL, &dec, &dg) : -1;
        int ok = v == (int)LV_OK && c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_SIGNATURE) != 0u &&
                 dec.status == LV_E_NOT_READY &&
                 dec.detail != NULL && strcmp(dec.detail, "deploy.signature_not_verified") == 0;
        m6cv_case("P01.T15", "release signature claimed but no verification evidence -> REFUSE deploy.signature_not_verified (NOT_READY)",
                  ok, "REFUSE SIGNATURE bit, LV_E_NOT_READY, detail=deploy.signature_not_verified",
                  "validate=%s check=%s decision=%u mask=0x%x status=%s detail=%s",
                  lvmps_err_name((lv_err)v), lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask,
                  lvmps_err_name(dec.status), dec.detail ? dec.detail : "(null)");
    }

    /* T16: same with policy-owner verification evidence -> ADMIT, kernel still reports 0 */
    dep.verification_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    dep.verification_evidence.version = 1u;
    dep.verification_evidence.digest = UINT64_C(0x77);
    dep.verification_evidence.data = (const uint8_t *)"operator verification record (declared, not verified by kernel)";
    dep.verification_evidence.len = strlen((const char *)dep.verification_evidence.data);
    {
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                 dec.lower_layer_signature_verified == 0u &&
                 dec.trust_inferred_from_signature == 0u &&
                 (dec.flags & (uint32_t)LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER) != 0u;
        m6cv_case("P01.T16", "policy-owner verification evidence admits release, but lower layer still reports signature verified=0",
                  ok, "ADMIT; lower_sig=0; inferred_from_signature=0; flag SIGNATURE_UNVERIFIED_BY_LOWER",
                  "check=%s decision=%u lower_sig=%u inferred_sig=%u flags=0x%x detail=%s",
                  lvmps_err_name((lv_err)c), dec.decision, dec.lower_layer_signature_verified,
                  dec.trust_inferred_from_signature, dec.flags, dec.detail ? dec.detail : "(null)");
    }

    /* T17: expired anchor rejected (validate or check) */
    {
        lv_trust_anchor old = anchor;
        old.expires_at.seconds = 1u;
        old.declared_at.seconds = 0u;
        memset(&dg, 0, sizeof(dg));
        e = (int)lvmps_trust_anchor_validate(&old, &dg);
        if (e == (int)LV_OK) {
            base_dep(&dep, &art, LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
                     LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, NULL, NULL);
            e = call_check(&dep, &old, NULL, &dec, &dg);
            if (e == (int)LV_OK) e = (dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE) ? 1 : 0;
        }
        m6cv_case("P01.T17", "expired operator anchor is rejected (validate != OK, or check REFUSE)",
                  e != (int)LV_OK, "anchor validation error or REFUSE on expired anchor",
                  "err=%s detail=%s", lvmps_err_name((lv_err)e), dg.detail ? dg.detail : "(null)");
    }

    /* T18: non-C language without bridge reference rejected by validate */
    base_dep(&dep, &art, LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_PYTHON, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, NULL, NULL);
    memset(&dg, 0, sizeof(dg));
    e = (int)lvmps_deployment_validate(&dep, &dg);
    m6cv_case("P01.T18", "Python component without bridge_ref is structurally rejected (language is not exempt)",
              e != (int)LV_OK, "validate non-OK", "err=%s detail=%s", lvmps_err_name((lv_err)e),
              dg.detail ? dg.detail : "(null)");

    /* T19: fingerprint mismatch between anchor and deployment */
    base_anchor(&anchor);
    anchor.has_fingerprint = 1u;
    anchor.fingerprint.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    anchor.fingerprint.bytes[0] = 0xAAu;
    base_dep(&dep, &art, LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_C, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, NULL, NULL);
    dep.has_trust_anchor_fingerprint = 1u;
    dep.trust_anchor_fingerprint.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    dep.trust_anchor_fingerprint.bytes[0] = 0xBBu;
    {
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_REFUSE &&
                 (dec.refusal_mask & (uint32_t)LV_DEPLOY_REFUSE_TRUST_ANCHOR_MISMATCH) != 0u;
        m6cv_case("P01.T19", "anchor fingerprint mismatch -> REFUSE TRUST_ANCHOR_MISMATCH", ok,
                  "REFUSE mask&TRUST_ANCHOR_MISMATCH", "check=%s decision=%u mask=0x%x detail=%s",
                  lvmps_err_name((lv_err)c), dec.decision, dec.refusal_mask, dec.detail ? dec.detail : "(null)");
    }

    /* T20: Python trusted host same-process with bridge_ref still admitted on trust/isolation axis
     * (language neither grants trust by itself nor forces isolation for host-trusted). */
    base_anchor(&anchor);
    base_dep(&dep, &art, LV_TRUST_CLASS_TRUSTED_HOST, LV_ISOLATION_SAME_PROCESS,
             LV_COMPONENT_LANG_PYTHON, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, NULL, "bridge_python:v1");
    memset(&dg, 0, sizeof(dg));
    e = (int)lvmps_deployment_validate(&dep, &dg);
    memset(&rq, 0, sizeof(rq)); rq.struct_size = (uint32_t)sizeof(rq);
    if (e == (int)LV_OK) e = (int)lvmps_deployment_requirements(&dep, &rq, &dg);
    {
        int c = call_check(&dep, &anchor, NULL, &dec, &dg);
        int ok = e == (int)LV_OK && c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                 rq.trust_class == (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST &&
                 rq.min_isolation_form == (uint32_t)LV_ISOLATION_SAME_PROCESS &&
                 dec.trust_inferred_from_language == 0u;
        m6cv_case("P01.T20", "language axis does not decide trust: trusted Python host with bridge_ref stays host-trusted (bridge required only structurally)",
                  ok, "validate/req OK; ADMIT; trust_class=TRUSTED_HOST; inferred_from_language=0",
                  "validate/req=%s check=%s decision=%u min_iso=%u trust_class=%u inferred_lang=%u detail=%s",
                  lvmps_err_name((lv_err)e), lvmps_err_name((lv_err)c), dec.decision, rq.min_isolation_form,
                  rq.trust_class, dec.trust_inferred_from_language, dec.detail ? dec.detail : "(null)");
    }

    /* T21: UNTRUSTED Python with bridge_ref + actual enforced isolation -> ADMIT (language is not an exemption from isolation) */
    base_dep(&dep, &art, LV_TRUST_CLASS_UNTRUSTED, LV_ISOLATION_ISOLATED_PROCESS,
             LV_COMPONENT_LANG_PYTHON, LV_SIGNATURE_POLICY_NONE, LV_MODE_RESTRICTED, &osp_sec, "bridge_python:v1");
    memset(&dg, 0, sizeof(dg));
    e = (int)lvmps_deployment_validate(&dep, &dg);
    memset(&rq, 0, sizeof(rq)); rq.struct_size = (uint32_t)sizeof(rq);
    if (e == (int)LV_OK) e = (int)lvmps_deployment_requirements(&dep, &rq, &dg);
    memset(&act, 0, sizeof(act));
    if (e == (int)LV_OK) actual_from_req(&act, &rq, LV_ISOLATION_ISOLATED_PROCESS, rq.required_os_flags);
    {
        int c = (e == (int)LV_OK) ? call_check(&dep, &anchor, &act, &dec, &dg) : -1;
        int ok = e == (int)LV_OK && c == (int)LV_OK && dec.decision == (uint32_t)LV_DEPLOY_DECISION_ADMIT &&
                 dec.lower_layer_signature_verified == 0u;
        m6cv_case("P01.T21", "untrusted Python with required isolation actually enforced -> ADMIT; same isolation requirement as C",
                  ok, "validate/req OK; ADMIT; lower_sig=0", "validate/req=%s check=%s decision=%u detail=%s",
                  lvmps_err_name((lv_err)e), lvmps_err_name((lv_err)c), dec.decision,
                  dec.detail ? dec.detail : "(null)");
    }

    (void)wrong;
    return m6cv_finish();
}
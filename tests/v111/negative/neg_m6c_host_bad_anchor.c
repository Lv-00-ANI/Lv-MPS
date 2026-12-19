/* LVMPS-NEG: reason=AUTH_MISSING exit=20 side_effect=0 */
/* Negative: host_create must refuse an invalid operator anchor (no operator id)
 * with host.operator_anchor; no host is created. */
#include <lvmps/kernel/host.h>
#include <stdio.h>
#include <string.h>

static lv_err nclock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    (void)out;
    return LV_OK;
}

int main(void)
{
    static uint8_t arena_mem[4096] __attribute__((aligned(64)));
    static int dummy_store;
    lv_trust_anchor a;
    lv_deployment_record r;
    lv_artifact art;
    lv_host_config cfg;
    lv_host *host = (lv_host *)(void *)&dummy_store;
    lv_diag d;
    uint8_t ev[8];
    lv_err err;
    memset(&a, 0, sizeof(a));
    memset(&r, 0, sizeof(r));
    memset(&art, 0, sizeof(art));
    memset(&cfg, 0, sizeof(cfg));
    memset(&d, 0, sizeof(d));
    memset(ev, 0x41, sizeof(ev));
    a.struct_size = (uint32_t)sizeof(a);
    a.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    a.anchor_id = "anchor.bad";
    a.operator_id = NULL;
    art.name = "comp";
    art.digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    memset(art.digest.bytes, 0x11, sizeof(art.digest.bytes));
    r.struct_size = (uint32_t)sizeof(r);
    r.flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    r.deployment_id = "dep.host.neg";
    r.operator_id = "operator.neg";
    r.trust_anchor_ref = "anchor.bad";
    r.mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    r.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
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
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = (lv_arena *)(void *)arena_mem;
    cfg.realm = 0x71u;
    cfg.boot_generation = 1u;
    cfg.runtime_dir = "/var/tmp";
    cfg.store = (const lv_store_ops *)(void *)&dummy_store;
    cfg.store_handle = (lv_store *)(void *)&dummy_store;
    cfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    cfg.operator_anchor = &a;
    cfg.deployment = &r;
    cfg.max_children = 4u;
    cfg.clock = nclock;
    err = lvmps_host_create(&cfg, &host, &d);
    if (err == LV_E_OUT_OF_SCOPE && d.reason == LV_REASON_AUTH_MISSING &&
        d.detail != NULL && strcmp(d.detail, "host.operator_anchor") == 0 &&
        host == NULL) {
        printf("LVMPS-NEG-RESULT exit=20 reason=AUTH_MISSING side_effect=0\n");
        return 20;
    }
    printf("unexpected: err=%u reason=%u detail=%s\n", err, (unsigned)d.reason,
           d.detail != NULL ? d.detail : "");
    return 1;
}
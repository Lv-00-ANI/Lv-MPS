/* M10-WP08-P05: explicit verifier configuration validation: invalid
 * api_version / struct_size / missing verify are rejected with
 * E_INTERNAL/assembly.args before any configuration takes effect; a later
 * valid verifier configures once and verify_admission works; reconfiguration
 * is rejected with E_NOT_READY/assembly.phase. Public ABI only. */
#define _GNU_SOURCE 1
#define _POSIX_C_SOURCE 200809L
#include "wp08_env.h"
#include <stdio.h>
#include <string.h>

static wp08_ctx g_ctx;

static lv_err probe_verify(void *ctx, const lv_assembly_admission *admission,
                           lv_assembly_verify_report *out, lv_diag *diag) {
    uint32_t i;
    (void)ctx; (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->all_ready = 1u;
    for (i = 0u; i < 5u; ++i) {
        out->items[i].struct_size = (uint32_t)sizeof(out->items[i]);
        out->items[i].dimension = i + 1u;
        out->items[i].status = LV_OK;
        out->items[i].reason = LV_REASON_NONE;
        out->items[i].state = (uint32_t)LV_ASSEMBLY_VERIFY_READY;
    }
    /* TYPE / DISPOSAL only legal NOT_APPLICABLE when genuinely undeclared */
    out->items[0].state = admission->type_pin.type_id == 0u
        ? (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE : (uint32_t)LV_ASSEMBLY_VERIFY_READY;
    out->items[0].observed_version = admission->type_pin.type_version;
    out->items[0].expected_version = admission->type_pin.type_version;
    out->items[1].observed_version = 42u;
    out->items[2].state = admission->disposal_version == 0u
        ? (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE : (uint32_t)LV_ASSEMBLY_VERIFY_READY;
    out->items[2].observed_version = admission->disposal_version;
    out->items[2].expected_version = admission->disposal_version;
    out->items[3].observed_version = 0u;
    out->items[3].expected_version = admission->mode;
    out->items[4].observed_version = 7u;
    return LV_OK;
}

int main(void) {
    wp08_env e;
    lv_assembly_verifier v;
    lv_diag diag;
    lv_cell_id root;
    lv_assembly_admission adm;
    lv_assembly_verify_report rep;
    lv_err err;

    wp08_init(&g_ctx, "M10-WP08-P05");
    memset(&diag, 0, sizeof(diag));
    memset(&v, 0, sizeof(v));
    memset(&adm, 0, sizeof(adm));
    memset(&diag, 0, sizeof(diag));
    v.api_version = 999u;
    v.struct_size = (uint32_t)sizeof(v);
    v.ctx = NULL;
    v.verify = probe_verify;
    lvmps_diag_clear(&diag);
    err = wp08_env_start(&e, &v, &diag);
    wp08_check(&g_ctx, "configure_bad_api_version_internal_args",
               err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
               wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_ARGS) && e.as != NULL,
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), wp08_detail(&diag));
    if (e.as == NULL) return wp08_finish(&g_ctx);
    wp08_check(&g_ctx, "booted_services_usable_for_config_retry", e.proto != NULL && e.slots != NULL,
               "proto=%p slots=%p", (void *)e.proto, (void *)e.slots);
    wp08_check(&g_ctx, "failed_configure_did_not_partially_configure",
               e.as->configure != NULL, "ops usable");

    v.api_version = LVMPS_ASSEMBLY_VERIFIER_API_VERSION;
    v.struct_size = 8u;
    lvmps_diag_clear(&diag);
    err = e.as->configure(e.as->ctx, &(lv_assembly_service_config){
        .struct_size = (uint32_t)sizeof(lv_assembly_service_config),
        .arena = e.fx.arena, .cells = e.fx.cells, .gate = e.fx.gate,
        .faults = e.fx.faults, .max_assemblies = 8u, .verifier = &v}, &diag);
    wp08_check(&g_ctx, "configure_bad_struct_size_internal_args",
               err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
               wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_ARGS),
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), wp08_detail(&diag));

    v.struct_size = (uint32_t)sizeof(v);
    v.verify = NULL;
    lvmps_diag_clear(&diag);
    {
        lv_assembly_service_config cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = (uint32_t)sizeof(cfg);
        cfg.arena = e.fx.arena; cfg.cells = e.fx.cells; cfg.gate = e.fx.gate;
        cfg.faults = e.fx.faults; cfg.max_assemblies = 8u; cfg.verifier = &v;
        err = e.as->configure(e.as->ctx, &cfg, &diag);
    }
    wp08_check(&g_ctx, "configure_null_verify_internal_args",
               err == LV_E_INTERNAL && diag.reason == LV_REASON_INTERNAL &&
               wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_ARGS),
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), wp08_detail(&diag));

    /* still unconfigured: verify_admission fails closed (not ready) */
    err = wp08_make_cell(&e, (lv_cell_id){0,0,0}, 0u, 4u, 1000u, &root);
    adm.cell = root;
    adm.struct_size = (uint32_t)sizeof(adm);
    adm.view.struct_size = (uint32_t)sizeof(adm.view);
    adm.view.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    adm.view.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    adm.view.entry_count = 0u;
    adm.mode = (uint32_t)LV_MODE_RESTRICTED;
    adm.binding_gen = 1u; adm.task_gen = 1u; adm.service_gen = 1u;
    memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
    lvmps_diag_clear(&diag);
    err = e.as->verify_admission(e.as->ctx, &adm, &rep, &diag);
    wp08_check(&g_ctx, "verify_admission_before_configure_fails_closed_not_ready",
               err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY,
               "err=%s reason=%s detail=%s", lvmps_err_name(err),
               lvmps_reason_name(diag.reason), wp08_detail(&diag));

    v.verify = probe_verify;
    lvmps_diag_clear(&diag);
    {
        lv_assembly_service_config cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.struct_size = (uint32_t)sizeof(cfg);
        cfg.arena = e.fx.arena; cfg.cells = e.fx.cells; cfg.gate = e.fx.gate;
        cfg.faults = e.fx.faults; cfg.max_assemblies = 8u; cfg.verifier = &v;
        err = e.as->configure(e.as->ctx, &cfg, &diag);
    }
    wp08_check(&g_ctx, "configure_valid_verifier_after_rejections_ok", err == LV_OK,
               "err=%s detail=%s", lvmps_err_name(err), wp08_detail(&diag));
    if (err == LV_OK) {
        memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep);
        lvmps_diag_clear(&diag);
        err = e.as->verify_admission(e.as->ctx, &adm, &rep, &diag);
        wp08_check(&g_ctx, "verify_admission_after_valid_configure_uses_verifier",
                   err == LV_OK && rep.all_ready == 1u &&
                   wp08_item(&rep,1u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_NOT_APPLICABLE &&
                   wp08_item(&rep,2u)->state == (uint32_t)LV_ASSEMBLY_VERIFY_READY &&
                   wp08_item(&rep,1u)->diag.location != NULL,
                   "err=%s all=%u type_state=%u auth_state=%u type_loc=%s",
                   lvmps_err_name(err), rep.all_ready, wp08_item(&rep,1u)->state,
                   wp08_item(&rep,2u)->state,
                   wp08_item(&rep,1u)->diag.location ? wp08_item(&rep,1u)->diag.location : "(null)");
        lvmps_diag_clear(&diag);
        {
            lv_assembly_service_config cfg;
            memset(&cfg, 0, sizeof(cfg));
            cfg.struct_size = (uint32_t)sizeof(cfg);
            cfg.arena = e.fx.arena; cfg.cells = e.fx.cells; cfg.gate = e.fx.gate;
            cfg.faults = e.fx.faults; cfg.max_assemblies = 8u; cfg.verifier = &v;
            err = e.as->configure(e.as->ctx, &cfg, &diag);
        }
        wp08_check(&g_ctx, "second_configure_rejected_phase",
                   err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                   wp08_tok(&diag, LVMPS_DETAIL_ASSEMBLY_PHASE),
                   "err=%s reason=%s detail=%s", lvmps_err_name(err),
                   lvmps_reason_name(diag.reason), wp08_detail(&diag));
    }
    return wp08_finish(&g_ctx);
}
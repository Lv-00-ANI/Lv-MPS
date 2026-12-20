/* M10 WP-09 independent probe D: type service instance lookup fail-closed.
 *
 * SEAM PROBE: lvmps_type_service_lookup is an internal (non-public) helper in
 * src/v111/internal/type/type_service_lookup.h used by the WP-08 assembly
 * default verifier.  This file is the ONLY WP-09 probe that includes a
 * non-public header (and does so only to exercise that documented seam); all
 * host objects still come from the independent M2 public-ABI fixture and all
 * type operations go through the public lv_type_system_ops table.
 */
#include "m2_helpers.h"
#include "internal/type/type_service_lookup.h"
#include "wp09_util.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static m2_fixture g_fx0;
static m2_fixture g_fx1;
static m2_fixture g_fx2;

static void ck_err(m2_ctx *ctx, const char *name, lv_err err,
                   const lv_diag *diag, lv_err want_err, lv_reason want_reason,
                   const char *want_detail) {
    char got[420];
    wp09_fmt_diag(diag, err, got, sizeof(got));
    m2_check(ctx, name, wp09_err_is(err, diag, want_err, want_reason, want_detail),
             "%s; want err=%d reason=%d detail=%s", got, (int)want_err,
             (int)want_reason, want_detail != NULL ? want_detail : "(any)");
}

static int export_bytes(m2_fixture *fx, uint8_t **buf, size_t *len) {
    lv_diag d; memset(&d, 0, sizeof(d));
    return wp09_export_alloc(fx->services.type_system, buf, len, NULL, &d) == LV_OK &&
           *buf != NULL && *len > 64u;
}

static int export_equals(m2_fixture *fx, const uint8_t *ref, size_t reflen,
                         char *why, size_t cap) {
    uint8_t *cur = NULL; size_t curlen = 0u; int ok;
    if (!export_bytes(fx, &cur, &curlen)) { (void)snprintf(why, cap, "export failed"); return 0; }
    ok = curlen == reflen && memcmp(cur, ref, reflen) == 0;
    if (!ok) (void)snprintf(why, cap, "len=%zu/%zu", curlen, reflen); else why[0] = '\0';
    free(cur);
    return ok;
}

static uint64_t find_plugin_load(m2_fixture *fx, const char *plugin_id) {
    uint32_t i;
    uint64_t id;
    for (i = 0u; i < fx->initial_count; ++i) {
        if (fx->initial_records[i].plugin_id != NULL &&
            strcmp(fx->initial_records[i].plugin_id, plugin_id) == 0)
            return fx->initial_records[i].load_id;
    }
    for (id = 1u; id < 512u; ++id) {
        lv_plugin_load_record rec;
        memset(&rec, 0, sizeof(rec));
        if (lvmps_plugin_loader_get(fx->loader, id, &rec) == LV_OK &&
            rec.plugin_id != NULL && strcmp(rec.plugin_id, plugin_id) == 0)
            return rec.load_id;
    }
    return 0u;
}

int main(void) {
    m2_ctx ctx;
    lv_diag diag;
    lv_err err;
    const lv_type_system_ops *ops = NULL, *ops1 = NULL, *ops2 = NULL, *ops0 = NULL;
    lv_type_system_stats st1b, st1a;
    uint8_t *before = NULL, *after = NULL;
    size_t beforelen = 0u, afterlen = 0u;
    char why[200] = "";

    m2_init(&ctx, "M10-WP09-LOOKUP", "real-abi");
    memset(&g_fx0, 0, sizeof(g_fx0));
    memset(&g_fx1, 0, sizeof(g_fx1));
    memset(&g_fx2, 0, sizeof(g_fx2));
    lvmps_diag_clear(&diag);

    /* prepared-but-not-booted host objects: real cells/gate with no type plugin */
    err = m2_fx_prepare(&g_fx0, m2_plugin_dir(), &diag);
    m2_check(&ctx, "uninitialised_fixture_prepared", err == LV_OK &&
             g_fx0.cells != NULL && g_fx0.gate != NULL,
             "err=%d cells=%p gate=%p", (int)err, (void *)g_fx0.cells, (void *)g_fx0.gate);
    memset(&diag, 0, sizeof(diag));
    ops = (const lv_type_system_ops *)(uintptr_t)0x1;
    err = lvmps_type_service_lookup(g_fx0.cells, g_fx0.gate, &ops, &diag);
    m2_check(&ctx, "lookup_before_any_instance_fails_closed",
             err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY && ops == NULL,
             "err=%d reason=%d ops=%p detail=%s", (int)err, (int)diag.reason,
             (const void *)ops, diag.detail ? diag.detail : "(null)");

    memset(&diag, 0, sizeof(diag));
    err = m2_fx_start(&g_fx1, m2_plugin_dir(), &diag);
    m2_check(&ctx, "fixture1_boot_committed", err == LV_OK,
             "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
    if (err != LV_OK) return m2_finish(&ctx);
    memset(&diag, 0, sizeof(diag));
    ops = NULL;
    err = lvmps_type_service_lookup(g_fx1.cells, g_fx1.gate, &ops, &diag);
    ops1 = ops;
    m2_check(&ctx, "lookup_active_instance_resolves_exact_ops",
             err == LV_OK && ops != NULL && ops == g_fx1.services.type_system &&
             ops->ctx == g_fx1.services.type_system->ctx &&
             ops->api_version == 3u && ops->compare_snapshot != NULL &&
             ops->register_derived_type != NULL,
             "err=%d ops=%p want=%p ctx=%p/%p api=%u", (int)err, (const void *)ops,
             (const void *)g_fx1.services.type_system,
             ops ? ops->ctx : NULL, g_fx1.services.type_system->ctx,
             ops ? ops->api_version : 0u);

    /* lookup is read-only */
    if (export_bytes(&g_fx1, &before, &beforelen)) {
        memset(&st1b, 0, sizeof(st1b)); st1b.struct_size = (uint32_t)sizeof(st1b);
        (void)g_fx1.services.type_system->stats(g_fx1.services.type_system->ctx, &st1b, NULL);
        memset(&diag, 0, sizeof(diag)); ops = NULL;
        err = lvmps_type_service_lookup(g_fx1.cells, g_fx1.gate, &ops, &diag);
        memset(&st1a, 0, sizeof(st1a)); st1a.struct_size = (uint32_t)sizeof(st1a);
        (void)g_fx1.services.type_system->stats(g_fx1.services.type_system->ctx, &st1a, NULL);
        {
            lv_type_record rec; memset(&rec, 0, sizeof(rec)); rec.struct_size = (uint32_t)sizeof(rec);
            m2_check(&ctx, "lookup_is_read_only_and_returns_usable_ops",
                     err == LV_OK && ops == ops1 &&
                     export_equals(&g_fx1, before, beforelen, why, sizeof(why)) &&
                     st1a.type_count == st1b.type_count &&
                     g_fx1.services.type_system->get_type(g_fx1.services.type_system->ctx,
                                                          (uint64_t)LV_BASE_TYPE_MEMORY, 1u,
                                                          &rec, &diag) == LV_OK,
                     "err=%d %s types=%u/%u", (int)err, why, st1b.type_count, st1a.type_count);
        }
    } else {
        m2_check(&ctx, "lookup_is_read_only_and_returns_usable_ops", 0, "export failed");
    }

    /* argument validation: always *out_ops = NULL on failure */
    {
        int ok = 1; char st[120] = "";
        ops = (const lv_type_system_ops *)(uintptr_t)0x1;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_type_service_lookup(NULL, g_fx1.gate, &ops, &diag);
        if (err != LV_E_INTERNAL || diag.reason != LV_REASON_INTERNAL || ops != NULL) { ok = 0; strcat(st, "cells,"); }
        ops = (const lv_type_system_ops *)(uintptr_t)0x1;
        memset(&diag, 0, sizeof(diag));
        err = lvmps_type_service_lookup(g_fx1.cells, NULL, &ops, &diag);
        if (err != LV_E_INTERNAL || diag.reason != LV_REASON_INTERNAL || ops != NULL) { ok = 0; strcat(st, "gate,"); }
        memset(&diag, 0, sizeof(diag));
        err = lvmps_type_service_lookup(g_fx1.cells, g_fx1.gate, NULL, &diag);
        if (err != LV_E_INTERNAL || diag.reason != LV_REASON_INTERNAL) { ok = 0; strcat(st, "out,"); }
        m2_check(&ctx, "lookup_null_arguments_fail_closed_E_INTERNAL", ok == 1,
                 "failed: %s", st[0] ? st : "(none)");
    }

    /* second live fixture: exact key isolation and independent instance */
    {
        char dir[512];
        memset(dir, 0, sizeof(dir));
        if (m2_fx_copy_plugin_dir(m2_plugin_dir(), dir, sizeof(dir)) != 0) {
            m2_check(&ctx, "fixture2_plugin_copy", 0, "copy failed");
        } else {
            memset(&diag, 0, sizeof(diag));
            err = m2_fx_start(&g_fx2, dir, &diag);
            m2_check(&ctx, "fixture2_boot_committed", err == LV_OK,
                     "err=%d detail=%s", (int)err, diag.detail ? diag.detail : "(null)");
        }
    }
    if (g_fx2.services.type_system != NULL) {
        memset(&diag, 0, sizeof(diag)); ops = NULL;
        err = lvmps_type_service_lookup(g_fx2.cells, g_fx2.gate, &ops, &diag);
        ops2 = ops;
        m2_check(&ctx, "second_instance_resolves_its_own_ops",
                 err == LV_OK && ops != NULL && ops == g_fx2.services.type_system &&
                 ops != ops1 && ops->ctx != ops1->ctx && ops->ctx == g_fx2.services.type_system->ctx,
                 "err=%d ops=%p ops1=%p ctx=%p/%p", (int)err, (const void *)ops,
                 (const void *)ops1, ops ? ops->ctx : NULL, ops1 ? ops1->ctx : NULL);
        memset(&diag, 0, sizeof(diag)); ops = (const lv_type_system_ops *)(uintptr_t)0x1;
        err = lvmps_type_service_lookup(g_fx1.cells, g_fx2.gate, &ops, &diag);
        m2_check(&ctx, "cross_pair_cells1_gate2_fails_closed",
                 err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY && ops == NULL,
                 "err=%d reason=%d ops=%p", (int)err, (int)diag.reason, (const void *)ops);
        memset(&diag, 0, sizeof(diag)); ops = (const lv_type_system_ops *)(uintptr_t)0x1;
        err = lvmps_type_service_lookup(g_fx2.cells, g_fx1.gate, &ops, &diag);
        m2_check(&ctx, "cross_pair_cells2_gate1_fails_closed",
                 err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY && ops == NULL,
                 "err=%d reason=%d ops=%p", (int)err, (int)diag.reason, (const void *)ops);
    }

    /* unload fixture1 type plugin (fini unregisters); fixture2 stays resolvable */
    {
        uint64_t load_id = find_plugin_load(&g_fx1, "kplug.type_system");
        lv_diag ud;
        memset(&ud, 0, sizeof(ud));
        if (load_id == 0u) {
            m2_check(&ctx, "type_system_load_record_found", 0, "not found");
        } else {
            err = lvmps_plugin_loader_unload(g_fx1.loader, load_id, &ud);
            ck_err(&ctx, "type_system_plugin_unloaded_fini_ran", err, &ud, LV_OK,
                   LV_REASON_NONE, NULL);
            if (err == LV_OK) {
                memset(&diag, 0, sizeof(diag));
                ops = (const lv_type_system_ops *)(uintptr_t)0x1;
                err = lvmps_type_service_lookup(g_fx1.cells, g_fx1.gate, &ops, &diag);
                m2_check(&ctx, "lookup_after_fini_fails_closed_no_stale_ops",
                         err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY &&
                         ops == NULL,
                         "err=%d reason=%d ops=%p detail=%s", (int)err, (int)diag.reason,
                         (const void *)ops, diag.detail ? diag.detail : "(null)");
                memset(&diag, 0, sizeof(diag)); ops = NULL;
                err = lvmps_type_service_lookup(g_fx2.cells, g_fx2.gate, &ops, &diag);
                m2_check(&ctx, "surviving_instance_still_resolves_after_peer_fini",
                         err == LV_OK && ops == ops2 && ops != NULL &&
                         ops->ctx == g_fx2.services.type_system->ctx,
                         "err=%d ops=%p ops2=%p", (int)err, (const void *)ops,
                         (const void *)ops2);
                memset(&diag, 0, sizeof(diag)); ops = (const lv_type_system_ops *)(uintptr_t)0x1;
                err = lvmps_type_service_lookup(g_fx1.cells, g_fx1.gate, &ops, &diag);
                m2_check(&ctx, "lookup_after_fini_repeat_stays_fail_closed",
                         err == LV_E_NOT_READY && diag.reason == LV_REASON_NOT_READY && ops == NULL,
                         "err=%d reason=%d ops=%p", (int)err, (int)diag.reason, (const void *)ops);
            }
        }
    }

    free(before); free(after); (void)afterlen; (void)ops0;
    return m2_finish(&ctx);
}

/* M10 WP-07 P02: loaded snapshot and manifest_check matrix over the real
 * plugin loader (public ABI only). */
#define _POSIX_C_SOURCE 200809L
#include "wp07_common.h"
#include <stdio.h>
#include <string.h>

#define PROBE "M10-WP07-P02"
#define SNAP_CAP 64u

typedef struct wp07_chk_exp {
    uint32_t loaded;
    uint32_t matched;
    uint32_t missing;
    uint32_t not_active;
    uint32_t mismatched;
    uint32_t unlisted;
    uint32_t duplicate;
    uint32_t optional_loaded;
    int ok;
    lv_err first_error;
    lv_reason reason;
    uint32_t first_missing_id;
    const char *first_missing_plugin;
    const char *first_unlisted_plugin;
    const char *detail;
    int detail_nonnull;
} wp07_chk_exp;

static void wp07_expect_check(const char *cname, wp07_env *e,
                              const wp07_chk_exp *x)
{
    lv_kernel_plugin_manifest_check rep;
    lv_diag diag;
    lv_err err;
    memset(&rep, 0, sizeof(rep));
    rep.struct_size = (uint32_t)sizeof(rep);
    memset(&diag, 0, sizeof(diag));
    wp07_begin(PROBE, cname);
    err = lvmps_kernel_plugin_manifest_check(e->loader, &rep, &diag);
    if (err != LV_OK) { wp07_failf("manifest_check returned %d", (int)err); }
    if (rep.struct_size != (uint32_t)sizeof(rep)) { wp07_failf("completion struct_size=%u", rep.struct_size); }
    if (rep.manifest_count != 25u) { wp07_failf("manifest_count=%u", rep.manifest_count); }
    if (rep.manifest_required != 22u) { wp07_failf("manifest_required=%u", rep.manifest_required); }
    if (rep.loaded_count != x->loaded) { wp07_failf("loaded_count=%u expected %u", rep.loaded_count, x->loaded); }
    if (rep.matched != x->matched) { wp07_failf("matched=%u expected %u", rep.matched, x->matched); }
    if (rep.missing != x->missing) { wp07_failf("missing=%u expected %u", rep.missing, x->missing); }
    if (rep.not_active != x->not_active) { wp07_failf("not_active=%u expected %u", rep.not_active, x->not_active); }
    if (rep.mismatched != x->mismatched) { wp07_failf("mismatched=%u expected %u", rep.mismatched, x->mismatched); }
    if (rep.unlisted != x->unlisted) { wp07_failf("unlisted=%u expected %u", rep.unlisted, x->unlisted); }
    if (rep.duplicate != x->duplicate) { wp07_failf("duplicate=%u expected %u", rep.duplicate, x->duplicate); }
    if (rep.optional_loaded != x->optional_loaded) { wp07_failf("optional_loaded=%u expected %u", rep.optional_loaded, x->optional_loaded); }
    if ((int)rep.manifest_ok != x->ok) { wp07_failf("manifest_ok=%u expected %d", rep.manifest_ok, x->ok); }
    if (x->ok && rep.manifest_ok != 1u) { wp07_failf("formula mismatch: ok expected"); }
    if (rep.first_error != x->first_error) { wp07_failf("first_error=%d expected %d", (int)rep.first_error, (int)x->first_error); }
    if (rep.reason != x->reason) { wp07_failf("reason=%u expected %u", (uint32_t)rep.reason, (uint32_t)x->reason); }
    if (rep.first_missing_id != x->first_missing_id) { wp07_failf("first_missing_id=%u expected %u", rep.first_missing_id, x->first_missing_id); }
    if (x->first_missing_plugin == NULL) {
        if (rep.first_missing_plugin != NULL) { wp07_failf("first_missing_plugin=%s expected NULL", rep.first_missing_plugin); }
    } else if (rep.first_missing_plugin == NULL ||
               strcmp(rep.first_missing_plugin, x->first_missing_plugin) != 0) {
        wp07_failf("first_missing_plugin=%s expected %s",
                   rep.first_missing_plugin ? rep.first_missing_plugin : "(null)", x->first_missing_plugin);
    }
    if (x->first_unlisted_plugin == NULL) {
        if (rep.first_unlisted_plugin != NULL) { wp07_failf("first_unlisted_plugin=%s expected NULL", rep.first_unlisted_plugin); }
    } else if (rep.first_unlisted_plugin == NULL ||
               strcmp(rep.first_unlisted_plugin, x->first_unlisted_plugin) != 0) {
        wp07_failf("first_unlisted_plugin=%s expected %s",
                   rep.first_unlisted_plugin ? rep.first_unlisted_plugin : "(null)", x->first_unlisted_plugin);
    }
    if (x->detail != NULL) {
        if (diag.detail == NULL || strcmp(diag.detail, x->detail) != 0) {
            wp07_failf("diag.detail=%s expected %s", diag.detail ? diag.detail : "(null)", x->detail);
        }
    }
    if (x->detail_nonnull && diag.detail == NULL) { wp07_failf("diag.detail is NULL"); }
    wp07_notef("ok=%u matched=%u required=%u loaded=%u missing=%u not_active=%u mismatched=%u unlisted=%u duplicate=%u optional=%u first_error=%d reason=%u",
               rep.manifest_ok, rep.matched, rep.manifest_required, rep.loaded_count,
               rep.missing, rep.not_active, rep.mismatched, rep.unlisted,
               rep.duplicate, rep.optional_loaded, (int)rep.first_error,
               (uint32_t)rep.reason);
    wp07_end();
}

static int wp07_get_snapshot(wp07_env *e, lv_kernel_plugin_loaded_entry *buf,
                             uint32_t cap, uint32_t *out_n, char *why,
                             size_t why_cap)
{
    uint32_t cnt = 0u, n2 = 0u;
    lv_diag diag;
    lv_err err;
    if (why != NULL && why_cap > 0u) { why[0] = '\0'; }
    memset(&diag, 0, sizeof(diag));
    err = lvmps_kernel_plugin_loaded_snapshot(e->loader, NULL, 0u, &cnt, &diag);
    if (err != LV_OK) { (void)snprintf(why, why_cap, "count query returned %d", (int)err); return 0; }
    if (cnt > cap) { (void)snprintf(why, why_cap, "snapshot count %u exceeds buffer %u", cnt, cap); return 0; }
    if (cnt > 0u) {
        memset(buf, 0, (size_t)cnt * sizeof(*buf));
        err = lvmps_kernel_plugin_loaded_snapshot(e->loader, buf, cap, &n2, &diag);
        if (err != LV_OK) { (void)snprintf(why, why_cap, "snapshot returned %d", (int)err); return 0; }
        if (n2 != cnt) { (void)snprintf(why, why_cap, "snapshot count changed %u->%u", cnt, n2); return 0; }
    }
    if (!wp07_audit_snapshot(e, buf, cnt, why, why_cap)) { return 0; }
    *out_n = cnt;
    return 1;
}

static void wp07_snap_case(wp07_env *e, const char *cname, uint32_t exp_n,
                           lv_kernel_plugin_loaded_entry *snap, uint32_t *out_n)
{
    uint32_t n = 0u;
    char why[256] = "";
    wp07_begin(PROBE, cname);
    if (!wp07_get_snapshot(e, snap, SNAP_CAP, &n, why, sizeof(why))) {
        wp07_failf("snapshot/audit: %s", why);
    } else if (n != exp_n) {
        wp07_failf("snapshot records=%u expected %u", n, exp_n);
    }
    wp07_notef("snapshot_records=%u", n);
    wp07_end();
    if (out_n != NULL) { *out_n = n; }
}

static void s_empty(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t cnt = 0u, lc = 1u;
    lv_diag diag;
    lv_err err;
    wp07_chk_exp x;
    if (wp07_env_init(&e, 64u) != 0) {
        wp07_begin(PROBE, "empty.env_init"); wp07_failf("env init failed"); wp07_end(); return;
    }
    wp07_begin(PROBE, "empty.snapshot_count_query_zero");
    memset(&diag, 0, sizeof(diag));
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, NULL, 0u, &cnt, &diag);
    if (err != LV_OK || cnt != 0u) { wp07_failf("err=%d count=%u", (int)err, cnt); }
    wp07_end();
    memset(snap, 0, sizeof(snap));
    wp07_snap_case(&e, "empty.snapshot_array_zero_readonly", 0u, snap, &cnt);
    wp07_begin(PROBE, "empty.loader_count_zero");
    err = lvmps_plugin_loader_count(e.loader, &lc);
    if (err != LV_OK || lc != 0u) { wp07_failf("err=%d count=%u", (int)err, lc); }
    wp07_end();
    memset(&x, 0, sizeof(x));
    x.loaded = 0u; x.matched = 0u; x.missing = 22u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
    x.first_missing_id = 1u; x.first_missing_plugin = "kplug.meta_loader";
    x.detail = "kplug.meta_loader";
    wp07_expect_check("empty.manifest_check_missing_22", &e, &x);
    wp07_begin(PROBE, "empty.check_is_read_only");
    err = lvmps_plugin_loader_count(e.loader, &lc);
    if (err != LV_OK || lc != 0u) { wp07_failf("loader count changed to %u", lc); }
    wp07_end();
    wp07_env_fini(&e);
}

static void s_full(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t i, n = 0u, lc = 0u;
    uint64_t prev_id = 0u;
    lv_plugin_load_record recs[32];
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    wp07_chk_exp x;
    char why[256];
    char path[1400];
    if (wp07_env_init(&e, 64u) != 0) {
        wp07_begin(PROBE, "full.env_init"); wp07_failf("env init failed"); wp07_end(); return;
    }
    memset(recs, 0, sizeof(recs));
    memset(&diag, 0, sizeof(diag));
    wp07_begin(PROBE, "full.load_22_required_real_wrappers");
    for (i = 0u; i < WP07_ORACLE_COUNT; ++i) {
        if ((wp07_oracle[i].flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) == 0u) { continue; }
        err = wp07_load_oracle(&e, &wp07_oracle[i], &recs[i], &diag);
        if (err != LV_OK) { wp07_failf("%s load err=%d detail=%s", wp07_oracle[i].plugin_id, (int)err, diag.detail ? diag.detail : "(null)"); continue; }
        if (recs[i].state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("%s state=%u", wp07_oracle[i].plugin_id, recs[i].state); }
        if (recs[i].load_id <= prev_id) { wp07_failf("%s load_id=%llu not increasing", wp07_oracle[i].plugin_id, (unsigned long long)recs[i].load_id); }
        if (!wp07_cell_nonzero(&recs[i].cell)) { wp07_failf("%s zero cell", wp07_oracle[i].plugin_id); }
        if (recs[i].plugin_id == NULL || strcmp(recs[i].plugin_id, wp07_oracle[i].plugin_id) != 0) { wp07_failf("%s record id mismatch", wp07_oracle[i].plugin_id); }
        if (recs[i].plugin_id_hash != wp07_oracle[i].plugin_id_hash || recs[i].plugin_version != 1u) { wp07_failf("%s hash/version mismatch", wp07_oracle[i].plugin_id); }
        if (recs[i].kind != wp07_expected_kind(&wp07_oracle[i])) { wp07_failf("%s kind=%u", wp07_oracle[i].plugin_id, recs[i].kind); }
        prev_id = recs[i].load_id;
        n += 1u;
    }
    if (n != 22u) { wp07_failf("successful required loads=%u expected 22", n); }
    wp07_notef("loaded=%u", n);
    wp07_end();

    wp07_begin(PROBE, "full.loader_count_22");
    err = lvmps_plugin_loader_count(e.loader, &lc);
    if (err != LV_OK || lc != 22u) { wp07_failf("err=%d count=%u", (int)err, lc); }
    wp07_end();

    wp07_snap_case(&e, "full.snapshot_enumerates_22_and_matches_loader_get", 22u, snap, &n);

    memset(&x, 0, sizeof(x));
    x.loaded = 22u; x.matched = 22u; x.ok = 1;
    x.first_error = LV_OK; x.reason = LV_REASON_NONE;
    wp07_expect_check("full.manifest_check_ok_all_zero_matched_eq_required", &e, &x);
    wp07_expect_check("full.manifest_check_repeat_stable", &e, &x);
    wp07_begin(PROBE, "full.check_and_snapshot_are_read_only");
    err = lvmps_plugin_loader_count(e.loader, &lc);
    if (err != LV_OK || lc != 22u) { wp07_failf("loader count changed to %u", lc); }
    wp07_end();

    /* resource (id 23) is listed but AVAILABLE-only, not REQUIRED */
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load_oracle(&e, &wp07_oracle[22], &rec, &diag);
    wp07_begin(PROBE, "full.resource_available_only_loads_active");
    if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("load err=%d state=%u", (int)err, rec.state); }
    wp07_notef("load_id=%llu", (unsigned long long)rec.load_id);
    wp07_end();
    wp07_snap_case(&e, "full.resource_snapshot_id23_matches", 23u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 23u; x.matched = 22u; x.ok = 1;
    x.first_error = LV_OK; x.reason = LV_REASON_NONE;
    wp07_expect_check("full.resource_active_keeps_manifest_ok", &e, &x);

    /* optional verify_hooks fixture: loaded, reported optional_loaded, not required */
    (void)snprintf(path, sizeof(path), "%s/kplug_verify_hooks.so", wp07_fixture_dir());
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, wp07_oracle[24].plugin_id, wp07_oracle[24].plugin_id_hash,
                    1u, (uint32_t)LV_PLUGIN_ROLE_KERNEL, &rec, &diag);
    wp07_begin(PROBE, "full.optional_verify_hooks_loads_active");
    if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("load err=%d state=%u", (int)err, rec.state); }
    wp07_notef("load_id=%llu", (unsigned long long)rec.load_id);
    wp07_end();
    wp07_snap_case(&e, "full.optional_snapshot_id25_matches", 24u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 24u; x.matched = 22u; x.optional_loaded = 1u; x.ok = 1;
    x.first_error = LV_OK; x.reason = LV_REASON_NONE;
    wp07_expect_check("full.optional_loaded_reported_and_ok", &e, &x);
    err = lvmps_plugin_loader_unload(e.loader, rec.load_id, &diag);
    wp07_begin(PROBE, "full.optional_unload_keeps_required_ok");
    if (err != LV_OK) { wp07_failf("unload err=%d", (int)err); }
    wp07_end();
    wp07_snap_case(&e, "full.optional_unloaded_snapshot_still_24_records", 24u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 24u; x.matched = 22u; x.optional_loaded = 0u; x.ok = 1;
    x.first_error = LV_OK; x.reason = LV_REASON_NONE;
    wp07_expect_check("full.optional_unloaded_optional_loaded_zero_ok", &e, &x);

    wp07_begin(PROBE, "full.unload_all_cleanup");
    (void)why;
    wp07_env_fini(&e);
    wp07_end();
}

static void s_unload_reload(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u, i, old_effects_id = 0u, i_act = 0u, i_un = 0u;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    wp07_chk_exp x;
    char why[256] = "";
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 0u, 0u, &n) != 0 || n != 22u) {
        wp07_begin(PROBE, "unload_reload.setup"); wp07_failf("load required failed"); wp07_end(); wp07_env_fini(&e); return;
    }
    if (!wp07_get_snapshot(&e, snap, SNAP_CAP, &n, why, sizeof(why))) {
        wp07_begin(PROBE, "unload_reload.setup_snapshot"); wp07_failf("%s", why); wp07_end(); wp07_env_fini(&e); return;
    }
    for (i = 0u; i < n; ++i) { if (snap[i].id == (uint32_t)LV_INIT_EFFECTS) { old_effects_id = (uint32_t)snap[i].load_id; } }
    memset(&diag, 0, sizeof(diag));
    err = lvmps_plugin_loader_unload(e.loader, old_effects_id, &diag);
    wp07_begin(PROBE, "unload_reload.unload_required_effects");
    if (err != LV_OK) { wp07_failf("unload err=%d", (int)err); }
    wp07_end();
    wp07_snap_case(&e, "unload_reload.unloaded_snapshot_audit", 22u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 22u; x.matched = 21u; x.not_active = 1u; x.ok = 0;
    x.first_error = LV_E_NOT_READY; x.reason = LV_REASON_NOT_READY;
    x.detail = "kplug.effects";
    wp07_expect_check("unload_reload.unloaded_manifest_not_active", &e, &x);

    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load_oracle(&e, &wp07_oracle[13], &rec, &diag);
    wp07_begin(PROBE, "unload_reload.reload_effects_new_active_record");
    if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("reload err=%d state=%u", (int)err, rec.state); }
    if (rec.load_id <= old_effects_id) { wp07_failf("reload load_id=%llu not greater than old %u", (unsigned long long)rec.load_id, old_effects_id); }
    wp07_notef("old_load_id=%u new_load_id=%llu", old_effects_id, (unsigned long long)rec.load_id);
    wp07_end();
    wp07_snap_case(&e, "unload_reload.reloaded_snapshot_audit_both_records", 23u, snap, &n);
    wp07_begin(PROBE, "unload_reload.history_states_unloaded_then_active");
    for (i = 0u; i < n; ++i) {
        if (snap[i].id == (uint32_t)LV_INIT_EFFECTS && snap[i].state == (uint32_t)LV_PLUGIN_UNLOADED) { i_un += 1u; }
        if (snap[i].id == (uint32_t)LV_INIT_EFFECTS && snap[i].state == (uint32_t)LV_PLUGIN_ACTIVE && snap[i].load_id == rec.load_id) { i_act += 1u; }
    }
    if (i_un != 1u || i_act != 1u) { wp07_failf("unloaded_records=%u active_reload_records=%u", i_un, i_act); }
    wp07_end();
    memset(&x, 0, sizeof(x));
    x.loaded = 23u; x.matched = 22u; x.duplicate = 1u; x.ok = 0;
    x.first_error = LV_E_TYPE_MISMATCH; x.reason = LV_REASON_TYPE_MISMATCH;
    x.detail = "kplug.effects";
    wp07_expect_check("unload_reload.reload_creates_duplicate_from_history", &e, &x);
    wp07_env_fini(&e);
}

static void s_duplicate_active(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    wp07_chk_exp x;
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 0u, 0u, &n) != 0) {
        wp07_begin(PROBE, "dup_active.setup"); wp07_failf("setup failed"); wp07_end(); wp07_env_fini(&e); return;
    }
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load_oracle(&e, &wp07_oracle[13], &rec, &diag);
    wp07_begin(PROBE, "dup_active.failed_second_load_record_retained");
    if (err == LV_OK) { wp07_failf("duplicate active load unexpectedly succeeded"); }
    if (rec.state != (uint32_t)LV_PLUGIN_FAILED) { wp07_failf("record state=%u expected FAILED", rec.state); }
    if (rec.plugin_id == NULL || strcmp(rec.plugin_id, "kplug.effects") != 0) { wp07_failf("record plugin_id=%s", rec.plugin_id ? rec.plugin_id : "(null)"); }
    if (rec.plugin_version != 1u) { wp07_failf("record version=%u", rec.plugin_version); }
    wp07_end();
    wp07_snap_case(&e, "dup_active.snapshot_audit_failed_record_duplicate", 23u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 23u; x.matched = 22u; x.duplicate = 1u; x.ok = 0;
    x.first_error = LV_E_TYPE_MISMATCH; x.reason = LV_REASON_TYPE_MISMATCH;
    x.detail = "kplug.effects";
    wp07_expect_check("dup_active.failed_attempt_counts_only_as_duplicate", &e, &x);
    wp07_env_fini(&e);
}

static void s_missing(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u;
    wp07_chk_exp x;
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 20u, 0u, &n) != 0 || n != 21u) {
        wp07_begin(PROBE, "missing.setup"); wp07_failf("setup failed loaded=%u", n); wp07_end(); wp07_env_fini(&e); return;
    }
    wp07_snap_case(&e, "missing.snapshot_audit_21_records", 21u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 21u; x.matched = 21u; x.missing = 1u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
    x.first_missing_id = 20u; x.first_missing_plugin = "kplug.diag";
    x.detail = "kplug.diag";
    wp07_expect_check("missing.manifest_check_names_diag", &e, &x);
    wp07_env_fini(&e);
}

static void s_not_active(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    char path[1400];
    wp07_chk_exp x;
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 17u, 0u, &n) != 0 || n != 21u) {
        wp07_begin(PROBE, "not_active.setup"); wp07_failf("setup failed loaded=%u", n); wp07_end(); wp07_env_fini(&e); return;
    }
    (void)snprintf(path, sizeof(path), "%s/kplug_store.so", wp07_fixture_dir());
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, wp07_oracle[16].plugin_id, wp07_oracle[16].plugin_id_hash,
                    1u, (uint32_t)LV_PLUGIN_ROLE_KERNEL, &rec, &diag);
    wp07_begin(PROBE, "not_active.failing_store_init_record_is_listed_failed");
    if (err == LV_OK) { wp07_failf("failing fixture unexpectedly loaded"); }
    if (rec.state != (uint32_t)LV_PLUGIN_FAILED) { wp07_failf("state=%u expected FAILED", rec.state); }
    if (rec.plugin_id == NULL || strcmp(rec.plugin_id, "kplug.store") != 0) { wp07_failf("plugin_id=%s", rec.plugin_id ? rec.plugin_id : "(null)"); }
    if (rec.plugin_version != 1u) { wp07_failf("version=%u", rec.plugin_version); }
    wp07_end();
    wp07_snap_case(&e, "not_active.snapshot_audit_failed_identity_match", 22u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 22u; x.matched = 21u; x.not_active = 1u; x.ok = 0;
    x.first_error = LV_E_NOT_READY; x.reason = LV_REASON_NOT_READY;
    x.detail = "kplug.store";
    wp07_expect_check("not_active.manifest_check_names_store", &e, &x);
    wp07_env_fini(&e);
}

static void s_version_mismatch(int failed_load)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    char path[1400];
    uint32_t exp_ver = failed_load ? 1u : 0u;
    wp07_chk_exp x;
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 14u, 0u, &n) != 0 || n != 21u) {
        wp07_begin(PROBE, "version_mismatch.setup"); wp07_failf("setup failed"); wp07_end(); wp07_env_fini(&e); return;
    }
    (void)snprintf(path, sizeof(path), "%s/kplug_effects.so", wp07_fixture_dir());
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, wp07_oracle[13].plugin_id, wp07_oracle[13].plugin_id_hash,
                    exp_ver, (uint32_t)LV_PLUGIN_ROLE_KERNEL, &rec, &diag);
    wp07_begin(PROBE, failed_load ? "version_mismatch.loader_rejects_v2_attempt" : "version_mismatch.v2_foreign_wrapper_loads_active");
    if (failed_load) {
        if (err == LV_OK) { wp07_failf("v2 with expected_version=1 unexpectedly loaded"); }
        if (rec.state != (uint32_t)LV_PLUGIN_FAILED) { wp07_failf("state=%u expected FAILED", rec.state); }
        /* Descriptor validation rejects expected_version before the loader copies identity metadata: the failed attempt has NULL identity. */
        if (rec.plugin_id != NULL) { wp07_failf("pre-identity failure record plugin_id=%s expected NULL", rec.plugin_id); }
        if (rec.plugin_version != 0u) { wp07_failf("pre-identity failure record version=%u expected 0", rec.plugin_version); }
    } else {
        if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("err=%d state=%u", (int)err, rec.state); }
        if (rec.plugin_version != 2u) { wp07_failf("record version=%u expected 2", rec.plugin_version); }
        if (rec.plugin_id == NULL || strcmp(rec.plugin_id, "kplug.effects") != 0) { wp07_failf("record plugin_id=%s", rec.plugin_id ? rec.plugin_id : "(null)"); }
    }
    wp07_end();
    wp07_snap_case(&e, failed_load ? "version_mismatch.failed_v2_snapshot_audit" : "version_mismatch.active_v2_snapshot_audit", 22u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 22u; x.matched = 21u; x.ok = 0;
    if (failed_load) {
        /* Rejected before identity copy -> NULL identity record is UNLISTED; missing required effects dominates. */
        x.missing = 1u; x.unlisted = 1u;
        x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
        x.first_missing_id = 14u; x.first_missing_plugin = "kplug.effects";
    } else {
        x.mismatched = 1u;
        x.first_error = LV_E_TYPE_MISMATCH; x.reason = LV_REASON_VERSION_MISMATCH;
    }
    x.detail = "kplug.effects";
    wp07_expect_check(failed_load ? "version_mismatch.failed_v2_is_null_identity_unlisted_and_missing" : "version_mismatch.active_v2_counts_mismatched_version", &e, &x);
    wp07_env_fini(&e);
}

static void s_kind_mismatch(int expected_decider_generic)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u, skip_id, exp_kind;
    const char *fname, *pid, *detail;
    uint32_t pidx;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    char path[1400];
    wp07_chk_exp x;
    if (expected_decider_generic) {
        skip_id = 4u; fname = "kplug_decider_cic.so"; pidx = 3u; exp_kind = (uint32_t)LV_KPLUG_KIND_GENERIC;
    } else {
        skip_id = 14u; fname = "kplug_effects_decider.so"; pidx = 13u; exp_kind = (uint32_t)LV_KPLUG_KIND_DECIDER;
    }
    pid = wp07_oracle[pidx].plugin_id;
    detail = pid;
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, skip_id, 0u, &n) != 0 || n != 21u) {
        wp07_begin(PROBE, "kind_mismatch.setup"); wp07_failf("setup failed"); wp07_end(); wp07_env_fini(&e); return;
    }
    (void)snprintf(path, sizeof(path), "%s/%s", wp07_fixture_dir(), fname);
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, wp07_oracle[pidx].plugin_id, wp07_oracle[pidx].plugin_id_hash,
                    1u, (uint32_t)LV_PLUGIN_ROLE_KERNEL, &rec, &diag);
    wp07_begin(PROBE, expected_decider_generic ? "kind_mismatch.decider_expected_got_generic_active" : "kind_mismatch.generic_expected_got_decider_active");
    if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("load err=%d state=%u", (int)err, rec.state); }
    if (rec.kind != exp_kind) { wp07_failf("record kind=%u expected %u", rec.kind, exp_kind); }
    wp07_end();
    wp07_snap_case(&e, expected_decider_generic ? "kind_mismatch.decider_generic_snapshot_audit" : "kind_mismatch.effects_decider_snapshot_audit", 22u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 22u; x.matched = 21u; x.mismatched = 1u; x.ok = 0;
    x.first_error = LV_E_TYPE_MISMATCH; x.reason = LV_REASON_TYPE_MISMATCH;
    x.detail = detail;
    wp07_expect_check(expected_decider_generic ? "kind_mismatch.decider_expected_generic_counts_mismatch" : "kind_mismatch.generic_expected_decider_counts_mismatch", &e, &x);
    wp07_env_fini(&e);
}

static void s_unlisted(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    char path[1400];
    wp07_chk_exp x;
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 0u, 0u, &n) != 0) {
        wp07_begin(PROBE, "unlisted.setup"); wp07_failf("setup failed"); wp07_end(); wp07_env_fini(&e); return;
    }
    (void)snprintf(path, sizeof(path), "%s/kplug_unlisted_probe.so", wp07_fixture_dir());
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, "kplug.unlisted_probe",
                    wp07_fnv1a64("kplug.unlisted_probe", strlen("kplug.unlisted_probe")),
                    1u, (uint32_t)LV_PLUGIN_ROLE_KERNEL, &rec, &diag);
    wp07_begin(PROBE, "unlisted.fixture_loads_active");
    if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("load err=%d state=%u", (int)err, rec.state); }
    wp07_end();
    wp07_snap_case(&e, "unlisted.snapshot_audit_id0_unlisted_flag", 23u, snap, &n);
    wp07_begin(PROBE, "unlisted.snapshot_entry_id0_flags_unlisted");
    if (n != 23u || snap[22].id != 0u || snap[22].flags != (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED ||
        snap[22].manifest_matches != 0u || snap[22].manifest_expected_version != 0u ||
        snap[22].plugin_id == NULL || strcmp(snap[22].plugin_id, "kplug.unlisted_probe") != 0) {
        wp07_failf("unlisted record id=%u flags=0x%x match=%u exp=%u", snap[22].id, snap[22].flags, snap[22].manifest_matches, snap[22].manifest_expected_version);
    }
    wp07_end();
    memset(&x, 0, sizeof(x));
    x.loaded = 23u; x.matched = 22u; x.unlisted = 1u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_OUT_OF_SCOPE;
    x.first_unlisted_plugin = "kplug.unlisted_probe";
    x.detail = "kplug.unlisted_probe";
    wp07_expect_check("unlisted.manifest_check_names_unlisted_fixture", &e, &x);
    wp07_env_fini(&e);
}

static void s_null_identity(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    char path[1400];
    wp07_chk_exp x;
    /* A: full 22 + failed load of a missing path -> NULL identity unlisted */
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 0u, 0u, &n) != 0) {
        wp07_begin(PROBE, "null_identity_A.setup"); wp07_failf("setup failed"); wp07_end(); wp07_env_fini(&e); return;
    }
    (void)snprintf(path, sizeof(path), "%s/kplug_does_not_exist.so", wp07_fixture_dir());
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, NULL, 0u, 0u, (uint32_t)LV_PLUGIN_ROLE_KERNEL, &rec, &diag);
    wp07_begin(PROBE, "null_identity_A.failed_dlopen_has_null_identity");
    if (err == LV_OK) { wp07_failf("missing path unexpectedly loaded"); }
    if (rec.state != (uint32_t)LV_PLUGIN_FAILED) { wp07_failf("state=%u expected FAILED", rec.state); }
    if (rec.plugin_id != NULL) { wp07_failf("plugin_id=%s expected NULL", rec.plugin_id); }
    wp07_end();
    wp07_snap_case(&e, "null_identity_A.snapshot_audit", 23u, snap, &n);
    wp07_begin(PROBE, "null_identity_A.snapshot_last_is_id0_null_unlisted");
    if (n != 23u || snap[22].id != 0u || snap[22].plugin_id != NULL ||
        snap[22].flags != (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED ||
        snap[22].state != (uint32_t)LV_PLUGIN_FAILED || snap[22].manifest_matches != 0u ||
        snap[22].manifest_expected_version != 0u) {
        wp07_failf("last entry id=%u pid=%s flags=0x%x state=%u", snap[22].id, snap[22].plugin_id ? snap[22].plugin_id : "(null)", snap[22].flags, snap[22].state);
    }
    wp07_end();
    memset(&x, 0, sizeof(x));
    x.loaded = 23u; x.matched = 22u; x.unlisted = 1u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_OUT_OF_SCOPE;
    x.first_unlisted_plugin = NULL; x.detail_nonnull = 1;
    wp07_expect_check("null_identity_A.null_identity_counts_unlisted", &e, &x);
    wp07_env_fini(&e);

    /* B: NULL identity failed attempt first, then all 22 required load */
    if (wp07_env_init(&e, 64u) != 0) { wp07_begin(PROBE, "null_identity_B.setup"); wp07_failf("env init failed"); wp07_end(); return; }
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, NULL, 0u, 0u, (uint32_t)LV_PLUGIN_ROLE_KERNEL, &rec, &diag);
    wp07_begin(PROBE, "null_identity_B.first_failed_attempt_no_identity");
    if (err == LV_OK || rec.plugin_id != NULL || rec.state != (uint32_t)LV_PLUGIN_FAILED) { wp07_failf("unexpected result err=%d pid=%s state=%u", (int)err, rec.plugin_id ? rec.plugin_id : "(null)", rec.state); }
    wp07_end();
    if (wp07_load_required_except(&e, 0u, 0u, &n) != 0) { wp07_begin(PROBE, "null_identity_B.load_required"); wp07_failf("load failed"); wp07_end(); wp07_env_fini(&e); return; }
    wp07_snap_case(&e, "null_identity_B.snapshot_audit_23_records_sorted", 23u, snap, &n);
    wp07_begin(PROBE, "null_identity_B.first_snapshot_record_id0_null_failed");
    if (n != 23u || snap[0].load_id != 1u || snap[0].id != 0u || snap[0].plugin_id != NULL ||
        snap[0].state != (uint32_t)LV_PLUGIN_FAILED ||
        snap[0].flags != (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED) {
        wp07_failf("snapshot[0] load_id=%llu id=%u pid=%s state=%u flags=0x%x", (unsigned long long)snap[0].load_id, snap[0].id, snap[0].plugin_id ? snap[0].plugin_id : "(null)", snap[0].state, snap[0].flags);
    }
    wp07_end();
    memset(&x, 0, sizeof(x));
    x.loaded = 23u; x.matched = 22u; x.unlisted = 1u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_OUT_OF_SCOPE;
    x.first_unlisted_plugin = NULL; x.detail_nonnull = 1;
    wp07_expect_check("null_identity_B.unlisted_null_first_still_unlisted", &e, &x);
    wp07_env_fini(&e);

    /* C: user-role rejection produces a NULL-identity FAILED record (unlisted) */
    if (wp07_env_init(&e, 64u) != 0) { wp07_begin(PROBE, "null_identity_C.setup"); wp07_failf("env init failed"); wp07_end(); return; }
    (void)snprintf(path, sizeof(path), "%s/kplug_effects.so", wp07_kplug_dir());
    memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
    err = wp07_load(&e, path, NULL, 0u, 0u, (uint32_t)LV_PLUGIN_ROLE_USER, &rec, &diag);
    wp07_begin(PROBE, "null_identity_C.user_role_reject_null_identity");
    if (err != LV_E_OUT_OF_SCOPE || rec.state != (uint32_t)LV_PLUGIN_FAILED || rec.plugin_id != NULL) { wp07_failf("err=%d state=%u pid=%s", (int)err, rec.state, rec.plugin_id ? rec.plugin_id : "(null)"); }
    wp07_end();
    wp07_snap_case(&e, "null_identity_C.snapshot_audit_single_unlisted", 1u, snap, &n);
    memset(&x, 0, sizeof(x));
    x.loaded = 1u; x.matched = 0u; x.missing = 22u; x.unlisted = 1u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
    x.first_missing_id = 1u; x.first_missing_plugin = "kplug.meta_loader";
    x.first_unlisted_plugin = NULL; x.detail = "kplug.meta_loader";
    wp07_expect_check("null_identity_C.missing_priority_over_unlisted", &e, &x);
    wp07_env_fini(&e);
}

static void s_capacity_args(void)
{
    wp07_env e;
    lv_kernel_plugin_loaded_entry full[SNAP_CAP];
    lv_kernel_plugin_loaded_entry buf[SNAP_CAP];
    uint32_t n = 0u, cap_n = 0u;
    lv_diag diag;
    lv_err err;
    char why[256];
    if (wp07_env_init(&e, 64u) != 0 || wp07_load_required_except(&e, 0u, 0u, &n) != 0) {
        wp07_begin(PROBE, "capacity.setup"); wp07_failf("setup failed"); wp07_end(); wp07_env_fini(&e); return;
    }
    if (!wp07_get_snapshot(&e, full, SNAP_CAP, &n, why, sizeof(why)) || n != 22u) {
        wp07_begin(PROBE, "capacity.setup_snapshot"); wp07_failf("%s", why); wp07_end(); wp07_env_fini(&e); return;
    }
    wp07_begin(PROBE, "capacity.count_query_null_out_cap0_ok");
    memset(&diag, 0, sizeof(diag));
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, NULL, 0u, &cap_n, &diag);
    if (err != LV_OK || cap_n != 22u) { wp07_failf("err=%d count=%u", (int)err, cap_n); }
    wp07_end();
    wp07_begin(PROBE, "capacity.null_out_nonzero_cap_internal");
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, NULL, 1u, &cap_n, &diag);
    if (err != LV_E_INTERNAL) { wp07_failf("err=%d expected LV_E_INTERNAL", (int)err); }
    wp07_end();
    wp07_begin(PROBE, "capacity.null_out_count_internal");
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, NULL, 0u, NULL, &diag);
    if (err != LV_E_INTERNAL) { wp07_failf("err=%d expected LV_E_INTERNAL", (int)err); }
    wp07_end();
    wp07_begin(PROBE, "capacity.null_loader_internal");
    err = lvmps_kernel_plugin_loaded_snapshot(NULL, NULL, 0u, &cap_n, &diag);
    if (err != LV_E_INTERNAL) { wp07_failf("err=%d expected LV_E_INTERNAL", (int)err); }
    wp07_end();
    wp07_begin(PROBE, "capacity.cap5_arena_full_fills_prefix_and_reports_total");
    memset(buf, 0xAA, sizeof(buf)); memset(&diag, 0, sizeof(diag)); cap_n = 0u;
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, buf, 5u, &cap_n, &diag);
    if (err != LV_E_ARENA_FULL || cap_n != 22u) { wp07_failf("err=%d count=%u", (int)err, cap_n); }
    {
        uint32_t i; unsigned char *tail = (unsigned char *)&buf[5]; size_t k;
        for (i = 0u; i < 5u; ++i) { if (buf[i].load_id != full[i].load_id) { wp07_failf("prefix[%u] load_id=%llu expected %llu", i, (unsigned long long)buf[i].load_id, (unsigned long long)full[i].load_id); } }
        for (k = 0u; k < sizeof(buf) - 5u * sizeof(buf[0]); ++k) { if (tail[k] != 0xAAu) { wp07_failf("wrote past cap at byte %zu", k); break; } }
        if (diag.status != LV_E_ARENA_FULL || diag.reason != LV_REASON_CAPACITY) { wp07_failf("diag status=%d reason=%u", (int)diag.status, diag.reason); }
    }
    wp07_end();
    wp07_begin(PROBE, "capacity.cap0_nonnull_out_arena_full_no_write");
    memset(buf, 0xAA, sizeof(buf)); memset(&diag, 0, sizeof(diag)); cap_n = 0u;
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, buf, 0u, &cap_n, &diag);
    if (err != LV_E_ARENA_FULL || cap_n != 22u) { wp07_failf("err=%d count=%u", (int)err, cap_n); }
    { unsigned char *p = (unsigned char *)buf; size_t k; for (k = 0u; k < sizeof(buf[0]); ++k) { if (p[k] != 0xAAu) { wp07_failf("wrote entry at cap 0"); break; } } }
    wp07_end();
    wp07_begin(PROBE, "capacity.cap21_arena_full");
    memset(&diag, 0, sizeof(diag)); cap_n = 0u;
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, buf, 21u, &cap_n, &diag);
    if (err != LV_E_ARENA_FULL || cap_n != 22u) { wp07_failf("err=%d count=%u", (int)err, cap_n); }
    wp07_end();
    wp07_begin(PROBE, "capacity.exact_cap22_ok");
    memset(buf, 0xAA, sizeof(buf)); memset(&diag, 0, sizeof(diag)); cap_n = 0u;
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, buf, 22u, &cap_n, &diag);
    if (err != LV_OK || cap_n != 22u) { wp07_failf("err=%d count=%u", (int)err, cap_n); }
    { uint32_t i; for (i = 0u; i < 22u; ++i) { if (buf[i].load_id != full[i].load_id) { wp07_failf("entry[%u] load_id differs", i); break; } } }
    wp07_end();
    wp07_begin(PROBE, "capacity.cap30_ok_only_22_written");
    memset(buf, 0xAA, sizeof(buf)); memset(&diag, 0, sizeof(diag)); cap_n = 0u;
    err = lvmps_kernel_plugin_loaded_snapshot(e.loader, buf, 30u, &cap_n, &diag);
    if (err != LV_OK || cap_n != 22u) { wp07_failf("err=%d count=%u", (int)err, cap_n); }
    { unsigned char *tail = (unsigned char *)&buf[22]; size_t k; for (k = 0u; k < 8u * sizeof(buf[0]); ++k) { if (tail[k] != 0xAAu) { wp07_failf("wrote beyond total at byte %zu", k); break; } } }
    wp07_end();
    wp07_env_fini(&e);
}

static void s_check_args(void)
{
    wp07_env e;
    lv_kernel_plugin_manifest_check rep;
    lv_diag diag;
    lv_err err;
    if (wp07_env_init(&e, 64u) != 0) { wp07_begin(PROBE, "check_args.setup"); wp07_failf("env init failed"); wp07_end(); return; }
    memset(&rep, 0, sizeof(rep)); memset(&diag, 0, sizeof(diag));
    wp07_begin(PROBE, "check_args.null_loader_internal");
    err = lvmps_kernel_plugin_manifest_check(NULL, &rep, &diag);
    if (err != LV_E_INTERNAL) { wp07_failf("err=%d expected LV_E_INTERNAL", (int)err); }
    wp07_end();
    wp07_begin(PROBE, "check_args.null_out_internal");
    err = lvmps_kernel_plugin_manifest_check(e.loader, NULL, &diag);
    if (err != LV_E_INTERNAL) { wp07_failf("err=%d expected LV_E_INTERNAL", (int)err); }
    wp07_end();
    wp07_begin(PROBE, "check_args.nonzero_report_flags_internal");
    memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep); rep.flags = 1u;
    err = lvmps_kernel_plugin_manifest_check(e.loader, &rep, &diag);
    if (err != LV_E_INTERNAL) { wp07_failf("err=%d expected LV_E_INTERNAL", (int)err); }
    wp07_end();
    wp07_begin(PROBE, "check_args.zero_struct_size_and_null_diag_accepted");
    memset(&rep, 0, sizeof(rep));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &rep, NULL);
    if (err != LV_OK) { wp07_failf("err=%d expected LV_OK (comparison completed, not ok)", (int)err); }
    if (rep.manifest_ok != 0u || rep.missing != 22u || rep.manifest_count != 25u) { wp07_failf("report ok=%u missing=%u count=%u", rep.manifest_ok, rep.missing, rep.manifest_count); }
    wp07_end();
    wp07_env_fini(&e);
}

static void s_two_loaders(void)
{
    wp07_env a, b, c, d, f;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    uint32_t n = 0u, i;
    lv_plugin_load_record rec;
    lv_diag diag;
    lv_err err;
    char why[256];
    wp07_chk_exp x;
    /* A full, B empty: one loader's records never leak into another */
    if (wp07_env_init(&a, 64u) != 0 || wp07_env_init(&b, 64u) != 0 ||
        wp07_load_required_except(&a, 0u, 0u, &n) != 0 || n != 22u) {
        wp07_begin(PROBE, "multi.setup_AB"); wp07_failf("setup failed"); wp07_end(); wp07_env_fini(&a); wp07_env_fini(&b); return;
    }
    memset(&x, 0, sizeof(x)); x.loaded = 22u; x.matched = 22u; x.ok = 1;
    wp07_expect_check("multi.loader_A_full_ok", &a, &x);
    memset(&x, 0, sizeof(x)); x.loaded = 0u; x.matched = 0u; x.missing = 22u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
    x.first_missing_id = 1u; x.first_missing_plugin = "kplug.meta_loader"; x.detail = "kplug.meta_loader";
    wp07_expect_check("multi.loader_B_empty_missing_22", &b, &x);
    wp07_begin(PROBE, "multi.loader_B_snapshot_zero");
    if (!wp07_get_snapshot(&b, snap, SNAP_CAP, &n, why, sizeof(why)) || n != 0u) { wp07_failf("B snapshot n=%u why=%s", n, why); }
    wp07_end();
    if (!wp07_get_snapshot(&a, snap, SNAP_CAP, &n, why, sizeof(why)) || n != 22u) {
        wp07_begin(PROBE, "multi.A_snapshot"); wp07_failf("A snapshot n=%u why=%s", n, why); wp07_end();
    }
    for (i = 0u; i < n; ++i) { if (snap[i].id == (uint32_t)LV_INIT_EFFECTS) { break; } }
    if (i >= n) { wp07_begin(PROBE, "multi.find_effects_in_A"); wp07_failf("effects record not found"); wp07_end(); }
    else {
        memset(&diag, 0, sizeof(diag));
        err = lvmps_plugin_loader_unload(a.loader, snap[i].load_id, &diag);
        wp07_begin(PROBE, "multi.unload_in_A_does_not_affect_B");
        if (err != LV_OK) { wp07_failf("unload err=%d", (int)err); }
        wp07_end();
        memset(&x, 0, sizeof(x)); x.loaded = 22u; x.matched = 21u; x.not_active = 1u; x.ok = 0;
        x.first_error = LV_E_NOT_READY; x.reason = LV_REASON_NOT_READY; x.detail = "kplug.effects";
        wp07_expect_check("multi.A_after_unload_not_active", &a, &x);
        memset(&x, 0, sizeof(x)); x.loaded = 0u; x.matched = 0u; x.missing = 22u; x.ok = 0;
        x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
        x.first_missing_id = 1u; x.first_missing_plugin = "kplug.meta_loader"; x.detail = "kplug.meta_loader";
        wp07_expect_check("multi.B_unchanged_by_A_unload", &b, &x);
    }
    wp07_env_fini(&a); wp07_env_fini(&b);

    /* Disjoint partition across two simultaneous loaders */
    if (wp07_env_init(&c, 64u) != 0 || wp07_env_init(&d, 64u) != 0) {
        wp07_begin(PROBE, "multi.setup_CD"); wp07_failf("env init failed"); wp07_end(); wp07_env_fini(&c); wp07_env_fini(&d); return;
    }
    wp07_begin(PROBE, "multi.disjoint_partition_loads");
    for (i = 0u; i < WP07_ORACLE_COUNT; ++i) {
        if ((wp07_oracle[i].flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) == 0u) { continue; }
        {
            wp07_env *target = wp07_oracle[i].id <= 11u ? &c : &d;
            memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
            err = wp07_load_oracle(target, &wp07_oracle[i], &rec, &diag);
            if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("%s load err=%d state=%u", wp07_oracle[i].plugin_id, (int)err, rec.state); }
        }
    }
    wp07_end();
    wp07_snap_case(&c, "multi.loader_C_snapshot_11", 11u, snap, &n);
    wp07_snap_case(&d, "multi.loader_D_snapshot_11", 11u, snap, &n);
    memset(&x, 0, sizeof(x)); x.loaded = 11u; x.matched = 11u; x.missing = 11u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
    x.first_missing_id = 12u; x.first_missing_plugin = "kplug.deps"; x.detail = "kplug.deps";
    wp07_expect_check("multi.loader_C_missing_12_to_22_first_deps", &c, &x);
    memset(&x, 0, sizeof(x)); x.loaded = 11u; x.matched = 11u; x.missing = 11u; x.ok = 0;
    x.first_error = LV_E_OUT_OF_SCOPE; x.reason = LV_REASON_MISSING_COVERAGE;
    x.first_missing_id = 1u; x.first_missing_plugin = "kplug.meta_loader"; x.detail = "kplug.meta_loader";
    wp07_expect_check("multi.loader_D_missing_1_to_11_first_meta_loader", &d, &x);
    wp07_env_fini(&c); wp07_env_fini(&d);

    /* A fresh loader after every previous wrapper was unloaded is clean */
    if (wp07_env_init(&f, 64u) != 0 || wp07_load_required_except(&f, 0u, 0u, &n) != 0 || n != 22u) {
        wp07_begin(PROBE, "multi.fresh_loader_after_unloads_ok"); wp07_failf("fresh full load failed n=%u", n); wp07_end(); wp07_env_fini(&f); return;
    }
    memset(&x, 0, sizeof(x)); x.loaded = 22u; x.matched = 22u; x.ok = 1;
    wp07_expect_check("multi.fresh_loader_after_unloads_ok", &f, &x);
    wp07_snap_case(&f, "multi.fresh_loader_snapshot_audit_22", 22u, snap, &n);
    wp07_env_fini(&f);
}

int main(void)
{
    s_empty();
    s_full();
    s_unload_reload();
    s_duplicate_active();
    s_missing();
    s_not_active();
    s_version_mismatch(0);
    s_version_mismatch(1);
    s_kind_mismatch(1);
    s_kind_mismatch(0);
    s_unlisted();
    s_null_identity();
    s_capacity_args();
    s_check_args();
    s_two_loaders();
    return wp07_finish(PROBE);
}
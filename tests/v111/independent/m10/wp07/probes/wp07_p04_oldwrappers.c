/* M10 WP-07 P04: old fourteen kernel plugin wrappers still load through the
 * real loader, export their manifest ops symbol and valid ops tables. */
#define _POSIX_C_SOURCE 200809L
#include "wp07_common.h"
#include <stdio.h>
#include <string.h>

#define PROBE "M10-WP07-P04"
#define SNAP_CAP 64u

static const char *wp07_old_name(uint32_t id)
{
    switch (id) {
    case 1u: return "meta_loader";
    case 2u: return "kernel_auth";
    case 3u: return "type_system";
    case 4u: return "decider_cic";
    case 5u: return "base_checkers";
    case 6u: return "base_types";
    case 7u: return "constraint";
    case 8u: return "boot_update";
    case 9u: return "protocol_system";
    case 10u: return "lifecycle";
    case 11u: return "slots_handover";
    case 12u: return "deps";
    case 13u: return "control";
    case 23u: return "resource";
    default: return "unknown";
    }
}

static int wp07_is_old(uint32_t id)
{
    return (id >= 1u && id <= 13u) || id == 23u;
}

static void wp07_validate_old_ops(uint32_t id, const void *primary)
{
    switch (id) {
    case 1u: {
        const lv_meta_loader_ops *o = (const lv_meta_loader_ops *)primary;
        if (o == NULL) { wp07_failf("meta_loader ops NULL"); }
        else if (o->api_version != LVMPS_META_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) ||
                 o->load_user == NULL || o->get_user == NULL || o->unload_user == NULL) { wp07_failf("meta_loader ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 2u: {
        const lv_kernel_auth_ops *o = (const lv_kernel_auth_ops *)primary;
        if (o == NULL) { wp07_failf("kernel_auth ops NULL"); }
        else if (o->api_version != LVMPS_KERNEL_AUTH_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) || o->bind == NULL) { wp07_failf("kernel_auth ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 3u: {
        const lv_type_system_ops *o = (const lv_type_system_ops *)primary;
        if (o == NULL) { wp07_failf("type_system ops NULL"); }
        else if (o->api_version != LVMPS_TYPE_SYSTEM_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("type_system ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 4u: {
        const lv_decider *o = (const lv_decider *)primary;
        if (o == NULL) { wp07_failf("decider NULL"); }
        else {
            if (o->api_version != LVMPS_DECIDER_API_VERSION) { wp07_failf("decider api=%u", o->api_version); }
            if (o->judge_kind != (uint32_t)LV_JUDGE_TYPE) { wp07_failf("decider judge_kind=%u expected TYPE", o->judge_kind); }
            if (o->id == NULL || o->id[0] == '\0') { wp07_failf("decider id empty"); }
            else if (o->id_hash != wp07_fnv1a64(o->id, strlen(o->id))) { wp07_failf("decider id_hash mismatch"); }
            if (o->version == 0u || o->decide == NULL) { wp07_failf("decider version/decide invalid"); }
        }
        break;
    }
    case 5u: {
        const lv_base_checkers_ops *o = (const lv_base_checkers_ops *)primary;
        if (o == NULL) { wp07_failf("base_checkers ops NULL"); }
        else if (o->api_version != LVMPS_INITIAL_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) || o->install == NULL) { wp07_failf("base_checkers ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 6u: {
        const lv_base_types_ops *o = (const lv_base_types_ops *)primary;
        if (o == NULL) { wp07_failf("base_types ops NULL"); }
        else if (o->api_version != LVMPS_INITIAL_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) || o->install == NULL) { wp07_failf("base_types ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 7u: {
        const lv_constraint_ops *o = (const lv_constraint_ops *)primary;
        if (o == NULL) { wp07_failf("constraint ops NULL"); }
        else if (o->api_version != LVMPS_CONSTRAINT_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("constraint ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 8u: {
        const lv_update_ops *o = (const lv_update_ops *)primary;
        if (o == NULL) { wp07_failf("boot_update ops NULL"); }
        else if (o->api_version != LVMPS_UPDATE_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) || o->open == NULL || o->close == NULL) { wp07_failf("boot_update ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 9u: {
        const lv_protocol_system_ops *o = (const lv_protocol_system_ops *)primary;
        if (o == NULL) { wp07_failf("protocol_system ops NULL"); }
        else if (o->api_version != LVMPS_PROTOCOL_SYSTEM_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("protocol_system ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 10u: {
        const lv_lifecycle_ops *o = (const lv_lifecycle_ops *)primary;
        if (o == NULL) { wp07_failf("lifecycle ops NULL"); }
        else if (o->api_version != LVMPS_LIFECYCLE_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("lifecycle ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 11u: {
        const lv_slots_ops *o = (const lv_slots_ops *)primary;
        if (o == NULL) { wp07_failf("slots ops NULL"); }
        else if (o->api_version != LVMPS_SLOTS_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("slots ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 12u: {
        const lv_deps_ops *o = (const lv_deps_ops *)primary;
        if (o == NULL) { wp07_failf("deps ops NULL"); }
        else if (o->api_version != LVMPS_DEPS_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("deps ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 13u: {
        const lv_control_ops *o = (const lv_control_ops *)primary;
        if (o == NULL) { wp07_failf("control ops NULL"); }
        else if (o->api_version != LVMPS_CONTROL_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("control ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    case 23u: {
        const lv_ownership_ops *o = (const lv_ownership_ops *)primary;
        if (o == NULL) { wp07_failf("ownership ops NULL"); }
        else if (o->api_version != LVMPS_OWNERSHIP_API_VERSION || o->struct_size != (uint32_t)sizeof(*o)) { wp07_failf("ownership ops api=%u struct=%u", o->api_version, o->struct_size); }
        break;
    }
    default:
        wp07_failf("not an old wrapper id %u", id);
        break;
    }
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

int main(void)
{
    wp07_env e;
    lv_plugin_load_record rec;
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    lv_kernel_plugin_manifest_check rep;
    lv_diag diag;
    uint32_t id, loaded = 0u, i;
    char cname[192], why[256] = "";
    lv_err err;

    if (wp07_env_init(&e, 64u) != 0) { wp07_begin(PROBE, "old.env_init"); wp07_failf("env init failed"); wp07_end(); return wp07_finish(PROBE); }
    for (id = 1u; id <= 25u; ++id) {
        const wp07_oracle_entry *o;
        uint64_t lid;
        void *p = NULL;
        typedef const void *(*entry_fn)(void);
        entry_fn fn = NULL;
        const void *ops;
        if (!wp07_is_old(id)) { continue; }
        o = &wp07_oracle[id - 1u];
        memset(&rec, 0, sizeof(rec)); memset(&diag, 0, sizeof(diag));
        err = wp07_load_oracle(&e, o, &rec, &diag);
        (void)snprintf(cname, sizeof(cname), "old.%s.load_active", wp07_old_name(id));
        wp07_begin(PROBE, cname);
        if (err != LV_OK) { wp07_failf("%s load err=%d detail=%s", o->plugin_id, (int)err, diag.detail ? diag.detail : "(null)"); }
        else {
            if (rec.state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("state=%u", rec.state); }
            if (rec.plugin_id == NULL || strcmp(rec.plugin_id, o->plugin_id) != 0) { wp07_failf("plugin_id=%s", rec.plugin_id ? rec.plugin_id : "(null)"); }
            if (rec.plugin_version != 1u || rec.plugin_id_hash != o->plugin_id_hash) { wp07_failf("version/hash mismatch"); }
            if (!wp07_cell_nonzero(&rec.cell)) { wp07_failf("zero cell"); }
            loaded += 1u;
        }
        wp07_notef("load_id=%llu state=ACTIVE", (unsigned long long)rec.load_id);
        wp07_end();

        (void)snprintf(cname, sizeof(cname), "old.%s.resolve_ops_valid", wp07_old_name(id));
        wp07_begin(PROBE, cname);
        lid = rec.load_id;
        err = lvmps_plugin_loader_resolve(e.loader, lid, o->ops_symbol, &p);
        if (err != LV_OK || p == NULL) { wp07_failf("resolve %s err=%d ptr=%p", o->ops_symbol, (int)err, p); }
        else {
            memcpy(&fn, &p, sizeof(fn));
            ops = fn();
            if (ops == NULL) { wp07_failf("%s returned NULL", o->ops_symbol); }
            else { (void)wp07_validate_old_ops(id, ops); }
        }
        wp07_notef("%s resolved", o->ops_symbol);
        wp07_end();
    }

    wp07_begin(PROBE, "old.all_14_wrappers_loaded_active");
    if (loaded != 14u) { wp07_failf("loaded=%u expected 14", loaded); }
    wp07_notef("old_loaded=%u", loaded);
    wp07_end();

    wp07_begin(PROBE, "old.snapshot_audit_14_records");
    {
        uint32_t sn = 0u;
        lv_kernel_plugin_loaded_entry snap2[SNAP_CAP];
        memset(snap2, 0, sizeof(snap2));
        if (!wp07_get_snapshot(&e, snap2, SNAP_CAP, &sn, why, sizeof(why))) { wp07_failf("snapshot/audit: %s", why); }
        else if (sn != 14u) { wp07_failf("snapshot records=%u expected 14", sn); }
        else {
            for (i = 0u; i < sn; ++i) {
                if (snap2[i].state != (uint32_t)LV_PLUGIN_ACTIVE || snap2[i].manifest_matches != 1u || snap2[i].flags != 0u) {
                    wp07_failf("snapshot[%u] id=%u state=%u match=%u flags=0x%x", i, snap2[i].id, snap2[i].state, snap2[i].manifest_matches, snap2[i].flags);
                }
            }
        }
        wp07_notef("records=%u", sn);
    }
    wp07_end();

    memset(&rep, 0, sizeof(rep)); rep.struct_size = (uint32_t)sizeof(rep); memset(&diag, 0, sizeof(diag));
    err = lvmps_kernel_plugin_manifest_check(e.loader, &rep, &diag);
    wp07_begin(PROBE, "old.manifest_check_old14_counts_missing_new9");
    if (err != LV_OK) { wp07_failf("check err=%d", (int)err); }
    if (rep.manifest_ok != 0u) { wp07_failf("manifest_ok=%u expected 0 with new 9 missing", rep.manifest_ok); }
    if (rep.loaded_count != 14u) { wp07_failf("loaded_count=%u expected 14", rep.loaded_count); }
    if (rep.matched != 13u) { wp07_failf("matched=%u expected 13 (resource not REQUIRED)", rep.matched); }
    if (rep.missing != 9u) { wp07_failf("missing=%u expected 9", rep.missing); }
    if (rep.not_active != 0u || rep.mismatched != 0u || rep.unlisted != 0u || rep.duplicate != 0u || rep.optional_loaded != 0u) {
        wp07_failf("unexpected counters not_active=%u mismatched=%u unlisted=%u duplicate=%u optional=%u", rep.not_active, rep.mismatched, rep.unlisted, rep.duplicate, rep.optional_loaded);
    }
    if (rep.first_missing_id != 14u || rep.first_missing_plugin == NULL || strcmp(rep.first_missing_plugin, "kplug.effects") != 0) {
        wp07_failf("first_missing id=%u plugin=%s", rep.first_missing_id, rep.first_missing_plugin ? rep.first_missing_plugin : "(null)");
    }
    if (rep.first_error != LV_E_OUT_OF_SCOPE || rep.reason != LV_REASON_MISSING_COVERAGE) { wp07_failf("first_error=%d reason=%u", (int)rep.first_error, (uint32_t)rep.reason); }
    wp07_notef("loaded=%u matched=%u missing=%u first_missing=%s", rep.loaded_count, rep.matched, rep.missing, rep.first_missing_plugin ? rep.first_missing_plugin : "(null)");
    wp07_end();

    (void)snap;
    wp07_env_fini(&e);
    return wp07_finish(PROBE);
}
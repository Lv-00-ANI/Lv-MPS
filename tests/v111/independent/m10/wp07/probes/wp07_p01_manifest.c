/* M10 WP-07 P01: declared kernel plugin manifest oracle (public ABI). */
#define _POSIX_C_SOURCE 200809L
#include "wp07_common.h"
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define PROBE "M10-WP07-P01"

static int dep_is_known(uint32_t id)
{
    uint32_t i;
    for (i = 0u; i < WP07_ORACLE_COUNT; ++i) {
        if (wp07_oracle[i].id == id) { return 1; }
    }
    return 0;
}

static int dep_set_equal(const uint32_t *a, uint32_t an, const uint32_t *b, uint32_t bn)
{
    uint32_t i, j;
    if (an != bn) { return 0; }
    for (i = 0u; i < an; ++i) {
        int found = 0;
        for (j = 0u; j < bn; ++j) { if (b[j] == a[i]) { found = 1; break; } }
        if (!found) { return 0; }
    }
    return 1;
}

static int has_dup(const uint32_t *a, uint32_t n)
{
    uint32_t i, j;
    for (i = 0u; i < n; ++i) {
        for (j = i + 1u; j < n; ++j) { if (a[i] == a[j]) { return 1; } }
    }
    return 0;
}

static const lv_kernel_plugin_manifest_entry *by_id(
    const lv_kernel_plugin_manifest_entry *m, uint32_t n, uint32_t id)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) { if (m[i].id == id) { return &m[i]; } }
    return NULL;
}

int main(void)
{
    const lv_kernel_plugin_manifest_entry *m = NULL;
    uint32_t n = 0u, i, j;
    lv_err err;
    const lv_initial_material_desc *cat = NULL;
    uint32_t cat_n = 0u;
    char path[1400];

    /* --- API surface --- */
    err = lvmps_kernel_plugin_manifest(NULL, &n); n = 0u;
    wp07_begin(PROBE, "api.null_out_entries");
    if (err != LV_E_INTERNAL) { wp07_failf("expected LV_E_INTERNAL, got %d", (int)err); }
    wp07_end();
    err = lvmps_kernel_plugin_manifest(&m, NULL); m = NULL;
    wp07_begin(PROBE, "api.null_out_count");
    if (err != LV_E_INTERNAL) { wp07_failf("expected LV_E_INTERNAL, got %d", (int)err); }
    wp07_end();
    err = lvmps_kernel_plugin_manifest(NULL, NULL);
    wp07_begin(PROBE, "api.both_null");
    if (err != LV_E_INTERNAL) { wp07_failf("expected LV_E_INTERNAL, got %d", (int)err); }
    wp07_end();
    err = lvmps_kernel_plugin_manifest(&m, &n);
    wp07_begin(PROBE, "api.valid");
    if (err != LV_OK || m == NULL) { wp07_failf("expected LV_OK/non-null, got %d", (int)err); }
    if (n != 25u) { wp07_failf("count=%u expected 25", n); }
    wp07_notef("manifest_count=%u", n);
    wp07_end();
    if (m == NULL || n == 0u) { return wp07_finish(PROBE); }

    /* --- table-wide invariants --- */
    wp07_begin(PROBE, "table.canonical_ids_1_to_25");
    if (n != WP07_ORACLE_COUNT) { wp07_failf("count=%u expected %u", n, WP07_ORACLE_COUNT); }
    for (i = 0u; i < n && i < WP07_ORACLE_COUNT; ++i) {
        if (m[i].id != wp07_oracle[i].id) {
            wp07_failf("entry[%u].id=%u expected %u", i, m[i].id, wp07_oracle[i].id);
        }
    }
    wp07_end();

    wp07_begin(PROBE, "table.struct_size_and_unique_artifacts");
    for (i = 0u; i < n; ++i) {
        if (m[i].struct_size != (uint32_t)sizeof(m[i])) {
            wp07_failf("entry[%u] struct_size=%u", i, m[i].struct_size);
        }
        if (m[i].artifact_name == NULL || m[i].artifact_name[0] == '\0') {
            wp07_failf("entry[%u] empty artifact", i);
        }
        for (j = i + 1u; j < n; ++j) {
            if (m[i].artifact_name != NULL && m[j].artifact_name != NULL &&
                strcmp(m[i].artifact_name, m[j].artifact_name) == 0) {
                wp07_failf("duplicate artifact %s", m[i].artifact_name);
            }
            if (m[i].id == m[j].id) { wp07_failf("duplicate id %u", m[i].id); }
        }
    }
    wp07_end();

    /* --- per-entry independent oracle comparison --- */
    for (i = 0u; i < WP07_ORACLE_COUNT; ++i) {
        const wp07_oracle_entry *o = &wp07_oracle[i];
        const lv_kernel_plugin_manifest_entry *e =
            (i < n) ? &m[i] : NULL;
        char cname[192];
        int is_decl_only;

        (void)snprintf(cname, sizeof(cname), "%s.identity", o->plugin_id);
        wp07_begin(PROBE, cname);
        if (e == NULL) {
            wp07_failf("entry missing");
        } else {
            if (e->struct_size != (uint32_t)sizeof(*e)) { wp07_failf("struct_size=%u", e->struct_size); }
            if (e->id != o->id) { wp07_failf("id=%u expected %u", e->id, o->id); }
            if (e->plugin_id == NULL || strcmp(e->plugin_id, o->plugin_id) != 0) {
                wp07_failf("plugin_id=%s expected %s", e->plugin_id ? e->plugin_id : "(null)", o->plugin_id);
            }
            if (e->plugin_id_hash != wp07_fnv1a64(o->plugin_id, strlen(o->plugin_id)) ||
                e->plugin_id_hash != o->plugin_id_hash) {
                wp07_failf("hash=0x%llx oracle=0x%llx",
                           (unsigned long long)e->plugin_id_hash,
                           (unsigned long long)o->plugin_id_hash);
            }
            if (e->expected_version != 1u) { wp07_failf("expected_version=%u", e->expected_version); }
            if (e->artifact_name == NULL || strcmp(e->artifact_name, o->artifact) != 0) {
                wp07_failf("artifact=%s expected %s", e->artifact_name ? e->artifact_name : "(null)", o->artifact);
            }
        }
        wp07_end();

        (void)snprintf(cname, sizeof(cname), "%s.class_flags_ops", o->plugin_id);
        wp07_begin(PROBE, cname);
        if (e == NULL) {
            wp07_failf("entry missing");
        } else {
            if (e->plugin_class != o->plugin_class) {
                wp07_failf("class=%u expected %u", e->plugin_class, o->plugin_class);
            }
            if (e->flags != o->flags) {
                wp07_failf("flags=0x%x expected 0x%x", e->flags, o->flags);
            }
            if ((e->flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_RESERVED_MASK) != 0u) {
                wp07_failf("reserved flag bits 0x%x", e->flags);
            }
            if (o->ops_symbol == NULL) {
                if (e->ops_symbol != NULL) { wp07_failf("ops_symbol=%s expected NULL", e->ops_symbol); }
            } else if (e->ops_symbol == NULL || strcmp(e->ops_symbol, o->ops_symbol) != 0) {
                wp07_failf("ops_symbol=%s expected %s", e->ops_symbol ? e->ops_symbol : "(null)", o->ops_symbol);
            }
        }
        wp07_notef("class=%u flags=0x%x ops=%s", o->plugin_class, o->flags,
                   o->ops_symbol != NULL ? o->ops_symbol : "(null)");
        wp07_end();

        (void)snprintf(cname, sizeof(cname), "%s.depends_on_order", o->plugin_id);
        wp07_begin(PROBE, cname);
        if (e == NULL) {
            wp07_failf("entry missing");
        } else {
            if (e->dependency_count > 0u && e->depends_on == NULL) {
                wp07_failf("dependency_count=%u with NULL depends_on", e->dependency_count);
            }
            if (e->dependency_count == 0u && e->depends_on != NULL) {
                /* non-NULL pointer with zero count is harmless but unexpected; no failure */
            }
            if (has_dup(e->depends_on, e->dependency_count)) {
                wp07_failf("duplicate dependency id");
            }
            for (j = 0u; j < e->dependency_count; ++j) {
                uint32_t d = e->depends_on[j];
                if (!dep_is_known(d)) { wp07_failf("unknown dependency id %u", d); }
                if (d >= e->id) {
                    wp07_failf("dependency id %u is not earlier than entry id %u", d, e->id);
                }
            }
        }
        wp07_notef("deps=%u", e != NULL ? e->dependency_count : 0u);
        wp07_end();

        is_decl_only = (o->id == (uint32_t)LV_INIT_SCHEDULER);
        if (o->flags == WP07_REQ_AVAIL || o->flags == LV_KPLUG_MANIFEST_FLAG_AVAILABLE || is_decl_only) {
            (void)snprintf(path, sizeof(path), "%s/%s", wp07_kplug_dir(), o->artifact);
            if (o->id == (uint32_t)LV_INIT_SCHEDULER ||
                o->id == (uint32_t)LV_INIT_VERIFY_HOOKS) {
                (void)snprintf(cname, sizeof(cname), "%s.artifact_absent", o->plugin_id);
                wp07_begin(PROBE, cname);
                if (access(path, F_OK) == 0) { wp07_failf("declaration-only artifact unexpectedly present: %s", path); }
                wp07_notef("absent=%s", o->artifact);
                wp07_end();
            } else {
                (void)snprintf(cname, sizeof(cname), "%s.artifact_present", o->plugin_id);
                wp07_begin(PROBE, cname);
                if (access(path, R_OK) != 0) { wp07_failf("missing readable artifact %s", path); }
                wp07_notef("%s", o->artifact);
                wp07_end();
            }
        }
    }

    /* --- flag summary --- */
    wp07_begin(PROBE, "flags.summary_22_req_avail_1_avail_only_1_decl_1_optional");
    {
        uint32_t req = 0u, req_avail = 0u, avail_only = 0u, decl_only = 0u, opt = 0u, other = 0u;
        for (i = 0u; i < n; ++i) {
            uint32_t f = m[i].flags;
            if (f == WP07_REQ_AVAIL) { req_avail += 1u; }
            else if (f == (uint32_t)LV_KPLUG_MANIFEST_FLAG_AVAILABLE) { avail_only += 1u; }
            else if (f == (uint32_t)LV_KPLUG_MANIFEST_FLAG_NONE) { decl_only += 1u; }
            else if (f == (uint32_t)LV_KPLUG_MANIFEST_FLAG_OPTIONAL) { opt += 1u; }
            else { other += 1u; }
            if ((f & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u) { req += 1u; }
        }
        if (req_avail != 22u) { wp07_failf("REQUIRED|AVAILABLE=%u expected 22", req_avail); }
        if (avail_only != 1u) { wp07_failf("AVAILABLE-only=%u expected 1 (resource)", avail_only); }
        if (decl_only != 1u) { wp07_failf("declaration-only=%u expected 1 (scheduler)", decl_only); }
        if (opt != 1u) { wp07_failf("OPTIONAL=%u expected 1 (verify_hooks)", opt); }
        if (other != 0u) { wp07_failf("unexpected flag combination count=%u", other); }
        if (req != 22u) { wp07_failf("REQUIRED count=%u expected 22", req); }
        wp07_notef("REQUIRED|AVAILABLE=%u AVAILABLE-only=%u declared-only=%u OPTIONAL=%u",
                   req_avail, avail_only, decl_only, opt);
    }
    wp07_end();

    wp07_begin(PROBE, "flags.resource_available_only_not_required");
    {
        const lv_kernel_plugin_manifest_entry *e = by_id(m, n, (uint32_t)LV_INIT_RESOURCE);
        if (e == NULL) { wp07_failf("kplug.resource missing"); }
        else if ((e->flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u ||
                 (e->flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_AVAILABLE) == 0u) {
            wp07_failf("resource flags=0x%x", e->flags);
        }
    }
    wp07_end();

    wp07_begin(PROBE, "flags.verify_hooks_optional_not_required");
    {
        const lv_kernel_plugin_manifest_entry *e = by_id(m, n, (uint32_t)LV_INIT_VERIFY_HOOKS);
        if (e == NULL) { wp07_failf("kplug.verify_hooks missing"); }
        else if ((e->flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_OPTIONAL) == 0u ||
                 (e->flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) != 0u) {
            wp07_failf("verify_hooks flags=0x%x", e->flags);
        }
    }
    wp07_end();

    wp07_begin(PROBE, "flags.scheduler_declared_only");
    {
        const lv_kernel_plugin_manifest_entry *e = by_id(m, n, (uint32_t)LV_INIT_SCHEDULER);
        if (e == NULL) { wp07_failf("kplug.scheduler missing"); }
        else if (e->flags != 0u) { wp07_failf("scheduler flags=0x%x expected 0", e->flags); }
    }
    wp07_end();

    /* --- initial catalogue (M1 semantics unchanged) --- */
    err = lvmps_initial_catalog(&cat, &cat_n);
    wp07_begin(PROBE, "catalog.m1_catalogue_unchanged_8_entries");
    if (err != LV_OK || cat == NULL) { wp07_failf("lvmps_initial_catalog err=%d", (int)err); }
    else {
        if (cat_n != 8u) { wp07_failf("catalog count=%u expected 8", cat_n); }
        for (i = 0u; i < cat_n && i < 8u; ++i) {
            if (cat[i].id != i + 1u) { wp07_failf("catalog[%u].id=%u", i, cat[i].id); }
            if (i < 7u) {
                if (cat[i].required != 1u || cat[i].available != 1u) {
                    wp07_failf("catalog id %u required=%u available=%u", cat[i].id, cat[i].required, cat[i].available);
                }
            } else if (cat[i].required != 0u || cat[i].available != 0u) {
                wp07_failf("boot_update must remain reserved (required=%u available=%u)", cat[i].required, cat[i].available);
            }
        }
    }
    wp07_end();

    wp07_begin(PROBE, "catalog.initial_seven_dependencies_equal_manifest");
    if (cat != NULL && cat_n >= 8u) {
        for (i = 0u; i < 7u; ++i) {
            const lv_kernel_plugin_manifest_entry *e = by_id(m, n, cat[i].id);
            if (e == NULL) { wp07_failf("catalog id %u missing in manifest", cat[i].id); continue; }
            if (!dep_set_equal(e->depends_on, e->dependency_count,
                               cat[i].depends_on, cat[i].dependency_count)) {
                wp07_failf("id %u (%s) manifest deps count=%u differ from M1 catalogue count=%u",
                           e->id, e->plugin_id, e->dependency_count, cat[i].dependency_count);
            }
            if (e->ops_symbol == NULL || cat[i].ops_symbol == NULL ||
                strcmp(e->ops_symbol, cat[i].ops_symbol) != 0) {
                wp07_failf("id %u ops_symbol differs from catalogue", e->id);
            }
        }
    } else {
        wp07_failf("catalogue unavailable");
    }
    wp07_end();

    /* --- kplug directory contains exactly the 23 available wrappers --- */
    wp07_begin(PROBE, "artifacts.kplug_dir_exactly_23_so");
    {
        DIR *d = opendir(wp07_kplug_dir());
        struct dirent *de;
        uint32_t so_count = 0u;
        if (d == NULL) { wp07_failf("cannot open kplug dir %s", wp07_kplug_dir()); }
        else {
            while ((de = readdir(d)) != NULL) {
                size_t len = strlen(de->d_name);
                if (len > 3u && strcmp(de->d_name + len - 3u, ".so") == 0) { so_count += 1u; }
            }
            closedir(d);
            if (so_count != 23u) { wp07_failf("kplug dir has %u .so, expected 23", so_count); }
            wp07_notef("so_count=%u", so_count);
        }
    }
    wp07_end();

    wp07_begin(PROBE, "artifacts.bridge_and_bridge_python_share_bridge_symbol");
    {
        const lv_kernel_plugin_manifest_entry *b = by_id(m, n, (uint32_t)LV_INIT_BRIDGE);
        const lv_kernel_plugin_manifest_entry *bp = by_id(m, n, (uint32_t)LV_INIT_BRIDGE_PYTHON);
        if (b == NULL || bp == NULL || b->ops_symbol == NULL || bp->ops_symbol == NULL) {
            wp07_failf("bridge entries/symbol missing");
        } else if (strcmp(b->ops_symbol, LVMPS_BRIDGE_SYMBOL) != 0 ||
                   strcmp(bp->ops_symbol, LVMPS_BRIDGE_SYMBOL) != 0) {
            wp07_failf("bridge ops symbols are not both LVMPS_BRIDGE_SYMBOL");
        }
    }
    wp07_end();

    wp07_begin(PROBE, "artifacts.effects_manifest_symbol_is_effect_ops");
    {
        const lv_kernel_plugin_manifest_entry *e = by_id(m, n, (uint32_t)LV_INIT_EFFECTS);
        if (e == NULL || e->ops_symbol == NULL ||
            strcmp(e->ops_symbol, LVMPS_EFFECT_OPS_SYMBOL) != 0) {
            wp07_failf("effects manifest ops_symbol is not LVMPS_EFFECT_OPS_SYMBOL");
        }
    }
    wp07_end();

    return wp07_finish(PROBE);
}
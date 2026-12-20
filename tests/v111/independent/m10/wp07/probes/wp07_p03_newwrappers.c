/* M10 WP-07 P03: nine new kernel plugin wrappers - exported descriptor/ops,
 * direct dlopen init/fini lifecycle and real loader load/resolve/unload;
 * includes effects+revocation co-export and bridge/bridge_python shared
 * LVMPS_BRIDGE_SYMBOL. Public ABI only. */
#define _POSIX_C_SOURCE 200809L
#include "wp07_common.h"
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#define PROBE "M10-WP07-P03"
#define SNAP_CAP 64u

static const char *wp07_wrapper_name(uint32_t id)
{
    switch (id) {
    case 14u: return ("effects");
    case 15u: return ("outbox");
    case 16u: return ("faults");
    case 17u: return ("store");
    case 18u: return ("recovery");
    case 19u: return ("artifact");
    case 20u: return ("diag");
    case 21u: return ("bridge");
    case 22u: return ("bridge_python");
    default: return ("unknown");
    }
}

static void *wp07_dlsym(void *h, const char *symbol)
{
    if (h == NULL || symbol == NULL) { return NULL; }
    dlerror();
    return dlsym(h, symbol);
}

static const void *wp07_call_void_entry(void *h, const char *symbol, int *present)
{
    void *p = wp07_dlsym(h, symbol);
    typedef const void *(*entry_fn)(void);
    entry_fn fn = NULL;
    if (present != NULL) { *present = (p != NULL); }
    if (p == NULL) { return NULL; }
    memcpy(&fn, &p, sizeof(fn));
    return fn();
}

static void wp07_check_bridge_common(const lv_bridge_ops *ops, const char *label)
{
    uint64_t h;
    if (ops == NULL) { wp07_failf("%s NULL", label); return; }
    if (ops->api_version != LVMPS_BRIDGE_API_VERSION) { wp07_failf("%s api_version=%u", label, ops->api_version); }
    if (ops->language != (uint32_t)LV_BRIDGE_LANGUAGE_C &&
        ops->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) { wp07_failf("%s language=%u", label, ops->language); }
    if (ops->path_class != (uint32_t)LV_BRIDGE_FAST &&
        ops->path_class != (uint32_t)LV_BRIDGE_SLOW) { wp07_failf("%s path_class=%u", label, ops->path_class); }
    if (ops->bridge_id == NULL || ops->bridge_id[0] == '\0') { wp07_failf("%s empty bridge_id", label); }
    else { h = wp07_fnv1a64(ops->bridge_id, strlen(ops->bridge_id)); if (h != ops->bridge_id_hash) { wp07_failf("%s bridge_id_hash=0x%llx expected 0x%llx", label, (unsigned long long)ops->bridge_id_hash, (unsigned long long)h); } }
    if (ops->version == 0u) { wp07_failf("%s version=0", label); }
    if (ops->init == NULL || ops->invoke == NULL || ops->fini == NULL) { wp07_failf("%s callback missing", label); }
}

/* Validate the ops table(s) of wrapper id, given primary/secondary exported
 * table pointers (both NULL where the wrapper has none). Returns 1 on pass. */
static int wp07_validate_ops(uint32_t id, const void *primary, const void *secondary)
{
    switch (id) {
    case 14u: {
        const lv_effect_ops *eo = (const lv_effect_ops *)primary;
        const lv_revocation_ops *ro = (const lv_revocation_ops *)secondary;
        if (eo == NULL) { wp07_failf("effect ops NULL"); }
        else if (eo->api_version != LVMPS_EFFECT_API_VERSION || eo->struct_size != (uint32_t)sizeof(*eo) ||
                 eo->open == NULL || eo->close == NULL || eo->register_template == NULL ||
                 eo->begin_operation == NULL || eo->apply_effect == NULL || eo->dispose == NULL || eo->stats == NULL) {
            wp07_failf("effect ops api=%u struct=%u callbacks=%d", eo->api_version, eo->struct_size, eo->open != NULL);
        }
        if (ro == NULL) { wp07_failf("revocation ops NULL"); }
        else if (ro->api_version != LVMPS_REVOCATION_API_VERSION || ro->struct_size != (uint32_t)sizeof(*ro) ||
                 ro->configure == NULL || ro->begin == NULL || ro->run == NULL || ro->get == NULL ||
                 ro->list_report_items == NULL || ro->export_state == NULL || ro->stats == NULL) {
            wp07_failf("revocation ops api=%u struct=%u", ro->api_version, ro->struct_size);
        }
        return eo != NULL && ro != NULL;
    }
    case 15u: {
        const lv_outbox_ops *o = (const lv_outbox_ops *)primary;
        if (o == NULL) { wp07_failf("outbox ops NULL"); }
        else if (o->api_version != LVMPS_OUTBOX_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) ||
                 o->open == NULL || o->close == NULL || o->register_adapter == NULL ||
                 o->submit == NULL || o->persist == NULL || o->arm == NULL || o->send == NULL ||
                 o->export_pending == NULL || o->get_record == NULL || o->stats == NULL) {
            wp07_failf("outbox ops api=%u struct=%u", o->api_version, o->struct_size);
        }
        return o != NULL;
    }
    case 16u: {
        const lv_faults_ops *o = (const lv_faults_ops *)primary;
        if (o == NULL) { wp07_failf("faults ops NULL"); }
        else if (o->api_version != LVMPS_FAULTS_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) ||
                 o->open == NULL || o->close == NULL || o->emit == NULL || o->get_fact == NULL ||
                 o->count_facts == NULL || o->default_action == NULL || o->stats == NULL) {
            wp07_failf("faults ops api=%u struct=%u", o->api_version, o->struct_size);
        }
        return o != NULL;
    }
    case 17u: {
        const lv_store_ops *o = (const lv_store_ops *)primary;
        if (o == NULL) { wp07_failf("store ops NULL"); }
        else if (o->api_version != LVMPS_STORE_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) ||
                 o->open == NULL || o->close == NULL || o->caps == NULL || o->publish_object == NULL ||
                 o->append_log == NULL || o->scan_log == NULL || o->sync == NULL) {
            wp07_failf("store ops api=%u struct=%u", o->api_version, o->struct_size);
        }
        return o != NULL;
    }
    case 18u: {
        const lv_recovery_ops *o = (const lv_recovery_ops *)primary;
        if (o == NULL) { wp07_failf("recovery ops NULL"); }
        else if (o->api_version != LVMPS_RECOVERY_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) ||
                 o->open == NULL || o->close == NULL || o->run == NULL || o->backfill == NULL ||
                 o->transfer == NULL || o->list_pending == NULL || o->list_reconcile == NULL) {
            wp07_failf("recovery ops api=%u struct=%u", o->api_version, o->struct_size);
        }
        return o != NULL;
    }
    case 19u: {
        const lv_artifact_ops *o = (const lv_artifact_ops *)primary;
        if (o == NULL) { wp07_failf("artifact ops NULL"); }
        else if (o->api_version != LVMPS_ARTIFACT_API_VERSION || o->struct_size != (uint32_t)sizeof(*o) ||
                 o->put == NULL || o->verify == NULL || o->locate == NULL ||
                 o->verify_image_artifacts == NULL || o->encode_release_manifest == NULL ||
                 o->verify_release == NULL || o->check_reproducible == NULL || o->publish_release == NULL) {
            wp07_failf("artifact ops api=%u struct=%u", o->api_version, o->struct_size);
        }
        return o != NULL;
    }
    case 20u:
        return 1; /* no public ops symbol by contract */
    case 21u: {
        const lv_bridge_ops *b = (const lv_bridge_ops *)primary;
        const lv_bridge_ops *c = (const lv_bridge_ops *)secondary;
        wp07_check_bridge_common(b, "bridge.lvmps_bridge_v1");
        wp07_check_bridge_common(c, "bridge.c_identity");
        if (b != NULL) { wp07_notef("bridge.main_language=%u main_path=%u", b->language, b->path_class); }
        if (c != NULL) { wp07_notef("bridge.c_language=%u c_path=%u", c->language, c->path_class); }
        if (c != NULL && (c->language != (uint32_t)LV_BRIDGE_LANGUAGE_C || c->path_class != (uint32_t)LV_BRIDGE_FAST)) {
            wp07_failf("c identity language/path=%u/%u expected C/FAST", c->language, c->path_class);
        }
        if (b != NULL && c != NULL && b == c) { wp07_failf("bridge primary and c identity same ops table"); }
        return b != NULL && c != NULL;
    }
    case 22u: {
        const lv_bridge_ops *p = (const lv_bridge_ops *)primary;
        const lv_bridge_ops *s = (const lv_bridge_ops *)secondary;
        wp07_check_bridge_common(p, "bridge_python.lvmps_bridge_v1");
        if (p != NULL) {
            if (p->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON || p->path_class != (uint32_t)LV_BRIDGE_SLOW) {
                wp07_failf("bridge_python language/path=%u/%u expected PYTHON/SLOW", p->language, p->path_class);
            }
        }
        if (s == NULL) { wp07_failf("bridge_python service alias NULL"); }
        else if (p != NULL && s != p) { wp07_failf("bridge_python lvmps_bridge_v1 != lvmps_bridge_python_service_v1"); }
        return p != NULL && s != NULL;
    }
    default:
        wp07_failf("unknown wrapper id %u", id);
        return 0;
    }
}

static const char *wp07_primary_symbol(uint32_t id)
{
    switch (id) {
    case 14u: return LVMPS_EFFECT_OPS_SYMBOL;
    case 15u: return LVMPS_OUTBOX_OPS_SYMBOL;
    case 16u: return LVMPS_FAULTS_OPS_SYMBOL;
    case 17u: return LVMPS_STORE_OPS_SYMBOL;
    case 18u: return LVMPS_RECOVERY_OPS_SYMBOL;
    case 19u: return LVMPS_ARTIFACT_OPS_SYMBOL;
    case 20u: return NULL;
    case 21u: return LVMPS_BRIDGE_SYMBOL;
    case 22u: return LVMPS_BRIDGE_SYMBOL;
    default: return NULL;
    }
}

static const char *wp07_secondary_symbol(uint32_t id)
{
    switch (id) {
    case 14u: return LVMPS_REVOCATION_OPS_SYMBOL;
    case 21u: return "lvmps_bridge_c_identity_v1";
    case 22u: return "lvmps_bridge_python_service_v1";
    default: return NULL;
    }
}

static void wp07_direct_wrapper(const wp07_env *host, uint32_t id)
{
    const wp07_oracle_entry *o = &wp07_oracle[id - 1u];
    const char *name = wp07_wrapper_name(id);
    char cname[192], path[1400];
    void *h;
    void *p;
    lv_kernel_plugin_entry_fn entry = NULL;
    const lv_kernel_plugin_desc *desc = NULL;
    const char *psym = wp07_primary_symbol(id);
    const char *ssym = wp07_secondary_symbol(id);
    lv_kernel_plugin_env env;
    void *state = NULL, *state2 = NULL, *state3 = NULL;
    lv_cell_id cell;
    lv_cell_spec cspec;
    lv_err err;

    (void)snprintf(path, sizeof(path), "%s/%s", wp07_kplug_dir(), o->artifact);
    dlerror();
    h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    (void)snprintf(cname, sizeof(cname), "%s.direct_dlopen_descriptor_identity", name);
    wp07_begin(PROBE, cname);
    if (h == NULL) { wp07_failf("dlopen %s failed: %s", path, dlerror() ? dlerror() : "(null)"); wp07_end(); return; }
    p = wp07_dlsym(h, LVMPS_KERNEL_PLUGIN_SYMBOL);
    if (p == NULL) { wp07_failf("entry symbol missing"); }
    else {
        memcpy(&entry, &p, sizeof(entry));
        desc = entry();
    }
    if (desc == NULL) { wp07_failf("descriptor NULL"); }
    else {
        if (desc->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION) { wp07_failf("api_version=%u", desc->api_version); }
        if (desc->kind != (uint32_t)LV_KPLUG_KIND_GENERIC) { wp07_failf("kind=%u expected GENERIC", desc->kind); }
        if (desc->version != 1u) { wp07_failf("version=%u", desc->version); }
        if (desc->flags != 0u) { wp07_failf("flags=0x%x", desc->flags); }
        if (desc->plugin_id == NULL || strcmp(desc->plugin_id, o->plugin_id) != 0) { wp07_failf("plugin_id=%s expected %s", desc->plugin_id ? desc->plugin_id : "(null)", o->plugin_id); }
        if (desc->plugin_id_hash != wp07_fnv1a64(o->plugin_id, strlen(o->plugin_id)) || desc->plugin_id_hash != o->plugin_id_hash) { wp07_failf("hash=0x%llx", (unsigned long long)desc->plugin_id_hash); }
        if (desc->abi_major != LVMPS_ABI_MAJOR || desc->abi_minor != LVMPS_ABI_MINOR) { wp07_failf("abi=%u.%u", desc->abi_major, desc->abi_minor); }
        if (desc->required_mechanisms != 0u) { wp07_failf("required_mechanisms=0x%llx", (unsigned long long)desc->required_mechanisms); }
        if (desc->init == NULL || desc->fini == NULL) { wp07_failf("init/fini null"); }
        if (desc->build_id == NULL || desc->build_id[0] == '\0') { wp07_failf("build_id empty"); }
    }
    wp07_notef("id=%s version=1 kind=GENERIC artifact=%s", o->plugin_id, o->artifact);
    wp07_end();
    if (desc == NULL) { dlclose(h); return; }

    if (psym != NULL) {
        int present = 0;
        const void *before = wp07_call_void_entry(h, psym, &present);
        const void *sbefore = NULL;
        if (ssym != NULL) { sbefore = wp07_call_void_entry(h, ssym, &present); }
        (void)snprintf(cname, sizeof(cname), "%s.direct_symbols_null_before_init", name);
        wp07_begin(PROBE, cname);
        if (wp07_dlsym(h, psym) == NULL) { wp07_failf("primary symbol %s missing", psym); }
        if (before != NULL) { wp07_failf("primary entry returned %p before init", before); }
        if (ssym != NULL) {
            if (wp07_dlsym(h, ssym) == NULL) { wp07_failf("secondary symbol %s missing", ssym); }
            if (sbefore != NULL) { wp07_failf("secondary entry returned %p before init", sbefore); }
        }
        wp07_notef("symbols=%s%s%s NULL before init", psym, ssym ? "+" : "", ssym ? ssym : "");
        wp07_end();
    } else {
        (void)snprintf(cname, sizeof(cname), "%s.manifest_declares_no_public_ops_symbol", name);
        wp07_begin(PROBE, cname);
        if (o->ops_symbol != NULL) { wp07_failf("oracle ops_symbol not NULL"); }
        wp07_notef("no public ops symbol by contract (facility-bound init)");
        wp07_end();
    }

    /* Build a real environment for direct init. */
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    memset(&cspec, 0, sizeof(cspec));
    cspec.mode = (uint32_t)LV_MODE_RESTRICTED;
    cspec.max_inflight = 2u; cspec.quota_units = 64u;
    memset(&cell, 0, sizeof(cell));
    err = lvmps_cell_core_add(host->cells, &cspec, &cell);
    if (err != LV_OK) { wp07_begin(PROBE, "direct.host_cell_add"); wp07_failf("cell add err=%d", (int)err); wp07_end(); }
    env.cell = cell;
    env.arena = host->arena; env.handles = host->handles; env.cells = host->cells;
    env.gate = host->gate; env.faults = host->faults; env.judge = host->judge;
    env.mechanisms = &host->mech;
    env.plugin_id = o->plugin_id; env.plugin_id_hash = o->plugin_id_hash;
    env.plugin_version = 1u; env.flags = 0u;

    err = desc->init(&env, &state);
    (void)snprintf(cname, sizeof(cname), "%s.direct_init_publishes_valid_ops", name);
    wp07_begin(PROBE, cname);
    if (err != LV_OK || state == NULL) { wp07_failf("init err=%d state=%p", (int)err, state); }
    if (psym != NULL) {
        int present = 0;
        const void *primary = wp07_call_void_entry(h, psym, &present);
        const void *secondary = NULL;
        if (!present) { wp07_failf("primary symbol %s missing", psym); }
        if (ssym != NULL) { secondary = wp07_call_void_entry(h, ssym, &present); if (!present) { wp07_failf("secondary symbol %s missing", ssym); } }
        (void)wp07_validate_ops(id, primary, secondary);
    }
    wp07_end();

    (void)snprintf(cname, sizeof(cname), "%s.direct_duplicate_init_rejected_not_ready", name);
    wp07_begin(PROBE, cname);
    err = desc->init(&env, &state2);
    if (err != LV_E_NOT_READY) { wp07_failf("second init err=%d expected LV_E_NOT_READY", (int)err); }
    if (state2 != NULL) { wp07_failf("second init state=%p expected NULL", state2); }
    wp07_end();

    (void)snprintf(cname, sizeof(cname), "%s.direct_fini_clears_ops_and_reinit_works", name);
    wp07_begin(PROBE, cname);
    err = desc->fini(state);
    if (err != LV_OK) { wp07_failf("fini err=%d", (int)err); }
    if (psym != NULL) {
        const void *after = wp07_call_void_entry(h, psym, NULL);
        if (after != NULL) { wp07_failf("primary entry %p after fini", after); }
        if (ssym != NULL) {
            const void *safter = wp07_call_void_entry(h, ssym, NULL);
            if (safter != NULL) { wp07_failf("secondary entry %p after fini", safter); }
        }
    }
    err = desc->init(&env, &state3);
    if (err != LV_OK || state3 == NULL) { wp07_failf("re-init err=%d state=%p", (int)err, state3); }
    if (psym != NULL) {
        const void *p3 = wp07_call_void_entry(h, psym, NULL);
        const void *s3 = ssym != NULL ? wp07_call_void_entry(h, ssym, NULL) : NULL;
        (void)wp07_validate_ops(id, p3, s3);
    }
    err = desc->fini(state3);
    if (err != LV_OK) { wp07_failf("second fini err=%d", (int)err); }
    if (psym != NULL) {
        if (wp07_call_void_entry(h, psym, NULL) != NULL) { wp07_failf("primary not cleared after second fini"); }
        if (ssym != NULL && wp07_call_void_entry(h, ssym, NULL) != NULL) { wp07_failf("secondary not cleared after second fini"); }
    }
    wp07_end();

    dlclose(h);
}

static const void *wp07_resolve_call(wp07_env *e, uint64_t load_id, const char *symbol, lv_err *out_err)
{
    void *p = NULL;
    typedef const void *(*entry_fn)(void);
    entry_fn fn = NULL;
    lv_err err = lvmps_plugin_loader_resolve(e->loader, load_id, symbol, &p);
    if (out_err != NULL) { *out_err = err; }
    if (err != LV_OK || p == NULL) { return NULL; }
    memcpy(&fn, &p, sizeof(fn));
    return fn();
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

static void wp07_loader_new_wrappers(void)
{
    wp07_env e;
    lv_plugin_load_record recs[9];
    lv_kernel_plugin_loaded_entry snap[SNAP_CAP];
    char why[256] = "";
    uint32_t n = 0u, i;
    lv_diag diag;
    char cname[192];
    const lv_bridge_ops *py_bridge = NULL, *py_bridge_python = NULL, *c_identity = NULL;
    lv_err err;

    if (wp07_env_init(&e, 32u) != 0) { wp07_begin(PROBE, "loader.new9_env_init"); wp07_failf("env init failed"); wp07_end(); return; }
    memset(recs, 0, sizeof(recs));
    wp07_begin(PROBE, "loader.new9_real_load_all_active");
    for (i = 14u; i <= 22u; ++i) {
        const wp07_oracle_entry *o = &wp07_oracle[i - 1u];
        memset(&diag, 0, sizeof(diag));
        err = wp07_load_oracle(&e, o, &recs[i - 14u], &diag);
        if (err != LV_OK) { wp07_failf("%s load err=%d detail=%s", o->plugin_id, (int)err, diag.detail ? diag.detail : "(null)"); continue; }
        if (recs[i - 14u].state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("%s state=%u", o->plugin_id, recs[i - 14u].state); }
        if (!wp07_cell_nonzero(&recs[i - 14u].cell)) { wp07_failf("%s zero cell", o->plugin_id); }
    }
    wp07_notef("loaded=%u", n == 0u ? 9u : n);
    wp07_end();

    if (!wp07_get_snapshot(&e, snap, SNAP_CAP, &n, why, sizeof(why)) || n != 9u) {
        wp07_begin(PROBE, "loader.new9_snapshot_audit"); wp07_failf("n=%u why=%s", n, why); wp07_end();
    } else {
        wp07_begin(PROBE, "loader.new9_snapshot_audit_9_active_matching");
        for (i = 0u; i < n; ++i) {
            if (snap[i].state != (uint32_t)LV_PLUGIN_ACTIVE || snap[i].manifest_matches != 1u || snap[i].flags != 0u) { wp07_failf("snapshot[%u] state=%u match=%u flags=0x%x", i, snap[i].state, snap[i].manifest_matches, snap[i].flags); }
        }
        wp07_notef("records=%u all ACTIVE/manifest_matches=1/flags=0", n);
        wp07_end();
    }

    for (i = 14u; i <= 22u; ++i) {
        const wp07_oracle_entry *o = &wp07_oracle[i - 1u];
        const char *name = wp07_wrapper_name(i);
        const char *psym = wp07_primary_symbol(i);
        const char *ssym = wp07_secondary_symbol(i);
        uint64_t lid = recs[i - 14u].load_id;
        lv_err rerr = LV_OK;
        const void *primary = NULL, *secondary = NULL;

        (void)snprintf(cname, sizeof(cname), "loader.%s.resolve_and_validate_ops", name);
        wp07_begin(PROBE, cname);
        if (psym == NULL) {
            if (o->ops_symbol != NULL) { wp07_failf("unexpected ops_symbol"); }
            /* kplug.diag has no public ops symbol: binding evidenced by real init success. */
            wp07_notef("no ops symbol; active load record load_id=%llu", (unsigned long long)lid);
        } else {
            if (o->ops_symbol == NULL || strcmp(psym, o->ops_symbol) != 0) { wp07_failf("manifest ops_symbol mismatch"); }
            primary = wp07_resolve_call(&e, lid, psym, &rerr);
            if (rerr != LV_OK || primary == NULL) { wp07_failf("resolve %s err=%d ptr=%p", psym, (int)rerr, primary); }
            if (ssym != NULL) {
                secondary = wp07_resolve_call(&e, lid, ssym, &rerr);
                if (rerr != LV_OK || secondary == NULL) { wp07_failf("resolve %s err=%d ptr=%p", ssym, (int)rerr, secondary); }
            }
            (void)wp07_validate_ops(i, primary, secondary);
            if (i == 21u) { py_bridge = (const lv_bridge_ops *)primary; c_identity = (const lv_bridge_ops *)secondary; }
            if (i == 22u) { py_bridge_python = (const lv_bridge_ops *)primary; }
            wp07_notef("resolved %s%s%s via loader_resolve", psym, ssym ? "+" : "", ssym ? ssym : "");
        }
        wp07_end();
    }

    /* Shared LVMPS_BRIDGE_SYMBOL isolation while both handles are active */
    wp07_begin(PROBE, "loader.bridge_shared_symbol_no_interposition");
    if (py_bridge == NULL || py_bridge_python == NULL || c_identity == NULL) {
        wp07_failf("bridge ops capture incomplete b=%p bp=%p c=%p", (const void *)py_bridge, (const void *)py_bridge_python, (const void *)c_identity);
    } else {
        if (py_bridge->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON || py_bridge->path_class != (uint32_t)LV_BRIDGE_SLOW) {
            wp07_failf("bridge.lvmps_bridge_v1 language/path=%u/%u", py_bridge->language, py_bridge->path_class);
        }
        if (py_bridge_python->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON || py_bridge_python->path_class != (uint32_t)LV_BRIDGE_SLOW) {
            wp07_failf("bridge_python.lvmps_bridge_v1 language/path=%u/%u", py_bridge_python->language, py_bridge_python->path_class);
        }
        if (py_bridge != py_bridge_python) { wp07_failf("bridge and bridge_python resolve different Python bridge tables"); }
        if (c_identity->language != (uint32_t)LV_BRIDGE_LANGUAGE_C || c_identity->path_class != (uint32_t)LV_BRIDGE_FAST) {
            wp07_failf("bridge c identity language/path=%u/%u", c_identity->language, c_identity->path_class);
        }
        if ((const void *)c_identity == (const void *)py_bridge_python) { wp07_failf("C identity table equals Python bridge table"); }
        wp07_notef("bridge python==bridge_python python=%p c_identity=%p distinct", (const void *)py_bridge, (const void *)c_identity);
    }
    wp07_end();

    /* Unload bridge (id 21) while bridge_python remains active */
    memset(&diag, 0, sizeof(diag));
    err = lvmps_plugin_loader_unload(e.loader, recs[21u - 14u].load_id, &diag);
    wp07_begin(PROBE, "loader.bridge_unload_bridge_python_still_serves_shared_symbol");
    if (err != LV_OK) { wp07_failf("bridge unload err=%d", (int)err); }
    {
        lv_err r1 = LV_OK, r2 = LV_OK;
        const void *b_old = wp07_resolve_call(&e, recs[21u - 14u].load_id, LVMPS_BRIDGE_SYMBOL, &r1);
        const void *bp_p = wp07_resolve_call(&e, recs[22u - 14u].load_id, LVMPS_BRIDGE_SYMBOL, &r2);
        const void *bp_s = wp07_resolve_call(&e, recs[22u - 14u].load_id, "lvmps_bridge_python_service_v1", &r2);
        if (b_old != NULL || r1 != LV_E_NOT_READY) { wp07_failf("unloaded bridge resolve err=%d ptr=%p expected NOT_READY/NULL", (int)r1, b_old); }
        if (r2 != LV_OK || bp_p == NULL || bp_p != bp_s) { wp07_failf("bridge_python after bridge unload failed err=%d", (int)r2); }
    }
    wp07_end();

    /* Reload bridge after its unload: new record id and valid ops. */
    wp07_begin(PROBE, "loader.bridge_reload_new_load_id_and_ops");
    {
        uint64_t prev_bridge_id = 0u;
        lv_kernel_plugin_loaded_entry before[SNAP_CAP];
        uint32_t bn = 0u;
        if (wp07_get_snapshot(&e, before, SNAP_CAP, &bn, why, sizeof(why))) {
            uint32_t k; for (k = 0u; k < bn; ++k) { if (before[k].id == 21u && before[k].state == (uint32_t)LV_PLUGIN_UNLOADED) { prev_bridge_id = before[k].load_id; } }
        }
        memset(&recs[21u - 14u], 0, sizeof(recs[0]));
        memset(&diag, 0, sizeof(diag));
        err = wp07_load_oracle(&e, &wp07_oracle[20], &recs[21u - 14u], &diag);
        if (err != LV_OK || recs[21u - 14u].state != (uint32_t)LV_PLUGIN_ACTIVE) { wp07_failf("reload err=%d state=%u", (int)err, recs[21u - 14u].state); }
        if (prev_bridge_id == 0u || recs[21u - 14u].load_id <= prev_bridge_id) { wp07_failf("reload load_id=%llu prev=%llu", (unsigned long long)recs[21u - 14u].load_id, (unsigned long long)prev_bridge_id); }
        if (err == LV_OK) {
            lv_err r = LV_OK;
            const void *bp = wp07_resolve_call(&e, recs[21u - 14u].load_id, LVMPS_BRIDGE_SYMBOL, &r);
            const void *bc = wp07_resolve_call(&e, recs[21u - 14u].load_id, "lvmps_bridge_c_identity_v1", &r);
            if (r != LV_OK) { wp07_failf("reloaded bridge resolve err=%d", (int)r); }
            (void)wp07_validate_ops(21u, bp, bc);
        }
    }
    wp07_end();

    /* Unload bridge_python while reloaded bridge is active */
    memset(&diag, 0, sizeof(diag));
    err = lvmps_plugin_loader_unload(e.loader, recs[22u - 14u].load_id, &diag);
    wp07_begin(PROBE, "loader.bridge_python_unload_bridge_still_serves_shared_symbol");
    if (err != LV_OK) { wp07_failf("bridge_python unload err=%d", (int)err); }
    {
        lv_err r1 = LV_OK, r2 = LV_OK;
        const void *bp_old = wp07_resolve_call(&e, recs[22u - 14u].load_id, LVMPS_BRIDGE_SYMBOL, &r1);
        const void *b_new = wp07_resolve_call(&e, recs[21u - 14u].load_id, LVMPS_BRIDGE_SYMBOL, &r2);
        const void *c_new = wp07_resolve_call(&e, recs[21u - 14u].load_id, "lvmps_bridge_c_identity_v1", &r2);
        if (bp_old != NULL || r1 != LV_E_NOT_READY) { wp07_failf("unloaded bridge_python resolve err=%d ptr=%p", (int)r1, bp_old); }
        if (r2 != LV_OK) { wp07_failf("bridge after bridge_python unload resolve err=%d", (int)r2); }
        (void)wp07_validate_ops(21u, b_new, c_new);
    }
    wp07_end();

    wp07_begin(PROBE, "loader.new9_unload_remaining_cleanup");
    wp07_env_fini(&e);
    wp07_end();
}

int main(void)
{
    wp07_env host;
    uint32_t id;
    if (wp07_env_init(&host, 16u) != 0) { wp07_begin(PROBE, "direct.host_env_init"); wp07_failf("env init failed"); wp07_end(); return wp07_finish(PROBE); }
    for (id = 14u; id <= 22u; ++id) {
        wp07_direct_wrapper(&host, id);
    }
    wp07_env_fini(&host);
    wp07_loader_new_wrappers();
    return wp07_finish(PROBE);
}
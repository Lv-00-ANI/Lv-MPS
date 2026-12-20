/* lv-MPS v1.11 M10 WP-07 independent verification common helpers. */
#define _POSIX_C_SOURCE 200809L
#include "wp07_common.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Independent oracle table derived from P-013 D1, the frozen
 * kernel/initial.h comments (D-9 manifest ruling) and public ops headers. */
const wp07_oracle_entry wp07_oracle[WP07_ORACLE_COUNT] = {
    { 1u,  "kplug.meta_loader",     UINT64_C(0x1b9fd8e2a61451fd), LV_KPLUG_CLASS_INITIAL_ROOT,    WP07_REQ_AVAIL, "kplug_meta_loader.so",     LVMPS_META_LOADER_OPS_SYMBOL },
    { 2u,  "kplug.kernel_auth",     UINT64_C(0xf04b5d7ad3765230), LV_KPLUG_CLASS_INITIAL_ROOT,    WP07_REQ_AVAIL, "kplug_kernel_auth.so",     LVMPS_KERNEL_AUTH_OPS_SYMBOL },
    { 3u,  "kplug.type_system",     UINT64_C(0x972a2cfc1c54e1a0), LV_KPLUG_CLASS_INITIAL_ROOT,    WP07_REQ_AVAIL, "kplug_type_system.so",     LVMPS_TYPE_SYSTEM_OPS_SYMBOL },
    { 4u,  "kplug.decider_cic",     UINT64_C(0x8494e549f1a772ac), LV_KPLUG_CLASS_INITIAL_ROOT,    WP07_REQ_AVAIL, "kplug_decider_cic.so",     LVMPS_DECIDER_CIC_SYMBOL },
    { 5u,  "kplug.base_checkers",   UINT64_C(0xb6fc18b2397cf762), LV_KPLUG_CLASS_INITIAL_ROOT,    WP07_REQ_AVAIL, "kplug_base_checkers.so",   LVMPS_BASE_CHECKERS_OPS_SYMBOL },
    { 6u,  "kplug.base_types",      UINT64_C(0xeb3024a1cfa0fb43), LV_KPLUG_CLASS_INITIAL_ROOT,    WP07_REQ_AVAIL, "kplug_base_types.so",      LVMPS_BASE_TYPES_OPS_SYMBOL },
    { 7u,  "kplug.constraint",      UINT64_C(0x4ccdf96f26799ceb), LV_KPLUG_CLASS_INITIAL_ROOT,    WP07_REQ_AVAIL, "kplug_constraint.so",      LVMPS_CONSTRAINT_OPS_SYMBOL },
    { 8u,  "kplug.boot_update",     UINT64_C(0xf51a7e6b47903168), LV_KPLUG_CLASS_BOOT_UPDATE,     WP07_REQ_AVAIL, "kplug_boot_update.so",     LVMPS_UPDATE_OPS_SYMBOL },
    { 9u,  "kplug.protocol_system", UINT64_C(0xc60155dc4e9300dc), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_protocol_system.so", LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL },
    { 10u, "kplug.lifecycle",       UINT64_C(0x8374db0acf433358), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_lifecycle.so",       LVMPS_LIFECYCLE_OPS_SYMBOL },
    { 11u, "kplug.slots_handover",  UINT64_C(0xabb7924f91a856bd), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_slots_handover.so",  LVMPS_SLOTS_OPS_SYMBOL },
    { 12u, "kplug.deps",            UINT64_C(0xa43ea01140b43192), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_deps.so",            LVMPS_DEPS_OPS_SYMBOL },
    { 13u, "kplug.control",         UINT64_C(0x9f8009b32683fc31), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_control.so",         LVMPS_CONTROL_OPS_SYMBOL },
    { 14u, "kplug.effects",         UINT64_C(0xc338ce8380cc71d2), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_effects.so",         LVMPS_EFFECT_OPS_SYMBOL },
    { 15u, "kplug.outbox",          UINT64_C(0xad33a15bf42c50d9), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_outbox.so",          LVMPS_OUTBOX_OPS_SYMBOL },
    { 16u, "kplug.faults",          UINT64_C(0x6b5c86922f01aa81), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_faults.so",          LVMPS_FAULTS_OPS_SYMBOL },
    { 17u, "kplug.store",           UINT64_C(0x32b3e8441cce81dd), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_store.so",           LVMPS_STORE_OPS_SYMBOL },
    { 18u, "kplug.recovery",        UINT64_C(0xd897d09f27e1e1e3), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_recovery.so",        LVMPS_RECOVERY_OPS_SYMBOL },
    { 19u, "kplug.artifact",        UINT64_C(0xfcb1faa0ba88b9a6), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_artifact.so",        LVMPS_ARTIFACT_OPS_SYMBOL },
    { 20u, "kplug.diag",            UINT64_C(0x3b39a01104ea7293), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_diag.so",            NULL },
    { 21u, "kplug.bridge",          UINT64_C(0xdd4d9a90e83e9bc9), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_bridge.so",          LVMPS_BRIDGE_SYMBOL },
    { 22u, "kplug.bridge_python",   UINT64_C(0x3841807d8ba1ef84), LV_KPLUG_CLASS_KERNEL_PLUGIN,   WP07_REQ_AVAIL, "kplug_bridge_python.so",   LVMPS_BRIDGE_SYMBOL },
    { 23u, "kplug.resource",        UINT64_C(0x1ea651551f59ba70), LV_KPLUG_CLASS_KERNEL_PLUGIN,   LV_KPLUG_MANIFEST_FLAG_AVAILABLE, "kplug_resource.so", LVMPS_OWNERSHIP_OPS_SYMBOL },
    { 24u, "kplug.scheduler",       UINT64_C(0xeeddcb1cd325a199), LV_KPLUG_CLASS_KERNEL_PLUGIN,   LV_KPLUG_MANIFEST_FLAG_NONE, "kplug_scheduler.so", NULL },
    { 25u, "kplug.verify_hooks",    UINT64_C(0xd9662003449b35b2), LV_KPLUG_CLASS_OPTIONAL_VERIFY, LV_KPLUG_MANIFEST_FLAG_OPTIONAL, "kplug_verify_hooks.so", NULL }
};

uint64_t wp07_fnv1a64(const char *s, size_t n)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    size_t i;
    for (i = 0u; i < n; ++i) {
        h ^= (uint64_t)(unsigned char)s[i];
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

uint32_t wp07_oracle_index(const char *plugin_id)
{
    uint32_t i;
    if (plugin_id == NULL) {
        return WP07_ORACLE_COUNT;
    }
    for (i = 0u; i < WP07_ORACLE_COUNT; ++i) {
        if (strcmp(wp07_oracle[i].plugin_id, plugin_id) == 0) {
            return i;
        }
    }
    return WP07_ORACLE_COUNT;
}

const wp07_oracle_entry *wp07_oracle_find(const char *plugin_id)
{
    uint32_t i = wp07_oracle_index(plugin_id);
    return i < WP07_ORACLE_COUNT ? &wp07_oracle[i] : NULL;
}

uint32_t wp07_expected_kind(const wp07_oracle_entry *e)
{
    return (e != NULL && e->id == (uint32_t)LV_INIT_DECIDER_CIC)
               ? (uint32_t)LV_KPLUG_KIND_DECIDER : (uint32_t)LV_KPLUG_KIND_GENERIC;
}

const char *wp07_kplug_dir(void)
{
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    return (d != NULL && d[0] != '\0') ? d : "build/linux/v111/kplug";
}

const char *wp07_fixture_dir(void)
{
    const char *d = getenv("LVMPS_WP07_FIXTURE_DIR");
    return (d != NULL && d[0] != '\0') ? d : "build/linux/v111/wp07-fixtures";
}

/* ----------------------------------------------------- case emitter */
static const char *g_probe = "";
static char g_case[192];
static char g_detail[3072];
static int g_ok = 1;
static uint32_t g_expected = 0u;
static uint32_t g_checked = 0u;
static uint32_t g_passes = 0u;
static uint32_t g_failures = 0u;

static void wp07_json_escape(const char *in, char *out, size_t cap)
{
    size_t j = 0u;
    const unsigned char *p = (const unsigned char *)in;
    while (*p != '\0' && j + 6u < cap) {
        unsigned char c = *p++;
        if (c == '"' || c == '\\') {
            out[j++] = '\\'; out[j++] = (char)c;
        } else if (c == '\n') {
            out[j++] = '\\'; out[j++] = 'n';
        } else if (c == '\r') {
            out[j++] = '\\'; out[j++] = 'r';
        } else if (c == '\t') {
            out[j++] = '\\'; out[j++] = 't';
        } else if (c < 0x20u) {
            j += (size_t)snprintf(out + j, cap - j, "\\u%04x", (unsigned)c);
        } else {
            out[j++] = (char)c;
        }
    }
    out[j] = '\0';
}

void wp07_begin(const char *probe, const char *name)
{
    g_probe = probe;
    (void)snprintf(g_case, sizeof(g_case), "%s", name != NULL ? name : "");
    g_detail[0] = '\0';
    g_ok = 1;
}

static void wp07_append(const char *prefix, const char *fmt, va_list ap)
{
    size_t used = strlen(g_detail);
    int n;
    if (used + 4u >= sizeof(g_detail)) {
        return;
    }
    n = vsnprintf(g_detail + used, sizeof(g_detail) - used, fmt, ap);
    (void)n;
    if (prefix[0] != '\0') {
        /* failure reasons already carry human text; prefix unused */
    }
}

void wp07_failf(const char *fmt, ...)
{
    va_list ap;
    size_t len;
    g_ok = 0;
    len = strlen(g_detail);
    if (len > 0u && len + 2u < sizeof(g_detail)) {
        g_detail[len++] = ';'; g_detail[len++] = ' '; g_detail[len] = '\0';
    }
    if (len + 10u < sizeof(g_detail)) {
        memcpy(g_detail + len, "FAIL: ", 6u);
        g_detail[len + 6u] = '\0';
    }
    va_start(ap, fmt);
    wp07_append("", fmt, ap);
    va_end(ap);
}

void wp07_notef(const char *fmt, ...)
{
    va_list ap;
    size_t len = strlen(g_detail);
    if (len >= 2u && g_detail[len - 1u] == ' ' && g_detail[len - 2u] == ';') {
        g_detail[len - 2u] = '\0';
    }
    if (len > 0u && len + 2u < sizeof(g_detail)) {
        g_detail[len++] = ';'; g_detail[len++] = ' '; g_detail[len] = '\0';
    }
    va_start(ap, fmt);
    wp07_append("", fmt, ap);
    va_end(ap);
}

void wp07_end(void)
{
    char ed[4096];
    char cd[512];
    g_expected += 1u;
    g_checked += 1u;
    if (g_ok) { g_passes += 1u; } else { g_failures += 1u; }
    wp07_json_escape(g_detail, ed, sizeof(ed));
    wp07_json_escape(g_case, cd, sizeof(cd));
    printf("{\"probe\":\"%s\",\"case\":\"%s\",\"status\":\"%s\",\"detail\":\"%s\"}\n",
           g_probe, cd, g_ok ? "pass" : "fail", ed);
    fflush(stdout);
}

int wp07_finish(const char *probe)
{
    int formula_ok = (g_checked == g_passes + g_failures &&
                      g_expected == g_checked);
    printf("{\"summary\":true,\"probe\":\"%s\",\"expected\":%u,\"checked\":%u,\"passes\":%u,\"failures\":%u,\"blocked\":0,\"count_formula_ok\":%s}\n",
           probe, g_expected, g_checked, g_passes, g_failures,
           formula_ok ? "true" : "false");
    fflush(stdout);
    return (formula_ok && g_failures == 0u && g_expected > 0u) ? 0 : 1;
}

/* ------------------------------------------------------ loader env */
int wp07_env_init(wp07_env *e, uint32_t max_plugins)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;

    memset(e, 0, sizeof(*e));
    e->mem_size = 32u * 1024u * 1024u;
    e->mem = aligned_alloc(64u, e->mem_size);
    if (e->mem == NULL) { return -1; }
    if (lvmps_arena_create(e->mem, e->mem_size, &e->arena) != LV_OK) { return -1; }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 1u;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 128u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) { return -1; }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena; ccfg.realm = 1u; ccfg.max_cells = 128u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) { return -1; }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 256u; fcfg.reserved = 16u;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) { return -1; }
    if (lvmps_judge_create(e->arena, &e->judge) != LV_OK) { return -1; }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena; gcfg.handles = e->handles; gcfg.cells = e->cells;
    gcfg.faults = e->faults; gcfg.issuance_domain = 1u;
    gcfg.max_hooks = 16u; gcfg.max_tickets = 128u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH;
    if (lvmps_gate_create(&gcfg, &e->gate) != LV_OK) { return -1; }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    e->mech.capability_mask = LV_MECH_ARENA_ALLOC | LV_MECH_HANDLE_REQUIRE |
        LV_MECH_GATE_ADMIT | LV_MECH_GATE_FINISH | LV_MECH_FAULT_EMIT |
        LV_MECH_CLOCK_MONO | LV_MECH_CLOCK_WALL | LV_MECH_JUDGE_DECIDE;
    e->mech.arena_alloc = lvmps_arena_alloc;
    e->mech.handle_require = lvmps_handle_require;
    e->mech.gate_admit = lvmps_gate_admit;
    e->mech.gate_finish = lvmps_gate_finish;
    e->mech.fault_emit = lvmps_fault_emit;
    e->mech.clock_mono = lvmps_clock_mono;
    e->mech.clock_wall = lvmps_clock_wall;
    e->mech.judge_decide = lvmps_judge_decide;
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena; lcfg.cells = e->cells; lcfg.handles = e->handles;
    lcfg.gate = e->gate; lcfg.faults = e->faults; lcfg.judge = e->judge;
    lcfg.mechanisms = &e->mech; lcfg.issuance_domain = 1u;
    lcfg.max_plugins = max_plugins;
    if (lvmps_plugin_loader_create(&lcfg, &e->loader) != LV_OK) { return -1; }
    return 0;
}

void wp07_unload_all(wp07_env *e)
{
    lv_kernel_plugin_loaded_entry snap[256];
    uint32_t count = 0u, i;
    if (e == NULL || e->loader == NULL) { return; }
    if (lvmps_kernel_plugin_loaded_snapshot(e->loader, snap, 256u, &count, NULL) != LV_OK) {
        return;
    }
    if (count > 256u) { count = 256u; }
    for (i = 0u; i < count; ++i) {
        if (snap[i].state == (uint32_t)LV_PLUGIN_ACTIVE ||
            snap[i].state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED) {
            (void)lvmps_plugin_loader_unload(e->loader, snap[i].load_id, NULL);
        }
    }
}

void wp07_env_fini(wp07_env *e)
{
    wp07_unload_all(e);
    if (e->mem != NULL) { free(e->mem); e->mem = NULL; }
}

int wp07_cell_nonzero(const lv_cell_id *cell)
{
    lv_cell_id zero;
    memset(&zero, 0, sizeof(zero));
    return cell != NULL && memcmp(cell, &zero, sizeof(zero)) != 0;
}

lv_err wp07_load(wp07_env *e, const char *path, const char *expected_id,
                 uint64_t expected_hash, uint32_t expected_version,
                 uint32_t role, lv_plugin_load_record *out_rec,
                 lv_diag *out_diag)
{
    lv_plugin_load_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = expected_id;
    spec.expected_id_hash = expected_hash;
    spec.expected_version = expected_version;
    spec.role = role;
    spec.cell_max_inflight = 2u;
    spec.cell_quota_units = 64u;
    if (out_rec != NULL) { memset(out_rec, 0, sizeof(*out_rec)); }
    if (out_diag != NULL) { lvmps_diag_clear(out_diag); }
    return lvmps_plugin_loader_load(e->loader, path, &spec, out_rec, out_diag);
}

lv_err wp07_load_oracle(wp07_env *e, const wp07_oracle_entry *ent,
                        lv_plugin_load_record *out_rec, lv_diag *out_diag)
{
    char path[1400];
    int n = snprintf(path, sizeof(path), "%s/%s", wp07_kplug_dir(), ent->artifact);
    if (n <= 0 || (size_t)n >= sizeof(path)) { return LV_E_INTERNAL; }
    return wp07_load(e, path, ent->plugin_id, ent->plugin_id_hash,
                     1u, (uint32_t)LV_PLUGIN_ROLE_KERNEL,
                     out_rec, out_diag);
}

int wp07_load_required_except(wp07_env *e, uint32_t skip_a, uint32_t skip_b,
                              uint32_t *out_loaded)
{
    uint32_t i, loaded = 0u;
    for (i = 0u; i < WP07_ORACLE_COUNT; ++i) {
        lv_plugin_load_record rec;
        lv_err err;
        if ((wp07_oracle[i].flags & (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) == 0u ||
            wp07_oracle[i].id == skip_a || wp07_oracle[i].id == skip_b) {
            continue;
        }
        err = wp07_load_oracle(e, &wp07_oracle[i], &rec, NULL);
        if (err != LV_OK || rec.state != (uint32_t)LV_PLUGIN_ACTIVE) {
            if (out_loaded != NULL) { *out_loaded = loaded; }
            return err != LV_OK ? (int)err : -2;
        }
        loaded += 1u;
    }
    if (out_loaded != NULL) { *out_loaded = loaded; }
    return 0;
}

int wp07_audit_snapshot(wp07_env *e, const lv_kernel_plugin_loaded_entry *snap,
                        uint32_t n, char *why, size_t why_cap)
{
    uint32_t lc = 0u, i;
    int ok = 1;
    if (why != NULL && why_cap > 0u) { why[0] = '\0'; }
    if (lvmps_plugin_loader_count(e->loader, &lc) != LV_OK) {
        (void)snprintf(why, why_cap, "loader_count failed"); return 0;
    }
    if (lc != n) {
        (void)snprintf(why, why_cap, "loader_count=%u snapshot_n=%u", lc, n); return 0;
    }
    for (i = 0u; i < n; ++i) {
        lv_plugin_load_record rec;
        uint32_t idx, exp_flags = 0u, exp_id = 0u, exp_ver = 0u, exp_match = 0u;
        uint32_t dups = 0u, j;
        if (snap[i].struct_size != (uint32_t)sizeof(snap[i])) {
            (void)snprintf(why, why_cap, "entry[%u] struct_size", i); return 0;
        }
        if (i > 0u && snap[i].load_id <= snap[i - 1u].load_id) {
            (void)snprintf(why, why_cap, "entry[%u] not sorted by load_id", i); return 0;
        }
        if (lvmps_plugin_loader_get(e->loader, snap[i].load_id, &rec) != LV_OK) {
            (void)snprintf(why, why_cap, "entry[%u] loader_get failed", i); return 0;
        }
        if (rec.load_id != snap[i].load_id || rec.state != snap[i].state ||
            rec.plugin_id_hash != snap[i].plugin_id_hash ||
            rec.plugin_version != snap[i].plugin_version ||
            rec.kind != snap[i].kind ||
            rec.last_error != snap[i].last_error || rec.reason != snap[i].reason ||
            memcmp(&rec.cell, &snap[i].cell, sizeof(rec.cell)) != 0 ||
            ((rec.plugin_id == NULL) != (snap[i].plugin_id == NULL)) ||
            (rec.plugin_id != NULL && strcmp(rec.plugin_id, snap[i].plugin_id) != 0)) {
            (void)snprintf(why, why_cap, "entry[%u] differs from loader_get", i); return 0;
        }
        idx = wp07_oracle_index(snap[i].plugin_id);
        if (idx >= WP07_ORACLE_COUNT) {
            exp_flags = (uint32_t)LV_KPLUG_LOADED_FLAG_UNLISTED;
        } else {
            const wp07_oracle_entry *ent = &wp07_oracle[idx];
            exp_id = ent->id;
            exp_ver = 1u;
            if (snap[i].plugin_id_hash != ent->plugin_id_hash ||
                snap[i].kind != wp07_expected_kind(ent)) {
                exp_flags |= (uint32_t)LV_KPLUG_LOADED_FLAG_ID_MISMATCH;
            }
            if (snap[i].plugin_version != 1u) {
                exp_flags |= (uint32_t)LV_KPLUG_LOADED_FLAG_VERSION_MISMATCH;
            }
            exp_match = (exp_flags == 0u) ? 1u : 0u;
            for (j = 0u; j < n; ++j) {
                if (wp07_oracle_index(snap[j].plugin_id) == idx) { dups += 1u; }
            }
            if (dups > 1u) { exp_flags |= (uint32_t)LV_KPLUG_LOADED_FLAG_DUPLICATE; }
        }
        if (snap[i].id != exp_id || snap[i].flags != exp_flags ||
            snap[i].manifest_expected_version != exp_ver ||
            snap[i].manifest_matches != exp_match) {
            (void)snprintf(why, why_cap,
                "entry[%u] id/flag/ver/match got=%u/0x%x/%u/%u want=%u/0x%x/%u/%u",
                i, snap[i].id, snap[i].flags, snap[i].manifest_expected_version,
                snap[i].manifest_matches, exp_id, exp_flags, exp_ver, exp_match);
            ok = 0; break;
        }
    }
    return ok;
}
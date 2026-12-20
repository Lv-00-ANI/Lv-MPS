/* Shared helper for the M10 WP-07 manifest / kplug wrapper tests. NOT a
 * public contract. Builds a real full loader environment (arena, CellCore,
 * handles, fault log, judge, gate, mechanisms, plugin loader) so every kplug
 * wrapper can be dlopen-loaded through the real kernel plugin loader. */
#ifndef LVMPS_M10_MANIFEST_TEST_UTIL_H
#define LVMPS_M10_MANIFEST_TEST_UTIL_H

#include "boot_test_util.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif

typedef struct m10m_env {
    void *mem;
    size_t mem_size;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_judge *judge;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
} m10m_env;

static inline const char *m10m_kplug_dir(void)
{
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    return (d != NULL && d[0] != '\0') ? d : LVMPS_V111_KPLUG_DIR;
}

static inline int m10m_env_init(m10m_env *e, uint32_t max_plugins)
{
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;

    memset(e, 0, sizeof(*e));
    e->mem_size = 32u * 1024u * 1024u;
    if (posix_memalign(&e->mem, 64u, e->mem_size) != 0) {
        return -1;
    }
    if (lvmps_arena_create(e->mem, e->mem_size, &e->arena) != LV_OK) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 1u;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 128u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = 1u;
    ccfg.max_cells = 128u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return -1;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 256u;
    fcfg.reserved = 16u;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) {
        return -1;
    }
    if (lvmps_judge_create(e->arena, &e->judge) != LV_OK) {
        return -1;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = 1u;
    gcfg.max_hooks = 16u;
    gcfg.max_tickets = 128u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH;
    if (lvmps_gate_create(&gcfg, &e->gate) != LV_OK) {
        return -1;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    e->mech.capability_mask = LV_MECH_ARENA_ALLOC | LV_MECH_HANDLE_REQUIRE |
                              LV_MECH_GATE_ADMIT | LV_MECH_GATE_FINISH |
                              LV_MECH_FAULT_EMIT | LV_MECH_CLOCK_MONO |
                              LV_MECH_CLOCK_WALL | LV_MECH_JUDGE_DECIDE;
    e->mech.arena_alloc = lvmps_arena_alloc;
    e->mech.handle_require = lvmps_handle_require;
    e->mech.gate_admit = lvmps_gate_admit;
    e->mech.gate_finish = lvmps_gate_finish;
    e->mech.fault_emit = lvmps_fault_emit;
    e->mech.clock_mono = lvmps_clock_mono;
    e->mech.clock_wall = lvmps_clock_wall;
    e->mech.judge_decide = lvmps_judge_decide;
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.handles = e->handles;
    lcfg.gate = e->gate;
    lcfg.faults = e->faults;
    lcfg.judge = e->judge;
    lcfg.mechanisms = &e->mech;
    lcfg.issuance_domain = 1u;
    lcfg.max_plugins = max_plugins;
    if (lvmps_plugin_loader_create(&lcfg, &e->loader) != LV_OK) {
        return -1;
    }
    return 0;
}

static inline void m10m_env_fini(m10m_env *e)
{
    if (e->mem != NULL) {
        free(e->mem);
        e->mem = NULL;
    }
}

/* Load one manifest entry's real wrapper .so through the real loader with the
 * manifest identity/version expectation. */
static inline lv_err m10m_load_entry(m10m_env *e,
                                     const lv_kernel_plugin_manifest_entry *ent,
                                     lv_plugin_load_record *out_rec,
                                     lv_diag *diag)
{
    lv_plugin_load_spec spec;
    char path[1200];
    int n;

    if (out_rec != NULL) {
        memset(out_rec, 0, sizeof(*out_rec));
    }
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    n = snprintf(path, sizeof(path), "%s/%s", m10m_kplug_dir(),
                 ent->artifact_name);
    if (n <= 0 || (size_t)n >= sizeof(path)) {
        return LV_E_INTERNAL;
    }
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = ent->plugin_id;
    spec.expected_id_hash = ent->plugin_id_hash;
    spec.expected_version = ent->expected_version;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 2u;
    spec.cell_quota_units = 64u;
    return lvmps_plugin_loader_load(e->loader, path, &spec, out_rec, diag);
}

/* Load every REQUIRED manifest entry (optionally skipping skip_id != 0), in
 * manifest order. Returns the first error and sets *out_loaded to the number
 * of successful loads. */
static inline lv_err m10m_load_required(m10m_env *e, uint32_t skip_id,
                                        uint32_t *out_loaded, lv_diag *diag)
{
    const lv_kernel_plugin_manifest_entry *manifest = NULL;
    uint32_t count = 0u;
    uint32_t i;
    uint32_t loaded = 0u;
    lv_err err;

    if (out_loaded != NULL) {
        *out_loaded = 0u;
    }
    err = lvmps_kernel_plugin_manifest(&manifest, &count);
    if (err != LV_OK || manifest == NULL) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < count; ++i) {
        lv_plugin_load_record rec;
        lv_err lerr;

        if ((manifest[i].flags &
             (uint32_t)LV_KPLUG_MANIFEST_FLAG_REQUIRED) == 0u ||
            manifest[i].id == skip_id) {
            continue;
        }
        lerr = m10m_load_entry(e, &manifest[i], &rec, diag);
        if (lerr != LV_OK) {
            if (out_loaded != NULL) {
                *out_loaded = loaded;
            }
            return lerr;
        }
        loaded += 1u;
    }
    if (out_loaded != NULL) {
        *out_loaded = loaded;
    }
    return LV_OK;
}

/* Unload every ACTIVE loader record so wrapper per-.so state is released
 * before the environment is torn down (dlopen of the same path in a later
 * environment reuses the mapping). */
static inline lv_err m10m_unload_all(m10m_env *e)
{
    lv_kernel_plugin_loaded_entry snap[128];
    uint32_t count = 0u;
    uint32_t i;
    lv_err first = LV_OK;

    memset(snap, 0, sizeof(snap));
    (void)lvmps_kernel_plugin_loaded_snapshot(e->loader, snap, 128u, &count,
                                              NULL);
    if (count > 128u) {
        count = 128u;
    }
    for (i = 0u; i < count; ++i) {
        if (snap[i].state == (uint32_t)LV_PLUGIN_ACTIVE ||
            snap[i].state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED) {
            lv_err err = lvmps_plugin_loader_unload(e->loader, snap[i].load_id,
                                                    NULL);
            if (err != LV_OK && first == LV_OK) {
                first = err;
            }
        }
    }
    return first;
}

static inline const lv_kernel_plugin_manifest_entry *m10m_manifest_find(
    const lv_kernel_plugin_manifest_entry *manifest, uint32_t count,
    uint32_t id)
{
    uint32_t i;

    for (i = 0u; i < count; ++i) {
        if (manifest[i].id == id) {
            return &manifest[i];
        }
    }
    return NULL;
}

#endif /* LVMPS_M10_MANIFEST_TEST_UTIL_H */

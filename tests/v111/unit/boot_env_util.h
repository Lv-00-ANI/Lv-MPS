/* Test environment setup for boot/loader/image tests: real arena, CellCore,
 * handle table, mechanism table and kernel plugin loader. */
#ifndef LVMPS_BOOT_ENV_UTIL_H
#define LVMPS_BOOT_ENV_UTIL_H

#include "boot_test_util.h"

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/judge.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/plugin.h>

typedef struct t_env {
    void *mem;
    size_t mem_size;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_handle_table *handles;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
} t_env;

/* Create a real M0 environment. with_clock advertises LV_MECH_CLOCK_MONO
 * backed by the real lvmps_clock_mono implementation. */
static inline int t_env_init(t_env *e, uint32_t max_plugins, size_t mem_size,
                             int with_clock)
{
    lv_cell_core_config cc;
    lv_handle_config hc;
    lv_plugin_loader_config lc;
    lv_err err;

    memset(e, 0, sizeof(*e));
    if (posix_memalign(&e->mem, 64u, mem_size) != 0) {
        return -1;
    }
    e->mem_size = mem_size;
    err = lvmps_arena_create(e->mem, mem_size, &e->arena);
    if (err != LV_OK) {
        return -1;
    }
    memset(&cc, 0, sizeof(cc));
    cc.arena = e->arena;
    cc.realm = 1u;
    cc.max_cells = 64u;
    err = lvmps_cell_core_create(&cc, &e->cells);
    if (err != LV_OK) {
        return -1;
    }
    memset(&hc, 0, sizeof(hc));
    hc.issuance_domain = 1u;
    hc.boot_generation = lvmps_boot_generation();
    hc.pool_epoch = 1u;
    hc.capacity = 32u;
    err = lvmps_handle_table_create(e->arena, &hc, &e->handles);
    if (err != LV_OK) {
        return -1;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    if (with_clock) {
        e->mech.capability_mask = LV_MECH_CLOCK_MONO;
        e->mech.clock_mono = lvmps_clock_mono;
    }
    memset(&lc, 0, sizeof(lc));
    lc.arena = e->arena;
    lc.cells = e->cells;
    lc.handles = e->handles;
    lc.gate = NULL;
    lc.faults = NULL;
    lc.judge = NULL;
    lc.mechanisms = &e->mech;
    lc.issuance_domain = 1u;
    lc.max_plugins = max_plugins;
    err = lvmps_plugin_loader_create(&lc, &e->loader);
    if (err != LV_OK) {
        return -1;
    }
    return 0;
}

static inline void t_env_fini(t_env *e)
{
    if (e->mem != NULL) {
        free(e->mem);
        e->mem = NULL;
    }
}

static inline void t_spec_default(lv_plugin_load_spec *spec)
{
    memset(spec, 0, sizeof(*spec));
    spec->role = LV_PLUGIN_ROLE_KERNEL;
    spec->cell_max_inflight = 2u;
    spec->cell_quota_units = 100u;
}

static inline void t_image_default(lv_program_image *img, const char *commit,
                                   const lv_artifact *artifacts,
                                   uint32_t artifact_count, char *sig)
{
    memset(img, 0, sizeof(*img));
    img->repo = "test-repo";
    img->commit = commit;
    img->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    img->abi_major = LVMPS_ABI_MAJOR;
    img->abi_minor = LVMPS_ABI_MINOR;
    img->abi_patch = LVMPS_ABI_PATCH;
    img->codec_version = LVMPS_CODEC_VERSION;
    img->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    img->artifacts = artifacts;
    img->artifact_count = artifact_count;
    img->manifest_root = "manifest/root";
    img->compat_manifest = "compat/manifest";
    img->signature_ref = sig;
    img->flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
}

static inline void t_digest_fill(lv_digest *digest, uint8_t seed)
{
    size_t i;
    memset(digest, 0, sizeof(*digest));
    digest->algorithm = LVMPS_DIGEST_SHA256;
    digest->reserved = 0u;
    for (i = 0u; i < LVMPS_DIGEST_BYTES; ++i) {
        digest->bytes[i] = (uint8_t)(seed + (uint8_t)i * 7u + 1u);
    }
}

#endif /* LVMPS_BOOT_ENV_UTIL_H */

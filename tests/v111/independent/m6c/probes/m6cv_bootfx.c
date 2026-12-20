/* M6cv boot fixture implementation (adapted from M6b independent fixture). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include "m6cv_bootfx.h"
#include "m6cv_model.h"

const lv_store_ops *lvmps_store_ops_v1(void);

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

static void artifact_basename(const char *plugin_id, char *out, size_t cap)
{
    size_t j = 0;
    if (plugin_id == NULL) plugin_id = "";
    for (size_t i = 0; plugin_id[i] != '\0' && j + 5 < cap; i++) {
        out[j++] = plugin_id[i] == '.' ? '_' : plugin_id[i];
    }
    out[j] = '\0';
    (void)snprintf(out + j, cap - j, ".so");
}

lv_err m6cv_open_store(lv_store **out, const char *root, uint32_t required_durability, lv_diag *diag)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_open_config cfg;
    if (ops == NULL || ops->open == NULL || out == NULL) return LV_E_NOT_READY;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.root_path = root;
    cfg.required_durability = required_durability;
    *out = NULL;
    return ops->open(&cfg, out, diag);
}

lv_err m6cv_store_publish(lv_store *s, uint32_t area, const char *ns, const char *name,
                          const void *data, size_t len, uint32_t required,
                          lv_store_write_result *out, lv_diag *diag)
{
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_object_spec spec;
    if (ops == NULL || ops->publish_object == NULL) return LV_E_NOT_READY;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.area = area;
    spec.namespace = ns;
    spec.name = name;
    spec.data.ptr = (const uint8_t *)data;
    spec.data.len = data != NULL ? len : 0u;
    spec.required_durability = required;
    if (out != NULL) memset(out, 0, sizeof(*out));
    return ops->publish_object(s, &spec, out, diag);
}

int m6cv_scratch_create(const char *tag, char *out, size_t cap)
{
    static unsigned counter = 0;
    char tmpl[256];
    char safe[64];
    size_t j = 0;
    char *d;
    if (out == NULL || cap < 16) return -1;
    if (tag == NULL) tag = "m6cv";
    for (size_t i = 0; tag[i] != '\0' && j + 1 < sizeof(safe); i++) {
        char ch = tag[i];
        safe[j++] = (ch == '/' || ch == ' ' || ch == '.') ? '_' : ch;
    }
    safe[j] = '\0';
    counter++;
    (void)snprintf(tmpl, sizeof(tmpl), "/var/tmp/m6cv-p06-%s-%ld-%u-XXXXXX", safe, (long)getpid(), counter);
    d = mkdtemp(tmpl);
    if (d == NULL) return -1;
    if (strlen(d) + 1 > cap) { rmdir(d); return -1; }
    (void)snprintf(out, cap, "%s", d);
    return 0;
}

void m6cv_scratch_rm(const char *path)
{
    DIR *d;
    struct dirent *e;
    char child[1024];
    struct stat st;
    if (path == NULL || path[0] == '\0') return;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) { (void)unlink(path); return; }
    d = opendir(path);
    if (d != NULL) {
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            (void)snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
            m6cv_scratch_rm(child);
        }
        closedir(d);
    }
    (void)rmdir(path);
}

int m6cv_ts_parse(const uint8_t *bytes, size_t len, uint64_t *gen, uint64_t *hash)
{
    uint64_t g = 0, plen = 0, ph = 0, sh = 0;
    if (bytes == NULL || len < 64u || gen == NULL || hash == NULL) return -1;
    if (memcmp(bytes, "LVMPS-TS", 8u) != 0) return -1;
    for (int i = 0; i < 8; i++) {
        g |= (uint64_t)bytes[24 + i] << (8 * i);
        plen |= (uint64_t)bytes[40 + i] << (8 * i);
        ph |= (uint64_t)bytes[48 + i] << (8 * i);
        sh |= (uint64_t)bytes[56 + i] << (8 * i);
    }
    if (plen != (uint64_t)(len - 64u)) return -1;
    if (m6cv_fnv1a64(bytes + 64, (size_t)plen) != ph) return -1;
    {
        uint64_t h = UINT64_C(0xcbf29ce484222325);
        for (size_t i = 0; i < 56u; i++) { h ^= (uint64_t)bytes[i]; h *= UINT64_C(0x100000001b3); }
        for (size_t i = 0; i < (size_t)plen; i++) { h ^= (uint64_t)bytes[64u + i]; h *= UINT64_C(0x100000001b3); }
        if (h != sh) return -1;
    }
    *gen = g;
    *hash = sh;
    return 0;
}

static lv_err fx_prepare(m6cv_bootfx *fx, const char *plugin_dir, lv_diag *diag)
{
    const lv_initial_material_desc *descs = NULL;
    uint32_t n = 0, i, p = 0;
    lv_err err;
    uint64_t boot_gen = lvmps_boot_generation();
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;
    memset(fx, 0, sizeof(*fx));
    if (diag != NULL) lvmps_diag_clear(diag);
    if (plugin_dir == NULL) plugin_dir = "/var/tmp/lv-mps-m6cv/lib/v111/kplug";
    (void)snprintf(fx->plugin_dir, sizeof(fx->plugin_dir), "%s", plugin_dir);
    fx->arena_bytes = M6CV_FX_ARENA_BYTES;
    fx->arena_mem = aligned_alloc(64u, fx->arena_bytes);
    if (fx->arena_mem == NULL) return LV_E_ARENA_FULL;
    err = lvmps_arena_create(fx->arena_mem, fx->arena_bytes, &fx->arena);
    if (err != LV_OK) return err;

    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M6CV_FX_ISSUANCE_DOMAIN;
    hcfg.boot_generation = boot_gen;
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 256u;
    err = lvmps_handle_table_create(fx->arena, &hcfg, &fx->handles);
    if (err != LV_OK) return err;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = fx->arena;
    ccfg.realm = M6CV_FX_REALM;
    ccfg.max_cells = 128u;
    err = lvmps_cell_core_create(&ccfg, &fx->cells);
    if (err != LV_OK) return err;
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 256u;
    fcfg.reserved = 16u;
    err = lvmps_fault_log_create(fx->arena, &fcfg, &fx->faults);
    if (err != LV_OK) return err;
    err = lvmps_judge_create(fx->arena, &fx->judge);
    if (err != LV_OK) return err;
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = fx->arena;
    gcfg.handles = fx->handles;
    gcfg.cells = fx->cells;
    gcfg.faults = fx->faults;
    gcfg.issuance_domain = M6CV_FX_ISSUANCE_DOMAIN;
    gcfg.max_hooks = 16u;
    gcfg.max_tickets = 256u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH;
    gcfg.flags = 0u;
    err = lvmps_gate_create(&gcfg, &fx->gate);
    if (err != LV_OK) return err;

    memset(&fx->mech, 0, sizeof(fx->mech));
    fx->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    fx->mech.struct_size = (uint32_t)sizeof(fx->mech);
    fx->mech.capability_mask = LV_MECH_ARENA_ALLOC | LV_MECH_HANDLE_REQUIRE |
        LV_MECH_GATE_ADMIT | LV_MECH_GATE_FINISH | LV_MECH_FAULT_EMIT |
        LV_MECH_CLOCK_MONO | LV_MECH_CLOCK_WALL | LV_MECH_JUDGE_DECIDE;
    fx->mech.arena_alloc = lvmps_arena_alloc;
    fx->mech.handle_require = lvmps_handle_require;
    fx->mech.gate_admit = lvmps_gate_admit;
    fx->mech.gate_finish = lvmps_gate_finish;
    fx->mech.fault_emit = lvmps_fault_emit;
    fx->mech.clock_mono = lvmps_clock_mono;
    fx->mech.clock_wall = lvmps_clock_wall;
    fx->mech.judge_decide = lvmps_judge_decide;

    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = fx->arena;
    lcfg.cells = fx->cells;
    lcfg.handles = fx->handles;
    lcfg.gate = fx->gate;
    lcfg.faults = fx->faults;
    lcfg.judge = fx->judge;
    lcfg.mechanisms = &fx->mech;
    lcfg.issuance_domain = M6CV_FX_ISSUANCE_DOMAIN;
    lcfg.max_plugins = 64u;
    lcfg.flags = 0u;
    err = lvmps_plugin_loader_create(&lcfg, &fx->loader);
    if (err != LV_OK) return err;

    err = lvmps_initial_catalog(&descs, &n);
    if (err != LV_OK || descs == NULL || n == 0u) return err != LV_OK ? err : LV_E_INTERNAL;
    for (i = 0; i < n; i++) {
        if (!descs[i].available || !descs[i].required) continue;
        if (p >= M6CV_FX_MAX_INITIAL) return LV_E_ARENA_FULL;
        artifact_basename(descs[i].plugin_id, fx->plan_artifacts[p], sizeof(fx->plan_artifacts[p]));
        (void)snprintf(fx->plan_paths[p], sizeof(fx->plan_paths[p]), "%s/%s", fx->plugin_dir, fx->plan_artifacts[p]);
        memset(&fx->plan_entries[p], 0, sizeof(fx->plan_entries[p]));
        fx->plan_entries[p].id = descs[i].id;
        fx->plan_entries[p].flags = 0u;
        fx->plan_entries[p].artifact = fx->plan_artifacts[p];
        fx->plan_entries[p].path = fx->plan_paths[p];
        (void)snprintf(fx->image_artifact_names[p], sizeof(fx->image_artifact_names[p]), "%s", fx->plan_artifacts[p]);
        memset(&fx->image_artifacts[p], 0, sizeof(fx->image_artifacts[p]));
        fx->image_artifacts[p].name = fx->image_artifact_names[p];
        fx->image_artifacts[p].digest.algorithm = LVMPS_DIGEST_SHA256;
        {
            lv_digest fd;
            m6cv_sha256_file(fx->plan_paths[p], &fd);
            fx->image_artifacts[p].digest = fd;
            if (fd.bytes[0] == 0u && fd.bytes[1] == 0u) {
                m6cv_sha256(fx->plan_artifacts[p], strlen(fx->plan_artifacts[p]),
                            fx->image_artifacts[p].digest.bytes);
            }
        }
        p++;
    }
    memset(&fx->plan, 0, sizeof(fx->plan));
    fx->plan.struct_size = (uint32_t)sizeof(fx->plan);
    fx->plan.entries = fx->plan_entries;
    fx->plan.entry_count = p;
    memset(&fx->image, 0, sizeof(fx->image));
    fx->image.repo = "lv-mps-m6cv-p06-probe";
    fx->image.commit = M6CV_FX_COMMIT;
    fx->image.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    fx->image.abi_major = LVMPS_ABI_MAJOR;
    fx->image.abi_minor = LVMPS_ABI_MINOR;
    fx->image.abi_patch = LVMPS_ABI_PATCH;
    fx->image.codec_version = LVMPS_CODEC_VERSION;
    fx->image.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    fx->image.artifacts = fx->image_artifacts;
    fx->image.artifact_count = p;
    fx->image.manifest_root = "m6cv-p06-probe-manifest";
    fx->image.compat_manifest = "m6cv-p06-probe-compat";
    fx->image.signature_ref = NULL;
    fx->image.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
    return LV_OK;
}

lv_err m6cv_bootfx_start(m6cv_bootfx *fx, const char *plugin_dir, lv_diag *diag)
{
    lv_err err;
    lv_boot_config bcfg;
    err = fx_prepare(fx, plugin_dir, diag);
    if (err != LV_OK) return err;
    memset(&bcfg, 0, sizeof(bcfg));
    bcfg.arena = fx->arena;
    bcfg.cells = fx->cells;
    bcfg.handles = fx->handles;
    bcfg.loader = fx->loader;
    bcfg.faults = fx->faults;
    bcfg.mechanisms = &fx->mech;
    bcfg.trusted_commit = M6CV_FX_COMMIT;
    bcfg.issuance_domain = M6CV_FX_ISSUANCE_DOMAIN;
    err = lvmps_boot_create(&bcfg, &fx->boot);
    if (err != LV_OK) return err;
    err = lvmps_boot_select(fx->boot, &fx->image, diag);
    if (err != LV_OK) return err;
    err = lvmps_boot_verify_image(fx->boot, diag);
    if (err != LV_OK) return err;
    fx->initial_count = 0u;
    memset(&fx->services, 0, sizeof(fx->services));
    memset(fx->initial_records, 0, sizeof(fx->initial_records));
    err = lvmps_boot_load_initial_group(fx->boot, &fx->plan, &fx->services,
                                        fx->initial_records, M6CV_FX_MAX_INITIAL,
                                        &fx->initial_count, diag);
    if (err != LV_OK) return err;
    return lvmps_boot_commit(fx->boot, diag);
}

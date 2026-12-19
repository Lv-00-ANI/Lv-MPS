/* M6b independent verification fixture implementation (V lane, task-50). */
#include "m6b_fixture.h"
#include "m6b_model.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

const char *m6b_plugin_dir(void) {
    static char fallback[M6B_FX_PATH_MAX];
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') return d;
    d = getenv("LVMPS_M6B_PLUGIN_DIR");
    if (d != NULL && d[0] != '\0') return d;
    (void)snprintf(fallback, sizeof(fallback), "build/linux/v111/kplug");
    return fallback;
}

static void m6b_artifact_basename(const char *plugin_id, char *out, size_t cap) {
    size_t j = 0;
    if (plugin_id == NULL) plugin_id = "";
    for (size_t i = 0; plugin_id[i] != '\0' && j + 5 < cap; i++) {
        out[j++] = plugin_id[i] == '.' ? '_' : plugin_id[i];
    }
    out[j] = '\0';
    (void)snprintf(out + j, cap - j, ".so");
}

lv_err m6b_open_store(lv_store **out, const char *root, const char *backend_id,
                      uint32_t flags, uint32_t required_durability, lv_diag *diag) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_open_config cfg;
    if (ops == NULL || ops->open == NULL || out == NULL) return LV_E_NOT_READY;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.flags = flags;
    cfg.root_path = root;
    cfg.backend_id = backend_id;
    cfg.required_durability = required_durability;
    *out = NULL;
    return ops->open(&cfg, out, diag);
}

lv_err m6b_fx_prepare(m6b_fixture *fx, const char *plugin_dir, lv_diag *diag) {
    const lv_initial_material_desc *descs = NULL;
    uint32_t n = 0, i, p = 0;
    lv_err err;
    memset(fx, 0, sizeof(*fx));
    if (diag != NULL) lvmps_diag_clear(diag);
    if (plugin_dir == NULL) plugin_dir = m6b_plugin_dir();
    (void)snprintf(fx->plugin_dir, sizeof(fx->plugin_dir), "%s", plugin_dir);

    fx->arena_bytes = M6B_FX_ARENA_BYTES;
    fx->arena_mem = aligned_alloc(64u, fx->arena_bytes);
    if (fx->arena_mem == NULL) return LV_E_ARENA_FULL;
    err = lvmps_arena_create(fx->arena_mem, fx->arena_bytes, &fx->arena);
    if (err != LV_OK) return err;

    uint64_t boot_gen = lvmps_boot_generation();
    lv_handle_config hcfg;
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M6B_FX_ISSUANCE_DOMAIN;
    hcfg.boot_generation = boot_gen;
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 256u;
    err = lvmps_handle_table_create(fx->arena, &hcfg, &fx->handles);
    if (err != LV_OK) return err;

    lv_cell_core_config ccfg;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = fx->arena;
    ccfg.realm = M6B_FX_REALM;
    ccfg.max_cells = 128u;
    err = lvmps_cell_core_create(&ccfg, &fx->cells);
    if (err != LV_OK) return err;

    lv_fault_log_config fcfg;
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 256u;
    fcfg.reserved = 16u;
    err = lvmps_fault_log_create(fx->arena, &fcfg, &fx->faults);
    if (err != LV_OK) return err;

    err = lvmps_judge_create(fx->arena, &fx->judge);
    if (err != LV_OK) return err;

    lv_gate_config gcfg;
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = fx->arena;
    gcfg.handles = fx->handles;
    gcfg.cells = fx->cells;
    gcfg.faults = fx->faults;
    gcfg.issuance_domain = M6B_FX_ISSUANCE_DOMAIN;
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

    lv_plugin_loader_config lcfg;
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = fx->arena;
    lcfg.cells = fx->cells;
    lcfg.handles = fx->handles;
    lcfg.gate = fx->gate;
    lcfg.faults = fx->faults;
    lcfg.judge = fx->judge;
    lcfg.mechanisms = &fx->mech;
    lcfg.issuance_domain = M6B_FX_ISSUANCE_DOMAIN;
    lcfg.max_plugins = 64u;
    lcfg.flags = 0u;
    err = lvmps_plugin_loader_create(&lcfg, &fx->loader);
    if (err != LV_OK) return err;

    err = lvmps_initial_catalog(&descs, &n);
    if (err != LV_OK || descs == NULL || n == 0u) return err != LV_OK ? err : LV_E_INTERNAL;
    fx->catalog_count = n;
    for (i = 0; i < n; i++) {
        if (!descs[i].available || !descs[i].required) continue;
        if (p >= M6B_FX_MAX_INITIAL) return LV_E_ARENA_FULL;
        m6b_artifact_basename(descs[i].plugin_id, fx->plan_artifacts[p], sizeof(fx->plan_artifacts[p]));
        (void)snprintf(fx->plan_paths[p], sizeof(fx->plan_paths[p]), "%s/%s",
                       fx->plugin_dir, fx->plan_artifacts[p]);
        memset(&fx->plan_entries[p], 0, sizeof(fx->plan_entries[p]));
        fx->plan_entries[p].id = descs[i].id;
        fx->plan_entries[p].flags = 0u;
        fx->plan_entries[p].artifact = fx->plan_artifacts[p];
        fx->plan_entries[p].path = fx->plan_paths[p];
        (void)snprintf(fx->image_artifact_names[p], sizeof(fx->image_artifact_names[p]), "%s",
                       fx->plan_artifacts[p]);
        memset(&fx->image_artifacts[p], 0, sizeof(fx->image_artifacts[p]));
        fx->image_artifacts[p].name = fx->image_artifact_names[p];
        fx->image_artifacts[p].digest.algorithm = LVMPS_DIGEST_SHA256;
        fx->image_artifacts[p].digest.reserved = 0u;
        if (m6bv_sha256_file(fx->plan_paths[p], fx->image_artifacts[p].digest.bytes) != 0) {
            m6bv_sha256(fx->plan_artifacts[p], strlen(fx->plan_artifacts[p]),
                        fx->image_artifacts[p].digest.bytes);
        }
        p++;
    }
    fx->plan_count = p;

    memset(&fx->plan, 0, sizeof(fx->plan));
    fx->plan.struct_size = (uint32_t)sizeof(fx->plan);
    fx->plan.flags = 0u;
    fx->plan.entries = fx->plan_entries;
    fx->plan.entry_count = fx->plan_count;

    memset(&fx->image, 0, sizeof(fx->image));
    fx->image.repo = "lv-mps-m6bv-probe";
    fx->image.commit = M6B_FX_COMMIT;
    fx->image.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    fx->image.abi_major = LVMPS_ABI_MAJOR;
    fx->image.abi_minor = LVMPS_ABI_MINOR;
    fx->image.abi_patch = LVMPS_ABI_PATCH;
    fx->image.codec_version = LVMPS_CODEC_VERSION;
    fx->image.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    fx->image.artifacts = fx->image_artifacts;
    fx->image.artifact_count = p;
    fx->image.manifest_root = "m6bv-probe-manifest";
    fx->image.compat_manifest = "m6bv-probe-compat";
    fx->image.signature_ref = NULL;
    fx->image.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
    fx->image.reserved = 0u;
    return LV_OK;
}

lv_err m6b_fx_boot_create(m6b_fixture *fx, lv_diag *diag) {
    lv_boot_config bcfg;
    (void)diag;
    memset(&bcfg, 0, sizeof(bcfg));
    bcfg.arena = fx->arena;
    bcfg.cells = fx->cells;
    bcfg.handles = fx->handles;
    bcfg.loader = fx->loader;
    bcfg.faults = fx->faults;
    bcfg.mechanisms = &fx->mech;
    bcfg.trusted_commit = M6B_FX_COMMIT;
    bcfg.issuance_domain = M6B_FX_ISSUANCE_DOMAIN;
    bcfg.flags = 0u;
    bcfg.reserved = 0u;
    return lvmps_boot_create(&bcfg, &fx->boot);
}

lv_err m6b_fx_select_verify(m6b_fixture *fx, lv_diag *diag) {
    lv_err err = lvmps_boot_select(fx->boot, &fx->image, diag);
    if (err != LV_OK) return err;
    return lvmps_boot_verify_image(fx->boot, diag);
}

lv_err m6b_fx_load_group(m6b_fixture *fx, lv_diag *diag) {
    fx->initial_count = 0u;
    memset(&fx->services, 0, sizeof(fx->services));
    memset(fx->initial_records, 0, sizeof(fx->initial_records));
    return lvmps_boot_load_initial_group(fx->boot, &fx->plan, &fx->services,
                                         fx->initial_records, M6B_FX_MAX_INITIAL,
                                         &fx->initial_count, diag);
}

lv_err m6b_fx_commit(m6b_fixture *fx, lv_diag *diag) {
    return lvmps_boot_commit(fx->boot, diag);
}

lv_err m6b_fx_start(m6b_fixture *fx, const char *plugin_dir, lv_diag *diag) {
    lv_err err = m6b_fx_prepare(fx, plugin_dir, diag);
    if (err != LV_OK) return err;
    err = m6b_fx_boot_create(fx, diag);
    if (err != LV_OK) return err;
    err = m6b_fx_select_verify(fx, diag);
    if (err != LV_OK) return err;
    err = m6b_fx_load_group(fx, diag);
    if (err != LV_OK) return err;
    return m6b_fx_commit(fx, diag);
}

lv_err m6b_fx_make_cell(m6b_fixture *fx, lv_cell_id parent, uint64_t quota_units,
                        uint32_t max_inflight, lv_cell_id *out, lv_diag *diag) {
    lv_cell_spec spec;
    lv_err err;
    if (out == NULL) return LV_E_INTERNAL;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = LV_MODE_RESTRICTED;
    spec.roles = 0u;
    spec.image_ref = 0u;
    spec.max_inflight = max_inflight;
    spec.reserved = 0u;
    spec.quota_units = quota_units;
    err = lvmps_cell_core_add(fx->cells, &spec, out);
    if (err != LV_OK) {
        if (diag != NULL) { diag->status = err; diag->reason = LV_REASON_INTERNAL; }
        return err;
    }
    err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_LOADING);
    if (err == LV_OK) err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_READY);
    if (err == LV_OK) err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_RUNNING);
    if (err != LV_OK && diag != NULL) {
        diag->status = err;
        diag->reason = LV_REASON_INTERNAL;
    }
    return err;
}

lv_err m6b_fx_make_root(m6b_fixture *fx, uint64_t quota_units, uint32_t max_inflight,
                        lv_cell_id *out, lv_diag *diag) {
    lv_cell_id none;
    memset(&none, 0, sizeof(none));
    return m6b_fx_make_cell(fx, none, quota_units, max_inflight, out, diag);
}

/* --------------------------------------------------------- scratch / files */
int m6b_scratch_create(const char *tag, char *out, size_t cap) {
    static unsigned counter = 0;
    char tmpl[256];
    char safe[64];
    size_t j = 0;
    if (out == NULL || cap < 16) return -1;
    if (tag == NULL) tag = "m6b";
    for (size_t i = 0; tag[i] != '\0' && j + 1 < sizeof(safe); i++) {
        char c = tag[i];
        safe[j++] = (c == '/' || c == ' ' || c == '.') ? '_' : c;
    }
    safe[j] = '\0';
    counter++;
    (void)snprintf(tmpl, sizeof(tmpl), "/var/tmp/lv-mps-m6bv-%s-%ld-%u-XXXXXX",
                   safe, (long)getpid(), counter);
    char *d = mkdtemp(tmpl);
    if (d == NULL) return -1;
    if (strlen(d) + 1 > cap) {
        rmdir(d);
        return -1;
    }
    (void)snprintf(out, cap, "%s", d);
    return 0;
}

void m6b_scratch_rm(const char *path) {
    DIR *d;
    struct dirent *e;
    char child[1024];
    struct stat st;
    if (path == NULL || path[0] == '\0') return;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        (void)unlink(path);
        return;
    }
    d = opendir(path);
    if (d != NULL) {
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            (void)snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
            m6b_scratch_rm(child);
        }
        closedir(d);
    }
    (void)rmdir(path);
}

int m6b_write_file(const char *path, const void *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    const uint8_t *p = (const uint8_t *)data;
    size_t off = 0;
    if (fd < 0) return -1;
    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n <= 0) { close(fd); return -1; }
        off += (size_t)n;
    }
    if (close(fd) != 0) return -1;
    return 0;
}

int m6b_read_file(const char *path, void *buf, size_t cap, size_t *out_len) {
    int fd = open(path, O_RDONLY);
    uint8_t *p = (uint8_t *)buf;
    size_t off = 0;
    if (fd < 0) return -1;
    for (;;) {
        ssize_t n = read(fd, p + off, cap - off);
        if (n < 0) { close(fd); return -1; }
        if (n == 0) break;
        off += (size_t)n;
        if (off == cap) break;
    }
    close(fd);
    if (out_len != NULL) *out_len = off;
    return 0;
}

int m6b_file_size(const char *path, size_t *out_len) {
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    if (out_len != NULL) *out_len = (size_t)st.st_size;
    return 0;
}

int m6b_file_truncate(const char *path, size_t keep) {
    return truncate(path, (off_t)keep) == 0 ? 0 : -1;
}

int m6b_file_flip_byte(const char *path, size_t offset) {
    int fd = open(path, O_RDWR);
    uint8_t b = 0;
    if (fd < 0) return -1;
    if (pread(fd, &b, 1, (off_t)offset) != 1) { close(fd); return -1; }
    b ^= 0xffu;
    if (pwrite(fd, &b, 1, (off_t)offset) != 1) { close(fd); return -1; }
    if (close(fd) != 0) return -1;
    return 0;
}

static int m6b_find_rec(const char *dir, const char *needle, char *out, size_t cap,
                        size_t *out_size, size_t *best) {
    DIR *d = opendir(dir);
    struct dirent *e;
    char child[1024];
    if (d == NULL) return 0;
    while ((e = readdir(d)) != NULL) {
        struct stat st;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        (void)snprintf(child, sizeof(child), "%s/%s", dir, e->d_name);
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (strstr(child, "/.git/") != NULL) continue;
            if (m6b_find_rec(child, needle, out, cap, out_size, best)) { closedir(d); return 1; }
        } else if (S_ISREG(st.st_mode)) {
            if (needle != NULL && strstr(child, needle) == NULL) continue;
            if (strstr(child, "/.git/") != NULL) continue;
            if ((size_t)st.st_size > *best) {
                *best = (size_t)st.st_size;
                (void)snprintf(out, cap, "%s", child);
                if (out_size != NULL) *out_size = (size_t)st.st_size;
            }
        }
    }
    closedir(d);
    return *best > 0 ? 1 : 0;
}

static int m6b_has_git(const char *dir) {
    char p[1200];
    struct stat st;
    (void)snprintf(p, sizeof(p), "%s/.git", dir);
    return stat(p, &st) == 0;
}

static int m6b_find_git_rec(const char *dir, char *out, size_t cap) {
    DIR *d;
    struct dirent *e;
    char child[1024];
    struct stat st;
    if (m6b_has_git(dir)) {
        (void)snprintf(out, cap, "%s", dir);
        return 1;
    }
    d = opendir(dir);
    if (d == NULL) return 0;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        (void)snprintf(child, sizeof(child), "%s/%s", dir, e->d_name);
        if (lstat(child, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        if (m6b_find_git_rec(child, out, cap)) { closedir(d); return 1; }
    }
    closedir(d);
    return 0;
}

int m6b_find_git_repo(const char *dir, char *out, size_t cap) {
    if (dir == NULL || out == NULL) return -1;
    out[0] = '\0';
    return m6b_find_git_rec(dir, out, cap) ? 0 : -1;
}

static int m6b_contains_bytes(const uint8_t *buf, size_t len, const char *needle,
                              size_t *off) {
    size_t nl = strlen(needle);
    if (nl == 0 || nl > len) return 0;
    for (size_t i = 0; i + nl <= len; i++) {
        if (memcmp(buf + i, needle, nl) == 0) { *off = i; return 1; }
    }
    return 0;
}

static int m6b_find_content_rec(const char *dir, const char *needle, char *out,
                                size_t cap, size_t *out_size, size_t *out_offset) {
    DIR *d = opendir(dir);
    struct dirent *e;
    char child[1024];
    if (d == NULL) return 0;
    while ((e = readdir(d)) != NULL) {
        struct stat st;
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        (void)snprintf(child, sizeof(child), "%s/%s", dir, e->d_name);
        if (lstat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (m6b_find_content_rec(child, needle, out, cap, out_size, out_offset)) {
                closedir(d);
                return 1;
            }
        } else if (S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (8 * 1024 * 1024)) {
            uint8_t *buf = (uint8_t *)malloc((size_t)st.st_size);
            size_t got = 0, off = 0;
            if (buf == NULL) continue;
            if (m6b_read_file(child, buf, (size_t)st.st_size, &got) == 0 &&
                m6b_contains_bytes(buf, got, needle, &off)) {
                (void)snprintf(out, cap, "%s", child);
                if (out_size != NULL) *out_size = got;
                if (out_offset != NULL) *out_offset = off;
                free(buf);
                closedir(d);
                return 1;
            }
            free(buf);
        }
    }
    closedir(d);
    return 0;
}

int m6b_find_file_content(const char *dir, const char *needle, char *out, size_t cap,
                          size_t *out_size, size_t *out_offset) {
    if (dir == NULL || needle == NULL || out == NULL) return -1;
    out[0] = '\0';
    return m6b_find_content_rec(dir, needle, out, cap, out_size, out_offset) ? 0 : -1;
}

int m6b_find_file(const char *dir, const char *needle, char *out, size_t cap,
                  size_t *out_size) {
    size_t best = 0;
    out[0] = '\0';
    if (m6b_find_rec(dir, needle, out, cap, out_size, &best)) return 0;
    return -1;
}
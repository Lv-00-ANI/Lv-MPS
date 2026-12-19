/* M3 independent verification fixture implementation (V lane, task-41). */
#include "m3_fixture.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* ------------------------------------------------------------------ SHA-256 */

typedef struct m3_sha256 {
    uint32_t h[8];
    uint64_t bits;
    uint8_t buf[64];
    size_t used;
} m3_sha256;

static uint32_t m3_rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }

static const uint32_t m3_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

static void m3_sha256_block(m3_sha256 *s, const uint8_t *p) {
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
               ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = m3_rotr(w[i - 15], 7) ^ m3_rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = m3_rotr(w[i - 2], 17) ^ m3_rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = m3_rotr(e, 6) ^ m3_rotr(e, 11) ^ m3_rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + S1 + ch + m3_k[i] + w[i];
        uint32_t S0 = m3_rotr(a, 2) ^ m3_rotr(a, 13) ^ m3_rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void m3_sha256_init(m3_sha256 *s) {
    s->h[0] = 0x6a09e667u; s->h[1] = 0xbb67ae85u; s->h[2] = 0x3c6ef372u;
    s->h[3] = 0xa54ff53au; s->h[4] = 0x510e527fu; s->h[5] = 0x9b05688cu;
    s->h[6] = 0x1f83d9abu; s->h[7] = 0x5be0cd19u;
    s->bits = 0; s->used = 0;
}

static void m3_sha256_update(m3_sha256 *s, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    s->bits += (uint64_t)len * 8u;
    while (len > 0) {
        size_t take = 64u - s->used;
        if (take > len) take = len;
        memcpy(s->buf + s->used, p, take);
        s->used += take; p += take; len -= take;
        if (s->used == 64u) { m3_sha256_block(s, s->buf); s->used = 0; }
    }
}

static void m3_sha256_final(m3_sha256 *s, uint8_t out[32]) {
    uint8_t pad[72];
    size_t padlen;
    uint64_t bits = s->bits;
    memset(pad, 0, sizeof(pad));
    pad[0] = 0x80;
    padlen = (s->used < 56u) ? (56u - s->used) : (120u - s->used);
    m3_sha256_update(s, pad, padlen);
    for (int i = 0; i < 8; i++) pad[i] = (uint8_t)(bits >> (56 - 8 * i));
    s->bits = 0;
    m3_sha256_update(s, pad, 8);
    for (int i = 0; i < 8; i++) {
        out[i * 4] = (uint8_t)(s->h[i] >> 24);
        out[i * 4 + 1] = (uint8_t)(s->h[i] >> 16);
        out[i * 4 + 2] = (uint8_t)(s->h[i] >> 8);
        out[i * 4 + 3] = (uint8_t)s->h[i];
    }
}

static void m3_sha256_bytes(const void *data, size_t len, uint8_t out[32]) {
    m3_sha256 s;
    m3_sha256_init(&s);
    m3_sha256_update(&s, data, len);
    m3_sha256_final(&s, out);
}

static void m3_sha256_file_or_name(const char *path, const char *name,
                                   uint8_t out[32]) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        m3_sha256_bytes(name, strlen(name), out);
        return;
    }
    m3_sha256 s;
    uint8_t buf[8192];
    ssize_t n;
    m3_sha256_init(&s);
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        m3_sha256_update(&s, buf, (size_t)n);
    }
    close(fd);
    m3_sha256_final(&s, out);
}

/* ---------------------------------------------------------------- helpers */

const char *m3_plugin_dir(void) {
    static char fallback[M3_FX_PATH_MAX];
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') return d;
    d = getenv("LVMPS_M3_PLUGIN_DIR");
    if (d != NULL && d[0] != '\0') return d;
    (void)snprintf(fallback, sizeof(fallback), "build/linux/v111/kplug");
    return fallback;
}

lv_allow_entry m3_allow(uint32_t effect_kind, uint32_t target_type,
                        uint64_t max_units) {
    lv_allow_entry e;
    memset(&e, 0, sizeof(e));
    e.effect_kind = effect_kind;
    e.target_type = target_type;
    e.flags = LV_ALLOW_ENTRY_ALLOW;
    e.max_units = max_units;
    return e;
}

lv_allow_entry m3_deny(uint32_t effect_kind, uint32_t target_type,
                       uint64_t max_units) {
    lv_allow_entry e = m3_allow(effect_kind, target_type, max_units);
    e.flags = LV_ALLOW_ENTRY_DENY;
    return e;
}

static void m3_artifact_basename(const char *plugin_id, char *out, size_t cap) {
    size_t j = 0;
    if (plugin_id == NULL) plugin_id = "";
    for (size_t i = 0; plugin_id[i] != '\0' && j + 5 < cap; i++) {
        out[j++] = plugin_id[i] == '.' ? '_' : plugin_id[i];
    }
    out[j] = '\0';
    (void)snprintf(out + j, cap - j, ".so");
}

/* ---------------------------------------------------------------- prepare */

lv_err m3_fx_prepare(m3_fixture *fx, const char *plugin_dir, lv_diag *diag) {
    const lv_initial_material_desc *descs = NULL;
    uint32_t n = 0, i, p = 0;
    lv_err err;
    memset(fx, 0, sizeof(*fx));
    if (diag != NULL) lvmps_diag_clear(diag);
    if (plugin_dir == NULL) plugin_dir = m3_plugin_dir();
    (void)snprintf(fx->plugin_dir, sizeof(fx->plugin_dir), "%s", plugin_dir);

    fx->arena_bytes = M3_FX_ARENA_BYTES;
    fx->arena_mem = aligned_alloc(64u, fx->arena_bytes);
    if (fx->arena_mem == NULL) return LV_E_ARENA_FULL;
    err = lvmps_arena_create(fx->arena_mem, fx->arena_bytes, &fx->arena);
    if (err != LV_OK) return err;

    uint64_t boot_gen = lvmps_boot_generation();
    lv_handle_config hcfg;
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M3_FX_ISSUANCE_DOMAIN;
    hcfg.boot_generation = boot_gen;
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 128u;
    err = lvmps_handle_table_create(fx->arena, &hcfg, &fx->handles);
    if (err != LV_OK) return err;

    lv_cell_core_config ccfg;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = fx->arena;
    ccfg.realm = M3_FX_REALM;
    ccfg.max_cells = 64u;
    err = lvmps_cell_core_create(&ccfg, &fx->cells);
    if (err != LV_OK) return err;

    lv_fault_log_config fcfg;
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 128u;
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
    gcfg.issuance_domain = M3_FX_ISSUANCE_DOMAIN;
    gcfg.max_hooks = 16u;
    gcfg.max_tickets = 128u;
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
    lcfg.issuance_domain = M3_FX_ISSUANCE_DOMAIN;
    lcfg.max_plugins = 64u;
    lcfg.flags = 0u;
    err = lvmps_plugin_loader_create(&lcfg, &fx->loader);
    if (err != LV_OK) return err;

    err = lvmps_initial_catalog(&descs, &n);
    if (err != LV_OK || descs == NULL || n == 0u) return err != LV_OK ? err : LV_E_INTERNAL;
    fx->catalog_count = n;

    for (i = 0; i < n; i++) {
        if (!descs[i].available || !descs[i].required) continue;
        if (p >= M3_FX_MAX_INITIAL) return LV_E_ARENA_FULL;
        m3_artifact_basename(descs[i].plugin_id, fx->plan_artifacts[p],
                             sizeof(fx->plan_artifacts[p]));
        (void)snprintf(fx->plan_paths[p], sizeof(fx->plan_paths[p]), "%s/%s",
                       fx->plugin_dir, fx->plan_artifacts[p]);
        memset(&fx->plan_entries[p], 0, sizeof(fx->plan_entries[p]));
        fx->plan_entries[p].id = descs[i].id;
        fx->plan_entries[p].flags = 0u;
        fx->plan_entries[p].artifact = fx->plan_artifacts[p];
        fx->plan_entries[p].path = fx->plan_paths[p];

        (void)snprintf(fx->image_artifact_names[p],
                       sizeof(fx->image_artifact_names[p]), "%s",
                       fx->plan_artifacts[p]);
        memset(&fx->image_artifacts[p], 0, sizeof(fx->image_artifacts[p]));
        fx->image_artifacts[p].name = fx->image_artifact_names[p];
        fx->image_artifacts[p].digest.algorithm = LVMPS_DIGEST_SHA256;
        fx->image_artifacts[p].digest.reserved = 0u;
        m3_sha256_file_or_name(fx->plan_paths[p], fx->plan_artifacts[p],
                               fx->image_artifacts[p].digest.bytes);
        p++;
    }
    fx->plan_count = p;

    memset(&fx->plan, 0, sizeof(fx->plan));
    fx->plan.struct_size = (uint32_t)sizeof(fx->plan);
    fx->plan.flags = 0u;
    fx->plan.entries = fx->plan_entries;
    fx->plan.entry_count = fx->plan_count;

    memset(&fx->image, 0, sizeof(fx->image));
    fx->image.repo = "lv-mps-m3v-probe";
    fx->image.commit = M3_FX_COMMIT;
    fx->image.image_format = LVMPS_IMAGE_FORMAT_VERSION;
    fx->image.abi_major = LVMPS_ABI_MAJOR;
    fx->image.abi_minor = LVMPS_ABI_MINOR;
    fx->image.abi_patch = LVMPS_ABI_PATCH;
    fx->image.codec_version = LVMPS_CODEC_VERSION;
    fx->image.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    fx->image.artifacts = fx->image_artifacts;
    fx->image.artifact_count = p;
    fx->image.manifest_root = "m3v-probe-manifest";
    fx->image.compat_manifest = "m3v-probe-compat";
    fx->image.signature_ref = NULL;
    fx->image.flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
    fx->image.reserved = 0u;
    return LV_OK;
}

lv_err m3_fx_boot_create(m3_fixture *fx, lv_diag *diag) {
    lv_boot_config bcfg;
    memset(&bcfg, 0, sizeof(bcfg));
    bcfg.arena = fx->arena;
    bcfg.cells = fx->cells;
    bcfg.handles = fx->handles;
    bcfg.loader = fx->loader;
    bcfg.faults = fx->faults;
    bcfg.mechanisms = &fx->mech;
    bcfg.trusted_commit = M3_FX_COMMIT;
    bcfg.issuance_domain = M3_FX_ISSUANCE_DOMAIN;
    bcfg.flags = 0u;
    bcfg.reserved = 0u;
    return lvmps_boot_create(&bcfg, &fx->boot);
}

lv_err m3_fx_select_verify(m3_fixture *fx, lv_diag *diag) {
    lv_err err = lvmps_boot_select(fx->boot, &fx->image, diag);
    if (err != LV_OK) return err;
    return lvmps_boot_verify_image(fx->boot, diag);
}

lv_err m3_fx_load_group(m3_fixture *fx, lv_diag *diag) {
    fx->initial_count = 0u;
    memset(&fx->services, 0, sizeof(fx->services));
    memset(fx->initial_records, 0, sizeof(fx->initial_records));
    return lvmps_boot_load_initial_group(fx->boot, &fx->plan, &fx->services,
                                         fx->initial_records, M3_FX_MAX_INITIAL,
                                         &fx->initial_count, diag);
}

lv_err m3_fx_commit(m3_fixture *fx, lv_diag *diag) {
    return lvmps_boot_commit(fx->boot, diag);
}

lv_err m3_fx_start(m3_fixture *fx, const char *plugin_dir, lv_diag *diag) {
    lv_err err = m3_fx_prepare(fx, plugin_dir, diag);
    if (err != LV_OK) return err;
    err = m3_fx_boot_create(fx, diag);
    if (err != LV_OK) return err;
    err = m3_fx_select_verify(fx, diag);
    if (err != LV_OK) return err;
    err = m3_fx_load_group(fx, diag);
    if (err != LV_OK) return err;
    return m3_fx_commit(fx, diag);
}

lv_err m3_fx_make_task(m3_fixture *fx, lv_cell_id parent, uint64_t quota_units,
                       uint32_t max_inflight, lv_cell_id *out_task,
                       lv_diag *diag) {
    lv_cell_spec spec;
    lv_err err;
    if (out_task == NULL) return LV_E_INTERNAL;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = LV_MODE_RESTRICTED;
    spec.roles = 0u;
    spec.image_ref = 0u;
    spec.max_inflight = max_inflight;
    spec.reserved = 0u;
    spec.quota_units = quota_units;
    err = lvmps_cell_core_add(fx->cells, &spec, out_task);
    if (err != LV_OK) {
        if (diag != NULL) { diag->status = err; diag->reason = LV_REASON_INTERNAL; }
        return err;
    }
    err = lvmps_cell_core_transition(fx->cells, out_task, LV_CELL_LOADING);
    if (err == LV_OK) err = lvmps_cell_core_transition(fx->cells, out_task, LV_CELL_READY);
    if (err == LV_OK) err = lvmps_cell_core_transition(fx->cells, out_task, LV_CELL_RUNNING);
    if (err != LV_OK && diag != NULL) {
        diag->status = err; diag->reason = LV_REASON_INTERNAL;
    }
    return err;
}

lv_err m3_fx_issue_target(m3_fixture *fx, lv_cell_id owner, uint32_t type_tag,
                          uint32_t mode, lv_handle *out, lv_diag *diag) {
    lv_handle_spec spec;
    lv_err err;
    if (out == NULL) return LV_E_INTERNAL;
    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = type_tag;
    spec.mode = mode;
    spec.flags = 0u;
    spec.reserved = 0u;
    err = lvmps_handle_issue(fx->handles, &spec, out);
    if (err != LV_OK && diag != NULL) {
        diag->status = err; diag->reason = LV_REASON_INTERNAL;
    }
    return err;
}

lv_err m3_fx_request(m3_fixture *fx, lv_cell_id actor, lv_handle target,
                     uint32_t target_type, uint32_t effect_kind,
                     uint32_t reserved_units, lv_gate_request *out,
                     lv_diag *diag) {
    lv_err err;
    lv_mono_time now;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out));
    err = lvmps_gate_op_id(fx->gate, &out->op);
    if (err != LV_OK) return err;
    err = lvmps_clock_mono(&now);
    if (err != LV_OK) return err;
    out->actor = actor;
    out->target = target;
    out->target_type = target_type;
    out->mode = LV_MODE_RESTRICTED;
    out->effect_kind = effect_kind;
    out->reserved_units = reserved_units;
    memset(&out->versions, 0, sizeof(out->versions));
    out->deadline.ns = now.ns + 60000000000ull;
    out->deadline.boot_generation = now.boot_generation;
    out->disposal_ref = 0u;
    out->flags = 0u;
    out->reserved = 0u;
    (void)diag;
    return LV_OK;
}

lv_err m3_fx_bind_task(m3_fixture *fx, lv_cell_id task,
                       const lv_allow_entry *entries, uint32_t entry_count,
                       uint64_t type_version, uint64_t policy_version,
                       lv_allow_binding *out_binding,
                       lv_auth_binding_record *out_auth, lv_diag *diag) {
    lv_err err;
    lv_allow_view_spec vspec;
    lv_allow_view_info vinfo;
    lv_allow_binding binding;
    lv_auth_binding_record auth;
    lv_gate_versions gv;
    if (fx->services.constraint == NULL || fx->services.kernel_auth == NULL) {
        return LV_E_NOT_READY;
    }
    memset(&vspec, 0, sizeof(vspec));
    vspec.struct_size = (uint32_t)sizeof(vspec);
    vspec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1;
    vspec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vspec.flags = 0u;
    vspec.entry_count = entry_count;
    vspec.entry_size = (uint32_t)sizeof(lv_allow_entry);
    vspec.entries = entries;
    memset(&vinfo, 0, sizeof(vinfo));
    err = fx->services.constraint->compile(fx->services.constraint->ctx, &vspec,
                                           &vinfo, diag);
    if (err != LV_OK) return err;
    memset(&binding, 0, sizeof(binding));
    err = fx->services.constraint->install(fx->services.constraint->ctx, &task,
                                           vinfo.view_id, vinfo.view_version,
                                           &binding, diag);
    if (err != LV_OK) return err;
    memset(&auth, 0, sizeof(auth));
    auth.struct_size = (uint32_t)sizeof(auth);
    auth.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
    auth.flags = 0u;
    auth.task = task;
    auth.policy_version = policy_version;
    auth.binding_gen = 1u;
    auth.task_gen = 1u;
    auth.auth_version = 0u;
    err = fx->services.kernel_auth->bind(fx->services.kernel_auth->ctx, &auth,
                                         &auth, diag);
    if (err != LV_OK) return err;

    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = binding.view_epoch;
    gv.service_gen = 1u;
    gv.binding_gen = auth.binding_gen;
    gv.task_gen = auth.task_gen;
    gv.type_version = type_version;
    gv.auth_version = auth.auth_version;
    gv.constraint_version = binding.constraint_version;
    gv.disposal_version = 0u;
    err = lvmps_gate_set_versions(fx->gate, &task, &gv, diag);
    if (err != LV_OK) return err;
    if (out_binding != NULL) *out_binding = binding;
    if (out_auth != NULL) *out_auth = auth;
    return LV_OK;
}

int m3_fx_copy_plugin_dir(const char *src, char *dst, size_t dst_cap) {
    char tmpl[] = "/var/tmp/m3v-plug-XXXXXX";
    char *d;
    DIR *dir;
    struct dirent *de;
    if (src == NULL || dst == NULL || dst_cap < 64u) return -1;
    d = mkdtemp(tmpl);
    if (d == NULL) return -1;
    (void)snprintf(dst, dst_cap, "%s", d);
    dir = opendir(src);
    if (dir == NULL) return -1;
    while ((de = readdir(dir)) != NULL) {
        char sp[1024], dp[1024];
        int in, out;
        ssize_t n;
        uint8_t buf[8192];
        size_t len = strlen(de->d_name);
        if (len < 3 || strcmp(de->d_name + len - 3, ".so") != 0) continue;
        (void)snprintf(sp, sizeof(sp), "%s/%s", src, de->d_name);
        (void)snprintf(dp, sizeof(dp), "%s/%s", d, de->d_name);
        in = open(sp, O_RDONLY);
        if (in < 0) continue;
        out = open(dp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (out < 0) { close(in); continue; }
        while ((n = read(in, buf, sizeof(buf))) > 0) {
            ssize_t off = 0;
            while (off < n) {
                ssize_t w = write(out, buf + off, (size_t)(n - off));
                if (w <= 0) break;
                off += w;
            }
        }
        close(in);
        close(out);
        (void)chmod(dp, 0755);
    }
    closedir(dir);
    return 0;
}
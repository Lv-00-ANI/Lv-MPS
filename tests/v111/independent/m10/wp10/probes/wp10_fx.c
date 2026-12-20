/* M10 WP-11/12 independent public-ABI fixture implementation. */
#define _POSIX_C_SOURCE 200809L
#include "wp10_fx.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const lv_faults_ops *lvmps_faults_ops_v1(void);
const lv_effect_ops *lvmps_effect_ops_v1(void);

/* ---------------- SHA-256 (public image digest format) ---------------- */
typedef struct m10_sha { uint32_t h[8]; uint64_t bits; uint8_t buf[64]; size_t used; } m10_sha;
static uint32_t m10_rotr(uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); }
static const uint32_t m10_k[64] = {
    0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
    0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
    0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
    0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
    0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
    0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
    0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
    0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u};
static void m10_block(m10_sha *s, const uint8_t *p) {
    uint32_t w[64], a,b,c,d,e,f,g,h;
    for (int i = 0; i < 16; i++) w[i] = ((uint32_t)p[i*4]<<24)|((uint32_t)p[i*4+1]<<16)|((uint32_t)p[i*4+2]<<8)|(uint32_t)p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = m10_rotr(w[i-15],7)^m10_rotr(w[i-15],18)^(w[i-15]>>3);
        uint32_t s1 = m10_rotr(w[i-2],17)^m10_rotr(w[i-2],19)^(w[i-2]>>10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    a=s->h[0];b=s->h[1];c=s->h[2];d=s->h[3];e=s->h[4];f=s->h[5];g=s->h[6];h=s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1=m10_rotr(e,6)^m10_rotr(e,11)^m10_rotr(e,25), ch=(e&f)^(~e&g);
        uint32_t t1=h+S1+ch+m10_k[i]+w[i];
        uint32_t S0=m10_rotr(a,2)^m10_rotr(a,13)^m10_rotr(a,22), maj=(a&b)^(a&c)^(b&c);
        uint32_t t2=S0+maj; h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;
    }
    s->h[0]+=a;s->h[1]+=b;s->h[2]+=c;s->h[3]+=d;s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;
}
static void m10_upd(m10_sha *s, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data; s->bits += (uint64_t)len * 8u;
    while (len > 0u) { size_t take = 64u - s->used; if (take > len) take = len; memcpy(s->buf + s->used, p, take); s->used += take; p += take; len -= take; if (s->used == 64u) { m10_block(s, s->buf); s->used = 0u; } }
}
static void m10_sha_bytes(const void *data, size_t len, uint8_t out[32]) {
    m10_sha s; uint8_t pad[72]; uint64_t bits; memset(&s, 0, sizeof(s));
    s.h[0]=0x6a09e667u;s.h[1]=0xbb67ae85u;s.h[2]=0x3c6ef372u;s.h[3]=0xa54ff53au;s.h[4]=0x510e527fu;s.h[5]=0x9b05688cu;s.h[6]=0x1f83d9abu;s.h[7]=0x5be0cd19u;
    m10_upd(&s, data, len); bits = s.bits; memset(pad, 0, sizeof(pad)); pad[0] = 0x80u;
    m10_upd(&s, pad, s.used < 56u ? 56u - s.used : 120u - s.used);
    for (int i = 0; i < 8; i++) pad[i] = (uint8_t)(bits >> (56 - 8*i));
    m10_upd(&s, pad, 8u);
    for (int i = 0; i < 8; i++) { out[i*4]=(uint8_t)(s.h[i]>>24); out[i*4+1]=(uint8_t)(s.h[i]>>16); out[i*4+2]=(uint8_t)(s.h[i]>>8); out[i*4+3]=(uint8_t)s.h[i]; }
}
static void m10_sha_file(const char *path, uint8_t out[32]) {
    int fd = open(path, O_RDONLY); uint8_t buf[8192]; ssize_t n; m10_sha s;
    memset(&s, 0, sizeof(s)); s.h[0]=0x6a09e667u;s.h[1]=0xbb67ae85u;s.h[2]=0x3c6ef372u;s.h[3]=0xa54ff53au;s.h[4]=0x510e527fu;s.h[5]=0x9b05688cu;s.h[6]=0x1f83d9abu;s.h[7]=0x5be0cd19u;
    if (fd < 0) { m10_sha_bytes(path, strlen(path), out); return; }
    while ((n = read(fd, buf, sizeof(buf))) > 0) m10_upd(&s, buf, (size_t)n);
    close(fd); const uint64_t bits = s.bits; uint8_t pad[72]; memset(pad, 0, sizeof(pad)); pad[0]=0x80u;
    m10_upd(&s, pad, s.used < 56u ? 56u - s.used : 120u - s.used);
    for (int i = 0; i < 8; i++) pad[i] = (uint8_t)(bits >> (56 - 8*i));
    m10_upd(&s, pad, 8u);
    for (int i = 0; i < 8; i++) { out[i*4]=(uint8_t)(s.h[i]>>24); out[i*4+1]=(uint8_t)(s.h[i]>>16); out[i*4+2]=(uint8_t)(s.h[i]>>8); out[i*4+3]=(uint8_t)s.h[i]; }
}

const char *m10_plugin_dir(void) {
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') return d;
    d = getenv("LVMPS_M10_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') return d;
    return "build/linux/v111/kplug";
}

static void m10_artifact_basename(const char *plugin_id, char *out, size_t cap) {
    size_t j = 0; if (plugin_id == NULL) plugin_id = "";
    for (size_t i = 0; plugin_id[i] != '\0' && j + 5 < cap; i++) out[j++] = plugin_id[i] == '.' ? '_' : plugin_id[i];
    out[j] = '\0'; (void)snprintf(out + j, cap - j, ".so");
}

static lv_err m10_prepare(m10_fx *fx, const char *plugin_dir, lv_diag *diag) {
    const lv_initial_material_desc *descs = NULL; uint32_t n = 0, i, p = 0; lv_err err;
    memset(fx, 0, sizeof(*fx)); if (diag != NULL) lvmps_diag_clear(diag);
    if (plugin_dir == NULL) plugin_dir = m10_plugin_dir();
    (void)snprintf(fx->plugin_dir, sizeof(fx->plugin_dir), "%s", plugin_dir);
    fx->arena_bytes = M10_FX_ARENA_BYTES;
    fx->arena_mem = aligned_alloc(64u, fx->arena_bytes); if (fx->arena_mem == NULL) return LV_E_ARENA_FULL;
    err = lvmps_arena_create(fx->arena_mem, fx->arena_bytes, &fx->arena); if (err != LV_OK) return err;
    uint64_t boot_gen = lvmps_boot_generation();
    lv_handle_config hcfg; memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M10_FX_ISSUANCE_DOMAIN; hcfg.boot_generation = boot_gen; hcfg.pool_epoch = 1u; hcfg.capacity = 128u;
    err = lvmps_handle_table_create(fx->arena, &hcfg, &fx->handles); if (err != LV_OK) return err;
    lv_cell_core_config ccfg; memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = fx->arena; ccfg.realm = M10_FX_REALM; ccfg.max_cells = 128u;
    err = lvmps_cell_core_create(&ccfg, &fx->cells); if (err != LV_OK) return err;
    lv_fault_log_config fcfg; memset(&fcfg, 0, sizeof(fcfg)); fcfg.capacity = 256u; fcfg.reserved = 16u;
    err = lvmps_fault_log_create(fx->arena, &fcfg, &fx->faults); if (err != LV_OK) return err;
    err = lvmps_judge_create(fx->arena, &fx->judge); if (err != LV_OK) return err;
    lv_gate_config gcfg; memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = fx->arena; gcfg.handles = fx->handles; gcfg.cells = fx->cells; gcfg.faults = fx->faults;
    gcfg.issuance_domain = M10_FX_ISSUANCE_DOMAIN; gcfg.max_hooks = 16u; gcfg.max_tickets = 128u;
    gcfg.required_hook_kinds = LV_GATE_REQUIRE_CHECK | LV_GATE_REQUIRE_AUTH; gcfg.flags = 0u;
    err = lvmps_gate_create(&gcfg, &fx->gate); if (err != LV_OK) return err;
    memset(&fx->mech, 0, sizeof(fx->mech));
    fx->mech.api_version = LVMPS_MECHANISM_API_VERSION; fx->mech.struct_size = (uint32_t)sizeof(fx->mech);
    fx->mech.capability_mask = LV_MECH_ARENA_ALLOC | LV_MECH_HANDLE_REQUIRE | LV_MECH_GATE_ADMIT |
        LV_MECH_GATE_FINISH | LV_MECH_FAULT_EMIT | LV_MECH_CLOCK_MONO | LV_MECH_CLOCK_WALL | LV_MECH_JUDGE_DECIDE;
    fx->mech.arena_alloc = lvmps_arena_alloc; fx->mech.handle_require = lvmps_handle_require;
    fx->mech.gate_admit = lvmps_gate_admit; fx->mech.gate_finish = lvmps_gate_finish;
    fx->mech.fault_emit = lvmps_fault_emit; fx->mech.clock_mono = lvmps_clock_mono;
    fx->mech.clock_wall = lvmps_clock_wall; fx->mech.judge_decide = lvmps_judge_decide;
    lv_plugin_loader_config lcfg; memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = fx->arena; lcfg.cells = fx->cells; lcfg.handles = fx->handles; lcfg.gate = fx->gate;
    lcfg.faults = fx->faults; lcfg.judge = fx->judge; lcfg.mechanisms = &fx->mech;
    lcfg.issuance_domain = M10_FX_ISSUANCE_DOMAIN; lcfg.max_plugins = 64u; lcfg.flags = 0u;
    err = lvmps_plugin_loader_create(&lcfg, &fx->loader); if (err != LV_OK) return err;
    err = lvmps_initial_catalog(&descs, &n); if (err != LV_OK || descs == NULL || n == 0u) return err != LV_OK ? err : LV_E_INTERNAL;
    for (i = 0; i < n; i++) {
        if (!descs[i].available || !descs[i].required) continue;
        if (p >= M10_FX_MAX_INITIAL) return LV_E_ARENA_FULL;
        m10_artifact_basename(descs[i].plugin_id, fx->plan_artifacts[p], sizeof(fx->plan_artifacts[p]));
        (void)snprintf(fx->plan_paths[p], sizeof(fx->plan_paths[p]), "%s/%s", fx->plugin_dir, fx->plan_artifacts[p]);
        memset(&fx->plan_entries[p], 0, sizeof(fx->plan_entries[p]));
        fx->plan_entries[p].id = descs[i].id; fx->plan_entries[p].flags = 0u;
        fx->plan_entries[p].artifact = fx->plan_artifacts[p]; fx->plan_entries[p].path = fx->plan_paths[p];
        (void)snprintf(fx->image_artifact_names[p], sizeof(fx->image_artifact_names[p]), "%s", fx->plan_artifacts[p]);
        memset(&fx->image_artifacts[p], 0, sizeof(fx->image_artifacts[p]));
        fx->image_artifacts[p].name = fx->image_artifact_names[p];
        fx->image_artifacts[p].digest.algorithm = LVMPS_DIGEST_SHA256; fx->image_artifacts[p].digest.reserved = 0u;
        m10_sha_file(fx->plan_paths[p], fx->image_artifacts[p].digest.bytes);
        p++;
    }
    fx->plan_count = p;
    memset(&fx->plan, 0, sizeof(fx->plan)); fx->plan.struct_size = (uint32_t)sizeof(fx->plan);
    fx->plan.entries = fx->plan_entries; fx->plan.entry_count = fx->plan_count;
    memset(&fx->image, 0, sizeof(fx->image));
    fx->image.repo = "lv-mps-m10-wp1112-probe"; fx->image.commit = M10_FX_COMMIT;
    fx->image.image_format = LVMPS_IMAGE_FORMAT_VERSION; fx->image.abi_major = LVMPS_ABI_MAJOR;
    fx->image.abi_minor = LVMPS_ABI_MINOR; fx->image.abi_patch = LVMPS_ABI_PATCH;
    fx->image.codec_version = LVMPS_CODEC_VERSION; fx->image.type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    fx->image.artifacts = fx->image_artifacts; fx->image.artifact_count = p;
    fx->image.manifest_root = "m10v-probe-manifest"; fx->image.compat_manifest = "m10v-probe-compat";
    fx->image.signature_ref = NULL; fx->image.flags = LV_IMAGE_FLAG_DEV_UNSIGNED; fx->image.reserved = 0u;
    return LV_OK;
}

lv_err m10_fx_start(m10_fx *fx, const char *plugin_dir, lv_diag *diag) {
    lv_err err = m10_prepare(fx, plugin_dir, diag); if (err != LV_OK) return err;
    lv_boot_config bcfg; memset(&bcfg, 0, sizeof(bcfg));
    bcfg.arena = fx->arena; bcfg.cells = fx->cells; bcfg.handles = fx->handles; bcfg.loader = fx->loader;
    bcfg.faults = fx->faults; bcfg.mechanisms = &fx->mech; bcfg.trusted_commit = M10_FX_COMMIT;
    bcfg.issuance_domain = M10_FX_ISSUANCE_DOMAIN; bcfg.flags = 0u; bcfg.reserved = 0u;
    err = lvmps_boot_create(&bcfg, &fx->boot); if (err != LV_OK) return err;
    err = lvmps_boot_select(fx->boot, &fx->image, diag); if (err != LV_OK) return err;
    err = lvmps_boot_verify_image(fx->boot, diag); if (err != LV_OK) return err;
    fx->initial_count = 0u; memset(&fx->services, 0, sizeof(fx->services)); memset(fx->initial_records, 0, sizeof(fx->initial_records));
    err = lvmps_boot_load_initial_group(fx->boot, &fx->plan, &fx->services, fx->initial_records, M10_FX_MAX_INITIAL, &fx->initial_count, diag);
    if (err != LV_OK) return err;
    return lvmps_boot_commit(fx->boot, diag);
}

typedef const void *(*m10_ops_entry_fn)(void);
static lv_err m10_load_kplug(m10_fx *fx, const char *soname, const char *expected_id, uint64_t *out_load, lv_diag *diag) {
    char path[M10_FX_PATH_MAX + 64]; lv_plugin_load_spec spec; lv_plugin_load_record rec; lv_err err;
    (void)snprintf(path, sizeof(path), "%s/%s", fx->plugin_dir, soname);
    memset(&spec, 0, sizeof(spec)); spec.role = LV_PLUGIN_ROLE_KERNEL; spec.cell_max_inflight = 8u; spec.cell_quota_units = 4096u;
    memset(&rec, 0, sizeof(rec));
    err = lvmps_plugin_loader_load(fx->loader, path, &spec, &rec, diag);
    if (err != LV_OK) return err;
    if (rec.state != LV_PLUGIN_ACTIVE) { if (diag != NULL) { diag->status = LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY; diag->detail = "m10: kplug not ACTIVE"; } return LV_E_NOT_READY; }
    if (expected_id != NULL && (rec.plugin_id == NULL || strcmp(rec.plugin_id, expected_id) != 0)) { if (diag != NULL) { diag->status = LV_E_TYPE_MISMATCH; diag->reason = LV_REASON_TYPE_MISMATCH; diag->detail = "m10: kplug id mismatch"; } return LV_E_TYPE_MISMATCH; }
    *out_load = rec.load_id; return LV_OK;
}
static lv_err m10_resolve_ops(m10_fx *fx, uint64_t load_id, const char *symbol, const void **out, lv_diag *diag) {
    void *p = NULL; m10_ops_entry_fn fn; const void *ops; lv_err err;
    err = lvmps_plugin_loader_resolve(fx->loader, load_id, symbol, &p);
    if (err != LV_OK || p == NULL) { if (diag != NULL) { diag->status = err != LV_OK ? err : LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY; diag->detail = "m10: ops symbol unresolved"; } return err != LV_OK ? err : LV_E_NOT_READY; }
    fn = (m10_ops_entry_fn)p; ops = fn(); if (ops == NULL) { if (diag != NULL) { diag->status = LV_E_NOT_READY; diag->reason = LV_REASON_NOT_READY; diag->detail = "m10: ops entry NULL"; } return LV_E_NOT_READY; }
    *out = ops; return LV_OK;
}
static lv_err m10_probe_zero(void *ctx, const lv_cell_id *cell, lv_lifecycle_pending *out) {
    (void)ctx; (void)cell; if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out)); out->struct_size = (uint32_t)sizeof(*out); return LV_OK;
}

lv_err m10_fx_services(m10_fx *fx, lv_diag *diag) {
    lv_err err; lv_protocol_system_config pcfg; lv_lifecycle_config lcfg; const void *ops = NULL;
    if (fx->services_ready) return LV_OK;
    err = m10_load_kplug(fx, "kplug_protocol_system.so", "kplug.protocol_system", &fx->load_proto, diag); if (err != LV_OK) return err;
    err = m10_resolve_ops(fx, fx->load_proto, LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL, &ops, diag); if (err != LV_OK) return err;
    fx->proto = (const lv_protocol_system_ops *)ops;
    err = m10_load_kplug(fx, "kplug_lifecycle.so", "kplug.lifecycle", &fx->load_life, diag); if (err != LV_OK) return err;
    ops = NULL; err = m10_resolve_ops(fx, fx->load_life, LVMPS_LIFECYCLE_OPS_SYMBOL, &ops, diag); if (err != LV_OK) return err;
    fx->life = (const lv_lifecycle_ops *)ops;
    memset(&pcfg, 0, sizeof(pcfg)); pcfg.struct_size = (uint32_t)sizeof(pcfg);
    pcfg.arena = fx->arena; pcfg.cells = fx->cells; pcfg.gate = fx->gate; pcfg.faults = fx->faults;
    pcfg.max_definitions = 64u; pcfg.max_instances = 64u; pcfg.max_groups = 32u; pcfg.max_implementations = 32u; pcfg.max_domains = 16u;
    err = fx->proto->configure(fx->proto->ctx, &pcfg, diag); if (err != LV_OK) return err;
    memset(&lcfg, 0, sizeof(lcfg)); lcfg.struct_size = (uint32_t)sizeof(lcfg);
    lcfg.arena = fx->arena; lcfg.cells = fx->cells; lcfg.gate = fx->gate; lcfg.faults = fx->faults;
    lcfg.probe = m10_probe_zero; lcfg.probe_ctx = NULL;
    lcfg.max_tasks = 32u; lcfg.max_transfers = 16u; lcfg.max_ends = 16u;
    err = fx->life->configure(fx->life->ctx, &lcfg, diag); if (err != LV_OK) return err;
    fx->services_ready = 1; return LV_OK;
}

static lv_err m10_clock(void *ctx, lv_mono_time *out) {
    m10_fx *fx = (m10_fx *)ctx;
    if (fx == NULL || out == NULL) return LV_E_INTERNAL;
    *out = fx->now;
    return LV_OK;
}

lv_err m10_fx_effects_open(m10_fx *fx, lv_diag *diag) {
    const lv_faults_ops *fo = lvmps_faults_ops_v1(); lv_err err;
    if (fx->effects_ready) return LV_OK;
    fx->eo = lvmps_effect_ops_v1();
    if (fo == NULL || fo->open == NULL || fx->eo == NULL || fx->eo->open == NULL) return LV_E_NOT_READY;
    fx->now.ns = UINT64_C(1000000000); fx->now.boot_generation = lvmps_boot_generation();
    {
        lv_faults_config fc; memset(&fc, 0, sizeof(fc)); memset(diag, 0, sizeof(*diag));
        fc.struct_size = (uint32_t)sizeof(fc); fc.arena = fx->arena; fc.writer_id = UINT64_C(0x6d313066);
        fc.max_facts = 256u; fc.max_audits = 256u; fc.max_pending_reports = 64u;
        fc.report_policy.struct_size = (uint32_t)sizeof(fc.report_policy);
        fc.report_policy.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        fc.report_policy.batch_limit = 8u; fc.report_policy.max_pending = 64u; fc.report_policy.max_retries = 2u;
        fc.clock = m10_clock; fc.clock_ctx = fx;
        err = fo->open(fo->ctx, &fc, &fx->fault_svc, diag); if (err != LV_OK) return err;
    }
    {
        lv_effects_config ec; memset(&ec, 0, sizeof(ec)); memset(diag, 0, sizeof(*diag));
        ec.struct_size = (uint32_t)sizeof(ec); ec.arena = fx->arena; ec.store = NULL; ec.store_handle = NULL;
        ec.faults = fo; ec.faults_handle = fx->fault_svc; ec.writer_id = UINT64_C(0x6d316566);
        ec.max_templates = 32u; ec.max_domains = 32u; ec.max_contributions = 64u; ec.max_disposal_records = 64u; ec.max_evidence = 16u;
        ec.default_required_durability = (uint32_t)LV_AT0_CONTEXT; ec.default_timeout_ns = 0u;
        ec.clock = m10_clock; ec.clock_ctx = fx;
        err = fx->eo->open(fx->eo->ctx, &ec, &fx->effects, diag); if (err != LV_OK) return err;
    }
    fx->effects_ready = 1; return LV_OK;
}

lv_err m10_cell(m10_fx *fx, lv_cell_id parent, uint32_t roles, uint32_t max_inflight, uint64_t quota_units, lv_cell_id *out) {
    lv_cell_spec s; lv_err err; memset(&s, 0, sizeof(s));
    s.parent = parent; s.mode = LV_MODE_RESTRICTED; s.roles = roles; s.image_ref = 0u;
    s.max_inflight = max_inflight; s.quota_units = quota_units;
    err = lvmps_cell_core_add(fx->cells, &s, out); if (err != LV_OK) return err;
    err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_LOADING); if (err == LV_OK) err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_READY);
    if (err == LV_OK) err = lvmps_cell_core_transition(fx->cells, out, LV_CELL_RUNNING);
    return err;
}

static lv_err m10_task_common(m10_fx *fx, lv_cell_id parent, const char *subject,
                              uint32_t roles, uint32_t struct_size, int legacy,
                              lv_cell_id *out_cell, lv_task_info *out_info,
                              lv_diag *diag) {
    lv_task_spec ts; lv_err err; memset(&ts, 0, sizeof(ts));
    ts.struct_size = struct_size; ts.parent = parent; ts.plan_version = 1u; ts.task_set_id = UINT64_C(0x1010);
    ts.quota_source = UINT64_C(0x2020); ts.quota_units = 100u; ts.max_inflight = 4u; ts.mode = LV_MODE_RESTRICTED;
    ts.allowed_effects = LV_TASK_EFFECT_STATE; ts.on_expiry = LV_TASK_EXPIRY_CANCEL;
    ts.subject = subject; ts.output_contract = "m10-output"; ts.goal = "m10-goal";
    if (!legacy) ts.roles = roles;
    if (out_info != NULL) memset(out_info, 0, sizeof(*out_info));
    if (out_cell != NULL) memset(out_cell, 0, sizeof(*out_cell));
    err = fx->life->create_task(fx->life->ctx, &ts, out_cell, out_info, diag); return err;
}

lv_err m10_task(m10_fx *fx, lv_cell_id parent, const char *subject, lv_cell_id *out_cell, lv_task_info *out_info, lv_diag *diag) {
    return m10_task_common(fx, parent, subject, 0u, (uint32_t)sizeof(lv_task_spec), 0, out_cell, out_info, diag);
}
lv_err m10_task_roles(m10_fx *fx, lv_cell_id parent, const char *subject, uint32_t roles, lv_cell_id *out_cell, lv_task_info *out_info, lv_diag *diag) {
    return m10_task_common(fx, parent, subject, roles, (uint32_t)sizeof(lv_task_spec), 0, out_cell, out_info, diag);
}
lv_err m10_task_legacy(m10_fx *fx, lv_cell_id parent, const char *subject, lv_cell_id *out_cell, lv_task_info *out_info, lv_diag *diag) {
    return m10_task_common(fx, parent, subject, 0u, (uint32_t)LVMPS_TASK_SPEC_V1_SIZE, 1, out_cell, out_info, diag);
}
lv_err m10_task_bad_size(m10_fx *fx, lv_cell_id parent, const char *subject, uint32_t bad_size, lv_cell_id *out_cell, lv_task_info *out_info, lv_diag *diag) {
    return m10_task_common(fx, parent, subject, 0u, bad_size, 0, out_cell, out_info, diag);
}

lv_allow_entry m10_allow(uint32_t effect_kind, uint32_t target_type, uint64_t max_units) {
    lv_allow_entry e; memset(&e, 0, sizeof(e)); e.effect_kind = effect_kind; e.target_type = target_type; e.flags = LV_ALLOW_ENTRY_ALLOW; e.max_units = max_units; return e;
}

lv_err m10_bind(m10_fx *fx, lv_cell_id cell, const lv_allow_entry *entries, uint32_t entry_count, uint64_t type_version, uint64_t policy_version, lv_allow_binding *out_binding, lv_auth_binding_record *out_auth, lv_diag *diag) {
    lv_err err; lv_allow_view_spec vspec; lv_allow_view_info vinfo; lv_allow_binding binding; lv_auth_binding_record auth; lv_gate_versions gv;
    if (fx->services.constraint == NULL || fx->services.kernel_auth == NULL) return LV_E_NOT_READY;
    memset(&vspec, 0, sizeof(vspec)); vspec.struct_size = (uint32_t)sizeof(vspec);
    vspec.view_format = LVMPS_ALLOW_VIEW_FORMAT_M1; vspec.entry_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    vspec.entry_count = entry_count; vspec.entry_size = (uint32_t)sizeof(lv_allow_entry); vspec.entries = entries;
    memset(&vinfo, 0, sizeof(vinfo));
    err = fx->services.constraint->compile(fx->services.constraint->ctx, &vspec, &vinfo, diag); if (err != LV_OK) return err;
    memset(&binding, 0, sizeof(binding));
    err = fx->services.constraint->install(fx->services.constraint->ctx, &cell, vinfo.view_id, vinfo.view_version, &binding, diag); if (err != LV_OK) return err;
    memset(&auth, 0, sizeof(auth)); auth.struct_size = (uint32_t)sizeof(auth); auth.kind = LV_AUTH_BINDING_KERNEL_DEFAULT;
    auth.task = cell; auth.policy_version = policy_version; auth.binding_gen = 1u; auth.task_gen = 1u; auth.auth_version = 0u;
    err = fx->services.kernel_auth->bind(fx->services.kernel_auth->ctx, &auth, &auth, diag); if (err != LV_OK) return err;
    memset(&gv, 0, sizeof(gv)); gv.view_epoch = binding.view_epoch; gv.service_gen = 1u; gv.binding_gen = auth.binding_gen;
    gv.task_gen = auth.task_gen; gv.type_version = type_version; gv.auth_version = auth.auth_version;
    gv.constraint_version = binding.constraint_version; gv.disposal_version = 0u;
    err = lvmps_gate_set_versions(fx->gate, &cell, &gv, diag); if (err != LV_OK) return err;
    if (out_binding != NULL) *out_binding = binding;
    if (out_auth != NULL) *out_auth = auth;
    return LV_OK;
}

lv_err m10_issue(m10_fx *fx, lv_cell_id owner, uint32_t type_tag, lv_handle *out) {
    lv_handle_spec spec; memset(&spec, 0, sizeof(spec)); spec.owner = owner; spec.type = type_tag; spec.mode = LV_MODE_RESTRICTED;
    return lvmps_handle_issue(fx->handles, &spec, out);
}

lv_err m10_gate_req(m10_fx *fx, lv_cell_id actor, lv_handle target, uint32_t target_type, uint32_t effect_kind, uint64_t units, lv_op_id op, lv_gate_request *out) {
    lv_mono_time now; lv_err err;
    if (out == NULL) return LV_E_INTERNAL;
    memset(out, 0, sizeof(*out)); err = lvmps_clock_mono(&now); if (err != LV_OK) return err;
    out->op = op; out->actor = actor; out->target = target; out->target_type = target_type;
    out->mode = LV_MODE_RESTRICTED; out->effect_kind = effect_kind; out->reserved_units = (uint32_t)units;
    out->deadline.ns = now.ns + UINT64_C(60000000000); out->deadline.boot_generation = now.boot_generation;
    if (lvmps_gate_get_versions(fx->gate, &actor, &out->versions, NULL) != LV_OK) {
        memset(&out->versions, 0, sizeof(out->versions));
    }
    return LV_OK;
}

typedef struct m10_target_obs { int calls; } m10_target_obs;
static lv_err m10_target_ok(void *ctx, const lv_ticket *ticket, const lv_gate_request *request, lv_finish_report *report) {
    m10_target_obs *o = (m10_target_obs *)ctx; (void)ticket; (void)request;
    if (o != NULL) o->calls++;
    if (report != NULL) { report->outcome = LV_FINISH_PERFORMED; report->target_status = LV_OK; }
    return LV_OK;
}
lv_err m10_gate_invoke(m10_fx *fx, lv_gate_request *req, int *out_called, lv_finish_report *out_rep, lv_diag *diag) {
    m10_target_obs obs; lv_finish_report rep; lv_err err; memset(&obs, 0, sizeof(obs)); memset(&rep, 0, sizeof(rep));
    err = lvmps_gate_invoke(fx->gate, req, m10_target_ok, &obs, &rep, diag);
    if (out_called != NULL) *out_called = obs.calls;
    if (out_rep != NULL) *out_rep = rep;
    return err;
}
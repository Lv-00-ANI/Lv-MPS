/* Shared fixture for M6c.A update tests (public contract + real store/git/
 * artifact/trust/retire providers; no stubs). Tests are expected to include
 * this header first. */
#ifndef LVMPS_TEST_M6C_UPDATE_UTIL_H
#define LVMPS_TEST_M6C_UPDATE_UTIL_H
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/git.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/trust.h>
#include <lvmps/kernel/update.h>
#include "internal/update/update_internal.h"
#include "internal/artifact/artifact_internal.h"
#include "internal/store/store_internal.h"
#include "internal/store/store_hash.h"
#include "internal/lifecycle/lifecycle_internal.h"
#include "internal/update/update_a1_exec.h"
#include "internal/store/store_hash.h"
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define M6CU_ART_COUNT 8u
#define M6CU_KERNEL_AUTH_REF UINT64_C(0xAAAAAAAAAAAAAAAA)
#define M6CU_OLD_IMAGE_COMMIT "1111111111111111111111111111111111111111"
#define M6CU_NEW_IMAGE_COMMIT "2222222222222222222222222222222222222222"
#define M6CU_IMAGE_COMMIT_3  "3333333333333333333333333333333333333333"

static const char *const m6cu_art_names[M6CU_ART_COUNT] = {
    "kplug_meta_loader.so", "kplug_kernel_auth.so", "kplug_type_system.so",
    "kplug_decider_cic.so", "kplug_base_checkers.so", "kplug_base_types.so",
    "kplug_constraint.so", "kplug_boot_update.so"
};

typedef struct m6cu_env {
    char base[256];
    char store_dir[320];
    char art_dir[320];
    char staging_dir[320];
    char kernel_repo[320];
    const lv_store_ops *sops;
    lv_store *store;
    lv_artifact_ops *aops;
    lv_arena *arena;
    _Alignas(64) unsigned char arena_mem[4u * 1024u * 1024u];
    lv_cell_core *cells;
    lv_cell_id cell;
    void *guard_state;
    const lv_retire_guard_ops *guard;
    lv_binding_record binding;
    lv_trust_anchor anchor;
    lv_update_rule_ref rules;
    lv_update_a2_contract contract;
    lv_update_a2_item contract_items[3];
    lv_artifact arts[2][M6CU_ART_COUNT];
    lv_digest digs[2][M6CU_ART_COUNT];
    int have_arts[2];
    lv_update *upd;
    lv_update_config cfg;
    /* M10 WP-15: real A1 execution context (real gate/faults/handles/loader and
     * the in-process staging executor adapter). */
    lv_fault_log *a1_faults;
    lv_handle_table *a1_handles;
    lv_gate *a1_gate;
    lv_mechanism_table a1_mech;
    lv_plugin_loader *a1_loader;
    lv_update_a1_inproc_exec *a1_iex;
    lv_update_a1_exec_ops a1_iops;
    lv_isolation_applied a1_si;
    lv_update_a1_exec_context a1_ex;
    char a1_entry_path[640];
    int a1_ready;
} m6cu_env;

static inline int m6cu_fail(const char *what, lv_diag *d)
{
    fprintf(stderr, "FAIL %s: status=%s reason=%s detail=%s\n", what,
            d != NULL ? lvmps_err_name(d->status) : "?",
            d != NULL ? lvmps_reason_name(d->reason) : "?",
            d != NULL && d->detail != NULL ? d->detail : "(null)");
    return 0;
}

static inline int m6cu_mkdir(const char *path)
{
    if (mkdir(path, 0700) == 0) return 1;
    return errno == EEXIST;
}

static inline void m6cu_fill_digest(lv_digest *d, uint8_t seed)
{
    uint32_t i;
    memset(d, 0, sizeof(*d));
    d->algorithm = LVMPS_DIGEST_SHA256; d->reserved = 0u;
    for (i = 0u; i < 32u; ++i) d->bytes[i] = (uint8_t)(seed + i + 1u);
}

static inline void m6cu_make_binding(m6cu_env *e)
{
    lv_binding_record *b = &e->binding;
    lv_mono_time now;
    lv_binding_validation val; lv_diag d; lv_store_write_result wr;
    memset(b, 0, sizeof(*b));
    b->struct_size = (uint32_t)sizeof(*b);
    b->kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    b->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    b->flags = LV_BINDING_FLAG_KERNEL_MATERIAL;
    b->key.scope = (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    b->key.realm = 1u;
    b->key.component_id_hash = (uint64_t)LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    b->key.component_version = 1u;
    b->u.auth.auth_kind = (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT;
    b->u.auth.authority = (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH;
    b->u.auth.provider_path_class = (uint32_t)LV_AUTH_FAST;
    b->u.auth.provider_api_version = (uint32_t)LVMPS_AUTH_API_VERSION;
    b->u.auth.provider_version = 1u;
    b->u.auth.provider_caps = 0u;
    b->u.auth.provider_id_hash = (uint64_t)LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    b->u.auth.issuer_id_hash = UINT64_C(0x4B45524E454C);
    b->record_generation = 1u;
    b->issued_at_ns = 1u;
    b->boot_generation = lvmps_boot_generation();
    b->content_hash = lvmps_binding_content_hash(b);
    memset(&now, 0, sizeof(now));
    (void)lvmps_clock_mono(&now);
    memset(&val, 0, sizeof(val)); val.struct_size = (uint32_t)sizeof(val);
    lvmps_diag_clear(&d);
    if (lvmps_binding_validate(b, &now, &val, &d) != LV_OK ||
        val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
        m6cu_fail("kernel auth binding validate", &d);
        return;
    }
    memset(&wr, 0, sizeof(wr)); lvmps_diag_clear(&d);
    if (e->sops->put_binding(e->store, b, (uint32_t)LV_AT3_REPO_COMMIT, &wr, &d) != LV_OK) {
        m6cu_fail("kernel auth binding put", &d);
    }
}

static inline void m6cu_make_rules(m6cu_env *e, lv_update_rule_ref *r,
                                   uint64_t rule_gen, const char *image_commit,
                                   const char *rules_ref, uint64_t rules_hash,
                                   uint64_t base_types_hash, uint64_t base_checkers_hash)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->rule_generation = rule_gen;
    r->image_commit = image_commit;
    r->rules_ref = rules_ref;
    r->rules_content_hash = rules_hash;
    r->kernel_auth_ref = M6CU_KERNEL_AUTH_REF;
    r->kernel_auth_binding_hash = e->binding.content_hash;
    r->kernel_auth_provider_version = e->binding.u.auth.provider_version;
    r->base_types_hash = base_types_hash;
    r->base_checkers_hash = base_checkers_hash;
}

static inline void m6cu_make_contract(m6cu_env *e, uint64_t rule_gen)
{
    lv_update_a2_item *it = e->contract_items;
    uint64_t h = 0u;
    memset(it, 0, sizeof(e->contract_items));
    memset(&e->contract, 0, sizeof(e->contract));
    it[0].struct_size = (uint32_t)sizeof(it[0]);
    it[0].kind = (uint32_t)LV_UPDATE_A2_MANIFEST; it[0].required = 1u;
    it[0].item_id = "manifest.decl";
    it[0].expectation = "manifest declaration shape and versions";
    it[1].struct_size = (uint32_t)sizeof(it[1]);
    it[1].kind = (uint32_t)LV_UPDATE_A2_BUDGET; it[1].required = 1u;
    it[1].item_id = "budget.steps";
    it[1].expectation = "bounded step budget";
    it[2].struct_size = (uint32_t)sizeof(it[2]);
    it[2].kind = (uint32_t)LV_UPDATE_A2_BEHAVIOR; it[2].required = 1u;
    it[2].item_id = "behavior.obs";
    it[2].expectation = "observable behavior contract";
    e->contract.struct_size = (uint32_t)sizeof(e->contract);
    e->contract.rule_generation = rule_gen;
    e->contract.items = e->contract_items;
    e->contract.item_count = 3u;
    if (upd_a2_contract_hash(&e->contract, &h) != LV_OK) h = 0u;
    e->contract.contract_hash = h;
}

static inline int m6cu_env_init(m6cu_env *e, const char *tag)
{
    char tmpl[128]; lv_diag d; char *base;
    lv_store_open_config sc; lv_store_info info;
    lv_cell_core_config cc; lv_cell_spec cs;
    lv_kernel_plugin_env penv; lv_retire_guard_config rcfg;
    lv_git_oid oid;
    memset(e, 0, sizeof(*e));
    (void)tag;
    snprintf(tmpl, sizeof(tmpl), "/var/tmp/lvmps-m6c-upd-XXXXXX");
    base = mkdtemp(tmpl);
    if (base == NULL) { fprintf(stderr, "mkdtemp failed\n"); return 0; }
    strncpy(e->base, base, sizeof(e->base) - 1u);
    snprintf(e->store_dir, sizeof(e->store_dir), "%s/store", e->base);
    snprintf(e->art_dir, sizeof(e->art_dir), "%s/artifacts", e->base);
    snprintf(e->staging_dir, sizeof(e->staging_dir), "%s/staging", e->base);
    snprintf(e->kernel_repo, sizeof(e->kernel_repo), "%s/kernel-repo", e->base);
    if (!m6cu_mkdir(e->store_dir) || !m6cu_mkdir(e->art_dir) || !m6cu_mkdir(e->staging_dir)) {
        fprintf(stderr, "mkdir failed\n"); return 0;
    }
    e->sops = lvmps_store_ops_v1();
    memset(&sc, 0, sizeof(sc)); sc.struct_size = (uint32_t)sizeof(sc);
    sc.flags = 0u; sc.root_path = e->store_dir; sc.backend_id = NULL;
    sc.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    lvmps_diag_clear(&d);
    if (e->sops->open(&sc, &e->store, &d) != LV_OK) { m6cu_fail("store open", &d); return 0; }
    memset(&info, 0, sizeof(info)); info.struct_size = (uint32_t)sizeof(info);
    if (e->sops->info(e->store, &info, NULL) != LV_OK ||
        info.effective_durability < (uint32_t)LV_AT2_MULTI_FILE) {
        fprintf(stderr, "store durability too low: %u\n", info.effective_durability); return 0;
    }
    lvmps_diag_clear(&d);
    if (lvmps_artifact_provider_open(e->art_dir, 0u, &e->aops, &d) != LV_OK || e->aops == NULL) {
        m6cu_fail("artifact provider open", &d); return 0;
    }
    lvmps_diag_clear(&d);
    if (lvmps_git_create_repo(e->kernel_repo, "main", 0u, &d) != LV_OK) {
        m6cu_fail("git create repo", &d); return 0;
    }
    lvmps_diag_clear(&d);
    if (lvmps_git_resolve(e->kernel_repo, "refs/heads/main", &oid, &d) == LV_OK) {
        fprintf(stderr, "unexpected existing main ref\n"); return 0;
    }
    if (lvmps_arena_create(e->arena_mem, sizeof(e->arena_mem), &e->arena) != LV_OK) {
        fprintf(stderr, "arena create failed\n"); return 0;
    }
    memset(&cc, 0, sizeof(cc)); cc.arena = e->arena; cc.realm = 1u;
    cc.max_cells = 32u; cc.flags = 0u;
    if (lvmps_cell_core_create(&cc, &e->cells) != LV_OK) { fprintf(stderr, "cell core create failed\n"); return 0; }
    memset(&cs, 0, sizeof(cs)); cs.mode = (uint32_t)LV_MODE_RESTRICTED; cs.max_inflight = 4u;
    if (lvmps_cell_core_add(e->cells, &cs, &e->cell) != LV_OK) { fprintf(stderr, "cell add failed\n"); return 0; }
    memset(&penv, 0, sizeof(penv)); penv.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    penv.struct_size = (uint32_t)sizeof(penv); penv.arena = e->arena; penv.cells = e->cells;
    if (lvmps_retire_guard_service_create(&penv, &e->guard_state, &e->guard) != LV_OK || e->guard == NULL) {
        fprintf(stderr, "retire guard create failed\n"); return 0;
    }
    memset(&rcfg, 0, sizeof(rcfg)); rcfg.struct_size = (uint32_t)sizeof(rcfg);
    rcfg.arena = e->arena; rcfg.cells = e->cells; rcfg.max_holds = 64u; rcfg.max_holders = 16u;
    lvmps_diag_clear(&d);
    if (e->guard->configure(e->guard->ctx, &rcfg, &d) != LV_OK) { m6cu_fail("retire guard configure", &d); return 0; }
    m6cu_make_binding(e);
    memset(&e->anchor, 0, sizeof(e->anchor));
    e->anchor.struct_size = (uint32_t)sizeof(e->anchor);
    e->anchor.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    e->anchor.flags = LV_TRUST_ANCHOR_FLAG_DEV_LOCAL;
    e->anchor.anchor_id = "anchor-operator-1";
    e->anchor.operator_id = "operator-1";
    e->anchor.policy_ref = "policy:dev-local";
    e->anchor.scope = "kernel-update-test";
    e->anchor.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    e->anchor.evidence.version = 1u;
    e->anchor.evidence.digest = UINT64_C(0x55);
    m6cu_make_rules(e, &e->rules, 1u, M6CU_OLD_IMAGE_COMMIT, "rules:gen1",
                    UINT64_C(0x1111111111111111), UINT64_C(0xBBBBBBBBBBBBBBBB),
                    UINT64_C(0xCCCCCCCCCCCCCCCC));
    m6cu_make_contract(e, 1u);
    return 1;
}

static inline const char *m6cu_fixture_dir(void)
{
    const char *d = getenv("LVMPS_V111_FIXTURE_DIR");
    if (d != NULL && d[0] != 0) return d;
    return LVMPS_V111_FIXTURE_DIR;
}

static inline int m6cu_read_file(const char *path, unsigned char **out, size_t *out_len)
{
    FILE *f; long n; unsigned char *buf;
    *out = NULL; *out_len = 0u;
    f = fopen(path, "rb"); if (f == NULL) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { (void)fclose(f); return 0; }
    n = ftell(f);
    if (n <= 0 || fseek(f, 0, SEEK_SET) != 0) { (void)fclose(f); return 0; }
    buf = (unsigned char *)malloc((size_t)n);
    if (buf == NULL) { (void)fclose(f); return 0; }
    if (fread(buf, 1u, (size_t)n, f) != (size_t)n) { free(buf); (void)fclose(f); return 0; }
    (void)fclose(f); *out = buf; *out_len = (size_t)n; return 1;
}

/* M10 WP-15: build the real A1 execution context for legacy M6c tests: real
 * fault log, handle table, gate, kernel plugin loader, in-process staging
 * executor, and real candidate artifact bytes copied from loader fixtures into
 * the staging dir with matching artifact-provider digests. */
static inline int m6cu_a1_prepare(m6cu_env *e)
{
    lv_fault_log_config fc; lv_handle_config hc; lv_gate_config gc;
    lv_plugin_loader_config lc; lv_diag d; uint32_t i;
    if (e->a1_ready) return 1;
    memset(&fc, 0, sizeof(fc)); fc.capacity = 64u; fc.reserved = 8u;
    if (lvmps_fault_log_create(e->arena, &fc, &e->a1_faults) != LV_OK) return 0;
    memset(&hc, 0, sizeof(hc)); hc.issuance_domain = 1u;
    hc.boot_generation = lvmps_boot_generation(); hc.pool_epoch = 1u; hc.capacity = 32u;
    if (lvmps_handle_table_create(e->arena, &hc, &e->a1_handles) != LV_OK) return 0;
    memset(&gc, 0, sizeof(gc)); gc.arena = e->arena; gc.handles = e->a1_handles;
    gc.cells = e->cells; gc.faults = e->a1_faults; gc.issuance_domain = 1u;
    gc.max_hooks = 8u; gc.max_tickets = 16u; gc.required_hook_kinds = 0u;
    if (lvmps_gate_create(&gc, &e->a1_gate) != LV_OK) return 0;
    memset(&e->a1_mech, 0, sizeof(e->a1_mech));
    e->a1_mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->a1_mech.struct_size = (uint32_t)sizeof(e->a1_mech);
    e->a1_mech.capability_mask = LV_MECH_CLOCK_MONO; e->a1_mech.clock_mono = lvmps_clock_mono;
    memset(&lc, 0, sizeof(lc)); lc.arena = e->arena; lc.cells = e->cells;
    lc.handles = e->a1_handles; lc.gate = e->a1_gate; lc.faults = e->a1_faults;
    lc.judge = NULL; lc.mechanisms = &e->a1_mech; lc.issuance_domain = 1u;
    lc.max_plugins = 16u; lc.flags = 0u;
    if (lvmps_plugin_loader_create(&lc, &e->a1_loader) != LV_OK) return 0;
    lvmps_diag_clear(&d);
    if (lvmps_update_a1_inproc_exec_create(&e->a1_iex, &d) != LV_OK) return 0;
    lvmps_update_a1_inproc_exec_ops(e->a1_iex, &e->a1_iops);
    for (i = 0u; i < M6CU_ART_COUNT; ++i) {
        char src[900], dst[640]; lv_artifact_put put; lv_artifact_record rec;
        unsigned char *buf = NULL; size_t len = 0u; uint8_t dg[32];
        snprintf(src, sizeof(src), "%s/loader_ok.so", m6cu_fixture_dir());
        snprintf(dst, sizeof(dst), "%s/%s", e->staging_dir, m6cu_art_names[i]);
        if (!m6cu_read_file(src, &buf, &len)) return 0;
        lvmps_sha256(buf, len, dg);
        memset(&e->arts[0][i], 0, sizeof(e->arts[0][i]));
        e->arts[0][i].name = m6cu_art_names[i];
        e->arts[0][i].digest.algorithm = LVMPS_DIGEST_SHA256;
        memcpy(e->arts[0][i].digest.bytes, dg, 32u);
        memset(&e->digs[0][i], 0, sizeof(e->digs[0][i]));
        e->digs[0][i].algorithm = LVMPS_DIGEST_SHA256;
        memcpy(e->digs[0][i].bytes, dg, 32u);
        { FILE *f = fopen(dst, "wb"); if (f == NULL) { free(buf); return 0; }
          if (fwrite(buf, 1u, len, f) != len) { (void)fclose(f); free(buf); return 0; }
          (void)fclose(f); }
        memset(&put, 0, sizeof(put)); memset(&rec, 0, sizeof(rec));
        put.struct_size = (uint32_t)sizeof(put);
        put.zone = (uint32_t)LV_ARTIFACT_ZONE_DEV_LOCAL;
        put.kind = (uint32_t)LV_ARTIFACT_KIND_BINARY;
        put.name = m6cu_art_names[i]; put.data.ptr = buf; put.data.len = len;
        put.required_durability = (uint32_t)LV_AT0_CONTEXT;
        lvmps_diag_clear(&d);
        if (e->aops->put(e->aops->ctx, &put, &rec, &d) != LV_OK) { free(buf); return 0; }
        free(buf);
    }
    e->have_arts[0] = 1; e->have_arts[1] = 0;
    memset(&e->a1_si, 0, sizeof(e->a1_si));
    e->a1_si.struct_size = (uint32_t)sizeof(e->a1_si);
    e->a1_si.flags = LV_ISOLATION_APPLIED_FLAG_VERIFIED;
    e->a1_si.form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    e->a1_si.trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    snprintf(e->a1_entry_path, sizeof(e->a1_entry_path), "%s/kplug_meta_loader.so", e->staging_dir);
    memset(&e->a1_ex, 0, sizeof(e->a1_ex));
    e->a1_ex.struct_size = (uint32_t)sizeof(e->a1_ex);
    e->a1_ex.loader = e->a1_loader; e->a1_ex.cells = e->cells;
    e->a1_ex.handles = e->a1_handles; e->a1_ex.gate = e->a1_gate;
    e->a1_ex.faults = e->a1_faults; e->a1_ex.exec = &e->a1_iops;
    e->a1_ex.staging_isolation = &e->a1_si;
    e->a1_ex.candidate_entry_artifact = "kplug_meta_loader.so";
    e->a1_ex.candidate_entry_path = e->a1_entry_path;
    e->a1_ex.candidate_entry_symbol = NULL;
    e->a1_ex.max_candidate_plugins = 2u;
    e->a1_ex.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    e->a1_ex.evidence.version = 1u; e->a1_ex.evidence.digest = UINT64_C(0xA1A1);
    e->a1_ready = 1;
    return 1;
}

static inline void m6cu_a1_fill_request(m6cu_env *e, uint64_t attempt_id,
                                        uint64_t steps, uint64_t bytes,
                                        uint64_t depth, lv_update_a1_request *r)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->attempt_id = attempt_id;
    r->budget_steps = steps; r->budget_bytes = bytes; r->budget_depth = depth;
    r->staging_path = e->staging_dir;
    r->exec = &e->a1_ex;
}

static inline void m6cu_env_fini(m6cu_env *e)
{
    char cmd[400]; lv_diag ad;
    lvmps_diag_clear(&ad);
    if (e->upd != NULL) { (void)lvmps_update_service_ops_v1()->close(e->upd, NULL); e->upd = NULL; }
    if (e->a1_iex != NULL) { (void)lvmps_update_a1_inproc_exec_destroy(e->a1_iex, &ad); e->a1_iex = NULL; }
    if (e->aops != NULL) lvmps_artifact_provider_close(e->aops);
    if (e->store != NULL && e->sops != NULL) (void)e->sops->close(e->store, NULL);
    if (e->guard != NULL && e->guard_state != NULL) (void)lvmps_retire_guard_service_destroy(e->guard_state);
    if (e->base[0] != 0) {
        snprintf(cmd, sizeof(cmd), "rm -rf '%s'", e->base);
        { int rc = system(cmd); (void)rc; }
    }
}

static inline int m6cu_open_update(m6cu_env *e)
{
    lv_diag d; lv_err err;
    memset(&e->cfg, 0, sizeof(e->cfg));
    e->cfg.struct_size = (uint32_t)sizeof(e->cfg);
    e->cfg.arena = e->arena;
    e->cfg.store = e->sops; e->cfg.store_handle = e->store;
    e->cfg.artifacts = e->aops;
    e->cfg.kernel_repo_path = e->kernel_repo;
    e->cfg.structure_repo_path = NULL;
    e->cfg.operator_anchor = &e->anchor;
    e->cfg.active_rules = &e->rules;
    e->cfg.active_a2 = &e->contract;
    e->cfg.active_kernel_auth = &e->binding;
    e->cfg.retire = e->guard;
    e->cfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    e->cfg.max_retained_generations = 4u;
    e->cfg.clock = NULL; e->cfg.clock_ctx = NULL;
    lvmps_diag_clear(&d);
    err = lvmps_update_service_ops_v1()->open(NULL, &e->cfg, &e->upd, &d);
    if (err != LV_OK || e->upd == NULL) return m6cu_fail("update open", &d);
    return 1;
}

static inline void m6cu_ensure_artifacts(m6cu_env *e, uint32_t ver)
{
    uint32_t i; char data[160]; lv_diag d;
    if (ver > 1u || e->have_arts[ver]) return;
    if (ver == 1u) {
        memcpy(e->arts[1], e->arts[0], sizeof(e->arts[0]));
        memcpy(e->digs[1], e->digs[0], sizeof(e->digs[0]));
        e->have_arts[1] = 1;
        return;
    }
    for (i = 0u; i < M6CU_ART_COUNT; ++i) {
        lv_artifact_put put; lv_artifact_record rec;
        int n = snprintf(data, sizeof(data), "m6c-update-artifact-v%u-%s", ver + 1u, m6cu_art_names[i]);
        memset(&e->arts[ver][i], 0, sizeof(e->arts[ver][i]));
        e->arts[ver][i].name = m6cu_art_names[i];
        e->arts[ver][i].digest.algorithm = LVMPS_DIGEST_SHA256;
        lvmps_sha256(data, (size_t)n, e->arts[ver][i].digest.bytes);
        e->digs[ver][i] = e->arts[ver][i].digest;
        memset(&put, 0, sizeof(put)); memset(&rec, 0, sizeof(rec));
        put.struct_size = (uint32_t)sizeof(put);
        put.zone = (uint32_t)LV_ARTIFACT_ZONE_DEV_LOCAL;
        put.kind = (uint32_t)LV_ARTIFACT_KIND_BINARY;
        put.name = m6cu_art_names[i];
        put.data.ptr = (const uint8_t *)data; put.data.len = (size_t)n;
        put.required_durability = (uint32_t)LV_AT0_CONTEXT;
        lvmps_diag_clear(&d);
        if (e->aops->put(e->aops->ctx, &put, &rec, &d) != LV_OK) {
            (void)m6cu_fail("artifact put", &d); return;
        }
    }
    e->have_arts[ver] = 1;
}

static inline void m6cu_make_image(m6cu_env *e, lv_program_image *img, uint32_t ver,
                                   const char *commit)
{
    m6cu_ensure_artifacts(e, ver);
    memset(img, 0, sizeof(*img));
    img->repo = "kernel";
    img->commit = commit;
    img->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    img->abi_major = LVMPS_ABI_MAJOR; img->abi_minor = LVMPS_ABI_MINOR;
    img->abi_patch = LVMPS_ABI_PATCH;
    img->codec_version = LVMPS_CODEC_VERSION;
    img->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    img->artifacts = e->arts[ver]; img->artifact_count = M6CU_ART_COUNT;
    img->manifest_root = NULL; img->compat_manifest = "compat:decl:v1";
    img->signature_ref = NULL;
    img->flags = LV_IMAGE_FLAG_DEV_UNSIGNED;
}

static inline void m6cu_make_plan(m6cu_env *e, lv_initial_plan *plan,
                                  lv_initial_material_entry *entries, uint32_t ver)
{
    uint32_t i; static char paths[M6CU_ART_COUNT][400];
    m6cu_ensure_artifacts(e, ver);
    memset(entries, 0, sizeof(lv_initial_material_entry) * M6CU_ART_COUNT);
    for (i = 0u; i < 7u; ++i) {
        entries[i].id = i + 1u; entries[i].flags = 0u;
        entries[i].artifact = m6cu_art_names[i];
        snprintf(paths[i], sizeof(paths[i]), "%s/%s", e->staging_dir, m6cu_art_names[i]);
        entries[i].path = paths[i];
    }
    memset(plan, 0, sizeof(*plan));
    plan->struct_size = (uint32_t)sizeof(*plan);
    plan->entries = entries; plan->entry_count = 7u;
}

static inline void m6cu_make_deployment(m6cu_env *e, lv_deployment_record *dep,
                                        const lv_program_image *img, uint32_t ver,
                                        const char *deploy_id)
{
    m6cu_ensure_artifacts(e, ver);
    memset(dep, 0, sizeof(*dep));
    dep->struct_size = (uint32_t)sizeof(*dep);
    dep->flags = LV_DEPLOY_FLAG_DEV_UNSIGNED;
    dep->deployment_id = deploy_id;
    dep->operator_id = "operator-1";
    dep->trust_anchor_ref = "anchor-operator-1";
    dep->mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    dep->trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    dep->isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    dep->language = (uint32_t)LV_COMPONENT_LANG_C;
    dep->signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    dep->failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    dep->image_commit = img->commit;
    dep->artifacts = e->arts[ver]; dep->artifact_count = M6CU_ART_COUNT;
    dep->failure_conditions = "refuse on any unmet trust/isolation requirement";
    dep->verification_responsibility = "operator policy owner";
    dep->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    dep->evidence.version = 1u; dep->evidence.digest = UINT64_C(0x66);
    dep->evidence.data = (const uint8_t *)"m6c-update deployment declaration evidence";
    dep->evidence.len = strlen((const char *)dep->evidence.data);
}

static inline void m6cu_make_gov(m6cu_env *e, lv_update_governance *g)
{
    memset(g, 0, sizeof(*g));
    g->struct_size = (uint32_t)sizeof(*g);
    g->op.issuance_domain = 1u; g->op.boot_generation = lvmps_boot_generation();
    g->op.sequence = 1u;
    g->actor = e->cell;
    g->auth_version = 1u; g->control_gen = 1u;
    g->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    g->evidence.version = 1u; g->evidence.digest = UINT64_C(0x99);
}

static inline void m6cu_make_candidate(lv_update_candidate *cand,
                                       const lv_program_image *img,
                                       const lv_initial_plan *plan,
                                       const lv_update_rule_ref *new_rules,
                                       const lv_deployment_record *dep,
                                       const char *staging_path, uint32_t flags)
{
    memset(cand, 0, sizeof(*cand));
    cand->struct_size = (uint32_t)sizeof(*cand);
    cand->flags = flags;
    cand->image = img; cand->initial_plan = plan;
    cand->staging_path = staging_path;
    cand->new_rules = *new_rules;
    cand->deployment = dep;
    cand->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    cand->evidence.version = 1u; cand->evidence.digest = UINT64_C(0x77);
}

static inline void m6cu_make_product_items(lv_update_product_item *it, uint32_t ver)
{
    static char refs[3][64]; static char obs[32];
    uint32_t n = ver + 2u;
    memset(it, 0, sizeof(lv_update_product_item) * 3u);
    snprintf(refs[0], sizeof(refs[0]), "manifest:declaration:v%u", n);
    snprintf(refs[1], sizeof(refs[1]), "budget:steps:v%u", n);
    snprintf(refs[2], sizeof(refs[2]), "behavior:obs:v%u", n);
    snprintf(obs, sizeof(obs), "observations:v%u", n);
    it[0].struct_size = (uint32_t)sizeof(it[0]); it[0].kind = (uint32_t)LV_UPDATE_A2_MANIFEST;
    it[0].item_id = "manifest.decl"; it[0].actual_ref = refs[0];
    it[1].struct_size = (uint32_t)sizeof(it[1]); it[1].kind = (uint32_t)LV_UPDATE_A2_BUDGET;
    it[1].item_id = "budget.steps"; it[1].actual_ref = refs[1];
    it[1].budget_units = 1000u; it[1].budget_kind = "steps";
    it[2].struct_size = (uint32_t)sizeof(it[2]); it[2].kind = (uint32_t)LV_UPDATE_A2_BEHAVIOR;
    it[2].item_id = "behavior.obs"; it[2].actual_ref = refs[2];
    it[2].observation_ref = obs;
}

static inline void m6cu_make_product(m6cu_env *e, lv_update_product *prod,
                                     const lv_program_image *img, uint32_t ver,
                                     lv_update_product_item *items)
{
    uint64_t adig = 0u;
    m6cu_make_product_items(items, ver);
    (void)upd_artifact_set_digest(img, &adig);
    memset(prod, 0, sizeof(*prod));
    prod->struct_size = (uint32_t)sizeof(*prod);
    prod->image_commit = img->commit;
    prod->artifact_set_ref = ver == 0u ? "artifacts:v1" : "artifacts:v2";
    prod->artifact_set_digest = adig;
    prod->declaration_ref = "declaration:v1";
    prod->declaration_digest = UINT64_C(0x1234);
    prod->type_manifest_ref = "type-manifest:v1";
    prod->protocol_manifest_ref = "protocol-manifest:v1";
    prod->items = items; prod->item_count = 3u;
    prod->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    prod->evidence.version = 1u; prod->evidence.digest = UINT64_C(0x88);
}

static inline void m6cu_make_compat_requests(lv_update_compat_decl *decl,
                                             lv_update_current_bottom *cur)
{
    memset(decl, 0, sizeof(*decl)); memset(cur, 0, sizeof(*cur));
    decl->struct_size = (uint32_t)sizeof(*decl);
    decl->required_mechanisms_mask = LV_MECH_ARENA_ALLOC | LV_MECH_CLOCK_MONO;
    decl->abi_major = LVMPS_ABI_MAJOR; decl->abi_minor = LVMPS_ABI_MINOR;
    decl->abi_patch = LVMPS_ABI_PATCH;
    decl->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    decl->codec_version = LVMPS_CODEC_VERSION;
    decl->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    decl->compat_manifest_ref = "compat:decl:v1";
    decl->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    decl->evidence.version = 1u; decl->evidence.digest = UINT64_C(0x44);
    cur->struct_size = (uint32_t)sizeof(*cur);
    cur->supported_mechanisms_mask = 0x3Fu;
    cur->abi_major = LVMPS_ABI_MAJOR; cur->abi_minor = LVMPS_ABI_MINOR;
    cur->abi_patch = LVMPS_ABI_PATCH;
    cur->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    cur->codec_version = LVMPS_CODEC_VERSION;
    cur->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
}


typedef struct m6cu_flow {
    lv_program_image img;
    lv_initial_material_entry entries[8];
    lv_initial_plan plan;
    lv_deployment_record dep;
    lv_update_rule_ref nr;
    lv_update_candidate cand;
    lv_update_governance gov;
    lv_update_attempt att;
    lv_update_product_item pitems[3];
    lv_update_product prod;
    lv_update_a3_basis basis;
    lv_update_a3_surface surf[2];
    lv_update_a3_observation obs[2];
    lv_update_compat_decl decl;
    lv_update_current_bottom cur;
    lv_update_compat_result cres;
    lv_update_check_result ck;
    lv_update_a2_item_result ires[3];
    uint32_t icount;
} m6cu_flow;

/* Build candidate 1 and run stage, compat, A0, A1, A2 (not A3). Leaves a
 * CHECKING attempt with A0-A2 passed and default A3 basis/observations ready. */
static inline int m6cu_flow_init(m6cu_env *e, m6cu_flow *f)
{
    lv_diag d; lv_err err; const lv_update_ops *ops = lvmps_update_service_ops_v1();
    memset(f, 0, sizeof(*f));
    if (!m6cu_a1_prepare(e)) { fprintf(stderr, "m6cu_a1_prepare failed\n"); return 0; }
    m6cu_make_image(e, &f->img, 0u, M6CU_NEW_IMAGE_COMMIT);
    m6cu_make_plan(e, &f->plan, f->entries, 0u);
    m6cu_make_deployment(e, &f->dep, &f->img, 0u, "deploy-cand-neg");
    m6cu_make_rules(e, &f->nr, 2u, M6CU_NEW_IMAGE_COMMIT, "rules:gen2",
                    UINT64_C(0x2222222222222222), UINT64_C(0xDDDDDDDDDDDDDDDD),
                    UINT64_C(0xEEEEEEEEEEEEEEEE));
    m6cu_make_candidate(&f->cand, &f->img, &f->plan, &f->nr, &f->dep,
                        e->staging_dir, LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP);
    m6cu_make_gov(e, &f->gov);
    {
        lv_update_stage_request sr; memset(&sr, 0, sizeof(sr));
        sr.struct_size = (uint32_t)sizeof(sr); sr.gov = f->gov; sr.candidate = &f->cand;
        lvmps_diag_clear(&d);
        err = ops->stage(e->upd, &sr, &f->att, &d);
        if (err != LV_OK) { m6cu_fail("flow stage", &d); return 0; }
    }
    m6cu_make_compat_requests(&f->decl, &f->cur);
    {
        lv_update_compat_request cr; memset(&cr, 0, sizeof(cr));
        cr.struct_size = (uint32_t)sizeof(cr); cr.attempt_id = f->att.attempt_id;
        cr.decl = &f->decl; cr.current = &f->cur; cr.source_version = "1.0";
        cr.target_version = "2.0"; lvmps_diag_clear(&d);
        err = ops->check_compat(e->upd, &cr, &f->cres, &d);
        if (err != LV_OK || f->cres.compat != (uint32_t)LV_UPDATE_COMPAT_COMPATIBLE) {
            m6cu_fail("flow compat", &d); return 0;
        }
    }
    {
        lv_update_a0_request r; memset(&r, 0, sizeof(r)); r.struct_size = (uint32_t)sizeof(r);
        r.flags = LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS; r.attempt_id = f->att.attempt_id;
        r.staging_isolation = &e->a1_si;
        r.required_mechanisms_mask = LV_MECH_ARENA_ALLOC | LV_MECH_CLOCK_MONO;
        lvmps_diag_clear(&d); err = ops->check_a0(e->upd, &r, &f->ck, &d);
        if (err != LV_OK || f->ck.passed != 1u) { m6cu_fail("flow A0", &d); return 0; }
    }
    {
        lv_update_a1_request r; m6cu_a1_fill_request(e, f->att.attempt_id, 4096u, 65536u, 8u, &r);
        lvmps_diag_clear(&d); err = ops->check_a1(e->upd, &r, &f->ck, &d);
        if (err != LV_OK || f->ck.passed != 1u) { m6cu_fail("flow A1", &d); return 0; }
    }
    m6cu_make_product(e, &f->prod, &f->img, 0u, f->pitems);
    {
        lv_update_a2_request r; memset(&r, 0, sizeof(r)); r.struct_size = (uint32_t)sizeof(r);
        r.attempt_id = f->att.attempt_id; r.contract = &e->contract; r.product = &f->prod;
        r.out_items = f->ires; r.out_item_cap = 3u; r.out_item_count = &f->icount;
        lvmps_diag_clear(&d); err = ops->check_a2(e->upd, &r, &f->ck, &d);
        if (err != LV_OK || f->ck.passed != 1u) { m6cu_fail("flow A2", &d); return 0; }
    }
    f->surf[0].struct_size = (uint32_t)sizeof(f->surf[0]);
    f->surf[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    f->surf[0].name = "kplug_kernel_auth.so";
    f->surf[0].old_ref = "artifact:old:kernel_auth";
    m6cu_fill_digest(&f->surf[0].old_digest, 0xA0u); f->surf[0].has_old_digest = 1u;
    f->surf[1].struct_size = (uint32_t)sizeof(f->surf[1]);
    f->surf[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    f->surf[1].version_metadata = 1u; f->surf[1].name = "version";
    f->surf[1].old_ref = "version:1.0";
    f->obs[0].struct_size = (uint32_t)sizeof(f->obs[0]);
    f->obs[0].kind = (uint32_t)LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES;
    f->obs[0].name = "kplug_kernel_auth.so";
    f->obs[0].candidate_ref = "artifact:new:kernel_auth";
    f->obs[0].candidate_digest = e->digs[0][1]; f->obs[0].has_candidate_digest = 1u;
    f->obs[1].struct_size = (uint32_t)sizeof(f->obs[1]);
    f->obs[1].kind = (uint32_t)LV_UPDATE_A3_SURFACE_VERSION_METADATA;
    f->obs[1].name = "version"; f->obs[1].candidate_ref = "version:1.0";
    f->basis.struct_size = (uint32_t)sizeof(f->basis);
    f->basis.old_generation = 0u; f->basis.old_image_commit = M6CU_OLD_IMAGE_COMMIT;
    f->basis.old_declaration_ref = "declaration:old";
    f->basis.old_declaration_digest = UINT64_C(0x123);
    f->basis.old_product_verified = 1u;
    f->basis.surfaces = f->surf; f->basis.surface_count = 2u;
    return 1;
}

static inline void m6cu_make_a3_request(m6cu_flow *f, lv_update_a3_request *r)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->flags = LV_UPDATE_CHECK_FLAG_VERIFY_OLD_PRODUCT;
    r->attempt_id = f->att.attempt_id;
    r->basis = &f->basis; r->product = &f->prod;
    r->candidate_surfaces = f->obs; r->candidate_surface_count = 2u;
}

#endif /* LVMPS_TEST_M6C_UPDATE_UTIL_H */

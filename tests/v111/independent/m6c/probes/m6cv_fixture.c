/* M6c independent verification fixture implementation (public ABI only). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
#include "m6cv_fixture.h"
#include "m6cv_model.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

const char *const m6cv_art_names[M6CV_ART_COUNT] = {
    "kplug_meta_loader.so", "kplug_kernel_auth.so", "kplug_type_system.so",
    "kplug_decider_cic.so", "kplug_base_checkers.so", "kplug_base_types.so",
    "kplug_constraint.so", "kplug_boot_update.so", "m6cv_candidate_entry.so"
};

const char *m6cv_candidate_plugin_path(void)
{
    const char *p = getenv("LVMPS_M6CV_CANDIDATE_PLUGIN");
    return (p != NULL && p[0] != '\0') ? p : "/var/tmp/lv-mps-m6cv/bin/m6cv_candidate_entry.so";
}

const char *m6cv_kplug_dir(void)
{
    const char *p = getenv("LVMPS_M6CV_KPLUG_DIR");
    return (p != NULL && p[0] != '\0') ? p : "/var/tmp/lv-mps-m6cv/lib/v111/kplug";
}

void m6cv_rm_tree(const char *path)
{
    DIR *d;
    struct dirent *en;
    char child[1024];
    struct stat st;
    if (path == NULL || path[0] == '\0') return;
    if (lstat(path, &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) { (void)unlink(path); return; }
    d = opendir(path);
    if (d != NULL) {
        while ((en = readdir(d)) != NULL) {
            if (strcmp(en->d_name, ".") == 0 || strcmp(en->d_name, "..") == 0) continue;
            (void)snprintf(child, sizeof(child), "%s/%s", path, en->d_name);
            m6cv_rm_tree(child);
        }
        (void)closedir(d);
    }
    (void)rmdir(path);
}

static void fill_digest(lv_digest *d, uint8_t seed)
{
    uint32_t i;
    memset(d, 0, sizeof(*d));
    d->algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
    for (i = 0u; i < 32u; ++i) d->bytes[i] = (uint8_t)(seed + i + 1u);
}
void m6cv_fill_digest(lv_digest *d, uint8_t seed) { fill_digest(d, seed); }

lv_err m6cv_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    return lvmps_clock_mono(out);
}
lv_mono_time m6cv_future(uint64_t add_ns)
{
    lv_mono_time now;
    memset(&now, 0, sizeof(now));
    (void)lvmps_clock_mono(&now);
    now.ns += add_ns;
    return now;
}
lv_process_identity m6cv_ident(uint32_t role, uint64_t dom, int64_t pid,
                               uint64_t start, uint64_t ctrlgen)
{
    lv_process_identity id;
    memset(&id, 0, sizeof(id));
    id.struct_size = (uint32_t)sizeof(id);
    id.role = role;
    id.issuance_domain = dom;
    id.boot_generation = lvmps_boot_generation();
    id.pid = pid;
    id.start_time = start;
    id.control_generation = ctrlgen;
    return id;
}

static int make_binding(m6cv_ud *e)
{
    lv_binding_record *b = &e->binding;
    lv_mono_time now;
    lv_binding_validation val;
    lv_diag d;
    lv_store_write_result wr;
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
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    memset(&d, 0, sizeof(d));
    if (lvmps_binding_validate(b, &now, &val, &d) != LV_OK ||
        val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
        fprintf(stderr, "m6cv fixture: binding validate failed: %s %s\n",
                lvmps_err_name(d.status), d.detail ? d.detail : "(null)");
        return 0;
    }
    memset(&wr, 0, sizeof(wr));
    memset(&d, 0, sizeof(d));
    if (e->sops->put_binding(e->store, b, (uint32_t)LV_AT3_REPO_COMMIT, &wr, &d) != LV_OK) {
        fprintf(stderr, "m6cv fixture: put_binding failed: %s %s\n",
                lvmps_err_name(d.status), d.detail ? d.detail : "(null)");
        return 0;
    }
    return 1;
}

void m6cv_make_rules(m6cv_ud *e, lv_update_rule_ref *r, uint64_t rule_gen,
                     const char *image_commit, const char *rules_ref, uint64_t rules_hash,
                     uint64_t base_types_hash, uint64_t base_checkers_hash)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->rule_generation = rule_gen;
    r->image_commit = image_commit;
    r->rules_ref = rules_ref;
    r->rules_content_hash = rules_hash;
    r->kernel_auth_ref = UINT64_C(0xAAAAAAAAAAAAAAAA);
    r->kernel_auth_binding_hash = e->binding.content_hash;
    r->kernel_auth_provider_version = e->binding.u.auth.provider_version;
    r->base_types_hash = base_types_hash;
    r->base_checkers_hash = base_checkers_hash;
}

void m6cv_make_contract(m6cv_ud *e, uint64_t rule_gen)
{
    lv_update_a2_item *it = e->contract_items;
    memset(it, 0, sizeof(e->contract_items));
    memset(&e->contract, 0, sizeof(e->contract));
    it[0].struct_size = (uint32_t)sizeof(it[0]);
    it[0].kind = (uint32_t)LV_UPDATE_A2_MANIFEST;
    it[0].required = 1u;
    it[0].item_id = "manifest.decl";
    it[0].expectation = "manifest declaration shape and versions";
    it[1].struct_size = (uint32_t)sizeof(it[1]);
    it[1].kind = (uint32_t)LV_UPDATE_A2_BUDGET;
    it[1].required = 1u;
    it[1].item_id = "budget.steps";
    it[1].expectation = "bounded step budget";
    it[2].struct_size = (uint32_t)sizeof(it[2]);
    it[2].kind = (uint32_t)LV_UPDATE_A2_BEHAVIOR;
    it[2].required = 1u;
    it[2].item_id = "behavior.obs";
    it[2].expectation = "observable behavior contract";
    e->contract.struct_size = (uint32_t)sizeof(e->contract);
    e->contract.rule_generation = rule_gen;
    e->contract.items = e->contract_items;
    e->contract.item_count = 3u;
    /* contract_hash computed by the independent model, not by the library. */
    e->contract.contract_hash = m6cv_a2_contract_hash(&e->contract);
}

static int load_lifecycle(m6cv_ud *e)
{
    /* The retire guard is the real implementation behind kplug.lifecycle's
     * documented lvmps_retire_guard_ops_v1 symbol; the full kplug wrapper also
     * needs a gate to create the lifecycle service, so the documented host
     * supply entry lvmps_retire_guard_service_create is used directly here
     * (implementation-versioned service entry, not user plugin ABI). */
    lv_kernel_plugin_env env;
    lv_diag d;
    lv_retire_guard_config rcfg;
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.arena = e->arena;
    env.cells = e->cells;
    e->life_state = NULL;
    e->guard = NULL;
    if (lvmps_retire_guard_service_create(&env, &e->life_state, &e->guard) != LV_OK) return 0;
    if (e->guard == NULL || e->guard->configure == NULL) return 0;
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.struct_size = (uint32_t)sizeof(rcfg);
    rcfg.arena = e->arena;
    rcfg.cells = e->cells;
    rcfg.max_holds = 64u;
    rcfg.max_holders = 16u;
    memset(&d, 0, sizeof(d));
    if (e->guard->configure(e->guard->ctx, &rcfg, &d) != LV_OK) return 0;
    return 1;
}

static int load_boot_update(m6cv_ud *e)
{
    char path[512];
    typedef const lv_kernel_plugin_desc *(*desc_fn)(void);
    typedef const lv_update_ops *(*ops_fn)(void);
    void *h;
    desc_fn df;
    ops_fn of;
    const lv_kernel_plugin_desc *desc;
    lv_kernel_plugin_env env;
    (void)snprintf(path, sizeof(path), "%s/kplug_boot_update.so", m6cv_kplug_dir());
    h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (h == NULL) { fprintf(stderr, "m6cv fixture: dlopen boot_update: %s\n", dlerror()); return 0; }
    df = (desc_fn)dlsym(h, "lvmps_kernel_plugin_v1");
    of = (ops_fn)dlsym(h, "lvmps_boot_update_ops_v1");
    if (df == NULL || of == NULL) return 0;
    desc = df();
    if (desc == NULL || desc->init == NULL) return 0;
    memset(&env, 0, sizeof(env));
    e->boot_state = NULL;
    if (desc->init(&env, &e->boot_state) != LV_OK) return 0;
    e->boot_handle = h;
    e->uops = of();
    return e->uops != NULL;
}

int m6cv_ud_init(m6cv_ud *e, const char *tag)
{
    char tmpl[160];
    const char *safe = (tag != NULL && tag[0] != '\0') ? tag : "probe";
    lv_store_open_config sc;
    lv_store_info info;
    lv_cell_core_config cc;
    lv_cell_spec cs;
    lv_diag d;
    lv_git_oid oid;
    memset(e, 0, sizeof(*e));
    (void)snprintf(tmpl, sizeof(tmpl), "/var/tmp/m6cv-%s-XXXXXX", safe);
    if (mkdtemp(tmpl) == NULL) { fprintf(stderr, "m6cv fixture: mkdtemp failed\n"); return 0; }
    (void)snprintf(e->base, sizeof(e->base), "%s", tmpl);
    (void)snprintf(e->store_dir, sizeof(e->store_dir), "%s/store", e->base);
    (void)snprintf(e->art_dir, sizeof(e->art_dir), "%s/artifacts", e->base);
    (void)snprintf(e->staging_dir, sizeof(e->staging_dir), "%s/staging", e->base);
    (void)snprintf(e->kernel_repo, sizeof(e->kernel_repo), "%s/kernel-repo", e->base);
    if (mkdir(e->store_dir, 0700) != 0 || mkdir(e->art_dir, 0700) != 0 ||
        mkdir(e->staging_dir, 0700) != 0) {
        fprintf(stderr, "m6cv fixture: mkdir failed\n"); return 0;
    }
    e->sops = lvmps_store_ops_v1();
    if (e->sops == NULL) return 0;
    memset(&sc, 0, sizeof(sc));
    sc.struct_size = (uint32_t)sizeof(sc);
    sc.root_path = e->store_dir;
    sc.required_durability = (uint32_t)LV_AT3_REPO_COMMIT;
    memset(&d, 0, sizeof(d));
    if (e->sops->open(&sc, &e->store, &d) != LV_OK) { fprintf(stderr, "m6cv fixture: store open: %s %s\n", lvmps_err_name(d.status), d.detail ? d.detail : "-"); return 0; }
    memset(&info, 0, sizeof(info));
    info.struct_size = (uint32_t)sizeof(info);
    if (e->store == NULL || e->sops->info(e->store, &info, NULL) != LV_OK ||
        info.effective_durability < (uint32_t)LV_AT2_MULTI_FILE) return 0;
    memset(&d, 0, sizeof(d));
    if (lvmps_artifact_provider_open(e->art_dir, 0u, &e->aops, &d) != LV_OK || e->aops == NULL) return 0;
    memset(&d, 0, sizeof(d));
    if (lvmps_git_create_repo(e->kernel_repo, "main", 0u, &d) != LV_OK) { fprintf(stderr, "m6cv fixture: git create: %s %s\n", lvmps_err_name(d.status), d.detail ? d.detail : "-"); return 0; }
    memset(&d, 0, sizeof(d));
    if (lvmps_git_resolve(e->kernel_repo, "refs/heads/main", &oid, &d) == LV_OK) return 0;
    e->arena_bytes = 6u * 1024u * 1024u;
    e->arena_mem = aligned_alloc(64u, e->arena_bytes);
    if (e->arena_mem == NULL) return 0;
    if (lvmps_arena_create(e->arena_mem, e->arena_bytes, &e->arena) != LV_OK) return 0;
    memset(&cc, 0, sizeof(cc));
    cc.arena = e->arena;
    cc.realm = 1u;
    cc.max_cells = 32u;
    if (lvmps_cell_core_create(&cc, &e->cells) != LV_OK) return 0;
    memset(&cs, 0, sizeof(cs));
    cs.mode = (uint32_t)LV_MODE_RESTRICTED;
    cs.max_inflight = 4u;
    if (lvmps_cell_core_add(e->cells, &cs, &e->cell) != LV_OK) return 0;
    if (!load_lifecycle(e)) { fprintf(stderr, "m6cv fixture: lifecycle guard load failed\n"); return 0; }
    if (!make_binding(e)) return 0;
    memset(&e->anchor, 0, sizeof(e->anchor));
    e->anchor.struct_size = (uint32_t)sizeof(e->anchor);
    e->anchor.kind = (uint32_t)LV_TRUST_ANCHOR_OPERATOR_POLICY;
    e->anchor.flags = (uint32_t)LV_TRUST_ANCHOR_FLAG_DEV_LOCAL;
    e->anchor.anchor_id = "anchor.m6cv";
    e->anchor.operator_id = "operator.m6cv";
    e->anchor.policy_ref = "policy:dev-local";
    e->anchor.scope = "m6cv-update-probe";
    e->anchor.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    e->anchor.evidence.version = 1u;
    e->anchor.evidence.digest = UINT64_C(0x55);
    m6cv_make_rules(e, &e->rules, 1u, M6CV_OLD_IMG, "rules:gen1",
                    UINT64_C(0x1111111111111111), UINT64_C(0xBBBBBBBBBBBBBBBB),
                    UINT64_C(0xCCCCCCCCCCCCCCCC));
    m6cv_make_contract(e, 1u);
    if (!load_boot_update(e)) { fprintf(stderr, "m6cv fixture: boot_update kplug load failed\n"); return 0; }
    return 1;
}

void m6cv_ud_fini(m6cv_ud *e)
{
    typedef struct { void *h; void *state; } kl;
    if (e == NULL) return;
    if (e->upd != NULL && e->uops != NULL && e->uops->close != NULL) {
        (void)e->uops->close(e->upd, NULL);
        e->upd = NULL;
    }
    if (e->boot_handle != NULL) {
        typedef const lv_kernel_plugin_desc *(*desc_fn)(void);
        desc_fn df = (desc_fn)dlsym(e->boot_handle, "lvmps_kernel_plugin_v1");
        if (df != NULL && df() != NULL && df()->fini != NULL && e->boot_state != NULL)
            (void)df()->fini(e->boot_state);
        dlclose(e->boot_handle);
        e->boot_handle = NULL;
    }
    if (e->life_handle != NULL) {
        typedef const lv_kernel_plugin_desc *(*desc_fn)(void);
        desc_fn df = (desc_fn)dlsym(e->life_handle, "lvmps_kernel_plugin_v1");
        if (df != NULL && df() != NULL && df()->fini != NULL && e->life_state != NULL)
            (void)df()->fini(e->life_state);
        dlclose(e->life_handle);
        e->life_handle = NULL;
    }
    if (e->aops != NULL) { lvmps_artifact_provider_close(e->aops); e->aops = NULL; }
    if (e->store != NULL && e->sops != NULL) { (void)e->sops->close(e->store, NULL); e->store = NULL; }
    if (e->base[0] != '\0') m6cv_rm_tree(e->base);
    free(e->arena_mem);
    memset(e, 0, sizeof(*e));
    (void)sizeof(kl);
}

int m6cv_ud_open(m6cv_ud *e)
{
    lv_diag d;
    lv_err err;
    memset(&e->cfg, 0, sizeof(e->cfg));
    e->cfg.struct_size = (uint32_t)sizeof(e->cfg);
    e->cfg.arena = e->arena;
    e->cfg.store = e->sops;
    e->cfg.store_handle = e->store;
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
    e->cfg.clock = NULL;
    e->cfg.clock_ctx = NULL;
    memset(&d, 0, sizeof(d));
    err = e->uops->open(NULL, &e->cfg, &e->upd, &d);
    if (err != LV_OK) {
        fprintf(stderr, "m6cv fixture: update open failed: %s %s\n", lvmps_err_name(err),
                d.detail ? d.detail : "(null)");
        return 0;
    }
    return 1;
}

void m6cv_ud_reconfigure(m6cv_ud *e, const lv_update_rule_ref *rules,
                         const lv_update_a2_contract *contract,
                         const lv_binding_record *binding)
{
    if (rules != NULL) { e->rules = *rules; e->rules.kernel_auth_binding_hash = e->binding.content_hash; }
    if (contract != NULL) e->contract = *contract;
    if (binding != NULL) e->binding = *binding;
}

void m6cv_ensure_arts(m6cv_ud *e, uint32_t ver)
{
    uint32_t i;
    if (ver > 1u || e->have_arts[ver]) return;
    if (ver == 1u) {
        /* artifact dev cache is name-keyed; candidate 2 reuses the same artifact
         * set (different image commit / rules only), as the provider forbids
         * same-name different-content dev artifacts. */
        if (!e->have_arts[0]) m6cv_ensure_arts(e, 0u);
        memcpy(e->arts[1], e->arts[0], sizeof(e->arts[0]));
        memcpy(e->digs[1], e->digs[0], sizeof(e->digs[0]));
        e->have_arts[1] = 1;
        return;
    }
    for (i = 0u; i < M6CV_ART_COUNT; ++i) {
        char data[160];
        lv_artifact_put put;
        lv_artifact_record rec;
        lv_diag d;
        int n;
        static uint8_t *cbuf = NULL;
        static size_t cbuf_len = 0;
        const uint8_t *payload = NULL;
        size_t payload_len = 0;
        memset(&e->arts[ver][i], 0, sizeof(e->arts[ver][i]));
        e->arts[ver][i].name = m6cv_art_names[i];
        e->arts[ver][i].digest.algorithm = (uint32_t)LVMPS_DIGEST_SHA256;
        if (i == (M6CV_ART_COUNT - 1u)) {
            /* probe-built candidate entry plugin (real .so bytes, staged copy) */
            const char *src = m6cv_candidate_plugin_path();
            FILE *ff = fopen(src, "rb");
            if (ff == NULL) { fprintf(stderr, "m6cv fixture: candidate plugin missing: %s\n", src); return; }
            (void)fseek(ff, 0, SEEK_END);
            cbuf_len = (size_t)ftell(ff);
            rewind(ff);
            free(cbuf);
            cbuf = (uint8_t *)malloc(cbuf_len + 1u);
            if (cbuf == NULL) { fclose(ff); return; }
            if (fread(cbuf, 1u, cbuf_len, ff) != cbuf_len) { fclose(ff); return; }
            fclose(ff);
            m6cv_sha256(cbuf, cbuf_len, e->arts[ver][i].digest.bytes);
            payload = cbuf;
            payload_len = cbuf_len;
            {
                char dst[420];
                FILE *of;
                (void)snprintf(dst, sizeof(dst), "%s/%s", e->staging_dir, m6cv_art_names[i]);
                of = fopen(dst, "wb");
                if (of == NULL) { fprintf(stderr, "m6cv fixture: staging candidate write failed\n"); return; }
                if (fwrite(cbuf, 1u, cbuf_len, of) != cbuf_len) { fclose(of); return; }
                fclose(of);
            }
        } else {
            n = snprintf(data, sizeof(data), "m6cv-artifact-v%u-%s", ver + 1u, m6cv_art_names[i]);
            m6cv_sha256(data, (size_t)n, e->arts[ver][i].digest.bytes);
            payload = (const uint8_t *)data;
            payload_len = (size_t)n;
        }
        e->digs[ver][i] = e->arts[ver][i].digest;
        memset(&put, 0, sizeof(put));
        memset(&rec, 0, sizeof(rec));
        put.struct_size = (uint32_t)sizeof(put);
        put.zone = (uint32_t)LV_ARTIFACT_ZONE_DEV_LOCAL;
        put.kind = (uint32_t)LV_ARTIFACT_KIND_BINARY;
        put.name = m6cv_art_names[i];
        put.data.ptr = payload;
        put.data.len = payload_len;
        put.required_durability = (uint32_t)LV_AT0_CONTEXT;
        memset(&d, 0, sizeof(d));
        if (e->aops->put(e->aops->ctx, &put, &rec, &d) != LV_OK) {
            fprintf(stderr, "m6cv fixture: artifact put failed: %s %s\n", lvmps_err_name(d.status),
                    d.detail ? d.detail : "(null)");
            return;
        }
    }
    e->have_arts[ver] = 1;
}

void m6cv_make_image(m6cv_ud *e, lv_program_image *img, uint32_t ver, const char *commit)
{
    m6cv_ensure_arts(e, ver);
    memset(img, 0, sizeof(*img));
    img->repo = "kernel";
    img->commit = commit;
    img->image_format = LVMPS_IMAGE_FORMAT_VERSION;
    img->abi_major = LVMPS_ABI_MAJOR;
    img->abi_minor = LVMPS_ABI_MINOR;
    img->abi_patch = LVMPS_ABI_PATCH;
    img->codec_version = LVMPS_CODEC_VERSION;
    img->type_schema_version = LVMPS_TYPE_SCHEMA_VERSION;
    img->artifacts = e->arts[ver];
    img->artifact_count = M6CV_ART_COUNT;
    img->manifest_root = NULL;
    img->compat_manifest = "compat:decl:v1";
    img->signature_ref = NULL;
    img->flags = (uint32_t)LV_IMAGE_FLAG_DEV_UNSIGNED;
}

void m6cv_make_plan(m6cv_ud *e, lv_initial_plan *plan,
                    lv_initial_material_entry *entries, uint32_t ver)
{
    static char paths[M6CV_ART_COUNT][420];
    uint32_t i;
    m6cv_ensure_arts(e, ver);
    memset(entries, 0, sizeof(lv_initial_material_entry) * M6CV_ART_COUNT);
    for (i = 0u; i < 7u; ++i) {
        entries[i].id = i + 1u;
        entries[i].flags = 0u;
        entries[i].artifact = m6cv_art_names[i];
        (void)snprintf(paths[i], sizeof(paths[i]), "%s/%s", e->staging_dir, m6cv_art_names[i]);
        entries[i].path = paths[i];
    }
    memset(plan, 0, sizeof(*plan));
    plan->struct_size = (uint32_t)sizeof(*plan);
    plan->entries = entries;
    plan->entry_count = 7u;
}

void m6cv_make_dep(m6cv_ud *e, lv_deployment_record *dep, const lv_program_image *img,
                   uint32_t ver, const char *deploy_id)
{
    m6cv_ensure_arts(e, ver);
    memset(dep, 0, sizeof(*dep));
    dep->struct_size = (uint32_t)sizeof(*dep);
    dep->flags = (uint32_t)LV_DEPLOY_FLAG_DEV_UNSIGNED;
    dep->deployment_id = deploy_id;
    dep->operator_id = "operator.m6cv";
    dep->trust_anchor_ref = "anchor.m6cv";
    dep->mode_axis = (uint32_t)LV_MODE_RESTRICTED;
    dep->trust_class = (uint32_t)LV_TRUST_CLASS_TRUSTED_HOST;
    dep->isolation_form = (uint32_t)LV_ISOLATION_SAME_PROCESS;
    dep->language = (uint32_t)LV_COMPONENT_LANG_C;
    dep->signature_policy = (uint32_t)LV_SIGNATURE_POLICY_NONE;
    dep->failure_policy = (uint32_t)LV_DEPLOY_FAILURE_REFUSE_LOAD;
    dep->image_commit = img->commit;
    dep->artifacts = e->arts[ver];
    dep->artifact_count = M6CV_ART_COUNT;
    dep->failure_conditions = "refuse on any unmet trust/isolation requirement";
    dep->verification_responsibility = "operator/deployment policy owner";
    dep->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    dep->evidence.version = 1u;
    dep->evidence.digest = UINT64_C(0x66);
    dep->evidence.data = (const uint8_t *)"m6cv update deployment declaration evidence";
    dep->evidence.len = strlen((const char *)dep->evidence.data);
}

void m6cv_make_gov(m6cv_ud *e, lv_update_governance *g, uint64_t seq)
{
    memset(g, 0, sizeof(*g));
    g->struct_size = (uint32_t)sizeof(*g);
    g->op.issuance_domain = 1u;
    g->op.boot_generation = lvmps_boot_generation();
    g->op.sequence = seq;
    g->actor = e->cell;
    g->auth_version = 1u;
    g->control_gen = 1u;
    g->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    g->evidence.version = 1u;
    g->evidence.digest = UINT64_C(0x99);
}

void m6cv_make_candidate(lv_update_candidate *cand, const lv_program_image *img,
                         const lv_initial_plan *plan, const lv_update_rule_ref *new_rules,
                         const lv_deployment_record *dep, const char *staging_path,
                         uint32_t flags)
{
    memset(cand, 0, sizeof(*cand));
    cand->struct_size = (uint32_t)sizeof(*cand);
    cand->flags = flags;
    cand->image = img;
    cand->initial_plan = plan;
    cand->staging_path = staging_path;
    cand->new_rules = *new_rules;
    cand->deployment = dep;
    cand->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    cand->evidence.version = 1u;
    cand->evidence.digest = UINT64_C(0x77);
}

void m6cv_make_product_items(lv_update_product_item *it, uint32_t ver)
{
    static char refs[3][64];
    static char obs[32];
    uint32_t n = ver + 2u;
    memset(it, 0, sizeof(lv_update_product_item) * 3u);
    (void)snprintf(refs[0], sizeof(refs[0]), "manifest:declaration:v%u", n);
    (void)snprintf(refs[1], sizeof(refs[1]), "budget:steps:v%u", n);
    (void)snprintf(refs[2], sizeof(refs[2]), "behavior:obs:v%u", n);
    (void)snprintf(obs, sizeof(obs), "observations:v%u", n);
    it[0].struct_size = (uint32_t)sizeof(it[0]);
    it[0].kind = (uint32_t)LV_UPDATE_A2_MANIFEST;
    it[0].item_id = "manifest.decl";
    it[0].actual_ref = refs[0];
    it[1].struct_size = (uint32_t)sizeof(it[1]);
    it[1].kind = (uint32_t)LV_UPDATE_A2_BUDGET;
    it[1].item_id = "budget.steps";
    it[1].actual_ref = refs[1];
    it[1].budget_units = 1000u;
    it[1].budget_kind = "steps";
    it[2].struct_size = (uint32_t)sizeof(it[2]);
    it[2].kind = (uint32_t)LV_UPDATE_A2_BEHAVIOR;
    it[2].item_id = "behavior.obs";
    it[2].actual_ref = refs[2];
    it[2].observation_ref = obs;
}

void m6cv_make_product(m6cv_ud *e, lv_update_product *prod, const lv_program_image *img,
                       uint32_t ver, lv_update_product_item *items)
{
    uint64_t adig;
    (void)e;
    m6cv_make_product_items(items, ver);
    adig = m6cv_artifact_set_digest(img); /* independent canonical digest */
    memset(prod, 0, sizeof(*prod));
    prod->struct_size = (uint32_t)sizeof(*prod);
    prod->image_commit = img->commit;
    prod->artifact_set_ref = ver == 0u ? "artifacts:v1" : "artifacts:v2";
    prod->artifact_set_digest = adig;
    prod->declaration_ref = "declaration:v1";
    prod->declaration_digest = UINT64_C(0x1234);
    prod->type_manifest_ref = "type-manifest:v1";
    prod->protocol_manifest_ref = "protocol-manifest:v1";
    prod->items = items;
    prod->item_count = 3u;
    prod->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    prod->evidence.version = 1u;
    prod->evidence.digest = UINT64_C(0x88);
}

/* ---------------- control fixture ---------------- */
lv_err m6cv_ctl_init(m6cv_ctl *c, const char *tag)
{
    char tmpl[160];
    const char *safe = (tag != NULL && tag[0] != '\0') ? tag : "ctl";
    lv_store_open_config sc;
    lv_control_config cfg;
    lv_diag d;
    lv_err err;
    const char *p;
    memset(c, 0, sizeof(*c));
    (void)snprintf(tmpl, sizeof(tmpl), "/var/tmp/m6cv-%s-XXXXXX", safe);
    if (mkdtemp(tmpl) == NULL) return LV_E_NOT_READY;
    (void)snprintf(c->root, sizeof(c->root), "%s", tmpl);
    (void)snprintf(c->sock_path, sizeof(c->sock_path), "%s/xproc.sock", c->root);
    c->sops = lvmps_store_ops_v1();
    c->realm = 7u;
    c->boot = lvmps_boot_generation();
    p = getenv("LVMPS_M6CV_CONTROL_OPS");
    (void)p;
    {
        typedef const lv_control_ops *(*cops_fn)(void);
        cops_fn cf = (cops_fn)dlsym(RTLD_DEFAULT, "lvmps_control_ops_v1");
        if (cf == NULL) return LV_E_NOT_READY;
        c->ops = cf();
    }
    if (c->sops == NULL || c->ops == NULL || c->ops->open == NULL) return LV_E_NOT_READY;
    memset(&sc, 0, sizeof(sc));
    sc.struct_size = (uint32_t)sizeof(sc);
    sc.root_path = c->root;
    sc.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    memset(&d, 0, sizeof(d));
    err = c->sops->open(&sc, &c->store, &d);
    if (err != LV_OK) return err;
    c->arena_bytes = 1u * 1024u * 1024u;
    c->arena_mem = aligned_alloc(64u, c->arena_bytes);
    if (c->arena_mem == NULL) return LV_E_NOT_READY;
    if (lvmps_arena_create(c->arena_mem, c->arena_bytes, &c->arena) != LV_OK) return LV_E_NOT_READY;
    memset(&cfg, 0, sizeof(cfg));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = c->arena;
    cfg.realm = c->realm;
    cfg.boot_generation = c->boot;
    cfg.store = c->sops;
    cfg.store_handle = c->store;
    cfg.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    cfg.max_instances = 32u;
    cfg.max_txns = 8u;
    cfg.clock = m6cv_clock;
    cfg.clock_ctx = NULL;
    memset(&d, 0, sizeof(d));
    err = c->ops->open(NULL, &cfg, &c->ctl, &d);
    return err;
}

void m6cv_ctl_fini(m6cv_ctl *c)
{
    if (c == NULL) return;
    if (c->ctl != NULL && c->ops != NULL && c->ops->close != NULL) {
        (void)c->ops->close(c->ctl, NULL);
        c->ctl = NULL;
    }
    if (c->store != NULL && c->sops != NULL) {
        (void)c->sops->close(c->store, NULL);
        c->store = NULL;
    }
    if (c->root[0] != '\0') m6cv_rm_tree(c->root);
    free(c->arena_mem);
    memset(c, 0, sizeof(*c));
}
/* M6a independent verification fixture implementation. */
#include "m6a_fixture.h"
#include "m6a_model.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

lv_err m6a_fx_clock(void *ctx, lv_mono_time *out) {
    m6a_fx *fx = (m6a_fx *)ctx;
    if (fx == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    *out = fx->now;
    return LV_OK;
}

static void m6a_rm_tree(const char *path) {
    DIR *d;
    struct dirent *e;
    char child[1024];
    struct stat st;
    if (path == NULL || path[0] == '\0') {
        return;
    }
    if (lstat(path, &st) != 0) {
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        (void)unlink(path);
        return;
    }
    d = opendir(path);
    if (d != NULL) {
        while ((e = readdir(d)) != NULL) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
                continue;
            }
            (void)snprintf(child, sizeof(child), "%s/%s", path, e->d_name);
            m6a_rm_tree(child);
        }
        (void)closedir(d);
    }
    (void)rmdir(path);
}

int m6a_fx_init(m6a_fx *fx, const char *tag) {
    char tmpl[256];
    char safe[64];
    size_t j = 0;
    if (fx == NULL) {
        return -1;
    }
    memset(fx, 0, sizeof(*fx));
    if (tag == NULL) {
        tag = "probe";
    }
    for (size_t i = 0; tag[i] != '\0' && j + 1 < sizeof(safe); i++) {
        char c = tag[i];
        safe[j++] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                            (c >= '0' && c <= '9') || c == '-' || c == '_'
                        ? c
                        : '_';
    }
    safe[j] = '\0';
    (void)snprintf(tmpl, sizeof(tmpl), "/var/tmp/lv-mps-m6av-%s-%ld-XXXXXX", safe,
                   (long)getpid());
    if (mkdtemp(tmpl) == NULL) {
        return -1;
    }
    (void)snprintf(fx->root, sizeof(fx->root), "%s", tmpl);
    (void)snprintf(fx->store_root, sizeof(fx->store_root), "%s/store", fx->root);
    if (mkdir(fx->store_root, 0755) != 0 && errno != EEXIST) {
        return -1;
    }
    fx->arena_bytes = M6A_FX_ARENA_BYTES;
    fx->arena_mem = aligned_alloc(64u, fx->arena_bytes);
    if (fx->arena_mem == NULL) {
        return -1;
    }
    if (lvmps_arena_create(fx->arena_mem, fx->arena_bytes, &fx->arena) != LV_OK) {
        return -1;
    }
    fx->boot_gen = lvmps_boot_generation();
    fx->now.ns = UINT64_C(1000000000);
    fx->now.boot_generation = fx->boot_gen;
    return 0;
}

void m6a_fx_destroy(m6a_fx *fx) {
    if (fx == NULL) {
        return;
    }
    m6a_host_close(fx);
    m6a_outbox_close(fx);
    m6a_effects_close(fx);
    m6a_faults_close(fx);
    m6a_store_close(fx);
    if (fx->root[0] != '\0') {
        m6a_rm_tree(fx->root);
    }
    free(fx->arena_mem);
    memset(fx, 0, sizeof(*fx));
}

void m6a_fx_advance(m6a_fx *fx, uint64_t nanos) {
    fx->now.ns += nanos;
}

lv_cell_id m6a_cell(uint64_t realm, uint64_t instance, uint64_t generation) {
    lv_cell_id c;
    c.realm = realm;
    c.instance = instance;
    c.generation = generation;
    return c;
}

lv_op_id m6a_op(uint64_t sequence) {
    lv_op_id o;
    o.issuance_domain = UINT64_C(0x4d3641);
    o.boot_generation = lvmps_boot_generation();
    o.sequence = sequence;
    return o;
}

lv_err m6a_store_open(m6a_fx *fx, uint32_t required_durability) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_store_open_config cfg;
    lv_diag diag;
    lv_err err;
    if (ops == NULL || ops->open == NULL || fx->store != NULL) {
        return LV_E_NOT_READY;
    }
    memset(&cfg, 0, sizeof(cfg));
    memset(&diag, 0, sizeof(diag));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.root_path = fx->store_root;
    cfg.required_durability = required_durability;
    err = ops->open(&cfg, &fx->store, &diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&fx->store_info, 0, sizeof(fx->store_info));
    fx->store_info.struct_size = (uint32_t)sizeof(fx->store_info);
    if (ops->info != NULL) {
        (void)ops->info(fx->store, &fx->store_info, &diag);
    }
    return LV_OK;
}

void m6a_store_close(m6a_fx *fx) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_diag diag;
    if (fx->store == NULL || ops == NULL || ops->close == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    (void)ops->close(fx->store, &diag);
    fx->store = NULL;
}

lv_err m6a_faults_open(m6a_fx *fx, int with_store, uint32_t max_facts,
                       uint32_t max_audits, uint32_t max_pending,
                       uint32_t batch_limit, uint32_t max_retries,
                       uint32_t report_durability) {
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lv_faults_config cfg;
    lv_diag diag;
    lv_err err;
    if (ops == NULL || ops->open == NULL || fx->faults != NULL) {
        return LV_E_NOT_READY;
    }
    memset(&cfg, 0, sizeof(cfg));
    memset(&diag, 0, sizeof(diag));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = fx->arena;
    if (with_store != 0) {
        cfg.store = lvmps_store_ops_v1();
        cfg.store_handle = fx->store;
    }
    cfg.writer_id = UINT64_C(0x6d366166);
    cfg.max_facts = max_facts;
    cfg.max_audits = max_audits;
    cfg.max_pending_reports = max_pending;
    cfg.report_policy.struct_size = (uint32_t)sizeof(cfg.report_policy);
    cfg.report_policy.required_durability = report_durability;
    cfg.report_policy.batch_limit = batch_limit;
    cfg.report_policy.max_pending = max_pending;
    cfg.report_policy.max_retries = max_retries;
    cfg.clock = m6a_fx_clock;
    cfg.clock_ctx = fx;
    err = ops->open(ops->ctx, &cfg, &fx->faults, &diag);
    return err;
}

void m6a_faults_close(m6a_fx *fx) {
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lv_diag diag;
    if (fx->faults == NULL || ops == NULL || ops->close == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    (void)ops->close(fx->faults, &diag);
    fx->faults = NULL;
}

lv_err m6a_effects_open(m6a_fx *fx, uint32_t max_templates, uint32_t max_domains,
                        uint32_t max_contribs, uint32_t max_records,
                        uint32_t max_evidence, uint64_t writer_id) {
    const lv_effect_ops *ops = lvmps_effect_ops_v1();
    lv_effects_config cfg;
    lv_diag diag;
    lv_err err;
    if (ops == NULL || ops->open == NULL || fx->effects != NULL) {
        return LV_E_NOT_READY;
    }
    memset(&cfg, 0, sizeof(cfg));
    memset(&diag, 0, sizeof(diag));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = fx->arena;
    cfg.store = fx->store != NULL ? lvmps_store_ops_v1() : NULL;
    cfg.store_handle = fx->store;
    cfg.faults = lvmps_faults_ops_v1();
    cfg.faults_handle = fx->faults;
    cfg.writer_id = writer_id;
    cfg.max_templates = max_templates;
    cfg.max_domains = max_domains;
    cfg.max_contributions = max_contribs;
    cfg.max_disposal_records = max_records;
    cfg.max_evidence = max_evidence;
    cfg.default_required_durability = LV_AT2_MULTI_FILE;
    cfg.default_timeout_ns = 0u;
    cfg.clock = m6a_fx_clock;
    cfg.clock_ctx = fx;
    err = ops->open(ops->ctx, &cfg, &fx->effects, &diag);
    return err;
}

void m6a_effects_close(m6a_fx *fx) {
    const lv_effect_ops *ops = lvmps_effect_ops_v1();
    lv_diag diag;
    if (fx->effects == NULL || ops == NULL || ops->close == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    (void)ops->close(fx->effects, &diag);
    fx->effects = NULL;
}

lv_err m6a_outbox_open(m6a_fx *fx, uint32_t max_records, uint32_t max_adapters,
                       uint64_t default_durability) {
    const lv_outbox_ops *ops = lvmps_outbox_ops_v1();
    lv_outbox_config cfg;
    lv_diag diag;
    lv_err err;
    if (ops == NULL || ops->open == NULL || fx->outbox != NULL) {
        return LV_E_NOT_READY;
    }
    memset(&cfg, 0, sizeof(cfg));
    memset(&diag, 0, sizeof(diag));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = fx->arena;
    cfg.store = lvmps_store_ops_v1();
    cfg.store_handle = fx->store;
    cfg.faults = lvmps_faults_ops_v1();
    cfg.faults_handle = fx->faults;
    cfg.writer_id = UINT64_C(0x6d36616f);
    cfg.max_records = max_records;
    cfg.max_adapters = max_adapters;
    cfg.default_required_durability = (uint32_t)default_durability;
    cfg.clock = m6a_fx_clock;
    cfg.clock_ctx = fx;
    err = ops->open(ops->ctx, &cfg, &fx->outbox, &diag);
    return err;
}

void m6a_outbox_close(m6a_fx *fx) {
    const lv_outbox_ops *ops = lvmps_outbox_ops_v1();
    lv_diag diag;
    if (fx->outbox == NULL || ops == NULL || ops->close == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    (void)ops->close(fx->outbox, &diag);
    fx->outbox = NULL;
}

lv_err m6a_host_open(m6a_fx *fx, lv_disposal_provider_resolve_fn resolve,
                     void *resolve_ctx, const lv_retire_guard_ops *retire,
                     uint64_t default_timeout_ns, uint32_t default_budget_steps,
                     uint32_t max_attempts_cap) {
    const lv_disposal_host_ops *ops = lvmps_disposal_host_ops_v1();
    lv_disposal_host_config cfg;
    lv_diag diag;
    lv_err err;
    if (ops == NULL || ops->open == NULL || fx->host != NULL) {
        return LV_E_NOT_READY;
    }
    memset(&cfg, 0, sizeof(cfg));
    memset(&diag, 0, sizeof(diag));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = fx->arena;
    cfg.faults = lvmps_faults_ops_v1();
    cfg.faults_handle = fx->faults;
    cfg.store = lvmps_store_ops_v1();
    cfg.store_handle = fx->store;
    cfg.retire = retire;
    cfg.resolve_provider = resolve;
    cfg.resolve_ctx = resolve_ctx;
    cfg.host_id_hash = UINT64_C(0x6d3661686f7374);
    cfg.default_timeout_ns = default_timeout_ns;
    cfg.default_budget_steps = default_budget_steps;
    cfg.max_attempts_cap = max_attempts_cap;
    cfg.clock = m6a_fx_clock;
    cfg.clock_ctx = fx;
    err = ops->open(ops->ctx, &cfg, &fx->host, &diag);
    return err;
}

void m6a_host_close(m6a_fx *fx) {
    const lv_disposal_host_ops *ops = lvmps_disposal_host_ops_v1();
    lv_diag diag;
    if (fx->host == NULL || ops == NULL || ops->close == NULL) {
        return;
    }
    memset(&diag, 0, sizeof(diag));
    (void)ops->close(fx->host, &diag);
    fx->host = NULL;
}

lv_err m6a_emit_fault(m6a_fx *fx, uint32_t category, uint32_t phase,
                      uint32_t mode, lv_cell_id subject, lv_cell_id domain,
                      lv_fault_fact *out) {
    const lv_faults_ops *ops = lvmps_faults_ops_v1();
    lv_fault_fact f;
    lv_diag diag;
    lv_err err;
    if (ops == NULL || ops->emit == NULL || fx->faults == NULL) {
        return LV_E_NOT_READY;
    }
    memset(&f, 0, sizeof(f));
    memset(&diag, 0, sizeof(diag));
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = LVMPS_FAULT_RECORD_VERSION_M6A;
    f.mode = mode;
    f.phase = phase;
    f.reason = (lv_reason)LV_REASON_AUTH_DENIED;
    f.category = category;
    f.effect_state = phase == (uint32_t)LV_FAULT_PHASE_BLOCKED
                          ? (uint32_t)LV_FAULT_EFFECT_NO
                      : phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN
                          ? (uint32_t)LV_FAULT_EFFECT_UNKNOWN
                          : (uint32_t)LV_FAULT_EFFECT_OCCURRED;
    f.default_action = m6a_default_action_oracle(category, mode, phase);
    f.actual_action = 0u;
    f.subject = subject;
    f.domain = domain;
    f.detail = "m6a.probe";
    err = ops->emit(fx->faults, &f, out, &diag);
    return err;
}

lv_err m6a_put_disposal_binding(m6a_fx *fx, const lv_binding_key *key,
                                uint32_t disposal_kind, uint32_t authority,
                                uint64_t provider_id_hash, uint32_t provider_version,
                                uint32_t path_class, uint64_t generation,
                                uint64_t expires_at_ns, lv_binding_record *out) {
    const lv_store_ops *ops = lvmps_store_ops_v1();
    lv_binding_record rec;
    lv_diag diag;
    lv_err err;
    if (ops == NULL || ops->put_binding == NULL || fx->store == NULL || key == NULL) {
        return LV_E_NOT_READY;
    }
    memset(&rec, 0, sizeof(rec));
    memset(&diag, 0, sizeof(diag));
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.key = *key;
    rec.record_generation = generation;
    rec.issued_at_ns = fx->now.ns;
    rec.expires_at_ns = expires_at_ns;
    rec.boot_generation = fx->now.boot_generation;
    rec.u.disposal.disposal_kind = disposal_kind;
    rec.u.disposal.authority = authority;
    rec.u.disposal.provider_path_class = path_class;
    if (disposal_kind == (uint32_t)LV_BINDING_DISPOSAL_PLUGIN) {
        rec.u.disposal.provider_api_version = LVMPS_DISPOSAL_API_VERSION;
        rec.u.disposal.provider_version = provider_version;
        rec.u.disposal.provider_id_hash = provider_id_hash;
    }
    rec.u.disposal.issuer_id_hash = UINT64_C(0x697373756572);
    {
        lv_store_write_result wres;
        memset(&wres, 0, sizeof(wres));
        wres.struct_size = (uint32_t)sizeof(wres);
        err = ops->put_binding(fx->store, &rec, (uint32_t)LV_AT3_REPO_COMMIT, &wres,
                               &diag);
    }
    return err;
}

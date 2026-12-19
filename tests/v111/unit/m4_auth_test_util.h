/* M4.A auth/binding test utility (implementation-side tests; public ABI only).
 *
 * Builds a minimal real host (arena, handle table, CellCore, fault log, gate,
 * kernel plugin loader) and loads the REAL kplug_kernel_auth.so wrapper through
 * the kernel plugin loader, resolving lvmps_kernel_auth_ops_v1,
 * lvmps_kernel_auth_model_ops_v1 and lvmps_mode_ops_v1.
 */
#ifndef M4_AUTH_TEST_UTIL_H
#define M4_AUTH_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/mechanism.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/plugin/auth.h>

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif

#define M4AU_REALM UINT64_C(0x4D344155)
#define M4AU_ARENA_BYTES (8u * 1024u * 1024u)
#define M4AU_MAX_HOOKS 8u
#define M4AU_MAX_TICKETS 1024u
#define M4AU_PATH_MAX 512u
#define M4AU_PLUGIN_ID "kplug.kernel_auth"
#define M4AU_PLUGIN_VERSION 1u
#define M4AU_OPS_SYMBOL "lvmps_kernel_auth_ops_v1"
#define M4AU_MODEL_SYMBOL "lvmps_kernel_auth_model_ops_v1"
#define M4AU_MODE_SYMBOL "lvmps_mode_ops_v1"
#define M4AU_ISSUER_HASH UINT64_C(0xA11CE00000000001)

typedef struct m4au_result {
    int passed;
    int failed;
} m4au_result;

typedef struct m4au_target_obs {
    int calls;
    int effects;
    uint32_t outcome;
    lv_err ret;
} m4au_target_obs;

typedef struct m4au_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_plugin_load_record rec;
    const lv_kernel_auth_ops *v1;
    const lv_kernel_auth_model_ops *model;
    const lv_mode_service_ops *mode;
    lv_cell_id root;
    uint64_t boot_gen;
    lv_diag diag;
} m4au_env;

typedef struct m4au_query_opts {
    lv_cell_id subject;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint32_t mode;
    uint32_t effect_kind;
    uint32_t target_type;
    uint64_t units;
    uint32_t op_flags;
    uint32_t query_flags;
    lv_handle target;
    uint64_t policy_version;
    uint64_t target_revision;
    uint64_t required_process;
    lv_cell_id target_owner;
    lv_mono_time response_deadline;
} m4au_query_opts;

static inline int m4au_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static inline int m4au_cell_zero(lv_cell_id a) {
    return a.realm == 0u && a.instance == 0u && a.generation == 0u;
}

static inline void m4au_check(m4au_result *r, const char *name, int cond,
                              const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m4au_check(m4au_result *r, const char *name, int cond,
                              const char *fmt, ...) {
    va_list ap;
    if (cond) {
        r->passed++;
        printf("PASS %s\n", name);
        return;
    }
    r->failed++;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m4au_finish(const m4au_result *r, const char *probe) {
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline const char *m4au_plugin_dir(void) {
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return LVMPS_V111_KPLUG_DIR;
}

static inline lv_err m4au_start(m4au_env *e, uint32_t gate_flags,
                                uint32_t required_hooks) {
    char path[M4AU_PATH_MAX];
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;
    lv_plugin_load_spec spec;
    void *sym = NULL;
    const lv_kernel_auth_ops *(*v1_entry)(void) = NULL;
    const lv_kernel_auth_model_ops *(*m_entry)(void) = NULL;
    const lv_mode_service_ops *(*mode_entry)(void) = NULL;
    lv_err err;

    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(&e->diag);
    e->boot_gen = lvmps_boot_generation();
    e->arena_mem = aligned_alloc(64u, M4AU_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M4AU_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M4AU_REALM;
    hcfg.boot_generation = e->boot_gen;
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 2048u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M4AU_REALM;
    ccfg.max_cells = 128u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 128u;
    fcfg.reserved = 4u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = M4AU_REALM;
    gcfg.max_hooks = M4AU_MAX_HOOKS;
    gcfg.max_tickets = M4AU_MAX_TICKETS;
    gcfg.required_hook_kinds = required_hooks;
    gcfg.flags = gate_flags;
    err = lvmps_gate_create(&gcfg, &e->gate);
    if (err != LV_OK) {
        return err;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    memset(&lcfg, 0, sizeof(lcfg));
    lcfg.arena = e->arena;
    lcfg.cells = e->cells;
    lcfg.handles = e->handles;
    lcfg.gate = e->gate;
    lcfg.faults = e->faults;
    lcfg.mechanisms = &e->mech;
    lcfg.issuance_domain = M4AU_REALM;
    lcfg.max_plugins = 8u;
    err = lvmps_plugin_loader_create(&lcfg, &e->loader);
    if (err != LV_OK) {
        return err;
    }
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = M4AU_PLUGIN_ID;
    spec.expected_id_hash =
        lvmps_fnv1a64(M4AU_PLUGIN_ID, strlen(M4AU_PLUGIN_ID));
    spec.expected_version = M4AU_PLUGIN_VERSION;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 16u;
    spec.cell_quota_units = 4096u;
    memset(&e->rec, 0, sizeof(e->rec));
    (void)snprintf(path, sizeof(path), "%s/kplug_kernel_auth.so",
                   m4au_plugin_dir());
    err = lvmps_plugin_loader_load(e->loader, path, &spec, &e->rec,
                                   &e->diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      M4AU_OPS_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memcpy(&v1_entry, &sym, sizeof(v1_entry));
    e->v1 = v1_entry();
    sym = NULL;
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      M4AU_MODEL_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memcpy(&m_entry, &sym, sizeof(m_entry));
    e->model = m_entry();
    sym = NULL;
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      M4AU_MODE_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memcpy(&mode_entry, &sym, sizeof(mode_entry));
    e->mode = mode_entry();
    if (e->v1 == NULL || e->model == NULL || e->mode == NULL) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static inline lv_err m4au_unload(m4au_env *e) {
    lv_diag d;
    lv_err err;
    if (e->rec.load_id == 0u) {
        return LV_OK;
    }
    lvmps_diag_clear(&d);
    err = lvmps_plugin_loader_unload(e->loader, e->rec.load_id, &d);
    if (err == LV_OK) {
        e->rec.load_id = 0u;
    }
    return err;
}

static inline lv_err m4au_stop(m4au_env *e) {
    lv_err err = m4au_unload(e);
    free(e->arena_mem);
    e->arena_mem = NULL;
    return err;
}

/* Add a restricted cell under parent (zero parent = root), transition to
 * RUNNING. */
static inline lv_err m4au_add_cell(m4au_env *e, lv_cell_id parent,
                                   uint64_t quota, uint32_t max_inflight,
                                   lv_cell_id *out) {
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = max_inflight;
    spec.quota_units = quota;
    err = lvmps_cell_core_add(e->cells, &spec, &id);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(e->cells, &id, (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(e->cells, &id,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    if (err == LV_OK && out != NULL) {
        *out = id;
    }
    return err;
}

static inline lv_err m4au_issue(m4au_env *e, lv_cell_id owner, uint32_t tag,
                                lv_handle *out) {
    lv_handle_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = tag;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    return lvmps_handle_issue(e->handles, &spec, out);
}

static inline void m4au_key_domain(m4au_env *e, uint64_t domain,
                                   lv_binding_key *key) {
    memset(key, 0, sizeof(*key));
    key->scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key->realm = M4AU_REALM;
    key->domain = domain != 0u ? domain : e->root.instance;
}

static inline void m4au_key_cell(lv_cell_id cell, lv_binding_key *key) {
    memset(key, 0, sizeof(*key));
    key->scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    key->realm = cell.realm;
    key->cell = cell;
}

/* Build an explicit kernel-default AuthBinding record (request form). */
static inline void m4au_kernel_binding(const lv_binding_key *key,
                                       uint32_t authority, uint32_t flags,
                                       uint64_t issuer_hash,
                                       lv_cell_id issuer_cell,
                                       lv_binding_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    out->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    out->flags = flags;
    out->key = *key;
    out->u.auth.auth_kind =
        (uint32_t)LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT;
    out->u.auth.authority = authority;
    out->u.auth.provider_path_class = (uint32_t)LV_AUTH_FAST;
    out->u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    out->u.auth.provider_version = 1u;
    out->u.auth.provider_caps = 0u;
    out->u.auth.provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
    out->u.auth.issuer_id_hash = issuer_hash != 0u ? issuer_hash : M4AU_ISSUER_HASH;
    out->u.auth.issuer_cell = issuer_cell;
}

/* Build a user-plugin AuthBinding record (request form). provider_id_hash is
 * the FNV of provider_id. m4_caps is recorded as provider_caps. */
static inline void m4au_user_binding(const lv_binding_key *key,
                                     const char *provider_id,
                                     uint32_t provider_version,
                                     uint32_t path_class, uint32_t m4_caps,
                                     uint32_t authority, uint64_t issuer_hash,
                                     lv_cell_id issuer_cell,
                                     const uint8_t *proof, size_t proof_len,
                                     lv_binding_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    out->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    out->flags = 0u;
    out->key = *key;
    out->u.auth.auth_kind = (uint32_t)LV_BINDING_AUTH_USER_PLUGIN;
    out->u.auth.authority = authority;
    out->u.auth.provider_path_class = path_class;
    out->u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    out->u.auth.provider_version = provider_version;
    out->u.auth.provider_caps = m4_caps;
    out->u.auth.provider_id_hash =
        lvmps_fnv1a64(provider_id, strlen(provider_id));
    out->u.auth.issuer_id_hash = issuer_hash != 0u ? issuer_hash : UINT64_C(0xB0B);
    out->u.auth.issuer_cell = issuer_cell;
    out->u.auth.authority_proof.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->u.auth.authority_proof.version = 1u;
    out->u.auth.authority_proof.data = proof;
    out->u.auth.authority_proof.len = proof_len;
}

static inline lv_err m4au_bind_kernel(m4au_env *e, const lv_binding_key *key,
                                      lv_binding_record *out) {
    lv_binding_record rec;
    lv_cell_id zero;
    memset(&zero, 0, sizeof(zero));
    if (key->scope == (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT ||
        (key->scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
         key->domain == 0u)) {
        m4au_kernel_binding(key, (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH,
                            (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL,
                            UINT64_C(0x4B45524E454C), zero, &rec);
    } else {
        m4au_kernel_binding(key, (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER, 0u,
                            M4AU_ISSUER_HASH, e->root, &rec);
    }
    return e->model->bind_provider(e->model->ctx, &rec, NULL, NULL, out,
                                   &e->diag);
}

/* Install a capability snapshot P; cp may be NULL when count == 0. */
static inline lv_err m4au_install_p(m4au_env *e, const lv_allow_entry *cp,
                                    uint32_t n, uint64_t param_limit,
                                    lv_auth_capability_snapshot *out) {
    lv_auth_capability_snapshot in;
    memset(&in, 0, sizeof(in));
    in.struct_size = (uint32_t)sizeof(in);
    in.type_content_hash = UINT64_C(0x7E1);
    in.impl_version = 1u;
    in.param_limit_units = param_limit;
    in.compiled_rule_version = 1u;
    in.cp_view_id = 1u;
    in.cp_view_version = 1u;
    in.cp_count = n;
    in.cp_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    in.cp = cp;
    in.source_ref = 1u;
    return e->model->capability_install(e->model->ctx, &in, out, &e->diag);
}

static inline void m4au_allow(lv_allow_entry *e, uint32_t effect,
                              uint32_t target, uint64_t max_units) {
    memset(e, 0, sizeof(*e));
    e->effect_kind = effect;
    e->target_type = target;
    e->flags = LV_ALLOW_ENTRY_ALLOW;
    e->max_units = max_units;
}

static inline void m4au_deny(lv_allow_entry *e, uint32_t effect,
                             uint32_t target) {
    memset(e, 0, sizeof(*e));
    e->effect_kind = effect;
    e->target_type = target;
    e->flags = LV_ALLOW_ENTRY_DENY;
    e->max_units = 0u;
}

/* Fill common grant fields (input form): new grant (ids 0), delegated parent
 * refs 0, expires 0, response deadline 0. */
static inline void m4au_grant_init(lv_auth_grant *g, const lv_allow_entry *ct,
                                   uint32_t ct_count, uint32_t issuer_kind,
                                   lv_cell_id issuer_cell,
                                   uint64_t issuer_id_hash, lv_cell_id subject,
                                   lv_cell_id target, uint64_t p_ref,
                                   uint64_t resource_limit,
                                   uint64_t resource_owner_is_target) {
    memset(g, 0, sizeof(*g));
    g->struct_size = (uint32_t)sizeof(*g);
    g->flags = LV_AUTH_GRANT_FLAG_NONE;
    g->issuer_domain = M4AU_REALM;
    g->issuer_kind = issuer_kind;
    g->issuer_cell = issuer_cell;
    g->issuer_id_hash = issuer_id_hash;
    g->subject = subject;
    g->target_instance = target;
    g->resource_owner = resource_owner_is_target ? target
                                                 : (lv_cell_id){0u, 0u, 0u};
    g->p_ref = p_ref;
    g->resource_limit_units = resource_limit;
    g->ct_view_id = 1u;
    g->ct_view_version = 1u;
    g->ct_count = ct_count;
    g->ct_format = LVMPS_ALLOW_ENTRY_FORMAT_M1;
    g->ct = ct;
    g->expiry_action = (uint32_t)LV_AUTH_EXPIRY_RECLAIM;
}

static inline lv_err m4au_policy(m4au_env *e, uint64_t version, uint64_t hash,
                                 lv_auth_policy_info *out) {
    lv_auth_policy_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.policy_version = version;
    spec.content_hash = hash;
    return e->model->policy_install(e->model->ctx, &spec, out, &e->diag);
}

static inline lv_err m4au_task_bind(m4au_env *e, lv_cell_id subject,
                                    lv_cell_id instance, uint64_t binding_gen,
                                    uint64_t task_gen, uint64_t grant_id,
                                    uint64_t p_ref, uint64_t auth_version,
                                    uint64_t mode, lv_auth_local_binding *out) {
    lv_auth_local_binding in;
    memset(&in, 0, sizeof(in));
    in.struct_size = (uint32_t)sizeof(in);
    in.subject = subject;
    in.instance = instance;
    in.binding_gen = binding_gen;
    in.task_gen = task_gen;
    in.grant_id = grant_id;
    in.p_ref = p_ref;
    in.auth_version = auth_version;
    in.mode = mode;
    return e->model->task_bind(e->model->ctx, &in, out, &e->diag);
}

/* Build an OP_V1 facts-backed query (facts buffer provided by caller). */
static inline void m4au_query(m4au_env *e, const m4au_query_opts *o,
                              uint8_t *facts_buf, size_t facts_cap,
                              lv_auth_query *q) {
    lv_auth_op_facts f;
    lv_bytes_out enc;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.flags = o->op_flags;
    f.effect_kind = o->effect_kind;
    f.target_type = o->target_type;
    f.units = o->units;
    f.target_revision = o->target_revision;
    f.target_owner = o->target_owner;
    f.required_process = o->required_process;
    f.policy_version = o->policy_version;
    f.response_deadline = o->response_deadline;
    memset(&enc, 0, sizeof(enc));
    enc.buf = facts_buf;
    enc.cap = facts_cap;
    (void)lvmps_auth_op_facts_encode(&f, &enc, NULL);
    memset(q, 0, sizeof(*q));
    q->subject = o->subject;
    q->target = o->target;
    q->kind = o->effect_kind;
    q->mode = o->mode;
    q->binding_gen = o->binding_gen;
    q->task_gen = o->task_gen;
    q->policy_version = o->policy_version;
    q->facts.ptr = enc.buf;
    q->facts.len = enc.len;
    q->facts_codec = LVMPS_AUTH_FACTS_CODEC_OP_V1;
    q->flags = o->query_flags;
    (void)e;
}

static inline lv_err m4au_target_cb(void *ctx, const lv_ticket *ticket,
                                    const lv_gate_request *request,
                                    lv_finish_report *report) {
    m4au_target_obs *obs = (m4au_target_obs *)ctx;
    (void)ticket;
    (void)request;
    if (obs == NULL || report == NULL) {
        return LV_E_INTERNAL;
    }
    obs->calls++;
    report->outcome = (uint32_t)LV_FINISH_PERFORMED;
    report->target_status = LV_OK;
    obs->effects++;
    return LV_OK;
}

static inline uint32_t m4au_fault_count(m4au_env *e) {
    uint32_t n = 0u;
    if (lvmps_fault_count(e->faults, &n) != LV_OK) {
        return 0u;
    }
    return n;
}

/* Set gate versions for actor and run one restricted admission through the
 * real gate. Returns the gate status; obs/report filled. */
static inline lv_err m4au_gate_admit(m4au_env *e, lv_cell_id actor,
                                     lv_handle target, uint32_t target_type,
                                     uint32_t effect_kind, uint64_t units,
                                     uint64_t binding_gen, uint64_t task_gen,
                                     uint64_t auth_version, m4au_target_obs *obs,
                                     lv_finish_report *report, lv_diag *diag) {
    lv_gate_versions gv;
    lv_gate_request req;
    lv_mono_time now;
    lv_err err;

    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = 1u;
    gv.service_gen = 1u;
    gv.binding_gen = binding_gen;
    gv.task_gen = task_gen;
    gv.type_version = 1u;
    gv.auth_version = auth_version;
    gv.constraint_version = 1u;
    lvmps_diag_clear(diag);
    err = lvmps_gate_set_versions(e->gate, &actor, &gv, diag);
    if (err != LV_OK) {
        return err;
    }
    memset(&req, 0, sizeof(req));
    err = lvmps_gate_op_id(e->gate, &req.op);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_clock_mono(&now);
    if (err != LV_OK) {
        return err;
    }
    req.actor = actor;
    req.target = target;
    req.target_type = target_type;
    req.mode = (uint32_t)LV_MODE_RESTRICTED;
    req.effect_kind = effect_kind;
    req.reserved_units = units;
    req.deadline.ns = now.ns + UINT64_C(60000000000);
    req.deadline.boot_generation = now.boot_generation;
    req.versions = gv;
    memset(obs, 0, sizeof(*obs));
    memset(report, 0, sizeof(*report));
    return lvmps_gate_invoke(e->gate, &req, m4au_target_cb, obs, report, diag);
}

#endif /* M4_AUTH_TEST_UTIL_H */

/* M4.B modes test utility (implementation-side tests; real library + real ABI).
 *
 * Builds a real host (arena, handle table, CellCore, fault log, gate) and a
 * mode service instance. Two start modes:
 *   - m4mu_start_direct(): calls lvmps_mode_service_create() from the internal
 *     host API with test-provided auth host callbacks (deterministic fake
 *     domain auth plugin for DOMAIN_AUTH_PLUGIN paths);
 *   - m4mu_start_wrapper(): loads the real kplug_kernel_auth.so through the
 *     kernel plugin loader and resolves lvmps_mode_ops_v1 (public wrapper
 *     export). Gate admission is not exercised there because the wrapper also
 *     registers the full auth hook.
 * No private mode implementation headers are included (only the internal host
 * creation API and public contracts).
 */
#ifndef M4_MODES_TEST_UTIL_H
#define M4_MODES_TEST_UTIL_H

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

#include "internal/modes/modes_internal.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef LVMPS_V111_KPLUG_DIR
#define LVMPS_V111_KPLUG_DIR "build/linux/v111/kplug"
#endif

#define M4MU_REALM UINT64_C(0x4D345245)
#define M4MU_DOMAIN UINT64_C(0x4D34444F)
#define M4MU_ARENA_BYTES (8u * 1024u * 1024u)
#define M4MU_MAX_HOOKS 8u
#define M4MU_MAX_TICKETS 4096u
#define M4MU_PLUGIN_ID "kplug.kernel_auth"
#define M4MU_PLUGIN_VERSION 1u
#define M4MU_MODE_SYMBOL "lvmps_mode_ops_v1"

typedef struct m4mu_result {
    int passed;
    int failed;
} m4mu_result;

typedef struct m4mu_target_obs {
    int calls;
    int effects;
} m4mu_target_obs;

typedef struct m4mu_env {
    void *arena_mem;
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_mechanism_table mech;
    lv_plugin_loader *loader;
    lv_plugin_load_record rec;
    void *mode_state;
    lv_mode_service_ops *ops;
    lv_diag diag;
    int started;
    int via_wrapper;

    /* Fake auth host (direct mode). */
    lv_binding_record binding;
    int binding_set;
    int resolve_err_set;
    lv_err resolve_err;
    uint64_t resolve_calls;
    uint64_t decide_calls;
    lv_err decide_ret;
    lv_tri decide_verdict;
    lv_err decide_status;
    uint64_t decide_policy;
    lv_auth_mode_grant_facts last_facts;
    uint64_t relation_bits;
    uint64_t relation_calls;
} m4mu_env;

static inline int m4mu_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static inline void m4mu_check(m4mu_result *r, const char *name, int cond,
                              const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m4mu_check(m4mu_result *r, const char *name, int cond,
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

static inline int m4mu_finish(const m4mu_result *r, const char *probe) {
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline const char *m4mu_plugin_dir(void) {
    const char *d = getenv("LVMPS_V111_KPLUG_DIR");
    if (d != NULL && d[0] != '\0') {
        return d;
    }
    return LVMPS_V111_KPLUG_DIR;
}

static inline void m4mu_sleep_ns(uint64_t ns) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ns / UINT64_C(1000000000));
    ts.tv_nsec = (long)(ns % UINT64_C(1000000000));
    (void)nanosleep(&ts, NULL);
}

/* ------------------------------------------------------- fake auth host */

static inline lv_err m4mu_host_resolve(void *ctx, uint64_t realm,
                                       uint64_t domain, lv_binding_record *out,
                                       lv_diag *diag) {
    m4mu_env *e = (m4mu_env *)ctx;
    e->resolve_calls++;
    memset(out, 0, sizeof(*out));
    if (!e->binding_set || e->binding.key.realm != realm ||
        e->binding.key.domain != domain || e->resolve_err_set != 0) {
        if (e->resolve_err_set != 0) {
            if (diag != NULL) {
                lvmps_diag_clear(diag);
                diag->status = e->resolve_err;
                diag->reason = e->resolve_err == LV_E_LEASE_EXPIRED
                                   ? LV_REASON_LEASE_EXPIRED
                                   : (e->resolve_err == LV_E_OUT_OF_SCOPE
                                          ? LV_REASON_OUT_OF_SCOPE
                                          : (e->resolve_err == LV_E_TYPE_MISMATCH
                                                 ? LV_REASON_TYPE_MISMATCH
                                                 : LV_REASON_NOT_READY));
                diag->component = "m4mu.host";
                diag->detail = "binding.corrupt";
            }
            return e->resolve_err;
        }
        if (diag != NULL) {
            lvmps_diag_clear(diag);
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_NOT_READY;
            diag->component = "m4mu.host";
            diag->detail = LVMPS_BINDING_DETAIL_ABSENT;
        }
        return LV_E_NOT_READY;
    }
    *out = e->binding;
    return LV_OK;
}

static inline lv_err m4mu_host_authorize(void *ctx,
                                         const lv_binding_record *binding,
                                         const lv_binding_record *grant_request,
                                         const lv_auth_mode_grant_facts *facts,
                                         lv_auth_result *out, lv_diag *diag) {
    m4mu_env *e = (m4mu_env *)ctx;
    (void)binding;
    (void)grant_request;
    e->decide_calls++;
    e->last_facts = *facts;
    memset(out, 0, sizeof(*out));
    out->verdict = e->decide_verdict;
    out->status = e->decide_status;
    out->policy_version = e->decide_policy;
    out->reason = e->decide_verdict == LV_TRI_LEGAL ? LV_REASON_NONE
                                                    : LV_REASON_AUTH_DENIED;
    (void)diag;
    return e->decide_ret;
}

static inline lv_err m4mu_host_relation(void *ctx,
                                        const lv_binding_record *grant_request,
                                        uint64_t *out_relation,
                                        lv_diag *diag) {
    m4mu_env *e = (m4mu_env *)ctx;
    (void)grant_request;
    (void)diag;
    e->relation_calls++;
    *out_relation = e->relation_bits;
    return LV_OK;
}

static inline lv_err m4mu_start_direct(m4mu_env *e, uint32_t required_hooks) {
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_kernel_plugin_env env;
    lvmps_modes_auth_host host;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->decide_ret = LV_OK;
    e->decide_verdict = LV_TRI_LEGAL;
    e->decide_status = LV_OK;
    e->decide_policy = 0u;
    lvmps_diag_clear(&e->diag);
    e->arena_mem = aligned_alloc(64u, M4MU_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M4MU_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M4MU_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 4096u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M4MU_REALM;
    ccfg.max_cells = 128u;
    ccfg.flags = 0u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 256u;
    fcfg.reserved = 8u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = M4MU_DOMAIN;
    gcfg.max_hooks = M4MU_MAX_HOOKS;
    gcfg.max_tickets = M4MU_MAX_TICKETS;
    gcfg.required_hook_kinds = required_hooks;
    gcfg.flags = 0u;
    err = lvmps_gate_create(&gcfg, &e->gate);
    if (err != LV_OK) {
        return err;
    }
    memset(&e->mech, 0, sizeof(e->mech));
    e->mech.api_version = LVMPS_MECHANISM_API_VERSION;
    e->mech.struct_size = (uint32_t)sizeof(e->mech);
    memset(&env, 0, sizeof(env));
    env.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    env.struct_size = (uint32_t)sizeof(env);
    env.arena = e->arena;
    env.handles = e->handles;
    env.cells = e->cells;
    env.gate = e->gate;
    env.faults = e->faults;
    env.mechanisms = &e->mech;
    env.plugin_id = M4MU_PLUGIN_ID;
    env.plugin_id_hash = lvmps_fnv1a64(M4MU_PLUGIN_ID, strlen(M4MU_PLUGIN_ID));
    env.plugin_version = M4MU_PLUGIN_VERSION;
    memset(&host, 0, sizeof(host));
    host.struct_size = (uint32_t)sizeof(host);
    host.ctx = e;
    host.resolve_auth_binding = m4mu_host_resolve;
    host.authorize_mode_grant = m4mu_host_authorize;
    host.subject_relation = m4mu_host_relation;
    lvmps_diag_clear(&e->diag);
    err = lvmps_mode_service_create(&env, &host, &e->mode_state, &e->ops);
    if (err != LV_OK) {
        return err;
    }
    e->started = 1;
    return LV_OK;
}

static inline lv_err m4mu_start_wrapper(m4mu_env *e, uint32_t required_hooks) {
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_plugin_loader_config lcfg;
    lv_plugin_load_spec spec;
    char path[512];
    void *sym = NULL;
    const lv_mode_service_ops *(*entry)(void) = NULL;
    lv_err err;

    memset(e, 0, sizeof(*e));
    lvmps_diag_clear(&e->diag);
    e->arena_mem = aligned_alloc(64u, M4MU_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    err = lvmps_arena_create(e->arena_mem, M4MU_ARENA_BYTES, &e->arena);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = M4MU_DOMAIN;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 1u;
    hcfg.capacity = 4096u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M4MU_REALM;
    ccfg.max_cells = 128u;
    ccfg.flags = 0u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = 256u;
    fcfg.reserved = 8u;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = M4MU_DOMAIN;
    gcfg.max_hooks = M4MU_MAX_HOOKS;
    gcfg.max_tickets = M4MU_MAX_TICKETS;
    gcfg.required_hook_kinds = required_hooks;
    gcfg.flags = 0u;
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
    lcfg.issuance_domain = M4MU_DOMAIN;
    lcfg.max_plugins = 8u;
    err = lvmps_plugin_loader_create(&lcfg, &e->loader);
    if (err != LV_OK) {
        return err;
    }
    (void)snprintf(path, sizeof(path), "%s/kplug_kernel_auth.so",
                   m4mu_plugin_dir());
    memset(&spec, 0, sizeof(spec));
    spec.expected_id = M4MU_PLUGIN_ID;
    spec.expected_id_hash =
        lvmps_fnv1a64(M4MU_PLUGIN_ID, strlen(M4MU_PLUGIN_ID));
    spec.expected_version = M4MU_PLUGIN_VERSION;
    spec.role = (uint32_t)LV_PLUGIN_ROLE_KERNEL;
    spec.cell_max_inflight = 4u;
    spec.cell_quota_units = 64u;
    memset(&e->rec, 0, sizeof(e->rec));
    lvmps_diag_clear(&e->diag);
    err = lvmps_plugin_loader_load(e->loader, path, &spec, &e->rec, &e->diag);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_plugin_loader_resolve(e->loader, e->rec.load_id,
                                      M4MU_MODE_SYMBOL, &sym);
    if (err != LV_OK || sym == NULL) {
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    _Static_assert(sizeof(entry) == sizeof(sym),
                   "function pointer and void pointer sizes differ");
    memcpy(&entry, &sym, sizeof(entry));
    e->ops = (lv_mode_service_ops *)entry();
    if (e->ops == NULL) {
        return LV_E_INTERNAL;
    }
    e->via_wrapper = 1;
    e->started = 1;
    return LV_OK;
}

static inline lv_err m4mu_stop(m4mu_env *e) {
    lv_err err = LV_OK;
    lv_diag d;
    if (!e->started) {
        return LV_OK;
    }
    if (e->via_wrapper) {
        lvmps_diag_clear(&d);
        err = lvmps_plugin_loader_unload(e->loader, e->rec.load_id, &d);
        e->rec.load_id = 0u;
    } else if (e->mode_state != NULL) {
        err = lvmps_mode_service_destroy(e->mode_state);
        e->mode_state = NULL;
    }
    e->started = 0;
    free(e->arena_mem);
    e->arena_mem = NULL;
    return err;
}

/* -------------------------------------------------------------- helpers */

static inline lv_err m4mu_add_restricted(m4mu_env *e, lv_cell_id parent,
                                         lv_cell_id *out) {
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 8u;
    spec.quota_units = 1000u;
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

static inline lv_err m4mu_advance(lv_cell_core *cells, lv_cell_id id) {
    lv_err err = lvmps_cell_core_transition(cells, &id,
                                            (uint32_t)LV_CELL_LOADING);
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(cells, &id,
                                         (uint32_t)LV_CELL_READY);
    }
    if (err == LV_OK) {
        err = lvmps_cell_core_transition(cells, &id,
                                         (uint32_t)LV_CELL_RUNNING);
    }
    return err;
}

static inline lv_binding_key m4mu_key_domain(uint64_t realm, uint64_t domain) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    k.realm = realm;
    k.domain = domain;
    return k;
}

static inline lv_binding_key m4mu_key_cell(lv_cell_id cell, uint64_t domain) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    k.realm = cell.realm;
    k.domain = domain;
    k.cell = cell;
    return k;
}

static inline lv_binding_key m4mu_key_kernel(uint64_t realm,
                                             uint64_t component_id_hash,
                                             uint32_t component_version) {
    lv_binding_key k;
    memset(&k, 0, sizeof(k));
    k.scope = (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    k.realm = realm;
    k.component_id_hash = component_id_hash;
    k.component_version = component_version;
    return k;
}

/* Fill a MODE_GRANT service request; caller may adjust fields before calling
 * m4mu_issue(). Defaults: independent (parent_gen 0), no expiry, no proof. */
static inline void m4mu_fill_grant(lv_binding_record *req, lv_binding_key key,
                                   uint32_t authority, uint64_t grantor_id,
                                   lv_cell_id grantor_cell, uint32_t flags,
                                   uint64_t parent_gen, uint64_t expires_ns,
                                   uint64_t binding_hash, const uint8_t *proof,
                                   size_t proof_len, uint32_t relation,
                                   uint32_t scope_flags) {
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->kind = (uint32_t)LV_BINDING_KIND_MODE_GRANT;
    req->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    req->flags = flags;
    req->key = key;
    req->expires_at_ns = expires_ns;
    req->u.mode.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    req->u.mode.authority = authority;
    req->u.mode.scope_flags = scope_flags;
    req->u.mode.subject_relation = relation;
    req->u.mode.grantor_id_hash = grantor_id;
    req->u.mode.grantor_cell = grantor_cell;
    req->u.mode.authority_binding_hash = binding_hash;
    req->u.mode.parent_grant_generation = parent_gen;
    req->u.mode.conditions.ptr = NULL;
    req->u.mode.conditions.len = 0u;
    req->u.mode.conditions_codec = 0u;
    req->u.mode.authority_proof.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    req->u.mode.authority_proof.version = 1u;
    req->u.mode.authority_proof.data = proof;
    req->u.mode.authority_proof.len = proof_len;
}

static inline lv_err m4mu_issue(m4mu_env *e, const lv_binding_record *req,
                                lv_binding_record *out) {
    lvmps_diag_clear(&e->diag);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    return e->ops->grant_issue(e->ops->ctx, req, out, &e->diag);
}

static inline lv_err m4mu_add_unrestricted(m4mu_env *e, lv_cell_id parent,
                                           const lv_binding_key *key,
                                           uint64_t generation,
                                           lv_cell_id *out) {
    lv_cell_spec spec;
    lv_cell_id id;
    lv_err err;
    memset(&spec, 0, sizeof(spec));
    spec.parent = parent;
    spec.mode = (uint32_t)LV_MODE_UNRESTRICTED;
    spec.max_inflight = 8u;
    spec.quota_units = 1000u;
    lvmps_diag_clear(&e->diag);
    err = e->ops->cell_add(e->ops->ctx, e->cells, &spec, key, generation, &id,
                           &e->diag);
    if (err != LV_OK) {
        return err;
    }
    err = m4mu_advance(e->cells, id);
    if (err == LV_OK && out != NULL) {
        *out = id;
    }
    return err;
}

/* Build an AUTH_BINDING record for a user provider and install it as the fake
 * host's domain binding. Returns the canonical auth binding content hash. */
static inline lv_err m4mu_install_plugin_binding(m4mu_env *e, uint64_t domain,
                                                 uint32_t caps,
                                                 uint32_t auth_kind,
                                                 uint64_t provider_id_hash,
                                                 uint64_t *out_hash) {
    lv_binding_record rec;
    lv_binding_validation val;
    lv_diag d;
    lv_err err;
    memset(&rec, 0, sizeof(rec));
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    lvmps_diag_clear(&d);
    rec.struct_size = (uint32_t)sizeof(rec);
    rec.kind = (uint32_t)LV_BINDING_KIND_AUTH_BINDING;
    rec.record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    rec.key = m4mu_key_domain(M4MU_REALM, domain);
    rec.record_generation = 1u;
    rec.issued_at_ns = 1u;
    rec.boot_generation = lvmps_boot_generation();
    rec.u.auth.auth_kind = auth_kind;
    rec.u.auth.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    rec.u.auth.provider_path_class = (uint32_t)LV_AUTH_FAST;
    rec.u.auth.provider_api_version = LVMPS_AUTH_API_VERSION;
    rec.u.auth.provider_version = 1u;
    rec.u.auth.provider_caps = caps;
    rec.u.auth.provider_id_hash =
        provider_id_hash != 0u ? provider_id_hash
                               : UINT64_C(0xA1A2A3A4A5A6A7A8);
    rec.u.auth.issuer_id_hash = UINT64_C(0xB1B2B3B4B5B6B7B8);
    rec.content_hash = 0u;
    err = lvmps_binding_validate(&rec, NULL, &val, &d);
    if (err != LV_OK) {
        return err;
    }
    rec.content_hash = val.content_hash;
    e->binding = rec;
    e->binding_set = 1;
    if (out_hash != NULL) {
        *out_hash = val.content_hash;
    }
    return LV_OK;
}

static inline lv_err m4mu_issue_plugin_grant(m4mu_env *e, uint64_t domain,
                                             uint32_t flags,
                                             uint64_t expires_ns,
                                             uint64_t parent_gen,
                                             lv_binding_record *out) {
    static const uint8_t proof[8] = {'o', 'w', 'n', 'e', 'r', 'b', 'a', 's'};
    lv_binding_record req;
    m4mu_fill_grant(&req, m4mu_key_domain(M4MU_REALM, domain),
                    (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN,
                    e->binding.u.auth.provider_id_hash,
                    (lv_cell_id){0u, 0u, 0u}, flags, parent_gen, expires_ns,
                    e->binding.content_hash, proof, sizeof(proof), 0u, 0u);
    return m4mu_issue(e, &req, out);
}

static inline lv_err m4mu_issue_handle(m4mu_env *e, lv_cell_id owner,
                                       uint32_t type, uint32_t mode,
                                       lv_handle *out) {
    lv_handle_spec spec;
    memset(&spec, 0, sizeof(spec));
    spec.owner = owner;
    spec.type = type;
    spec.mode = mode;
    return lvmps_handle_issue(e->handles, &spec, out);
}

static inline lv_err m4mu_set_versions(m4mu_env *e, lv_cell_id cell) {
    lv_gate_versions gv;
    lv_diag d;
    memset(&gv, 0, sizeof(gv));
    gv.view_epoch = 1u;
    gv.service_gen = 1u;
    gv.binding_gen = 1u;
    gv.task_gen = 1u;
    gv.type_version = 1u;
    gv.auth_version = 1u;
    gv.constraint_version = 1u;
    gv.disposal_version = 0u;
    lvmps_diag_clear(&d);
    return lvmps_gate_set_versions(e->gate, &cell, &gv, &d);
}

static inline void m4mu_fill_request(m4mu_env *e, lv_cell_id actor,
                                     lv_handle target, uint32_t mode,
                                     lv_gate_request *out) {
    lv_mono_time now;
    memset(out, 0, sizeof(*out));
    (void)lvmps_gate_op_id(e->gate, &out->op);
    (void)lvmps_clock_mono(&now);
    out->actor = actor;
    out->target = target;
    out->mode = mode;
    out->effect_kind = (uint32_t)LV_EFFECT_NONE;
    out->reserved_units = 0u;
    out->deadline.ns = now.ns + UINT64_C(60000000000);
    out->deadline.boot_generation = now.boot_generation;
    out->versions.view_epoch = 1u;
    out->versions.service_gen = 1u;
    out->versions.binding_gen = 1u;
    out->versions.task_gen = 1u;
    out->versions.type_version = 1u;
    out->versions.auth_version = 1u;
    out->versions.constraint_version = 1u;
    out->versions.disposal_version = 0u;
}

static inline lv_err m4mu_target_cb(void *ctx, const lv_ticket *ticket,
                                    const lv_gate_request *request,
                                    lv_finish_report *report) {
    m4mu_target_obs *obs = (m4mu_target_obs *)ctx;
    (void)ticket;
    (void)request;
    obs->calls++;
    report->outcome = (uint32_t)LV_FINISH_PERFORMED;
    report->target_status = LV_OK;
    obs->effects++;
    return LV_OK;
}

static inline lv_err m4mu_invoke(m4mu_env *e, const lv_gate_request *req,
                                 m4mu_target_obs *obs, lv_diag *diag) {
    lv_finish_report report;
    memset(obs, 0, sizeof(*obs));
    memset(&report, 0, sizeof(report));
    lvmps_diag_clear(diag);
    return lvmps_gate_invoke(e->gate, req, m4mu_target_cb, obs, &report, diag);
}

static inline uint32_t m4mu_fault_count(m4mu_env *e) {
    uint32_t n = 0u;
    if (lvmps_fault_count(e->faults, &n) != LV_OK) {
        return 0u;
    }
    return n;
}

static inline lv_err m4mu_grant_check(m4mu_env *e, const lv_binding_key *key,
                                      const lv_mono_time *now,
                                      lv_mode_check_result *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&e->diag);
    return e->ops->grant_check(e->ops->ctx, key, now, out, &e->diag);
}

static inline lv_err m4mu_cell_mode(m4mu_env *e, lv_cell_id cell,
                                    lv_mode_check_result *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&e->diag);
    return e->ops->cell_mode(e->ops->ctx, &cell, out, &e->diag);
}

static inline lv_err m4mu_revoke(m4mu_env *e, const lv_binding_key *key,
                                 uint64_t expected_gen,
                                 lv_binding_revoke_spec *spec) {
    lvmps_diag_clear(&e->diag);
    return e->ops->grant_revoke(e->ops->ctx, key, expected_gen, spec, &e->diag);
}

static inline void m4mu_fill_revoke(lv_binding_revoke_spec *spec,
                                    uint64_t revoker_id, lv_cell_id revoker_cell,
                                    uint32_t authority) {
    memset(spec, 0, sizeof(*spec));
    spec->struct_size = (uint32_t)sizeof(*spec);
    spec->revoker_id_hash = revoker_id;
    spec->revoker_cell = revoker_cell;
    spec->authority = authority;
}

#endif /* M4_MODES_TEST_UTIL_H */

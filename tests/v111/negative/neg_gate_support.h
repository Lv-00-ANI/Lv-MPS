/* Silent setup helpers for gate negative tests (LVMPS-NEG protocol).
 *
 * Negative tests must print exactly one LVMPS-NEG-RESULT line on stdout, so
 * these helpers never print; NEG_CHECK only records failures and neg_finish
 * emits the protocol line only when every check passed.
 */
#ifndef LVMPS_NEG_GATE_SUPPORT_H
#define LVMPS_NEG_GATE_SUPPORT_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>

#include <stdio.h>
#include <string.h>
#include <time.h>

static int g_neg_fail = 0;

#define NEG_CHECK(cond)                                                       \
    do {                                                                      \
        if (!(cond)) {                                                        \
            g_neg_fail += 1;                                                  \
        }                                                                     \
    } while (0)

#define NEG_ERR(actual, expected)                                             \
    do {                                                                      \
        if ((actual) != (expected)) {                                         \
            g_neg_fail += 1;                                                  \
        }                                                                     \
    } while (0)

#define NEG_POOL_BYTES (4u * 1024u * 1024u)
static _Alignas(64) uint8_t g_neg_pool[NEG_POOL_BYTES];
static size_t g_neg_pool_off = 0u;

static inline lv_arena *neg_arena_new(size_t bytes) {
    size_t off = (g_neg_pool_off + 63u) & ~(size_t)63u;
    lv_arena *a = NULL;
    if (off >= (size_t)NEG_POOL_BYTES || bytes > (size_t)NEG_POOL_BYTES - off) {
        return NULL;
    }
    g_neg_pool_off = off + bytes;
    if (lvmps_arena_create(g_neg_pool + off, bytes, &a) != LV_OK) {
        return NULL;
    }
    return a;
}

typedef struct neg_env {
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_cell_id root;
    lv_cell_id child;
    lv_handle target;
    lv_gate_versions versions;
} neg_env;

typedef struct neg_opts {
    uint32_t fault_cap;
    uint32_t fault_reserved;
    uint32_t required_hook_kinds;
    uint32_t gate_flags;
    uint32_t child_quota;
    uint32_t child_max_inflight;
    uint32_t max_tickets;
    uint32_t max_hooks;
} neg_opts;

static inline neg_opts neg_opts_default(void) {
    neg_opts o;
    memset(&o, 0, sizeof(o));
    o.fault_cap = 8u;
    o.fault_reserved = 0u;
    o.required_hook_kinds = 0u;
    o.gate_flags = 0u;
    o.child_quota = 8u;
    o.child_max_inflight = 4u;
    o.max_tickets = 8u;
    o.max_hooks = 4u;
    return o;
}

static inline int neg_to_running(lv_cell_core *cells, const lv_cell_id *id) {
    if (lvmps_cell_core_transition(cells, id, LV_CELL_LOADING) != LV_OK) {
        return -1;
    }
    if (lvmps_cell_core_transition(cells, id, LV_CELL_READY) != LV_OK) {
        return -1;
    }
    return lvmps_cell_core_transition(cells, id, LV_CELL_RUNNING) == LV_OK ? 0
                                                                          : -1;
}

static inline int neg_env_init(neg_env *e, const neg_opts *o) {
    lv_handle_config hcfg;
    lv_cell_core_config ccfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_handle_spec hs;
    lv_cell_spec spec;

    memset(e, 0, sizeof(*e));
    e->arena = neg_arena_new(512u * 1024u);
    if (e->arena == NULL) {
        return -1;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 5u;
    hcfg.boot_generation = lvmps_boot_generation();
    hcfg.pool_epoch = 2u;
    hcfg.capacity = 32u;
    if (lvmps_handle_table_create(e->arena, &hcfg, &e->handles) != LV_OK) {
        return -1;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = 9u;
    ccfg.max_cells = 8u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        return -1;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = o->fault_cap;
    fcfg.reserved = o->fault_reserved;
    if (lvmps_fault_log_create(e->arena, &fcfg, &e->faults) != LV_OK) {
        return -1;
    }
    memset(&spec, 0, sizeof(spec));
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    spec.quota_units = 8u;
    if (lvmps_cell_core_add(e->cells, &spec, &e->root) != LV_OK) {
        return -1;
    }
    if (neg_to_running(e->cells, &e->root) != 0) {
        return -1;
    }
    memset(&spec, 0, sizeof(spec));
    spec.parent = e->root;
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = o->child_max_inflight;
    spec.quota_units = o->child_quota;
    if (lvmps_cell_core_add(e->cells, &spec, &e->child) != LV_OK) {
        return -1;
    }
    if (neg_to_running(e->cells, &e->child) != 0) {
        return -1;
    }
    memset(&hs, 0, sizeof(hs));
    hs.owner = e->child;
    hs.type = 0x22u;
    hs.mode = LV_MODE_RESTRICTED;
    if (lvmps_handle_issue(e->handles, &hs, &e->target) != LV_OK) {
        return -1;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = 5u;
    gcfg.max_hooks = o->max_hooks;
    gcfg.max_tickets = o->max_tickets;
    gcfg.required_hook_kinds = o->required_hook_kinds;
    gcfg.flags = o->gate_flags;
    if (lvmps_gate_create(&gcfg, &e->gate) != LV_OK) {
        return -1;
    }
    memset(&e->versions, 0, sizeof(e->versions));
    e->versions.view_epoch = 1u;
    e->versions.service_gen = 2u;
    e->versions.binding_gen = 3u;
    e->versions.task_gen = 4u;
    e->versions.type_version = 5u;
    e->versions.auth_version = 6u;
    e->versions.constraint_version = 7u;
    e->versions.disposal_version = 8u;
    if (lvmps_gate_set_versions(e->gate, &e->root, &e->versions, NULL) !=
        LV_OK) {
        return -1;
    }
    if (lvmps_gate_set_versions(e->gate, &e->child, &e->versions, NULL) !=
        LV_OK) {
        return -1;
    }
    return 0;
}

static inline int neg_req(neg_env *e, lv_gate_request *req) {
    memset(req, 0, sizeof(*req));
    if (lvmps_gate_op_id(e->gate, &req->op) != LV_OK) {
        return -1;
    }
    req->actor = e->child;
    req->target = e->target;
    req->mode = LV_MODE_RESTRICTED;
    req->effect_kind = LV_EFFECT_NONE;
    req->reserved_units = 1u;
    req->versions = e->versions;
    if (lvmps_clock_mono(&req->deadline) != LV_OK) {
        return -1;
    }
    req->deadline.ns += 60000000000ULL;
    return 0;
}

typedef struct neg_probe {
    int calls;
    lv_tri verdict;
    lv_reason reason;
} neg_probe;

static inline lv_err neg_probe_eval(void *ctx, const lv_gate_request *req,
                                    lv_hook_decision *out) {
    neg_probe *p = (neg_probe *)ctx;
    (void)req;
    p->calls += 1;
    out->verdict = p->verdict;
    out->status = LV_OK;
    out->reason = p->reason;
    return LV_OK;
}

static inline lv_gate_hook neg_make_hook(uint32_t kind, uint32_t path_class,
                                         const char *id, void *ctx) {
    lv_gate_hook h;
    memset(&h, 0, sizeof(h));
    h.api_version = LVMPS_GATE_HOOK_API_VERSION;
    h.kind = kind;
    h.path_class = path_class;
    h.id = id;
    h.id_hash = lvmps_fnv1a64(id, strlen(id));
    h.version = 1u;
    h.ctx = ctx;
    h.evaluate = neg_probe_eval;
    return h;
}

static inline lv_err neg_target_count(void *ctx, const lv_ticket *t,
                                      const lv_gate_request *req,
                                      lv_finish_report *rep) {
    int *calls = (int *)ctx;
    (void)t;
    (void)req;
    *calls += 1;
    rep->outcome = LV_FINISH_PERFORMED;
    rep->target_status = LV_OK;
    return LV_OK;
}

static inline int neg_finish(const char *exit_s, const char *reason_s,
                             int code) {
    if (g_neg_fail == 0) {
        printf("LVMPS-NEG-RESULT exit=%s reason=%s side_effect=0\n", exit_s,
               reason_s);
        return code;
    }
    printf("NEG_CHECK_FAILED failures=%d\n", g_neg_fail);
    return 2;
}

#endif /* LVMPS_NEG_GATE_SUPPORT_H */

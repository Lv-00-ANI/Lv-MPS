/* Shared helpers for lv-MPS v1.11 gate unit tests.
 *
 * Test-only header (not installed, not part of the public ABI). Uses only
 * public headers from include/lvmps. Repetition of fixed values keeps each
 * test explicit; no production logic lives here.
 */
#ifndef LVMPS_GATE_TEST_COMMON_H
#define LVMPS_GATE_TEST_COMMON_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int g_checks = 0;
static int g_fails = 0;

#define T_CHECK(cond, ...)                                                    \
    do {                                                                      \
        if (cond) {                                                           \
            g_checks += 1;                                                    \
        } else {                                                              \
            g_fails += 1;                                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
        }                                                                     \
    } while (0)

#define T_ERR(actual, expected, ...)                                         \
    do {                                                                      \
        lv_err t_a = (actual);                                                \
        lv_err t_e = (expected);                                              \
        if (t_a == t_e) {                                                     \
            g_checks += 1;                                                    \
        } else {                                                              \
            g_fails += 1;                                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                       \
            printf(__VA_ARGS__);                                              \
            printf(": got %s (%u) want %s (%u)\n", lvmps_err_name(t_a),      \
                   (unsigned)t_a, lvmps_err_name(t_e), (unsigned)t_e);        \
        }                                                                     \
    } while (0)

static inline int test_summary(const char *name) {
    if (g_fails == 0) {
        printf("PASS %s: %d checks\n", name, g_checks);
        return 0;
    }
    printf("FAIL %s: %d checks, %d failures\n", name, g_checks, g_fails);
    return 1;
}

/* Bump-allocated pool: every test env gets its own arena slice, 64B aligned. */
#define TEST_POOL_BYTES (64u * 1024u * 1024u)
static _Alignas(64) uint8_t g_test_pool[TEST_POOL_BYTES];
static size_t g_test_pool_off = 0u;

static inline lv_arena *test_arena_new(size_t bytes) {
    size_t off = (g_test_pool_off + 63u) & ~(size_t)63u;
    lv_arena *a = NULL;
    if (off >= (size_t)TEST_POOL_BYTES || bytes > (size_t)TEST_POOL_BYTES - off) {
        return NULL;
    }
    g_test_pool_off = off + bytes;
    if (lvmps_arena_create(g_test_pool + off, bytes, &a) != LV_OK) {
        return NULL;
    }
    return a;
}

static inline lv_mono_time test_time_in_ms(uint64_t ms) {
    lv_mono_time t;
    memset(&t, 0, sizeof(t));
    (void)lvmps_clock_mono(&t);
    t.ns += ms * 1000000ULL;
    return t;
}

static inline void test_sleep_ms(uint32_t ms) {
    struct timespec ts;
    ts.tv_sec = (time_t)(ms / 1000u);
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    (void)nanosleep(&ts, NULL);
}

typedef struct test_env_opts {
    uint32_t root_quota;
    uint32_t child_quota;
    uint32_t root_max_inflight;
    uint32_t child_max_inflight;
    uint32_t fault_cap;
    uint32_t fault_reserved;
    uint32_t max_hooks;
    uint32_t max_tickets;
    uint32_t required_hook_kinds;
    uint32_t gate_flags;
} test_env_opts;

static inline test_env_opts test_env_default_opts(void) {
    test_env_opts o;
    memset(&o, 0, sizeof(o));
    o.root_quota = 8u;
    o.child_quota = 8u;
    o.root_max_inflight = 4u;
    o.child_max_inflight = 4u;
    o.fault_cap = 16u;
    o.fault_reserved = 0u;
    o.max_hooks = 8u;
    o.max_tickets = 16u;
    o.required_hook_kinds = 0u;
    o.gate_flags = 0u;
    return o;
}

typedef struct test_env {
    lv_arena *arena;
    lv_handle_table *handles;
    lv_cell_core *cells;
    lv_fault_log *faults;
    lv_gate *gate;
    lv_cell_id root;
    lv_cell_id child;
    lv_handle target;
    lv_gate_versions versions;
    uint64_t boot_gen;
} test_env;

static inline void test_versions_default(lv_gate_versions *v) {
    memset(v, 0, sizeof(*v));
    v->view_epoch = 1u;
    v->service_gen = 2u;
    v->binding_gen = 3u;
    v->task_gen = 4u;
    v->type_version = 5u;
    v->auth_version = 6u;
    v->constraint_version = 7u;
    v->disposal_version = 8u;
}

static inline lv_err test_cell_to_running(lv_cell_core *cells,
                                          const lv_cell_id *id) {
    lv_err err;
    err = lvmps_cell_core_transition(cells, id, LV_CELL_LOADING);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_cell_core_transition(cells, id, LV_CELL_READY);
    if (err != LV_OK) {
        return err;
    }
    return lvmps_cell_core_transition(cells, id, LV_CELL_RUNNING);
}

/* Build a standard environment: restricted root -> restricted child, both
 * RUNNING, one restricted target handle owned by the child, a gate with the
 * default version tuple installed for root and child. */
static inline lv_err test_env_init(test_env *e, const test_env_opts *o) {
    lv_cell_core_config ccfg;
    lv_handle_config hcfg;
    lv_fault_log_config fcfg;
    lv_gate_config gcfg;
    lv_cell_spec spec;
    lv_handle_spec hspec;
    lv_err err;

    memset(e, 0, sizeof(*e));
    e->boot_gen = lvmps_boot_generation();
    e->arena = test_arena_new(1024u * 1024u);
    if (e->arena == NULL) {
        return LV_E_ARENA_FULL;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.issuance_domain = 11u;
    hcfg.boot_generation = e->boot_gen;
    hcfg.pool_epoch = 3u;
    hcfg.capacity = 64u;
    hcfg.reserved = 0u;
    err = lvmps_handle_table_create(e->arena, &hcfg, &e->handles);
    if (err != LV_OK) {
        return err;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = 21u;
    ccfg.max_cells = 16u;
    ccfg.flags = 0u;
    err = lvmps_cell_core_create(&ccfg, &e->cells);
    if (err != LV_OK) {
        return err;
    }
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.capacity = o->fault_cap;
    fcfg.reserved = o->fault_reserved;
    err = lvmps_fault_log_create(e->arena, &fcfg, &e->faults);
    if (err != LV_OK) {
        return err;
    }
    memset(&spec, 0, sizeof(spec));
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = o->root_max_inflight;
    spec.quota_units = o->root_quota;
    spec.image_ref = 0x1001u;
    err = lvmps_cell_core_add(e->cells, &spec, &e->root);
    if (err != LV_OK) {
        return err;
    }
    err = test_cell_to_running(e->cells, &e->root);
    if (err != LV_OK) {
        return err;
    }
    memset(&spec, 0, sizeof(spec));
    spec.parent = e->root;
    spec.mode = LV_MODE_RESTRICTED;
    spec.max_inflight = o->child_max_inflight;
    spec.quota_units = o->child_quota;
    spec.image_ref = 0x1002u;
    err = lvmps_cell_core_add(e->cells, &spec, &e->child);
    if (err != LV_OK) {
        return err;
    }
    err = test_cell_to_running(e->cells, &e->child);
    if (err != LV_OK) {
        return err;
    }
    memset(&hspec, 0, sizeof(hspec));
    hspec.owner = e->child;
    hspec.type = 0x22u;
    hspec.mode = LV_MODE_RESTRICTED;
    err = lvmps_handle_issue(e->handles, &hspec, &e->target);
    if (err != LV_OK) {
        return err;
    }
    memset(&gcfg, 0, sizeof(gcfg));
    gcfg.arena = e->arena;
    gcfg.handles = e->handles;
    gcfg.cells = e->cells;
    gcfg.faults = e->faults;
    gcfg.issuance_domain = 11u;
    gcfg.max_hooks = o->max_hooks;
    gcfg.max_tickets = o->max_tickets;
    gcfg.required_hook_kinds = o->required_hook_kinds;
    gcfg.flags = o->gate_flags;
    err = lvmps_gate_create(&gcfg, &e->gate);
    if (err != LV_OK) {
        return err;
    }
    test_versions_default(&e->versions);
    err = lvmps_gate_set_versions(e->gate, &e->root, &e->versions, NULL);
    if (err != LV_OK) {
        return err;
    }
    err = lvmps_gate_set_versions(e->gate, &e->child, &e->versions, NULL);
    return err;
}

/* Fill a well-formed request from actor to the env target; fresh op id. */
static inline lv_err test_env_req(test_env *e, const lv_cell_id *actor,
                                  lv_gate_request *req) {
    lv_err err;
    memset(req, 0, sizeof(*req));
    err = lvmps_gate_op_id(e->gate, &req->op);
    if (err != LV_OK) {
        return err;
    }
    req->actor = *actor;
    req->target = e->target;
    req->target_type = 0u;
    req->mode = LV_MODE_RESTRICTED;
    req->effect_kind = LV_EFFECT_NONE;
    req->reserved_units = 1u;
    req->versions = e->versions;
    req->deadline = test_time_in_ms(60000u);
    req->disposal_ref = 0u;
    req->flags = 0u;
    req->reserved = 0u;
    return LV_OK;
}

typedef struct hook_probe {
    int calls;
    lv_tri verdict;
    lv_err ret;
    lv_err dec_status;
    lv_reason reason;
} hook_probe;

static inline hook_probe hook_probe_allow(void) {
    hook_probe p;
    memset(&p, 0, sizeof(p));
    p.verdict = LV_TRI_LEGAL;
    p.ret = LV_OK;
    p.dec_status = LV_OK;
    p.reason = LV_REASON_NONE;
    return p;
}

static inline hook_probe hook_probe_problem(lv_reason reason) {
    hook_probe p;
    memset(&p, 0, sizeof(p));
    p.verdict = LV_TRI_PROBLEM;
    p.ret = LV_OK;
    p.dec_status = LV_OK;
    p.reason = reason;
    return p;
}

static inline hook_probe hook_probe_undecidable(lv_reason reason) {
    hook_probe p;
    memset(&p, 0, sizeof(p));
    p.verdict = LV_TRI_UNDECIDABLE;
    p.ret = LV_OK;
    p.dec_status = LV_OK;
    p.reason = reason;
    return p;
}

static inline lv_err test_probe_eval(void *ctx, const lv_gate_request *req,
                                     lv_hook_decision *out) {
    hook_probe *p = (hook_probe *)ctx;
    (void)req;
    p->calls += 1;
    out->verdict = p->verdict;
    out->status = p->dec_status;
    out->reason = p->reason;
    return p->ret;
}

static inline lv_gate_hook test_make_hook(uint32_t kind, uint32_t path_class,
                                          const char *id, uint32_t version,
                                          lv_err (*eval)(void *,
                                                         const lv_gate_request *,
                                                         lv_hook_decision *),
                                          void *ctx) {
    lv_gate_hook h;
    memset(&h, 0, sizeof(h));
    h.api_version = LVMPS_GATE_HOOK_API_VERSION;
    h.kind = kind;
    h.path_class = path_class;
    h.flags = 0u;
    h.id = id;
    h.id_hash = lvmps_fnv1a64(id, strlen(id));
    h.version = version;
    h.reserved = 0u;
    h.ctx = ctx;
    h.evaluate = eval;
    return h;
}

/* Register fast allow probes for the kinds selected by mask (bit0 CHECK,
 * bit1 AUTH, bit2 DISPOSAL) using probes[0..2]. */
static inline lv_err test_env_add_allow_hooks(test_env *e,
                                              uint32_t kinds_mask,
                                              hook_probe probes[3]) {
    lv_err err = LV_OK;
    if ((kinds_mask & LV_GATE_REQUIRE_CHECK) != 0u) {
        lv_gate_hook h;
        probes[0] = hook_probe_allow();
        h = test_make_hook(LV_GATE_HOOK_CHECK, LV_HOOK_PATH_FAST, "test.check",
                           1u, test_probe_eval, &probes[0]);
        err = lvmps_gate_add_hook(e->gate, &h, NULL);
        if (err != LV_OK) {
            return err;
        }
    }
    if ((kinds_mask & LV_GATE_REQUIRE_AUTH) != 0u) {
        lv_gate_hook h;
        probes[1] = hook_probe_allow();
        h = test_make_hook(LV_GATE_HOOK_AUTH, LV_HOOK_PATH_FAST, "test.auth", 1u,
                           test_probe_eval, &probes[1]);
        err = lvmps_gate_add_hook(e->gate, &h, NULL);
        if (err != LV_OK) {
            return err;
        }
    }
    if ((kinds_mask & LV_GATE_REQUIRE_DISPOSAL) != 0u) {
        lv_gate_hook h;
        probes[2] = hook_probe_allow();
        h = test_make_hook(LV_GATE_HOOK_DISPOSAL, LV_HOOK_PATH_FAST,
                           "test.disposal", 1u, test_probe_eval, &probes[2]);
        err = lvmps_gate_add_hook(e->gate, &h, NULL);
        if (err != LV_OK) {
            return err;
        }
    }
    return err;
}

#endif /* LVMPS_GATE_TEST_COMMON_H */

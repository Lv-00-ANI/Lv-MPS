/* M5.B revocation implementation-side test utilities (real library, real ABI:
 * real M6a effect service, real M5 deps service/views, real dependency
 * compensation host + fixture adapter). Not a test source (header only).
 */
#ifndef M5_REVOCATION_TEST_UTIL_H
#define M5_REVOCATION_TEST_UTIL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/deps.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/revocation.h>
#include <lvmps/kernel/views.h>

#include "internal/revocation/revocation_internal.h"
#include "internal/deps/deps_internal.h"
#include "internal/deps/deps_plugin_host.h"
#include "../fixtures/m5_deps_ext_common.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const lv_effect_ops *lvmps_effect_ops_v1(void);
extern const lv_faults_ops *lvmps_faults_ops_v1(void);
extern const lv_revocation_ops *lvmps_revocation_ops_v1(void);
extern const lv_deps_ops *lvmps_deps_ops_v1(void);

#ifndef LVMPS_V111_FIXTURE_DIR
#define LVMPS_V111_FIXTURE_DIR "build/linux/v111/tests/fixtures"
#endif

#define M5R_ARENA_BYTES (16u * 1024u * 1024u)
#define M5R_REALM UINT64_C(0x4D3552564F43) /* "M5RVOC" */
#define M5R_PROTO "proto.m5r"
#define M5R_PROTO_HASH UINT64_C(0x52525631)
#define M5R_SERVICE_KEY "svc.m5r"
#define M5R_RESP "m5-rev-responder"
#define M5R_LOAD_ID 42u

typedef struct m5r_result {
    int passed;
    int failed;
} m5r_result;

static inline void m5r_check(m5r_result *r, const char *name, int cond,
                             const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m5r_check(m5r_result *r, const char *name, int cond,
                             const char *fmt, ...)
{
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

static inline int m5r_finish(const m5r_result *r, const char *probe)
{
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline const char *m5r_detail(const lv_diag *d)
{
    return d->detail != NULL ? d->detail : "-";
}

static inline lv_cell_id m5r_cell(uint64_t inst)
{
    lv_cell_id c;
    c.realm = M5R_REALM;
    c.instance = inst;
    c.generation = 1u;
    return c;
}

static inline lv_op_id m5r_op(uint64_t seq)
{
    lv_op_id o;
    o.issuance_domain = 7u;
    o.boot_generation = 1u;
    o.sequence = seq;
    return o;
}

static inline lv_mono_time m5r_now(void)
{
    lv_mono_time t;
    t.ns = 1000000u;
    t.boot_generation = 1u;
    return t;
}

static inline lv_effect_blob m5r_blob(const uint8_t *d, size_t n, uint32_t codec)
{
    lv_effect_blob b;
    memset(&b, 0, sizeof(b));
    b.data = d;
    b.len = n;
    b.codec = codec;
    b.digest = n > 0u ? lvmps_fnv1a64(d, n) : 0u;
    return b;
}

/* ------------------------------------------------------------ fake store */

typedef struct m5r_store {
    int fail;
    int calls;
    uint64_t seq;
} m5r_store;

static inline lv_err m5r_store_append(lv_store *store,
                                      const lv_store_log_append *spec,
                                      lv_store_log_append_result *out,
                                      lv_diag *diag)
{
    m5r_store *ts = (m5r_store *)store;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->writer_id = spec->writer_id;
    if (ts->fail != 0) {
        out->outcome = (uint32_t)LV_STORE_OUTCOME_NOT_PUBLISHED;
        return LV_E_NOT_READY;
    }
    ts->calls++;
    ts->seq++;
    out->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    out->achieved_durability = spec->required_durability;
    out->persisted = 1u;
    out->sequence = ts->seq;
    out->segment_id = 1u;
    return LV_OK;
}

static const lv_store_ops g_m5r_store_ops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = m5r_store_append
};

static uint64_t g_m5r_ns = 5000u;
static inline lv_err m5r_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    out->ns = g_m5r_ns;
    g_m5r_ns += 100u;
    out->boot_generation = 1u;
    return LV_OK;
}

/* ----------------------------------------------------- effect probe ctx */

typedef struct m5r_pctx {
    uint8_t real[8];
    uint8_t iso[8];
    uint8_t fp[4];
    uint8_t snap[8];
    uint8_t obs[8];
    int force_real_writes;
    int mode; /* 0 ok, 1 inverse refused, 2 unknown, 3 partial, 4 failed */
    int inverse_calls;
    int real_inverse_calls;
    int forward_calls;
    uint64_t order[32];
    uint32_t order_n;
} m5r_pctx;

static inline lv_err m5r_p_isolate(void *ctx, const lv_shadow_request *req,
                                   lv_effect_blob *out, lv_diag *d)
{
    m5r_pctx *p = (m5r_pctx *)ctx;
    (void)req;
    (void)d;
    memcpy(p->iso, p->real, 8u);
    memset(out, 0, sizeof(*out));
    out->codec = 1u;
    out->data = p->iso;
    out->len = 8u;
    out->digest = lvmps_fnv1a64(p->iso, 8u);
    return LV_OK;
}

static inline lv_err m5r_p_apply_forward(void *ctx, lv_effect_blob isolated,
                                         const lv_shadow_request *req,
                                         lv_effect_blob *out_observed,
                                         uint64_t *out_real_writes, lv_diag *d)
{
    m5r_pctx *p = (m5r_pctx *)ctx;
    size_t n = req->canonical_input.len;
    uint32_t i;
    (void)d;
    if (isolated.data == NULL || isolated.len < 8u) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < 8u; ++i) {
        p->iso[i] = (uint8_t)(p->iso[i] + (uint8_t)(i + 1u));
    }
    if (n == 0u) {
        (void)n;
    }
    memset(out_observed, 0, sizeof(*out_observed));
    out_observed->codec = 1u;
    out_observed->data = p->iso;
    out_observed->len = 8u;
    out_observed->digest = lvmps_fnv1a64(p->iso, 8u);
    *out_real_writes = p->force_real_writes != 0 ? 1u : 0u;
    return LV_OK;
}

static inline lv_err m5r_p_snapshot(void *ctx, lv_effect_blob target,
                                    lv_effect_blob *out, lv_diag *d)
{
    m5r_pctx *p = (m5r_pctx *)ctx;
    (void)d;
    if (target.data == NULL || target.len < 8u) {
        return LV_E_INTERNAL;
    }
    memcpy(p->snap, target.data, 8u);
    memset(out, 0, sizeof(*out));
    out->codec = 1u;
    out->data = p->snap;
    out->len = 8u;
    out->digest = lvmps_fnv1a64(p->snap, 8u);
    return LV_OK;
}

static inline lv_err m5r_p_compare(void *ctx, lv_effect_blob expected,
                                   lv_effect_blob actual, uint64_t *out_equal,
                                   uint64_t *out_first, lv_diag *d)
{
    uint64_t i;
    uint64_t n;
    (void)ctx;
    (void)d;
    n = expected.len < actual.len ? expected.len : actual.len;
    *out_equal = expected.len == actual.len ? 1u : 0u;
    *out_first = 0u;
    for (i = 0u; i < n; ++i) {
        if (expected.data[i] != actual.data[i]) {
            *out_equal = 0u;
            *out_first = i;
            break;
        }
    }
    return LV_OK;
}

static inline lv_err m5r_p_fp(void *ctx, const lv_shadow_request *req,
                              lv_effect_blob *out, lv_diag *d)
{
    m5r_pctx *p = (m5r_pctx *)ctx;
    (void)req;
    (void)d;
    memset(out, 0, sizeof(*out));
    out->codec = 1u;
    out->data = p->fp;
    out->len = 4u;
    out->digest = lvmps_fnv1a64(p->fp, 4u);
    return LV_OK;
}

static inline lv_err m5r_p_release(void *ctx, lv_effect_blob iso, lv_diag *d)
{
    (void)ctx;
    (void)iso;
    (void)d;
    return LV_OK;
}

static inline lv_err m5r_invoke(void *ctx, const lv_disposal_call *call,
                                lv_disposal_call_result *out)
{
    m5r_pctx *p = (m5r_pctx *)ctx;
    static const uint8_t evbytes[4] = {'R', 'V', 'E', 'V'};
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    out->evidence.version = 1u;
    out->evidence.data = evbytes;
    out->evidence.len = 4u;
    if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_SHADOW) != 0u) {
        if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_TRIAL_INVERSE) != 0u) {
            out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
            out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
            out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
            return LV_OK;
        }
        if (call->shadow_target.data != NULL && call->baseline.data != NULL &&
            call->shadow_target.len >= call->baseline.len) {
            memcpy((void *)call->shadow_target.data, call->baseline.data,
                   call->baseline.len);
        }
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
        return LV_OK;
    }
    if ((call->flags & (uint32_t)LV_DISPOSAL_CALL_FLAG_FORWARD_COMPENSATION) != 0u) {
        p->forward_calls++;
        if (call->compensation.data != NULL && call->compensation.len > 0u) {
            p->real[0] = call->compensation.data[0];
        }
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED;
        out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED |
                     (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_EXTERNAL;
        out->observed.data = p->real;
        out->observed.len = 8u;
        return LV_OK;
    }
    p->real_inverse_calls++;
    if (p->order_n < 32u) {
        p->order[p->order_n++] = call->contribution_id;
    }
    if (p->mode == 1) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_REFUSED;
        return LV_OK;
    }
    if (p->mode == 2) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN;
        return LV_OK;
    }
    if (p->mode == 3) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_PARTIAL;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESIDUAL;
        return LV_OK;
    }
    if (p->mode == 4) {
        out->outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_NO_CHANGE;
        return LV_OK;
    }
    if (call->baseline.data != NULL && call->baseline.len >= 8u) {
        memcpy(p->real, call->baseline.data, 8u);
    }
    out->outcome = (uint32_t)LV_EFFECT_DISPOSE_UNDONE;
    out->postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
    out->flags = (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED |
                 (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_REAL_WRITE;
    out->observed.data = p->real;
    out->observed.len = 8u;
    return LV_OK;
}

/* -------------------------------------------------------------- env */

typedef struct m5r_plugin {
    void *dl;
    const lv_user_plugin_desc *base;
    const lv_dependencies_desc *ext;
    void *instance_state;
    void (*set_mode)(int);
    void (*get_counts)(unsigned long long *, unsigned long long *,
                       unsigned long long *);
} m5r_plugin;

typedef struct m5r_env {
    void *arena_mem;
    lv_arena *arena;
    lv_fault_log *flog;
    m5r_store ts;
    lv_faults *faults;
    lv_effects *fx;
    lv_diag diag;

    /* Synthetic valid cells (deps is configured without a CellCore so only
     * identity validity is checked; effect domains use the same ids). */
    lv_cell_id c_owner;
    lv_cell_id c_inst;
    lv_cell_id c_task;
    lv_cell_id c_foreign;
    lv_cell_id c_actor;
    lv_cell_id c_prov;
    lv_cell_id c_cons;

    lv_effect_domain dom;
    lv_disposal_template t_in;
    lv_disposal_template t_out;
    lv_disposal_template t_foreign;
    lv_disposal_template t_ext;

    m5r_pctx pc;
    uint8_t baseline[8];
    uint8_t canon[1];
    uint8_t comp[2];
    uint8_t impact[4];
    uint8_t evdata[4];
    uint8_t rdata[4];
    uint8_t wdata[4];
    uint8_t odata[4];

    uint64_t seq;
    uint32_t begin_flags;
    int begin_only;
    const lv_contribution_dep *begin_deps;
    uint32_t begin_dep_count;

    /* real deps service */
    void *deps_svc;
    const lv_deps_ops *deps;
    int deps_configured;
    int use_deps_hooks;
    int deps_drained_epoch;
    int drain_mode; /* 0 none, 1 deps-driven drain */
    lv_dep_actual_ref last_refs[16];
    size_t last_ref_count;

    /* configurable hooks */
    int authorize_calls;
    int authorize_mode; /* 0 legal, 1 problem, 2 undecidable, 3 status error */
    lv_err authorize_err;
    lv_reason authorize_reason;
    lv_evidence authorize_ev;

    int freeze_calls;
    int probe_calls;
    int collect_calls;
    int isolate_calls;
    int compensate_calls;
    int query_calls;
    int collect_complete;
    int collect_err;
    uint32_t collect_n;
    uint64_t collect_ids[64];
    lv_evidence auth_ev;
    lv_evidence probe_ev;
    lv_evidence collect_ev;
    lv_evidence freeze_ev;
    uint64_t probe_in_flight;
    uint64_t probe_delayed;
    uint64_t probe_background;
    int isolate_fail;
    int isolate_no_ev;
    uint32_t isolate_mode_seen;
    uint32_t isolate_n;
    uint64_t isolate_ids[64];

    /* real dependency compensation host + user fixture */
    lv_deps_host *host;
    m5r_plugin plugin;
    int host_ready;
    int comp_hook_absent;
    int query_hook_absent;

    /* independence evidence hook */
    int independence_calls;
    int indep_variant; /* 0 valid, 1 none, 2 conflict, 3 missing flag,
                        * 4 alias, 5 covered short, 6 tests short,
                        * 7 duplicate pair, 8 shared without exclusive,
                        * 9 selected ref mismatch */
    uint32_t indep_other_n;
    uint64_t indep_other_ids[16];
    uint64_t indep_other_domain;
    uint64_t indep_other_gen;
} m5r_env;

static inline void m5r_fill_ev(lv_evidence *ev, const uint8_t *bytes, size_t n)
{
    memset(ev, 0, sizeof(*ev));
    ev->kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev->version = 1u;
    ev->data = bytes;
    ev->len = n;
}

static inline lv_err m5r_deps_open(m5r_env *e)
{
    lv_kernel_plugin_env kenv;
    lv_deps_config dcfg;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    memset(&kenv, 0, sizeof(kenv));
    kenv.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    kenv.struct_size = (uint32_t)sizeof(kenv);
    kenv.arena = e->arena;
    kenv.faults = e->flog;
    kenv.plugin_id = "kplug.deps";
    kenv.plugin_id_hash = lvmps_fnv1a64("kplug.deps", strlen("kplug.deps"));
    kenv.plugin_version = 1u;
    if (lvmps_deps_service_create(&kenv, &e->deps_svc, &e->deps) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&dcfg, 0, sizeof(dcfg));
    dcfg.struct_size = (uint32_t)sizeof(dcfg);
    dcfg.arena = e->arena;
    dcfg.faults = e->flog;
    dcfg.max_edges = 32u;
    dcfg.max_providers = 16u;
    dcfg.max_cells = 32u;
    if (e->deps->configure(e->deps->ctx, &dcfg, &d) != LV_OK) {
        printf("deps configure failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    e->deps_configured = 1;
    return LV_OK;
}

static inline int m5r_register_tmpl(m5r_env *e, lv_disposal_template *t,
                                    uint64_t id, uint32_t boundary,
                                    lv_cell_id target, uint32_t effect_kind,
                                    uint32_t tmpl_flags, const char *entry_ref)
{
    lv_disposal_template_reg reg;
    lv_diag d;
    memset(t, 0, sizeof(*t));
    t->struct_size = (uint32_t)sizeof(*t);
    t->flags = tmpl_flags;
    t->disposal_kind = boundary == (uint32_t)LV_EFFECT_IN_BOUND
                           ? (uint32_t)LV_EFFECT_DISPOSAL_INVERSE
                           : (uint32_t)LV_EFFECT_DISPOSAL_COMPENSATION;
    t->boundary = boundary;
    t->reversibility = boundary == (uint32_t)LV_EFFECT_IN_BOUND
                           ? (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE
                           : (uint32_t)LV_EFFECT_REVERSIBILITY_FORWARD_COMPENSATION;
    t->effect_kind = effect_kind;
    t->queryable = 1u;
    t->idempotent = 1u;
    t->shadow_required = boundary == (uint32_t)LV_EFFECT_IN_BOUND ? 1u : 0u;
    t->template_id = id;
    t->template_version = 1u;
    t->target_domain = target;
    t->idempotency_scope = "scope.m5r";
    t->responsible = "template.owner";
    t->impact = m5r_blob(e->impact, 4u, 1u);
    t->entry.kind = (uint32_t)LV_EFFECT_ENTRY_PLUGIN_SYMBOL;
    t->entry.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    t->entry.api_version = 1u;
    t->entry.entry_ref = entry_ref;
    t->entry.provider_id_hash = UINT64_C(0x9876);
    t->entry.provider_version = 1u;
    memset(&reg, 0, sizeof(reg));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.tmpl = *t;
    reg.invoke = m5r_invoke;
    reg.ctx = &e->pc;
    memset(&d, 0, sizeof(d));
    if (lvmps_effect_ops_v1()->register_template(e->fx, &reg, NULL, &d) != LV_OK) {
        printf("register_template %llu failed: %s\n", (unsigned long long)id,
               m5r_detail(&d));
        return 0;
    }
    return 1;
}

static inline lv_err m5r_env_open(m5r_env *e)
{
    lv_faults_config fcfg;
    lv_effects_config ecfg;
    lv_effect_domain_spec ds;
    lv_diag d;
    memset(e, 0, sizeof(*e));
    memset(&d, 0, sizeof(d));
    e->arena_mem = aligned_alloc(64u, M5R_ARENA_BYTES);
    if (e->arena_mem == NULL) {
        return LV_E_ARENA_FULL;
    }
    memset(e->arena_mem, 0, M5R_ARENA_BYTES);
    if (lvmps_arena_create(e->arena_mem, M5R_ARENA_BYTES, &e->arena) != LV_OK) {
        return LV_E_INTERNAL;
    }
    e->c_owner = m5r_cell(1u);
    e->c_inst = m5r_cell(2u);
    e->c_task = m5r_cell(3u);
    e->c_foreign = m5r_cell(4u);
    e->c_actor = m5r_cell(5u);
    e->c_prov = m5r_cell(6u);
    e->c_cons = m5r_cell(7u);
    e->c_foreign.generation = 1u;

    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.struct_size = (uint32_t)sizeof(fcfg);
    fcfg.arena = e->arena;
    fcfg.store = &g_m5r_store_ops;
    fcfg.store_handle = (lv_store *)&e->ts;
    fcfg.writer_id = 77u;
    fcfg.max_facts = 64u;
    fcfg.max_audits = 256u;
    fcfg.max_pending_reports = 8u;
    fcfg.report_policy.struct_size = (uint32_t)sizeof(fcfg.report_policy);
    fcfg.report_policy.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    fcfg.report_policy.batch_limit = 8u;
    fcfg.report_policy.max_pending = 8u;
    fcfg.report_policy.max_retries = 1u;
    fcfg.clock = m5r_clock;
    if (lvmps_faults_ops_v1()->open(NULL, &fcfg, &e->faults, &d) != LV_OK) {
        printf("faults open failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    memset(&ecfg, 0, sizeof(ecfg));
    ecfg.struct_size = (uint32_t)sizeof(ecfg);
    ecfg.arena = e->arena;
    ecfg.store = &g_m5r_store_ops;
    ecfg.store_handle = (lv_store *)&e->ts;
    ecfg.faults = lvmps_faults_ops_v1();
    ecfg.faults_handle = e->faults;
    ecfg.writer_id = 77u;
    ecfg.max_templates = 16u;
    ecfg.max_domains = 8u;
    ecfg.max_contributions = 64u;
    ecfg.max_disposal_records = 64u;
    ecfg.max_evidence = 16u;
    ecfg.default_timeout_ns = 0u;
    ecfg.clock = m5r_clock;
    if (lvmps_effect_ops_v1()->open(NULL, &ecfg, &e->fx, &d) != LV_OK) {
        printf("effects open failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    memset(e->baseline, 0, sizeof(e->baseline));
    e->baseline[0] = 0x10u;
    e->baseline[1] = 0x20u;
    e->baseline[7] = 0x70u;
    memcpy(e->pc.real, e->baseline, 8u);
    e->canon[0] = 0x03u;
    e->comp[0] = 0xC0u;
    e->comp[1] = 0x01u;
    memcpy(e->impact, "all!", 4u);
    memcpy(e->evdata, "EV01", 4u);
    memcpy(e->rdata, "read", 4u);
    memcpy(e->wdata, "writ", 4u);
    memcpy(e->odata, "obsv", 4u);
    memcpy(e->pc.fp, "FP01", 4u);

    if (!m5r_register_tmpl(e, &e->t_in, 100u, (uint32_t)LV_EFFECT_IN_BOUND,
                           e->c_owner, (uint32_t)LV_EFFECT_STATE,
                           (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED,
                           "inv.inbound") ||
        !m5r_register_tmpl(e, &e->t_out, 200u, (uint32_t)LV_EFFECT_OUT_OF_BOUND,
                           e->c_owner, (uint32_t)LV_EFFECT_STATE, 0u,
                           "inv.outbound") ||
        !m5r_register_tmpl(e, &e->t_foreign, 300u,
                           (uint32_t)LV_EFFECT_OUT_OF_BOUND, e->c_foreign,
                           (uint32_t)LV_EFFECT_STATE, 0u, "inv.foreign") ||
        !m5r_register_tmpl(e, &e->t_ext, 400u, (uint32_t)LV_EFFECT_OUT_OF_BOUND,
                           e->c_owner, (uint32_t)LV_EFFECT_EXTERNAL, 0u,
                           "inv.external")) {
        return LV_E_INTERNAL;
    }
    memset(&ds, 0, sizeof(ds));
    ds.struct_size = (uint32_t)sizeof(ds);
    ds.owner = e->c_owner;
    ds.instance = e->c_inst;
    ds.task = e->c_task;
    ds.execution_generation = 1u;
    ds.responsible = M5R_RESP;
    ds.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    if (lvmps_effect_ops_v1()->create_domain(e->fx, &ds, &e->dom, &d) != LV_OK) {
        printf("create_domain failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    e->seq = 1u;
    return LV_OK;
}

static inline void m5r_env_close(m5r_env *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->host != NULL) {
        lvmps_deps_host_destroy(e->host);
        e->host = NULL;
    }
    if (e->plugin.dl != NULL) {
        if (e->plugin.base != NULL && e->plugin.base->fini != NULL) {
            (void)e->plugin.base->fini(e->plugin.instance_state);
        }
        (void)dlclose(e->plugin.dl);
        e->plugin.dl = NULL;
    }
    if (e->fx != NULL) {
        (void)lvmps_effect_ops_v1()->close(e->fx, &d);
        e->fx = NULL;
    }
    if (e->faults != NULL) {
        (void)lvmps_faults_ops_v1()->close(e->faults, &d);
        e->faults = NULL;
    }
    if (e->deps_svc != NULL) {
        lvmps_deps_service_destroy(e->deps_svc);
        e->deps_svc = NULL;
    }
    free(e->arena_mem);
    e->arena_mem = NULL;
}

/* ----------------------------------------------- real deps integration */

static inline const char *m5r_fixture_dir(void)
{
    const char *d = getenv("LVMPS_V111_FIXTURE_DIR");
    return d != NULL && d[0] != '\0' ? d : LVMPS_V111_FIXTURE_DIR;
}

static inline lv_err m5r_deps_setup(m5r_env *e)
{
    lv_protocol_ref proto;
    lv_dep_edge edge;
    lv_dep_edge out_edge;
    lv_dep_provider_publication pub;
    lv_dep_provider_publication pout;
    lv_dep_change ch;
    lv_dep_refresh_request rq;
    lv_dep_refresh_result rr;
    lv_view_publish_request pq;
    lv_view_publish_result pr;
    lv_evidence ev;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    memset(&ev, 0, sizeof(ev));
    if (e->deps_configured == 0) {
        lv_err err = m5r_deps_open(e);
        if (err != LV_OK) {
            return err;
        }
    }
    memset(&proto, 0, sizeof(proto));
    proto.protocol_id = M5R_PROTO;
    proto.protocol_version = 1u;
    proto.content_hash = M5R_PROTO_HASH;
    memset(&edge, 0, sizeof(edge));
    edge.struct_size = (uint32_t)sizeof(edge);
    edge.consumer = e->c_cons;
    edge.role = "client";
    edge.realm = M5R_REALM;
    edge.service_key = M5R_SERVICE_KEY;
    edge.protocol = proto;
    memset(&out_edge, 0, sizeof(out_edge));
    out_edge.struct_size = (uint32_t)sizeof(out_edge);
    if (e->deps->declare_edge(e->deps->ctx, &edge, &out_edge, &d) != LV_OK) {
        printf("deps declare failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    memset(&pub, 0, sizeof(pub));
    pub.struct_size = (uint32_t)sizeof(pub);
    pub.realm = M5R_REALM;
    pub.service_key = M5R_SERVICE_KEY;
    pub.protocol = proto;
    pub.provider_kind = (uint32_t)LV_DEP_PROVIDER_DIRECT;
    pub.provider = e->c_prov;
    pub.provider_gen = 1u;
    pub.slot_id = 1u;
    pub.slot_epoch = 1u;
    pub.op = m5r_op(e->seq++);
    pub.actor = e->c_actor;
    memset(&pout, 0, sizeof(pout));
    pout.struct_size = (uint32_t)sizeof(pout);
    if (e->deps->announce_provider(e->deps->ctx, &pub, &pout, &d) != LV_OK) {
        printf("deps announce failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    memset(&ch, 0, sizeof(ch));
    ch.struct_size = (uint32_t)sizeof(ch);
    ch.kind = (uint32_t)LV_DEP_CHANGE_PROVIDER;
    ch.realm = M5R_REALM;
    ch.service_key = M5R_SERVICE_KEY;
    ch.provider = e->c_prov;
    ch.provider_gen = 1u;
    memset(&rq, 0, sizeof(rq));
    rq.struct_size = (uint32_t)sizeof(rq);
    rq.changes = &ch;
    rq.change_count = 1u;
    rq.op = m5r_op(e->seq++);
    rq.actor = e->c_actor;
    memset(&rr, 0, sizeof(rr));
    rr.struct_size = (uint32_t)sizeof(rr);
    if (e->deps->refresh(e->deps->ctx, &rq, &rr, NULL, 0u, &d) != LV_OK) {
        printf("deps refresh failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    memset(&pq, 0, sizeof(pq));
    pq.struct_size = (uint32_t)sizeof(pq);
    pq.cell = e->c_cons;
    pq.expected_epoch = 0u;
    pq.expected_round = 0u;
    pq.op = m5r_op(e->seq++);
    pq.actor = e->c_actor;
    pq.evidence = ev;
    memset(&pr, 0, sizeof(pr));
    pr.struct_size = (uint32_t)sizeof(pr);
    if (e->deps->publish_view(e->deps->ctx, &pq, &pr, &d) != LV_OK) {
        printf("deps publish failed: %s\n", m5r_detail(&d));
        return LV_E_INTERNAL;
    }
    e->use_deps_hooks = 1;
    return LV_OK;
}

/* Advance the real deps view: publish the unsatisfied desired round (old
 * committed entries move to retiring) and release the retiring old-generation
 * reference after cleanup verification. Then actual_refs(old gen) is zero. */
static inline lv_err m5r_deps_drain(m5r_env *e)
{
    lv_view_info vi;
    lv_view_publish_request pq;
    lv_view_publish_result pr;
    lv_view_entry ents[8];
    size_t cnt = 0u;
    lv_deps_release_retiring rel;
    lv_evidence ev;
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    memset(&ev, 0, sizeof(ev));
    memset(&vi, 0, sizeof(vi));
    vi.struct_size = (uint32_t)sizeof(vi);
    if (e->deps->get_view(e->deps->ctx, e->c_cons, &vi, &d) != LV_OK) {
        return LV_E_INTERNAL;
    }
    memset(&pq, 0, sizeof(pq));
    pq.struct_size = (uint32_t)sizeof(pq);
    pq.cell = e->c_cons;
    pq.expected_epoch = vi.epoch;
    pq.expected_round = 0u;
    pq.op = m5r_op(e->seq++);
    pq.actor = e->c_actor;
    pq.evidence = ev;
    memset(&pr, 0, sizeof(pr));
    pr.struct_size = (uint32_t)sizeof(pr);
    err = e->deps->publish_view(e->deps->ctx, &pq, &pr, &d);
    if (err != LV_OK) {
        printf("drain publish failed: %s\n", m5r_detail(&d));
        return err;
    }
    memset(ents, 0, sizeof(ents));
    err = e->deps->list_view_entries(e->deps->ctx, e->c_cons,
                                     (uint32_t)LV_VIEW_KIND_RETIRING, ents, 8u,
                                     &cnt, &d);
    if (err != LV_OK || cnt == 0u) {
        printf("drain list retiring failed: err=%u cnt=%zu %s\n", (unsigned)err,
               cnt, m5r_detail(&d));
        return err != LV_OK ? err : LV_E_INTERNAL;
    }
    memset(&rel, 0, sizeof(rel));
    rel.struct_size = (uint32_t)sizeof(rel);
    rel.flags = (uint32_t)LV_DEPS_RELEASE_CLEANUP_VERIFIED;
    rel.cell = e->c_cons;
    rel.resolution_id = ents[0].resolution.resolution_id;
    rel.expected_binding_gen = ents[0].resolution.binding_gen;
    rel.op = m5r_op(e->seq++);
    rel.actor = e->c_actor;
    rel.evidence = ev;
    err = e->deps->release_retiring(e->deps->ctx, &rel, &d);
    if (err != LV_OK) {
        printf("drain release failed: %s\n", m5r_detail(&d));
        return err;
    }
    return LV_OK;
}

/* --------------------------------------------------------- hook impls */

static inline void m5r_indep_fill(lv_independence_evidence *ev, uint64_t sel,
                                  uint64_t other, uint32_t variant,
                                  uint64_t sel_domain, uint64_t sel_gen)
{
    static const uint8_t bytes[4] = {'I', 'N', 'D', '1'};
    memset(ev, 0, sizeof(*ev));
    ev->struct_size = (uint32_t)sizeof(*ev);
    ev->flags = (uint32_t)(LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE |
                           LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B |
                           LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A |
                           LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B |
                           LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A |
                           LV_INDEPENDENCE_FLAG_LOCAL_RESULTS_UNCHANGED);
    ev->scale = (uint32_t)LV_EQUIV_OBSERVABLE;
    ev->status = (uint32_t)LV_INDEPENDENCE_PROVEN;
    ev->a.contribution_id = sel;
    ev->a.effect_domain_id = sel_domain;
    ev->a.execution_generation = sel_gen;
    ev->b.contribution_id = other;
    ev->b.effect_domain_id = 1u;
    ev->b.execution_generation = 1u;
    ev->forward_commutative = 1u;
    ev->inverse_a_valid_after_b = 1u;
    ev->inverse_b_valid_after_a = 1u;
    ev->undo_a_after_b_equals_b = 1u;
    ev->undo_b_after_a_equals_a = 1u;
    ev->local_results_unchanged = 1u;
    ev->shared_write = 0u;
    ev->exclusive_recovery_right = 0u;
    ev->alias_detected = 0u;
    ev->tests_run = (uint32_t)(LV_INDEPENDENCE_TEST_REQUIRED |
                               LV_INDEPENDENCE_TEST_OBSERVABLE_EQUIV |
                               LV_INDEPENDENCE_TEST_LOCAL_RESULTS);
    ev->observer = "observer.m5r";
    ev->observer_hash = lvmps_fnv1a64(ev->observer, strlen(ev->observer));
    ev->basis_ref = "basis.m5r";
    ev->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    ev->evidence.version = 1u;
    ev->evidence.data = bytes;
    ev->evidence.len = 4u;
    ev->evidence.digest = lvmps_fnv1a64(bytes, 4u);
    switch (variant) {
    case 2:
        ev->status = (uint32_t)LV_INDEPENDENCE_CONFLICT;
        break;
    case 3:
        ev->flags &= ~(uint32_t)LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE;
        ev->forward_commutative = 0u;
        break;
    case 4:
        ev->flags |= (uint32_t)LV_INDEPENDENCE_FLAG_ALIAS;
        ev->alias_detected = 1u;
        break;
    case 6:
        ev->tests_run &= ~(uint32_t)LV_INDEPENDENCE_TEST_OBSERVABLE_EQUIV;
        break;
    case 8:
        ev->flags |= (uint32_t)LV_INDEPENDENCE_FLAG_SHARED_WRITE;
        ev->shared_write = 1u;
        break;
    case 9:
        ev->a.effect_domain_id = 999u;
        break;
    default:
        break;
    }
}

static inline lv_err m5r_hook_independence(
    void *ctx, const lv_revocation_request *q, const uint64_t *selected_ids,
    uint32_t selected_count, lv_independence_evidence *out, uint32_t cap,
    uint32_t *out_count, uint32_t *out_remaining, uint32_t *out_required_pairs,
    uint32_t *out_covered_pairs, lv_diag *diag)
{
    m5r_env *e = (m5r_env *)ctx;
    uint32_t i;
    uint32_t j;
    uint32_t n = 0u;
    uint32_t variant = (uint32_t)e->indep_variant;
    (void)q;
    (void)diag;
    e->independence_calls++;
    *out_remaining = e->indep_other_n;
    *out_required_pairs = selected_count * e->indep_other_n;
    for (i = 0u; i < selected_count; ++i) {
        int is_sel = (selected_ids[i] == e->indep_other_ids[0] && e->indep_other_n > 0u);
        if (is_sel) {
            continue;
        }
        for (j = 0u; j < e->indep_other_n; ++j) {
            if (variant == 1u && i == 0u && j == 0u) {
                continue; /* missing pair */
            }
            if (variant == 7u && i == 0u && j == 1u) {
                continue; /* duplicate of the first pair */
            }
            if (n >= cap) {
                *out_count = n;
                *out_covered_pairs = n;
                return LV_E_ARENA_FULL;
            }
            m5r_indep_fill(&out[n], selected_ids[i], e->indep_other_ids[j],
                           variant, 1u, 1u);
            n++;
        }
    }
    *out_count = n;
    *out_covered_pairs = (variant == 5u && n > 0u) ? n - 1u : n;
    return LV_OK;
}

static inline lv_err m5r_hook_authorize(void *ctx, const lv_revocation_request *q,
                                        lv_hook_decision *out)
{
    m5r_env *e = (m5r_env *)ctx;
    (void)q;
    e->authorize_calls++;
    memset(out, 0, sizeof(*out));
    if (e->authorize_mode == 4) {
        return e->authorize_err != LV_OK ? e->authorize_err : LV_E_NOT_READY;
    }
    if (e->authorize_mode == 3) {
        out->status = e->authorize_err != LV_OK ? e->authorize_err : LV_E_NOT_READY;
        out->reason = e->authorize_reason;
        out->verdict = LV_TRI_LEGAL;
        return LV_OK;
    }
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->verdict = e->authorize_mode == 1
                       ? LV_TRI_PROBLEM
                       : (e->authorize_mode == 2 ? LV_TRI_UNDECIDABLE : LV_TRI_LEGAL);
    out->evidence = e->authorize_ev;
    return LV_OK;
}

static inline lv_err m5r_hook_freeze(void *ctx, const lv_revocation_request *q,
                                     lv_evidence *out, lv_diag *diag)
{
    m5r_env *e = (m5r_env *)ctx;
    static const uint8_t bytes[4] = {'F', 'R', 'Z', '1'};
    e->freeze_calls++;
    if (e->use_deps_hooks != 0 && e->deps != NULL) {
        lv_dep_provider_withdraw w;
        lv_dep_change ch;
        lv_dep_refresh_request rq;
        lv_dep_refresh_result rr;
        lv_evidence ev;
        lv_err err;
        memset(&w, 0, sizeof(w));
        memset(&ev, 0, sizeof(ev));
        w.struct_size = (uint32_t)sizeof(w);
        w.realm = M5R_REALM;
        w.service_key = M5R_SERVICE_KEY;
        w.expected_provider_gen = 1u;
        w.op = m5r_op(e->seq++);
        w.actor = q->actor;
        /* freeze must be idempotent: an already-withdrawn provider is fine */
        (void)e->deps->withdraw_provider(e->deps->ctx, &w, diag);
        memset(&ch, 0, sizeof(ch));
        ch.struct_size = (uint32_t)sizeof(ch);
        ch.kind = (uint32_t)LV_DEP_CHANGE_PROVIDER;
        ch.realm = M5R_REALM;
        ch.service_key = M5R_SERVICE_KEY;
        ch.provider = e->c_prov;
        ch.provider_gen = 1u;
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.changes = &ch;
        rq.change_count = 1u;
        rq.op = m5r_op(e->seq++);
        rq.actor = q->actor;
        memset(&rr, 0, sizeof(rr));
        err = e->deps->refresh(e->deps->ctx, &rq, &rr, NULL, 0u, diag);
        if (err != LV_OK) {
            return err;
        }
    }
    if (out != NULL) {
        m5r_fill_ev(out, e->freeze_ev.len > 0u ? e->freeze_ev.data : bytes,
                    e->freeze_ev.len > 0u ? e->freeze_ev.len : sizeof(bytes));
    }
    return LV_OK;
}

static inline lv_err m5r_hook_probe(void *ctx, const lv_revocation_request *q,
                                    lv_revocation_counts *out, lv_diag *diag)
{
    m5r_env *e = (m5r_env *)ctx;
    static const uint8_t bytes[4] = {'P', 'R', 'B', '1'};
    e->probe_calls++;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->reserved = 0u;
    out->reserved2 = 0u;
    if (e->use_deps_hooks != 0 && e->deps != NULL) {
        lv_dep_ref_query rq;
        lv_dep_actual_ref refs[16];
        size_t cnt = 0u;
        lv_err err;
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.provider = e->c_prov;
        rq.provider_gen = 1u;
        memset(refs, 0, sizeof(refs));
        err = e->deps->actual_refs(e->deps->ctx, &rq, refs, 16u, &cnt, diag);
        if (err != LV_OK && err != LV_E_ARENA_FULL) {
            return err;
        }
        e->last_ref_count = cnt < 16u ? cnt : 16u;
        memcpy(e->last_refs, refs, e->last_ref_count * sizeof(refs[0]));
        out->in_flight = (uint64_t)cnt;
        out->delayed_writes = 0u;
        out->background = 0u;
    } else {
        out->in_flight = e->probe_in_flight;
        out->delayed_writes = e->probe_delayed;
        out->background = e->probe_background;
    }
    (void)q;
    m5r_fill_ev(&out->evidence, e->probe_ev.len > 0u ? e->probe_ev.data : bytes,
                e->probe_ev.len > 0u ? e->probe_ev.len : sizeof(bytes));
    return LV_OK;
}

static inline lv_err m5r_hook_collect(void *ctx, const lv_revocation_request *q,
                                      uint64_t *out_ids, uint32_t cap,
                                      uint32_t *out_count, uint32_t *out_complete,
                                      lv_evidence *out_evidence, lv_diag *diag)
{
    m5r_env *e = (m5r_env *)ctx;
    static const uint8_t bytes[4] = {'C', 'O', 'L', '1'};
    (void)q;
    (void)diag;
    e->collect_calls++;
    if (e->collect_err != 0) {
        return (lv_err)e->collect_err;
    }
    *out_count = e->collect_n;
    *out_complete = (uint32_t)e->collect_complete;
    if (e->collect_n > cap) {
        return LV_E_ARENA_FULL;
    }
    if (e->collect_n > 0u) {
        memcpy(out_ids, e->collect_ids, (size_t)e->collect_n * sizeof(uint64_t));
    }
    if (out_evidence != NULL) {
        m5r_fill_ev(out_evidence,
                    e->collect_ev.len > 0u ? e->collect_ev.data : bytes,
                    e->collect_ev.len > 0u ? e->collect_ev.len : sizeof(bytes));
    }
    return LV_OK;
}

static inline lv_err m5r_hook_isolate(void *ctx, const lv_revocation_request *q,
                                      uint32_t mode, const uint64_t *ids,
                                      uint32_t count, lv_evidence *out,
                                      lv_diag *diag)
{
    m5r_env *e = (m5r_env *)ctx;
    static const uint8_t bytes[4] = {'I', 'S', 'O', 'L'};
    uint32_t i;
    (void)q;
    e->isolate_calls++;
    e->isolate_mode_seen = mode;
    e->isolate_n = count;
    for (i = 0u; i < count && i < 64u; ++i) {
        e->isolate_ids[i] = ids[i];
    }
    if (e->isolate_fail != 0) {
        if (diag != NULL) {
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "m5r.isolate_fail";
        }
        return LV_E_NOT_READY;
    }
    if (e->isolate_no_ev == 0 && out != NULL) {
        m5r_fill_ev(out, bytes, sizeof(bytes));
    }
    return LV_OK;
}

static inline lv_err m5r_hook_compensate(void *ctx,
                                         const lv_compensation_request *request,
                                         lv_compensation_result *out,
                                         lv_diag *diag)
{
    m5r_env *e = (m5r_env *)ctx;
    e->compensate_calls++;
    if (e->host == NULL) {
        return LV_E_NOT_READY;
    }
    return lvmps_deps_host_compensate(e->host, M5R_LOAD_ID, request, out, diag);
}

static inline lv_err m5r_hook_query_compensation(
    void *ctx, const lv_compensation_request *request,
    lv_compensation_query_result *out, lv_diag *diag)
{
    m5r_env *e = (m5r_env *)ctx;
    e->query_calls++;
    if (e->host == NULL) {
        return LV_E_NOT_READY;
    }
    return lvmps_deps_host_query_compensation(e->host, M5R_LOAD_ID, request, out,
                                              diag);
}

static inline lv_err m5r_host_resolve(void *vctx, uint64_t load_id,
                                      lv_user_plugin_record *out_record,
                                      const lv_user_plugin_desc **out_base,
                                      const lv_dependencies_desc **out_ext,
                                      void **out_instance_state, lv_diag *diag)
{
    m5r_env *e = (m5r_env *)vctx;
    (void)diag;
    if (e == NULL || e->plugin.base == NULL || load_id != M5R_LOAD_ID) {
        return LV_E_STALE_HANDLE;
    }
    memset(out_record, 0, sizeof(*out_record));
    out_record->struct_size = (uint32_t)sizeof(*out_record);
    out_record->hooks = e->plugin.base->hooks;
    out_record->state = (uint32_t)LV_PLUGIN_ACTIVE;
    out_record->load_id = load_id;
    out_record->cell = e->c_owner;
    out_record->plugin_id = e->plugin.base->plugin_id;
    out_record->plugin_id_hash = e->plugin.base->plugin_id_hash;
    out_record->plugin_version = e->plugin.base->version;
    *out_base = e->plugin.base;
    *out_ext = e->plugin.ext;
    *out_instance_state = e->plugin.instance_state;
    return LV_OK;
}

/* Load the real user plugin fixture m5_deps_ext_comp.so and register it with
 * the real plugin/dependencies.h host route. */
static inline int m5r_host_open(m5r_env *e, const char *fixture_name)
{
    char path[640];
    void *sym;
    lv_deps_host_config hcfg;
    lv_user_plugin_env uenv;
    lv_err err;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    (void)snprintf(path, sizeof(path), "%s/%s", m5r_fixture_dir(), fixture_name);
    e->plugin.dl = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (e->plugin.dl == NULL) {
        printf("dlopen %s failed: %s\n", path, dlerror());
        return 0;
    }
    sym = dlsym(e->plugin.dl, LVMPS_USER_PLUGIN_SYMBOL);
    if (sym == NULL) {
        return 0;
    }
    {
        lv_user_plugin_entry_fn entry = NULL;
        memcpy(&entry, &sym, sizeof(entry));
        e->plugin.base = entry();
    }
    sym = dlsym(e->plugin.dl, LVMPS_DEPENDENCY_PLUGIN_SYMBOL);
    if (sym != NULL) {
        lv_dependencies_entry_fn entry = NULL;
        memcpy(&entry, &sym, sizeof(entry));
        e->plugin.ext = entry();
    }
    memset(&uenv, 0, sizeof(uenv));
    uenv.api_version = LVMPS_USER_PLUGIN_API_VERSION;
    uenv.struct_size = (uint32_t)sizeof(uenv);
    uenv.cell = e->c_owner;
    uenv.plugin_id = e->plugin.base->plugin_id;
    uenv.plugin_id_hash = e->plugin.base->plugin_id_hash;
    uenv.plugin_version = e->plugin.base->version;
    err = e->plugin.base->init(&uenv, &e->plugin.instance_state);
    if (err != LV_OK) {
        return 0;
    }
    {
        void *s2 = dlsym(e->plugin.dl, "m5_ext_set_mode");
        void *s3 = dlsym(e->plugin.dl, "m5_ext_get_counts");
        if (s2 != NULL) {
            memcpy(&e->plugin.set_mode, &s2, sizeof(e->plugin.set_mode));
        }
        if (s3 != NULL) {
            memcpy(&e->plugin.get_counts, &s3, sizeof(e->plugin.get_counts));
        }
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.resolve = m5r_host_resolve;
    hcfg.resolve_ctx = e;
    if (lvmps_deps_host_create(&hcfg, &e->host, &d) != LV_OK) {
        printf("deps host create failed: %s\n", m5r_detail(&d));
        return 0;
    }
    if (lvmps_deps_host_register(e->host, M5R_LOAD_ID, &d) != LV_OK) {
        printf("deps host register failed: %s\n", m5r_detail(&d));
        return 0;
    }
    e->host_ready = 1;
    return 1;
}

static inline void m5r_host_mode(m5r_env *e, int mode)
{
    if (e->plugin.set_mode != NULL) {
        e->plugin.set_mode(mode);
    }
}

/* ---------------------------------------------------- contribute helper */

static inline int m5r_contribute(m5r_env *e, const lv_disposal_template *t,
                                 lv_effect_begin_result *out_bres,
                                 lv_contribution_record *out_rec)
{
    lv_effect_begin_request q;
    lv_effect_begin_result bres;
    lv_contribution_record rec;
    lv_disposal_record rrec;
    lv_diag d;
    lv_err err;
    char target[48];
    char dedup[48];
    uint64_t seq = e->seq++;
    memset(&d, 0, sizeof(d));
    if (t->boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        /* each in-bound contribution starts from its canonical baseline */
        memcpy(e->pc.real, e->baseline, 8u);
    }
    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.flags = e->begin_flags;
    q.deps = e->begin_deps;
    q.dep_count = e->begin_dep_count;
    q.effect_domain_id = e->dom.domain_id;
    q.domain = e->dom.owner;
    q.task = e->dom.task;
    q.instance = e->dom.instance;
    q.execution_generation = e->dom.execution_generation;
    q.op = m5r_op(seq);
    q.commit_ref = 500u + seq;
    q.template_id = t->template_id;
    q.template_version = t->template_version;
    (void)snprintf(target, sizeof(target), "target-%llu",
                   (unsigned long long)seq);
    (void)snprintf(dedup, sizeof(dedup), "dedup-%llu", (unsigned long long)seq);
    q.target_ref = target;
    q.target_generation = 5u;
    q.expected_version = 9u;
    q.version = 3u;
    q.recovery_version = 1u;
    q.responsible = M5R_RESP;
    q.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
    q.evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    q.evidence.version = 1u;
    q.evidence.data = e->evdata;
    q.evidence.len = 4u;
    if (t->boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        q.baseline = m5r_blob(e->baseline, 8u, 1u);
    } else {
        q.compensation = m5r_blob(e->comp, 2u, 1u);
    }
    q.canonical_input = m5r_blob(e->canon, 1u, 1u);
    q.read_set = m5r_blob(e->rdata, 4u, 1u);
    q.write_set = m5r_blob(e->wdata, 4u, 1u);
    q.observable = m5r_blob(e->odata, 4u, 1u);
    q.idempotency_scope = t->idempotent != 0u ? t->idempotency_scope : NULL;
    q.dedup_key = t->idempotent != 0u ? dedup : NULL;
    memset(&bres, 0, sizeof(bres));
    err = lvmps_effect_ops_v1()->begin_operation(e->fx, &q, &bres, &d);
    if (err != LV_OK) {
        printf("begin_operation failed: err=%u %s\n", (unsigned)err,
               m5r_detail(&d));
        return 0;
    }
    memset(&rec, 0, sizeof(rec));
    memset(&rrec, 0, sizeof(rrec));
    if (lvmps_effect_ops_v1()->get_contribution(e->fx, bres.contribution_id,
                                                &rec, &d) != LV_OK ||
        lvmps_effect_ops_v1()->get_disposal_record(e->fx,
                                                   bres.disposal_record_id,
                                                   &rrec, &d) != LV_OK) {
        printf("get records failed: %s\n", m5r_detail(&d));
        return 0;
    }
    if (e->begin_only != 0) {
        if (out_bres != NULL) {
            *out_bres = bres;
        }
        if (out_rec != NULL) {
            *out_rec = rec;
        }
        return 1;
    }
    if (t->boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        lv_shadow_request sq;
        lv_shadow_result sr;
        lv_shadow_probe probe;
        memset(&probe, 0, sizeof(probe));
        probe.struct_size = (uint32_t)sizeof(probe);
        probe.ctx = &e->pc;
        probe.isolate = m5r_p_isolate;
        probe.apply_forward = m5r_p_apply_forward;
        probe.snapshot = m5r_p_snapshot;
        probe.compare = m5r_p_compare;
        probe.fingerprint_unbound = m5r_p_fp;
        probe.release = m5r_p_release;
        memset(&sq, 0, sizeof(sq));
        sq.struct_size = (uint32_t)sizeof(sq);
        sq.op = rec.op;
        sq.contribution_id = rec.contribution_id;
        sq.disposal_record_id = rrec.record_id;
        sq.expected_record_generation = rec.record_generation;
        sq.template_id = rec.disposal.template_id;
        sq.template_version = rec.disposal.template_version;
        sq.template_hash = rec.disposal.template_hash;
        sq.effect_kind = rec.effect_kind;
        sq.boundary = rec.boundary;
        sq.target_ref = rec.target_ref;
        sq.target_ref_hash = rec.target_ref_hash;
        sq.target_generation = rec.target_generation;
        sq.expected_version = rec.expected_version;
        sq.canonical_input = rrec.canonical_input;
        sq.baseline = rrec.baseline;
        sq.unbound_fingerprint = m5r_blob(e->pc.fp, 4u, 1u);
        sq.read_set = rec.read_set;
        sq.write_set = rec.write_set;
        sq.recovery_version = rrec.recovery_version;
        sq.budget_steps = 100u;
        sq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        sq.probe = &probe;
        sq.evidence = rec.evidence;
        memset(&sr, 0, sizeof(sr));
        err = lvmps_effect_ops_v1()->shadow_validate(e->fx, &sq, &sr, &d);
        if (err != LV_OK) {
            printf("shadow_validate failed: %u %s\n", (unsigned)err,
                   m5r_detail(&d));
            return 0;
        }
        {
            lv_effect_apply_request aq;
            lv_effect_apply_result ar;
            memset(&aq, 0, sizeof(aq));
            aq.struct_size = (uint32_t)sizeof(aq);
            aq.contribution_id = rec.contribution_id;
            aq.disposal_record_id = rrec.record_id;
            aq.op = rec.op;
            aq.commit_ref = 900u;
            aq.outcome = (uint32_t)LV_FINISH_PERFORMED;
            aq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
            aq.shadow_ref = sr.shadow_ref;
            aq.observed = m5r_blob(e->odata, 4u, 1u);
            aq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
            aq.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
            aq.evidence.version = 1u;
            aq.evidence.data = e->evdata;
            aq.evidence.len = 4u;
            memset(&ar, 0, sizeof(ar));
            err = lvmps_effect_ops_v1()->apply_effect(e->fx, &aq, &ar, &d);
            if (err != LV_OK) {
                printf("apply_effect failed: %u %s\n", (unsigned)err,
                       m5r_detail(&d));
                return 0;
            }
        }
    } else {
        lv_effect_apply_request aq;
        lv_effect_apply_result ar;
        memset(&aq, 0, sizeof(aq));
        aq.struct_size = (uint32_t)sizeof(aq);
        aq.contribution_id = rec.contribution_id;
        aq.disposal_record_id = rrec.record_id;
        aq.op = rec.op;
        aq.commit_ref = 900u;
        aq.outcome = (uint32_t)LV_FINISH_PERFORMED;
        aq.postcondition = (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        aq.shadow_ref = 0u;
        aq.observed = m5r_blob(e->odata, 4u, 1u);
        aq.required_durability = (uint32_t)LV_AT2_MULTI_FILE;
        aq.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        aq.evidence.version = 1u;
        aq.evidence.data = e->evdata;
        aq.evidence.len = 4u;
        memset(&ar, 0, sizeof(ar));
        err = lvmps_effect_ops_v1()->apply_effect(e->fx, &aq, &ar, &d);
        if (err != LV_OK) {
            printf("apply_effect (oob) failed: %u %s\n", (unsigned)err,
                   m5r_detail(&d));
            return 0;
        }
        if (e->pc.force_real_writes != 0) {
            e->pc.force_real_writes = 0;
        }
    }
    if (lvmps_effect_ops_v1()->get_contribution(e->fx, bres.contribution_id,
                                                &rec, &d) != LV_OK) {
        printf("re-get contribution failed: %s\n", m5r_detail(&d));
        return 0;
    }
    if (out_bres != NULL) {
        *out_bres = bres;
    }
    if (out_rec != NULL) {
        *out_rec = rec;
    }
    return 1;
}

/* Contribution record detached from a previous effect call (out_rec copies
 * borrowed pointers, so tests that need a stable mirror should only inspect
 * scalar fields immediately). */

/* ------------------------------------------------------------ requests */

static inline void m5r_make_request(m5r_env *e, lv_revocation_request *q,
                                    uint32_t scope, lv_cell_id subject,
                                    uint64_t *ids, uint32_t n,
                                    lv_revocation_policy *pol, lv_op_id op)
{
    static uint8_t auth_bytes[4] = {'A', 'U', 'T', '1'};
    static uint8_t req_bytes[4] = {'R', 'E', 'Q', '1'};
    memset(q, 0, sizeof(*q));
    q->struct_size = (uint32_t)sizeof(*q);
    q->flags = 0u;
    q->scope = scope;
    q->subject = subject;
    q->actor = e->c_actor;
    q->execution_generation = scope == (uint32_t)LV_REVOCATION_SCOPE_INIT_CANCEL ? 1u : 0u;
    q->op = op;
    q->auth_version = 3u;
    q->requester = M5R_RESP;
    q->requester_id_hash = lvmps_fnv1a64(M5R_RESP, strlen(M5R_RESP));
    q->contributions = ids;
    q->contribution_count = n;
    q->policy = pol;
    q->now = m5r_now();
    q->authority_evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    q->authority_evidence.version = 1u;
    q->authority_evidence.data = auth_bytes;
    q->authority_evidence.len = 4u;
    q->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    q->evidence.version = 1u;
    q->evidence.data = req_bytes;
    q->evidence.len = 4u;
}

static inline void m5r_fill_config(m5r_env *e, lv_revocation_config *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->struct_size = (uint32_t)sizeof(*cfg);
    cfg->arena = e->arena;
    cfg->faults = e->flog;
    cfg->effects = lvmps_effect_ops_v1();
    cfg->effects_handle = e->fx;
    cfg->max_revocations = LVMPS_REVOCATION_MAX_REVOCATIONS;
    cfg->max_items = 64u;
    cfg->max_retries = 2u;
    cfg->max_independence_pairs = 16u;
    cfg->authorize = m5r_hook_authorize;
    cfg->authorize_ctx = e;
    cfg->freeze = m5r_hook_freeze;
    cfg->freeze_ctx = e;
    cfg->probe = m5r_hook_probe;
    cfg->probe_ctx = e;
    cfg->collect = m5r_hook_collect;
    cfg->collect_ctx = e;
    cfg->collect_independence = m5r_hook_independence;
    cfg->independence_ctx = e;
    cfg->isolate = m5r_hook_isolate;
    cfg->isolate_ctx = e;
    cfg->compensate = e->comp_hook_absent != 0 ? NULL : m5r_hook_compensate;
    cfg->compensate_ctx = e;
    cfg->query_compensation = e->query_hook_absent != 0 ? NULL
                                                         : m5r_hook_query_compensation;
    cfg->query_compensation_ctx = e;
}

static inline lv_err m5r_configure(m5r_env *e, lv_revocation_config *cfg,
                                   lv_diag *diag)
{
    const lv_revocation_ops *ops = lvmps_revocation_ops_v1();
    m5r_fill_config(e, cfg);
    return ops->configure(ops->ctx, cfg, diag);
}

#endif /* M5_REVOCATION_TEST_UTIL_H */

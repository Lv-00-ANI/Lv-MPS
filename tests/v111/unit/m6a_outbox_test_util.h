/* M6a outbox implementation-side test utility (real store + real faults
 * service + real retire guard/cell core + real outbox ops; a configurable
 * in-test user adapter that performs observable external actions).
 *
 * All environment roots are real /var/tmp directories. No outbox/fault/store
 * mechanism is stubbed; only the user-supplied lv_outbox_adapter_v1 plugin and
 * test-side fault injection proxy (where used) live here.
 */
#ifndef M6A_OUTBOX_TEST_UTIL_H
#define M6A_OUTBOX_TEST_UTIL_H

#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/outbox.h>
#include <lvmps/kernel/recovery.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>

#include "internal/lifecycle/lifecycle_internal.h"
#include "internal/outbox/outbox_internal.h"
#include "internal/store/store_internal.h"

const lv_faults_ops *lvmps_faults_ops_v1(void);

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#define M6AO_REALM UINT64_C(0x4D36414F)
#define M6AO_TARGET "target:test.object"
#define M6AO_SCOPE "scope.test.scope"
#define M6AO_OWNER "owner.old"
#define M6AO_OWNER_NEW "owner.new"
#define M6AO_MAX_ADAPTERS 8

typedef struct m6ao_result {
    int passed;
    int failed;
} m6ao_result;

static inline void m6ao_check(m6ao_result *r, const char *name, int cond,
                              const char *fmt, ...)
    __attribute__((format(printf, 4, 5)));
static inline void m6ao_check(m6ao_result *r, const char *name, int cond,
                              const char *fmt, ...)
{
    va_list ap;
    if (cond) {
        r->passed += 1;
        printf("PASS %s\n", name);
        return;
    }
    r->failed += 1;
    printf("FAIL %s: ", name);
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

static inline int m6ao_finish(const m6ao_result *r, const char *probe)
{
    printf("[%s] passed=%d failed=%d\n", probe, r->passed, r->failed);
    return r->failed == 0 ? 0 : 1;
}

static inline int m6ao_diag_is(const lv_diag *d, lv_err err, lv_reason reason,
                               const char *detail)
{
    return d->status == err && d->reason == reason && d->detail != NULL &&
           strcmp(d->detail, detail) == 0;
}

/* ------------------------------------------------------------- clock */

typedef struct m6ao_clock {
    uint64_t ns;
    uint64_t boot;
} m6ao_clock;

static inline lv_err m6ao_clock_fn(void *ctx, lv_mono_time *out)
{
    m6ao_clock *c = (m6ao_clock *)ctx;
    if (c == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    out->ns = c->ns;
    out->boot_generation = c->boot;
    return LV_OK;
}

/* ----------------------------------------------------------- adapter */

typedef struct m6ao_adapter {
    lv_outbox_adapter_ops ops;
    m6ao_clock *clk;
    uint32_t send_outcome;
    uint32_t send_flags;
    lv_err send_status;
    int send_receipt;
    uint8_t ev_data[96];
    uint32_t ev_len;
    const char *send_ext_ref;
    uint32_t query_outcome;
    uint32_t query_flags;
    lv_err query_status;
    int query_evidence;
    const char *query_source;
    const char *query_ext_ref;
    uint32_t comp_outcome;
    uint32_t comp_flags;
    lv_err comp_status;
    int comp_evidence;
    int64_t advance_on_send_ns;
    int64_t advance_on_query_ns;
    int64_t advance_on_comp_ns;
    int send_calls;
    int query_calls;
    int comp_calls;
    /* contract-violation toggles (host must fail closed) */
    int bad_struct;
    int bad_flags;
    int bad_receipt;
    int bad_comp_struct;
    uint64_t last_record_id;
    lv_op_id last_op;
} m6ao_adapter;

static inline void m6ao_ev_set(m6ao_adapter *a, const char *text)
{
    size_t n = strlen(text);
    if (n > sizeof(a->ev_data)) {
        n = sizeof(a->ev_data);
    }
    memcpy(a->ev_data, text, n);
    a->ev_len = (uint32_t)n;
}

static inline lv_evidence m6ao_ev_view(const m6ao_adapter *a, uint32_t kind)
{
    lv_evidence e;
    memset(&e, 0, sizeof(e));
    e.kind = kind;
    e.version = 1u;
    e.data = a->ev_data;
    e.len = a->ev_len;
    e.digest = a->ev_len > 0u ? lvmps_fnv1a64(a->ev_data, a->ev_len) : 0u;
    return e;
}

static inline lv_err m6ao_adapter_send(void *ctx,
                                       const lv_outbox_adapter_send_request *req,
                                       lv_outbox_adapter_send_result *out)
{
    m6ao_adapter *a = (m6ao_adapter *)ctx;
    if (a == NULL || req == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    a->send_calls += 1;
    a->last_record_id = req->outbox_record_id;
    a->last_op = req->op;
    if (a->clk != NULL && a->advance_on_send_ns != 0) {
        a->clk->ns = (uint64_t)((int64_t)a->clk->ns + a->advance_on_send_ns);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = a->bad_struct ? (uint32_t)(sizeof(*out) + 4u)
                                     : (uint32_t)sizeof(*out);
    out->flags = a->send_flags |
                 (a->send_receipt
                      ? (uint32_t)LV_OUTBOX_SEND_RESULT_FLAG_RECEIPT_VERIFIED
                      : 0u);
    if (a->bad_flags) {
        out->flags |= UINT32_C(0x80000000);
    }
    out->outcome = a->send_outcome;
    out->status = a->send_status;
    out->reason = a->send_status == LV_OK ? LV_REASON_NONE : LV_REASON_UNKNOWN_OUTCOME;
    if (a->send_receipt) {
        lv_evidence ev = m6ao_ev_view(a, (uint32_t)LV_EVIDENCE_POLICY);
        if (a->bad_receipt) {
            ev.digest ^= 1u;
        }
        out->receipt = ev;
    }
    out->external_ref = a->send_ext_ref;
    return a->send_status;
}

static inline lv_err m6ao_adapter_query(void *ctx,
                                        const lv_outbox_adapter_query_request *req,
                                        lv_outbox_adapter_query_result *out)
{
    m6ao_adapter *a = (m6ao_adapter *)ctx;
    if (a == NULL || req == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    a->query_calls += 1;
    a->last_record_id = req->outbox_record_id;
    a->last_op = req->op;
    if (a->clk != NULL && a->advance_on_query_ns != 0) {
        a->clk->ns = (uint64_t)((int64_t)a->clk->ns + a->advance_on_query_ns);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = a->query_flags;
    if (a->query_evidence) {
        out->flags |= (uint32_t)LV_OUTBOX_QUERY_RESULT_FLAG_EVIDENCE;
    }
    out->outcome = a->query_outcome;
    out->status = a->query_status;
    out->reason = a->query_status == LV_OK ? LV_REASON_NONE : LV_REASON_UNKNOWN_OUTCOME;
    if (a->query_evidence) {
        out->evidence = m6ao_ev_view(a, (uint32_t)LV_EVIDENCE_POLICY);
    }
    out->source = a->query_source != NULL ? a->query_source : "test.query";
    out->external_ref = a->query_ext_ref;
    return a->query_status;
}

static inline lv_err m6ao_adapter_comp(void *ctx,
                                       const lv_outbox_adapter_compensate_request *req,
                                       lv_outbox_adapter_compensate_result *out)
{
    m6ao_adapter *a = (m6ao_adapter *)ctx;
    if (a == NULL || req == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    a->comp_calls += 1;
    a->last_record_id = req->outbox_record_id;
    a->last_op = req->op;
    if (a->clk != NULL && a->advance_on_comp_ns != 0) {
        a->clk->ns = (uint64_t)((int64_t)a->clk->ns + a->advance_on_comp_ns);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = a->bad_comp_struct ? (uint32_t)(sizeof(*out) + 4u)
                                          : (uint32_t)sizeof(*out);
    out->flags = a->comp_flags;
    out->outcome = a->comp_outcome;
    out->status = a->comp_status;
    out->reason = a->comp_status == LV_OK ? LV_REASON_NONE : LV_REASON_UNKNOWN_OUTCOME;
    if (a->comp_evidence) {
        out->evidence = m6ao_ev_view(a, (uint32_t)LV_EVIDENCE_POLICY);
    }
    return a->comp_status;
}

static inline void m6ao_adapter_init(m6ao_adapter *a, m6ao_clock *clk,
                                     const char *id, uint32_t version)
{
    memset(a, 0, sizeof(*a));
    a->ops.api_version = LVMPS_OUTBOX_ADAPTER_API_VERSION;
    a->ops.struct_size = (uint32_t)sizeof(a->ops);
    a->ops.flags = 0u;
    a->ops.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    a->ops.version = version;
    a->ops.caps = (uint32_t)(LV_OUTBOX_ADAPTER_CAP_SEND |
                             LV_OUTBOX_ADAPTER_CAP_QUERY |
                             LV_OUTBOX_ADAPTER_CAP_COMPENSATE |
                             LV_OUTBOX_ADAPTER_CAP_IDEMPOTENT_SCOPE |
                             LV_OUTBOX_ADAPTER_CAP_DEDUP_KEY |
                             LV_OUTBOX_ADAPTER_CAP_RECEIPT_EVIDENCE |
                             LV_OUTBOX_ADAPTER_CAP_EXTERNAL_REF);
    a->ops.id = id;
    a->ops.id_hash = lvmps_fnv1a64(id, strlen(id));
    a->ops.ctx = a;
    a->ops.send = m6ao_adapter_send;
    a->ops.query = m6ao_adapter_query;
    a->ops.compensate = m6ao_adapter_comp;
    a->clk = clk;
    a->send_outcome = (uint32_t)LV_OUTBOX_SEND_ACCEPTED;
    a->send_status = LV_OK;
    a->query_outcome = (uint32_t)LV_OUTBOX_QUERY_EVIDENCE_UNAVAILABLE;
    a->query_status = LV_OK;
    a->comp_outcome = (uint32_t)LV_OUTBOX_COMPENSATE_UNKNOWN;
    a->comp_status = LV_OK;
    a->send_ext_ref = "ext-ref-1";
    a->query_ext_ref = "ext-ref-query";
    a->query_source = "test.query";
    m6ao_ev_set(a, "evidence:test");
}

/* --------------------------------------------------------------- env */

typedef struct m6ao_env {
    const lv_store_ops *sops;
    lv_store *store;
    const lv_faults_ops *fops;
    lv_faults *faults;
    lv_arena *arena;
    uint8_t *arena_buf;
    lv_cell_core *cells;
    const lv_retire_guard_ops *guard;
    void *guard_state;
    lv_outbox *ob;
    m6ao_clock clk;
    lv_cell_id domain;
    lv_cell_id task;
    lv_cell_id instance;
    lv_cell_id adapter_cell;
    uint64_t writer_id;
    uint32_t dur;
    uint32_t store_floor;
    uint32_t store_flags;
    char root[320];
    lv_diag diag;
    uint64_t next_seq;
    int started;
    m6ao_result res;
} m6ao_env;

static inline lv_op_id m6ao_op(m6ao_env *e, uint64_t seq)
{
    lv_op_id op;
    op.issuance_domain = UINT64_C(0x4D36414F51554555);
    op.boot_generation = e->clk.boot;
    op.sequence = seq;
    return op;
}

static inline lv_err m6ao_store_open(m6ao_env *e)
{
    lv_store_open_config cfg;
    lv_diag d;
    memset(&cfg, 0, sizeof(cfg));
    memset(&d, 0, sizeof(d));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.flags = e->store_flags;
    cfg.root_path = e->root;
    cfg.required_durability = e->store_floor;
    return (e->sops != NULL ? e->sops : lvmps_store_ops_v1())->open(&cfg, &e->store, &d);
}

static inline int m6ao_rel_start(m6ao_env *e)
{
    lv_kernel_plugin_env penv;
    lv_retire_guard_config rcfg;
    lv_cell_core_config ccfg;
    lv_cell_spec spec;
    lv_diag d;
    lv_err err;
    uint64_t realm = M6AO_REALM;
    (void)realm;

    memset(e, 0, sizeof(*e));
    e->sops = lvmps_store_ops_v1();
    e->fops = lvmps_faults_ops_v1();
    e->clk.ns = UINT64_C(1000000000);
    e->clk.boot = UINT64_C(0x4D36414F);
    e->store_floor = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    e->dur = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    e->arena_buf = (uint8_t *)aligned_alloc(LVMPS_ARENA_ALIGNMENT,
                                            256u * 1024u);
    if (e->arena_buf == NULL ||
        lvmps_arena_create(e->arena_buf, 256u * 1024u, &e->arena) != LV_OK) {
        printf("arena create failed\n");
        return 0;
    }
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.arena = e->arena;
    ccfg.realm = M6AO_REALM;
    ccfg.max_cells = 16u;
    if (lvmps_cell_core_create(&ccfg, &e->cells) != LV_OK) {
        printf("cell core create failed\n");
        return 0;
    }
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    if (lvmps_cell_core_add(e->cells, &spec, &e->domain) != LV_OK) {
        printf("cell add domain failed\n");
        return 0;
    }
    if (lvmps_cell_core_add(e->cells, &spec, &e->task) != LV_OK) {
        printf("cell add task failed\n");
        return 0;
    }
    if (lvmps_cell_core_add(e->cells, &spec, &e->instance) != LV_OK) {
        printf("cell add instance failed\n");
        return 0;
    }
    memset(&spec, 0, sizeof(spec));
    spec.mode = (uint32_t)LV_MODE_RESTRICTED;
    spec.max_inflight = 4u;
    if (lvmps_cell_core_add(e->cells, &spec, &e->adapter_cell) != LV_OK) {
        printf("cell add adapter failed\n");
        return 0;
    }
    memset(&penv, 0, sizeof(penv));
    penv.api_version = LVMPS_KERNEL_PLUGIN_API_VERSION;
    penv.struct_size = (uint32_t)sizeof(penv);
    penv.arena = e->arena;
    penv.cells = e->cells;
    err = lvmps_retire_guard_service_create(&penv, &e->guard_state, &e->guard);
    if (err != LV_OK) {
        printf("retire guard create failed %u\n", (unsigned)err);
        return 0;
    }
    memset(&rcfg, 0, sizeof(rcfg));
    rcfg.struct_size = (uint32_t)sizeof(rcfg);
    rcfg.arena = e->arena;
    rcfg.cells = e->cells;
    rcfg.max_holds = 64u;
    rcfg.max_holders = 16u;
    memset(&d, 0, sizeof(d));
    if (e->guard->configure(e->guard->ctx, &rcfg, &d) != LV_OK) {
        printf("retire guard configure failed %u %s\n", (unsigned)d.status,
               d.detail == NULL ? "" : d.detail);
        return 0;
    }
    return 1;
}

static inline lv_err m6ao_open_faults(m6ao_env *e)
{
    lv_faults_config cfg;
    lv_fault_report_policy pol;
    lv_diag d;
    memset(&cfg, 0, sizeof(cfg));
    memset(&pol, 0, sizeof(pol));
    memset(&d, 0, sizeof(d));
    pol.struct_size = (uint32_t)sizeof(pol);
    pol.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    pol.batch_limit = 32u;
    pol.max_pending = 128u;
    pol.max_retries = 1u;
    pol.reserved_slots = 8u;
    pol.deadline = (lv_mono_time){0u, 0u};
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->arena;
    cfg.store = e->sops;
    cfg.store_handle = e->store;
    cfg.writer_id = UINT64_C(0xFA17000000000000) | (e->clk.boot & 0xFFFFu);
    cfg.max_facts = 256u;
    cfg.max_audits = 2048u;
    cfg.max_pending_reports = 128u;
    cfg.report_policy = pol;
    cfg.clock = m6ao_clock_fn;
    cfg.clock_ctx = &e->clk;
    return e->fops->open(e->fops->ctx, &cfg, &e->faults, &d);
}

static inline lv_err m6ao_open_outbox(m6ao_env *e)
{
    lv_outbox_config cfg;
    lv_diag d;
    memset(&cfg, 0, sizeof(cfg));
    memset(&d, 0, sizeof(d));
    cfg.struct_size = (uint32_t)sizeof(cfg);
    cfg.arena = e->arena;
    cfg.store = e->sops;
    cfg.store_handle = e->store;
    cfg.faults = e->fops;
    cfg.faults_handle = e->faults;
    cfg.retire = e->guard;
    cfg.writer_id = UINT64_C(0x4F17000000000000) | (e->clk.boot & 0xFFFFu);
    e->writer_id = cfg.writer_id;
    cfg.max_records = 64u;
    cfg.max_adapters = M6AO_MAX_ADAPTERS;
    cfg.default_required_durability = e->dur;
    cfg.clock = m6ao_clock_fn;
    cfg.clock_ctx = &e->clk;
    return lvmps_outbox_ops_v1()->open(NULL, &cfg, &e->ob, &d);
}

static inline int m6ao_start(m6ao_env *e, const char *tag)
{
    static unsigned counter = 0u;
    lv_err err;
    if (!m6ao_rel_start(e)) {
        return 0;
    }
    counter += 1u;
    (void)snprintf(e->root, sizeof(e->root),
                   "/var/tmp/lv-mps-m6ao-%ld-%u-%s", (long)getpid(), counter,
                   tag == NULL ? "t" : tag);
    err = m6ao_store_open(e);
    if (err != LV_OK) {
        printf("store open failed: %u\n", (unsigned)err);
        return 0;
    }
    err = m6ao_open_faults(e);
    if (err != LV_OK) {
        printf("faults open failed: %u\n", (unsigned)err);
        return 0;
    }
    err = m6ao_open_outbox(e);
    if (err != LV_OK) {
        printf("outbox open failed: %u\n", (unsigned)err);
        return 0;
    }
    e->started = 1;
    return 1;
}

static inline void m6ao_close_outbox(m6ao_env *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->ob != NULL) {
        (void)lvmps_outbox_ops_v1()->close(e->ob, &d);
        e->ob = NULL;
    }
}

static inline void m6ao_close_faults(m6ao_env *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->faults != NULL) {
        (void)e->fops->close(e->faults, &d);
        e->faults = NULL;
    }
}

static inline void m6ao_close_store(m6ao_env *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->store != NULL) {
        (void)e->sops->close(e->store, &d);
        e->store = NULL;
    }
}

static inline int m6ao_reopen(m6ao_env *e)
{
    lv_err err;
    m6ao_close_outbox(e);
    m6ao_close_faults(e);
    m6ao_close_store(e);
    err = m6ao_store_open(e);
    if (err != LV_OK) {
        printf("reopen store failed: %u\n", (unsigned)err);
        return 0;
    }
    err = m6ao_open_faults(e);
    if (err != LV_OK) {
        printf("reopen faults failed: %u\n", (unsigned)err);
        return 0;
    }
    err = m6ao_open_outbox(e);
    if (err != LV_OK) {
        printf("reopen outbox failed: %u\n", (unsigned)err);
        return 0;
    }
    return 1;
}

static inline void m6ao_stop(m6ao_env *e)
{
    m6ao_close_outbox(e);
    m6ao_close_faults(e);
    m6ao_close_store(e);
    if (e->guard_state != NULL) {
        (void)lvmps_retire_guard_service_destroy(e->guard_state);
        e->guard_state = NULL;
    }
    if (e->root[0] != '\0') {
        lvmps_store_rm_rf(e->root);
        e->root[0] = '\0';
    }
    free(e->arena_buf);
    e->arena_buf = NULL;
    e->cells = NULL;
    e->arena = NULL;
}

/* ------------------------------------------------------------ builders */

static inline void m6ao_submit_init(m6ao_env *e, m6ao_adapter *a,
                                    lv_outbox_submit_request *r, uint64_t seq)
{
    static const uint8_t authz[] = "authz:grant:test";
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->flags = (uint32_t)LV_OUTBOX_SUBMIT_FLAG_ALLOWED_EFFECT;
    r->op = m6ao_op(e, seq);
    r->contribution_id = UINT64_C(0xC000000000000000) + seq;
    r->fault_id = 0u;
    r->domain = e->domain;
    r->task = e->task;
    r->instance = e->instance;
    r->execution_generation = 7u;
    r->target_ref = M6AO_TARGET;
    r->target_generation = 2u;
    r->expected_version = 3u;
    r->payload.ptr = (const uint8_t *)"payload:test";
    r->payload.len = 12u;
    r->payload_codec = 1u;
    r->input_version = 4u;
    r->idempotency_scope = M6AO_SCOPE;
    r->dedup_key = (seq % 2u) == 0u ? "dedup:even" : "dedup:odd";
    r->idempotent = 1u;
    r->queryable = 1u;
    r->disposal_ref = 0xD150000000000000u + seq;
    r->compensation_ref = 0xC050000000000000u + seq;
    r->auth_ref = 0xA070000000000000u + seq;
    r->responsible = M6AO_OWNER;
    r->adapter_id = a->ops.id;
    r->adapter_id_hash = a->ops.id_hash;
    r->adapter_version = a->ops.version;
    r->max_attempts = 3u;
    r->deadline = (lv_mono_time){0u, 0u};
    r->response_deadline = (lv_mono_time){0u, 0u};
    r->now = (lv_mono_time){e->clk.ns, e->clk.boot};
    r->required_durability = e->dur;
    r->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    r->evidence.version = 1u;
    r->evidence.data = authz;
    r->evidence.len = sizeof(authz) - 1u;
    r->evidence.digest = lvmps_fnv1a64(authz, sizeof(authz) - 1u);
}

static inline lv_err m6ao_register(m6ao_env *e, m6ao_adapter *a, int builtin,
                                   lv_outbox_adapter_info *info)
{
    lv_outbox_adapter_reg reg;
    lv_outbox_adapter_info tmp;
    lv_diag d;
    memset(&reg, 0, sizeof(reg));
    memset(&d, 0, sizeof(d));
    reg.struct_size = (uint32_t)sizeof(reg);
    reg.ops = &a->ops;
    if (builtin) {
        reg.flags = (uint32_t)LV_OUTBOX_ADAPTER_REG_FLAG_BUILTIN;
    } else {
        reg.load_id = a->ops.id_hash ^ UINT64_C(0x1100110011);
        if (reg.load_id == 0u) {
            reg.load_id = 1u;
        }
        reg.cell = e->adapter_cell;
    }
    return lvmps_outbox_ops_v1()->register_adapter(
        e->ob, &reg, info != NULL ? info : &tmp, &d);
}

static inline void m6ao_unregister(m6ao_env *e, m6ao_adapter *a)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    (void)lvmps_outbox_ops_v1()->unregister_adapter(e->ob, a->ops.id_hash,
                                                     a->ops.version, &d);
}

static inline void m6ao_arm_req(m6ao_env *e, const lv_outbox_record *rec,
                                uint64_t exec_gen, uint64_t seq,
                                lv_outbox_arm_request *r)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->op = rec != NULL ? rec->op : m6ao_op(e, seq);
    r->record_id = rec != NULL ? rec->record_id : 0u;
    r->expected_record_generation = rec != NULL ? rec->record_generation : 0u;
    r->execution_generation = exec_gen;
    r->now = (lv_mono_time){e->clk.ns, e->clk.boot};
    r->required_durability = e->dur;
}

static inline void m6ao_send_req(m6ao_env *e, const lv_outbox_record *rec,
                                 uint64_t exec_gen, uint64_t claim_id,
                                 lv_outbox_send_request *r)
{
    static const uint8_t authz[] = "authz:grant:send";
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->record_id = rec->record_id;
    r->op = rec->op;
    r->expected_record_generation = rec->record_generation;
    r->execution_generation = exec_gen;
    r->send_claim_id = claim_id;
    r->now = (lv_mono_time){e->clk.ns, e->clk.boot};
    r->deadline = (lv_mono_time){0u, 0u};
    r->budget_steps = 16u;
    r->required_durability = e->dur;
    r->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    r->evidence.version = 1u;
    r->evidence.data = authz;
    r->evidence.len = sizeof(authz) - 1u;
    r->evidence.digest = lvmps_fnv1a64(authz, sizeof(authz) - 1u);
}

static inline void m6ao_query_req(m6ao_env *e, const lv_outbox_record *rec,
                                  lv_outbox_query_request *r)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->record_id = rec->record_id;
    r->op = rec->op;
    r->expected_record_generation = rec->record_generation;
    r->requester_id_hash = lvmps_fnv1a64(M6AO_OWNER, strlen(M6AO_OWNER));
    r->now = (lv_mono_time){e->clk.ns, e->clk.boot};
    r->deadline = (lv_mono_time){0u, 0u};
    r->budget_steps = 16u;
    r->required_durability = e->dur;
}

static inline void m6ao_retry_req(m6ao_env *e, const lv_outbox_record *rec,
                                  uint64_t exec_gen, uint64_t auth_ref,
                                  const char *requester,
                                  lv_outbox_retry_request *r)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->record_id = rec->record_id;
    r->op = rec->op;
    r->expected_record_generation = rec->record_generation;
    r->execution_generation = exec_gen;
    r->auth_ref = auth_ref;
    r->requester_id_hash = requester != NULL
                               ? lvmps_fnv1a64(requester, strlen(requester))
                               : 0u;
    r->now = (lv_mono_time){e->clk.ns, e->clk.boot};
    r->deadline = (lv_mono_time){0u, 0u};
    r->budget_steps = 16u;
    r->required_durability = e->dur;
}

static inline void m6ao_comp_req(m6ao_env *e, const lv_outbox_record *rec,
                                 uint64_t exec_gen, uint64_t auth_ref,
                                 const char *requester,
                                 lv_outbox_compensate_request *r)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->record_id = rec->record_id;
    r->op = rec->op;
    r->expected_record_generation = rec->record_generation;
    r->execution_generation = exec_gen;
    r->auth_ref = auth_ref;
    r->requester_id_hash = lvmps_fnv1a64(requester, strlen(requester));
    r->now = (lv_mono_time){e->clk.ns, e->clk.boot};
    r->deadline = (lv_mono_time){0u, 0u};
    r->budget_steps = 16u;
    r->required_durability = e->dur;
}

/* Convenience: submit a fresh record. */
static inline lv_err m6ao_submit(m6ao_env *e, m6ao_adapter *a, uint64_t seq,
                                 lv_outbox_record *out)
{
    lv_outbox_submit_request r;
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    m6ao_submit_init(e, a, &r, seq);
    memset(out, 0, sizeof(*out));
    err = lvmps_outbox_ops_v1()->submit(e->ob, &r, out, &d);
    e->diag = d;
    return err;
}

static inline lv_err m6ao_arm(m6ao_env *e, const lv_outbox_record *rec,
                              uint64_t exec_gen, lv_outbox_record *out)
{
    lv_outbox_arm_request r;
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    m6ao_arm_req(e, rec, exec_gen, 0u, &r);
    memset(out, 0, sizeof(*out));
    err = lvmps_outbox_ops_v1()->arm(e->ob, &r, out, &d);
    e->diag = d;
    return err;
}

static inline lv_err m6ao_send(m6ao_env *e, const lv_outbox_record *rec,
                               uint64_t exec_gen, uint64_t claim_id,
                               lv_outbox_send_result *res)
{
    lv_outbox_send_request r;
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    m6ao_send_req(e, rec, exec_gen, claim_id, &r);
    memset(res, 0, sizeof(*res));
    res->struct_size = (uint32_t)sizeof(*res);
    err = lvmps_outbox_ops_v1()->send(e->ob, &r, res, &d);
    e->diag = d;
    return err;
}

static inline lv_err m6ao_query(m6ao_env *e, const lv_outbox_record *rec,
                                lv_outbox_query_result *res)
{
    lv_outbox_query_request r;
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    m6ao_query_req(e, rec, &r);
    memset(res, 0, sizeof(*res));
    res->struct_size = (uint32_t)sizeof(*res);
    err = lvmps_outbox_ops_v1()->query(e->ob, &r, res, &d);
    e->diag = d;
    return err;
}

static inline lv_err m6ao_get(m6ao_env *e, uint64_t record_id, lv_op_id op,
                              lv_outbox_record *out)
{
    lv_diag d;
    lv_err err;
    memset(&d, 0, sizeof(d));
    memset(out, 0, sizeof(*out));
    err = lvmps_outbox_ops_v1()->get_record(e->ob, record_id, op, out, &d);
    e->diag = d;
    return err;
}

static inline uint64_t m6ao_fact_count(m6ao_env *e)
{
    uint32_t n = 0u;
    if (e->faults == NULL || e->fops->count_facts == NULL) {
        return 0u;
    }
    (void)e->fops->count_facts(e->faults, &n);
    return n;
}

static inline lv_err m6ao_last_fact(m6ao_env *e, lv_fault_fact *out)
{
    uint32_t n = 0u;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (e->fops->count_facts(e->faults, &n) != LV_OK || n == 0u) {
        return LV_E_NOT_READY;
    }
    return e->fops->get_fact(e->faults, n - 1u, out, &d);
}

#endif /* M6A_OUTBOX_TEST_UTIL_H */

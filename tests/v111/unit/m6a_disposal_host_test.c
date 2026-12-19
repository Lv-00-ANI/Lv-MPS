/* M6a unit test: post-block disposal plugin host. */
#include <lvmps/kernel/disposal.h>
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const lv_faults_ops *lvmps_faults_ops_v1(void);
extern const lv_disposal_host_ops *lvmps_disposal_host_ops_v1(void);

static int g_pass = 0;
static int g_fail = 0;
static void check(const char *name, int cond, const char *msg)
{
    if (cond) {
        g_pass++;
        printf("PASS %s\n", name);
    } else {
        g_fail++;
        printf("FAIL %s: %s\n", name, msg);
    }
}

static int g_ns = 1000;
static lv_err fake_clock(void *ctx, lv_mono_time *out)
{
    (void)ctx;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    out->ns = (uint64_t)g_ns;
    out->boot_generation = 1u;
    return LV_OK;
}

static lv_cell_id cell(uint64_t i)
{
    lv_cell_id c;
    c.realm = 0xC3u;
    c.instance = i;
    c.generation = 1u;
    return c;
}

static lv_op_id op(uint64_t seq)
{
    lv_op_id o;
    o.issuance_domain = 5u;
    o.boot_generation = 1u;
    o.sequence = seq;
    return o;
}

typedef struct hstore {
    lv_binding_record recs[8];
    uint32_t n;
    int fail;
    int calls;
    uint64_t seq;
} hstore;

static int key_eq(const lv_binding_key *a, const lv_binding_key *b)
{
    return memcmp(a, b, sizeof(*a)) == 0;
}

static lv_err hs_append_log(lv_store *store, const lv_store_log_append *spec,
                            lv_store_log_append_result *out, lv_diag *diag)
{
    hstore *ts = (hstore *)store;
    (void)diag;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    ts->calls++;
    ts->seq++;
    out->outcome = (uint32_t)LV_STORE_OUTCOME_COMPLETED;
    out->achieved_durability = spec->required_durability;
    out->persisted = 1u;
    out->sequence = ts->seq;
    out->writer_id = spec->writer_id;
    return LV_OK;
}

static lv_err hs_get_binding(lv_store *store, uint32_t kind,
                             const lv_binding_key *key,
                             const char *structure_commit,
                             const lv_mono_time *now, lv_binding_state *out_state,
                             lv_binding_record *out, lv_diag *diag)
{
    hstore *ts = (hstore *)store;
    uint32_t i;
    (void)structure_commit;
    *out_state = (lv_binding_state)0;
    memset(out, 0, sizeof(*out));
    if (ts->fail != 0) {
        if (diag != NULL) {
            memset(diag, 0, sizeof(*diag));
            diag->status = LV_E_NOT_READY;
            diag->reason = LV_REASON_NOT_READY;
            diag->detail = "store.unavailable";
        }
        return LV_E_NOT_READY;
    }
    for (i = 0u; i < ts->n; ++i) {
        if (ts->recs[i].kind == kind && key_eq(&ts->recs[i].key, key)) {
            lv_binding_validation val;
            lv_diag vd;
            memset(&val, 0, sizeof(val));
            memset(&vd, 0, sizeof(vd));
            if (ts->recs[i].record_generation == 0u) {
                *out_state = (lv_binding_state)LV_BINDING_STATE_CORRUPT;
                if (diag != NULL) {
                    memset(diag, 0, sizeof(*diag));
                    diag->status = LV_E_TYPE_MISMATCH;
                    diag->reason = LV_REASON_TYPE_MISMATCH;
                    diag->detail = "binding.corrupt";
                }
                return LV_E_TYPE_MISMATCH;
            }
            *out = ts->recs[i];
            if (lvmps_binding_validate(&ts->recs[i], now, &val, &vd) != LV_OK) {
                *out_state = (lv_binding_state)LV_BINDING_STATE_CORRUPT;
                if (diag != NULL) {
                    memset(diag, 0, sizeof(*diag));
                    diag->status = LV_E_TYPE_MISMATCH;
                    diag->reason = LV_REASON_TYPE_MISMATCH;
                    diag->detail = "binding.corrupt";
                }
                return LV_E_TYPE_MISMATCH;
            }
            *out_state = val.state;
            if (val.state == (uint32_t)LV_BINDING_STATE_ACTIVE) {
                return LV_OK;
            }
            if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
                if (diag != NULL) {
                    memset(diag, 0, sizeof(*diag));
                    diag->status = LV_E_LEASE_EXPIRED;
                    diag->reason = LV_REASON_LEASE_EXPIRED;
                    diag->detail = "binding.expired";
                }
                return LV_E_LEASE_EXPIRED;
            }
            if (diag != NULL) {
                memset(diag, 0, sizeof(*diag));
                diag->status = LV_E_OUT_OF_SCOPE;
                diag->reason = LV_REASON_OUT_OF_SCOPE;
                diag->detail = "binding.revoked";
            }
            return LV_E_OUT_OF_SCOPE;
        }
    }
    *out_state = (lv_binding_state)LV_BINDING_STATE_ABSENT;
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_E_NOT_READY;
        diag->reason = LV_REASON_NOT_READY;
        diag->detail = "binding.absent";
    }
    return LV_E_NOT_READY;
}

static const lv_store_ops g_store_ops = {
    .api_version = LVMPS_STORE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_store_ops),
    .append_log = hs_append_log,
    .get_binding = hs_get_binding
};

typedef struct hretire {
    int fail;
    uint64_t holds;
    uint64_t releases;
    uint64_t next_id;
} hretire;

static lv_err hr_hold(void *ctx, const lv_retire_hold *spec,
                      lv_retire_hold *out, lv_diag *diag)
{
    hretire *r = (hretire *)ctx;
    (void)diag;
    if (r->fail != 0) {
        return LV_E_NOT_READY;
    }
    r->holds++;
    r->next_id++;
    if (out != NULL) {
        *out = *spec;
        out->hold_id = r->next_id;
    }
    return LV_OK;
}

static lv_err hr_release(void *ctx, uint64_t hold_id, lv_diag *diag)
{
    hretire *r = (hretire *)ctx;
    (void)hold_id;
    (void)diag;
    r->releases++;
    return LV_OK;
}

static lv_retire_guard_ops g_retire_ops = {
    .api_version = LVMPS_RETIRE_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_retire_guard_ops),
    .hold = hr_hold,
    .release = hr_release
};

typedef struct pctx {
    int mode;
    int calls;
    int fail_until;
    uint32_t last_action;
    uint64_t last_fault;
    uint32_t last_phase;
    uint32_t last_category;
    uint32_t last_default;
    lv_disposal_host *host;
    lv_disposal_host_ops *hops_unused;
    lv_err reenter_err;
    uint64_t reenter_fault;
} pctx;

static const lv_disposal_host_ops *g_host_ops = NULL;

static lv_err p_ext(void *ctx, const lv_disposal_ext_request *req,
                    lv_disposal_ext_result *out)
{
    pctx *p = (pctx *)ctx;
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    p->calls++;
    p->last_action = req->default_action;
    p->last_fault = req->fault_id;
    p->last_phase = req->phase;
    p->last_category = req->category;
    p->last_default = req->default_action;
    if (p->mode == 9 && p->host != NULL) {
        lv_disposal_host_request rq;
        lv_disposal_host_result rr;
        lv_diag dd;
        memset(&rq, 0, sizeof(rq));
        memset(&rr, 0, sizeof(rr));
        memset(&dd, 0, sizeof(dd));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = req->fault_id;
        p->reenter_fault = req->fault_id;
        p->reenter_err = g_host_ops->handle(p->host, &rq, &rr, &dd);
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_REPORT;
        out->status = LV_OK;
        return LV_OK;
    }
    if (p->mode == 8) {
        g_ns += 1000;
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_REPORT;
        out->status = LV_OK;
        return LV_OK;
    }
    if (p->mode == 2) {
        out->outcome = (uint32_t)LV_DISPOSAL_DEFERRED;
        out->status = LV_OK;
        return LV_OK;
    }
    if (p->mode == 3 || p->calls <= p->fail_until) {
        out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
        out->flags = (uint32_t)LV_DISPOSAL_RESULT_FLAG_RETRYABLE;
        out->status = LV_E_NOT_READY;
        return LV_E_NOT_READY;
    }
    if (p->mode == 4) {
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_BLOCK;
        out->status = LV_OK;
        return LV_OK;
    }
    if (p->mode == 5) {
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_ISOLATE;
        out->status = LV_OK;
        out->evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
        out->evidence.version = 1u;
        out->evidence.data = (const uint8_t *)"isolate";
        out->evidence.len = 7u;
        return LV_OK;
    }
    if (p->mode == 6) {
        out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
        out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_REPORT;
        out->status = LV_E_INTERNAL;
        return LV_E_INTERNAL;
    }
    out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
    out->action = (uint32_t)LVMPS_DISPOSAL_ACTION_REPORT;
    out->status = LV_OK;
    return LV_OK;
}

static lv_disposal_ext_ops g_ext_ops = {
    .api_version = LVMPS_DISPOSAL_EXT_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_disposal_ext_ops),
    .flags = 0u,
    .version = 3u,
    .path_class = (uint32_t)LV_DISPOSAL_FAST,
    .categories = (uint32_t)LVMPS_DISPOSAL_CATEGORY_CHECK_REJECT,
    .max_retries = 2u,
    .plugin_id = "test.disposal.ext",
    .plugin_id_hash = UINT64_C(0),
    .ctx = NULL,
    .dispose_ext = p_ext
};

static lv_err p_v1(void *ctx, const lv_disposal_request *req,
                   lv_disposal_result *out)
{
    pctx *p = (pctx *)ctx;
    memset(out, 0, sizeof(*out));
    p->calls++;
    p->last_fault = req->fault_ref;
    p->last_phase = req->phase;
    p->last_category = req->categories;
    if (p->mode == 3) {
        out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
        out->flags = (uint32_t)LV_DISPOSAL_RESULT_FLAG_RETRYABLE;
        out->status = LV_E_NOT_READY;
        return LV_E_NOT_READY;
    }
    out->outcome = (uint32_t)LV_DISPOSAL_HANDLED;
    out->status = LV_OK;
    out->verdict = LV_TRI_LEGAL;
    return LV_OK;
}

static lv_disposal_ops g_v1_ops;

static lv_err resolve_provider(void *ctx, const lv_binding_record *binding,
                               const lv_disposal_ops **out_v1,
                               const lv_disposal_ext_ops **out_ext,
                               uint64_t *out_load_id, lv_cell_id *out_cell,
                               lv_diag *diag)
{
    pctx *p = (pctx *)ctx;
    (void)binding;
    (void)diag;
    *out_v1 = NULL;
    *out_ext = NULL;
    *out_load_id = 42u;
    *out_cell = cell(99u);
    if (p->mode == 10) {
        *out_v1 = &g_v1_ops;
    } else if (p->mode == 11) {
        *out_ext = NULL;
        *out_v1 = NULL;
        return LV_E_NOT_READY;
    } else {
        *out_ext = &g_ext_ops;
    }
    return LV_OK;
}

typedef struct henv {
    lv_arena *arena;
    hstore hs;
    hretire hr;
    lv_faults *faults;
    lv_disposal_host *host;
    pctx pc;
    lv_fault_fact f;
    uint8_t evdata[4];
} henv;

static lv_err henv_open(henv *e, int with_retire, uint64_t timeout_ns)
{
    static _Alignas(64) uint8_t arena_mem[4u << 20];
    lv_faults_config fcfg;
    lv_disposal_host_config hcfg;
    lv_diag d;
    lv_err err;
    memset(e, 0, sizeof(*e));
    memset(&d, 0, sizeof(d));
    if (lvmps_arena_create(arena_mem, sizeof(arena_mem), &e->arena) != LV_OK) {
        return LV_E_INTERNAL;
    }
    e->evdata[0] = 1u;
    e->evdata[1] = 2u;
    e->evdata[2] = 3u;
    e->evdata[3] = 4u;
    memset(&fcfg, 0, sizeof(fcfg));
    fcfg.struct_size = (uint32_t)sizeof(fcfg);
    fcfg.arena = e->arena;
    fcfg.store = &g_store_ops;
    fcfg.store_handle = (lv_store *)&e->hs;
    fcfg.writer_id = 21u;
    fcfg.max_facts = 64u;
    fcfg.max_audits = 512u;
    fcfg.max_pending_reports = 8u;
    fcfg.report_policy.struct_size = (uint32_t)sizeof(fcfg.report_policy);
    fcfg.report_policy.required_durability = (uint32_t)LV_AT1_ATOMIC_REPLACE;
    fcfg.report_policy.batch_limit = 8u;
    fcfg.report_policy.max_pending = 8u;
    fcfg.report_policy.max_retries = 2u;
    fcfg.clock = fake_clock;
    err = lvmps_faults_ops_v1()->open(NULL, &fcfg, &e->faults, &d);
    if (err != LV_OK) {
        return err;
    }
    memset(&hcfg, 0, sizeof(hcfg));
    hcfg.struct_size = (uint32_t)sizeof(hcfg);
    hcfg.arena = e->arena;
    hcfg.faults = lvmps_faults_ops_v1();
    hcfg.faults_handle = e->faults;
    hcfg.store = &g_store_ops;
    hcfg.store_handle = (lv_store *)&e->hs;
    g_retire_ops.ctx = &e->hr;
    hcfg.retire = with_retire != 0 ? &g_retire_ops : NULL;
    hcfg.resolve_provider = resolve_provider;
    hcfg.resolve_ctx = &e->pc;
    hcfg.host_id_hash = 0xAA55u;
    hcfg.default_timeout_ns = timeout_ns;
    hcfg.default_budget_steps = 50u;
    hcfg.max_attempts_cap = 4u;
    hcfg.clock = fake_clock;
    e->pc.host = NULL;
    err = lvmps_disposal_host_ops_v1()->open(NULL, &hcfg, &e->host, &d);
    if (err != LV_OK) {
        return err;
    }
    e->pc.host = e->host;
    g_ext_ops.ctx = &e->pc;
    g_v1_ops.ctx = &e->pc;
    return LV_OK;
}

static void henv_close(henv *e)
{
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (e->host != NULL) {
        lvmps_disposal_host_ops_v1()->close(e->host, &d);
    }
    if (e->faults != NULL) {
        lvmps_faults_ops_v1()->close(e->faults, &d);
    }
}

static lv_fault_fact mk_fact(uint64_t subj, uint64_t seq, uint32_t cat,
                             uint32_t phase)
{
    lv_fault_fact f;
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    f.mode = (uint32_t)LV_MODE_RESTRICTED;
    f.phase = phase;
    f.reason = LV_REASON_OUT_OF_SCOPE;
    f.category = cat;
    f.effect_state = phase == (uint32_t)LV_FAULT_PHASE_BLOCKED
                         ? (uint32_t)LV_FAULT_EFFECT_NO
                         : (phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN
                                ? (uint32_t)LV_FAULT_EFFECT_UNKNOWN
                                : (uint32_t)LV_FAULT_EFFECT_OCCURRED);
    if (phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
        phase == (uint32_t)LV_FAULT_PHASE_BYPASS) {
        f.flags = (uint32_t)LV_FAULT_FACT_FLAG_BYPASS;
    }
    f.subject = cell(subj);
    f.domain = cell(2u);
    f.task = cell(3u);
    f.execution_generation = 1u;
    f.op = op(seq);
    if (phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
        phase == (uint32_t)LV_FAULT_PHASE_BYPASS) {
        f.default_action = (uint32_t)LV_FAULT_ACTION_ISOLATE;
    } else if (phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN) {
        f.default_action = (uint32_t)LV_FAULT_ACTION_PENDING;
    } else if (cat == (uint32_t)LV_FAULT_CAT_CHECK_REJECT) {
        f.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    } else if (cat == (uint32_t)LV_FAULT_CAT_AUTH_UNAVAILABLE) {
        f.default_action = (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED;
    } else if (cat == (uint32_t)LV_FAULT_CAT_CONSTRAINT) {
        f.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    } else {
        f.default_action = (uint32_t)LV_FAULT_ACTION_BLOCK;
    }
    f.actual_action = f.default_action;
    f.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    f.evidence.version = 1u;
    f.evidence.data = (const uint8_t *)"abcd";
    f.evidence.len = 4u;
    f.detail = "host.test.fault";
    return f;
}

static lv_err emit_fact(henv *e, uint32_t cat, uint32_t phase, uint64_t subj,
                        lv_fault_fact *out)
{
    lv_fault_fact f = mk_fact(subj, subj, cat, phase);
    lv_diag d;
    memset(&d, 0, sizeof(d));
    return lvmps_faults_ops_v1()->emit(e->faults, &f, out, &d);
}

static void mk_plugin_binding(lv_binding_record *r, lv_cell_id c,
                              uint64_t version, uint64_t idhash,
                              uint32_t path)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r->key.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    r->key.realm = c.realm;
    r->key.domain = cell(2u).instance;
    r->key.cell = c;
    r->record_generation = 1u;
    r->u.disposal.disposal_kind = (uint32_t)LV_BINDING_DISPOSAL_PLUGIN;
    r->u.disposal.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.disposal.provider_path_class = path;
    r->u.disposal.provider_api_version = LVMPS_DISPOSAL_API_VERSION;
    r->u.disposal.provider_version = (uint32_t)version;
    r->u.disposal.provider_id_hash = idhash;
    r->u.disposal.issuer_id_hash = 0x12345u;
    r->content_hash = lvmps_binding_content_hash(r);
}

static void mk_default_binding(lv_binding_record *r, lv_cell_id c)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r->key.scope = (uint32_t)LV_BINDING_SCOPE_CELL;
    r->key.realm = c.realm;
    r->key.domain = cell(2u).instance;
    r->key.cell = c;
    r->record_generation = 1u;
    r->u.disposal.disposal_kind =
        (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r->u.disposal.authority = (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER;
    r->u.disposal.issuer_id_hash = 0x12345u;
    r->content_hash = lvmps_binding_content_hash(r);
}

static void mk_kernel_binding(lv_binding_record *r, lv_fault_fact *f)
{
    memset(r, 0, sizeof(*r));
    r->struct_size = (uint32_t)sizeof(*r);
    r->kind = (uint32_t)LV_BINDING_KIND_DISPOSAL_BINDING;
    r->record_version = LVMPS_BINDING_RECORD_VERSION_V1;
    r->flags = (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL;
    r->key.scope = (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT;
    r->key.realm = f->domain.realm;
    r->key.component_id_hash = f->component_id_hash;
    r->key.component_version = f->component_version;
    r->record_generation = 1u;
    r->u.disposal.disposal_kind =
        (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT;
    r->u.disposal.authority = (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH;
    r->u.disposal.issuer_id_hash = 0x12345u;
    r->content_hash = lvmps_binding_content_hash(r);
}

static uint32_t host_audit_count(henv *e, uint64_t fid, uint32_t kind)
{
    lv_fault_audit_record arr[64];
    uint32_t n = 0u;
    uint32_t i;
    uint32_t c = 0u;
    lv_diag d;
    memset(&d, 0, sizeof(d));
    if (lvmps_faults_ops_v1()->list_audit(e->faults, fid, arr, 64u, &n,
                                          &d) != LV_OK) {
        return 0u;
    }
    for (i = 0u; i < n; ++i) {
        if (arr[i].kind == kind) {
            c++;
        }
    }
    return c;
}

int main(void)
{
    henv e;
    lv_diag d;
    lv_err err;
    lv_disposal_host_request rq;
    lv_disposal_host_result hr;
    lv_fault_fact f1;
    lv_fault_fact f2;
    uint64_t ext_hash = lvmps_fnv1a64("test.disposal.ext", 17u);
    uint64_t v1_hash = lvmps_fnv1a64("test.disposal.v1", 16u);
    lv_binding_record rec;

    memset(&d, 0, sizeof(d));
    memset(&g_v1_ops, 0, sizeof(g_v1_ops));
    g_v1_ops.api_version = LVMPS_DISPOSAL_API_VERSION;
    g_v1_ops.path_class = (uint32_t)LV_DISPOSAL_FAST;
    g_v1_ops.version = 3u;
    g_v1_ops.plugin_id = "test.disposal.v1";
    g_v1_ops.plugin_id_hash = v1_hash;
    g_v1_ops.categories = (uint32_t)LVMPS_DISPOSAL_CATEGORY_CHECK_REJECT;
    g_v1_ops.max_retries = 0u;
    g_v1_ops.dispose = p_v1;
    g_ext_ops.plugin_id_hash = ext_hash;
    g_ext_ops.categories = (uint32_t)LVMPS_DISPOSAL_CATEGORY_CHECK_REJECT |
                           (uint32_t)LVMPS_DISPOSAL_CATEGORY_BYPASS;
    g_host_ops = lvmps_disposal_host_ops_v1();
    if (henv_open(&e, 1, 5000u) != LV_OK) {
        printf("host env open failed\n");
        return 1;
    }
    err = emit_fact(&e, (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
                    (uint32_t)LV_FAULT_PHASE_BLOCKED, 10u, &f1);
    check("emit fault for host", err == LV_OK && f1.fault_id == 1u,
          "emit failed");
    /* unknown fault -> rejected before any plugin call */
    memset(&rq, 0, sizeof(rq));
    rq.struct_size = (uint32_t)sizeof(rq);
    rq.fault_id = 999u;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("handle unknown fault -> fault_unknown, zero call",
          err == LV_E_STALE_HANDLE && d.detail != NULL &&
              strcmp(d.detail, "disposal.fault_unknown") == 0 &&
              e.pc.calls == 0,
          "unknown fault accepted");
    /* no binding -> default + BINDING_ABSENT, no followup */
    rq.fault_id = f1.fault_id;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("absent binding -> default applied, BINDING_ABSENT, no followup",
          err == LV_OK && hr.original_blocked == 1u &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_DEFAULT_APPLIED) != 0u &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_ABSENT) != 0u &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED) != 0u &&
              hr.default_applied == 1u && hr.default_action ==
                  (uint32_t)LV_FAULT_ACTION_BLOCK &&
              hr.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
              hr.outcome == (uint32_t)LV_DISPOSAL_HANDLED && hr.attempts == 0u &&
              hr.followup_fault_id == 0u && hr.fallback_used == 0u &&
              hr.binding_state == (uint32_t)LV_BINDING_STATE_ABSENT &&
              e.pc.calls == 0 &&
              host_audit_count(&e, f1.fault_id,
                               (uint32_t)LV_FAULT_AUDIT_DEFAULT_DISPOSITION) == 1u,
          "absent binding path wrong");
    {
        lv_fault_fact_stats st;
        memset(&st, 0, sizeof(st));
        (void)lvmps_faults_ops_v1()->stats(e.faults, &st, &d);
        check("default path emitted no followup fact", st.emitted == 1u,
              "unexpected followup");
    }
    /* explicit kernel-default binding */
    mk_default_binding(&rec, cell(10u));
    e.hs.n = 0u;
    e.hs.recs[e.hs.n++] = rec;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("explicit kernel-default binding -> EXPLICIT_DEFAULT recorded",
          err == LV_OK &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_EXPLICIT_DEFAULT) != 0u &&
              hr.default_applied == 1u && hr.attempts == 0u &&
              hr.binding_kind ==
                  (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT &&
              hr.binding_hash == rec.content_hash &&
              hr.binding_generation == 1u,
          "explicit default path wrong");
    /* get_binding read-only */
    {
        lv_binding_validation val;
        lv_binding_record out;
        memset(&val, 0, sizeof(val));
        memset(&out, 0, sizeof(out));
        err = lvmps_disposal_host_ops_v1()->get_binding(e.host, f1.fault_id,
            NULL, &val, &out, &d);
        check("get_binding reports ACTIVE kernel default",
              err == LV_OK && val.state ==
                  (uint32_t)LV_BINDING_STATE_ACTIVE &&
                  out.content_hash == rec.content_hash,
              "get_binding wrong");
    }
    /* plugin binding + ext provider */
    mk_plugin_binding(&rec, cell(10u), 3u, ext_hash,
                      (uint32_t)LV_DISPOSAL_FAST);
    e.hs.recs[0] = rec;
    e.pc.mode = 0;
    e.pc.calls = 0;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("plugin binding ext HANDLED: action recorded, still blocked",
          err == LV_OK &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_HANDLED) != 0u &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_DEFAULT_APPLIED) == 0u &&
              hr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
              hr.actual_action == (uint32_t)LV_FAULT_ACTION_REPORT &&
              hr.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
              hr.default_applied == 0u && hr.fallback_used == 0u &&
              hr.attempts == 1u && hr.original_blocked == 1u &&
              hr.provider_id_hash == ext_hash && hr.provider_version == 3u &&
              hr.provider_path == (uint32_t)LV_DISPOSAL_FAST &&
              hr.binding_state == (uint32_t)LV_BINDING_STATE_ACTIVE &&
              e.pc.calls == 1 && e.pc.last_fault == f1.fault_id &&
              e.hr.holds == 1u && e.hr.releases == 1u &&
              host_audit_count(&e, f1.fault_id,
                               (uint32_t)LV_FAULT_AUDIT_PLUGIN_ATTEMPT) == 1u &&
              host_audit_count(&e, f1.fault_id,
                               (uint32_t)LV_FAULT_AUDIT_PLUGIN_RESULT) == 1u,
          "plugin handled path wrong");
    /* DEFERRED */
    e.pc.mode = 2;
    e.pc.calls = 0;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("plugin DEFERRED is not done, no retry/fallback",
          err == LV_OK &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_DEFERRED) != 0u &&
              hr.outcome == (uint32_t)LV_DISPOSAL_DEFERRED &&
              hr.default_applied == 0u && hr.fallback_used == 0u &&
              hr.attempts == 1u && e.pc.calls == 1 &&
              hr.followup_fault_id == 0u,
          "deferred path wrong");
    /* retryable then handled */
    e.pc.mode = 0;
    e.pc.calls = 0;
    e.pc.fail_until = 2;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("bounded retry: fails twice then handled on attempt 3",
          err == LV_OK && hr.attempts == 3u && e.pc.calls == 3 &&
              hr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
              hr.fallback_used == 0u &&
              host_audit_count(&e, f1.fault_id,
                               (uint32_t)LV_FAULT_AUDIT_PLUGIN_ATTEMPT) >= 4u,
          "retry path wrong");
    /* retry exhaustion -> fallback + followup */
    e.pc.mode = 3;
    e.pc.calls = 0;
    e.pc.fail_until = 100;
    {
        lv_fault_fact_stats before;
        lv_fault_fact_stats after;
        uint32_t a0;
        uint32_t a1;
        memset(&before, 0, sizeof(before));
        memset(&after, 0, sizeof(after));
        (void)lvmps_faults_ops_v1()->stats(e.faults, &before, &d);
        a0 = host_audit_count(&e, f1.fault_id,
                              (uint32_t)LV_FAULT_AUDIT_FALLBACK_DEFAULT);
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        {
            lv_diag sd;
            memset(&sd, 0, sizeof(sd));
            (void)lvmps_faults_ops_v1()->stats(e.faults, &after, &sd);
        }
        a1 = host_audit_count(&e, f1.fault_id,
                              (uint32_t)LV_FAULT_AUDIT_FALLBACK_DEFAULT);
        check("retry exhaustion -> fallback default + related fact",
              err == LV_E_NOT_READY &&
                  d.detail != NULL &&
                  strcmp(d.detail, "disposal.plugin_failed") == 0 &&
                  hr.fallback_used == 1u && hr.default_applied == 1u &&
                  hr.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FALLBACK_DEFAULT) != 0u &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_FAILED) != 0u &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_RETRY_EXHAUSTED) != 0u &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_RECORDED) != 0u &&
                  hr.followup_fault_id != 0u && hr.attempts == 3u &&
                  e.pc.calls == 3 && after.emitted == before.emitted + 1u &&
                  a1 == a0 + 1u && hr.original_blocked == 1u &&
                  host_audit_count(&e, f1.fault_id,
                                   (uint32_t)LV_FAULT_AUDIT_PLUGIN_FAILED) >= 3u,
              "fallback path wrong");
        if (hr.followup_fault_id != 0u) {
            lv_fault_fact ff;
            memset(&ff, 0, sizeof(ff));
            (void)lvmps_faults_ops_v1()->find_fact(e.faults,
                hr.followup_fault_id, &ff, &d);
            check("followup fact: related, DISPOSAL_PLUGIN_FAILED, fallback",
                  ff.related_fault_id == f1.fault_id &&
                      ff.category ==
                          (uint32_t)LV_FAULT_CAT_DISPOSAL_PLUGIN_FAILED &&
                      ff.fallback_used == 1u &&
                      (ff.flags &
                       ((uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED |
                        (uint32_t)LV_FAULT_FACT_FLAG_DISPOSITION_FAILED)) ==
                          ((uint32_t)LV_FAULT_FACT_FLAG_FALLBACK_USED |
                           (uint32_t)LV_FAULT_FACT_FLAG_DISPOSITION_FAILED) &&
                      ff.phase == f1.phase &&
                      ff.effect_state == f1.effect_state &&
                      ff.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                      ff.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                      ff.disposition_plugin_id_hash == ext_hash &&
                      ff.disposition_plugin_version == 3u &&
                      ff.evidence.len > 0u && ff.detail != NULL,
                  "followup fact wrong");
        }
    }
    /* timeout after return */
    e.pc.mode = 8;
    e.pc.calls = 0;
    e.pc.fail_until = 0;
    memset(&rq, 0, sizeof(rq));
    rq.struct_size = (uint32_t)sizeof(rq);
    rq.fault_id = f1.fault_id;
    rq.deadline.ns = (uint64_t)g_ns + 50u;
    rq.deadline.boot_generation = 1u;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("plugin over-deadline return -> timeout fallback + fact",
          err == LV_E_NOT_READY && d.detail != NULL &&
              strcmp(d.detail, "disposal.plugin_timeout") == 0 &&
              hr.timed_out == 1u &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_TIMEOUT) != 0u &&
              hr.fallback_used == 1u && hr.default_applied == 1u &&
              hr.followup_fault_id != 0u && hr.attempts == 1u &&
              hr.outcome == (uint32_t)LV_DISPOSAL_FAILED,
          "timeout fallback wrong");
    /* expired before call: no plugin invocation */
    e.pc.mode = 0;
    e.pc.calls = 0;
    memset(&rq, 0, sizeof(rq));
    rq.struct_size = (uint32_t)sizeof(rq);
    rq.fault_id = f1.fault_id;
    rq.deadline.ns = (uint64_t)g_ns - 1u;
    rq.deadline.boot_generation = 1u;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("expired deadline before call -> no plugin call, timeout fallback",
          err == LV_E_NOT_READY && e.pc.calls == 0 && hr.attempts == 0u &&
              hr.timed_out == 1u && hr.fallback_used == 1u &&
              hr.followup_fault_id != 0u &&
              strcmp(d.detail, "disposal.plugin_timeout") == 0,
          "pre-expired path wrong");
    /* invalid action (allow-like BLOCK) -> fallback */
    memset(&rq, 0, sizeof(rq));
    rq.struct_size = (uint32_t)sizeof(rq);
    rq.fault_id = f1.fault_id;
    e.pc.mode = 4;
    e.pc.calls = 0;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("plugin action outside allowed mask -> failure fallback",
          err == LV_E_NOT_READY &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_FAILED) != 0u &&
              hr.fallback_used == 1u && hr.followup_fault_id != 0u &&
              hr.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK,
          "invalid action accepted");
    /* non-OK status with HANDLED -> failure */
    e.pc.mode = 6;
    e.pc.calls = 0;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("non-OK plugin status treated as failure",
          err == LV_E_NOT_READY && hr.fallback_used == 1u &&
              hr.attempts == 1u && hr.followup_fault_id != 0u,
          "non-OK status accepted");
    /* ISOLATE action allowed */
    e.pc.mode = 5;
    e.pc.calls = 0;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    printf("DBG isolate err=%u fl=%u act=%u def=%u out=%u ob=%u d=%s\n", (unsigned)err, (unsigned)hr.flags, (unsigned)hr.actual_action, (unsigned)hr.default_action, (unsigned)hr.outcome, (unsigned)hr.original_blocked, d.detail == NULL ? "" : d.detail);
    check("allowed ISOLATE action recorded; default containment still blocked",
          err == LV_OK && hr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
              hr.actual_action == (uint32_t)LV_FAULT_ACTION_ISOLATE &&
              hr.default_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
              hr.original_blocked == 1u,
          "isolate action wrong");
    /* provider mismatch */
    {
        lv_binding_record bad;
        mk_plugin_binding(&bad, cell(10u), 4u, ext_hash,
                          (uint32_t)LV_DISPOSAL_FAST);
        e.hs.recs[0] = bad;
        e.pc.mode = 0;
        e.pc.calls = 0;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("provider identity mismatch -> fallback + followup",
              err == LV_E_OUT_OF_SCOPE && d.detail != NULL &&
                  strcmp(d.detail, "disposal.provider_mismatch") == 0 &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_MISMATCH) != 0u &&
                  hr.fallback_used == 1u && hr.followup_fault_id != 0u &&
                  e.pc.calls == 0 && hr.attempts == 0u,
              "mismatch accepted");
        e.hs.recs[0] = rec;
    }
    /* v1 provider path */
    {
        lv_binding_record v1b;
        mk_plugin_binding(&v1b, cell(10u), 3u, v1_hash,
                          (uint32_t)LV_DISPOSAL_FAST);
        e.hs.recs[0] = v1b;
        e.pc.mode = 10;
        e.pc.calls = 0;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("v1 disposal hook invoked when no extended hook",
              err == LV_OK && e.pc.calls == 1 && hr.attempts == 1u &&
                  hr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
                  hr.actual_action == (uint32_t)LV_FAULT_ACTION_BLOCK &&
                  e.pc.last_fault == f1.fault_id &&
                  e.pc.last_phase == (uint32_t)LV_FAULT_PHASE_BLOCKED,
              "v1 path wrong");
        e.hs.recs[0] = rec;
    }
    /* reentrancy rejected */
    e.pc.mode = 9;
    e.pc.calls = 0;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("reentrant handle from callback rejected",
          err == LV_OK && e.pc.reenter_err == LV_E_NOT_READY &&
              hr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
              hr.attempts == 1u,
          "reentrancy not rejected");
    /* corrupt binding -> default, no followup */
    {
        lv_binding_record bad = rec;
        bad.record_generation = 0u;
        e.hs.recs[0] = bad;
        e.pc.mode = 0;
        e.pc.calls = 0;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("corrupt binding -> default + BINDING_CORRUPT, no plugin call",
              err == LV_OK &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_CORRUPT) != 0u &&
                  hr.default_applied == 1u && hr.fallback_used == 0u &&
                  hr.followup_fault_id == 0u && e.pc.calls == 0 &&
                  hr.binding_state == (uint32_t)LV_BINDING_STATE_CORRUPT,
              "corrupt binding path wrong");
    }
    /* revoked binding */
    {
        lv_binding_record rev = rec;
        rev.flags |= (uint32_t)LV_BINDING_FLAG_REVOKED;
        rev.content_hash = lvmps_binding_content_hash(&rev);
        e.hs.recs[0] = rev;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("revoked binding -> default + BINDING_REVOKED, no plugin call",
              err == LV_OK &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_REVOKED) != 0u &&
                  hr.default_applied == 1u && hr.followup_fault_id == 0u &&
                  e.pc.calls == 0,
              "revoked binding path wrong");
        e.hs.recs[0] = rec;
    }
    /* expired binding */
    {
        lv_binding_record exp = rec;
        exp.expires_at_ns = 10u;
        exp.boot_generation = 1u;
        exp.content_hash = lvmps_binding_content_hash(&exp);
        e.hs.recs[0] = exp;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("expired binding -> default + BINDING_EXPIRED, no plugin call",
              err == LV_OK &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_EXPIRED) != 0u &&
                  hr.default_applied == 1u && hr.followup_fault_id == 0u &&
                  e.pc.calls == 0,
              "expired binding path wrong");
        e.hs.recs[0] = rec;
    }
    /* store unavailable -> default + BINDING_UNAVAILABLE */
    e.hs.fail = 1;
    memset(&hr, 0, sizeof(hr));
    err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
    check("binding store unavailable -> default + BINDING_UNAVAILABLE",
          err == LV_OK &&
              (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_UNAVAILABLE) != 0u &&
              hr.default_applied == 1u && e.pc.calls == 0 &&
              hr.followup_fault_id == 0u,
          "unavailable store path wrong");
    e.hs.fail = 0;
    /* KERNEL_COMPONENT fact consults only KERNEL_COMPONENT scope */
    {
        lv_fault_fact kf;
        lv_binding_record kb;
        memset(&kf, 0, sizeof(kf));
        kf = mk_fact(20u, 20u, (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
                     (uint32_t)LV_FAULT_PHASE_BLOCKED);
        kf.flags |= (uint32_t)LV_FAULT_FACT_FLAG_KERNEL_COMPONENT;
        kf.component_id_hash = 0x7777u;
        kf.component_version = 2u;
        err = lvmps_faults_ops_v1()->emit(e.faults, &kf, &f2, &d);
        check("emit kernel-component fact", err == LV_OK, "emit failed");
        e.hs.n = 0u;
        mk_kernel_binding(&kb, &f2);
        e.hs.recs[e.hs.n++] = kb;
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = f2.fault_id;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("kernel-component fact resolves KERNEL_COMPONENT scope default",
              err == LV_OK &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_EXPLICIT_DEFAULT) != 0u &&
                  hr.default_applied == 1u && hr.attempts == 0u &&
                  hr.binding_kind ==
                      (uint32_t)LV_BINDING_DISPOSAL_KERNEL_DEFAULT,
              "kernel component binding not used");
        e.hs.n = 0u;
        e.hs.recs[e.hs.n++] = rec;
    }
    /* stats */
    {
        lv_disposal_host_stats st;
        memset(&st, 0, sizeof(st));
        err = lvmps_disposal_host_ops_v1()->stats(e.host, &st, &d);
        check("host stats",
              err == LV_OK && st.plugin_invocations >= 8u &&
                  st.plugin_handled >= 3u && st.plugin_deferred >= 1u &&
                  st.plugin_failed >= 4u && st.plugin_timeouts >= 2u &&
                  st.fallbacks >= 4u && st.followups_recorded >= 4u &&
                  st.default_no_binding >= 1u && st.explicit_default >= 2u &&
                  st.binding_corrupt >= 1u &&
                  st.binding_expired_revoked >= 2u &&
                  st.binding_unavailable >= 1u && st.reentrant_rejects >= 1u,
              "stats wrong");
    }
    henv_close(&e);

    /* host without retire guard -> GUARD_UNAVAILABLE fallback */
    if (henv_open(&e, 0, 5000u) == LV_OK) {
        err = emit_fact(&e, (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
                        (uint32_t)LV_FAULT_PHASE_BLOCKED, 10u, &f1);
        mk_plugin_binding(&rec, cell(10u), 3u, ext_hash,
                          (uint32_t)LV_DISPOSAL_FAST);
        e.hs.recs[e.hs.n++] = rec;
        e.pc.mode = 0;
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = f1.fault_id;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("missing retire guard -> GUARD_UNAVAILABLE fallback + followup",
              err == LV_E_NOT_READY && d.detail != NULL &&
                  strcmp(d.detail, "disposal.guard_unavailable") == 0 &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_GUARD_UNAVAILABLE) != 0u &&
                  hr.fallback_used == 1u && hr.followup_fault_id != 0u &&
                  e.pc.calls == 0,
              "guard unavailable path wrong");
        henv_close(&e);
    } else {
        check("host open without retire", 0, "open failed");
    }
    /* deadline missing */
    if (henv_open(&e, 1, 0u) == LV_OK) {
        err = emit_fact(&e, (uint32_t)LV_FAULT_CAT_CHECK_REJECT,
                        (uint32_t)LV_FAULT_PHASE_BLOCKED, 10u, &f1);
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = f1.fault_id;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("all-zero deadline -> deadline_missing args",
              err == LV_E_INTERNAL && d.detail != NULL &&
                  strcmp(d.detail, "disposal.deadline_missing") == 0,
              "missing deadline not rejected");
        henv_close(&e);
    }
    /* EFFECTIVE / BYPASS fact: default ISOLATE + plugin called after containment */
    if (henv_open(&e, 1, 5000u) == LV_OK) {
        err = emit_fact(&e, (uint32_t)LV_FAULT_CAT_BYPASS,
                        (uint32_t)LV_FAULT_PHASE_BYPASS, 10u, &f1);
        check("emit bypass fact for host", err == LV_OK &&
              f1.default_action == (uint32_t)LV_FAULT_ACTION_ISOLATE,
              "bypass emit failed");
        mk_plugin_binding(&rec, cell(10u), 3u, ext_hash,
                          (uint32_t)LV_DISPOSAL_FAST);
        e.hs.recs[e.hs.n++] = rec;
        e.pc.mode = 0;
        e.pc.calls = 0;
        memset(&rq, 0, sizeof(rq));
        rq.struct_size = (uint32_t)sizeof(rq);
        rq.fault_id = f1.fault_id;
        memset(&hr, 0, sizeof(hr));
        err = lvmps_disposal_host_ops_v1()->handle(e.host, &rq, &hr, &d);
        check("BYPASS fact: plugin called after default containment, phase kept",
              err == LV_OK && e.pc.calls == 1 &&
                  e.pc.last_phase == (uint32_t)LV_FAULT_PHASE_BYPASS &&
                  e.pc.last_default == (uint32_t)LV_FAULT_ACTION_ISOLATE &&
                  hr.default_action == (uint32_t)LV_FAULT_ACTION_ISOLATE &&
                  hr.actual_action == (uint32_t)LV_FAULT_ACTION_REPORT &&
                  hr.outcome == (uint32_t)LV_DISPOSAL_HANDLED &&
                  hr.original_blocked == 1u &&
                  (hr.flags & (uint32_t)LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED) != 0u,
              "bypass plugin path wrong");
        henv_close(&e);
    }
    printf("[m6a_disposal_host] passed=%d failed=%d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

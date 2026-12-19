/* lv-MPS v1.11 effect service: kplug.effects (M6a.A).
 *
 * Implements LVMPS_EFFECT_OPS_SYMBOL ("lvmps_effect_ops_v1") per the frozen
 * kernel/effect.h contract: disposal templates, effect domains, per-operation
 * registration before effect, nine-step shadow validation (zero real writes),
 * apply recording, inverse/compensation disposal, batch resolve, independence
 * evidence storage, pending export (lv_pending_item) and stats.
 *
 * Persistence: begin intent + per-operation record, state transitions and
 * domain changes are appended to the store journal at the requested durability
 * (LV_LOG_KIND_INTENT / OBSERVATION / RECONCILE / CLOSEOUT) as a versioned
 * container ("EXF1" format 1; see audit/implementation/v111-m6a-effect-report.md)
 * carrying the canonical effect codec bytes. AT0 is context-local only and is
 * never reported as persisted. A real effect outcome that cannot be persisted
 * is never reported APPLIED; the caller keeps pending responsibility.
 *
 * Concurrency: one mutex protects service state; plugin/probe callbacks are
 * invoked with the mutex released. A per-contribution "disposing" state
 * (persisted DISPOSING) prevents blind retry and reentrant double execution.
 *
 * ASCII-only by contract.
 */
#include <lvmps/kernel/effect.h>
#include <lvmps/kernel/fixed_point.h>

#include "internal/effect/effect_internal.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EF_COMPONENT "lvmps.kernel.effects"
#define EF_COMPONENT_VERSION 1u
#define EF_EVIDENCE_MAX 256u
#define EF_TEXT_MAX 256u
#define EF_CONTAINER_MAGIC UINT32_C(0x31465845) /* "EXF1" */
#define EF_CONTAINER_FORMAT 1u
#define EF_CONTAINER_KIND_BEGIN 1u
#define EF_CONTAINER_KIND_SHADOW 2u
#define EF_CONTAINER_KIND_APPLY 3u
#define EF_CONTAINER_KIND_DISPOSE 4u
#define EF_CONTAINER_KIND_RESOLVE 5u
#define EF_CONTAINER_KIND_TRANSFER 6u
#define EF_CONTAINER_KIND_DOMAIN 7u
#define EF_CONTAINER_KIND_EVIDENCE 8u

const lv_effect_ops *lvmps_effect_ops_v1(void);

typedef struct eff_template {
    lv_disposal_template pub;
    char *idem_scope;
    char *responsible;
    char *entry_ref;
    uint8_t *impact;
    size_t impact_len;
    lv_effect_invoke_fn invoke;
    void *invoke_ctx;
} eff_template;

typedef struct eff_domain {
    lv_effect_domain pub;
    char *responsible;
    uint8_t *ev;
    size_t ev_len;
    uint32_t required_durability;
    uint32_t persisted;
} eff_domain;

typedef struct eff_blob_owned {
    uint8_t *data;
    size_t len;
    uint32_t codec;
    uint64_t digest;
    uint32_t present;
} eff_blob_owned;

typedef struct eff_contribution {
    lv_contribution_record pub;
    char *target_ref;
    eff_blob_owned read_set;
    eff_blob_owned write_set;
    eff_blob_owned observable;
    lv_contribution_dep *deps;
    char *responsible;
    char *idem_scope;
    char *dedup_key;
    char *resolution_source;
    uint8_t *ev;
    size_t ev_len;
    uint8_t *res_ev;
    size_t res_ev_len;
    /* internal bookkeeping */
    uint32_t required_durability;
    uint32_t persisted;
    uint32_t achieved_durability;
    uint32_t last_apply_outcome;
    uint32_t last_apply_post;
    uint32_t last_apply_residual;
    uint32_t apply_pending_persist;
    uint8_t *last_observed;
    size_t last_observed_len;
    uint8_t *last_residual;
    size_t last_residual_len;
    uint8_t *apply_ev;
    size_t apply_ev_len;
    uint64_t shadow_bound_gen;
    uint64_t shadow_target_generation;
    uint64_t shadow_expected_version;
    uint32_t shadow_steps;
    uint8_t *shadow_observed;
    size_t shadow_observed_len;
    uint32_t dispose_busy;
    uint64_t created_seq;
} eff_contribution;

typedef struct eff_record {
    lv_disposal_record pub;
    char *entry_ref;
    char *target_ref;
    eff_blob_owned baseline;
    eff_blob_owned compensation;
    eff_blob_owned canonical_input;
    char *responsible;
    char *idem_scope;
    char *dedup_key;
    uint8_t *shadow_ev;
    size_t shadow_ev_len;
    uint8_t *disposal_ev;
    size_t disposal_ev_len;
    uint8_t *last_observed;
    size_t last_observed_len;
    uint32_t required_durability;
    uint32_t persisted;
    uint32_t achieved_durability;
    uint32_t busy;
} eff_record;

typedef struct eff_indep {
    lv_independence_evidence pub;
    char *observer;
    char *basis_ref;
    uint8_t *ev;
    size_t ev_len;
} eff_indep;

struct lv_effects {
    lv_effects_config cfg;
    pthread_mutex_t lock;
    eff_template *templates;
    uint32_t template_count;
    eff_domain *domains;
    uint32_t domain_count;
    eff_contribution *contribs;
    uint32_t contrib_count;
    eff_record *records;
    uint32_t record_count;
    eff_indep *evidence;
    uint32_t evidence_count;
    uint64_t next_domain_id;
    uint64_t next_contribution_id;
    uint64_t next_record_id;
    uint64_t next_shadow_ref;
    uint64_t next_evidence_id;
    uint64_t next_handover_ref;
    uint64_t next_created_seq;
    uint8_t *scratch;
    size_t scratch_cap;
    lv_effect_stats stats;
};

/* ------------------------------------------------------------- diag/util */
static lv_err ef_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *detail, uint32_t line)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = err;
        diag->reason = reason;
        diag->component = EF_COMPONENT;
        diag->component_version = EF_COMPONENT_VERSION;
        diag->detail = detail;
        diag->line = line;
    }
    return err;
}

static void ef_ok(lv_diag *diag)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = LV_OK;
        diag->reason = LV_REASON_NONE;
        diag->component = EF_COMPONENT;
        diag->component_version = EF_COMPONENT_VERSION;
    }
}

static int ef_cell_zero(const lv_cell_id *c)
{
    return c->realm == 0u && c->instance == 0u && c->generation == 0u;
}

static int ef_cell_valid_or_zero(const lv_cell_id *c)
{
    return ef_cell_zero(c) || lvmps_cell_id_valid(*c);
}

static int ef_op_zero(const lv_op_id *o)
{
    return o->issuance_domain == 0u && o->boot_generation == 0u &&
           o->sequence == 0u;
}

static int ef_op_valid_or_zero(const lv_op_id *o)
{
    return ef_op_zero(o) || lvmps_op_id_valid(*o);
}

static int ef_ev_ok(const lv_evidence *e)
{
    if (e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL || e->reserved != 0u ||
        e->len > (size_t)EF_EVIDENCE_MAX) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    return 1;
}

static lv_err ef_ev_copy(lv_evidence *dst, uint8_t **buf, size_t *buf_len,
                         const lv_evidence *src)
{
    uint8_t *p = NULL;
    size_t n = src->len;
    if (n > 0u) {
        p = (uint8_t *)malloc(n);
        if (p == NULL) {
            return LV_E_ARENA_FULL;
        }
        memcpy(p, src->data, n);
    }
    memset(dst, 0, sizeof(*dst));
    dst->kind = src->kind;
    dst->version = src->version;
    dst->flags = src->flags;
    dst->len = n;
    dst->digest = n > 0u ? lvmps_fnv1a64(p, n) : 0u;
    dst->data = p;
    if (buf != NULL) {
        *buf = p;
    }
    if (buf_len != NULL) {
        *buf_len = n;
    }
    return LV_OK;
}

/* Duplicate a bounded non-empty string; returns NULL on invalid/oom. */
static char *ef_strdup_n(const char *s, size_t max_len)
{
    size_t n;
    char *p;
    if (s == NULL) {
        return NULL;
    }
    n = strlen(s);
    if (n == 0u || n > max_len) {
        return NULL;
    }
    p = (char *)malloc(n + 1u);
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, s, n + 1u);
    return p;
}

static lv_err ef_blob_validate(const lv_effect_blob *b)
{
    if (b->reserved != 0u || b->len > (size_t)LVMPS_EFFECT_BLOB_MAX) {
        return LV_E_INTERNAL;
    }
    if (b->len == 0u) {
        if (b->codec != 0u || b->digest != 0u) {
            return LV_E_INTERNAL;
        }
        return LV_OK;
    }
    if (b->codec == 0u || b->data == NULL) {
        return LV_E_INTERNAL;
    }
    if (b->digest != 0u && b->digest != lvmps_fnv1a64(b->data, b->len)) {
        return LV_E_INTERNAL;
    }
    return LV_OK;
}

static void ef_blob_free(eff_blob_owned *b)
{
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static lv_err ef_blob_copy(eff_blob_owned *dst, lv_effect_blob *pub,
                           const lv_effect_blob *src)
{
    lv_err err = ef_blob_validate(src);
    uint8_t *p = NULL;
    if (err != LV_OK) {
        return err;
    }
    memset(dst, 0, sizeof(*dst));
    memset(pub, 0, sizeof(*pub));
    if (src->len > 0u) {
        p = (uint8_t *)malloc(src->len);
        if (p == NULL) {
            return LV_E_ARENA_FULL;
        }
        memcpy(p, src->data, src->len);
    }
    dst->data = p;
    dst->len = src->len;
    dst->codec = src->codec;
    dst->digest = src->len > 0u ? lvmps_fnv1a64(p, src->len) : 0u;
    dst->present = 1u;
    pub->codec = dst->codec;
    pub->reserved = 0u;
    pub->data = p;
    pub->len = dst->len;
    pub->digest = dst->digest;
    return LV_OK;
}

static int ef_blob_equal(const eff_blob_owned *own, const lv_effect_blob *in)
{
    if (own->codec != in->codec || own->len != in->len) {
        return 0;
    }
    if (own->len == 0u) {
        return 1;
    }
    if (in->data == NULL) {
        return 0;
    }
    return memcmp(own->data, in->data, own->len) == 0;
}

static int ef_clock(lv_effects *e, lv_mono_time *out)
{
    lv_mono_time now;
    memset(&now, 0, sizeof(now));
    if (e->cfg.clock == NULL || e->cfg.clock(e->cfg.clock_ctx, &now) != LV_OK) {
        return 0;
    }
    if (now.boot_generation == 0u) {
        return 0;
    }
    *out = now;
    return 1;
}

/* Deadline check helper: returns 1 if expired, 0 if still valid, -1 if the
 * clock basis is invalid (different boot generation). Zero deadline = valid. */
static int ef_deadline_state(const lv_mono_time *now, const lv_mono_time *dl)
{
    bool exp = false;
    lv_err err;
    if (dl->ns == 0u && dl->boot_generation == 0u) {
        return 0;
    }
    if (dl->boot_generation != now->boot_generation) {
        return -1;
    }
    err = lvmps_deadline_expired(*now, *dl, &exp);
    if (err != LV_OK) {
        return -1;
    }
    return exp ? 1 : 0;
}

static uint64_t ef_hash_str(const char *s)
{
    return s == NULL ? 0u : lvmps_fnv1a64(s, strlen(s));
}

static int ef_prefix_scope_ok(const char *tmpl_scope, const char *req_scope)
{
    size_t tl;
    if (tmpl_scope == NULL || req_scope == NULL) {
        return 0;
    }
    if (strcmp(tmpl_scope, req_scope) == 0) {
        return 1;
    }
    tl = strlen(tmpl_scope);
    if (strncmp(tmpl_scope, req_scope, tl) != 0) {
        return 0;
    }
    return req_scope[tl] == '/' || req_scope[tl] == ':' || req_scope[tl] == '.';
}

/* ---------------------------------------------------------- dynamic buffer */
typedef struct ef_buf {
    uint8_t *p;
    size_t len;
    size_t cap;
    int oom;
} ef_buf;

static void efb_reserve(ef_buf *b, size_t add)
{
    size_t need;
    size_t cap;
    uint8_t *np;
    if (b->oom != 0) {
        return;
    }
    if (add > (size_t)-1 - b->len) {
        b->oom = 1;
        return;
    }
    need = b->len + add;
    if (need <= b->cap) {
        return;
    }
    cap = b->cap == 0u ? 512u : b->cap;
    while (cap < need) {
        if (cap > ((size_t)-1) / 2u) {
            cap = need;
            break;
        }
        cap *= 2u;
    }
    np = (uint8_t *)realloc(b->p, cap);
    if (np == NULL) {
        b->oom = 1;
        return;
    }
    b->p = np;
    b->cap = cap;
}

static void efb_bytes(ef_buf *b, const void *data, size_t n)
{
    if (n == 0u) {
        return;
    }
    efb_reserve(b, n);
    if (b->oom != 0) {
        return;
    }
    memcpy(b->p + b->len, data, n);
    b->len += n;
}

static void efb_u32(ef_buf *b, uint32_t v)
{
    uint8_t t[4];
    uint32_t i;
    for (i = 0u; i < 4u; ++i) {
        t[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
    efb_bytes(b, t, 4u);
}

/* Container: u32 magic, u32 format, u32 kind, u32 count, then per part:
 * u32 len + bytes. */
static lv_err ef_container(uint32_t kind, const uint8_t **parts,
                           const size_t *lens, uint32_t n, uint8_t **out,
                           size_t *out_len)
{
    ef_buf b;
    uint32_t i;
    memset(&b, 0, sizeof(b));
    efb_u32(&b, (uint32_t)EF_CONTAINER_MAGIC);
    efb_u32(&b, (uint32_t)EF_CONTAINER_FORMAT);
    efb_u32(&b, kind);
    efb_u32(&b, n);
    for (i = 0u; i < n; ++i) {
        efb_u32(&b, (uint32_t)lens[i]);
        efb_bytes(&b, parts[i], lens[i]);
    }
    if (b.oom != 0) {
        free(b.p);
        return LV_E_ARENA_FULL;
    }
    *out = b.p;
    *out_len = b.len;
    return LV_OK;
}

/* ---------------------------------------------------------- persist */
static lv_err ef_append_log(lv_effects *e, uint32_t log_kind,
                            uint32_t required, uint64_t op_domain,
                            const lv_op_id *op, const lv_cell_id *subject,
                            const uint8_t *payload, size_t payload_len,
                            uint64_t *out_seq, uint32_t *out_achieved,
                            lv_diag *diag)
{
    lv_store_log_append spec;
    lv_store_log_append_result ares;
    lv_diag sdiag;
    lv_err err;
    (void)op_domain;
    if (out_seq != NULL) {
        *out_seq = 0u;
    }
    if (out_achieved != NULL) {
        *out_achieved = 0u;
    }
    if (required > (uint32_t)LV_AT4_CROSS_REPO) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (required == (uint32_t)LV_AT0_CONTEXT) {
        return LV_OK;
    }
    if (e->cfg.store == NULL || e->cfg.store->append_log == NULL ||
        e->cfg.store_handle == NULL) {
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    memset(&spec, 0, sizeof(spec));
    memset(&ares, 0, sizeof(ares));
    memset(&sdiag, 0, sizeof(sdiag));
    spec.struct_size = (uint32_t)sizeof(spec);
    spec.writer_id = e->cfg.writer_id;
    spec.kind = log_kind;
    spec.op = *op;
    spec.subject = *subject;
    spec.payload.ptr = payload;
    spec.payload.len = payload_len;
    spec.required_durability = required;
    ares.struct_size = (uint32_t)sizeof(ares);
    err = e->cfg.store->append_log(e->cfg.store_handle, &spec, &ares, &sdiag);
    if (err != LV_OK) {
        if (err == LV_E_OUT_OF_SCOPE) {
            return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT,
                           __LINE__);
        }
        if (ares.outcome == (uint32_t)LV_STORE_OUTCOME_UNKNOWN) {
            return ef_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                           LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
        }
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
    }
    if (ares.outcome != (uint32_t)LV_STORE_OUTCOME_COMPLETED ||
        ares.persisted != 1u || ares.achieved_durability < required ||
        ares.sequence == 0u) {
        if (ares.outcome == (uint32_t)LV_STORE_OUTCOME_UNKNOWN) {
            return ef_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                           LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
        }
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
    }
    if (out_seq != NULL) {
        *out_seq = ares.sequence;
    }
    if (out_achieved != NULL) {
        *out_achieved = ares.achieved_durability;
    }
    return LV_OK;
}

static lv_err ef_persist_parts(lv_effects *e, uint32_t kind, uint32_t log_kind,
                               uint32_t required, uint32_t n,
                               const uint8_t **parts, const size_t *lens,
                               uint64_t op_domain, const lv_op_id *op,
                               const lv_cell_id *subject, uint64_t *out_seq,
                               uint32_t *out_achieved, lv_diag *diag)
{
    uint8_t *payload = NULL;
    size_t plen = 0u;
    lv_err err;
    if (required == (uint32_t)LV_AT0_CONTEXT) {
        if (out_seq != NULL) {
            *out_seq = 0u;
        }
        if (out_achieved != NULL) {
            *out_achieved = 0u;
        }
        return LV_OK;
    }
    err = ef_container(kind, parts, lens, n, &payload, &plen);
    if (err != LV_OK) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    err = ef_append_log(e, log_kind, required, op_domain, op, subject, payload,
                        plen, out_seq, out_achieved, diag);
    free(payload);
    return err;
}

static lv_err ef_persist_pair(lv_effects *e, uint32_t kind, uint32_t log_kind,
                              uint32_t required, const lv_contribution_record *c,
                              const lv_disposal_record *r, uint64_t *out_seq,
                              uint32_t *out_achieved, lv_diag *diag)
{
    uint8_t *cb = NULL;
    uint8_t *rb = NULL;
    size_t cl = 0u;
    size_t rl = 0u;
    const uint8_t *parts[2];
    size_t lens[2];
    lv_err err;
    if (required == (uint32_t)LV_AT0_CONTEXT) {
        if (out_seq != NULL) {
            *out_seq = 0u;
        }
        if (out_achieved != NULL) {
            *out_achieved = 0u;
        }
        return LV_OK;
    }
    err = lvmps_effect_contribution_encode(c, &cb, &cl);
    if (err != LV_OK) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    err = lvmps_effect_record_encode(r, &rb, &rl);
    if (err != LV_OK) {
        free(cb);
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    parts[0] = cb;
    lens[0] = cl;
    parts[1] = rb;
    lens[1] = rl;
    err = ef_persist_parts(e, kind, log_kind, required, 2u, parts, lens,
                           c->op.issuance_domain, &c->op, &c->domain, out_seq,
                           out_achieved, diag);
    free(cb);
    free(rb);
    return err;
}

/* --------------------------------------------------------- lookups */
static eff_template *ef_find_template(lv_effects *e, uint64_t id,
                                      uint64_t version)
{
    uint32_t i;
    for (i = 0u; i < e->template_count; ++i) {
        if (e->templates[i].pub.template_id == id &&
            e->templates[i].pub.template_version == version) {
            return &e->templates[i];
        }
    }
    return NULL;
}

static eff_domain *ef_find_domain(lv_effects *e, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < e->domain_count; ++i) {
        if (e->domains[i].pub.domain_id == id) {
            return &e->domains[i];
        }
    }
    return NULL;
}

static eff_contribution *ef_find_contrib(lv_effects *e, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < e->contrib_count; ++i) {
        if (e->contribs[i].pub.contribution_id == id) {
            return &e->contribs[i];
        }
    }
    return NULL;
}

static eff_record *ef_find_record(lv_effects *e, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < e->record_count; ++i) {
        if (e->records[i].pub.record_id == id) {
            return &e->records[i];
        }
    }
    return NULL;
}

static eff_contribution *ef_find_contrib_by_op(lv_effects *e,
                                               const lv_op_id *op)
{
    uint32_t i;
    for (i = 0u; i < e->contrib_count; ++i) {
        if (e->contribs[i].pub.op.issuance_domain == op->issuance_domain &&
            e->contribs[i].pub.op.boot_generation == op->boot_generation &&
            e->contribs[i].pub.op.sequence == op->sequence) {
            return &e->contribs[i];
        }
    }
    return NULL;
}

/* Recompute domain aggregate counters from contributions. Domain state is
 * immutable from begin's perspective; counts are derived. */
static void ef_recount_domain(lv_effects *e, eff_domain *d)
{
    uint32_t i;
    uint64_t total = 0u;
    uint64_t open = 0u;
    uint64_t pending = 0u;
    for (i = 0u; i < e->contrib_count; ++i) {
        const eff_contribution *c = &e->contribs[i];
        if (c->pub.effect_domain_id != d->pub.domain_id) {
            continue;
        }
        total += 1u;
        if (c->pub.state == (uint32_t)LV_CONTRIBUTION_REGISTERED ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_APPLIED ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING) {
            open += 1u;
        }
        if (c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
            (c->pub.flags &
             (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) != 0u) {
            pending += 1u;
        }
    }
    d->pub.contribution_count = total;
    d->pub.open_contributions = open;
    d->pub.pending_contributions = pending;
}

/* Best-effort fault fact for an effect failure/incident. Never changes the
 * primary operation result; sets diag FAULT_UNRECORDED if the fact cannot be
 * recorded. Returns LV_OK when recorded. */
static lv_err ef_emit_fault(lv_effects *e, uint32_t phase, uint32_t category,
                            uint32_t reason, const lv_contribution_record *c,
                            uint64_t effect_ref, uint64_t disposal_ref,
                            const char *detail, lv_diag *diag)
{
    lv_fault_fact f;
    lv_fault_fact out;
    uint32_t act = 0u;
    lv_diag d;
    lv_err err;
    static const uint8_t evbytes[4] = {0x45u, 0x46u, 0x46u, 0x01u};

    if (e->cfg.faults == NULL || e->cfg.faults->emit == NULL ||
        e->cfg.faults_handle == NULL) {
        return LV_E_NOT_READY;
    }
    memset(&d, 0, sizeof(d));
    if (e->cfg.faults->default_action != NULL) {
        if (e->cfg.faults->default_action(e->cfg.faults_handle, category,
                                          (uint32_t)LV_MODE_RESTRICTED, phase,
                                          &act, &d) != LV_OK) {
            act = 0u;
        }
    }
    if (act == 0u) {
        return LV_E_INTERNAL;
    }
    memset(&f, 0, sizeof(f));
    f.struct_size = (uint32_t)sizeof(f);
    f.record_version = (uint32_t)LVMPS_FAULT_RECORD_VERSION_M6A;
    f.flags = (uint32_t)LV_FAULT_FACT_FLAG_NONE;
    if (phase == (uint32_t)LV_FAULT_PHASE_EFFECTIVE ||
        phase == (uint32_t)LV_FAULT_PHASE_BYPASS) {
        f.flags |= (uint32_t)LV_FAULT_FACT_FLAG_BYPASS;
    }
    f.mode = (uint32_t)LV_MODE_RESTRICTED;
    f.phase = phase;
    f.reason = reason;
    f.category = category;
    f.effect_state = phase == (uint32_t)LV_FAULT_PHASE_BLOCKED
                         ? (uint32_t)LV_FAULT_EFFECT_NO
                         : (phase == (uint32_t)LV_FAULT_PHASE_UNKNOWN
                                ? (uint32_t)LV_FAULT_EFFECT_UNKNOWN
                                : (uint32_t)LV_FAULT_EFFECT_OCCURRED);
    f.default_action = act;
    f.actual_action = act;
    f.fallback_used = 0u;
    if (c != NULL) {
        f.subject = c->domain;
        f.domain = c->instance;
        f.task = c->task;
        f.execution_generation = c->execution_generation;
        f.op = c->op;
        f.commit_ref = c->commit_ref;
    }
    f.effect_ref = effect_ref;
    f.disposal_ref = disposal_ref;
    f.evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    f.evidence.version = 1u;
    f.evidence.data = evbytes;
    f.evidence.len = sizeof(evbytes);
    f.detail = detail;
    err = e->cfg.faults->emit(e->cfg.faults_handle, &f, &out, &d);
    if (err == LV_OK) {
        if (e->stats.faults_emitted != UINT64_MAX) {
            e->stats.faults_emitted += 1u;
        }
        return LV_OK;
    }
    if (diag != NULL) {
        diag->flags |= (uint32_t)LV_DIAG_FLAG_FAULT_UNRECORDED;
    }
    return err;
}

/* ======================================================== template API */
static lv_err ef_validate_template(const lv_disposal_template *t,
                                   lv_disposal_template *norm, lv_diag *diag)
{
    const lv_disposal_entry *en;
    lv_disposal_template n;
    lv_effect_blob impact;
    int in_bound;
    int out_bound;

    if (t->struct_size != (uint32_t)sizeof(*t) ||
        (t->flags & (uint32_t)LV_EFFECT_TEMPLATE_FLAG_RESERVED_MASK) != 0u ||
        t->reserved0 != 0u || t->reserved1 != 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (t->template_id == 0u || t->template_version == 0u ||
        !lvmps_cell_id_valid(t->target_domain)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    in_bound = t->boundary == (uint32_t)LV_EFFECT_IN_BOUND;
    out_bound = t->boundary == (uint32_t)LV_EFFECT_OUT_OF_BOUND;
    if (!in_bound && !out_bound) {
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
    }
    if (t->effect_kind != (uint32_t)LV_EFFECT_STATE &&
        t->effect_kind != (uint32_t)LV_EFFECT_EXTERNAL) {
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
    }
    if (t->queryable > 1u || t->idempotent > 1u || t->shadow_required > 1u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (t->effect_kind == (uint32_t)LV_EFFECT_EXTERNAL && !out_bound) {
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
    }
    if (in_bound) {
        if (t->disposal_kind != (uint32_t)LV_EFFECT_DISPOSAL_INVERSE ||
            t->reversibility !=
                (uint32_t)LV_EFFECT_REVERSIBILITY_VERIFIED_INVERSE ||
            t->shadow_required != 1u ||
            (t->flags &
             (uint32_t)LV_EFFECT_TEMPLATE_FLAG_EXTERNAL_FORWARD) != 0u) {
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
        }
    } else {
        if (t->disposal_kind != (uint32_t)LV_EFFECT_DISPOSAL_COMPENSATION ||
            t->reversibility !=
                (uint32_t)LV_EFFECT_REVERSIBILITY_FORWARD_COMPENSATION ||
            t->shadow_required != 0u ||
            (t->flags &
             (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED) != 0u) {
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
        }
    }
    en = &t->entry;
    if (en->kind < (uint32_t)LV_EFFECT_ENTRY_KERNEL_SERVICE ||
        en->kind > (uint32_t)LV_EFFECT_ENTRY_EXTERNAL_ADAPTER ||
        en->path_class < (uint32_t)LV_DISPOSAL_FAST ||
        en->path_class > (uint32_t)LV_DISPOSAL_SLOW || en->api_version == 0u ||
        en->flags != 0u || en->reserved != 0u || en->provider_id_hash == 0u ||
        en->provider_version == 0u) {
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_ENTRY_UNAVAILABLE, __LINE__);
    }
    if (en->kind == (uint32_t)LV_EFFECT_ENTRY_EXTERNAL_ADAPTER &&
        !out_bound) {
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
    }
    if (en->entry_ref == NULL || en->entry_ref[0] == '\0' ||
        strlen(en->entry_ref) > LVMPS_EFFECT_ENTRY_REF_MAX) {
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_ENTRY_UNAVAILABLE, __LINE__);
    }
    {
        uint64_t eh = ef_hash_str(en->entry_ref);
        if (eh == 0u ||
            (en->entry_ref_hash != 0u && en->entry_ref_hash != eh)) {
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    }
    if (t->responsible == NULL || t->responsible[0] == '\0' ||
        strlen(t->responsible) > LVMPS_EFFECT_RESPONSIBLE_MAX) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    {
        uint64_t rh = ef_hash_str(t->responsible);
        if (rh == 0u || (t->responsible_hash != 0u &&
                         t->responsible_hash != rh)) {
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    }
    if (t->idempotent != 0u) {
        uint64_t sh;
        if (t->idempotency_scope == NULL ||
            t->idempotency_scope[0] == '\0' ||
            strlen(t->idempotency_scope) >
                LVMPS_EFFECT_IDEMPOTENCY_SCOPE_MAX) {
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
        sh = ef_hash_str(t->idempotency_scope);
        if (t->idempotency_scope_hash != 0u &&
            t->idempotency_scope_hash != sh) {
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    } else if (t->idempotency_scope != NULL &&
               t->idempotency_scope[0] != '\0') {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    impact = t->impact;
    if (impact.len == 0u || impact.data == NULL || impact.codec == 0u ||
        ef_blob_validate(&impact) != LV_OK) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    n = *t;
    n.reserved0 = 0u;
    n.reserved1 = 0u;
    n.content_hash = 0u;
    n.issued_at.ns = 0u;
    n.issued_at.boot_generation = 0u;
    n.boot_generation = 0u;
    if (in_bound) {
        n.flags |= (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED;
    }
    n.responsible_hash = ef_hash_str(t->responsible);
    n.entry.entry_ref_hash = ef_hash_str(t->entry.entry_ref);
    n.target_domain = t->target_domain;
    if (n.idempotent != 0u) {
        n.idempotency_scope_hash = ef_hash_str(t->idempotency_scope);
    } else {
        n.idempotency_scope = NULL;
        n.idempotency_scope_hash = 0u;
    }
    n.impact.digest = lvmps_fnv1a64(impact.data, impact.len);
    n.content_hash = lvmps_effect_template_content_hash(&n);
    if (n.content_hash == 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    *norm = n;
    return LV_OK;
}

static void ef_template_out(const eff_template *t, lv_disposal_template *out)
{
    *out = t->pub;
    out->idempotency_scope = t->idem_scope;
    out->responsible = t->responsible;
    out->entry.entry_ref = t->entry_ref;
    out->impact.data = t->impact_len > 0u ? t->impact : NULL;
    out->impact.len = t->impact_len;
}

static lv_err op_register_template(lv_effects *e,
                                   const lv_disposal_template_reg *reg,
                                   lv_disposal_template *out, lv_diag *diag)
{
    lv_disposal_template norm;
    eff_template *ex;
    eff_template *t;
    lv_mono_time now;
    lv_err err;
    char *idem = NULL;
    char *resp = NULL;
    char *eref = NULL;
    uint8_t *impact = NULL;

    if (e == NULL || reg == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (reg->struct_size != (uint32_t)sizeof(*reg) || reg->flags != 0u ||
        reg->reserved != 0u || reg->invoke == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    err = ef_validate_template(&reg->tmpl, &norm, diag);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    ex = ef_find_template(e, norm.template_id, norm.template_version);
    if (ex != NULL) {
        if (ex->pub.content_hash == norm.content_hash) {
            if (out != NULL) {
                ef_template_out(ex, out);
            }
            (void)pthread_mutex_unlock(&e->lock);
            ef_ok(diag);
            return LV_OK;
        }
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_EFFECT_DETAIL_TEMPLATE_CONFLICT, __LINE__);
    }
    if (e->template_count >= e->cfg.max_templates) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    if (!ef_clock(e, &now)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    idem = norm.idempotent != 0u ? ef_strdup_n(norm.idempotency_scope,
                                               LVMPS_EFFECT_IDEMPOTENCY_SCOPE_MAX)
                                 : NULL;
    resp = ef_strdup_n(norm.responsible, LVMPS_EFFECT_RESPONSIBLE_MAX);
    eref = ef_strdup_n(norm.entry.entry_ref, LVMPS_EFFECT_ENTRY_REF_MAX);
    impact = (uint8_t *)malloc(norm.impact.len);
    if ((norm.idempotent != 0u && idem == NULL) || resp == NULL ||
        eref == NULL || impact == NULL) {
        free(idem);
        free(resp);
        free(eref);
        free(impact);
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    memcpy(impact, norm.impact.data, norm.impact.len);
    t = &e->templates[e->template_count];
    memset(t, 0, sizeof(*t));
    t->pub = norm;
    t->pub.issued_at = now;
    t->pub.boot_generation = now.boot_generation;
    t->pub.flags |= (norm.boundary == (uint32_t)LV_EFFECT_IN_BOUND)
                        ? (uint32_t)LV_EFFECT_TEMPLATE_FLAG_SHADOW_REQUIRED
                        : 0u;
    t->pub.entry.entry_ref_hash = ef_hash_str(eref);
    t->pub.responsible_hash = ef_hash_str(resp);
    t->pub.idempotency_scope_hash =
        norm.idempotent != 0u ? ef_hash_str(idem) : 0u;
    t->pub.impact.digest = lvmps_fnv1a64(impact, norm.impact.len);
    t->pub.content_hash = lvmps_effect_template_content_hash(&t->pub);
    t->idem_scope = idem;
    t->responsible = resp;
    t->entry_ref = eref;
    t->impact = impact;
    t->impact_len = norm.impact.len;
    t->invoke = reg->invoke;
    t->invoke_ctx = reg->ctx;
    e->template_count += 1u;
    if (out != NULL) {
        ef_template_out(t, out);
    }
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_get_template(const lv_effects *effects, uint64_t template_id,
                              uint64_t template_version,
                              lv_disposal_template *out, lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    eff_template *t;
    if (e == NULL || out == NULL || template_id == 0u ||
        template_version == 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    t = ef_find_template(e, template_id, template_version);
    if (t == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_EFFECT_DETAIL_TEMPLATE_MISSING, __LINE__);
    }
    ef_template_out(t, out);
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_list_templates(const lv_effects *effects,
                                uint32_t disposal_kind,
                                lv_disposal_template *out, uint32_t cap,
                                uint32_t *out_count, lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    uint32_t i;
    uint32_t total = 0u;
    uint32_t n = 0u;
    if (e == NULL || out_count == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (disposal_kind != 0u &&
        disposal_kind != (uint32_t)LV_EFFECT_DISPOSAL_INVERSE &&
        disposal_kind != (uint32_t)LV_EFFECT_DISPOSAL_COMPENSATION) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < e->template_count; ++i) {
        if (disposal_kind == 0u ||
            e->templates[i].pub.disposal_kind == disposal_kind) {
            total += 1u;
            if (out != NULL && n < cap) {
                ef_template_out(&e->templates[i], &out[n]);
                n += 1u;
            }
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&e->lock);
    if (cap < total) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    ef_ok(diag);
    return LV_OK;
}

/* ========================================================= domain API */
static void ef_domain_out(const eff_domain *d, lv_effect_domain *out)
{
    *out = d->pub;
    out->responsible = d->responsible;
    out->evidence.data = d->ev_len > 0u ? d->ev : NULL;
    out->evidence.len = d->ev_len;
}

static lv_err op_create_domain(lv_effects *e, const lv_effect_domain_spec *spec,
                               lv_effect_domain *out, lv_diag *diag)
{
    eff_domain *d;
    eff_domain *parent;
    lv_mono_time now;
    lv_err err;
    char *resp = NULL;
    uint8_t *enc = NULL;
    size_t enc_len = 0u;
    const uint8_t *parts[1];
    size_t lens[1];
    uint32_t achieved = 0u;
    uint64_t seq = 0u;

    if (e == NULL || spec == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec) ||
        (spec->flags & ~(uint32_t)LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL) != 0u ||
        spec->reserved != 0u || spec->reserved2 != 0u ||
        !lvmps_cell_id_valid(spec->owner) ||
        !lvmps_cell_id_valid(spec->instance) ||
        !ef_cell_valid_or_zero(&spec->task) ||
        spec->execution_generation == 0u ||
        spec->responsible == NULL || spec->responsible[0] == '\0' ||
        strlen(spec->responsible) > LVMPS_EFFECT_RESPONSIBLE_MAX ||
        spec->required_durability > (uint32_t)LV_AT4_CROSS_REPO) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (ef_cell_zero(&spec->parent_owner) !=
        (spec->parent_domain_id == 0u)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (spec->required_durability == (uint32_t)LV_AT0_CONTEXT &&
        (spec->flags & (uint32_t)LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL) == 0u) {
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (spec->response_deadline.ns != 0u &&
        spec->response_deadline.boot_generation != now.boot_generation) {
        return ef_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (e->domain_count >= e->cfg.max_domains) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    parent = NULL;
    if (spec->parent_domain_id != 0u) {
        parent = ef_find_domain(e, spec->parent_domain_id);
        if (parent == NULL ||
            memcmp(&parent->pub.owner, &spec->parent_owner,
                   sizeof(lv_cell_id)) != 0 ||
            parent->pub.state != (uint32_t)LV_EFFECT_DOMAIN_OPEN) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                           LVMPS_EFFECT_DETAIL_DOMAIN_MISSING, __LINE__);
        }
    }
    resp = ef_strdup_n(spec->responsible, LVMPS_EFFECT_RESPONSIBLE_MAX);
    if (resp == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    d = &e->domains[e->domain_count];
    memset(d, 0, sizeof(*d));
    d->pub.struct_size = (uint32_t)sizeof(d->pub);
    d->pub.state = (uint32_t)LV_EFFECT_DOMAIN_OPEN;
    d->pub.flags = spec->flags &
                   (uint32_t)LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL;
    d->pub.domain_id = e->next_domain_id;
    if (d->pub.domain_id == 0u) {
        d->pub.domain_id = 1u;
    }
    e->next_domain_id = d->pub.domain_id + 1u;
    if (e->next_domain_id == 0u) {
        e->next_domain_id = 1u;
    }
    d->pub.owner = spec->owner;
    d->pub.parent_owner = spec->parent_owner;
    d->pub.parent_domain_id = spec->parent_domain_id;
    d->pub.instance = spec->instance;
    d->pub.task = spec->task;
    d->pub.execution_generation = spec->execution_generation;
    d->pub.responsible = resp;
    d->pub.responsible_hash = ef_hash_str(resp);
    d->pub.handover_ref = 0u;
    d->pub.created_at = now;
    d->pub.closed_at.ns = 0u;
    d->pub.closed_at.boot_generation = 0u;
    d->pub.response_deadline = spec->response_deadline;
    d->responsible = resp;
    d->ev = NULL;
    d->ev_len = 0u;
    d->required_durability = spec->required_durability;
    d->persisted = 0u;
    if (d->required_durability >= (uint32_t)LV_AT1_ATOMIC_REPLACE) {
        err = lvmps_effect_domain_encode(&d->pub, &enc, &enc_len);
        if (err != LV_OK) {
            free(resp);
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
        }
        lv_op_id zop;
        memset(&zop, 0, sizeof(zop));
        parts[0] = enc;
        lens[0] = enc_len;
        err = ef_persist_parts(e, EF_CONTAINER_KIND_DOMAIN,
                               (uint32_t)LV_LOG_KIND_INTENT,
                               d->required_durability, 1u, parts, lens,
                               d->pub.domain_id, &zop, &d->pub.owner, &seq,
                               &achieved, diag);
        free(enc);
        if (err != LV_OK) {
            free(resp);
            memset(d, 0, sizeof(*d));
            (void)pthread_mutex_unlock(&e->lock);
            return err;
        }
        d->persisted = 1u;
    }
    e->domain_count += 1u;
    if (out != NULL) {
        ef_domain_out(d, out);
    }
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_get_domain(const lv_effects *effects, uint64_t domain_id,
                            lv_effect_domain *out, lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    eff_domain *d;
    if (e == NULL || out == NULL || domain_id == 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    d = ef_find_domain(e, domain_id);
    if (d == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_DOMAIN_MISSING, __LINE__);
    }
    ef_domain_out(d, out);
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_close_domain(lv_effects *e,
                              const lv_effect_domain_close *request,
                              lv_effect_domain *out, lv_diag *diag)
{
    eff_domain *d;
    lv_mono_time now;
    lv_effect_domain saved;
    uint8_t *saved_ev;
    size_t saved_ev_len;
    char *saved_resp;
    uint8_t *ev = NULL;
    size_t ev_len = 0u;
    uint8_t *enc = NULL;
    size_t enc_len = 0u;
    const uint8_t *parts[1];
    size_t lens[1];
    uint32_t achieved = 0u;
    uint64_t seq = 0u;
    lv_err err;
    uint32_t i;

    if (e == NULL || request == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        request->reserved2 != 0u || request->domain_id == 0u ||
        request->execution_generation == 0u ||
        request->required_durability > (uint32_t)LV_AT4_CROSS_REPO ||
        !ef_ev_ok(&request->evidence)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    d = ef_find_domain(e, request->domain_id);
    if (d == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_DOMAIN_MISSING, __LINE__);
    }
    if (d->pub.execution_generation != request->execution_generation) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_CONSTRAINT_CHANGED,
                       LVMPS_EFFECT_DETAIL_DOMAIN_STATE, __LINE__);
    }
    if (d->pub.state == (uint32_t)LV_EFFECT_DOMAIN_CLOSED) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_DESTROYED, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_DOMAIN_CLOSED, __LINE__);
    }
    if (d->pub.state == (uint32_t)LV_EFFECT_DOMAIN_ISOLATED) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_ISOLATED, __LINE__);
    }
    for (i = 0u; i < e->contrib_count; ++i) {
        if (e->contribs[i].pub.effect_domain_id == d->pub.domain_id &&
            e->contribs[i].pub.state ==
                (uint32_t)LV_CONTRIBUTION_REGISTERED) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_EFFECT_DETAIL_DOMAIN_STATE, __LINE__);
        }
    }
    saved = d->pub;
    saved_ev = d->ev;
    saved_ev_len = d->ev_len;
    saved_resp = d->responsible;
    memset(&ev, 0, sizeof(ev));
    {
        lv_evidence tmp;
        memset(&tmp, 0, sizeof(tmp));
        err = ef_ev_copy(&tmp, &ev, &ev_len, &request->evidence);
        if (err != LV_OK) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
        }
    }
    d->pub.state = (uint32_t)LV_EFFECT_DOMAIN_CLOSED;
    d->pub.closed_at = now;
    ef_recount_domain(e, d);
    d->pub.flags |= (uint32_t)LV_EFFECT_DOMAIN_FLAG_PENDING_EXTERNAL;
    if (d->pub.pending_contributions == 0u &&
        d->pub.open_contributions == 0u) {
        d->pub.flags &=
            ~(uint32_t)LV_EFFECT_DOMAIN_FLAG_PENDING_EXTERNAL;
    }
    d->pub.evidence.kind = request->evidence.kind;
    d->pub.evidence.version = request->evidence.version;
    d->pub.evidence.flags = request->evidence.flags;
    d->pub.evidence.len = ev_len;
    d->pub.evidence.digest = ev_len > 0u ? lvmps_fnv1a64(ev, ev_len) : 0u;
    d->pub.evidence.data = ev_len > 0u ? ev : NULL;
    d->ev = ev;
    d->ev_len = ev_len;
    if (request->required_durability == (uint32_t)LV_AT0_CONTEXT) {
        if ((d->pub.flags & (uint32_t)LV_EFFECT_DOMAIN_FLAG_CONTEXT_LOCAL) ==
            0u) {
            d->pub = saved;
            d->ev = saved_ev;
            d->ev_len = saved_ev_len;
            d->responsible = saved_resp;
            free(ev);
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_OUT_OF_SCOPE,
                           LV_REASON_MISSING_COVERAGE,
                           LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT,
                           __LINE__);
        }
    }
    err = lvmps_effect_domain_encode(&d->pub, &enc, &enc_len);
    if (err == LV_OK) {
        lv_op_id zop;
        memset(&zop, 0, sizeof(zop));
        parts[0] = enc;
        lens[0] = enc_len;
        err = ef_persist_parts(e, EF_CONTAINER_KIND_DOMAIN,
                               (uint32_t)LV_LOG_KIND_CLOSEOUT,
                               request->required_durability, 1u, parts, lens,
                               0u, &zop, &d->pub.owner, &seq, &achieved, diag);
    } else {
        err = ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                      LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    free(enc);
    if (err != LV_OK) {
        d->pub = saved;
        d->ev = saved_ev;
        d->ev_len = saved_ev_len;
        d->responsible = saved_resp;
        free(ev);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    free(saved_ev);
    (void)seq;
    (void)achieved;
    if (out != NULL) {
        ef_domain_out(d, out);
    }
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

/* ======================================================= transfer API */
static int ef_domain_in_scope(const eff_domain *d, const lv_cell_id *scope)
{
    return memcmp(&d->pub.owner, scope, sizeof(*scope)) == 0 ||
           memcmp(&d->pub.task, scope, sizeof(*scope)) == 0 ||
           memcmp(&d->pub.instance, scope, sizeof(*scope)) == 0;
}

static lv_err op_transfer_responsibility(lv_effects *e,
                                         const lv_effect_transfer *request,
                                         lv_effect_transfer_result *out,
                                         lv_diag *diag)
{
    lv_mono_time now;
    eff_domain *dsel[256];
    uint32_t dsel_n = 0u;
    eff_contribution *sel[512];
    uint32_t sel_n = 0u;
    lv_contribution_record saved_c[512];
    lv_disposal_record saved_r[512];
    char *old_c_resp[512];
    char *old_r_resp[512];
    char *new_c_resp[512];
    char *new_r_resp[512];
    char *old_d_resp[64];
    uint8_t *old_d_ev[64];
    size_t old_d_ev_len[64];
    lv_effect_domain saved_d[64];
    char *new_d_resp[64];
    uint8_t *new_d_ev[64];
    size_t new_d_ev_len[64];
    uint32_t affected_d_n = 0u;
    eff_domain *affected_d[64];
    uint32_t i;
    uint32_t j;
    uint64_t old_hash;
    uint64_t new_hash;
    uint64_t handover_ref;
    uint64_t last_seq = 0u;
    uint32_t achieved = 0u;
    uint32_t eligible_total = 0u;
    uint32_t remaining = 0u;
    lv_err err = LV_OK;
    uint32_t line = __LINE__;

    (void)old_d_resp;
    (void)saved_d;
    (void)new_d_resp;
    (void)old_d_ev_len;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (e == NULL || request == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->reserved != 0u ||
        !lvmps_cell_id_valid(request->scope) ||
        request->execution_generation == 0u ||
        request->old_responsible == NULL ||
        request->old_responsible[0] == '\0' ||
        strlen(request->old_responsible) > LVMPS_EFFECT_RESPONSIBLE_MAX ||
        request->new_responsible == NULL ||
        request->new_responsible[0] == '\0' ||
        strlen(request->new_responsible) > LVMPS_EFFECT_RESPONSIBLE_MAX ||
        strcmp(request->old_responsible, request->new_responsible) == 0 ||
        request->required_durability > (uint32_t)LV_AT4_CROSS_REPO ||
        request->contribution_count > 512u ||
        (request->contribution_count > 0u &&
         request->contribution_ids == NULL) ||
        !ef_ev_ok(&request->takeover_evidence)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    old_hash = ef_hash_str(request->old_responsible);
    new_hash = ef_hash_str(request->new_responsible);
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (request->new_control_generation <=
        request->old_control_generation) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_CONSTRAINT_CHANGED,
                       LVMPS_EFFECT_DETAIL_HANDOVER_CONTROL, __LINE__);
    }
    if ((request->acceptance_ref == NULL ||
         request->acceptance_ref[0] == '\0') &&
        request->takeover_evidence.len == 0u) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_HANDOVER_UNCONFIRMED, __LINE__);
    }
    if (request->domain_id != 0u) {
        eff_domain *d = ef_find_domain(e, request->domain_id);
        if (d == NULL) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                           LVMPS_EFFECT_DETAIL_DOMAIN_MISSING, __LINE__);
        }
        if (d->pub.execution_generation != request->execution_generation ||
            !ef_domain_in_scope(d, &request->scope)) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_EFFECT_DETAIL_HANDOVER_STATE, __LINE__);
        }
        dsel[dsel_n++] = d;
    } else {
        for (i = 0u; i < e->domain_count && dsel_n < 256u; ++i) {
            eff_domain *d = &e->domains[i];
            if (d->pub.execution_generation ==
                    request->execution_generation &&
                ef_domain_in_scope(d, &request->scope)) {
                dsel[dsel_n++] = d;
            }
        }
        if (dsel_n == 0u) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_EFFECT_DETAIL_HANDOVER_STATE, __LINE__);
        }
    }
    /* Eligible pending/unknown contributions in the selected domains. */
    for (i = 0u; i < e->contrib_count; ++i) {
        eff_contribution *c = &e->contribs[i];
        int in_scope = 0;
        for (j = 0u; j < dsel_n; ++j) {
            if (c->pub.effect_domain_id == dsel[j]->pub.domain_id) {
                in_scope = 1;
                break;
            }
        }
        if (!in_scope) {
            continue;
        }
        if (c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_ISOLATED ||
            (c->pub.flags &
             (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) != 0u) {
            eligible_total += 1u;
        }
    }
    if (request->contribution_count > 0u) {
        for (i = 0u; i < request->contribution_count && err == LV_OK; ++i) {
            eff_contribution *c;
            uint32_t k;
            int dup = 0;
            uint64_t cid = request->contribution_ids[i];
            if (cid == 0u) {
                err = ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                              LVMPS_EFFECT_DETAIL_ARGS, line);
                break;
            }
            for (k = 0u; k < sel_n; ++k) {
                if (sel[k]->pub.contribution_id == cid) {
                    dup = 1;
                    break;
                }
            }
            if (dup) {
                continue;
            }
            c = ef_find_contrib(e, cid);
            if (c == NULL) {
                err = ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                              LVMPS_EFFECT_DETAIL_RECORD_MISSING, line);
                break;
            }
            {
                int in_scope = 0;
                for (j = 0u; j < dsel_n; ++j) {
                    if (c->pub.effect_domain_id ==
                        dsel[j]->pub.domain_id) {
                        in_scope = 1;
                        break;
                    }
                }
                if (!in_scope ||
                    c->pub.execution_generation !=
                        request->execution_generation) {
                    err = ef_fail(diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_OUT_OF_SCOPE,
                                  LVMPS_EFFECT_DETAIL_HANDOVER_STATE, line);
                    break;
                }
            }
            if (c->pub.responsible_hash != old_hash ||
                strcmp(c->pub.responsible, request->old_responsible) != 0) {
                err = ef_fail(diag, LV_E_OWNER_MISMATCH,
                              LV_REASON_OWNER_MISMATCH,
                              LVMPS_EFFECT_DETAIL_NOT_RESPONSIBLE, line);
                break;
            }
            if (!(c->pub.state == (uint32_t)LV_CONTRIBUTION_APPLIED ||
                  c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
                  c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
                  c->pub.state == (uint32_t)LV_CONTRIBUTION_ISOLATED ||
                  (c->pub.flags &
                   (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) !=
                      0u)) {
                err = ef_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE,
                              LVMPS_EFFECT_DETAIL_HANDOVER_STATE, line);
                break;
            }
            if (sel_n >= 512u) {
                err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                              LVMPS_EFFECT_DETAIL_CAPACITY, line);
                break;
            }
            sel[sel_n++] = c;
        }
    } else {
        for (i = 0u; i < e->contrib_count && sel_n < 512u; ++i) {
            eff_contribution *c = &e->contribs[i];
            int in_scope = 0;
            for (j = 0u; j < dsel_n; ++j) {
                if (c->pub.effect_domain_id == dsel[j]->pub.domain_id) {
                    in_scope = 1;
                    break;
                }
            }
            if (!in_scope) {
                continue;
            }
            if (c->pub.responsible_hash != old_hash ||
                strcmp(c->pub.responsible, request->old_responsible) != 0) {
                continue;
            }
            if (c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
                c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
                c->pub.state == (uint32_t)LV_CONTRIBUTION_ISOLATED ||
                (c->pub.flags &
                 (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) !=
                    0u) {
                sel[sel_n++] = c;
            }
        }
    }
    if (err != LV_OK) {
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    if (sel_n == 0u) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_HANDOVER_STATE, __LINE__);
    }
    if (request->required_durability == (uint32_t)LV_AT0_CONTEXT) {
        for (i = 0u; i < sel_n; ++i) {
            if ((sel[i]->pub.flags &
                 (uint32_t)LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL) == 0u) {
                (void)pthread_mutex_unlock(&e->lock);
                return ef_fail(diag, LV_E_OUT_OF_SCOPE,
                               LV_REASON_MISSING_COVERAGE,
                               LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT,
                               __LINE__);
            }
        }
    }
    handover_ref = e->next_handover_ref;
    if (handover_ref == 0u) {
        handover_ref = 1u;
    }
    e->next_handover_ref = handover_ref + 1u;
    if (e->next_handover_ref == 0u) {
        e->next_handover_ref = 1u;
    }
    /* Affected domains: unique domains of selected contributions. */
    for (i = 0u; i < sel_n && affected_d_n < 64u; ++i) {
        eff_domain *d = ef_find_domain(e, sel[i]->pub.effect_domain_id);
        int seen = 0;
        for (j = 0u; j < affected_d_n; ++j) {
            if (affected_d[j] == d) {
                seen = 1;
                break;
            }
        }
        if (!seen && d != NULL) {
            affected_d[affected_d_n++] = d;
        }
    }
    memset(saved_c, 0, sizeof(saved_c));
    memset(saved_r, 0, sizeof(saved_r));
    memset(new_c_resp, 0, sizeof(new_c_resp));
    memset(new_r_resp, 0, sizeof(new_r_resp));
    memset(new_d_resp, 0, sizeof(new_d_resp));
    memset(new_d_ev, 0, sizeof(new_d_ev));
    for (i = 0u; i < sel_n; ++i) {
        eff_contribution *c = sel[i];
        eff_record *r = ef_find_record(e, c->pub.disposal.record_id);
        if (r == NULL) {
            err = ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          LVMPS_EFFECT_DETAIL_RECORD_MISSING, line);
            break;
        }
        saved_c[i] = c->pub;
        saved_r[i] = r->pub;
        old_c_resp[i] = c->responsible;
        old_r_resp[i] = r->responsible;
        new_c_resp[i] = ef_strdup_n(request->new_responsible,
                                    LVMPS_EFFECT_RESPONSIBLE_MAX);
        new_r_resp[i] = ef_strdup_n(request->new_responsible,
                                    LVMPS_EFFECT_RESPONSIBLE_MAX);
        if (new_c_resp[i] == NULL || new_r_resp[i] == NULL) {
            err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          LVMPS_EFFECT_DETAIL_CAPACITY, line);
            break;
        }
        c->responsible = new_c_resp[i];
        c->pub.responsible = new_c_resp[i];
        c->pub.responsible_hash = new_hash;
        c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_TRANSFERRED;
        c->pub.handover_ref = handover_ref;
        r->responsible = new_r_resp[i];
        r->pub.responsible = new_r_resp[i];
        r->pub.responsible_hash = new_hash;
        r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_TRANSFERRED;
        r->pub.handover_ref = handover_ref;
        c->pub.updated_at = now;
        r->pub.updated_at = now;
        r->pub.record_generation += 1u;
        c->pub.record_generation = r->pub.record_generation;
        c->pub.disposal.record_generation = r->pub.record_generation;
        c->pub.content_hash = lvmps_effect_contribution_content_hash(&c->pub);
        r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
    }
    if (err == LV_OK) {
        for (i = 0u; i < sel_n; ++i) {
            eff_contribution *c = sel[i];
            eff_record *r = ef_find_record(e, c->pub.disposal.record_id);
            err = ef_persist_pair(e, EF_CONTAINER_KIND_TRANSFER,
                                  (uint32_t)LV_LOG_KIND_OBSERVATION,
                                  request->required_durability, &c->pub,
                                  &r->pub, &last_seq, &achieved, diag);
            if (err != LV_OK) {
                break;
            }
        }
    }
    /* Domain snapshots (flags/responsible/handover evidence). */
    if (err == LV_OK) {
        for (i = 0u; i < affected_d_n && err == LV_OK; ++i) {
            eff_domain *d = affected_d[i];
            lv_evidence evtmp;
            uint8_t *enc = NULL;
            size_t enc_len = 0u;
            const uint8_t *parts[1];
            size_t lens[1];
            lv_op_id zop;
            old_d_resp[i] = d->responsible;
            old_d_ev[i] = d->ev;
            old_d_ev_len[i] = d->ev_len;
            saved_d[i] = d->pub;
            new_d_resp[i] = ef_strdup_n(request->new_responsible,
                                        LVMPS_EFFECT_RESPONSIBLE_MAX);
            if (new_d_resp[i] == NULL) {
                err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                              LVMPS_EFFECT_DETAIL_CAPACITY, line);
                break;
            }
            memset(&evtmp, 0, sizeof(evtmp));
            {
                uint8_t *evp = NULL;
                size_t evl = 0u;
                lv_err eerr = ef_ev_copy(&evtmp, &evp, &evl,
                                         &request->takeover_evidence);
                if (eerr != LV_OK) {
                    err = ef_fail(diag, LV_E_ARENA_FULL,
                                  LV_REASON_CAPACITY,
                                  LVMPS_EFFECT_DETAIL_CAPACITY, line);
                    break;
                }
                new_d_ev[i] = evp;
                new_d_ev_len[i] = evl;
            }
            d->responsible = new_d_resp[i];
            d->pub.responsible = new_d_resp[i];
            d->pub.responsible_hash = new_hash;
            d->pub.flags |= (uint32_t)LV_EFFECT_DOMAIN_FLAG_TRANSFERRED;
            d->pub.handover_ref = handover_ref;
            d->pub.evidence.kind = request->takeover_evidence.kind;
            d->pub.evidence.version = request->takeover_evidence.version;
            d->pub.evidence.flags = request->takeover_evidence.flags;
            d->pub.evidence.len = new_d_ev_len[i];
            d->pub.evidence.data = new_d_ev_len[i] > 0u ? new_d_ev[i] : NULL;
            d->pub.evidence.digest = new_d_ev_len[i] > 0u
                                         ? lvmps_fnv1a64(new_d_ev[i],
                                                         new_d_ev_len[i])
                                         : 0u;
            d->ev = new_d_ev[i];
            d->ev_len = new_d_ev_len[i];
            err = lvmps_effect_domain_encode(&d->pub, &enc, &enc_len);
            if (err == LV_OK) {
                memset(&zop, 0, sizeof(zop));
                parts[0] = enc;
                lens[0] = enc_len;
                err = ef_persist_parts(e, EF_CONTAINER_KIND_DOMAIN,
                                       (uint32_t)LV_LOG_KIND_OBSERVATION,
                                       request->required_durability, 1u,
                                       parts, lens, 0u, &zop, &d->pub.owner,
                                       &last_seq, &achieved, diag);
                free(enc);
            } else {
                err = ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                              LVMPS_EFFECT_DETAIL_CAPACITY, line);
            }
        }
    }
    if (err != LV_OK) {
        for (i = 0u; i < sel_n; ++i) {
            eff_contribution *c = sel[i];
            eff_record *r = ef_find_record(e, c->pub.disposal.record_id);
            if (old_c_resp[i] != NULL) {
                c->responsible = old_c_resp[i];
            }
            if (old_r_resp[i] != NULL) {
                r->responsible = old_r_resp[i];
            }
            c->pub = saved_c[i];
            r->pub = saved_r[i];
            free(new_c_resp[i]);
            free(new_r_resp[i]);
        }
        for (i = 0u; i < affected_d_n; ++i) {
            if (new_d_resp[i] != NULL) {
                eff_domain *d = affected_d[i];
                d->responsible = old_d_resp[i];
                d->pub = saved_d[i];
                free(new_d_resp[i]);
                free(new_d_ev[i]);
                (void)d;
            }
        }
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    for (i = 0u; i < sel_n; ++i) {
        free(old_c_resp[i]);
        free(old_r_resp[i]);
    }
    for (i = 0u; i < affected_d_n; ++i) {
        eff_domain *d = affected_d[i];
        free(old_d_resp[i]);
        free(old_d_ev[i]);
        (void)d;
    }
    remaining = eligible_total > sel_n ? eligible_total - sel_n : 0u;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->flags = (uint32_t)LV_EFFECT_TRANSFER_FLAG_ACCEPTED |
                     (uint32_t)LV_EFFECT_TRANSFER_FLAG_OLD_LOST_WRITE;
        out->transferred = sel_n;
        out->remaining = remaining;
        out->handover_ref = handover_ref;
        out->ledger_sequence = last_seq;
        out->evidence = request->takeover_evidence;
    }
    if (e->stats.transfers <= UINT64_MAX - sel_n) {
        e->stats.transfers += sel_n;
    }
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

/* ============================================================ begin API */
static void ef_free_contribution_fields(eff_contribution *c)
{
    free(c->target_ref);
    ef_blob_free(&c->read_set);
    ef_blob_free(&c->write_set);
    ef_blob_free(&c->observable);
    free(c->deps);
    free(c->responsible);
    free(c->idem_scope);
    free(c->dedup_key);
    free(c->resolution_source);
    free(c->ev);
    free(c->res_ev);
    free(c->last_observed);
    free(c->last_residual);
    free(c->apply_ev);
    free(c->shadow_observed);
    memset(c, 0, sizeof(*c));
}

static void ef_free_record_fields(eff_record *r)
{
    free(r->entry_ref);
    free(r->target_ref);
    ef_blob_free(&r->baseline);
    ef_blob_free(&r->compensation);
    ef_blob_free(&r->canonical_input);
    free(r->responsible);
    free(r->idem_scope);
    free(r->dedup_key);
    free(r->shadow_ev);
    free(r->disposal_ev);
    free(r->last_observed);
    memset(r, 0, sizeof(*r));
}

static int ef_begin_matches(const eff_contribution *c, const eff_record *r,
                            const lv_effect_begin_request *q,
                            const eff_template *t, uint64_t responsible_hash,
                            uint32_t context_flag)
{
    lv_cell_id ro;
    uint32_t i;
    uint32_t cflags;
    if (c->pub.effect_domain_id != q->effect_domain_id ||
        c->pub.execution_generation != q->execution_generation ||
        memcmp(&c->pub.domain, &q->domain, sizeof(q->domain)) != 0 ||
        memcmp(&c->pub.task, &q->task, sizeof(q->task)) != 0 ||
        memcmp(&c->pub.instance, &q->instance, sizeof(q->instance)) != 0) {
        return 0;
    }
    ro = q->resource_owner;
    if (ef_cell_zero(&ro)) {
        ro = q->domain;
    }
    if (memcmp(&c->pub.resource_owner, &ro, sizeof(ro)) != 0 ||
        c->pub.version != q->version ||
        c->pub.target_generation != q->target_generation ||
        c->pub.expected_version != q->expected_version ||
        strcmp(c->pub.target_ref, q->target_ref) != 0 ||
        c->pub.boundary != t->pub.boundary ||
        c->pub.disposal_kind != t->pub.disposal_kind ||
        c->pub.effect_kind != t->pub.effect_kind ||
        r->pub.template_id != t->pub.template_id ||
        r->pub.template_version != t->pub.template_version ||
        r->pub.template_hash != t->pub.content_hash ||
        c->pub.responsible_hash != responsible_hash ||
        c->pub.dep_count != q->dep_count) {
        return 0;
    }
    if (q->dep_count > 0u) {
        for (i = 0u; i < q->dep_count; ++i) {
            if (c->pub.deps[i].contribution_id !=
                    q->deps[i].contribution_id ||
                c->pub.deps[i].kind != q->deps[i].kind ||
                c->pub.deps[i].flags != q->deps[i].flags) {
                return 0;
            }
        }
    }
    if (!ef_blob_equal(&r->baseline, &q->baseline) ||
        !ef_blob_equal(&r->compensation, &q->compensation) ||
        !ef_blob_equal(&r->canonical_input, &q->canonical_input) ||
        !ef_blob_equal(&c->read_set, &q->read_set) ||
        !ef_blob_equal(&c->write_set, &q->write_set) ||
        !ef_blob_equal(&c->observable, &q->observable)) {
        return 0;
    }
    cflags = 0u;
    if ((q->flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE) != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_SHARED_WRITE;
    }
    if ((q->flags &
         (uint32_t)LV_EFFECT_BEGIN_FLAG_EXCLUSIVE_RECOVERY_RIGHT) != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT;
    }
    if ((q->flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_ALIASED) != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_ALIASED;
    }
    if ((q->flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_CONTEXT_LOCAL) != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL;
    }
    if ((c->pub.flags & (cflags | (uint32_t)LV_CONTRIBUTION_FLAG_SHARED_WRITE |
                         (uint32_t)LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT |
                         (uint32_t)LV_CONTRIBUTION_FLAG_ALIASED |
                         (uint32_t)LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL)) !=
        cflags) {
        return 0;
    }
    if (t->pub.idempotent != 0u) {
        if (q->idempotency_scope == NULL || c->idem_scope == NULL ||
            strcmp(c->idem_scope, q->idempotency_scope) != 0 ||
            q->dedup_key == NULL || c->dedup_key == NULL ||
            strcmp(c->dedup_key, q->dedup_key) != 0) {
            return 0;
        }
    } else if ((q->idempotency_scope != NULL &&
                q->idempotency_scope[0] != '\0') ||
               (q->dedup_key != NULL && q->dedup_key[0] != '\0')) {
        return 0;
    }
    (void)responsible_hash;
    (void)context_flag;
    return 1;
}

static void ef_begin_out(const eff_contribution *c, const eff_record *r,
                         lv_effect_begin_result *out, uint32_t extra_flags)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = extra_flags;
    out->state = c->pub.state;
    out->record_state = r->pub.state;
    out->contribution_id = c->pub.contribution_id;
    out->disposal_record_id = r->pub.record_id;
    out->record_generation = c->pub.record_generation;
    out->effect_domain_id = c->pub.effect_domain_id;
    out->disposal = c->pub.disposal;
    out->persisted = c->persisted;
    out->achieved_durability = c->achieved_durability;
    out->evidence = c->pub.evidence;
}

static lv_err op_begin_operation(lv_effects *e,
                                 const lv_effect_begin_request *q,
                                 lv_effect_begin_result *out, lv_diag *diag)
{
    eff_domain *d;
    eff_template *t;
    eff_contribution *ex;
    eff_contribution *c;
    eff_record *r;
    lv_mono_time now;
    lv_cell_id ro;
    uint32_t flags;
    uint32_t cflags;
    uint32_t rflags;
    uint64_t responsible_hash;
    uint32_t required;
    uint32_t achieved = 0u;
    uint64_t seq = 0u;
    lv_err err;
    uint32_t i;
    int context_local;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (e == NULL || q == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (q->struct_size != (uint32_t)sizeof(*q) ||
        (q->flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_RESERVED_MASK) != 0u ||
        q->reserved0 != 0u || q->reserved1 != 0u || q->reserved2 != 0u ||
        q->effect_domain_id == 0u ||
        !lvmps_cell_id_valid(q->domain) ||
        !ef_cell_valid_or_zero(&q->task) ||
        !lvmps_cell_id_valid(q->instance) ||
        !ef_cell_valid_or_zero(&q->resource_owner) ||
        q->execution_generation == 0u || !lvmps_op_id_valid(q->op) ||
        q->template_id == 0u || q->template_version == 0u ||
        q->target_ref == NULL || q->target_ref[0] == '\0' ||
        strlen(q->target_ref) > LVMPS_EFFECT_TARGET_REF_MAX ||
        q->dep_count > LVMPS_EFFECT_MAX_DEPS ||
        (q->dep_count > 0u && q->deps == NULL) ||
        q->recovery_version == 0u || q->responsible == NULL ||
        q->responsible[0] == '\0' ||
        strlen(q->responsible) > LVMPS_EFFECT_RESPONSIBLE_MAX ||
        q->required_durability > (uint32_t)LV_AT4_CROSS_REPO ||
        !ef_ev_ok(&q->evidence)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < q->dep_count; ++i) {
        if (q->deps[i].contribution_id == 0u ||
            q->deps[i].kind < (uint32_t)LV_EFFECT_DEP_PREDECESSOR ||
            q->deps[i].kind > (uint32_t)LV_EFFECT_DEP_ALIAS ||
            q->deps[i].flags != 0u) {
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    }
    if ((q->idempotency_scope != NULL &&
         strlen(q->idempotency_scope) > LVMPS_EFFECT_IDEMPOTENCY_SCOPE_MAX) ||
        (q->dedup_key != NULL &&
         strlen(q->dedup_key) > LVMPS_EFFECT_DEDUP_KEY_MAX)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (ef_blob_validate(&q->baseline) != LV_OK ||
        ef_blob_validate(&q->compensation) != LV_OK ||
        ef_blob_validate(&q->canonical_input) != LV_OK ||
        ef_blob_validate(&q->read_set) != LV_OK ||
        ef_blob_validate(&q->write_set) != LV_OK ||
        ef_blob_validate(&q->observable) != LV_OK) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (q->response_deadline.ns != 0u && q->response_deadline.boot_generation ==
                                             0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    required = q->required_durability;
    context_local =
        (q->flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_CONTEXT_LOCAL) != 0u;
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    d = ef_find_domain(e, q->effect_domain_id);
    if (d == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_DOMAIN_MISSING, __LINE__);
    }
    if (d->pub.state == (uint32_t)LV_EFFECT_DOMAIN_CLOSED) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_DESTROYED, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_DOMAIN_CLOSED, __LINE__);
    }
    if (d->pub.state == (uint32_t)LV_EFFECT_DOMAIN_CLOSING) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_DOMAIN_CLOSED, __LINE__);
    }
    if (d->pub.state == (uint32_t)LV_EFFECT_DOMAIN_ISOLATED) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_DOMAIN_STATE, __LINE__);
    }
    if (memcmp(&d->pub.owner, &q->domain, sizeof(q->domain)) != 0 ||
        memcmp(&d->pub.task, &q->task, sizeof(q->task)) != 0 ||
        memcmp(&d->pub.instance, &q->instance, sizeof(q->instance)) != 0 ||
        d->pub.execution_generation != q->execution_generation) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_EFFECT_DETAIL_DOMAIN_STATE, __LINE__);
    }
    if (q->response_deadline.ns != 0u &&
        q->response_deadline.boot_generation != now.boot_generation) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED, __LINE__);
    }
    t = ef_find_template(e, q->template_id, q->template_version);
    if (t == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_EFFECT_DETAIL_TEMPLATE_MISSING, __LINE__);
    }
    if (t->pub.boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        if (q->baseline.len == 0u) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           LVMPS_EFFECT_DETAIL_BASELINE_MISSING, __LINE__);
        }
        if (q->compensation.len != 0u) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
        }
        if (q->canonical_input.len == 0u) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    } else {
        if (q->compensation.len == 0u) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                           LVMPS_EFFECT_DETAIL_COMPENSATION_MISSING, __LINE__);
        }
        if (q->baseline.len != 0u) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                           LVMPS_EFFECT_DETAIL_BOUNDARY_MISMATCH, __LINE__);
        }
    }
    if (t->pub.idempotent != 0u) {
        if (q->idempotency_scope == NULL ||
            q->idempotency_scope[0] == '\0' || q->dedup_key == NULL ||
            q->dedup_key[0] == '\0' ||
            !ef_prefix_scope_ok(t->pub.idempotency_scope,
                                q->idempotency_scope)) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    } else if ((q->idempotency_scope != NULL &&
                q->idempotency_scope[0] != '\0') ||
               (q->dedup_key != NULL && q->dedup_key[0] != '\0')) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (context_local &&
        (t->pub.flags & (uint32_t)LV_EFFECT_TEMPLATE_FLAG_CONTEXT_LOCAL) ==
            0u) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    if (required == (uint32_t)LV_AT0_CONTEXT && !context_local) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    if ((t->pub.boundary == (uint32_t)LV_EFFECT_OUT_OF_BOUND ||
         t->pub.effect_kind == (uint32_t)LV_EFFECT_EXTERNAL) &&
        required < (uint32_t)LV_AT2_MULTI_FILE) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE &&
        (e->cfg.store == NULL || e->cfg.store_handle == NULL ||
         e->cfg.store->append_log == NULL)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    responsible_hash = ef_hash_str(q->responsible);
    ex = ef_find_contrib_by_op(e, &q->op);
    if (ex != NULL) {
        eff_record *er = ef_find_record(e, ex->pub.disposal.record_id);
        if (er != NULL &&
            ef_begin_matches(ex, er, q, t, responsible_hash, 0u) != 0) {
            if (out != NULL) {
                ef_begin_out(ex, er, out,
                             (uint32_t)LV_EFFECT_BEGIN_RESULT_FLAG_IDEMPOTENT);
            }
            if (e->stats.begins_idempotent != UINT64_MAX) {
                e->stats.begins_idempotent += 1u;
            }
            (void)pthread_mutex_unlock(&e->lock);
            ef_ok(diag);
            return LV_OK;
        }
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_EFFECT_DETAIL_RECORD_CONFLICT, __LINE__);
    }
    if (e->contrib_count >= e->cfg.max_contributions ||
        e->record_count >= e->cfg.max_disposal_records) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    ro = q->resource_owner;
    if (ef_cell_zero(&ro)) {
        ro = q->domain;
    }
    flags = q->flags;
    cflags = 0u;
    if (t->pub.queryable != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_QUERYABLE;
    }
    if (t->pub.idempotent != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_IDEMPOTENT;
    }
    if ((flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE) != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_SHARED_WRITE;
    }
    if ((flags &
         (uint32_t)LV_EFFECT_BEGIN_FLAG_EXCLUSIVE_RECOVERY_RIGHT) != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT;
    }
    if ((flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_ALIASED) != 0u) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_ALIASED;
    }
    if (t->pub.boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_REQUIRED;
    }
    if (t->pub.effect_kind == (uint32_t)LV_EFFECT_EXTERNAL ||
        t->pub.boundary == (uint32_t)LV_EFFECT_OUT_OF_BOUND) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_EXTERNAL_EFFECT;
    }
    if (context_local) {
        cflags |= (uint32_t)LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL;
    }
    rflags = 0u;
    if (context_local) {
        rflags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_CONTEXT_LOCAL;
    }
    if ((flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_SHARED_WRITE) != 0u) {
        rflags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_SHARED_WRITE;
    }
    if ((flags &
         (uint32_t)LV_EFFECT_BEGIN_FLAG_EXCLUSIVE_RECOVERY_RIGHT) != 0u) {
        rflags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_EXCLUSIVE_RECOVERY_RIGHT;
    }
    if ((flags & (uint32_t)LV_EFFECT_BEGIN_FLAG_ALIASED) != 0u) {
        rflags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_ALIASED;
    }
    if (t->pub.boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        rflags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_SHADOW_REQUIRED;
    }
    if ((t->pub.flags &
         (uint32_t)LV_EFFECT_TEMPLATE_FLAG_EXTERNAL_FORWARD) != 0u) {
        rflags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_EXTERNAL_FORWARD;
    }
    c = &e->contribs[e->contrib_count];
    r = &e->records[e->record_count];
    memset(c, 0, sizeof(*c));
    memset(r, 0, sizeof(*r));
    c->pub.struct_size = (uint32_t)sizeof(c->pub);
    c->pub.flags = cflags;
    c->pub.state = (uint32_t)LV_CONTRIBUTION_REGISTERED;
    c->pub.disposal_kind = t->pub.disposal_kind;
    c->pub.boundary = t->pub.boundary;
    c->pub.effect_kind = t->pub.effect_kind;
    c->pub.resolution = (uint32_t)LV_RESOLUTION_UNKNOWN;
    c->pub.contribution_id = e->next_contribution_id;
    if (c->pub.contribution_id == 0u) {
        c->pub.contribution_id = 1u;
    }
    e->next_contribution_id = c->pub.contribution_id + 1u;
    if (e->next_contribution_id == 0u) {
        e->next_contribution_id = 1u;
    }
    r->pub.record_id = e->next_record_id;
    if (r->pub.record_id == 0u) {
        r->pub.record_id = 1u;
    }
    e->next_record_id = r->pub.record_id + 1u;
    if (e->next_record_id == 0u) {
        e->next_record_id = 1u;
    }
    c->pub.effect_domain_id = d->pub.domain_id;
    c->pub.domain = q->domain;
    c->pub.task = q->task;
    c->pub.instance = q->instance;
    c->pub.resource_owner = ro;
    c->pub.execution_generation = q->execution_generation;
    c->pub.op = q->op;
    c->pub.commit_ref = q->commit_ref;
    c->target_ref = ef_strdup_n(q->target_ref, LVMPS_EFFECT_TARGET_REF_MAX);
    c->responsible = ef_strdup_n(q->responsible, LVMPS_EFFECT_RESPONSIBLE_MAX);
    if (c->target_ref == NULL || c->responsible == NULL) {
        err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                      LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
        goto fail_begin;
    }
    c->pub.target_ref = c->target_ref;
    c->pub.target_ref_hash = ef_hash_str(c->target_ref);
    c->pub.target_generation = q->target_generation;
    c->pub.expected_version = q->expected_version;
    err = ef_blob_copy(&c->read_set, &c->pub.read_set, &q->read_set);
    if (err == LV_OK) {
        err = ef_blob_copy(&c->write_set, &c->pub.write_set, &q->write_set);
    }
    if (err == LV_OK) {
        err = ef_blob_copy(&c->observable, &c->pub.observable,
                           &q->observable);
    }
    if (err == LV_OK) {
        err = ef_blob_copy(&r->baseline, &r->pub.baseline, &q->baseline);
    }
    if (err == LV_OK) {
        err = ef_blob_copy(&r->compensation, &r->pub.compensation,
                           &q->compensation);
    }
    if (err == LV_OK) {
        err = ef_blob_copy(&r->canonical_input, &r->pub.canonical_input,
                           &q->canonical_input);
    }
    if (err != LV_OK) {
        err = ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                      LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        goto fail_begin;
    }
    c->pub.version = q->version;
    if (q->dep_count > 0u) {
        c->deps = (lv_contribution_dep *)calloc(q->dep_count,
                                                sizeof(*c->deps));
        if (c->deps == NULL) {
            err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
            goto fail_begin;
        }
        memcpy(c->deps, q->deps, (size_t)q->dep_count * sizeof(*c->deps));
        c->pub.deps = c->deps;
        c->pub.dep_count = q->dep_count;
    }
    c->pub.disposal.template_id = t->pub.template_id;
    c->pub.disposal.template_version = t->pub.template_version;
    c->pub.disposal.template_hash = t->pub.content_hash;
    c->pub.disposal.record_id = r->pub.record_id;
    c->pub.disposal.record_generation = 1u;
    c->pub.responsible = c->responsible;
    c->pub.responsible_hash = responsible_hash;
    if (t->pub.idempotent != 0u) {
        c->idem_scope = ef_strdup_n(q->idempotency_scope,
                                    LVMPS_EFFECT_IDEMPOTENCY_SCOPE_MAX);
        c->dedup_key = ef_strdup_n(q->dedup_key, LVMPS_EFFECT_DEDUP_KEY_MAX);
        if (c->idem_scope == NULL || c->dedup_key == NULL) {
            err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
            goto fail_begin;
        }
        c->pub.idempotency_scope = c->idem_scope;
        c->pub.idempotency_scope_hash = ef_hash_str(c->idem_scope);
        c->pub.dedup_key = c->dedup_key;
        c->pub.dedup_key_hash = ef_hash_str(c->dedup_key);
    }
    {
        lv_evidence tmp;
        memset(&tmp, 0, sizeof(tmp));
        err = ef_ev_copy(&tmp, &c->ev, &c->ev_len, &q->evidence);
        if (err != LV_OK) {
            err = ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                          LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
            goto fail_begin;
        }
        c->pub.evidence = tmp;
    }
    c->pub.created_at = now;
    c->pub.updated_at = now;
    c->pub.response_deadline = q->response_deadline;
    c->pub.record_generation = 1u;
    c->required_durability = required;
    c->created_seq = e->next_created_seq++;

    r->pub.struct_size = (uint32_t)sizeof(r->pub);
    r->pub.flags = rflags;
    r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_REGISTERED;
    r->pub.disposal_kind = t->pub.disposal_kind;
    r->pub.boundary = t->pub.boundary;
    r->pub.effect_kind = t->pub.effect_kind;
    r->pub.queryable = t->pub.queryable;
    r->pub.idempotent = t->pub.idempotent;
    r->pub.record_generation = 1u;
    r->pub.contribution_id = c->pub.contribution_id;
    r->pub.effect_domain_id = c->pub.effect_domain_id;
    r->pub.op = q->op;
    r->pub.domain = q->domain;
    r->pub.task = q->task;
    r->pub.instance = q->instance;
    r->pub.execution_generation = q->execution_generation;
    r->pub.template_id = t->pub.template_id;
    r->pub.template_version = t->pub.template_version;
    r->pub.template_hash = t->pub.content_hash;
    r->entry_ref = ef_strdup_n(t->entry_ref, LVMPS_EFFECT_ENTRY_REF_MAX);
    r->target_ref = ef_strdup_n(q->target_ref, LVMPS_EFFECT_TARGET_REF_MAX);
    r->responsible = ef_strdup_n(q->responsible, LVMPS_EFFECT_RESPONSIBLE_MAX);
    if (r->entry_ref == NULL || r->target_ref == NULL ||
        r->responsible == NULL) {
        err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                      LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
        goto fail_begin;
    }
    r->pub.entry.kind = t->pub.entry.kind;
    r->pub.entry.path_class = t->pub.entry.path_class;
    r->pub.entry.api_version = t->pub.entry.api_version;
    r->pub.entry.flags = 0u;
    r->pub.entry.entry_ref = r->entry_ref;
    r->pub.entry.entry_ref_hash = ef_hash_str(r->entry_ref);
    r->pub.entry.provider_id_hash = t->pub.entry.provider_id_hash;
    r->pub.entry.provider_version = t->pub.entry.provider_version;
    r->pub.entry.reserved = 0u;
    r->pub.target_ref = r->target_ref;
    r->pub.target_ref_hash = ef_hash_str(r->target_ref);
    r->pub.target_generation = q->target_generation;
    r->pub.expected_version = q->expected_version;
    r->pub.recovery_version = q->recovery_version;
    r->pub.responsible = r->responsible;
    r->pub.responsible_hash = responsible_hash;
    if (t->pub.idempotent != 0u) {
        r->idem_scope = ef_strdup_n(q->idempotency_scope,
                                    LVMPS_EFFECT_IDEMPOTENCY_SCOPE_MAX);
        r->dedup_key = ef_strdup_n(q->dedup_key, LVMPS_EFFECT_DEDUP_KEY_MAX);
        if (r->idem_scope == NULL || r->dedup_key == NULL) {
            err = ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
            goto fail_begin;
        }
        r->pub.idempotency_scope = r->idem_scope;
        r->pub.idempotency_scope_hash = ef_hash_str(r->idem_scope);
        r->pub.dedup_key = r->dedup_key;
        r->pub.dedup_key_hash = ef_hash_str(r->dedup_key);
    }
    r->pub.created_at = now;
    r->pub.updated_at = now;
    r->pub.response_deadline = q->response_deadline;
    r->required_durability = required;
    c->pub.content_hash = lvmps_effect_contribution_content_hash(&c->pub);
    r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
    err = ef_persist_pair(e, EF_CONTAINER_KIND_BEGIN,
                          (uint32_t)LV_LOG_KIND_INTENT, required, &c->pub,
                          &r->pub, &seq, &achieved, diag);
    if (err != LV_OK) {
        goto fail_begin;
    }
    if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE) {
        c->persisted = 1u;
        r->persisted = 1u;
        c->achieved_durability = achieved;
        r->achieved_durability = achieved;
    }
    e->contrib_count += 1u;
    e->record_count += 1u;
    ef_recount_domain(e, d);
    if (e->stats.begins != UINT64_MAX) {
        e->stats.begins += 1u;
    }
    if (out != NULL) {
        ef_begin_out(c, r, out, 0u);
    }
    (void)seq;
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;

fail_begin:
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->flags = (uint32_t)LV_EFFECT_BEGIN_RESULT_FLAG_UNPERSISTED;
    }
    ef_free_contribution_fields(c);
    ef_free_record_fields(r);
    (void)pthread_mutex_unlock(&e->lock);
    return err;
}

/* ========================================================== shadow API */
static void ef_build_call(const lv_contribution_record *c,
                          const lv_disposal_record *r, uint32_t call_flags,
                          uint32_t attempts, const lv_mono_time *deadline,
                          const lv_evidence *ev, const uint8_t *shadow_data,
                          size_t shadow_len, lv_disposal_call *call)
{
    memset(call, 0, sizeof(*call));
    call->struct_size = (uint32_t)sizeof(*call);
    call->flags = call_flags;
    call->disposal_kind = c->disposal_kind;
    call->boundary = c->boundary;
    call->attempts = attempts;
    call->contribution_id = c->contribution_id;
    call->disposal_record_id = r->record_id;
    call->record_generation = r->record_generation;
    call->template_id = r->template_id;
    call->template_version = r->template_version;
    call->template_hash = r->template_hash;
    call->op = c->op;
    call->domain = c->domain;
    call->task = c->task;
    call->instance = c->instance;
    call->execution_generation = c->execution_generation;
    call->target_ref = r->target_ref;
    call->target_ref_hash = r->target_ref_hash;
    call->target_generation = r->target_generation;
    call->expected_version = r->expected_version;
    call->baseline = r->baseline;
    call->compensation = r->compensation;
    call->canonical_input = r->canonical_input;
    call->shadow_target.codec = shadow_len > 0u ? 1u : 0u;
    call->shadow_target.data = shadow_len > 0u ? shadow_data : NULL;
    call->shadow_target.len = shadow_len;
    call->shadow_target.digest =
        shadow_len > 0u ? lvmps_fnv1a64(shadow_data, shadow_len) : 0u;
    call->recovery_version = r->recovery_version;
    call->deadline = *deadline;
    if (ev != NULL) {
        call->evidence = *ev;
    }
}

static int ef_call_result_callable(const lv_disposal_call_result *cr)
{
    if (cr->struct_size != 0u &&
        cr->struct_size != (uint32_t)sizeof(*cr)) {
        return 0;
    }
    if (cr->status != LV_OK) {
        return 0;
    }
    if (cr->outcome > (uint32_t)LV_EFFECT_DISPOSE_FAILED) {
        return 0;
    }
    if (cr->outcome == (uint32_t)LV_EFFECT_DISPOSE_FAILED ||
        cr->outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED ||
        cr->outcome == (uint32_t)LV_EFFECT_DISPOSE_SKIPPED) {
        return 0;
    }
    if (cr->postcondition > (uint32_t)LV_EFFECT_POSTCONDITION_FAILED) {
        return 0;
    }
    if ((cr->flags & (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESERVED_MASK) !=
        0u) {
        return 0;
    }
    return 1;
}

static lv_err ef_shadow_fail(lv_effects *e, lv_shadow_result *result,
                             lv_err err, lv_reason reason,
                             const char *detail, uint32_t flags,
                             uint32_t steps, uint64_t real_writes,
                             uint32_t first_kind, uint64_t first_off,
                             const uint8_t *observed, size_t observed_len,
                             const lv_contribution_record *cpub,
                             const char *fault_detail, lv_diag *diag)
{
    if (result != NULL) {
        memset(result, 0, sizeof(*result));
        result->struct_size = (uint32_t)sizeof(*result);
        result->flags = flags;
        result->passed = 0u;
        result->steps_done = steps;
        result->real_writes = real_writes;
        result->first_diff_kind = first_kind;
        result->first_diff_offset = first_off;
        result->observed.data = observed_len > 0u ? observed : NULL;
        result->observed.len = observed_len;
        result->observed.digest = observed_len > 0u
                                      ? lvmps_fnv1a64(observed, observed_len)
                                      : 0u;
    }
    if (e != NULL) {
        if (e->stats.shadows_failed != UINT64_MAX) {
            e->stats.shadows_failed += 1u;
        }
        (void)ef_emit_fault(e, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                            (uint32_t)LV_FAULT_CAT_CONSTRAINT,
                            LV_REASON_OUT_OF_SCOPE, cpub, cpub != NULL
                            ? cpub->contribution_id : 0u, 0u, fault_detail, diag);
    }
    return ef_fail(diag, err, reason, detail, __LINE__);
}

static lv_err op_shadow_validate(lv_effects *e, const lv_shadow_request *request,
                                 lv_shadow_result *result, lv_diag *diag)
{
    lv_shadow_request rq;
    lv_shadow_probe probe;
    eff_contribution *c;
    eff_record *r;
    eff_template *t;
    eff_domain *d;
    lv_contribution_record cpub;
    lv_disposal_record rpub;
    lv_effect_invoke_fn invoke = NULL;
    void *invoke_ctx = NULL;
    lv_disposal_call call;
    lv_disposal_call_result cr;
    lv_effect_blob iso;
    lv_effect_blob pre_snap;
    lv_effect_blob observed;
    lv_effect_blob post_snap;
    lv_effect_blob fp;
    lv_effect_blob fp2;
    lv_diag pd;
    lv_mono_time now;
    lv_mono_time deadline;
    uint32_t steps = 0u;
    uint32_t flags = 0u;
    uint64_t real_writes = 0u;
    uint64_t equal = 0u;
    uint64_t first_diff = 0u;
    uint64_t first_diff_kind = 0u;
    uint64_t isolated_writes = 0u;
    uint8_t *obs_copy = NULL;
    size_t obs_len = 0u;
    uint32_t required;
    uint64_t rec_gen_before;
    lv_err err = LV_OK;
    lv_err fail_err = LV_E_INTERNAL;
    lv_reason fail_reason = LV_REASON_INTERNAL;
    const char *fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
    const char *fault_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
    int do_release = 0;

    if (e == NULL || request == NULL || result == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    memset(result, 0, sizeof(*result));
    result->struct_size = (uint32_t)sizeof(*result);
    memset(&iso, 0, sizeof(iso));
    memset(&pre_snap, 0, sizeof(pre_snap));
    memset(&observed, 0, sizeof(observed));
    memset(&post_snap, 0, sizeof(post_snap));
    memset(&fp, 0, sizeof(fp));
    memset(&fp2, 0, sizeof(fp2));
    memset(&pd, 0, sizeof(pd));
    memset(&cr, 0, sizeof(cr));
    memset(&call, 0, sizeof(call));
    rq = *request;
    if (rq.struct_size != (uint32_t)sizeof(rq) || rq.flags != 0u ||
        rq.reserved != 0u || rq.probe == NULL || rq.contribution_id == 0u ||
        rq.disposal_record_id == 0u || !lvmps_op_id_valid(rq.op) ||
        rq.target_ref == NULL || rq.target_ref[0] == '\0' ||
        rq.expected_record_generation == 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    probe = *rq.probe;
    if (probe.struct_size != (uint32_t)sizeof(probe) || probe.flags != 0u ||
        probe.reserved != 0u || probe.isolate == NULL ||
        probe.apply_forward == NULL || probe.snapshot == NULL ||
        probe.compare == NULL || probe.fingerprint_unbound == NULL ||
        probe.release == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (ef_blob_validate(&rq.canonical_input) != LV_OK ||
        ef_blob_validate(&rq.baseline) != LV_OK ||
        ef_blob_validate(&rq.unbound_fingerprint) != LV_OK ||
        ef_blob_validate(&rq.read_set) != LV_OK ||
        ef_blob_validate(&rq.write_set) != LV_OK ||
        !ef_ev_ok(&rq.evidence) ||
        rq.required_durability > (uint32_t)LV_AT4_CROSS_REPO) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    c = ef_find_contrib(e, rq.contribution_id);
    r = ef_find_record(e, rq.disposal_record_id);
    if (c == NULL || r == NULL || c->pub.disposal.record_id != r->pub.record_id ||
        r->pub.contribution_id != c->pub.contribution_id) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_RECORD_MISSING, __LINE__);
    }
    cpub = c->pub;
    rpub = r->pub;
    if (c->pub.record_generation != r->pub.record_generation ||
        r->pub.record_generation != rq.expected_record_generation) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_CONSTRAINT_CHANGED,
                              LV_REASON_CONSTRAINT_CHANGED,
                              LVMPS_EFFECT_DETAIL_SHADOW_STALE,
                              LV_SHADOW_RESULT_FLAG_STALE, 0u, 0u,
                              (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL, 0u,
                              &cpub, LVMPS_EFFECT_DETAIL_SHADOW_STALE, diag);
    }
    if (c->pub.state != (uint32_t)LV_CONTRIBUTION_REGISTERED ||
        r->pub.state != (uint32_t)LV_DISPOSAL_RECORD_REGISTERED) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_EFFECT_DETAIL_STATE,
                              LV_SHADOW_RESULT_FLAG_STALE, 0u, 0u,
                              (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL, 0u,
                              &cpub, LVMPS_EFFECT_DETAIL_STATE, diag);
    }
    if (c->pub.boundary != (uint32_t)LV_EFFECT_IN_BOUND) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MISSING_COVERAGE,
                              LVMPS_EFFECT_DETAIL_SHADOW_REQUIRED, 0u, 0u, 0u,
                              (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL, 0u,
                              &cpub, LVMPS_EFFECT_DETAIL_SHADOW_REQUIRED, diag);
    }
    if (c->pub.op.issuance_domain != rq.op.issuance_domain ||
        c->pub.op.boot_generation != rq.op.boot_generation ||
        c->pub.op.sequence != rq.op.sequence ||
        c->pub.disposal.template_id != rq.template_id ||
        c->pub.disposal.template_version != rq.template_version ||
        c->pub.disposal.template_hash != rq.template_hash ||
        strcmp(c->pub.target_ref, rq.target_ref) != 0 ||
        c->pub.target_generation != rq.target_generation ||
        c->pub.expected_version != rq.expected_version ||
        (rq.target_ref_hash != 0u &&
         rq.target_ref_hash != c->pub.target_ref_hash)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_CONSTRAINT_CHANGED,
                              LV_REASON_CONSTRAINT_CHANGED,
                              LVMPS_EFFECT_DETAIL_SHADOW_STALE,
                              LV_SHADOW_RESULT_FLAG_STALE, 0u, 0u,
                              (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL, 0u,
                              &cpub, LVMPS_EFFECT_DETAIL_SHADOW_STALE, diag);
    }
    if (!ef_blob_equal(&r->baseline, &rq.baseline) ||
        !ef_blob_equal(&r->canonical_input, &rq.canonical_input) ||
        !ef_blob_equal(&c->read_set, &rq.read_set) ||
        !ef_blob_equal(&c->write_set, &rq.write_set) ||
        r->pub.recovery_version != rq.recovery_version) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_CONSTRAINT_CHANGED,
                              LV_REASON_CONSTRAINT_CHANGED,
                              LVMPS_EFFECT_DETAIL_SHADOW_STALE,
                              LV_SHADOW_RESULT_FLAG_STALE, 0u, 0u,
                              (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL, 0u,
                              &cpub, LVMPS_EFFECT_DETAIL_SHADOW_STALE, diag);
    }
    d = ef_find_domain(e, c->pub.effect_domain_id);
    if (d == NULL ||
        d->pub.state != (uint32_t)LV_EFFECT_DOMAIN_OPEN) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_EFFECT_DETAIL_DOMAIN_STATE, 0u, 0u, 0u,
                              (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL, 0u,
                              &cpub, LVMPS_EFFECT_DETAIL_DOMAIN_STATE, diag);
    }
    t = ef_find_template(e, r->pub.template_id, r->pub.template_version);
    if (t == NULL || t->pub.content_hash != r->pub.template_hash) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              LVMPS_EFFECT_DETAIL_ENTRY_UNAVAILABLE, 0u, 0u,
                              0u, (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL, 0u,
                              &cpub, LVMPS_EFFECT_DETAIL_ENTRY_UNAVAILABLE,
                              diag);
    }
    deadline = rq.deadline.ns != 0u ? rq.deadline
                                    : r->pub.response_deadline;
    if (deadline.ns != 0u) {
        int ds = ef_deadline_state(&now, &deadline);
        if (ds != 0) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_shadow_fail(e, result, LV_E_LEASE_EXPIRED,
                                  LV_REASON_LEASE_EXPIRED,
                                  LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED,
                                  ds < 0 ? LV_SHADOW_RESULT_FLAG_STALE : 0u,
                                  0u, 0u, (uint32_t)LV_SHADOW_DIFF_NONE, 0u,
                                  NULL, 0u, &cpub,
                                  LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED, diag);
        }
    }
    required = rq.required_durability != 0u ? rq.required_durability
                                            : c->required_durability;
    if (required == (uint32_t)LV_AT0_CONTEXT &&
        (c->pub.flags & (uint32_t)LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL) == 0u) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_shadow_fail(e, result, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MISSING_COVERAGE,
                              LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, 0u,
                              0u, 0u, (uint32_t)LV_SHADOW_DIFF_NONE, 0u, NULL,
                              0u, &cpub,
                              LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT,
                              diag);
    }
    invoke = t->invoke;
    invoke_ctx = t->invoke_ctx;
    rec_gen_before = c->pub.record_generation;
    (void)pthread_mutex_unlock(&e->lock);

    /* Step 1: context/entry/domain/calling convention. */
    steps |= (uint32_t)LV_SHADOW_STEP_CTX_ENTRY;

    /* Step 2: read/write scope and affected objects (already matched the
     * frozen record above). */
    steps |= (uint32_t)LV_SHADOW_STEP_SCOPE;

    /* Step 3: fixed parameters/version/baseline/existence/alias/fingerprint. */
    err = probe.fingerprint_unbound(probe.ctx, &rq, &fp, &pd);
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    if (rq.unbound_fingerprint.len > 0u) {
        memset(&equal, 0, sizeof(equal));
        memset(&first_diff, 0, sizeof(first_diff));
        err = probe.compare(probe.ctx, rq.unbound_fingerprint, fp, &equal,
                            &first_diff, &pd);
        if (err != LV_OK) {
            fail_err = LV_E_OUT_OF_SCOPE;
            fail_reason = LV_REASON_OUT_OF_SCOPE;
            fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
            flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
            goto shadow_fail_out;
        }
        if (equal == 0u) {
            fail_err = LV_E_OUT_OF_SCOPE;
            fail_reason = LV_REASON_OUT_OF_SCOPE;
            fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_UNBOUND;
            flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_UNBOUND_CHANGED;
            first_diff_kind = (uint32_t)LV_SHADOW_DIFF_UNBOUND;
            goto shadow_fail_out;
        }
    }
    err = probe.isolate(probe.ctx, &rq, &iso, &pd);
    if (err != LV_OK || iso.len == 0u || iso.data == NULL) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    do_release = 1;
    err = probe.snapshot(probe.ctx, iso, &pre_snap, &pd);
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    memset(&equal, 0, sizeof(equal));
    memset(&first_diff, 0, sizeof(first_diff));
    err = probe.compare(probe.ctx, rpub.baseline, pre_snap, &equal,
                        &first_diff, &pd);
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    if (equal == 0u) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_BASELINE;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_BASELINE_MISMATCH;
        first_diff_kind = (uint32_t)LV_SHADOW_DIFF_BASELINE;
        goto shadow_fail_out;
    }
    steps |= (uint32_t)LV_SHADOW_STEP_FIX_BASELINE;

    /* Step 4: apply the same canonical input to the isolated copy only. */
    real_writes = 0u;
    err = probe.apply_forward(probe.ctx, iso, &rq, &observed, &real_writes,
                              &pd);
    if (observed.len > 0u && observed.data != NULL) {
        obs_copy = (uint8_t *)malloc(observed.len);
        if (obs_copy != NULL) {
            memcpy(obs_copy, observed.data, observed.len);
            obs_len = observed.len;
        }
        isolated_writes = 1u;
    }
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    if (real_writes != 0u) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_WRITES;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_REAL_WRITES_NONZERO;
        goto shadow_fail_out;
    }
    steps |= (uint32_t)LV_SHADOW_STEP_ISOLATE_APPLY;

    /* Step 5: obtain the trial inverse and verify it is independently callable. */
    ef_build_call(&cpub, &rpub,
                  (uint32_t)LV_DISPOSAL_CALL_FLAG_SHADOW |
                      (uint32_t)LV_DISPOSAL_CALL_FLAG_TRIAL_INVERSE,
                  1u, &deadline, &rq.evidence, iso.data, iso.len, &call);
    memset(&cr, 0, sizeof(cr));
    cr.struct_size = (uint32_t)sizeof(cr);
    (void)invoke(invoke_ctx, &call, &cr);
    if (!ef_call_result_callable(&cr)) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_INVERSE;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_INVERSE_NOT_CALLABLE;
        goto shadow_fail_out;
    }
    steps |= (uint32_t)LV_SHADOW_STEP_TRIAL_INVERSE;

    /* Step 6: execute the inverse on the copy, compare canonical snapshot and
     * unauthorized/undeclared region fingerprint. */
    ef_build_call(&cpub, &rpub, (uint32_t)LV_DISPOSAL_CALL_FLAG_SHADOW, 1u,
                  &deadline, &rq.evidence, iso.data, iso.len, &call);
    memset(&cr, 0, sizeof(cr));
    cr.struct_size = (uint32_t)sizeof(cr);
    (void)invoke(invoke_ctx, &call, &cr);
    if (!ef_call_result_callable(&cr)) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_INVERSE;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_INVERSE_NOT_CALLABLE;
        goto shadow_fail_out;
    }
    err = probe.snapshot(probe.ctx, iso, &post_snap, &pd);
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    memset(&equal, 0, sizeof(equal));
    memset(&first_diff, 0, sizeof(first_diff));
    err = probe.compare(probe.ctx, rpub.baseline, post_snap, &equal,
                        &first_diff, &pd);
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    if (equal == 0u) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_BASELINE;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_BASELINE_MISMATCH;
        first_diff_kind = (uint32_t)LV_SHADOW_DIFF_BASELINE;
        goto shadow_fail_out;
    }
    err = probe.fingerprint_unbound(probe.ctx, &rq, &fp2, &pd);
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    memset(&equal, 0, sizeof(equal));
    memset(&first_diff, 0, sizeof(first_diff));
    err = probe.compare(probe.ctx, fp, fp2, &equal, &first_diff, &pd);
    if (err != LV_OK) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_FAILED;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
        goto shadow_fail_out;
    }
    if (equal == 0u) {
        fail_err = LV_E_OUT_OF_SCOPE;
        fail_reason = LV_REASON_OUT_OF_SCOPE;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_UNBOUND;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_UNBOUND_CHANGED;
        first_diff_kind = (uint32_t)LV_SHADOW_DIFF_UNBOUND;
        goto shadow_fail_out;
    }
    steps |= (uint32_t)LV_SHADOW_STEP_INVERSE_COMPARE;
    (void)probe.release(probe.ctx, iso, &pd);
    do_release = 0;

    /* Step 7: recheck real read set/dependencies/version and prepare record. */
    if (!ef_clock(e, &now)) {
        fail_err = LV_E_INTERNAL;
        fail_reason = LV_REASON_INTERNAL;
        fail_detail = LVMPS_EFFECT_DETAIL_ARGS;
        goto shadow_fail_out;
    }
    if (deadline.ns != 0u && ef_deadline_state(&now, &deadline) != 0) {
        fail_err = LV_E_LEASE_EXPIRED;
        fail_reason = LV_REASON_LEASE_EXPIRED;
        fail_detail = LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED;
        goto shadow_fail_out;
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        fail_err = LV_E_INTERNAL;
        fail_reason = LV_REASON_INTERNAL;
        fail_detail = LVMPS_EFFECT_DETAIL_ARGS;
        goto shadow_fail_out;
    }
    c = ef_find_contrib(e, cpub.contribution_id);
    r = ef_find_record(e, rpub.record_id);
    t = ef_find_template(e, rpub.template_id, rpub.template_version);
    d = c != NULL ? ef_find_domain(e, c->pub.effect_domain_id) : NULL;
    if (c == NULL || r == NULL || t == NULL || d == NULL ||
        c->pub.record_generation != rec_gen_before ||
        r->pub.record_generation != rec_gen_before ||
        c->pub.state != (uint32_t)LV_CONTRIBUTION_REGISTERED ||
        r->pub.state != (uint32_t)LV_DISPOSAL_RECORD_REGISTERED ||
        d->pub.state != (uint32_t)LV_EFFECT_DOMAIN_OPEN) {
        (void)pthread_mutex_unlock(&e->lock);
        fail_err = LV_E_CONSTRAINT_CHANGED;
        fail_reason = LV_REASON_CONSTRAINT_CHANGED;
        fail_detail = LVMPS_EFFECT_DETAIL_SHADOW_STALE;
        flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_STALE;
        goto shadow_fail_out;
    }
    steps |= (uint32_t)LV_SHADOW_STEP_RECHECK_RECORD;
    {
        lv_contribution_record saved_c = c->pub;
        lv_disposal_record saved_r = r->pub;
        uint8_t *new_ev = NULL;
        size_t new_ev_len = 0u;
        uint8_t *new_obs = NULL;
        lv_evidence evtmp;
        uint64_t shadow_ref;
        uint64_t new_gen;
        uint64_t pseq = 0u;
        uint32_t pach = 0u;

        memset(&evtmp, 0, sizeof(evtmp));
        err = ef_ev_copy(&evtmp, &new_ev, &new_ev_len, &rq.evidence);
        if (err != LV_OK) {
            (void)pthread_mutex_unlock(&e->lock);
            fail_err = LV_E_ARENA_FULL;
            fail_reason = LV_REASON_CAPACITY;
            fail_detail = LVMPS_EFFECT_DETAIL_CAPACITY;
            goto shadow_fail_out;
        }
        if (obs_len > 0u) {
            new_obs = (uint8_t *)malloc(obs_len);
            if (new_obs == NULL) {
                free(new_ev);
                (void)pthread_mutex_unlock(&e->lock);
                fail_err = LV_E_ARENA_FULL;
                fail_reason = LV_REASON_CAPACITY;
                fail_detail = LVMPS_EFFECT_DETAIL_CAPACITY;
                goto shadow_fail_out;
            }
            memcpy(new_obs, obs_copy, obs_len);
        }
        shadow_ref = e->next_shadow_ref;
        if (shadow_ref == 0u) {
            shadow_ref = 1u;
        }
        e->next_shadow_ref = shadow_ref + 1u;
        if (e->next_shadow_ref == 0u) {
            e->next_shadow_ref = 1u;
        }
        new_gen = rec_gen_before + 1u;
        c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_PASSED;
        c->pub.shadow_ref = shadow_ref;
        c->pub.record_generation = new_gen;
        c->pub.disposal.record_generation = new_gen;
        c->pub.updated_at = now;
        c->shadow_bound_gen = new_gen;
        c->shadow_target_generation = rpub.target_generation;
        c->shadow_expected_version = rpub.expected_version;
        c->shadow_steps = steps;
        free(c->shadow_observed);
        c->shadow_observed = new_obs;
        c->shadow_observed_len = obs_len;
        c->pub.content_hash = lvmps_effect_contribution_content_hash(&c->pub);
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_SHADOW_VALIDATED;
        r->pub.flags |=
            (uint32_t)LV_DISPOSAL_RECORD_FLAG_SHADOW_REQUIRED;
        r->pub.shadow_ref = shadow_ref;
        r->pub.record_generation = new_gen;
        r->pub.updated_at = now;
        r->pub.shadow_evidence = evtmp;
        free(r->shadow_ev);
        r->shadow_ev = new_ev;
        r->shadow_ev_len = new_ev_len;
        r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
        err = ef_persist_pair(e, EF_CONTAINER_KIND_SHADOW,
                              (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                              &c->pub, &r->pub, &pseq, &pach, diag);
        if (err != LV_OK) {
            c->pub = saved_c;
            r->pub = saved_r;
            free(c->shadow_observed);
            c->shadow_observed = NULL;
            c->shadow_observed_len = 0u;
            free(new_obs);
            new_obs = NULL;
            free(r->shadow_ev);
            r->shadow_ev = NULL;
            r->shadow_ev_len = 0u;
            free(new_ev);
            e->next_shadow_ref = shadow_ref;
            (void)pthread_mutex_unlock(&e->lock);
            fail_err = err;
            fail_reason = diag != NULL ? diag->reason : LV_REASON_NOT_READY;
            fail_detail = diag != NULL && diag->detail != NULL
                              ? diag->detail
                              : LVMPS_EFFECT_DETAIL_NOT_PERSISTED;
            flags |= (uint32_t)LV_SHADOW_RESULT_FLAG_PROBE_FAILED;
            goto shadow_fail_out;
        }
        /* persisted: keep new state; free the old buffers we replaced. */
        free(c->apply_ev);
        c->apply_ev = NULL;
        c->apply_ev_len = 0u;
        if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE) {
            c->persisted = 1u;
            r->persisted = 1u;
            c->achieved_durability = pach;
            r->achieved_durability = pach;
        }
        if (e->stats.shadows != UINT64_MAX) {
            e->stats.shadows += 1u;
        }
        {
            lv_evidence outev;
            uint8_t *ovev = NULL;
            size_t ovlen = 0u;
            memset(&outev, 0, sizeof(outev));
            (void)ef_ev_copy(&outev, &ovev, &ovlen, &rq.evidence);
            (void)ovev;
            result->struct_size = (uint32_t)sizeof(*result);
            result->flags = (uint32_t)LV_SHADOW_RESULT_FLAG_PASSED;
            result->passed = 1u;
            result->steps_done = steps;
            result->inverse_callable = 1u;
            result->baseline_matched = 1u;
            result->unbound_unchanged = 1u;
            result->first_diff_kind = (uint32_t)LV_SHADOW_DIFF_NONE;
            result->shadow_ref = shadow_ref;
            result->real_writes = 0u;
            result->isolated_writes = isolated_writes;
            result->record_generation = new_gen;
            result->target_generation = rpub.target_generation;
            result->expected_version = rpub.expected_version;
            result->observed.data = c->shadow_observed_len > 0u
                                        ? c->shadow_observed
                                        : NULL;
            result->observed.len = c->shadow_observed_len;
            result->observed.digest = c->shadow_observed_len > 0u
                                          ? lvmps_fnv1a64(c->shadow_observed,
                                                          c->shadow_observed_len)
                                          : 0u;
            result->evidence = c->pub.evidence;
            result->evidence.data = new_ev_len > 0u ? r->shadow_ev : NULL;
            result->evidence.len = new_ev_len;
            result->evidence.digest =
                new_ev_len > 0u ? lvmps_fnv1a64(r->shadow_ev, new_ev_len) : 0u;
            free(ovev);
        }
        (void)pseq;
        (void)pach;
        free(obs_copy);
        (void)pthread_mutex_unlock(&e->lock);
        ef_ok(diag);
        return LV_OK;
    }

shadow_fail_out:
    if (do_release) {
        lv_diag rd;
        memset(&rd, 0, sizeof(rd));
        (void)probe.release(probe.ctx, iso, &rd);
    }
    free(obs_copy);
    return ef_shadow_fail(e, result, fail_err, fail_reason, fail_detail, flags,
                          steps, real_writes, (uint32_t)first_diff_kind,
                          first_diff, NULL, 0u, &cpub, fault_detail, diag);
}

/* ============================================================ apply API */
static void ef_apply_out(const eff_contribution *c, const eff_record *r,
                         lv_effect_apply_result *out, uint32_t flags,
                         uint64_t persisted, uint32_t achieved,
                         lv_err err, lv_reason reason, const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = flags;
    out->state = c->pub.state;
    out->record_state = r->pub.state;
    out->contribution_id = c->pub.contribution_id;
    out->disposal_record_id = r->pub.record_id;
    out->record_generation = c->pub.record_generation;
    out->shadow_ref = c->pub.shadow_ref;
    out->persisted = persisted;
    out->achieved_durability = achieved;
    out->observed.data = c->last_observed_len > 0u ? c->last_observed : NULL;
    out->observed.len = c->last_observed_len;
    out->observed.digest = c->last_observed_len > 0u
                               ? lvmps_fnv1a64(c->last_observed,
                                               c->last_observed_len)
                               : 0u;
    out->evidence.kind = c->pub.evidence.kind;
    out->evidence.version = c->pub.evidence.version;
    out->evidence.flags = c->pub.evidence.flags;
    out->evidence.len = c->apply_ev_len;
    out->evidence.digest = c->apply_ev_len > 0u
                               ? lvmps_fnv1a64(c->apply_ev, c->apply_ev_len)
                               : 0u;
    out->evidence.data = c->apply_ev_len > 0u ? c->apply_ev : NULL;
    out->diag.status = err;
    out->diag.reason = reason;
    out->diag.detail = detail;
    out->diag.component = EF_COMPONENT;
    out->diag.component_version = EF_COMPONENT_VERSION;
}

static lv_err op_apply_effect(lv_effects *e, const lv_effect_apply_request *q,
                              lv_effect_apply_result *out, lv_diag *diag)
{
    eff_contribution *c;
    eff_record *r;
    eff_domain *d;
    lv_mono_time now;
    lv_contribution_record old_c;
    lv_disposal_record old_r;
    uint8_t *old_obs;
    size_t old_obs_len;
    uint8_t *old_res;
    size_t old_res_len;
    uint8_t *old_ev;
    size_t old_ev_len;
    uint32_t old_outcome;
    uint32_t old_post;
    uint32_t old_residual;
    uint32_t old_pending_persist;
    uint8_t *new_obs = NULL;
    size_t new_obs_len = 0u;
    uint8_t *new_res = NULL;
    size_t new_res_len = 0u;
    uint8_t *new_ev = NULL;
    size_t new_ev_len = 0u;
    uint32_t target;
    int residual;
    uint32_t required;
    uint64_t gen;
    uint64_t seq = 0u;
    uint32_t achieved = 0u;
    lv_err err = LV_OK;
    uint32_t flags = 0u;
    int64_t fault_code = 0;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (e == NULL || q == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (q->struct_size != (uint32_t)sizeof(*q) ||
        (q->flags & (uint32_t)LV_EFFECT_APPLY_FLAG_RESERVED_MASK) != 0u ||
        q->contribution_id == 0u || !lvmps_op_id_valid(q->op) ||
        q->outcome > (uint32_t)LV_FINISH_UNKNOWN ||
        q->postcondition > (uint32_t)LV_EFFECT_POSTCONDITION_FAILED ||
        ef_blob_validate(&q->observed) != LV_OK ||
        ef_blob_validate(&q->residual) != LV_OK ||
        q->required_durability > (uint32_t)LV_AT4_CROSS_REPO ||
        !ef_ev_ok(&q->evidence)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (q->outcome == (uint32_t)LV_FINISH_NOT_PERFORMED &&
        (q->flags & (uint32_t)LV_EFFECT_APPLY_FLAG_NO_EFFECT_KNOWN) != 0u) {
        target = (uint32_t)LV_CONTRIBUTION_CANCELLED;
    } else if (q->outcome == (uint32_t)LV_FINISH_PERFORMED ||
               q->outcome == (uint32_t)LV_FINISH_PARTIAL) {
        target = (uint32_t)LV_CONTRIBUTION_APPLIED;
    } else {
        target = (uint32_t)LV_CONTRIBUTION_UNKNOWN;
    }
    residual = ((q->flags & (uint32_t)LV_EFFECT_APPLY_FLAG_RESIDUAL) != 0u) ||
               q->outcome == (uint32_t)LV_FINISH_PARTIAL ||
               (q->outcome == (uint32_t)LV_FINISH_PERFORMED &&
                q->postcondition ==
                    (uint32_t)LV_EFFECT_POSTCONDITION_FAILED)
                   ? 1
                   : 0;
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    c = ef_find_contrib(e, q->contribution_id);
    r = c != NULL ? ef_find_record(e, c->pub.disposal.record_id) : NULL;
    if (c == NULL || r == NULL ||
        r->pub.contribution_id != c->pub.contribution_id ||
        (q->disposal_record_id != 0u &&
         q->disposal_record_id != r->pub.record_id)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_RECORD_MISSING, __LINE__);
    }
    if (c->pub.op.issuance_domain != q->op.issuance_domain ||
        c->pub.op.boot_generation != q->op.boot_generation ||
        c->pub.op.sequence != q->op.sequence) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_EFFECT_DETAIL_RECORD_CONFLICT, __LINE__);
    }
    if (q->expected_record_generation != 0u &&
        (q->expected_record_generation != c->pub.record_generation ||
         q->expected_record_generation != r->pub.record_generation)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_CONSTRAINT_CHANGED,
                       LVMPS_EFFECT_DETAIL_SHADOW_STALE, __LINE__);
    }
    if (c->pub.state != (uint32_t)LV_CONTRIBUTION_REGISTERED) {
        /* Idempotent outcome or conflict; bounded retry of an unpersisted
         * outcome is handled explicitly below. */
        int promote_retry =
            c->apply_pending_persist != 0u &&
            c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN &&
            target == (uint32_t)LV_CONTRIBUTION_APPLIED &&
            c->last_apply_outcome == q->outcome &&
            c->last_apply_post == q->postcondition &&
            c->last_apply_residual == (uint32_t)(residual ? 1 : 0);
        if (!promote_retry) {
            int same = c->pub.state == target &&
                       c->last_apply_outcome == q->outcome &&
                       c->last_apply_post == q->postcondition &&
                       c->last_apply_residual == (uint32_t)(residual ? 1 : 0);
            if (same) {
                if (out != NULL) {
                    ef_apply_out(c, r, out,
                                 (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_IDEMPOTENT |
                                     (residual
                                          ? (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_RESIDUAL
                                          : 0u) |
                                     (c->pub.state ==
                                              (uint32_t)LV_CONTRIBUTION_UNKNOWN
                                          ? (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNKNOWN
                                          : 0u) |
                                     (c->pub.state ==
                                              (uint32_t)LV_CONTRIBUTION_CANCELLED
                                          ? (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_CANCELLED
                                          : 0u),
                                 c->persisted, c->achieved_durability, LV_OK,
                                 LV_REASON_NONE, NULL);
                }
                (void)pthread_mutex_unlock(&e->lock);
                ef_ok(diag);
                return LV_OK;
            }
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_TYPE_MISMATCH,
                           LV_REASON_VERSION_MISMATCH,
                           LVMPS_EFFECT_DETAIL_STATE_CONFLICT, __LINE__);
        }
        /* retry promoting UNKNOWN -> APPLIED after a previous persist failure */
        {
            lv_contribution_record saved_c = c->pub;
            lv_disposal_record saved_r = r->pub;
            c->pub.state = (uint32_t)LV_CONTRIBUTION_APPLIED;
            r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_APPLIED;
            c->pub.flags &=
                ~(uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
            r->pub.flags &= ~(uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
            if (residual) {
                c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL;
                c->pub.flags |=
                    (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
                r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL;
                r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
            }
            c->pub.record_generation += 1u;
            r->pub.record_generation += 1u;
            c->pub.disposal.record_generation = r->pub.record_generation;
            c->pub.updated_at = now;
            r->pub.updated_at = now;
            c->pub.content_hash =
                lvmps_effect_contribution_content_hash(&c->pub);
            r->pub.content_hash =
                lvmps_effect_record_content_hash(&r->pub);
            required = q->required_durability != 0u ? q->required_durability
                                                    : c->required_durability;
            err = ef_persist_pair(e, EF_CONTAINER_KIND_APPLY,
                                  (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                                  &c->pub, &r->pub, &seq, &achieved, diag);
            if (err != LV_OK) {
                c->pub = saved_c;
                r->pub = saved_r;
                if (out != NULL) {
                    ef_apply_out(
                        c, r, out,
                        (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNKNOWN |
                            (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNPERSISTED,
                        0u, 0u, err, LV_REASON_NOT_READY,
                        LVMPS_EFFECT_DETAIL_NOT_PERSISTED);
                }
                (void)pthread_mutex_unlock(&e->lock);
                return ef_fail(diag, err, LV_REASON_NOT_READY,
                               LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
            }
            c->apply_pending_persist = 0u;
            if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE) {
                c->persisted = 1u;
                r->persisted = 1u;
                c->achieved_durability = achieved;
                r->achieved_durability = achieved;
            }
            if (e->stats.applies != UINT64_MAX) {
                e->stats.applies += 1u;
            }
            if (out != NULL) {
                ef_apply_out(c, r, out,
                             residual
                                 ? (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_RESIDUAL
                                 : 0u,
                             c->persisted, c->achieved_durability, LV_OK,
                             LV_REASON_NONE, NULL);
            }
            (void)pthread_mutex_unlock(&e->lock);
            ef_ok(diag);
            return LV_OK;
        }
    }
    if (target == (uint32_t)LV_CONTRIBUTION_APPLIED &&
        c->pub.boundary == (uint32_t)LV_EFFECT_IN_BOUND) {
        if (c->pub.shadow_ref == 0u || r->pub.shadow_ref == 0u ||
            r->pub.shadow_ref != c->pub.shadow_ref || q->shadow_ref == 0u ||
            r->pub.state !=
                (uint32_t)LV_DISPOSAL_RECORD_SHADOW_VALIDATED ||
            (c->pub.flags &
             (uint32_t)LV_CONTRIBUTION_FLAG_SHADOW_PASSED) == 0u) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                           LVMPS_EFFECT_DETAIL_SHADOW_REQUIRED, __LINE__);
        }
        if (q->shadow_ref != c->pub.shadow_ref ||
            c->shadow_bound_gen != c->pub.record_generation ||
            r->pub.record_generation != c->pub.record_generation ||
            c->shadow_target_generation != c->pub.target_generation ||
            c->shadow_expected_version != c->pub.expected_version) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_CONSTRAINT_CHANGED,
                           LV_REASON_CONSTRAINT_CHANGED,
                           LVMPS_EFFECT_DETAIL_SHADOW_STALE, __LINE__);
        }
    }
    required = q->required_durability != 0u ? q->required_durability
                                            : c->required_durability;
    if (required == (uint32_t)LV_AT0_CONTEXT &&
        (c->pub.flags & (uint32_t)LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL) == 0u) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE &&
        (e->cfg.store == NULL || e->cfg.store_handle == NULL ||
         e->cfg.store->append_log == NULL)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, __LINE__);
    }
    err = LV_OK;
    if (err == LV_OK) {
        if (q->observed.len > 0u) {
            new_obs = (uint8_t *)malloc(q->observed.len);
            if (new_obs == NULL) {
                err = LV_E_ARENA_FULL;
            } else {
                memcpy(new_obs, q->observed.data, q->observed.len);
                new_obs_len = q->observed.len;
            }
        }
    }
    if (err == LV_OK) {
        if (q->residual.len > 0u) {
            new_res = (uint8_t *)malloc(q->residual.len);
            if (new_res == NULL) {
                err = LV_E_ARENA_FULL;
            } else {
                memcpy(new_res, q->residual.data, q->residual.len);
                new_res_len = q->residual.len;
            }
        }
    }
    if (err == LV_OK) {
        lv_evidence evtmp;
        memset(&evtmp, 0, sizeof(evtmp));
        err = ef_ev_copy(&evtmp, &new_ev, &new_ev_len, &q->evidence);
    }
    if (err != LV_OK) {
        free(new_obs);
        free(new_res);
        free(new_ev);
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    old_c = c->pub;
    old_r = r->pub;
    old_obs = c->last_observed;
    old_obs_len = c->last_observed_len;
    old_res = c->last_residual;
    old_res_len = c->last_residual_len;
    old_ev = c->apply_ev;
    old_ev_len = c->apply_ev_len;
    old_outcome = c->last_apply_outcome;
    old_post = c->last_apply_post;
    old_residual = c->last_apply_residual;
    old_pending_persist = c->apply_pending_persist;
    c->last_observed = new_obs;
    c->last_observed_len = new_obs_len;
    c->last_residual = new_res;
    c->last_residual_len = new_res_len;
    c->apply_ev = new_ev;
    c->apply_ev_len = new_ev_len;
    c->last_apply_outcome = q->outcome;
    c->last_apply_post = q->postcondition;
    c->last_apply_residual = (uint32_t)(residual ? 1 : 0);
    c->apply_pending_persist = 0u;
    if (q->commit_ref != 0u) {
        c->pub.commit_ref = q->commit_ref;
    }
    gen = c->pub.record_generation + 1u;
    if (target == (uint32_t)LV_CONTRIBUTION_CANCELLED) {
        c->pub.state = (uint32_t)LV_CONTRIBUTION_CANCELLED;
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_CANCELLED;
        c->pub.flags &=
            ~((uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY |
              (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL);
        r->pub.flags &=
            ~((uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING |
              (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL);
    } else if (target == (uint32_t)LV_CONTRIBUTION_APPLIED) {
        c->pub.state = (uint32_t)LV_CONTRIBUTION_APPLIED;
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_APPLIED;
        c->pub.flags &=
            ~(uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
        r->pub.flags &= ~(uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
        if (residual) {
            c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL;
            c->pub.flags |=
                (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
            r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL;
            r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
        }
    } else {
        c->pub.state = (uint32_t)LV_CONTRIBUTION_UNKNOWN;
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_PENDING;
        c->pub.flags |=
            (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
        r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
        if (residual) {
            c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL;
            r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL;
        }
    }
    c->pub.updated_at = now;
    r->pub.updated_at = now;
    c->pub.record_generation = gen;
    r->pub.record_generation = gen;
    c->pub.disposal.record_generation = gen;
    c->pub.content_hash = lvmps_effect_contribution_content_hash(&c->pub);
    r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
    err = ef_persist_pair(e, EF_CONTAINER_KIND_APPLY,
                          (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                          &c->pub, &r->pub, &seq, &achieved, diag);
    if (err != LV_OK) {
        if (target == (uint32_t)LV_CONTRIBUTION_CANCELLED) {
            c->pub = old_c;
            r->pub = old_r;
            free(c->last_observed);
            c->last_observed = old_obs;
            c->last_observed_len = old_obs_len;
            free(c->last_residual);
            c->last_residual = old_res;
            c->last_residual_len = old_res_len;
            free(c->apply_ev);
            c->apply_ev = old_ev;
            c->apply_ev_len = old_ev_len;
            c->last_apply_outcome = old_outcome;
            c->last_apply_post = old_post;
            c->last_apply_residual = old_residual;
            c->apply_pending_persist = old_pending_persist;
            if (out != NULL) {
                ef_apply_out(c, r, out,
                             (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNPERSISTED,
                             0u, 0u, err, LV_REASON_NOT_READY,
                             LVMPS_EFFECT_DETAIL_NOT_PERSISTED);
            }
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, err, LV_REASON_NOT_READY,
                           LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
        }
        /* Real effect may have happened: never report APPLIED; in-memory state
         * is UNKNOWN/PENDING with pending responsibility and unpersisted flag. */
        c->pub.state = (uint32_t)LV_CONTRIBUTION_UNKNOWN;
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_PENDING;
        c->pub.flags |=
            (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
        r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
        c->pub.disposal.record_generation = gen;
        c->pub.record_generation = gen;
        r->pub.record_generation = gen;
        c->pub.content_hash =
            lvmps_effect_contribution_content_hash(&c->pub);
        r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
        c->apply_pending_persist =
            target == (uint32_t)LV_CONTRIBUTION_APPLIED ? 1u : 0u;
        free(old_obs);
        free(old_res);
        free(old_ev);
        flags = (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNKNOWN |
                (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNPERSISTED;
        if (residual) {
            flags |= (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_RESIDUAL;
        }
        if (out != NULL) {
            ef_apply_out(c, r, out, flags, 0u, 0u, err,
                         LV_REASON_UNKNOWN_OUTCOME,
                         LVMPS_EFFECT_DETAIL_NOT_PERSISTED);
        }
        (void)pthread_mutex_unlock(&e->lock);
        (void)ef_emit_fault(e, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                            (uint32_t)LV_FAULT_CAT_STORAGE_DEGRADED,
                            LV_REASON_NOT_READY, &c->pub,
                            c->pub.contribution_id, r->pub.record_id,
                            LVMPS_EFFECT_DETAIL_NOT_PERSISTED, diag);
        return ef_fail(diag, err, LV_REASON_NOT_READY,
                       LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
    }
    free(old_obs);
    free(old_res);
    free(old_ev);
    if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE) {
        c->persisted = 1u;
        r->persisted = 1u;
        c->achieved_durability = achieved;
        r->achieved_durability = achieved;
    }
    d = ef_find_domain(e, c->pub.effect_domain_id);
    if (d != NULL) {
        ef_recount_domain(e, d);
    }
    if (e->stats.applies != UINT64_MAX) {
        e->stats.applies += 1u;
    }
    if (target == (uint32_t)LV_CONTRIBUTION_UNKNOWN || residual) {
        if (e->stats.pending != UINT64_MAX) {
            e->stats.pending += 1u;
        }
    }
    flags = 0u;
    if (residual) {
        flags |= (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_RESIDUAL;
    }
    if (target == (uint32_t)LV_CONTRIBUTION_UNKNOWN) {
        flags |= (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_UNKNOWN;
    }
    if (target == (uint32_t)LV_CONTRIBUTION_CANCELLED) {
        flags |= (uint32_t)LV_EFFECT_APPLY_RESULT_FLAG_CANCELLED;
    }
    if (out != NULL) {
        ef_apply_out(c, r, out, flags, c->persisted, c->achieved_durability,
                     LV_OK, LV_REASON_NONE, NULL);
    }
    (void)seq;
    (void)fault_code;
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    if (target == (uint32_t)LV_CONTRIBUTION_UNKNOWN) {
        (void)ef_emit_fault(e, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                            (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN,
                            LV_REASON_UNKNOWN_OUTCOME, &c->pub, c->pub.contribution_id,
                            r->pub.record_id, LVMPS_EFFECT_DETAIL_UNKNOWN, diag);
    } else if (residual) {
        (void)ef_emit_fault(e, (uint32_t)LV_FAULT_PHASE_EFFECTIVE,
                            (uint32_t)LV_FAULT_CAT_EFFECT_UNKNOWN,
                            LV_REASON_UNKNOWN_OUTCOME, &c->pub,
                            c->pub.contribution_id, r->pub.record_id,
                            LVMPS_EFFECT_DETAIL_RESIDUAL, diag);
    }
    return LV_OK;
}

/* ========================================================== dispose API */
static void ef_dispose_fill(lv_effect_dispose_result *out,
                            const eff_contribution *c, const eff_record *r,
                            uint32_t flags, uint32_t outcome, uint32_t attempts,
                            uint32_t postcondition, uint32_t residual,
                            uint64_t requester_hash, lv_mono_time deadline,
                            lv_err err, lv_reason reason, const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = flags;
    out->outcome = outcome;
    out->state = c->pub.state;
    out->record_state = r->pub.state;
    out->attempts = attempts;
    out->postcondition = postcondition;
    out->residual = residual;
    out->contribution_id = c->pub.contribution_id;
    out->disposal_record_id = r->pub.record_id;
    out->record_generation = c->pub.record_generation;
    out->template_id = r->pub.template_id;
    out->template_version = r->pub.template_version;
    out->template_hash = r->pub.template_hash;
    out->requester_id_hash = requester_hash;
    out->deadline = deadline;
    out->observed.data = r->last_observed_len > 0u ? r->last_observed : NULL;
    out->observed.len = r->last_observed_len;
    out->observed.digest = r->last_observed_len > 0u
                               ? lvmps_fnv1a64(r->last_observed,
                                               r->last_observed_len)
                               : 0u;
    out->evidence = r->pub.disposal_evidence;
    out->evidence.data = r->disposal_ev_len > 0u ? r->disposal_ev : NULL;
    out->evidence.len = r->disposal_ev_len;
    out->evidence.digest = r->disposal_ev_len > 0u
                               ? lvmps_fnv1a64(r->disposal_ev,
                                               r->disposal_ev_len)
                               : 0u;
    out->diag.status = err;
    out->diag.reason = reason;
    out->diag.detail = detail;
    out->diag.component = EF_COMPONENT;
    out->diag.component_version = EF_COMPONENT_VERSION;
}

/* Replace the record's disposal_evidence buffer with a copy of ev (may be
 * empty). Returns the new buffer through out_buf. */
static lv_err ef_record_set_evidence(eff_record *r, const lv_evidence *ev,
                                     uint8_t **out_buf, size_t *out_len)
{
    uint8_t *nb = NULL;
    size_t nl = 0u;
    lv_evidence tmp;
    lv_err err;
    memset(&tmp, 0, sizeof(tmp));
    err = ef_ev_copy(&tmp, &nb, &nl, ev);
    if (err != LV_OK) {
        return err;
    }
    free(r->disposal_ev);
    r->disposal_ev = nb;
    r->disposal_ev_len = nl;
    r->pub.disposal_evidence = tmp;
    r->pub.disposal_evidence.data = nl > 0u ? nb : NULL;
    if (out_buf != NULL) {
        *out_buf = nb;
    }
    if (out_len != NULL) {
        *out_len = nl;
    }
    return LV_OK;
}

static lv_err ef_dispose_refuse(lv_effects *e, eff_contribution *c,
                                eff_record *r, const lv_effect_dispose_request *q,
                                uint32_t outcome, uint32_t flags, lv_err err,
                                lv_reason reason, const char *detail,
                                lv_mono_time deadline, lv_mono_time now,
                                uint32_t required, int persist,
                                lv_effect_dispose_result *out, lv_diag *diag)
{
    uint64_t seq = 0u;
    uint32_t ach = 0u;
    if (persist != 0 && required <= (uint32_t)LV_AT4_CROSS_REPO) {
        if (ef_record_set_evidence(r, &q->evidence, NULL, NULL) != LV_OK) {
            flags |= (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_PERSISTED;
        } else {
            c->pub.updated_at = now;
            r->pub.updated_at = now;
            r->pub.record_generation += 1u;
            c->pub.record_generation = r->pub.record_generation;
            c->pub.disposal.record_generation = r->pub.record_generation;
            c->pub.content_hash =
                lvmps_effect_contribution_content_hash(&c->pub);
            r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
            if (ef_persist_pair(e, EF_CONTAINER_KIND_DISPOSE,
                                (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                                &c->pub, &r->pub, &seq, &ach,
                                NULL) != LV_OK) {
                flags |=
                    (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_PERSISTED;
            }
        }
    }
    if (out != NULL) {
        ef_dispose_fill(out, c, r, flags, outcome, 0u, 0u, 0u,
                        q->requester_id_hash, deadline, err, reason, detail);
    }
    return ef_fail(diag, err, reason, detail, __LINE__);
}

static lv_err op_dispose(lv_effects *e, const lv_effect_dispose_request *q,
                         lv_effect_dispose_result *out, lv_diag *diag)
{
    eff_contribution *c;
    eff_record *r;
    eff_domain *d;
    eff_template *t;
    lv_mono_time now;
    lv_mono_time now2;
    lv_mono_time deadline;
    lv_disposal_call call;
    lv_disposal_call_result cr;
    lv_disposal_call_result inv;
    uint32_t required;
    uint32_t flags;
    uint32_t outcome;
    uint32_t postcondition = 0u;
    uint32_t residual = 0u;
    uint32_t attempts = 0u;
    uint32_t call_flags;
    uint64_t gen_disposing;
    uint64_t seq = 0u;
    uint32_t ach = 0u;
    uint64_t timed_out = 0u;
    uint8_t *cb_obs = NULL;
    size_t cb_obs_len = 0u;
    uint8_t *cb_ev_buf = NULL;
    size_t cb_ev_len = 0u;
    lv_evidence cb_ev;
    lv_evidence inv_ev;
    lv_contribution_record old_c;
    lv_disposal_record old_r;
    uint8_t *old_r_ev = NULL;
    size_t old_r_ev_len = 0u;
    lv_err err = LV_OK;
    lv_effect_invoke_fn invoke = NULL;
    void *invoke_ctx = NULL;
    int released = 0;

    (void)now2;
    (void)now;
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (e == NULL || q == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (q->struct_size != (uint32_t)sizeof(*q) || q->flags != 0u ||
        q->reserved != 0u || q->reserved2 != 0u || q->contribution_id == 0u ||
        !lvmps_op_id_valid(q->op) || q->requester_id_hash == 0u ||
        q->required_durability > (uint32_t)LV_AT4_CROSS_REPO ||
        !ef_cell_valid_or_zero(&q->requester) || !ef_ev_ok(&q->evidence)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    c = ef_find_contrib(e, q->contribution_id);
    r = c != NULL ? ef_find_record(e, c->pub.disposal.record_id) : NULL;
    if (c == NULL || r == NULL ||
        r->pub.contribution_id != c->pub.contribution_id ||
        (q->disposal_record_id != 0u &&
         q->disposal_record_id != r->pub.record_id)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_RECORD_MISSING, __LINE__);
    }
    if (c->pub.op.issuance_domain != q->op.issuance_domain ||
        c->pub.op.boot_generation != q->op.boot_generation ||
        c->pub.op.sequence != q->op.sequence) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_EFFECT_DETAIL_RECORD_CONFLICT, __LINE__);
    }
    if (q->expected_record_generation != 0u &&
        (q->expected_record_generation != c->pub.record_generation ||
         q->expected_record_generation != r->pub.record_generation)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_CONSTRAINT_CHANGED,
                       LV_REASON_CONSTRAINT_CHANGED,
                       LVMPS_EFFECT_DETAIL_STATE_CONFLICT, __LINE__);
    }
    deadline = q->deadline.ns != 0u ? q->deadline : r->pub.response_deadline;
    if (deadline.ns == 0u && e->cfg.default_timeout_ns != 0u) {
        deadline.ns = now.ns + e->cfg.default_timeout_ns;
        deadline.boot_generation = now.boot_generation;
    }
    required = q->required_durability != 0u ? q->required_durability
                                            : c->required_durability;
    d = ef_find_domain(e, c->pub.effect_domain_id);
    /* ALREADY_DONE: successful inverse/compensation is never repeated. */
    if (c->pub.state == (uint32_t)LV_CONTRIBUTION_UNDONE ||
        c->pub.state == (uint32_t)LV_CONTRIBUTION_COMPENSATED ||
        r->pub.state == (uint32_t)LV_DISPOSAL_RECORD_DISPOSED) {
        if (out != NULL) {
            ef_dispose_fill(out, c, r,
                            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ALREADY_DONE,
                            (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE, 0u,
                            (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED, 0u,
                            q->requester_id_hash, deadline, LV_OK,
                            LV_REASON_NONE, NULL);
        }
        (void)pthread_mutex_unlock(&e->lock);
        ef_ok(diag);
        return LV_OK;
    }
    if ((c->pub.flags & (uint32_t)LV_CONTRIBUTION_FLAG_ISOLATED) != 0u ||
        c->pub.state == (uint32_t)LV_CONTRIBUTION_ISOLATED ||
        r->pub.state == (uint32_t)LV_DISPOSAL_RECORD_ISOLATED ||
        (d != NULL &&
         d->pub.state == (uint32_t)LV_EFFECT_DOMAIN_ISOLATED)) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED |
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ISOLATED_DOMAIN,
            LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
            LVMPS_EFFECT_DETAIL_ISOLATED, deadline, now, required, 1, out,
            diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    if (c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
        c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
        r->pub.state == (uint32_t)LV_DISPOSAL_RECORD_PENDING ||
        r->pub.state == (uint32_t)LV_DISPOSAL_RECORD_DISPOSING ||
        c->dispose_busy != 0u || r->busy != 0u) {
        int busy_now = (r->pub.state ==
                            (uint32_t)LV_DISPOSAL_RECORD_DISPOSING ||
                        c->dispose_busy != 0u || r->busy != 0u);
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED |
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_PENDING_RETAINED,
            LV_E_NOT_READY, LV_REASON_NOT_READY,
            LVMPS_EFFECT_DETAIL_PENDING_NO_RETRY, deadline, now, required,
            busy_now != 0 ? 0 : 1, out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    if (c->pub.state != (uint32_t)LV_CONTRIBUTION_APPLIED ||
        r->pub.state != (uint32_t)LV_DISPOSAL_RECORD_APPLIED) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_SKIPPED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_SKIPPED, LV_E_NOT_READY,
            LV_REASON_NOT_READY, LVMPS_EFFECT_DETAIL_STATE, deadline, now,
            required, 1, out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    if ((c->pub.flags &
         ((uint32_t)LV_CONTRIBUTION_FLAG_SHARED_WRITE |
          (uint32_t)LV_CONTRIBUTION_FLAG_ALIASED)) != 0u &&
        (c->pub.flags &
         (uint32_t)LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT) == 0u) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED |
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_SHARED_WRITE_BLOCKED,
            LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
            LVMPS_EFFECT_DETAIL_SHARED_WRITE_NO_EXCLUSIVE, deadline, now,
            required, 1, out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        (void)ef_emit_fault(e, (uint32_t)LV_FAULT_PHASE_BLOCKED,
                            (uint32_t)LV_FAULT_CAT_CONSTRAINT,
                            LV_REASON_OUT_OF_SCOPE, &c->pub,
                            c->pub.contribution_id, r->pub.record_id,
                            LVMPS_EFFECT_DETAIL_SHARED_WRITE_NO_EXCLUSIVE,
                            diag);
        return err;
    }
    if (q->requester_id_hash != c->pub.responsible_hash) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED |
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_RESPONSIBLE,
            LV_E_OWNER_MISMATCH, LV_REASON_OWNER_MISMATCH,
            LVMPS_EFFECT_DETAIL_NOT_RESPONSIBLE, deadline, now, required, 1,
            out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    if (deadline.ns != 0u && ef_deadline_state(&now, &deadline) != 0) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED |
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_DEADLINE_EXPIRED,
            LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
            LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED, deadline, now, required, 1,
            out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    t = ef_find_template(e, c->pub.disposal.template_id,
                         c->pub.disposal.template_version);
    if (t == NULL || t->pub.content_hash != c->pub.disposal.template_hash ||
        t->pub.content_hash != r->pub.template_hash ||
        t->pub.entry.kind != r->pub.entry.kind ||
        t->pub.entry.path_class != r->pub.entry.path_class ||
        t->pub.entry.api_version != r->pub.entry.api_version ||
        t->pub.entry.provider_id_hash != r->pub.entry.provider_id_hash ||
        t->pub.entry.provider_version != r->pub.entry.provider_version ||
        t->pub.entry.entry_ref_hash != r->pub.entry.entry_ref_hash ||
        t->pub.disposal_kind != r->pub.disposal_kind ||
        t->pub.boundary != r->pub.boundary) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED |
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ENTRY_UNAVAILABLE,
            LV_E_NOT_READY, LV_REASON_NOT_READY,
            LVMPS_EFFECT_DETAIL_ENTRY_UNAVAILABLE, deadline, now, required, 1,
            out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    if (required == (uint32_t)LV_AT0_CONTEXT &&
        (c->pub.flags & (uint32_t)LV_CONTRIBUTION_FLAG_CONTEXT_LOCAL) == 0u) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED,
            LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
            LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, deadline, now,
            required, 0, out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE &&
        (e->cfg.store == NULL || e->cfg.store_handle == NULL ||
         e->cfg.store->append_log == NULL)) {
        err = ef_dispose_refuse(
            e, c, r, q, (uint32_t)LV_EFFECT_DISPOSE_REFUSED,
            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED,
            LV_E_NOT_READY, LV_REASON_NOT_READY,
            LVMPS_EFFECT_DETAIL_DURABILITY_INSUFFICIENT, deadline, now,
            required, 0, out, diag);
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    /* Persist DISPOSING before invoking the entry. */
    old_c = c->pub;
    old_r = r->pub;
    old_r_ev = r->disposal_ev;
    old_r_ev_len = r->disposal_ev_len;
    if (ef_record_set_evidence(r, &q->evidence, NULL, NULL) != LV_OK) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_DISPOSING;
    c->pub.updated_at = now;
    r->pub.updated_at = now;
    r->pub.record_generation += 1u;
    c->pub.record_generation = r->pub.record_generation;
    c->pub.disposal.record_generation = r->pub.record_generation;
    c->pub.content_hash = lvmps_effect_contribution_content_hash(&c->pub);
    r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
    gen_disposing = r->pub.record_generation;
    err = ef_persist_pair(e, EF_CONTAINER_KIND_DISPOSE,
                          (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                          &c->pub, &r->pub, &seq, &ach, diag);
    if (err != LV_OK) {
        c->pub = old_c;
        r->pub = old_r;
        free(r->disposal_ev);
        r->disposal_ev = old_r_ev;
        r->disposal_ev_len = old_r_ev_len;
        r->pub.disposal_evidence.data =
            old_r_ev_len > 0u ? old_r_ev : NULL;
        if (out != NULL) {
            ef_dispose_fill(out, c, r,
                            (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED |
                                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_PERSISTED,
                            (uint32_t)LV_EFFECT_DISPOSE_REFUSED, 0u, 0u, 0u,
                            q->requester_id_hash, deadline, err,
                            LV_REASON_NOT_READY,
                            LVMPS_EFFECT_DETAIL_NOT_PERSISTED);
        }
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    c->dispose_busy = 1u;
    r->busy = 1u;
    call_flags = 0u;
    if (c->pub.boundary == (uint32_t)LV_EFFECT_OUT_OF_BOUND) {
        call_flags |= (uint32_t)LV_DISPOSAL_CALL_FLAG_FORWARD_COMPENSATION;
    }
    if (deadline.ns != 0u) {
        call_flags |= (uint32_t)LV_DISPOSAL_CALL_FLAG_DEADLINE;
    }
    ef_build_call(&c->pub, &r->pub, call_flags, 1u, &deadline, &q->evidence,
                  NULL, 0u, &call);
    invoke = t->invoke;
    invoke_ctx = t->invoke_ctx;
    flags = 0u;
    (void)pthread_mutex_unlock(&e->lock);

    memset(&cr, 0, sizeof(cr));
    cr.struct_size = (uint32_t)sizeof(cr);
    (void)invoke(invoke_ctx, &call, &cr);
    released = 1;
    (void)released;
    (void)ef_clock(e, &now2);
    if (deadline.ns != 0u && ef_deadline_state(&now2, &deadline) != 0) {
        timed_out = 1u;
    }
    memset(&inv, 0, sizeof(inv));
    inv = cr;
    /* Validate the callback result shape. */
    if (inv.struct_size != 0u && inv.struct_size != (uint32_t)sizeof(inv)) {
        memset(&inv, 0, sizeof(inv));
        inv.status = LV_E_INTERNAL;
        inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
    } else if ((inv.flags &
                (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESERVED_MASK) != 0u ||
               inv.outcome > (uint32_t)LV_EFFECT_DISPOSE_FAILED ||
               inv.postcondition > (uint32_t)LV_EFFECT_POSTCONDITION_FAILED) {
        inv.status = LV_E_INTERNAL;
        inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        inv.flags = 0u;
    }
    if (inv.outcome == (uint32_t)LV_EFFECT_DISPOSE_NONE) {
        if (inv.status == LV_OK &&
            (inv.flags & (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED) !=
                0u) {
            inv.outcome = c->pub.boundary == (uint32_t)LV_EFFECT_IN_BOUND
                              ? (uint32_t)LV_EFFECT_DISPOSE_UNDONE
                              : (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED;
        } else if (inv.status == LV_OK &&
                   (inv.flags &
                    (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_NO_CHANGE) != 0u) {
            inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        } else {
            inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN;
        }
    }
    if (inv.status != LV_OK &&
        inv.outcome != (uint32_t)LV_EFFECT_DISPOSE_REFUSED &&
        inv.outcome != (uint32_t)LV_EFFECT_DISPOSE_SKIPPED) {
        if (inv.outcome != (uint32_t)LV_EFFECT_DISPOSE_FAILED ||
            (inv.flags &
             (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_NO_CHANGE) == 0u) {
            inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_FAILED;
            inv.flags &=
                ~(uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED;
        }
    }
    if (timed_out != 0u) {
        inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN;
        inv.flags &=
            ~((uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED |
              (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_NO_CHANGE);
    }
    if (cr.observed.len > 0u && cr.observed.data != NULL) {
        cb_obs = (uint8_t *)malloc(cr.observed.len);
        if (cb_obs != NULL) {
            memcpy(cb_obs, cr.observed.data, cr.observed.len);
            cb_obs_len = cr.observed.len;
        }
    }
    memset(&cb_ev, 0, sizeof(cb_ev));
    if (ef_ev_ok(&cr.evidence) && cr.evidence.len > 0u) {
        (void)ef_ev_copy(&cb_ev, &cb_ev_buf, &cb_ev_len, &cr.evidence);
    } else if (ef_ev_ok(&cr.evidence)) {
        (void)ef_ev_copy(&cb_ev, &cb_ev_buf, &cb_ev_len, &cr.evidence);
    } else {
        (void)ef_ev_copy(&cb_ev, &cb_ev_buf, &cb_ev_len, &q->evidence);
    }
    (void)inv_ev;
    /* Verified success check: postcondition or canonical bytes. */
    if (inv.outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE ||
        inv.outcome == (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED) {
        int verified = 0;
        if ((c->pub.boundary == (uint32_t)LV_EFFECT_IN_BOUND &&
             inv.outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE) ||
            (c->pub.boundary == (uint32_t)LV_EFFECT_OUT_OF_BOUND &&
             inv.outcome == (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED)) {
            if (inv.postcondition ==
                    (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED ||
                (inv.flags &
                 (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_VERIFIED) != 0u) {
                verified = 1;
            } else if (c->pub.boundary ==
                           (uint32_t)LV_EFFECT_IN_BOUND &&
                       cb_obs_len == r->baseline.len && cb_obs_len > 0u &&
                       memcmp(cb_obs, r->baseline.data, cb_obs_len) == 0) {
                verified = 1;
            }
        }
        if (verified == 0) {
            inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_PARTIAL;
            inv.flags |=
                (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESIDUAL;
        } else if ((inv.flags &
                    (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESIDUAL) != 0u) {
            inv.outcome = (uint32_t)LV_EFFECT_DISPOSE_PARTIAL;
        } else {
            inv.postcondition =
                (uint32_t)LV_EFFECT_POSTCONDITION_VERIFIED;
        }
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        free(cb_obs);
        free(cb_ev_buf);
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    c = ef_find_contrib(e, q->contribution_id);
    r = c != NULL ? ef_find_record(e, c->pub.disposal.record_id) : NULL;
    if (c == NULL || r == NULL ||
        c->pub.record_generation != gen_disposing ||
        r->pub.record_generation != gen_disposing ||
        r->pub.state != (uint32_t)LV_DISPOSAL_RECORD_DISPOSING ||
        c->dispose_busy == 0u || r->busy == 0u) {
        /* Interfered with while unlocked (reentrant call): fail closed. */
        if (c != NULL && r != NULL) {
            c->pub.state = (uint32_t)LV_CONTRIBUTION_PENDING;
            r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_PENDING;
            c->pub.flags |=
                (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
            r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
            c->pub.updated_at = now2;
            r->pub.updated_at = now2;
            r->pub.record_generation += 1u;
            c->pub.record_generation = r->pub.record_generation;
            c->pub.disposal.record_generation = r->pub.record_generation;
            c->pub.content_hash =
                lvmps_effect_contribution_content_hash(&c->pub);
            r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
            if (out != NULL) {
                ef_dispose_fill(
                    out, c, r,
                    (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_UNKNOWN |
                        (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_PENDING_RETAINED,
                    (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN, 1u, 0u, 1u,
                    q->requester_id_hash, deadline, LV_E_NOT_READY,
                    LV_REASON_UNKNOWN_OUTCOME, LVMPS_EFFECT_DETAIL_UNKNOWN);
            }
        }
        free(cb_obs);
        free(cb_ev_buf);
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                       LVMPS_EFFECT_DETAIL_UNKNOWN, __LINE__);
    }
    c->dispose_busy = 0u;
    r->busy = 0u;
    attempts = 1u;
    outcome = inv.outcome;
    postcondition = inv.postcondition;
    flags = 0u;
    if ((t->pub.flags & (uint32_t)LV_EFFECT_TEMPLATE_FLAG_EXTERNAL_FORWARD) !=
        0u) {
        flags |= (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_EXTERNAL_FORWARD;
    }
    if (outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE ||
        outcome == (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED) {
        c->pub.state = outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE
                           ? (uint32_t)LV_CONTRIBUTION_UNDONE
                           : (uint32_t)LV_CONTRIBUTION_COMPENSATED;
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_DISPOSED;
        c->pub.flags &=
            ~((uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY |
              (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL);
        r->pub.flags &=
            ~((uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING |
              (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL);
        c->pub.updated_at = now2;
        r->pub.updated_at = now2;
        r->pub.record_generation += 1u;
        c->pub.record_generation = r->pub.record_generation;
        c->pub.disposal.record_generation = r->pub.record_generation;
        if (ef_record_set_evidence(r, &cb_ev, NULL, NULL) != LV_OK) {
            free(cb_ev_buf);
            free(cb_obs);
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
        }
        free(r->last_observed);
        r->last_observed = cb_obs_len > 0u ? cb_obs : NULL;
        r->last_observed_len = cb_obs_len;
        c->pub.content_hash =
            lvmps_effect_contribution_content_hash(&c->pub);
        r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
        err = ef_persist_pair(e, EF_CONTAINER_KIND_DISPOSE,
                              (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                              &c->pub, &r->pub, &seq, &ach, diag);
        if (err != LV_OK) {
            /* A real inverse/compensation may have happened; never report a
             * durable DISPOSED result. Keep in-memory PENDING responsibility. */
            c->pub.state = (uint32_t)LV_CONTRIBUTION_PENDING;
            r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_PENDING;
            c->pub.flags |=
                (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY |
                (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL;
            r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING |
                            (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL;
            c->pub.updated_at = now2;
            r->pub.updated_at = now2;
            r->pub.record_generation += 1u;
            c->pub.record_generation = r->pub.record_generation;
            c->pub.disposal.record_generation = r->pub.record_generation;
            c->pub.content_hash =
                lvmps_effect_contribution_content_hash(&c->pub);
            r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
            free(cb_ev_buf);
            cb_ev_buf = NULL;
            if (e->stats.pending != UINT64_MAX) {
                e->stats.pending += 1u;
            }
            if (out != NULL) {
                ef_dispose_fill(
                    out, c, r,
                    (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_UNKNOWN |
                        (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_RESIDUAL |
                        (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_PENDING_RETAINED |
                        (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_PERSISTED |
                        flags,
                    (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN, 1u, 0u, 1u,
                    q->requester_id_hash, deadline, LV_E_NOT_READY,
                    LV_REASON_UNKNOWN_OUTCOME,
                    LVMPS_EFFECT_DETAIL_NOT_PERSISTED);
            }
            (void)pthread_mutex_unlock(&e->lock);
            (void)ef_emit_fault(e, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                                (uint32_t)LV_FAULT_CAT_STORAGE_DEGRADED,
                                LV_REASON_NOT_READY, &c->pub,
                                c->pub.contribution_id, r->pub.record_id,
                                LVMPS_EFFECT_DETAIL_NOT_PERSISTED, diag);
            return ef_fail(diag, err, LV_REASON_NOT_READY,
                           LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
        }
        free(cb_ev_buf);
        cb_ev_buf = NULL;
        if (required >= (uint32_t)LV_AT1_ATOMIC_REPLACE) {
            c->persisted = 1u;
            r->persisted = 1u;
            c->achieved_durability = ach;
            r->achieved_durability = ach;
        }
        if (e->stats.disposes != UINT64_MAX) {
            e->stats.disposes += 1u;
        }
        if (outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE) {
            if (e->stats.undones != UINT64_MAX) {
                e->stats.undones += 1u;
            }
        } else if (e->stats.compensations != UINT64_MAX) {
            e->stats.compensations += 1u;
        }
        if (out != NULL) {
            ef_dispose_fill(out, c, r,
                            flags |
                                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED,
                            outcome, attempts, postcondition, 0u,
                            q->requester_id_hash, deadline, LV_OK,
                            LV_REASON_NONE, NULL);
        }
        (void)pthread_mutex_unlock(&e->lock);
        ef_ok(diag);
        return LV_OK;
    }
    if (outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED ||
        outcome == (uint32_t)LV_EFFECT_DISPOSE_SKIPPED ||
        outcome == (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE) {
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_APPLIED;
        c->pub.updated_at = now2;
        r->pub.updated_at = now2;
        r->pub.record_generation += 1u;
        c->pub.record_generation = r->pub.record_generation;
        c->pub.disposal.record_generation = r->pub.record_generation;
        (void)ef_record_set_evidence(r, &cb_ev, NULL, NULL);
        free(r->last_observed);
        r->last_observed = cb_obs_len > 0u ? cb_obs : NULL;
        r->last_observed_len = cb_obs_len;
        c->pub.content_hash =
            lvmps_effect_contribution_content_hash(&c->pub);
        r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
        err = ef_persist_pair(e, EF_CONTAINER_KIND_DISPOSE,
                              (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                              &c->pub, &r->pub, &seq, &ach, diag);
        if (err != LV_OK) {
            flags |=
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_PERSISTED;
        }
        free(cb_ev_buf);
        cb_ev_buf = NULL;
        if (outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED) {
            flags |= (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_REFUSED;
        } else if (outcome == (uint32_t)LV_EFFECT_DISPOSE_SKIPPED) {
            flags |= (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_SKIPPED;
        } else {
            flags |= (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ALREADY_DONE;
        }
        if (e->stats.refusals != UINT64_MAX) {
            e->stats.refusals += 1u;
        }
        if (out != NULL) {
            ef_dispose_fill(out, c, r, flags, outcome, attempts,
                            postcondition, 0u, q->requester_id_hash,
                            deadline, LV_OK, LV_REASON_NONE, NULL);
        }
        (void)pthread_mutex_unlock(&e->lock);
        ef_ok(diag);
        return LV_OK;
    }
    /* PENDING / UNKNOWN / PARTIAL / DEFERRED / FAILED (may have changed). */
    {
        uint32_t target_out = outcome;
        int failed_maybe = outcome == (uint32_t)LV_EFFECT_DISPOSE_FAILED;
        if (target_out == (uint32_t)LV_EFFECT_DISPOSE_FAILED) {
            target_out = (uint32_t)LV_EFFECT_DISPOSE_UNKNOWN;
        }
        residual = ((inv.flags &
                     (uint32_t)LV_DISPOSAL_CALL_RESULT_FLAG_RESIDUAL) != 0u) ||
                   target_out == (uint32_t)LV_EFFECT_DISPOSE_PARTIAL ||
                   failed_maybe;
        if (residual) {
            residual = 1u;
        }
        c->pub.state = (uint32_t)LV_CONTRIBUTION_PENDING;
        r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_PENDING;
        c->pub.flags |=
            (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
        r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
        if (residual != 0u) {
            c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL;
            r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL;
        }
        c->pub.updated_at = now2;
        r->pub.updated_at = now2;
        r->pub.record_generation += 1u;
        c->pub.record_generation = r->pub.record_generation;
        c->pub.disposal.record_generation = r->pub.record_generation;
        (void)ef_record_set_evidence(r, &cb_ev, NULL, NULL);
        free(r->last_observed);
        r->last_observed = cb_obs_len > 0u ? cb_obs : NULL;
        r->last_observed_len = cb_obs_len;
        c->pub.content_hash =
            lvmps_effect_contribution_content_hash(&c->pub);
        r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
        err = ef_persist_pair(e, EF_CONTAINER_KIND_DISPOSE,
                              (uint32_t)LV_LOG_KIND_OBSERVATION, required,
                              &c->pub, &r->pub, &seq, &ach, diag);
        flags = (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_UNKNOWN |
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_PENDING_RETAINED;
        if (residual != 0u) {
            flags |= (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_RESIDUAL;
        }
        if (timed_out != 0u) {
            flags |=
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_DEADLINE_EXPIRED;
        }
        if ((t->pub.flags &
             (uint32_t)LV_EFFECT_TEMPLATE_FLAG_EXTERNAL_FORWARD) != 0u) {
            flags |= (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_EXTERNAL_FORWARD;
        }
        if (err != LV_OK) {
            flags |=
                (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_NOT_PERSISTED;
        }
        free(cb_ev_buf);
        cb_ev_buf = NULL;
        if (e->stats.disposes != UINT64_MAX) {
            e->stats.disposes += 1u;
        }
        if (e->stats.pending != UINT64_MAX) {
            e->stats.pending += 1u;
        }
        if (out != NULL) {
            ef_dispose_fill(out, c, r, flags, target_out, attempts,
                            postcondition, residual, q->requester_id_hash,
                            deadline, err != LV_OK ? err : LV_E_NOT_READY,
                            err != LV_OK ? LV_REASON_NOT_READY
                                         : LV_REASON_UNKNOWN_OUTCOME,
                            err != LV_OK ? LVMPS_EFFECT_DETAIL_NOT_PERSISTED
                                         : (timed_out != 0u
                                                ? LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED
                                                : LVMPS_EFFECT_DETAIL_RESIDUAL));
        }
        (void)pthread_mutex_unlock(&e->lock);
        (void)ef_emit_fault(e, (uint32_t)LV_FAULT_PHASE_UNKNOWN,
                            (uint32_t)LV_FAULT_CAT_EXTERNAL_PENDING,
                            LV_REASON_UNKNOWN_OUTCOME, &c->pub,
                            c->pub.contribution_id, r->pub.record_id,
                            LVMPS_EFFECT_DETAIL_RESIDUAL, diag);
        if (err != LV_OK) {
            return ef_fail(diag, err, LV_REASON_NOT_READY,
                           LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
        }
        if (timed_out != 0u) {
            return ef_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                           LVMPS_EFFECT_DETAIL_DEADLINE_EXPIRED, __LINE__);
        }
        return ef_fail(diag, LV_E_NOT_READY, LV_REASON_UNKNOWN_OUTCOME,
                       LVMPS_EFFECT_DETAIL_RESIDUAL, __LINE__);
    }
}

/* ========================================================== resolve API */
static int ef_res_evidence_equal(const eff_contribution *c,
                                 const lv_effect_resolution *rec)
{
    if (c->pub.resolution_evidence.kind != rec->evidence.kind ||
        c->pub.resolution_evidence.len != rec->evidence.len ||
        c->res_ev_len != rec->evidence.len) {
        return 0;
    }
    if (rec->evidence.len > 0u &&
        memcmp(c->res_ev, rec->evidence.data, rec->evidence.len) != 0) {
        return 0;
    }
    return 1;
}

static lv_err op_resolve(lv_effects *e, const lv_effect_resolution *records,
                         uint32_t count, lv_effect_resolve_result *out,
                         lv_diag *diag)
{
    eff_contribution *cs[256];
    eff_record *rs[256];
    uint32_t i;
    uint32_t accepted = 0u;
    uint32_t idempotent = 0u;
    uint32_t conflicted = 0u;
    uint64_t first_conflict = 0u;
    lv_mono_time now;
    lv_err err = LV_OK;
    uint32_t j;

    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (e == NULL || records == NULL || count == 0u || count > 256u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < count; ++i) {
        const lv_effect_resolution *rec = &records[i];
        if (rec->struct_size != (uint32_t)sizeof(*rec) || rec->flags != 0u ||
            rec->reserved0 != 0u || rec->reserved1 != 0u ||
            rec->contribution_id == 0u || !lvmps_op_id_valid(rec->op) ||
            rec->execution_generation == 0u ||
            rec->resolution == (uint32_t)LV_RESOLUTION_UNKNOWN ||
            (rec->resolution != (uint32_t)LV_RESOLUTION_COMMITTED &&
             rec->resolution != (uint32_t)LV_RESOLUTION_ROLLED_BACK) ||
            rec->source == NULL || rec->source[0] == '\0' ||
            strlen(rec->source) > EF_EVIDENCE_MAX ||
            (rec->target_ref != NULL &&
             strlen(rec->target_ref) > LVMPS_EFFECT_TARGET_REF_MAX) ||
            !ef_ev_ok(&rec->evidence) || rec->evidence.len == 0u ||
            rec->evidence.data == NULL) {
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    /* Whole-batch validation before any change. */
    for (i = 0u; i < count; ++i) {
        const lv_effect_resolution *rec = &records[i];
        eff_contribution *c = ef_find_contrib(e, rec->contribution_id);
        eff_record *r;
        if (c == NULL) {
            err = ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          LVMPS_EFFECT_DETAIL_RECORD_MISSING, __LINE__);
            break;
        }
        r = ef_find_record(e, c->pub.disposal.record_id);
        if (r == NULL ||
            (rec->disposal_record_id != 0u &&
             rec->disposal_record_id != r->pub.record_id) ||
            c->pub.op.issuance_domain != rec->op.issuance_domain ||
            c->pub.op.boot_generation != rec->op.boot_generation ||
            c->pub.op.sequence != rec->op.sequence ||
            c->pub.execution_generation != rec->execution_generation ||
            (rec->target_ref != NULL && rec->target_ref[0] != '\0' &&
             strcmp(rec->target_ref, c->pub.target_ref) != 0) ||
            (rec->expected_version != 0u &&
             rec->expected_version != c->pub.expected_version)) {
            err = ef_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          LVMPS_EFFECT_DETAIL_RESOLVE_UNKNOWN, __LINE__);
            break;
        }
        cs[i] = c;
        rs[i] = r;
    }
    if (err != LV_OK) {
        (void)pthread_mutex_unlock(&e->lock);
        return err;
    }
    for (i = 0u; i < count; ++i) {
        const lv_effect_resolution *rec = &records[i];
        eff_contribution *c = cs[i];
        eff_record *r = rs[i];
        int conflict = 0;
        int consistent_existing = 0;
        lv_contribution_record saved_c;
        lv_disposal_record saved_r;
        uint8_t *saved_res_ev;
        size_t saved_res_ev_len;
        char *saved_source;
        char *new_source = NULL;
        uint8_t *new_ev = NULL;
        size_t new_ev_len = 0u;
        lv_evidence evtmp;

        if (c->pub.resolution != (uint32_t)LV_RESOLUTION_UNKNOWN) {
            if (c->pub.resolution == rec->resolution &&
                c->pub.resolution_source != NULL &&
                strcmp(c->pub.resolution_source, rec->source) == 0 &&
                ef_res_evidence_equal(c, rec)) {
                idempotent += 1u;
                continue;
            }
            conflict = 1;
        } else {
            if (rec->resolution == (uint32_t)LV_RESOLUTION_COMMITTED) {
                if (!(c->pub.state == (uint32_t)LV_CONTRIBUTION_REGISTERED ||
                      c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
                      c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
                      c->pub.state == (uint32_t)LV_CONTRIBUTION_APPLIED)) {
                    conflict = 1;
                }
            } else {
                if (!(c->pub.state == (uint32_t)LV_CONTRIBUTION_REGISTERED ||
                      c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
                      c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
                      c->pub.state == (uint32_t)LV_CONTRIBUTION_APPLIED ||
                      c->pub.state == (uint32_t)LV_CONTRIBUTION_UNDONE ||
                      c->pub.state ==
                          (uint32_t)LV_CONTRIBUTION_COMPENSATED)) {
                    conflict = 1;
                }
            }
        }
        if (conflict != 0) {
            saved_c = c->pub;
            saved_r = r->pub;
            c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_ISOLATED |
                            (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
            if (c->pub.state != (uint32_t)LV_CONTRIBUTION_UNDONE &&
                c->pub.state != (uint32_t)LV_CONTRIBUTION_COMPENSATED) {
                c->pub.state = (uint32_t)LV_CONTRIBUTION_ISOLATED;
            }
            r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_ISOLATED;
            r->pub.flags |= (uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
            c->pub.updated_at = now;
            r->pub.updated_at = now;
            r->pub.record_generation += 1u;
            c->pub.record_generation = r->pub.record_generation;
            c->pub.disposal.record_generation = r->pub.record_generation;
            c->pub.content_hash =
                lvmps_effect_contribution_content_hash(&c->pub);
            r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
            if (ef_persist_pair(e, EF_CONTAINER_KIND_RESOLVE,
                                (uint32_t)LV_LOG_KIND_RECONCILE,
                                c->required_durability, &c->pub, &r->pub,
                                NULL, NULL, diag) != LV_OK) {
                c->pub = saved_c;
                r->pub = saved_r;
                (void)pthread_mutex_unlock(&e->lock);
                return ef_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               LVMPS_EFFECT_DETAIL_NOT_PERSISTED, __LINE__);
            }
            conflicted += 1u;
            if (first_conflict == 0u) {
                first_conflict = c->pub.contribution_id;
            }
            continue;
        }
        (void)consistent_existing;
        /* Accepted resolution: copy source/evidence, transition states. */
        saved_c = c->pub;
        saved_r = r->pub;
        saved_res_ev = c->res_ev;
        saved_res_ev_len = c->res_ev_len;
        saved_source = c->resolution_source;
        new_source = ef_strdup_n(rec->source, EF_EVIDENCE_MAX);
        memset(&evtmp, 0, sizeof(evtmp));
        err = ef_ev_copy(&evtmp, &new_ev, &new_ev_len, &rec->evidence);
        if (new_source == NULL || err != LV_OK) {
            free(new_source);
            free(new_ev);
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
        }
        c->resolution_source = new_source;
        c->pub.resolution_source = new_source;
        c->pub.resolution_source_hash = ef_hash_str(new_source);
        c->res_ev = new_ev;
        c->res_ev_len = new_ev_len;
        c->pub.resolution_evidence = evtmp;
        c->pub.resolution = rec->resolution;
        if (rec->resolution == (uint32_t)LV_RESOLUTION_COMMITTED) {
            c->pub.state = (uint32_t)LV_CONTRIBUTION_APPLIED;
            r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_APPLIED;
            c->pub.flags |= (uint32_t)LV_CONTRIBUTION_FLAG_RESOLVED_COMMITTED;
            c->pub.flags &=
                ~(uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY;
            r->pub.flags &= ~(uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING;
        } else {
            c->pub.state =
                c->pub.boundary == (uint32_t)LV_EFFECT_IN_BOUND
                    ? (uint32_t)LV_CONTRIBUTION_UNDONE
                    : (uint32_t)LV_CONTRIBUTION_COMPENSATED;
            r->pub.state = (uint32_t)LV_DISPOSAL_RECORD_DISPOSED;
            c->pub.flags |=
                (uint32_t)LV_CONTRIBUTION_FLAG_RESOLVED_ROLLED_BACK;
            c->pub.flags &=
                ~((uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY |
                  (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL);
            r->pub.flags &=
                ~((uint32_t)LV_DISPOSAL_RECORD_FLAG_PENDING |
                  (uint32_t)LV_DISPOSAL_RECORD_FLAG_RESIDUAL);
        }
        c->pub.updated_at = now;
        r->pub.updated_at = now;
        r->pub.record_generation += 1u;
        c->pub.record_generation = r->pub.record_generation;
        c->pub.disposal.record_generation = r->pub.record_generation;
        c->pub.content_hash =
            lvmps_effect_contribution_content_hash(&c->pub);
        r->pub.content_hash = lvmps_effect_record_content_hash(&r->pub);
        err = ef_persist_pair(e, EF_CONTAINER_KIND_RESOLVE,
                              (uint32_t)LV_LOG_KIND_RECONCILE,
                              c->required_durability, &c->pub, &r->pub,
                              NULL, NULL, diag);
        if (err != LV_OK) {
            c->pub = saved_c;
            r->pub = saved_r;
            c->resolution_source = saved_source;
            free(new_source);
            free(new_ev);
            c->res_ev = saved_res_ev;
            c->res_ev_len = saved_res_ev_len;
            (void)pthread_mutex_unlock(&e->lock);
            return err;
        }
        free(saved_source);
        free(saved_res_ev);
        accepted += 1u;
    }
    (void)j;
    if (out != NULL) {
        out->struct_size = (uint32_t)sizeof(*out);
        out->accepted = accepted;
        out->idempotent = idempotent;
        out->conflicted = conflicted;
        out->first_conflict_contribution = first_conflict;
        if (conflicted > 0u) {
            out->flags =
                (uint32_t)LV_EFFECT_RESOLVE_RESULT_FLAG_CONFLICT_ISOLATED;
        }
    }
    if (accepted != 0u && e->stats.resolutions <= UINT64_MAX - accepted) {
        e->stats.resolutions += accepted;
    }
    (void)pthread_mutex_unlock(&e->lock);
    if (conflicted > 0u) {
        return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_VERSION_MISMATCH,
                       LVMPS_EFFECT_DETAIL_RESOLVE_CONFLICT, __LINE__);
    }
    ef_ok(diag);
    return LV_OK;
}

/* ========================================================== query API */
static lv_err op_get_contribution(const lv_effects *effects,
                                  uint64_t contribution_id,
                                  lv_contribution_record *out, lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    eff_contribution *c;
    if (e == NULL || out == NULL || contribution_id == 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    c = ef_find_contrib(e, contribution_id);
    if (c == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_RECORD_MISSING, __LINE__);
    }
    *out = c->pub;
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_list_contributions(const lv_effects *effects,
                                    uint64_t effect_domain_id, uint32_t state,
                                    lv_contribution_record *out, uint32_t cap,
                                    uint32_t *out_count, lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    uint32_t i;
    uint32_t total = 0u;
    uint32_t n = 0u;
    if (e == NULL || out_count == NULL || out == NULL) {
        if (out_count != NULL) {
            *out_count = 0u;
        }
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < e->contrib_count; ++i) {
        const eff_contribution *c = &e->contribs[i];
        if ((effect_domain_id == 0u ||
             c->pub.effect_domain_id == effect_domain_id) &&
            (state == 0u || c->pub.state == state)) {
            total += 1u;
            if (n < cap) {
                out[n] = c->pub;
                n += 1u;
            }
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&e->lock);
    if (cap < total) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_get_disposal_record(const lv_effects *effects,
                                     uint64_t record_id,
                                     lv_disposal_record *out, lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    eff_record *r;
    if (e == NULL || out == NULL || record_id == 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    r = ef_find_record(e, record_id);
    if (r == NULL) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_RECORD_MISSING, __LINE__);
    }
    *out = r->pub;
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_list_disposal_records(const lv_effects *effects,
                                       uint64_t effect_domain_id,
                                       uint32_t state, lv_disposal_record *out,
                                       uint32_t cap, uint32_t *out_count,
                                       lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    uint32_t i;
    uint32_t total = 0u;
    uint32_t n = 0u;
    if (e == NULL || out_count == NULL || out == NULL) {
        if (out_count != NULL) {
            *out_count = 0u;
        }
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < e->record_count; ++i) {
        const eff_record *r = &e->records[i];
        if ((effect_domain_id == 0u ||
             r->pub.effect_domain_id == effect_domain_id) &&
            (state == 0u || r->pub.state == state)) {
            total += 1u;
            if (n < cap) {
                out[n] = r->pub;
                n += 1u;
            }
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&e->lock);
    if (cap < total) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    ef_ok(diag);
    return LV_OK;
}

/* ======================================================= evidence API */
static void ef_evidence_out(const eff_indep *ie, lv_independence_evidence *out)
{
    *out = ie->pub;
    out->observer = ie->observer;
    out->basis_ref = ie->basis_ref;
    out->evidence.data = ie->ev_len > 0u ? ie->ev : NULL;
    out->evidence.len = ie->ev_len;
}

static uint64_t ef_evidence_semantic_hash(lv_independence_evidence *ev)
{
    lv_mono_time z;
    uint64_t h;
    uint64_t keep_boot = ev->observed_boot_generation;
    memset(&z, 0, sizeof(z));
    ev->observed_at = z;
    ev->observed_boot_generation = 0u;
    ev->evidence_id = 0u;
    ev->content_hash = 0u;
    h = lvmps_effect_evidence_content_hash(ev);
    ev->observed_boot_generation = keep_boot;
    return h;
}

static lv_err op_put_independence_evidence(
    lv_effects *e, const lv_independence_evidence *evidence,
    lv_independence_evidence *out, lv_diag *diag)
{
    lv_independence_evidence n;
    eff_contribution *ca;
    eff_contribution *cb;
    eff_indep *ie;
    lv_mono_time now;
    char *observer = NULL;
    char *basis = NULL;
    uint8_t *evbuf = NULL;
    size_t evlen = 0u;
    uint64_t chash;
    uint32_t i;
    lv_err err;

    if (e == NULL || evidence == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (evidence->struct_size != (uint32_t)sizeof(*evidence) ||
        (evidence->flags &
         (uint32_t)LV_INDEPENDENCE_FLAG_RESERVED_MASK) != 0u ||
        evidence->scale < (uint32_t)LV_EQUIV_CANONICAL_BYTES ||
        evidence->scale > (uint32_t)LV_EQUIV_OBSERVABLE ||
        evidence->status > (uint32_t)LV_INDEPENDENCE_CONFLICT ||
        evidence->a.contribution_id == 0u ||
        evidence->b.contribution_id == 0u ||
        (evidence->tests_run &
         ~(uint32_t)LV_INDEPENDENCE_TEST_REQUIRED &
         ~(uint32_t)LV_INDEPENDENCE_TEST_OBSERVABLE_EQUIV &
         ~(uint32_t)LV_INDEPENDENCE_TEST_LOCAL_RESULTS) != 0u ||
        evidence->observer == NULL || evidence->observer[0] == '\0' ||
        strlen(evidence->observer) > EF_EVIDENCE_MAX ||
        (evidence->basis_ref != NULL &&
         strlen(evidence->basis_ref) > EF_EVIDENCE_MAX) ||
        !ef_ev_ok(&evidence->evidence) || evidence->reserved0 != 0u ||
        evidence->reserved1 != 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    n = *evidence;
    /* Normalize readable booleans and their mirror flags (either may be
     * supplied; a value is true if either mirror says true). */
#define EF_MIRROR(bit, field)                                              \
    do {                                                                   \
        uint64_t v = (n.field != 0u) ||                                    \
                     ((n.flags & (uint32_t)(bit)) != 0u);                  \
        n.field = v;                                                       \
        if (v) {                                                           \
            n.flags |= (uint32_t)(bit);                                    \
        } else {                                                           \
            n.flags &= ~(uint32_t)(bit);                                   \
        }                                                                  \
    } while (0)
    EF_MIRROR(LV_INDEPENDENCE_FLAG_ALIAS, alias_detected);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_SHARED_WRITE, shared_write);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_EXCLUSIVE_RECOVERY, exclusive_recovery_right);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE, forward_commutative);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B,
              inverse_a_valid_after_b);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A,
              inverse_b_valid_after_a);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B,
              undo_a_after_b_equals_b);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A,
              undo_b_after_a_equals_a);
    EF_MIRROR(LV_INDEPENDENCE_FLAG_LOCAL_RESULTS_UNCHANGED,
              local_results_unchanged);
#undef EF_MIRROR
    if (n.status == (uint32_t)LV_INDEPENDENCE_PROVEN) {
        if ((n.tests_run & (uint32_t)LV_INDEPENDENCE_TEST_REQUIRED) !=
                (uint32_t)LV_INDEPENDENCE_TEST_REQUIRED ||
            n.forward_commutative == 0u ||
            n.inverse_a_valid_after_b == 0u ||
            n.inverse_b_valid_after_a == 0u ||
            n.undo_a_after_b_equals_b == 0u ||
            n.undo_b_after_a_equals_a == 0u) {
            return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           LVMPS_EFFECT_DETAIL_EVIDENCE_CONFLICT, __LINE__);
        }
        if ((n.shared_write != 0u || n.alias_detected != 0u) &&
            n.exclusive_recovery_right == 0u) {
            return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           LVMPS_EFFECT_DETAIL_EVIDENCE_CONFLICT, __LINE__);
        }
    }
    if (!ef_clock(e, &now)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    ca = ef_find_contrib(e, n.a.contribution_id);
    cb = ef_find_contrib(e, n.b.contribution_id);
    if (ca == NULL || cb == NULL ||
        (n.a.effect_domain_id != 0u &&
         n.a.effect_domain_id != ca->pub.effect_domain_id) ||
        (n.a.execution_generation != 0u &&
         n.a.execution_generation != ca->pub.execution_generation) ||
        (n.b.effect_domain_id != 0u &&
         n.b.effect_domain_id != cb->pub.effect_domain_id) ||
        (n.b.execution_generation != 0u &&
         n.b.execution_generation != cb->pub.execution_generation)) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_EFFECT_DETAIL_EVIDENCE_MISSING, __LINE__);
    }
    n.a.effect_domain_id = ca->pub.effect_domain_id;
    n.a.execution_generation = ca->pub.execution_generation;
    n.b.effect_domain_id = cb->pub.effect_domain_id;
    n.b.execution_generation = cb->pub.execution_generation;
    chash = ef_evidence_semantic_hash(&n);
    for (i = 0u; i < e->evidence_count; ++i) {
        const eff_indep *old = &e->evidence[i];
        if (old->pub.content_hash == chash) {
            if (out != NULL) {
                ef_evidence_out(old, out);
            }
            (void)pthread_mutex_unlock(&e->lock);
            ef_ok(diag);
            return LV_OK;
        }
        if (old->pub.a.contribution_id == n.a.contribution_id &&
            old->pub.b.contribution_id == n.b.contribution_id &&
            old->pub.scale == n.scale && old->pub.tests_run == n.tests_run) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                           LVMPS_EFFECT_DETAIL_EVIDENCE_CONFLICT, __LINE__);
        }
    }
    if (e->evidence_count >= e->cfg.max_evidence) {
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    observer = ef_strdup_n(n.observer, EF_EVIDENCE_MAX);
    basis = (n.basis_ref != NULL && n.basis_ref[0] != '\0')
                ? ef_strdup_n(n.basis_ref, EF_EVIDENCE_MAX)
                : NULL;
    memset(&n.evidence, 0, sizeof(n.evidence));
    err = ef_ev_copy(&n.evidence, &evbuf, &evlen, &evidence->evidence);
    if (observer == NULL || err != LV_OK ||
        (n.basis_ref != NULL && n.basis_ref[0] != '\0' && basis == NULL)) {
        free(observer);
        free(basis);
        free(evbuf);
        (void)pthread_mutex_unlock(&e->lock);
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    ie = &e->evidence[e->evidence_count];
    memset(ie, 0, sizeof(*ie));
    ie->pub = n;
    ie->pub.observed_at = now;
    ie->pub.observed_boot_generation = now.boot_generation;
    ie->pub.observer = observer;
    ie->pub.observer_hash = ef_hash_str(observer);
    ie->pub.basis_ref = basis;
    ie->pub.evidence.data = evlen > 0u ? evbuf : NULL;
    ie->pub.evidence.len = evlen;
    ie->pub.evidence.digest = evlen > 0u ? lvmps_fnv1a64(evbuf, evlen) : 0u;
    ie->pub.reserved1 = 0u;
    ie->observer = observer;
    ie->basis_ref = basis;
    ie->ev = evbuf;
    ie->ev_len = evlen;
    ie->pub.evidence_id = e->next_evidence_id;
    if (ie->pub.evidence_id == 0u) {
        ie->pub.evidence_id = 1u;
    }
    e->next_evidence_id = ie->pub.evidence_id + 1u;
    if (e->next_evidence_id == 0u) {
        e->next_evidence_id = 1u;
    }
    ie->pub.content_hash = chash;
    e->evidence_count += 1u;
    if (out != NULL) {
        ef_evidence_out(ie, out);
    }
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_get_independence_evidence(const lv_effects *effects,
                                           uint64_t evidence_id,
                                           lv_independence_evidence *out,
                                           lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    uint32_t i;
    if (e == NULL || out == NULL || evidence_id == 0u) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < e->evidence_count; ++i) {
        if (e->evidence[i].pub.evidence_id == evidence_id) {
            ef_evidence_out(&e->evidence[i], out);
            (void)pthread_mutex_unlock(&e->lock);
            ef_ok(diag);
            return LV_OK;
        }
    }
    (void)pthread_mutex_unlock(&e->lock);
    return ef_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                   LVMPS_EFFECT_DETAIL_EVIDENCE_MISSING, __LINE__);
}

static lv_err op_list_independence_evidence(const lv_effects *effects,
                                            uint64_t contribution_id,
                                            lv_independence_evidence *out,
                                            uint32_t cap, uint32_t *out_count,
                                            lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    uint32_t i;
    uint32_t total = 0u;
    uint32_t n = 0u;
    if (e == NULL || out_count == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < e->evidence_count; ++i) {
        const eff_indep *ie = &e->evidence[i];
        if (contribution_id == 0u ||
            ie->pub.a.contribution_id == contribution_id ||
            ie->pub.b.contribution_id == contribution_id) {
            total += 1u;
            if (out != NULL && n < cap) {
                ef_evidence_out(ie, &out[n]);
                n += 1u;
            }
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&e->lock);
    if (cap < total) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    ef_ok(diag);
    return LV_OK;
}

/* ================================================== export_pending API */
static int ef_pending_default_state(const eff_contribution *c)
{
    if (c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
        c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
        c->pub.state == (uint32_t)LV_CONTRIBUTION_ISOLATED) {
        return 1;
    }
    if ((c->pub.flags &
         (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) != 0u) {
        return 1;
    }
    if (c->pub.state == (uint32_t)LV_CONTRIBUTION_APPLIED &&
        (c->pub.flags & (uint32_t)LV_CONTRIBUTION_FLAG_RESIDUAL) != 0u) {
        return 1;
    }
    return 0;
}

static lv_err op_export_pending(const lv_effects *effects,
                                const lv_effect_pending_filter *filter,
                                lv_pending_item *out, uint32_t cap,
                                uint32_t *out_count, lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    uint32_t i;
    uint32_t total = 0u;
    uint32_t n = 0u;
    uint8_t *scratch = NULL;
    size_t scratch_cap;

    if (e == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (filter != NULL) {
        if (filter->struct_size != (uint32_t)sizeof(*filter) ||
            filter->flags != 0u || filter->reserved != 0u ||
            !ef_cell_valid_or_zero(&filter->task) ||
            !ef_op_valid_or_zero(&filter->op)) {
            return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                           LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
        }
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    /* First pass: count matching entries. */
    for (i = 0u; i < e->contrib_count; ++i) {
        const eff_contribution *c = &e->contribs[i];
        int match;
        if (filter != NULL && filter->states != 0u) {
            match = (filter->states & (1u << c->pub.state)) != 0u;
        } else {
            match = ef_pending_default_state(c);
        }
        if (!match) {
            continue;
        }
        if (filter != NULL) {
            if (filter->domain_id != 0u &&
                c->pub.effect_domain_id != filter->domain_id) {
                continue;
            }
            if (!ef_cell_zero(&filter->task) &&
                memcmp(&filter->task, &c->pub.task, sizeof(filter->task)) !=
                    0) {
                continue;
            }
            if (!ef_op_zero(&filter->op) &&
                (filter->op.issuance_domain != c->pub.op.issuance_domain ||
                 filter->op.boot_generation != c->pub.op.boot_generation ||
                 filter->op.sequence != c->pub.op.sequence)) {
                continue;
            }
        }
        total += 1u;
    }
    if (cap > 0u && out != NULL && total > 0u) {
        uint32_t limit = cap < total ? cap : total;
        scratch_cap = (size_t)limit * 512u + 64u;
        scratch = (uint8_t *)malloc(scratch_cap);
        if (scratch == NULL) {
            (void)pthread_mutex_unlock(&e->lock);
            return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
        }
        for (i = 0u; i < e->contrib_count && n < limit; ++i) {
            const eff_contribution *c = &e->contribs[i];
            int match;
            lv_pending_item *it = &out[n];
            size_t off = (size_t)n * 512u;
            char *scope = (char *)(scratch + off);
            char *disp = scope + 96;
            char *dl = disp + 192;
            if (filter != NULL && filter->states != 0u) {
                match = (filter->states & (1u << c->pub.state)) != 0u;
            } else {
                match = ef_pending_default_state(c);
            }
            if (!match) {
                continue;
            }
            if (filter != NULL) {
                if (filter->domain_id != 0u &&
                    c->pub.effect_domain_id != filter->domain_id) {
                    continue;
                }
                if (!ef_cell_zero(&filter->task) &&
                    memcmp(&filter->task, &c->pub.task,
                           sizeof(filter->task)) != 0) {
                    continue;
                }
                if (!ef_op_zero(&filter->op) &&
                    (filter->op.issuance_domain !=
                         c->pub.op.issuance_domain ||
                     filter->op.boot_generation !=
                         c->pub.op.boot_generation ||
                     filter->op.sequence != c->pub.op.sequence)) {
                    continue;
                }
            }
            (void)snprintf(scope, 96u, "effect.domain=%llu",
                           (unsigned long long)c->pub.effect_domain_id);
            (void)snprintf(disp, 192u,
                           "disposal.template=%llu:%llu:record=%llu",
                           (unsigned long long)c->pub.disposal.template_id,
                           (unsigned long long)c->pub.disposal
                               .template_version,
                           (unsigned long long)c->pub.disposal.record_id);
            if (c->pub.response_deadline.ns != 0u) {
                (void)snprintf(dl, 128u, "mono:%llu@boot:%llu",
                               (unsigned long long)c->pub
                                   .response_deadline.ns,
                               (unsigned long long)c->pub
                                   .response_deadline.boot_generation);
            } else {
                (void)snprintf(dl, 128u, "none");
            }
            memset(it, 0, sizeof(*it));
            it->struct_size = (uint32_t)sizeof(*it);
            it->flags = 0u;
            it->op = c->pub.op;
            it->task = !ef_cell_zero(&c->pub.task) ? c->pub.task
                                                   : c->pub.domain;
            it->execution_generation = c->pub.execution_generation;
            it->block_reason =
                (c->pub.state == (uint32_t)LV_CONTRIBUTION_REGISTERED)
                    ? (uint32_t)LV_REASON_NOT_READY
                    : (uint32_t)LV_REASON_UNKNOWN_OUTCOME;
            it->resolution = c->pub.resolution;
            it->action = 0u;
            it->scope = scope;
            it->resources = c->pub.target_ref;
            it->target_ref = c->pub.target_ref;
            it->expected_version = c->pub.expected_version;
            it->disposition_ref = disp;
            it->responsible = c->pub.responsible;
            it->next_responsible = NULL;
            it->deadline = dl;
            it->evidence = c->pub.resolution !=
                                   (uint32_t)LV_RESOLUTION_UNKNOWN
                               ? c->pub.resolution_evidence
                               : c->pub.evidence;
            it->handover_ref = c->pub.handover_ref;
            it->reserved2 = 0u;
            n += 1u;
        }
    }
    *out_count = total;
    (void)pthread_mutex_unlock(&e->lock);
    /* Keep the scratch strings alive until the next call/close. */
    free(e->scratch);
    e->scratch = scratch;
    e->scratch_cap = scratch != NULL ? (size_t)(cap < total ? cap : total) * 512u + 64u : 0u;
    if (cap < total) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    ef_ok(diag);
    return LV_OK;
}

/* ============================================================ stats API */
static lv_err op_stats(const lv_effects *effects, lv_effect_stats *out,
                       lv_diag *diag)
{
    lv_effects *e = (lv_effects *)effects;
    uint32_t i;
    uint64_t pending_now = 0u;
    if (e == NULL || out == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (pthread_mutex_lock(&e->lock) != 0) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < e->contrib_count; ++i) {
        const eff_contribution *c = &e->contribs[i];
        if (c->pub.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
            c->pub.state == (uint32_t)LV_CONTRIBUTION_ISOLATED ||
            (c->pub.flags &
             (uint32_t)LV_CONTRIBUTION_FLAG_PENDING_RESPONSIBILITY) != 0u) {
            pending_now += 1u;
        }
    }
    memset(out, 0, sizeof(*out));
    out->templates = e->template_count;
    out->domains = e->domain_count;
    out->contributions = e->contrib_count;
    out->disposal_records = e->record_count;
    out->evidence = e->evidence_count;
    out->begins = e->stats.begins;
    out->begins_idempotent = e->stats.begins_idempotent;
    out->applies = e->stats.applies;
    out->shadows = e->stats.shadows;
    out->shadows_failed = e->stats.shadows_failed;
    out->disposes = e->stats.disposes;
    out->undones = e->stats.undones;
    out->compensations = e->stats.compensations;
    out->refusals = e->stats.refusals;
    out->pending = pending_now;
    out->resolutions = e->stats.resolutions;
    out->transfers = e->stats.transfers;
    out->faults_emitted = e->stats.faults_emitted;
    (void)pthread_mutex_unlock(&e->lock);
    ef_ok(diag);
    return LV_OK;
}

/* ====================================================== open / close */
static lv_err op_open(void *ctx, const lv_effects_config *cfg,
                      lv_effects **out, lv_diag *diag)
{
    lv_effects *e;
    (void)ctx;
    if (cfg == NULL || out == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    *out = NULL;
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->arena == NULL || cfg->faults == NULL ||
        cfg->faults_handle == NULL || cfg->faults->emit == NULL ||
        cfg->faults->default_action == NULL ||
        cfg->faults->api_version != LVMPS_FAULTS_API_VERSION ||
        cfg->faults->struct_size < (uint32_t)sizeof(lv_faults_ops) ||
        cfg->writer_id == 0u || cfg->max_templates < 1u ||
        cfg->max_domains < 1u || cfg->max_contributions < 1u ||
        cfg->max_disposal_records < 1u || cfg->max_evidence < 1u ||
        cfg->default_required_durability > (uint32_t)LV_AT4_CROSS_REPO ||
        cfg->reserved != 0u || cfg->reserved2 != 0u || cfg->clock == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    if (cfg->store != NULL &&
        (cfg->store_handle == NULL ||
         cfg->store->api_version != LVMPS_STORE_API_VERSION ||
         cfg->store->append_log == NULL)) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    e = (lv_effects *)calloc(1u, sizeof(*e));
    if (e == NULL) {
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    e->cfg = *cfg;
    e->templates = (eff_template *)calloc(cfg->max_templates,
                                          sizeof(*e->templates));
    e->domains = (eff_domain *)calloc(cfg->max_domains, sizeof(*e->domains));
    e->contribs = (eff_contribution *)calloc(cfg->max_contributions,
                                             sizeof(*e->contribs));
    e->records = (eff_record *)calloc(cfg->max_disposal_records,
                                      sizeof(*e->records));
    e->evidence = (eff_indep *)calloc(cfg->max_evidence, sizeof(*e->evidence));
    if (e->templates == NULL || e->domains == NULL || e->contribs == NULL ||
        e->records == NULL || e->evidence == NULL) {
        free(e->templates);
        free(e->domains);
        free(e->contribs);
        free(e->records);
        free(e->evidence);
        free(e);
        return ef_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_EFFECT_DETAIL_CAPACITY, __LINE__);
    }
    if (pthread_mutex_init(&e->lock, NULL) != 0) {
        free(e->templates);
        free(e->domains);
        free(e->contribs);
        free(e->records);
        free(e->evidence);
        free(e);
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    e->next_domain_id = 1u;
    e->next_contribution_id = 1u;
    e->next_record_id = 1u;
    e->next_shadow_ref = 1u;
    e->next_evidence_id = 1u;
    e->next_handover_ref = 1u;
    e->next_created_seq = 1u;
    *out = e;
    ef_ok(diag);
    return LV_OK;
}

static lv_err op_close(lv_effects *e, lv_diag *diag)
{
    uint32_t i;
    if (e == NULL) {
        return ef_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       LVMPS_EFFECT_DETAIL_ARGS, __LINE__);
    }
    for (i = 0u; i < e->template_count; ++i) {
        free(e->templates[i].idem_scope);
        free(e->templates[i].responsible);
        free(e->templates[i].entry_ref);
        free(e->templates[i].impact);
    }
    for (i = 0u; i < e->domain_count; ++i) {
        free(e->domains[i].responsible);
        free(e->domains[i].ev);
    }
    for (i = 0u; i < e->contrib_count; ++i) {
        ef_free_contribution_fields(&e->contribs[i]);
    }
    for (i = 0u; i < e->record_count; ++i) {
        ef_free_record_fields(&e->records[i]);
    }
    for (i = 0u; i < e->evidence_count; ++i) {
        free(e->evidence[i].observer);
        free(e->evidence[i].basis_ref);
        free(e->evidence[i].ev);
    }
    free(e->templates);
    free(e->domains);
    free(e->contribs);
    free(e->records);
    free(e->evidence);
    free(e->scratch);
    (void)pthread_mutex_destroy(&e->lock);
    free(e);
    ef_ok(diag);
    return LV_OK;
}

static const lv_effect_ops g_effect_ops = {
    .api_version = LVMPS_EFFECT_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_effect_ops),
    .ctx = NULL,
    .open = op_open,
    .close = op_close,
    .register_template = op_register_template,
    .get_template = op_get_template,
    .list_templates = op_list_templates,
    .create_domain = op_create_domain,
    .get_domain = op_get_domain,
    .close_domain = op_close_domain,
    .transfer_responsibility = op_transfer_responsibility,
    .begin_operation = op_begin_operation,
    .shadow_validate = op_shadow_validate,
    .apply_effect = op_apply_effect,
    .dispose = op_dispose,
    .resolve = op_resolve,
    .get_contribution = op_get_contribution,
    .list_contributions = op_list_contributions,
    .get_disposal_record = op_get_disposal_record,
    .list_disposal_records = op_list_disposal_records,
    .put_independence_evidence = op_put_independence_evidence,
    .get_independence_evidence = op_get_independence_evidence,
    .list_independence_evidence = op_list_independence_evidence,
    .export_pending = op_export_pending,
    .stats = op_stats
};

const lv_effect_ops *lvmps_effect_ops_v1(void)
{
    return &g_effect_ops;
}

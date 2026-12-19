/* lv-MPS v1.11 selective revocation orchestration service.
 *
 * Implements the frozen kernel/revocation.h contract (LVMPS_REVOCATION_OPS_SYMBOL
 * "lvmps_revocation_ops_v1"). It is a library symbol/host revocation component
 * configured with the M6a effect service (the request table calls the optional
 * extension of kplug.effects; the effect ops themselves are exported the same
 * way from effect_service.c and no separate kplug.effects wrapper exists).
 *
 * M6a kernel/effect.h is the single authority for contribution/effect records,
 * disposal templates/records, independence evidence and inverse/compensation
 * execution. This module owns only: the revocation unit and scope, unique
 * execution right per governed op, freeze/drain barrier, classification,
 * independence policy, shared-write policy, cross-domain compensation-only
 * routing, dependency ordering/pause, the four-column report and the exported
 * progress snapshot (see revocation_codec.c).
 *
 * Concurrency: one mutex protects service state. Hooks and effect-service
 * calls are always made outside that mutex. A per-record runner bit makes
 * run()/resume() single-flight: a second caller observes the current report
 * and never repeats an inverse.
 *
 * ASCII-only by contract.
 */
#include <lvmps/kernel/revocation.h>

#include <lvmps/kernel/fixed_point.h>
#include "internal/revocation/revocation_internal.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const lv_revocation_ops *lvmps_revocation_ops_v1(void);

static rv_service g_rv = { .lock = PTHREAD_MUTEX_INITIALIZER };

rv_service *rv_singleton(void)
{
    return &g_rv;
}

void rv_lock(rv_service *st)
{
    (void)pthread_mutex_lock(&st->lock);
}

void rv_unlock(rv_service *st)
{
    (void)pthread_mutex_unlock(&st->lock);
}

void rv_ok(lv_diag *diag)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
    }
}

lv_err rv_fail(lv_diag *diag, lv_err err, lv_reason reason, const char *detail)
{
    if (diag != NULL) {
        memset(diag, 0, sizeof(*diag));
        diag->status = err;
        diag->reason = reason;
        diag->component = RV_COMPONENT;
        diag->component_version = RV_COMPONENT_VERSION;
        diag->detail = detail;
    }
    return err;
}

const char *rv_basis_token(uint32_t basis_id)
{
    switch (basis_id) {
    case RV_BASIS_NONE: return NULL;
    case RV_BASIS_UNDONE: return LVMPS_REVOCATION_BASIS_UNDONE;
    case RV_BASIS_COMPENSATED: return LVMPS_REVOCATION_BASIS_COMPENSATED;
    case RV_BASIS_ALREADY_SETTLED: return LVMPS_REVOCATION_BASIS_ALREADY_SETTLED;
    case RV_BASIS_ALREADY_DONE: return LVMPS_REVOCATION_BASIS_ALREADY_DONE;
    case RV_BASIS_UNPUBLISHED: return LVMPS_REVOCATION_BASIS_UNPUBLISHED;
    case RV_BASIS_TAKEOVER: return LVMPS_REVOCATION_BASIS_TAKEOVER;
    case RV_BASIS_SKIPPED_POLICY: return LVMPS_REVOCATION_BASIS_SKIPPED_POLICY;
    case RV_BASIS_INDEPENDENCE_UNPROVEN:
        return LVMPS_REVOCATION_BASIS_INDEPENDENCE_UNPROVEN;
    case RV_BASIS_INDEPENDENCE_CONFLICT:
        return LVMPS_REVOCATION_BASIS_INDEPENDENCE_CONFLICT;
    case RV_BASIS_SHARED_WRITE: return LVMPS_REVOCATION_BASIS_SHARED_WRITE;
    case RV_BASIS_DEPENDENCY_CYCLE: return LVMPS_REVOCATION_BASIS_DEPENDENCY_CYCLE;
    case RV_BASIS_DEPENDENCY_NOT_RESTORED:
        return LVMPS_REVOCATION_BASIS_DEPENDENCY_NOT_RESTORED;
    case RV_BASIS_DEPENDENCY_PENDING: return LVMPS_REVOCATION_BASIS_DEPENDENCY_PENDING;
    case RV_BASIS_SCOPE_INCOMPLETE: return LVMPS_REVOCATION_BASIS_SCOPE_INCOMPLETE;
    case RV_BASIS_SCOPE_MISMATCH: return LVMPS_REVOCATION_BASIS_SCOPE_MISMATCH;
    case RV_BASIS_ISOLATED: return LVMPS_REVOCATION_BASIS_ISOLATED;
    case RV_BASIS_ISOLATE_UNAVAILABLE:
        return LVMPS_REVOCATION_BASIS_ISOLATE_UNAVAILABLE;
    case RV_BASIS_REFUSED_EFFECT: return LVMPS_REVOCATION_BASIS_REFUSED_EFFECT;
    case RV_BASIS_SKIP_UNVERIFIED: return LVMPS_REVOCATION_BASIS_SKIP_UNVERIFIED;
    case RV_BASIS_RESIDUAL: return LVMPS_REVOCATION_BASIS_RESIDUAL;
    case RV_BASIS_PENDING: return LVMPS_REVOCATION_BASIS_PENDING;
    case RV_BASIS_COMPENSATION_PENDING:
        return LVMPS_REVOCATION_BASIS_COMPENSATION_PENDING;
    case RV_BASIS_COMPENSATION_REFUSED:
        return LVMPS_REVOCATION_BASIS_COMPENSATION_REFUSED;
    case RV_BASIS_COMPENSATION_UNAVAILABLE:
        return LVMPS_REVOCATION_BASIS_COMPENSATION_UNAVAILABLE;
    default: return NULL;
    }
}

/* ------------------------------------------------------- small utilities */

int rv_op_eq(const lv_op_id *a, const lv_op_id *b)
{
    return a->issuance_domain == b->issuance_domain &&
           a->boot_generation == b->boot_generation &&
           a->sequence == b->sequence;
}

int rv_cell_eq(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

int rv_cell_valid(lv_cell_id a)
{
    return a.realm != 0u && a.instance != 0u && a.generation != 0u;
}

int rv_cell_valid_or_zero(lv_cell_id a)
{
    return rv_cell_valid(a) ||
           (a.realm == 0u && a.instance == 0u && a.generation == 0u);
}

static char *rv_strdup_n(const char *s, size_t max_len)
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
    if (p != NULL) {
        memcpy(p, s, n + 1u);
    }
    return p;
}

static void rv_put_u64le(uint8_t *p, uint64_t v)
{
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        p[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

/* ------------------------------------------------------- evidence storage */

void rv_ev_init(rv_ev *e)
{
    memset(e, 0, sizeof(*e));
}

void rv_ev_clear(rv_ev *e)
{
    if (e == NULL) {
        return;
    }
    free(e->buf);
    memset(e, 0, sizeof(*e));
}

int rv_ev_src_valid(const lv_evidence *e)
{
    if (e == NULL) {
        return 0;
    }
    if (e->kind > (uint32_t)LV_EVIDENCE_DISPOSAL || e->reserved != 0u ||
        e->len > (size_t)RV_EVIDENCE_MAX) {
        return 0;
    }
    if (e->len > 0u && e->data == NULL) {
        return 0;
    }
    return 1;
}

int rv_ev_present(const rv_ev *e)
{
    return e != NULL && e->len > 0u && e->buf != NULL;
}

lv_err rv_ev_copy(rv_ev *dst, const lv_evidence *src)
{
    uint8_t *p = NULL;
    size_t n;
    if (dst == NULL) {
        return LV_E_INTERNAL;
    }
    rv_ev_clear(dst);
    if (src == NULL) {
        return LV_OK;
    }
    if (!rv_ev_src_valid(src)) {
        return LV_E_INTERNAL;
    }
    n = src->len;
    if (n > 0u) {
        p = (uint8_t *)malloc(n);
        if (p == NULL) {
            return LV_E_ARENA_FULL;
        }
        memcpy(p, src->data, n);
    }
    dst->kind = src->kind;
    dst->version = src->version;
    dst->flags = src->flags;
    dst->len = n;
    dst->digest = n > 0u ? lvmps_fnv1a64(p, n) : 0u;
    dst->buf = p;
    return LV_OK;
}

lv_err rv_ev_bytes(rv_ev *dst, uint32_t kind, const void *data, size_t len)
{
    lv_evidence ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.version = 1u;
    ev.data = (const uint8_t *)data;
    ev.len = len;
    return rv_ev_copy(dst, &ev);
}

void rv_ev_out(const rv_ev *e, lv_evidence *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (e == NULL) {
        return;
    }
    out->kind = e->kind;
    out->version = e->version;
    out->flags = e->flags;
    out->len = e->len;
    out->digest = e->len > 0u ? lvmps_fnv1a64(e->buf, e->len) : 0u;
    out->data = e->len > 0u ? e->buf : NULL;
}

/* ---------------------------------------------------------- record helpers */

void rv_free_item(rv_item *it)
{
    if (it == NULL) {
        return;
    }
    rv_ev_clear(&it->evidence);
    rv_ev_clear(&it->record_evidence);
    rv_ev_clear(&it->comp_evidence);
    free(it->deps);
    free(it->target_ref);
    free(it->dedup_key);
    memset(it, 0, sizeof(*it));
}

void rv_free_record(rv_record *r)
{
    uint32_t i;
    if (r == NULL) {
        return;
    }
    if (r->items != NULL) {
        for (i = 0u; i < r->item_count; ++i) {
            rv_free_item(&r->items[i]);
        }
        free(r->items);
    }
    free(r->order);
    free(r->requester);
    free(r->sel_ids);
    rv_ev_clear(&r->authority_ev);
    rv_ev_clear(&r->request_ev);
    rv_ev_clear(&r->drain_ev);
    rv_ev_clear(&r->freeze_ev);
    rv_ev_clear(&r->collect_ev);
    rv_ev_clear(&r->report_evidence);
    memset(r, 0, sizeof(*r));
}

int rv_record_is_terminal(const rv_record *r)
{
    return r->phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED ||
           r->phase == (uint32_t)LV_REVOCATION_PHASE_FAILED ||
           r->phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED ||
           r->phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED;
}

void rv_fill_report_locked(const rv_record *r, lv_revocation_report *out)
{
    uint32_t i;
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->revocation_id = r->revocation_id;
    out->phase = r->phase;
    out->verdict = r->verdict;
    out->complete = r->complete;
    out->scope = r->pub.scope;
    out->subject = r->pub.subject;
    out->actor = r->pub.actor;
    out->op = r->pub.op;
    out->items_total = r->item_count;
    out->unverified_skipped = 0u;
    for (i = 0u; i < r->item_count; ++i) {
        const rv_item *it = &r->items[i];
        switch (it->category) {
        case LV_REVOCATION_CAT_UNDONE: out->undone += 1u; break;
        case LV_REVOCATION_CAT_SKIPPED: out->skipped += 1u; break;
        case LV_REVOCATION_CAT_REFUSED:
            out->refused += 1u;
            if (it->basis_id == (uint32_t)RV_BASIS_SKIP_UNVERIFIED) {
                out->unverified_skipped += 1u;
            }
            break;
        case LV_REVOCATION_CAT_RESIDUAL: out->residual += 1u; break;
        case LV_REVOCATION_CAT_COMPENSATED: out->compensated += 1u; break;
        case LV_REVOCATION_CAT_PENDING: out->pending += 1u; break;
        default: break;
        }
    }
    out->scope_complete = r->scope_complete;
    out->scope_incomplete = r->scope_incomplete;
    out->independence_status = r->independence_status;
    out->isolation_mode = r->isolation_mode;
    out->retry_attempts = r->retry_attempts;
    out->cycle_len = r->cycle_len;
    for (i = 0u; i < LVMPS_REVOCATION_MAX_CYCLE; ++i) {
        out->cycle_ids[i] = r->cycle_ids[i];
    }
    out->frozen_digest = r->frozen_digest;
    memset(&out->drain_counts, 0, sizeof(out->drain_counts));
    out->drain_counts.struct_size = (uint32_t)sizeof(out->drain_counts);
    out->drain_counts.in_flight = r->drain_in_flight;
    out->drain_counts.delayed_writes = r->drain_delayed;
    out->drain_counts.background = r->drain_background;
    rv_ev_out(&r->drain_ev, &out->drain_counts.evidence);
    out->started_at = r->started_at;
    out->frozen_at = r->frozen_at;
    out->finished_at = r->finished_at;
    out->updated_at = r->updated_at;
    rv_ev_out(&r->report_evidence, &out->evidence);
}

lv_err rv_hook_request(rv_record *r, lv_revocation_request *out)
{
    if (r == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    *out = r->pub;
    out->struct_size = (uint32_t)sizeof(*out);
    out->revocation_id = r->revocation_id;
    out->requester = r->requester;
    out->contributions = r->sel_ids;
    out->contribution_count = r->sel_count;
    out->policy = &r->policy_pub;
    rv_ev_out(&r->authority_ev, &out->authority_evidence);
    rv_ev_out(&r->request_ev, &out->evidence);
    return LV_OK;
}

/* ---------------------------------------------------- classification facts */

static void rv_apply_record_meta(rv_item *it, const lv_contribution_record *rec,
                                 int has_tmpl, const lv_disposal_template *tmpl)
{
    uint32_t f = 0u;
    uint32_t i;
    uint32_t sw = 0u;
    uint32_t al = 0u;
    uint32_t ex = 0u;
    uint32_t foreign = 0u;
    uint32_t external = 0u;
    uint32_t inb;
    uint32_t oob;

    it->effect_domain_id = rec->effect_domain_id;
    it->execution_generation = rec->execution_generation;
    it->op = rec->op;
    it->domain = rec->domain;
    it->task = rec->task;
    it->instance = rec->instance;
    it->resource_owner = rec->resource_owner;
    it->handover_ref = rec->handover_ref;
    it->record_generation = rec->record_generation;
    it->observed_version = rec->version;
    it->disposal_record_id = rec->disposal.record_id;
    it->target_generation = rec->target_generation;
    it->expected_version = rec->expected_version;
    it->boundary = rec->boundary;
    it->effect_kind = rec->effect_kind;
    it->disposal_kind = rec->disposal_kind;
    it->state = rec->state;

    sw = (rec->flags & (uint32_t)LV_CONTRIBUTION_FLAG_SHARED_WRITE) != 0u;
    ex = (rec->flags & (uint32_t)LV_CONTRIBUTION_FLAG_EXCLUSIVE_RECOVERY_RIGHT) != 0u;
    al = (rec->flags & (uint32_t)LV_CONTRIBUTION_FLAG_ALIASED) != 0u;
    for (i = 0u; i < it->dep_count; ++i) {
        if (it->deps[i].kind == (uint32_t)LV_EFFECT_DEP_SHARED_WRITE) {
            sw = 1u;
        }
        if (it->deps[i].kind == (uint32_t)LV_EFFECT_DEP_ALIAS) {
            al = 1u;
        }
    }
    it->shared_write = sw;
    it->aliased = al;
    it->exclusive_recovery = ex;
    it->transferred = (rec->flags & (uint32_t)LV_CONTRIBUTION_FLAG_TRANSFERRED) != 0u ||
                      rec->handover_ref != 0u;
    it->unpublished = rec->state == (uint32_t)LV_CONTRIBUTION_REGISTERED ? 1u : 0u;
    /* The effect service marks every OUT_OF_BOUND contribution with the
     * EXTERNAL_EFFECT flag, so routing must distinguish the template's effect
     * kind: same-domain OUT_OF_BOUND still goes through effects->dispose forward
     * compensation; only effect_kind == EXTERNAL (or a foreign owner/target)
     * uses the dependency compensation adapter. */
    external = rec->effect_kind == (uint32_t)LV_EFFECT_EXTERNAL;
    if (rv_cell_valid(rec->resource_owner) &&
        !(rv_cell_eq(rec->resource_owner, rec->domain) ||
          rv_cell_eq(rec->resource_owner, rec->task) ||
          rv_cell_eq(rec->resource_owner, rec->instance))) {
        foreign = 1u;
    }
    if (has_tmpl != 0 && tmpl != NULL && rv_cell_valid(tmpl->target_domain) &&
        !(rv_cell_eq(tmpl->target_domain, rec->domain) ||
          rv_cell_eq(tmpl->target_domain, rec->task) ||
          rv_cell_eq(tmpl->target_domain, rec->instance))) {
        foreign = 1u;
    }
    inb = rec->boundary == (uint32_t)LV_EFFECT_IN_BOUND ? 1u : 0u;
    oob = rec->boundary == (uint32_t)LV_EFFECT_OUT_OF_BOUND ? 1u : 0u;
    it->foreign = foreign;
    if (inb != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_IN_BOUND;
    }
    if (oob != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_OUT_OF_BOUND;
    }
    if (external != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_EXTERNAL;
    }
    if (foreign != 0u || external != 0u || oob != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_CROSS_DOMAIN;
    }
    if (sw != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_SHARED_WRITE;
    }
    if (ex != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_EXCLUSIVE_RECOVERY;
    }
    if (al != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_ALIASED;
    }
    if (it->transferred != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_TRANSFERRED;
    }
    if (it->unpublished != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_UNPUBLISHED;
    }
    if (it->route == (uint32_t)RV_ROUTE_ADAPTER || foreign != 0u || external != 0u) {
        f |= (uint32_t)LV_REVOCATION_ITEM_FLAG_COMPENSATION_ROUTE;
    }
    it->flags = f;
    if (oob != 0u || external != 0u || foreign != 0u) {
        it->comp_flag = 1u;
    }
}

/* Fetch one contribution record, copy its borrowed data and classify it. */
static lv_err rv_fetch_item(rv_service *st, rv_item *it, uint64_t cid, lv_diag *diag)
{
    lv_contribution_record rec;
    lv_disposal_template tmpl;
    lv_diag d;
    lv_err err;
    int has_tmpl = 0;
    uint32_t i;

    memset(&d, 0, sizeof(d));
    memset(&rec, 0, sizeof(rec));
    err = st->cfg.effects->get_contribution(st->cfg.effects_handle, cid, &rec, &d);
    if (err != LV_OK) {
        if (diag != NULL) {
            *diag = d;
            diag->status = err;
            diag->component = RV_COMPONENT;
            diag->component_version = RV_COMPONENT_VERSION;
        }
        return err;
    }
    if (rec.contribution_id != cid) {
        return LV_E_STALE_HANDLE;
    }
    /* Copy every borrowed pointer before calling the effect service again. */
    rv_free_item(it);
    memset(it, 0, sizeof(*it));
    it->contribution_id = cid;
    it->target_ref = rv_strdup_n(rec.target_ref, LVMPS_EFFECT_TARGET_REF_MAX);
    if (it->target_ref == NULL) {
        return LV_E_INTERNAL;
    }
    if (rec.dedup_key != NULL && rec.dedup_key[0] != '\0') {
        it->dedup_key = rv_strdup_n(rec.dedup_key, LVMPS_EFFECT_DEDUP_KEY_MAX);
        if (it->dedup_key == NULL) {
            return LV_E_INTERNAL;
        }
    }
    if (rec.dep_count > 0u && rec.deps != NULL) {
        if (rec.dep_count > LVMPS_EFFECT_MAX_DEPS) {
            return LV_E_INTERNAL;
        }
        it->deps = (lv_contribution_dep *)calloc(rec.dep_count, sizeof(*it->deps));
        if (it->deps == NULL) {
            return LV_E_ARENA_FULL;
        }
        memcpy(it->deps, rec.deps, (size_t)rec.dep_count * sizeof(*it->deps));
        it->dep_count = rec.dep_count;
    }
    if (rv_ev_src_valid(&rec.evidence)) {
        (void)rv_ev_copy(&it->record_evidence, &rec.evidence);
    }
    memset(&tmpl, 0, sizeof(tmpl));
    memset(&d, 0, sizeof(d));
    if (st->cfg.effects->get_template != NULL &&
        st->cfg.effects->get_template(st->cfg.effects_handle,
                                      rec.disposal.template_id,
                                      rec.disposal.template_version, &tmpl,
                                      &d) == LV_OK) {
        has_tmpl = 1;
    }
    rv_apply_record_meta(it, &rec, has_tmpl, has_tmpl != 0 ? &tmpl : NULL);
    for (i = 0u; i < it->dep_count; ++i) {
        (void)i;
    }
    return LV_OK;
}

static int rv_cmp_item_id(const void *a, const void *b)
{
    const rv_item *ia = (const rv_item *)a;
    const rv_item *ib = (const rv_item *)b;
    if (ia->contribution_id < ib->contribution_id) {
        return -1;
    }
    if (ia->contribution_id > ib->contribution_id) {
        return 1;
    }
    return 0;
}

static int rv_cmp_u64(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a;
    uint64_t y = *(const uint64_t *)b;
    if (x < y) {
        return -1;
    }
    if (x > y) {
        return 1;
    }
    return 0;
}

uint64_t rv_compute_digest(const rv_item *items, uint32_t n)
{
    uint8_t buf[8u + LVMPS_REVOCATION_MAX_ITEMS * 48u];
    size_t off = 0u;
    uint32_t i;
    rv_put_u64le(buf + off, (uint64_t)n);
    off += 8u;
    for (i = 0u; i < n; ++i) {
        rv_put_u64le(buf + off, items[i].contribution_id);
        rv_put_u64le(buf + off + 8u, items[i].effect_domain_id);
        rv_put_u64le(buf + off + 16u, items[i].execution_generation);
        rv_put_u64le(buf + off + 24u, items[i].op.issuance_domain);
        rv_put_u64le(buf + off + 32u, items[i].op.boot_generation);
        rv_put_u64le(buf + off + 40u, items[i].op.sequence);
        off += 48u;
    }
    return lvmps_fnv1a64(buf, off);
}

/* Build the frozen item set for ids[0..n-1] (sorted copy). On return the items
 * are installed in r and r->item_count/r->frozen_digest are set. Returns LV_OK,
 * RV_SCOPE_BAD (items installed and marked REFUSED for scope mismatch /
 * incomplete) or an allocation error. */
static lv_err rv_build_items(rv_service *st, rv_record *r, const uint64_t *ids,
                             uint32_t n, uint32_t *out_scope_flag)
{
    rv_item *items;
    uint32_t i;
    int missing = 0;
    int mismatch = 0;
    lv_err err = LV_OK;
    lv_diag d;

    *out_scope_flag = 0u;
    items = (rv_item *)calloc(n > 0u ? n : 1u, sizeof(rv_item));
    if (items == NULL) {
        return LV_E_ARENA_FULL;
    }
    for (i = 0u; i < n; ++i) {
        memset(&d, 0, sizeof(d));
        err = rv_fetch_item(st, &items[i], ids[i], &d);
        if (err != LV_OK) {
            missing = 1;
            rv_free_item(&items[i]);
            memset(&items[i], 0, sizeof(items[i]));
            items[i].contribution_id = ids[i];
            items[i].category = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            items[i].basis_id = (uint32_t)RV_BASIS_SCOPE_MISMATCH;
            continue;
        }
        if (r->pub.execution_generation != 0u &&
            items[i].execution_generation != r->pub.execution_generation) {
            mismatch = 1;
        }
    }
    qsort(items, n, sizeof(rv_item), rv_cmp_item_id);

    rv_lock(st);
    r->items = items;
    r->item_count = n;
    r->order_valid = 0u;
    if (missing != 0 || mismatch != 0) {
        for (i = 0u; i < n; ++i) {
            if (items[i].category == (uint32_t)LV_REVOCATION_CAT_NONE) {
                items[i].category = (uint32_t)LV_REVOCATION_CAT_REFUSED;
                items[i].basis_id = (uint32_t)(missing != 0 ? RV_BASIS_SCOPE_INCOMPLETE
                                                             : RV_BASIS_SCOPE_MISMATCH);
            }
        }
        r->scope_complete = 0u;
        r->scope_incomplete = missing != 0 ? 1u : 0u;
        r->phase = (uint32_t)LV_REVOCATION_PHASE_REFUSED;
        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_REFUSED;
        r->complete = 0u;
        r->frozen = 0u;
        r->gates_done = 1u;
        *out_scope_flag = 1u;
        rv_unlock(st);
        return RV_SCOPE_BAD;
    }
    r->frozen_digest = rv_compute_digest(items, n);
    *out_scope_flag = n > 0u ? 1u : 0u;
    rv_unlock(st);
    return LV_OK;
}

/* --------------------------------------------- dependency order and cycle */

static int rv_find_item_index(const rv_record *r, uint64_t cid)
{
    uint32_t lo = 0u;
    uint32_t hi = r->item_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        if (r->items[mid].contribution_id == cid) {
            return (int)mid;
        }
        if (r->items[mid].contribution_id < cid) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return -1;
}

typedef struct rv_cycle_ctx {
    const rv_record *r;
    const int *head;
    const uint32_t *to;
    const uint32_t *next;
    uint8_t *color;
    uint32_t *path;
    uint32_t path_len;
    uint32_t found;
    uint32_t cycle_len;
    uint64_t cycle_ids[LVMPS_REVOCATION_MAX_CYCLE];
} rv_cycle_ctx;

static void rv_cycle_dfs(rv_cycle_ctx *c, uint32_t u)
{
    uint32_t e;
    uint32_t k;
    if (c->found != 0u) {
        return;
    }
    c->color[u] = 1u;
    c->path[c->path_len++] = u;
    for (e = (uint32_t)c->head[u]; e != UINT32_MAX; e = c->next[e]) {
        uint32_t v = c->to[e];
        if (c->color[v] == 0u) {
            rv_cycle_dfs(c, v);
            if (c->found != 0u) {
                return;
            }
        } else if (c->color[v] == 1u) {
            uint32_t start = 0u;
            for (k = 0u; k < c->path_len; ++k) {
                if (c->path[k] == v) {
                    start = k;
                    break;
                }
            }
            c->cycle_len = c->path_len - start;
            for (k = 0u; k < c->cycle_len && k < LVMPS_REVOCATION_MAX_CYCLE; ++k) {
                c->cycle_ids[k] = c->r->items[c->path[start + k]].contribution_id;
            }
            if (c->cycle_len > LVMPS_REVOCATION_MAX_CYCLE) {
                c->cycle_len = LVMPS_REVOCATION_MAX_CYCLE;
            }
            c->found = 1u;
            return;
        }
    }
    c->path_len--;
    c->color[u] = 2u;
}

/* Builds r->order (dependents before prerequisites). Sets r->order_valid=0 and
 * r->cycle_len/cycle_ids when a dependency cycle prevents safe ordering. */
static void rv_build_order_locked(rv_record *r)
{
    uint32_t n = r->item_count;
    uint32_t *head;
    uint32_t *indeg;
    uint32_t *to;
    uint32_t *next;
    uint8_t *taken;
    uint32_t edge_count = 0u;
    uint32_t i;
    uint32_t e;
    uint32_t pos;

    free(r->order);
    r->order = NULL;
    r->order_valid = 0u;
    r->cycle_len = 0u;
    memset(r->cycle_ids, 0, sizeof(r->cycle_ids));
    if (n == 0u) {
        r->order_valid = 1u;
        return;
    }
    for (i = 0u; i < n; ++i) {
        uint32_t k;
        for (k = 0u; k < r->items[i].dep_count; ++k) {
            const lv_contribution_dep *d = &r->items[i].deps[k];
            if ((d->kind == (uint32_t)LV_EFFECT_DEP_PREDECESSOR ||
                 d->kind == (uint32_t)LV_EFFECT_DEP_DEPENDS_ON) &&
                d->contribution_id != r->items[i].contribution_id &&
                rv_find_item_index(r, d->contribution_id) >= 0) {
                edge_count += 1u;
            }
        }
    }
    head = (uint32_t *)malloc(n * sizeof(uint32_t));
    indeg = (uint32_t *)calloc(n, sizeof(uint32_t));
    taken = (uint8_t *)calloc(n, sizeof(uint8_t));
    r->order = (uint32_t *)malloc(n * sizeof(uint32_t));
    to = edge_count > 0u ? (uint32_t *)malloc(edge_count * sizeof(uint32_t)) : NULL;
    next = edge_count > 0u ? (uint32_t *)malloc(edge_count * sizeof(uint32_t)) : NULL;
    if (head == NULL || indeg == NULL || taken == NULL || r->order == NULL ||
        (edge_count > 0u && (to == NULL || next == NULL))) {
        free(head);
        free(indeg);
        free(taken);
        free(to);
        free(next);
        free(r->order);
        r->order = NULL;
        return;
    }
    for (i = 0u; i < n; ++i) {
        head[i] = UINT32_MAX;
    }
    e = 0u;
    for (i = 0u; i < n; ++i) {
        uint32_t k;
        for (k = 0u; k < r->items[i].dep_count; ++k) {
            const lv_contribution_dep *d = &r->items[i].deps[k];
            int j;
            if (d->kind != (uint32_t)LV_EFFECT_DEP_PREDECESSOR &&
                d->kind != (uint32_t)LV_EFFECT_DEP_DEPENDS_ON) {
                continue;
            }
            if (d->contribution_id == r->items[i].contribution_id) {
                continue;
            }
            j = rv_find_item_index(r, d->contribution_id);
            if (j < 0) {
                continue;
            }
            to[e] = (uint32_t)j;
            next[e] = head[i];
            head[i] = e;
            indeg[j] += 1u;
            e += 1u;
        }
    }
    /* Kahn: ready = no dependent left to process; pick smallest id. */
    for (pos = 0u; pos < n; ++pos) {
        uint32_t pick = UINT32_MAX;
        for (i = 0u; i < n; ++i) {
            if (taken[i] == 0u && indeg[i] == 0u) {
                pick = i;
                break;
            }
        }
        if (pick == UINT32_MAX) {
            /* Cycle: report the concrete chain. */
            rv_cycle_ctx cc;
            uint8_t *color = (uint8_t *)calloc(n, sizeof(uint8_t));
            uint32_t *path = (uint32_t *)malloc(n * sizeof(uint32_t));
            memset(&cc, 0, sizeof(cc));
            if (color != NULL && path != NULL) {
                cc.r = r;
                cc.head = (const int *)head;
                cc.to = to;
                cc.next = next;
                cc.color = color;
                cc.path = path;
                for (i = 0u; i < n && cc.found == 0u; ++i) {
                    if (color[i] == 0u) {
                        rv_cycle_dfs(&cc, i);
                    }
                }
                r->cycle_len = cc.cycle_len;
                memcpy(r->cycle_ids, cc.cycle_ids, sizeof(r->cycle_ids));
            }
            free(color);
            free(path);
            free(head);
            free(indeg);
            free(taken);
            free(to);
            free(next);
            free(r->order);
            r->order = NULL;
            r->order_valid = 0u;
            return;
        }
        r->order[pos] = pick;
        taken[pick] = 1u;
        for (e = head[pick]; e != UINT32_MAX; e = next[e]) {
            if (indeg[to[e]] > 0u) {
                indeg[to[e]] -= 1u;
            }
        }
    }
    r->order_valid = 1u;
    free(head);
    free(indeg);
    free(taken);
    free(to);
    free(next);
}

/* 0 = no blocking dependent, 1 = dependent pending/unknown, 2 = dependent
 * refused/residual (not restored). */
static int rv_dep_pause_state(const rv_record *r, uint32_t idx)
{
    uint64_t cid = r->items[idx].contribution_id;
    uint32_t x;
    uint32_t k;
    int pending = 0;
    for (x = 0u; x < r->item_count; ++x) {
        const rv_item *ix = &r->items[x];
        int depends = 0;
        if (x == idx) {
            continue;
        }
        for (k = 0u; k < ix->dep_count; ++k) {
            if ((ix->deps[k].kind == (uint32_t)LV_EFFECT_DEP_PREDECESSOR ||
                 ix->deps[k].kind == (uint32_t)LV_EFFECT_DEP_DEPENDS_ON) &&
                ix->deps[k].contribution_id == cid) {
                depends = 1;
                break;
            }
        }
        if (depends == 0) {
            continue;
        }
        if (ix->category == (uint32_t)LV_REVOCATION_CAT_RESIDUAL ||
            ix->category == (uint32_t)LV_REVOCATION_CAT_REFUSED) {
            return 2;
        }
        if (ix->category == (uint32_t)LV_REVOCATION_CAT_PENDING ||
            ix->category == (uint32_t)LV_REVOCATION_CAT_NONE) {
            pending = 1;
        }
    }
    return pending;
}

/* --------------------------------------------------- configure operation */

static lv_err rv_cfg_args(rv_service *st, lv_diag *diag)
{
    if (st != NULL) {
        st->ctr.args_rejects += 1u;
    }
    return rv_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                   LVMPS_REVOCATION_DETAIL_ARGS);
}

static lv_err rv_cfg_config(lv_diag *diag)
{
    return rv_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                   LVMPS_REVOCATION_DETAIL_CONFIG);
}

static lv_err rv_op_configure(void *ctx, const lv_revocation_config *cfg,
                              lv_diag *diag)
{
    rv_service *st = rv_singleton();
    uint32_t max_rev;
    uint32_t max_items;
    uint32_t max_pairs;
    uint32_t def_ind = (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY;
    uint32_t def_sw = (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE;
    uint32_t def_retry = 0u;
    (void)ctx;

    rv_ok(diag);
    rv_lock(st);
    if (st->configured != 0u) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    if (cfg == NULL) {
        rv_unlock(st);
        return rv_cfg_args(st, diag);
    }
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->reserved != 0u || cfg->reserved2 != 0u) {
        rv_unlock(st);
        return rv_cfg_args(st, diag);
    }
    if (cfg->effects == NULL || cfg->effects_handle == NULL ||
        cfg->effects->api_version != LVMPS_EFFECT_API_VERSION ||
        cfg->effects->struct_size <
            (uint32_t)offsetof(lv_effect_ops, export_pending) ||
        cfg->effects->get_contribution == NULL ||
        cfg->effects->get_template == NULL ||
        cfg->effects->dispose == NULL ||
        cfg->effects->resolve == NULL) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    if (cfg->authorize == NULL || cfg->freeze == NULL || cfg->probe == NULL ||
        cfg->collect == NULL || cfg->collect_independence == NULL) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    max_rev = cfg->max_revocations != 0u ? cfg->max_revocations
                                          : RV_DEFAULT_MAX_REVOCATIONS;
    max_items = cfg->max_items != 0u ? cfg->max_items : RV_DEFAULT_MAX_ITEMS;
    max_pairs = cfg->max_independence_pairs != 0u ? cfg->max_independence_pairs
                                                   : RV_DEFAULT_MAX_PAIRS;
    if (max_rev > LVMPS_REVOCATION_MAX_REVOCATIONS ||
        max_items > LVMPS_REVOCATION_MAX_ITEMS ||
        max_pairs > LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS ||
        cfg->max_retries > LVMPS_REVOCATION_MAX_RETRIES) {
        rv_unlock(st);
        return rv_cfg_args(st, diag);
    }
    if (cfg->default_policy.struct_size != 0u) {
        const lv_revocation_policy *p = &cfg->default_policy;
        if (p->struct_size != (uint32_t)sizeof(*p) || p->flags != 0u ||
            p->reserved != 0u || p->reserved2 != 0u || p->reserved3 != 0u) {
            rv_unlock(st);
            return rv_cfg_args(st, diag);
        }
        if (p->independence_mode != 0u) {
            if (p->independence_mode != (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY &&
                p->independence_mode != (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE) {
                rv_unlock(st);
                return rv_cfg_args(st, diag);
            }
            def_ind = p->independence_mode;
        }
        if (p->shared_write_mode != 0u) {
            if (p->shared_write_mode < (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE ||
                p->shared_write_mode >
                    (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD) {
                rv_unlock(st);
                return rv_cfg_args(st, diag);
            }
            def_sw = p->shared_write_mode;
        }
        def_retry = p->retry_limit;
        if (def_retry > cfg->max_retries) {
            def_retry = cfg->max_retries;
        }
    }
    st->cfg = *cfg;
    st->max_revocations = max_rev;
    st->max_items = max_items;
    st->max_retries = cfg->max_retries;
    st->max_independence_pairs = max_pairs;
    st->def_inde_mode = def_ind;
    st->def_shared_mode = def_sw;
    st->def_retry_limit = def_retry;
    st->records = (rv_record *)calloc(max_rev, sizeof(rv_record));
    if (st->records == NULL) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_CAPACITY);
    }
    st->record_capacity = max_rev;
    st->next_revocation_id = 1u;
    st->next_seq = 1u;
    st->in_use = 0u;
    memset(&st->ctr, 0, sizeof(st->ctr));
    st->configured = 1u;
    rv_unlock(st);
    return LV_OK;
}

/* -------------------------------------------------------- request policy */

static lv_err rv_resolve_policy(rv_service *st, const lv_revocation_request *q,
                                uint32_t *out_ind, uint32_t *out_sw,
                                uint32_t *out_retry)
{
    uint32_t ind = st->def_inde_mode;
    uint32_t sw = st->def_shared_mode;
    uint32_t retry = st->def_retry_limit;
    if (q->policy != NULL) {
        const lv_revocation_policy *p = q->policy;
        if (p->struct_size != (uint32_t)sizeof(*p) || p->flags != 0u ||
            p->reserved != 0u || p->reserved2 != 0u || p->reserved3 != 0u) {
            return LV_E_INTERNAL;
        }
        if (p->independence_mode != 0u) {
            if (p->independence_mode != (uint32_t)LV_REVOCATION_INDEPENDENCE_DENY &&
                p->independence_mode != (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE) {
                return LV_E_INTERNAL;
            }
            ind = p->independence_mode;
        }
        if (p->shared_write_mode != 0u) {
            if (p->shared_write_mode < (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE ||
                p->shared_write_mode >
                    (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD) {
                return LV_E_INTERNAL;
            }
            sw = p->shared_write_mode;
        }
        retry = p->retry_limit;
        if (retry > st->max_retries) {
            retry = st->max_retries;
        }
    }
    *out_ind = ind;
    *out_sw = sw;
    *out_retry = retry;
    return LV_OK;
}

static int rv_ev_content_eq(const rv_ev *a, const lv_evidence *b)
{
    size_t n = b != NULL ? b->len : 0u;
    if (a->len != n) {
        return 0;
    }
    if (n == 0u) {
        return 1;
    }
    if (b->data == NULL) {
        return 0;
    }
    return memcmp(a->buf, b->data, n) == 0;
}

static int rv_request_matches(const rv_record *r, const lv_revocation_request *q,
                              uint32_t ind, uint32_t sw, uint32_t retry,
                              const uint64_t *ids, uint32_t n)
{
    uint32_t i;
    if (r->pub.scope != q->scope || !rv_cell_eq(r->pub.subject, q->subject) ||
        !rv_cell_eq(r->pub.actor, q->actor) ||
        !rv_cell_eq(r->pub.parent, q->parent) ||
        r->pub.execution_generation != q->execution_generation ||
        r->pub.auth_version != q->auth_version ||
        r->pub.requester_id_hash != q->requester_id_hash ||
        (r->pub.flags & (uint32_t)LV_REVOCATION_FLAG_ALREADY_FROZEN) !=
            (q->flags & (uint32_t)LV_REVOCATION_FLAG_ALREADY_FROZEN) ||
        r->inde_mode != ind || r->shared_mode != sw || r->retry_limit != retry) {
        return 0;
    }
    if (strcmp(r->requester, q->requester) != 0) {
        return 0;
    }
    if (r->sel_count != n) {
        return 0;
    }
    for (i = 0u; i < n; ++i) {
        if (r->sel_ids[i] != ids[i]) {
            return 0;
        }
    }
    if (r->pub.deadline.ns != q->deadline.ns ||
        r->pub.deadline.boot_generation != q->deadline.boot_generation) {
        return 0;
    }
    if (!rv_ev_content_eq(&r->authority_ev, &q->authority_evidence) ||
        !rv_ev_content_eq(&r->request_ev, &q->evidence)) {
        return 0;
    }
    return 1;
}

rv_record *rv_find_by_id_locked(rv_service *st, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < st->record_capacity; ++i) {
        if (st->records[i].used != 0u && st->records[i].revocation_id == id) {
            return &st->records[i];
        }
    }
    return NULL;
}

static rv_record *rv_find_by_op_locked(rv_service *st, const lv_op_id *op)
{
    uint32_t i;
    for (i = 0u; i < st->record_capacity; ++i) {
        if (st->records[i].used != 0u && rv_op_eq(&st->records[i].pub.op, op)) {
            return &st->records[i];
        }
    }
    return NULL;
}

rv_record *rv_find_free_locked(rv_service *st)
{
    uint32_t i;
    for (i = 0u; i < st->record_capacity; ++i) {
        if (st->records[i].used == 0u) {
            return &st->records[i];
        }
    }
    return NULL;
}

/* ------------------------------------------------------------ begin op */

static lv_err rv_op_begin(void *ctx, const lv_revocation_request *q,
                          lv_revocation_report *out, lv_diag *diag)
{
    rv_service *st = rv_singleton();
    uint64_t ids[LVMPS_REVOCATION_MAX_ITEMS];
    uint32_t n = 0u;
    uint32_t i;
    uint32_t j;
    uint32_t ind;
    uint32_t sw;
    uint32_t retry;
    rv_record *rec;
    lv_hook_decision dec;
    lv_err herr;
    lv_err err;
    (void)ctx;

    rv_ok(diag);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    rv_unlock(st);
    if (q == NULL || out == NULL) {
        return rv_cfg_args(st, diag);
    }
    if (q->struct_size != (uint32_t)sizeof(*q) ||
        (q->flags & (uint32_t)LV_REVOCATION_FLAG_RESERVED_MASK) != 0u ||
        q->scope < (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS ||
        q->scope > (uint32_t)LV_REVOCATION_SCOPE_INIT_CANCEL ||
        !lvmps_op_id_valid(q->op) || q->auth_version == 0u ||
        q->requester == NULL || q->requester[0] == '\0' ||
        strlen(q->requester) > RV_TEXT_MAX || q->requester_id_hash == 0u ||
        q->now.boot_generation == 0u ||
        !rv_cell_valid_or_zero(q->actor) || !rv_cell_valid_or_zero(q->parent) ||
        !rv_ev_src_valid(&q->authority_evidence) ||
        !rv_ev_src_valid(&q->evidence)) {
        return rv_cfg_args(st, diag);
    }
    if (q->deadline.ns != 0u || q->deadline.boot_generation != 0u) {
        if (q->deadline.boot_generation != q->now.boot_generation) {
            return rv_cfg_args(st, diag);
        }
    }
    if (q->scope == (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS) {
        if (!rv_cell_valid_or_zero(q->subject) || q->contributions == NULL ||
            q->contribution_count == 0u ||
            q->contribution_count > st->max_items) {
            return rv_cfg_args(st, diag);
        }
        n = q->contribution_count;
        for (i = 0u; i < n; ++i) {
            uint64_t cid = q->contributions[i];
            if (cid == 0u) {
                return rv_cfg_args(st, diag);
            }
            for (j = 0u; j < i; ++j) {
                if (ids[j] == cid) {
                    return rv_cfg_args(st, diag);
                }
            }
            ids[i] = cid;
        }
        qsort(ids, n, sizeof(uint64_t), rv_cmp_u64);
    } else {
        if (!rv_cell_valid(q->subject) || q->contributions != NULL ||
            q->contribution_count != 0u) {
            return rv_cfg_args(st, diag);
        }
        if (q->scope == (uint32_t)LV_REVOCATION_SCOPE_INIT_CANCEL &&
            q->execution_generation == 0u) {
            return rv_cfg_args(st, diag);
        }
        n = 0u;
    }
    rv_lock(st);
    err = rv_resolve_policy(st, q, &ind, &sw, &retry);
    if (err != LV_OK) {
        rv_unlock(st);
        return rv_cfg_args(st, diag);
    }
    rec = rv_find_by_op_locked(st, &q->op);
    if (rec != NULL) {
        if (rv_request_matches(rec, q, ind, sw, retry, ids, n) != 0) {
            rv_fill_report_locked(rec, out);
            rv_unlock(st);
            return LV_OK;
        }
        rv_unlock(st);
        return rv_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_REVOCATION_DETAIL_DUPLICATE);
    }
    if (rv_find_free_locked(st) == NULL) {
        st->ctr.capacity_rejects += 1u;
        rv_unlock(st);
        return rv_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_CAPACITY);
    }
    rv_unlock(st);

    /* Authorize outside the service lock; the hook consults the current
     * effective authorization plugin. */
    memset(&dec, 0, sizeof(dec));
    herr = st->cfg.authorize(st->cfg.authorize_ctx, q, &dec);
    if (herr != LV_OK) {
        return rv_fail(diag, herr, LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_AUTHORIZE_UNAVAILABLE);
    }
    if (dec.status != LV_OK) {
        return rv_fail(diag, dec.status,
                       dec.reason != LV_REASON_NONE ? dec.reason
                                                    : LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_AUTHORIZE_UNAVAILABLE);
    }
    if (dec.verdict == LV_TRI_PROBLEM) {
        return rv_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       LVMPS_REVOCATION_DETAIL_UNAUTHORIZED);
    }
    if (dec.verdict != LV_TRI_LEGAL) {
        return rv_fail(diag, LV_E_UNJUDGED, LV_REASON_UNDECIDABLE,
                       LVMPS_REVOCATION_DETAIL_UNAUTHORIZED);
    }

    rv_lock(st);
    rec = rv_find_by_op_locked(st, &q->op);
    if (rec != NULL) {
        if (rv_request_matches(rec, q, ind, sw, retry, ids, n) != 0) {
            rv_fill_report_locked(rec, out);
            rv_unlock(st);
            return LV_OK;
        }
        rv_unlock(st);
        return rv_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       LVMPS_REVOCATION_DETAIL_DUPLICATE);
    }
    rec = rv_find_free_locked(st);
    if (rec == NULL) {
        st->ctr.capacity_rejects += 1u;
        rv_unlock(st);
        return rv_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_CAPACITY);
    }
    memset(rec, 0, sizeof(*rec));
    rec->used = 1u;
    rec->revocation_id = st->next_revocation_id;
    st->next_revocation_id += 1u;
    if (st->next_revocation_id == 0u) {
        st->next_revocation_id = 1u;
    }
    rec->requester = rv_strdup_n(q->requester, RV_TEXT_MAX);
    if (n > 0u) {
        rec->sel_ids = (uint64_t *)malloc((size_t)n * sizeof(uint64_t));
        if (rec->sel_ids != NULL) {
            memcpy(rec->sel_ids, ids, (size_t)n * sizeof(uint64_t));
        }
    }
    err = rv_ev_copy(&rec->authority_ev, &q->authority_evidence);
    if (err == LV_OK) {
        err = rv_ev_copy(&rec->request_ev, &q->evidence);
    }
    if (rec->requester == NULL || (n > 0u && rec->sel_ids == NULL) ||
        err != LV_OK) {
        rv_free_record(rec);
        rv_unlock(st);
        return rv_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_CAPACITY);
    }
    rec->sel_count = n;
    rec->pub.struct_size = (uint32_t)sizeof(rec->pub);
    rec->pub.flags = q->flags;
    rec->pub.revocation_id = rec->revocation_id;
    rec->pub.scope = q->scope;
    rec->pub.subject = q->subject;
    rec->pub.actor = q->actor;
    rec->pub.parent = q->parent;
    rec->pub.execution_generation = q->execution_generation;
    rec->pub.op = q->op;
    rec->pub.auth_version = q->auth_version;
    rec->pub.requester = rec->requester;
    rec->pub.requester_id_hash = q->requester_id_hash;
    rec->pub.contributions = rec->sel_ids;
    rec->pub.contribution_count = n;
    rec->pub.policy = &rec->policy_pub;
    rec->pub.now = q->now;
    rec->pub.deadline = q->deadline;
    rv_ev_out(&rec->authority_ev, &rec->pub.authority_evidence);
    rv_ev_out(&rec->request_ev, &rec->pub.evidence);
    rec->policy_pub.struct_size = (uint32_t)sizeof(rec->policy_pub);
    rec->policy_pub.flags = 0u;
    rec->policy_pub.independence_mode = ind;
    rec->policy_pub.shared_write_mode = sw;
    rec->policy_pub.retry_limit = retry;
    rec->inde_mode = ind;
    rec->shared_mode = sw;
    rec->retry_limit = retry;
    rec->phase = (uint32_t)LV_REVOCATION_PHASE_REQUESTED;
    rec->verdict = (uint32_t)LV_REVOCATION_VERDICT_NONE;
    rec->complete = 0u;
    rec->started_at = q->now;
    rec->updated_at = q->now;
    rec->recorded_seq = st->next_seq;
    st->next_seq += 1u;
    if (rv_ev_present(&rec->authority_ev)) {
        err = rv_ev_copy(&rec->report_evidence,
                         &(lv_evidence){ .kind = rec->authority_ev.kind,
                                         .version = rec->authority_ev.version,
                                         .data = rec->authority_ev.buf,
                                         .len = rec->authority_ev.len });
    } else {
        err = rv_ev_copy(&rec->report_evidence,
                         &(lv_evidence){ .kind = rec->request_ev.kind,
                                         .version = rec->request_ev.version,
                                         .data = rec->request_ev.buf,
                                         .len = rec->request_ev.len });
    }
    (void)err;
    st->in_use += 1u;
    rv_fill_report_locked(rec, out);
    rv_unlock(st);
    return LV_OK;
}

/* ------------------------------------------------------ hook failure map */

static lv_err rv_hook_failed(rv_service *st, rv_record *r, lv_diag *diag,
                             const char *detail, lv_err herr, lv_reason hreason)
{
    lv_err e = herr;
    if (e == LV_OK || e == LV_E_OUT_OF_SCOPE || e == LV_E_UNJUDGED ||
        e > LV_E_INTERNAL) {
        e = LV_E_NOT_READY;
    }
    rv_lock(st);
    r->runner_busy = 0u;
    r->updated_at = r->updated_at;
    rv_unlock(st);
    return rv_fail(diag, e, hreason != LV_REASON_NONE ? hreason : LV_REASON_NOT_READY,
                   detail);
}

static void rv_refuse_all_locked(rv_record *r, uint32_t basis_id)
{
    uint32_t i;
    for (i = 0u; i < r->item_count; ++i) {
        r->items[i].category = (uint32_t)LV_REVOCATION_CAT_REFUSED;
        r->items[i].basis_id = basis_id;
    }
    r->phase = (uint32_t)LV_REVOCATION_PHASE_REFUSED;
    r->verdict = (uint32_t)LV_REVOCATION_VERDICT_REFUSED;
    r->complete = 0u;
    r->gates_done = 1u;
}

static void rv_mark_unprocessed_pending_locked(rv_record *r)
{
    uint32_t i;
    for (i = 0u; i < r->item_count; ++i) {
        if (r->items[i].category == (uint32_t)LV_REVOCATION_CAT_NONE) {
            r->items[i].category = (uint32_t)LV_REVOCATION_CAT_PENDING;
            r->items[i].basis_id = (uint32_t)RV_BASIS_PENDING;
        }
    }
}

/* ------------------------------------------------------------ isolation */

/* Call the isolate hook (outside the lock) for contribution ids[0..count-1].
 * On success: phase/verdict ISOLATED, all items REFUSED/isolated, evidence
 * stored. On failure: phase/verdict FAILED with basis isolate_unavailable.
 * Returns LV_OK when isolation succeeded, or a hook error to propagate. */
static lv_err rv_do_isolate(rv_service *st, rv_record *r, const uint64_t *ids,
                            uint32_t count, uint32_t mode, lv_mono_time now,
                            lv_diag *diag)
{
    lv_revocation_request rq;
    lv_evidence ev;
    lv_diag hd;
    lv_err herr = LV_E_NOT_READY;
    int ok = 0;
    uint32_t i;

    memset(&ev, 0, sizeof(ev));
    memset(&hd, 0, sizeof(hd));
    (void)rv_hook_request(r, &rq);
    if (st->cfg.isolate != NULL) {
        herr = st->cfg.isolate(st->cfg.isolate_ctx, &rq, mode, ids, count, &ev, &hd);
        if (herr == LV_OK && rv_ev_src_valid(&ev) && ev.len > 0u) {
            ok = 1;
        }
    }
    if (ok != 0) {
        rv_lock(st);
        st->ctr.isolates += 1u;
        r->isolation_mode = mode;
        r->phase = (uint32_t)LV_REVOCATION_PHASE_ISOLATED;
        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_ISOLATED;
        r->complete = 0u;
        r->gates_done = 1u;
        r->finished_at = now;
        r->updated_at = now;
        (void)rv_ev_copy(&r->report_evidence, &ev);
        for (i = 0u; i < r->item_count; ++i) {
            r->items[i].category = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            r->items[i].basis_id = (uint32_t)RV_BASIS_ISOLATED;
            (void)rv_ev_copy(&r->items[i].evidence, &ev);
        }
        rv_unlock(st);
        return LV_OK;
    }
    rv_lock(st);
    r->phase = (uint32_t)LV_REVOCATION_PHASE_FAILED;
    r->verdict = (uint32_t)LV_REVOCATION_VERDICT_FAILED;
    r->complete = 0u;
    r->gates_done = 1u;
    r->finished_at = now;
    r->updated_at = now;
    for (i = 0u; i < r->item_count; ++i) {
        r->items[i].category = (uint32_t)LV_REVOCATION_CAT_REFUSED;
        r->items[i].basis_id = (uint32_t)RV_BASIS_ISOLATE_UNAVAILABLE;
    }
    rv_unlock(st);
    if (herr != LV_OK) {
        if (diag != NULL) {
            rv_fail(diag, herr, hd.reason != LV_REASON_NONE ? hd.reason
                                                            : LV_REASON_NOT_READY,
                    LVMPS_REVOCATION_DETAIL_ISOLATE);
        }
        return herr;
    }
    return LV_OK;
}

/* ------------------------------------------------- independence evidence */

#define RV_INDEP_MANDATORY_FLAGS                                              \
    ((uint32_t)LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE |                     \
     (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B |                 \
     (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A |                 \
     (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B |                 \
     (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A |                 \
     (uint32_t)LV_INDEPENDENCE_FLAG_LOCAL_RESULTS_UNCHANGED)

#define RV_INDEP_REQUIRED_TESTS                                               \
    ((uint32_t)LV_INDEPENDENCE_TEST_REQUIRED |                                \
     (uint32_t)LV_INDEPENDENCE_TEST_OBSERVABLE_EQUIV |                        \
     (uint32_t)LV_INDEPENDENCE_TEST_LOCAL_RESULTS)

static int rv_sel_has(const uint64_t *sel, uint32_t n, uint64_t id)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (sel[i] == id) {
            return 1;
        }
    }
    return 0;
}

/* Validate one independence evidence record for pair (selected A, other B).
 * Returns 1 if fully valid and proven, 0 if not proven, -1 if contradictory. */
static int rv_indep_record_ok(const rv_item *sel_item,
                              const lv_independence_evidence *e)
{
    uint32_t need = RV_INDEP_MANDATORY_FLAGS;
    uint32_t allflags = ~(uint32_t)LV_INDEPENDENCE_FLAG_RESERVED_MASK;
    uint32_t i;
    (void)i;
    if (e->struct_size != (uint32_t)sizeof(*e) || e->reserved0 != 0u ||
        e->reserved1 != 0u || (e->flags & ~allflags) != 0u) {
        return 0;
    }
    if (e->status == (uint32_t)LV_INDEPENDENCE_CONFLICT) {
        return -1;
    }
    if (e->status != (uint32_t)LV_INDEPENDENCE_PROVEN) {
        return 0;
    }
    if (e->scale < (uint32_t)LV_EQUIV_CANONICAL_BYTES ||
        e->scale > (uint32_t)LV_EQUIV_OBSERVABLE) {
        return 0;
    }
    if (!rv_ev_src_valid(&e->evidence) || e->evidence.len == 0u) {
        return 0;
    }
    if (e->evidence.digest != 0u &&
        e->evidence.digest != lvmps_fnv1a64(e->evidence.data, e->evidence.len)) {
        return -1;
    }
    if (e->observer == NULL || e->observer[0] == '\0' ||
        strlen(e->observer) > RV_TEXT_MAX) {
        return 0;
    }
    if (e->observer_hash != 0u &&
        e->observer_hash != lvmps_fnv1a64(e->observer, strlen(e->observer))) {
        return -1;
    }
    /* Aliases are never independent by name. */
    if (e->alias_detected != 0u ||
        (e->flags & (uint32_t)LV_INDEPENDENCE_FLAG_ALIAS) != 0u) {
        return -1;
    }
    /* Explicit boolean fields and their mirror flags must agree. */
    if ((e->shared_write > 1u) || (e->exclusive_recovery_right > 1u) ||
        (e->alias_detected > 1u) || (e->forward_commutative > 1u) ||
        (e->inverse_a_valid_after_b > 1u) || (e->inverse_b_valid_after_a > 1u) ||
        (e->undo_a_after_b_equals_b > 1u) || (e->undo_b_after_a_equals_a > 1u) ||
        (e->local_results_unchanged > 1u)) {
        return -1;
    }
    if (((e->flags & (uint32_t)LV_INDEPENDENCE_FLAG_SHARED_WRITE) != 0u) !=
            (e->shared_write != 0u) ||
        ((e->flags & (uint32_t)LV_INDEPENDENCE_FLAG_EXCLUSIVE_RECOVERY) != 0u) !=
            (e->exclusive_recovery_right != 0u) ||
        ((e->flags & (uint32_t)LV_INDEPENDENCE_FLAG_ALIAS) != 0u) !=
            (e->alias_detected != 0u) ||
        ((e->flags & (uint32_t)LV_INDEPENDENCE_FLAG_FORWARD_COMMUTATIVE) != 0u) !=
            (e->forward_commutative != 0u) ||
        ((e->flags &
          (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_A_VALID_AFTER_B) != 0u) !=
            (e->inverse_a_valid_after_b != 0u) ||
        ((e->flags &
          (uint32_t)LV_INDEPENDENCE_FLAG_INVERSE_B_VALID_AFTER_A) != 0u) !=
            (e->inverse_b_valid_after_a != 0u) ||
        ((e->flags &
          (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_A_AFTER_B_EQUALS_B) != 0u) !=
            (e->undo_a_after_b_equals_b != 0u) ||
        ((e->flags &
          (uint32_t)LV_INDEPENDENCE_FLAG_UNDO_B_AFTER_A_EQUALS_A) != 0u) !=
            (e->undo_b_after_a_equals_a != 0u) ||
        ((e->flags &
          (uint32_t)LV_INDEPENDENCE_FLAG_LOCAL_RESULTS_UNCHANGED) != 0u) !=
            (e->local_results_unchanged != 0u)) {
        return -1;
    }
    if ((e->flags & need) != need || e->forward_commutative == 0u ||
        e->inverse_a_valid_after_b == 0u || e->inverse_b_valid_after_a == 0u ||
        e->undo_a_after_b_equals_b == 0u || e->undo_b_after_a_equals_a == 0u ||
        e->local_results_unchanged == 0u) {
        return 0;
    }
    if (e->shared_write != 0u && e->exclusive_recovery_right == 0u) {
        return -1;
    }
    if ((e->tests_run & ~allflags) != 0u ||
        (e->tests_run & RV_INDEP_REQUIRED_TESTS) != RV_INDEP_REQUIRED_TESTS) {
        return 0;
    }
    if (e->a.contribution_id == 0u || e->b.contribution_id == 0u ||
        e->a.contribution_id == e->b.contribution_id) {
        return 0;
    }
    if (e->a.effect_domain_id == 0u || e->a.execution_generation == 0u ||
        e->b.effect_domain_id == 0u || e->b.execution_generation == 0u) {
        return 0;
    }
    /* The selected side ref must match the frozen item identity. */
    if (e->a.contribution_id == sel_item->contribution_id) {
        if (e->a.effect_domain_id != sel_item->effect_domain_id ||
            e->a.execution_generation != sel_item->execution_generation) {
            return 0;
        }
    } else if (e->b.contribution_id == sel_item->contribution_id) {
        if (e->b.effect_domain_id != sel_item->effect_domain_id ||
            e->b.execution_generation != sel_item->execution_generation) {
            return 0;
        }
    } else {
        return 0;
    }
    return 1;
}

/* Evaluate independence evidence for a CONTRIBUTIONS revocation. Returns an
 * lv_effect_independence_status value (PROVEN / NOT_PROVEN / CONFLICT). */
static uint32_t rv_check_independence(rv_service *st, rv_record *r)
{
    lv_independence_evidence *evs;
    lv_revocation_request rq;
    lv_diag hd;
    lv_err herr;
    uint32_t cap = st->max_independence_pairs;
    uint32_t count = 0u;
    uint32_t remaining = 0u;
    uint32_t required = 0u;
    uint32_t covered = 0u;
    uint32_t i;
    uint64_t req64;
    int bad = 0;
    int conflict = 0;
    uint64_t sel_ids[LVMPS_REVOCATION_MAX_ITEMS];
    uint32_t sel_n = r->sel_count;
    uint64_t pairs_a[LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS];
    uint64_t pairs_b[LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS];
    uint64_t pair_bd[LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS];
    uint64_t pair_bg[LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS];
    uint64_t others[LVMPS_REVOCATION_MAX_INDEPENDENCE_PAIRS];
    uint32_t pair_n = 0u;
    uint32_t other_n = 0u;

    if (sel_n == 0u || sel_n > LVMPS_REVOCATION_MAX_ITEMS) {
        return (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
    }
    memcpy(sel_ids, r->sel_ids, (size_t)sel_n * sizeof(uint64_t));
    evs = (lv_independence_evidence *)calloc(cap, sizeof(*evs));
    if (evs == NULL) {
        return (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
    }
    rv_lock(st);
    st->ctr.independence_checks += 1u;
    rv_unlock(st);
    memset(&hd, 0, sizeof(hd));
    (void)rv_hook_request(r, &rq);
    herr = st->cfg.collect_independence(st->cfg.independence_ctx, &rq, sel_ids,
                                        sel_n, evs, cap, &count, &remaining,
                                        &required, &covered, &hd);
    if (herr != LV_OK) {
        free(evs);
        return (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
    }
    if (count > cap || covered > cap) {
        free(evs);
        return (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
    }
    req64 = (uint64_t)sel_n * (uint64_t)remaining;
    if (req64 > (uint64_t)cap || req64 > UINT32_MAX) {
        free(evs);
        return (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
    }
    if (remaining == 0u) {
        free(evs);
        return (uint32_t)LV_INDEPENDENCE_PROVEN;
    }
    if ((uint64_t)required != req64 || covered != required || count != covered) {
        free(evs);
        return (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
    }
    for (i = 0u; i < count; ++i) {
        const lv_independence_evidence *e = &evs[i];
        int a_sel = rv_sel_has(sel_ids, sel_n, e->a.contribution_id);
        int b_sel = rv_sel_has(sel_ids, sel_n, e->b.contribution_id);
        uint64_t sel_id;
        uint64_t other_id;
        uint64_t other_dom;
        uint64_t other_gen;
        int idx;
        int rc;
        uint32_t j;
        int dup = 0;

        if (a_sel == b_sel) {
            bad = 1;
            continue;
        }
        sel_id = a_sel != 0 ? e->a.contribution_id : e->b.contribution_id;
        other_id = a_sel != 0 ? e->b.contribution_id : e->a.contribution_id;
        other_dom = a_sel != 0 ? e->b.effect_domain_id : e->a.effect_domain_id;
        other_gen = a_sel != 0 ? e->b.execution_generation
                               : e->a.execution_generation;
        idx = rv_find_item_index(r, sel_id);
        if (idx < 0) {
            bad = 1;
            continue;
        }
        rc = rv_indep_record_ok(&r->items[idx], e);
        if (rc < 0) {
            conflict = 1;
            continue;
        }
        if (rc == 0) {
            bad = 1;
            continue;
        }
        for (j = 0u; j < pair_n; ++j) {
            if (pairs_a[j] == sel_id && pairs_b[j] == other_id &&
                pair_bd[j] == other_dom && pair_bg[j] == other_gen) {
                dup = 1;
                break;
            }
        }
        if (dup != 0) {
            bad = 1;
            continue;
        }
        if (pair_n >= cap) {
            bad = 1;
            continue;
        }
        pairs_a[pair_n] = sel_id;
        pairs_b[pair_n] = other_id;
        pair_bd[pair_n] = other_dom;
        pair_bg[pair_n] = other_gen;
        pair_n += 1u;
        {
            int known = 0;
            for (j = 0u; j < other_n; ++j) {
                if (others[j] == other_id) {
                    known = 1;
                    break;
                }
            }
            if (known == 0 && other_n < cap) {
                others[other_n++] = other_id;
            }
        }
    }
    free(evs);
    if (conflict != 0) {
        return (uint32_t)LV_INDEPENDENCE_CONFLICT;
    }
    if (bad != 0 || pair_n != required || other_n != remaining) {
        return (uint32_t)LV_INDEPENDENCE_NOT_PROVEN;
    }
    return (uint32_t)LV_INDEPENDENCE_PROVEN;
}

/* ------------------------------------------------ effect dispose call */

static void rv_item_finalize_locked(rv_item *it, uint32_t cat, uint32_t basis_id,
                                    const lv_evidence *ev)
{
    it->category = cat;
    it->basis_id = basis_id;
    if (ev != NULL && rv_ev_src_valid(ev)) {
        (void)rv_ev_copy(&it->evidence, ev);
    }
}

/* Map an effect dispose result into the report item. Returns 1 when the item
 * must be rerouted to the compensation adapter (EXTERNAL_FORWARD/entry
 * unavailable, adapter configured), 0 otherwise.
 * The fresh contribution record is optional (rec2_ok). */
static int rv_map_dispose_result(rv_service *st, rv_record *r, rv_item *it,
                                 const lv_effect_dispose_result *out,
                                 int out_ok, lv_err call_err,
                                 const lv_contribution_record *rec2,
                                 int rec2_ok)
{
    uint32_t flags = out_ok != 0 ? out->flags : 0u;
    uint32_t outcome = out_ok != 0 ? out->outcome : 0u;
    uint32_t state_now = rec2_ok != 0 ? rec2->state : it->state;
    int has_ev = out_ok != 0 && rv_ev_src_valid(&out->evidence) &&
                 out->evidence.len > 0u;
    uint32_t cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
    uint32_t basis = (uint32_t)RV_BASIS_PENDING;
    lv_err st_err = call_err;
    lv_reason st_reason = LV_REASON_NONE;
    const lv_evidence *evp = has_ev != 0 ? &out->evidence : NULL;

    if (out_ok != 0) {
        st_err = out->diag.status;
        st_reason = out->diag.reason;
    }
    if (out_ok == 0) {
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_PENDING,
                                (uint32_t)RV_BASIS_PENDING, NULL);
        it->state = state_now;
        it->status = call_err;
        rv_unlock(st);
        return 0;
    }
    it->state = state_now;
    /* EXTERNAL_FORWARD / ENTRY_UNAVAILABLE on a non-verified result routes to
     * the compensation adapter when one is configured. */
    if (!((outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE ||
           outcome == (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED) &&
          (flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED) != 0u) &&
        (flags & ((uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_EXTERNAL_FORWARD |
                  (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ENTRY_UNAVAILABLE)) != 0u) {
        if (st->cfg.compensate != NULL) {
            rv_lock(st);
            it->route = (uint32_t)RV_ROUTE_ADAPTER;
            it->flags |= (uint32_t)LV_REVOCATION_ITEM_FLAG_COMPENSATION_ROUTE;
            it->comp_flag = 1u;
            it->category = (uint32_t)LV_REVOCATION_CAT_NONE;
            it->basis_id = (uint32_t)RV_BASIS_NONE;
            rv_ev_clear(&it->evidence);
            rv_unlock(st);
            return 1;
        }
        if ((flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_ENTRY_UNAVAILABLE) != 0u) {
            cat = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            basis = (uint32_t)RV_BASIS_COMPENSATION_UNAVAILABLE;
        } else {
            cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
            basis = (uint32_t)RV_BASIS_COMPENSATION_PENDING;
        }
        goto store;
    }
    if (outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE ||
        outcome == (uint32_t)LV_EFFECT_DISPOSE_COMPENSATED) {
        uint32_t want = outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE
                            ? (uint32_t)LV_CONTRIBUTION_UNDONE
                            : (uint32_t)LV_CONTRIBUTION_COMPENSATED;
        int verified = (flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_VERIFIED) != 0u &&
                       has_ev != 0 && rec2_ok != 0 && rec2->state == want;
        if (verified != 0) {
            cat = outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE
                      ? (uint32_t)LV_REVOCATION_CAT_UNDONE
                      : (uint32_t)LV_REVOCATION_CAT_COMPENSATED;
            basis = outcome == (uint32_t)LV_EFFECT_DISPOSE_UNDONE
                        ? (uint32_t)RV_BASIS_UNDONE
                        : (uint32_t)RV_BASIS_COMPENSATED;
        } else if (rec2_ok == 0) {
            cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
            basis = (uint32_t)RV_BASIS_PENDING;
        } else {
            cat = (uint32_t)LV_REVOCATION_CAT_RESIDUAL;
            basis = (uint32_t)RV_BASIS_RESIDUAL;
        }
    } else if (outcome == (uint32_t)LV_EFFECT_DISPOSE_ALREADY_DONE) {
        if (has_ev != 0) {
            cat = (uint32_t)LV_REVOCATION_CAT_SKIPPED;
            basis = (uint32_t)RV_BASIS_ALREADY_DONE;
        } else {
            cat = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            basis = (uint32_t)RV_BASIS_SKIP_UNVERIFIED;
        }
    } else if (outcome == (uint32_t)LV_EFFECT_DISPOSE_SKIPPED) {
        if (has_ev != 0) {
            cat = (uint32_t)LV_REVOCATION_CAT_SKIPPED;
            basis = (uint32_t)(it->handover_ref != 0u ? RV_BASIS_TAKEOVER
                                                      : RV_BASIS_ALREADY_SETTLED);
        } else {
            cat = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            basis = (uint32_t)RV_BASIS_SKIP_UNVERIFIED;
        }
    } else if (outcome == (uint32_t)LV_EFFECT_DISPOSE_REFUSED) {
        cat = (uint32_t)LV_REVOCATION_CAT_REFUSED;
        basis = (flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_SHARED_WRITE_BLOCKED) != 0u
                    ? (uint32_t)RV_BASIS_SHARED_WRITE
                    : (uint32_t)RV_BASIS_REFUSED_EFFECT;
        if (basis == (uint32_t)RV_BASIS_SHARED_WRITE) {
            rv_lock(st);
            st->ctr.shared_write_refusals += 1u;
            rv_unlock(st);
        }
    } else if (outcome == (uint32_t)LV_EFFECT_DISPOSE_PARTIAL) {
        cat = (uint32_t)LV_REVOCATION_CAT_RESIDUAL;
        basis = (uint32_t)RV_BASIS_RESIDUAL;
    } else if (outcome == (uint32_t)LV_EFFECT_DISPOSE_FAILED) {
        if (out->residual != 0u ||
            (flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_RESIDUAL) != 0u) {
            cat = (uint32_t)LV_REVOCATION_CAT_RESIDUAL;
            basis = (uint32_t)RV_BASIS_RESIDUAL;
        } else if ((flags & ((uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_UNKNOWN |
                             (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_PENDING_RETAINED)) == 0u) {
            cat = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            basis = (uint32_t)RV_BASIS_REFUSED_EFFECT;
        } else {
            cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
            basis = (uint32_t)RV_BASIS_PENDING;
        }
    } else if (out->residual != 0u ||
               (flags & (uint32_t)LV_EFFECT_DISPOSE_RESULT_FLAG_RESIDUAL) != 0u) {
        /* The effect service maps a failed callback with residual risk to
         * UNKNOWN + RESIDUAL; residual is a known residual, not mere pending. */
        cat = (uint32_t)LV_REVOCATION_CAT_RESIDUAL;
        basis = (uint32_t)RV_BASIS_RESIDUAL;
    } else {
        /* UNKNOWN / DEFERRED / NONE / anything else is never completion. */
        cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
        basis = (uint32_t)RV_BASIS_PENDING;
    }

store:
    rv_lock(st);
    rv_item_finalize_locked(it, cat, basis, evp);
    it->status = st_err;
    it->reason = st_reason;
    if (out->record_generation != 0u) {
        it->record_generation = out->record_generation;
    }
    if (it->comp_flag != 0u) {
        if (cat == (uint32_t)LV_REVOCATION_CAT_COMPENSATED) {
            it->comp_state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
            it->comp_outcome = (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED;
        } else if (cat == (uint32_t)LV_REVOCATION_CAT_PENDING) {
            it->comp_state = (uint32_t)LV_COMPENSATION_STATE_PENDING;
            it->comp_outcome = (uint32_t)LV_COMPENSATION_OUTCOME_PENDING;
        } else if (cat == (uint32_t)LV_REVOCATION_CAT_REFUSED) {
            it->comp_state = (uint32_t)LV_COMPENSATION_STATE_APPLIED;
            it->comp_outcome = (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED;
        } else if (cat == (uint32_t)LV_REVOCATION_CAT_RESIDUAL) {
            it->comp_state = (uint32_t)LV_COMPENSATION_STATE_PARTIAL;
            it->comp_outcome = (uint32_t)LV_COMPENSATION_OUTCOME_FAILED;
        }
        it->comp_observed_version = out->record_generation;
        if (has_ev != 0) {
            (void)rv_ev_copy(&it->comp_evidence, &out->evidence);
        }
    }
    rv_unlock(st);
    return 0;
}

static int rv_item_is_settled_cat(uint32_t cat)
{
    return cat == (uint32_t)LV_REVOCATION_CAT_UNDONE ||
           cat == (uint32_t)LV_REVOCATION_CAT_COMPENSATED ||
           cat == (uint32_t)LV_REVOCATION_CAT_SKIPPED;
}

/* Call effects->dispose for item idx. Returns 1 if rerouted to adapter. */
static int rv_call_dispose(rv_service *st, rv_record *r, uint32_t idx,
                           lv_mono_time now)
{
    lv_effect_dispose_request q;
    lv_effect_dispose_result out;
    lv_diag hd;
    lv_err err;
    lv_contribution_record rec2;
    int rec2_ok = 0;
    int out_ok;
    int reroute;
    rv_item *it = &r->items[idx];

    memset(&q, 0, sizeof(q));
    q.struct_size = (uint32_t)sizeof(q);
    q.contribution_id = it->contribution_id;
    q.disposal_record_id = it->disposal_record_id;
    q.op = it->op;
    q.expected_record_generation = 0u;
    q.requester_id_hash = r->pub.requester_id_hash;
    q.requester = r->pub.actor;
    rv_ev_out(&r->request_ev, &q.evidence);
    q.now = now;
    q.deadline = r->pub.deadline;
    q.required_durability = 0u;
    memset(&out, 0, sizeof(out));
    memset(&hd, 0, sizeof(hd));
    rv_lock(st);
    st->ctr.dispose_calls += 1u;
    r->ever_executed = 1u;
    it->attempts += 1u;
    rv_unlock(st);

    err = st->cfg.effects->dispose(st->cfg.effects_handle, &q, &out, &hd);
    out_ok = out.struct_size == (uint32_t)sizeof(out) &&
             out.contribution_id == it->contribution_id;
    memset(&rec2, 0, sizeof(rec2));
    if (st->cfg.effects->get_contribution(st->cfg.effects_handle,
                                          it->contribution_id, &rec2,
                                          &hd) == LV_OK) {
        rec2_ok = 1;
    }
    rv_lock(st);
    if (out_ok != 0 && out.attempts > 1u) {
        it->attempts += out.attempts - 1u;
    }
    it->status = out_ok != 0 ? out.diag.status : err;
    it->reason = out_ok != 0 ? out.diag.reason : hd.reason;
    rv_unlock(st);

    reroute = rv_map_dispose_result(st, r, it, &out, out_ok, err,
                                    rec2_ok != 0 ? &rec2 : NULL, rec2_ok);
    return reroute;
}

/* ------------------------------------------- compensation adapter route */

/* Build the governed lv_compensation_request from the item/record fields. */
static void rv_build_comp_request(const rv_record *r, const rv_item *it,
                                  lv_compensation_request *req, lv_mono_time now)
{
    lv_evidence rev;
    memset(req, 0, sizeof(*req));
    req->struct_size = (uint32_t)sizeof(*req);
    req->contribution_ref = it->contribution_id;
    req->effect_domain_ref = it->effect_domain_id;
    req->owner = it->domain;
    req->op = it->op;
    req->actor = r->pub.actor;
    req->auth_version = r->pub.auth_version;
    req->domain_owner = it->resource_owner;
    req->target.ptr = (const uint8_t *)it->target_ref;
    req->target.len = it->target_ref != NULL ? strlen(it->target_ref) : 0u;
    req->target_codec = LVMPS_REVOCATION_COMP_TARGET_REF_CODEC;
    req->external_ref.ptr = NULL;
    req->external_ref.len = 0u;
    req->external_ref_codec = 0u;
    req->expected_version = it->expected_version;
    if (it->dedup_key != NULL && it->dedup_key[0] != '\0') {
        req->idempotency_key.ptr = (const uint8_t *)it->dedup_key;
        req->idempotency_key.len = strlen(it->dedup_key);
        req->idempotency_codec = LVMPS_REVOCATION_COMP_IDEMPOTENCY_CODEC;
    }
    rv_ev_out(&it->record_evidence, &rev);
    req->evidence = rev;
    req->budget_steps = 256u;
    req->now = now;
    req->reserved4 = 0u;
    req->reserved5 = 0u;
}

static void rv_comp_store_common(rv_service *st, rv_item *it,
                                 const lv_compensation_result *cres,
                                 int have_res)
{
    if (have_res != 0) {
        it->comp_state = cres->state;
        it->comp_outcome = cres->outcome;
        it->comp_observed_version = cres->observed_version;
        if (rv_ev_src_valid(&cres->evidence)) {
            (void)rv_ev_copy(&it->comp_evidence, &cres->evidence);
        }
    }
    (void)st;
}

/* One compensation attempt through the configured adapter route. Returns a
 * hook error to propagate (non-OK from the hook), or LV_OK. */
static lv_err rv_comp_attempt(rv_service *st, rv_record *r, uint32_t idx,
                              lv_mono_time now, lv_diag *diag)
{
    lv_compensation_request creq;
    lv_compensation_result cres;
    lv_diag hd;
    lv_err herr;
    rv_item *it = &r->items[idx];
    int have_res;
    int has_ev;
    uint32_t cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
    uint32_t basis = (uint32_t)RV_BASIS_COMPENSATION_PENDING;
    lv_err st_err = LV_OK;
    lv_reason st_reason = LV_REASON_NONE;

    memset(&cres, 0, sizeof(cres));
    memset(&hd, 0, sizeof(hd));
    rv_build_comp_request(r, it, &creq, now);
    rv_lock(st);
    st->ctr.compensation_calls += 1u;
    r->ever_executed = 1u;
    it->attempts += 1u;
    it->comp_attempted = 1u;
    it->comp_flag = 1u;
    it->route = (uint32_t)RV_ROUTE_ADAPTER;
    it->flags |= (uint32_t)LV_REVOCATION_ITEM_FLAG_COMPENSATION_ROUTE;
    rv_unlock(st);

    herr = st->cfg.compensate(st->cfg.compensate_ctx, &creq, &cres, &hd);
    have_res = cres.struct_size == (uint32_t)sizeof(cres) &&
               cres.outcome <= (uint32_t)LV_COMPENSATION_OUTCOME_FAILED &&
               cres.state <= (uint32_t)LV_COMPENSATION_STATE_PENDING;
    if (herr != LV_OK && have_res == 0) {
        /* No interpretable adapter result: hook failure (propagated). */
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_RESIDUAL,
                                (uint32_t)RV_BASIS_COMPENSATION_REFUSED, NULL);
        it->status = herr;
        it->reason = hd.reason;
        rv_unlock(st);
        return rv_fail(diag, herr,
                       hd.reason != LV_REASON_NONE ? hd.reason : LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_COMPENSATION);
    }
    if (have_res == 0) {
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_RESIDUAL,
                                (uint32_t)RV_BASIS_COMPENSATION_REFUSED, NULL);
        rv_unlock(st);
        return rv_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       LVMPS_REVOCATION_DETAIL_COMPENSATION);
    }
    has_ev = rv_ev_src_valid(&cres.evidence) && cres.evidence.len > 0u;
    st_err = herr != LV_OK ? herr : cres.status;
    st_reason = hd.reason != LV_REASON_NONE ? hd.reason : cres.reason;
    if (herr == LV_OK && cres.status == LV_OK) {
        if (cres.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_COMPENSATED ||
            cres.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED) {
            if (has_ev != 0) {
                cat = (uint32_t)LV_REVOCATION_CAT_COMPENSATED;
                basis = (uint32_t)RV_BASIS_COMPENSATED;
            } else {
                cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
                basis = (uint32_t)RV_BASIS_COMPENSATION_PENDING;
            }
        } else if (cres.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED) {
            cat = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            basis = (uint32_t)RV_BASIS_COMPENSATION_REFUSED;
        } else if (cres.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_FAILED) {
            cat = (uint32_t)LV_REVOCATION_CAT_RESIDUAL;
            basis = (uint32_t)RV_BASIS_RESIDUAL;
        } else {
            cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
            basis = (uint32_t)RV_BASIS_COMPENSATION_PENDING;
        }
    } else {
        /* A non-OK adapter status never implies compensated or not applied. */
        if (cres.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_REFUSED) {
            cat = (uint32_t)LV_REVOCATION_CAT_REFUSED;
            basis = (uint32_t)RV_BASIS_COMPENSATION_REFUSED;
        } else if (cres.outcome == (uint32_t)LV_COMPENSATION_OUTCOME_FAILED) {
            cat = (uint32_t)LV_REVOCATION_CAT_RESIDUAL;
            basis = (uint32_t)RV_BASIS_RESIDUAL;
        } else {
            cat = (uint32_t)LV_REVOCATION_CAT_PENDING;
            basis = (uint32_t)RV_BASIS_COMPENSATION_PENDING;
        }
    }
    rv_lock(st);
    rv_item_finalize_locked(it, cat, basis, has_ev != 0 ? &cres.evidence : NULL);
    it->status = st_err;
    it->reason = st_reason;
    if (cat == (uint32_t)LV_REVOCATION_CAT_COMPENSATED) {
        it->state = (uint32_t)LV_CONTRIBUTION_COMPENSATED;
    }
    rv_comp_store_common(st, it, &cres, 1);
    rv_unlock(st);
    return LV_OK;
}

/* Bounded pending query/retry for an adapter-routed item. */
static void rv_comp_pending_retry(rv_service *st, rv_record *r, uint32_t idx,
                                  lv_mono_time now)
{
    lv_compensation_request creq;
    lv_compensation_query_result qres;
    lv_diag hd;
    lv_err herr;
    rv_item *it = &r->items[idx];
    uint32_t can_go;
    int have;
    int has_ev;

    rv_lock(st);
    if (r->retry_attempts >= r->retry_limit || st->cfg.query_compensation == NULL) {
        rv_unlock(st);
        return;
    }
    r->retry_attempts += 1u;
    st->ctr.retries += 1u;
    st->ctr.query_calls += 1u;
    rv_unlock(st);

    memset(&qres, 0, sizeof(qres));
    memset(&hd, 0, sizeof(hd));
    rv_build_comp_request(r, it, &creq, now);
    herr = st->cfg.query_compensation(st->cfg.query_compensation_ctx, &creq,
                                      &qres, &hd);
    if (herr != LV_OK) {
        rv_lock(st);
        it->status = herr;
        it->reason = hd.reason;
        rv_unlock(st);
        return;
    }
    have = qres.struct_size == (uint32_t)sizeof(qres) &&
           qres.state <= (uint32_t)LV_COMPENSATION_STATE_PENDING;
    has_ev = have != 0 && qres.status == LV_OK &&
             rv_ev_src_valid(&qres.evidence) && qres.evidence.len > 0u;
    if (have == 0 || qres.status != LV_OK) {
        return;
    }
    if (has_ev != 0) {
        rv_lock(st);
        (void)rv_ev_copy(&it->comp_evidence, &qres.evidence);
        it->comp_state = qres.state;
        it->comp_observed_version = qres.observed_version;
        rv_unlock(st);
    }
    if (qres.state == (uint32_t)LV_COMPENSATION_STATE_COMPENSATED) {
        if (has_ev == 0) {
            return;
        }
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_COMPENSATED,
                                (uint32_t)RV_BASIS_COMPENSATED, &qres.evidence);
        it->state = (uint32_t)LV_CONTRIBUTION_COMPENSATED;
        it->comp_state = (uint32_t)LV_COMPENSATION_STATE_COMPENSATED;
        it->comp_outcome = (uint32_t)LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED;
        it->comp_observed_version = qres.observed_version;
        it->status = LV_OK;
        it->reason = LV_REASON_NONE;
        rv_unlock(st);
        return;
    }
    if (qres.state == (uint32_t)LV_COMPENSATION_STATE_NOT_APPLIED ||
        qres.state == (uint32_t)LV_COMPENSATION_STATE_APPLIED) {
        (void)rv_comp_attempt(st, r, idx, now, &hd);
    }
    can_go = 0u;
    (void)can_go;
}

/* ------------------------------------------------------- per-item run */

/* Verify an already settled item did not reappear APPLIED (residual conflict). */
static void rv_verify_settled_item(rv_service *st, rv_record *r, uint32_t idx)
{
    lv_contribution_record rec;
    lv_diag d;
    lv_err err;
    rv_item *it = &r->items[idx];
    int bad = 0;

    if (it->basis_id == (uint32_t)RV_BASIS_TAKEOVER) {
        /* Transferred responsibility: the new owner may legitimately still
         * have the contribution in APPLIED state; never re-dispose it. */
        return;
    }
    memset(&rec, 0, sizeof(rec));
    memset(&d, 0, sizeof(d));
    err = st->cfg.effects->get_contribution(st->cfg.effects_handle,
                                            it->contribution_id, &rec, &d);
    if (err != LV_OK) {
        return;
    }
    if (rec.state == (uint32_t)LV_CONTRIBUTION_APPLIED ||
        rec.state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
        rec.state == (uint32_t)LV_CONTRIBUTION_PENDING ||
        rec.state == (uint32_t)LV_CONTRIBUTION_ISOLATED) {
        bad = 1;
    }
    rv_lock(st);
    it->state = rec.state;
    it->record_generation = rec.record_generation;
    if (bad != 0) {
        char text[96];
        int n = snprintf(text, sizeof(text), "state=%u;gen=%llu;handover=%llu",
                         (unsigned)rec.state,
                         (unsigned long long)rec.record_generation,
                         (unsigned long long)rec.handover_ref);
        if (n > 0) {
            (void)rv_ev_bytes(&it->evidence, (uint32_t)LV_EVIDENCE_DISPOSAL,
                              text, (size_t)n < sizeof(text) ? (size_t)n
                                                             : sizeof(text) - 1u);
        }
        it->category = (uint32_t)LV_REVOCATION_CAT_RESIDUAL;
        it->basis_id = (uint32_t)RV_BASIS_RESIDUAL;
        it->status = LV_E_TYPE_MISMATCH;
        it->reason = LV_REASON_VERSION_MISMATCH;
    }
    rv_unlock(st);
}

static void rv_skip_with_record_evidence(rv_service *st, rv_item *it,
                                         uint32_t basis_id,
                                         const lv_contribution_record *rec)
{
    char text[96];
    int n = snprintf(text, sizeof(text), "state=%u;gen=%llu;handover=%llu",
                     (unsigned)rec->state,
                     (unsigned long long)rec->record_generation,
                     (unsigned long long)rec->handover_ref);
    rv_lock(st);
    if (n > 0) {
        (void)rv_ev_bytes(&it->evidence, (uint32_t)LV_EVIDENCE_DISPOSAL, text,
                          (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1u);
    }
    it->category = (uint32_t)LV_REVOCATION_CAT_SKIPPED;
    it->basis_id = basis_id;
    it->state = rec->state;
    it->record_generation = rec->record_generation;
    it->status = LV_OK;
    it->reason = LV_REASON_NONE;
    rv_unlock(st);
}

/* Process one frozen item. Returns LV_OK or a hook error to propagate. */
static lv_err rv_process_item(rv_service *st, rv_record *r, uint32_t idx,
                              lv_mono_time now, lv_diag *diag)
{
    rv_item *it = &r->items[idx];
    lv_contribution_record rec;
    lv_disposal_template tmpl;
    lv_diag hd;
    lv_err gerr;
    int has_tmpl = 0;
    uint32_t cat;
    lv_err ret = LV_OK;

    rv_lock(st);
    cat = it->category;
    rv_unlock(st);
    if (rv_item_is_settled_cat(cat) != 0) {
        rv_verify_settled_item(st, r, idx);
        return LV_OK;
    }
    if (cat == (uint32_t)LV_REVOCATION_CAT_REFUSED ||
        cat == (uint32_t)LV_REVOCATION_CAT_RESIDUAL) {
        return LV_OK;
    }

    rv_lock(st);
    {
        int dep = rv_dep_pause_state(r, idx);
        if (dep == 2) {
            rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_REFUSED,
                                    (uint32_t)RV_BASIS_DEPENDENCY_NOT_RESTORED, NULL);
            rv_unlock(st);
            return LV_OK;
        }
        if (dep == 1) {
            rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_PENDING,
                                    (uint32_t)RV_BASIS_DEPENDENCY_PENDING, NULL);
            rv_unlock(st);
            return LV_OK;
        }
    }
    rv_unlock(st);

    memset(&rec, 0, sizeof(rec));
    memset(&hd, 0, sizeof(hd));
    gerr = st->cfg.effects->get_contribution(st->cfg.effects_handle,
                                             it->contribution_id, &rec, &hd);
    if (gerr != LV_OK) {
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_PENDING,
                                (uint32_t)RV_BASIS_PENDING, NULL);
        it->status = gerr;
        it->reason = hd.reason;
        rv_unlock(st);
        return LV_OK;
    }
    /* Re-classify from the fresh record (the template fetch is another effect
     * call, so it happens before taking the lock). */
    memset(&tmpl, 0, sizeof(tmpl));
    if (st->cfg.effects->get_template != NULL &&
        st->cfg.effects->get_template(st->cfg.effects_handle,
                                      rec.disposal.template_id,
                                      rec.disposal.template_version, &tmpl,
                                      &hd) == LV_OK) {
        has_tmpl = 1;
    }
    rv_lock(st);
    rv_apply_record_meta(it, &rec, has_tmpl, has_tmpl != 0 ? &tmpl : NULL);
    if (rv_ev_src_valid(&rec.evidence)) {
        (void)rv_ev_copy(&it->record_evidence, &rec.evidence);
    }
    cat = it->category;
    rv_unlock(st);

    /* A previously attempted adapter compensation stays on the adapter route:
     * re-query before any retry (never blindly re-apply). */
    if (it->route == (uint32_t)RV_ROUTE_ADAPTER && it->comp_attempted != 0u &&
        cat == (uint32_t)LV_REVOCATION_CAT_PENDING) {
        rv_comp_pending_retry(st, r, idx, now);
        return LV_OK;
    }

    if (it->transferred != 0u) {
        rv_skip_with_record_evidence(st, it, (uint32_t)RV_BASIS_TAKEOVER, &rec);
        return LV_OK;
    }
    if (it->state == (uint32_t)LV_CONTRIBUTION_UNDONE ||
        it->state == (uint32_t)LV_CONTRIBUTION_COMPENSATED ||
        it->state == (uint32_t)LV_CONTRIBUTION_CANCELLED) {
        rv_skip_with_record_evidence(st, it, (uint32_t)RV_BASIS_ALREADY_SETTLED, &rec);
        return LV_OK;
    }
    if (it->state == (uint32_t)LV_CONTRIBUTION_REGISTERED) {
        rv_skip_with_record_evidence(st, it, (uint32_t)RV_BASIS_UNPUBLISHED, &rec);
        return LV_OK;
    }
    if (it->state == (uint32_t)LV_CONTRIBUTION_ISOLATED) {
        lv_evidence ev;
        memset(&ev, 0, sizeof(ev));
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_REFUSED,
                                (uint32_t)RV_BASIS_REFUSED_EFFECT, NULL);
        it->status = LV_E_NOT_READY;
        rv_unlock(st);
        return LV_OK;
    }
    if (it->state == (uint32_t)LV_CONTRIBUTION_UNKNOWN ||
        it->state == (uint32_t)LV_CONTRIBUTION_PENDING) {
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_PENDING,
                                (uint32_t)RV_BASIS_PENDING, NULL);
        rv_unlock(st);
        return LV_OK;
    }
    if (it->state != (uint32_t)LV_CONTRIBUTION_APPLIED) {
        rv_lock(st);
        rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_PENDING,
                                (uint32_t)RV_BASIS_PENDING, NULL);
        rv_unlock(st);
        return LV_OK;
    }

    /* Shared-write / alias without exclusive recovery right. */
    if ((it->shared_write != 0u || it->aliased != 0u) &&
        it->exclusive_recovery == 0u) {
        uint64_t one = it->contribution_id;
        if (r->shared_mode == (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE) {
            rv_lock(st);
            rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_REFUSED,
                                    (uint32_t)RV_BASIS_SHARED_WRITE, NULL);
            st->ctr.shared_write_refusals += 1u;
            rv_unlock(st);
            return LV_OK;
        }
        {
            uint32_t mode = r->shared_mode ==
                                    (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD
                                ? (uint32_t)LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD
                                : (uint32_t)LV_REVOCATION_ISOLATE_COMBINATION;
            ret = rv_do_isolate(st, r, &one, 1u, mode, now, diag);
            return ret;
        }
    }

    /* Cross-domain / external: never an in-bound inverse; compensation only. */
    if (it->foreign != 0u || (it->flags & (uint32_t)LV_REVOCATION_ITEM_FLAG_EXTERNAL) != 0u) {
        if (st->cfg.compensate == NULL) {
            rv_lock(st);
            rv_item_finalize_locked(it, (uint32_t)LV_REVOCATION_CAT_REFUSED,
                                    (uint32_t)RV_BASIS_COMPENSATION_UNAVAILABLE, NULL);
            rv_unlock(st);
            return LV_OK;
        }
        rv_lock(st);
        it->route = (uint32_t)RV_ROUTE_ADAPTER;
        it->flags |= (uint32_t)LV_REVOCATION_ITEM_FLAG_COMPENSATION_ROUTE;
        it->comp_flag = 1u;
        rv_unlock(st);
        return rv_comp_attempt(st, r, idx, now, diag);
    }

    /* Same-domain: M6a dispose handles the in-bound inverse or the forward
     * compensation of an out-of-bound contribution. */
    rv_lock(st);
    it->route = (uint32_t)RV_ROUTE_EFFECT_DISPOSE;
    rv_unlock(st);
    {
        int reroute = rv_call_dispose(st, r, idx, now);
        if (reroute != 0) {
            return rv_comp_attempt(st, r, idx, now, diag);
        }
    }
    return ret;
}

static lv_err rv_process_items(rv_service *st, rv_record *r, lv_mono_time now,
                               lv_diag *diag)
{
    uint32_t k;
    uint32_t n;
    lv_err err = LV_OK;
    rv_lock(st);
    n = r->item_count;
    rv_unlock(st);
    for (k = 0u; k < n; ++k) {
        uint32_t idx;
        rv_lock(st);
        if (r->order == NULL || r->order_valid == 0u) {
            rv_unlock(st);
            break;
        }
        idx = r->order[k];
        rv_unlock(st);
        err = rv_process_item(st, r, idx, now, diag);
        if (err != LV_OK) {
            break;
        }
        rv_lock(st);
        if (r->phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED ||
            r->phase == (uint32_t)LV_REVOCATION_PHASE_FAILED) {
            rv_unlock(st);
            break;
        }
        rv_unlock(st);
    }
    return err;
}

static void rv_finish_run_locked(rv_record *r, lv_mono_time now)
{
    uint32_t i;
    uint32_t undone = 0u;
    uint32_t skipped = 0u;
    uint32_t refused = 0u;
    uint32_t residual = 0u;
    uint32_t comp = 0u;
    uint32_t pending = 0u;
    uint32_t none = 0u;
    uint32_t unverified = 0u;

    r->updated_at = now;
    if (r->phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED) {
        r->complete = 0u;
        return;
    }
    for (i = 0u; i < r->item_count; ++i) {
        const rv_item *it = &r->items[i];
        switch (it->category) {
        case LV_REVOCATION_CAT_UNDONE: undone += 1u; break;
        case LV_REVOCATION_CAT_SKIPPED: skipped += 1u; break;
        case LV_REVOCATION_CAT_REFUSED:
            refused += 1u;
            if (it->basis_id == (uint32_t)RV_BASIS_SKIP_UNVERIFIED) {
                unverified += 1u;
            }
            break;
        case LV_REVOCATION_CAT_RESIDUAL: residual += 1u; break;
        case LV_REVOCATION_CAT_COMPENSATED: comp += 1u; break;
        case LV_REVOCATION_CAT_PENDING: pending += 1u; break;
        default: none += 1u; break;
        }
    }
    (void)undone;
    (void)skipped;
    (void)comp;
    r->unverified_skipped = unverified;
    if (residual > 0u || refused > 0u || unverified > 0u) {
        r->phase = (uint32_t)LV_REVOCATION_PHASE_FAILED;
        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_FAILED;
        r->complete = 0u;
        r->finished_at = now;
    } else if (pending > 0u || none > 0u) {
        r->phase = (uint32_t)LV_REVOCATION_PHASE_PENDING;
        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_PENDING;
        r->complete = 0u;
        memset(&r->finished_at, 0, sizeof(r->finished_at));
    } else if (r->scope_complete == 1u) {
        r->phase = (uint32_t)LV_REVOCATION_PHASE_COMPLETED;
        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_COMPLETE;
        r->complete = 1u;
        r->finished_at = now;
    } else {
        r->phase = (uint32_t)LV_REVOCATION_PHASE_FAILED;
        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_FAILED;
        r->complete = 0u;
        r->finished_at = now;
    }
}

/* ------------------------------------------------------------- run op */

static lv_err rv_do_run(rv_service *st, rv_record *r, lv_mono_time now,
                        lv_diag *diag)
{
    uint32_t scope;
    lv_err err = LV_OK;
    int frozen;

    rv_lock(st);
    if (r->phase == (uint32_t)LV_REVOCATION_PHASE_REQUESTED) {
        r->phase = (uint32_t)LV_REVOCATION_PHASE_FREEZING;
    }
    r->updated_at = now;
    scope = r->pub.scope;
    frozen = r->frozen != 0u;
    rv_unlock(st);

    /* ---------------- phase 1: freeze / drain / collect ------------------ */
    if (frozen == 0) {
        if (scope != (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS) {
            lv_revocation_request rq;
            lv_evidence ev;
            lv_diag hd;
            lv_err herr;

            if ((r->pub.flags & (uint32_t)LV_REVOCATION_FLAG_ALREADY_FROZEN) == 0u) {
                memset(&ev, 0, sizeof(ev));
                memset(&hd, 0, sizeof(hd));
                (void)rv_hook_request(r, &rq);
                herr = st->cfg.freeze(st->cfg.freeze_ctx, &rq, &ev, &hd);
                if (herr != LV_OK) {
                    return rv_hook_failed(st, r, diag, LVMPS_REVOCATION_DETAIL_FREEZE,
                                          herr, hd.reason);
                }
                if (rv_ev_src_valid(&ev) && ev.len > 0u) {
                    rv_lock(st);
                    (void)rv_ev_copy(&r->freeze_ev, &ev);
                    (void)rv_ev_copy(&r->report_evidence, &ev);
                    rv_unlock(st);
                }
            }
            {
                lv_revocation_counts cnt;
                memset(&cnt, 0, sizeof(cnt));
                cnt.struct_size = (uint32_t)sizeof(cnt);
                memset(&hd, 0, sizeof(hd));
                (void)rv_hook_request(r, &rq);
                herr = st->cfg.probe(st->cfg.probe_ctx, &rq, &cnt, &hd);
                if (herr != LV_OK) {
                    return rv_hook_failed(st, r, diag, LVMPS_REVOCATION_DETAIL_PROBE,
                                          herr, hd.reason);
                }
                rv_lock(st);
                r->drain_in_flight = cnt.in_flight;
                r->drain_delayed = cnt.delayed_writes;
                r->drain_background = cnt.background;
                if (rv_ev_src_valid(&cnt.evidence)) {
                    (void)rv_ev_copy(&r->drain_ev, &cnt.evidence);
                }
                rv_unlock(st);
                if (cnt.in_flight != 0u || cnt.delayed_writes != 0u ||
                    cnt.background != 0u) {
                    /* Not drained: stay FREEZING, never infer drain from time. */
                    return LV_OK;
                }
            }
            {
                uint64_t ids[LVMPS_REVOCATION_MAX_ITEMS];
                uint32_t nids = 0u;
                uint32_t complete = 0u;
                uint32_t scope_flag = 0u;
                uint32_t i;
                uint32_t j;
                lv_evidence cev;
                int dup = 0;

                memset(ids, 0, sizeof(ids));
                memset(&cev, 0, sizeof(cev));
                memset(&hd, 0, sizeof(hd));
                (void)rv_hook_request(r, &rq);
                herr = st->cfg.collect(st->cfg.collect_ctx, &rq, ids,
                                       st->max_items, &nids, &complete, &cev, &hd);
                rv_lock(st);
                if (rv_ev_src_valid(&cev)) {
                    (void)rv_ev_copy(&r->collect_ev, &cev);
                    (void)rv_ev_copy(&r->report_evidence, &cev);
                }
                rv_unlock(st);
                if (herr == LV_E_ARENA_FULL || herr == LV_OK) {
                    if (herr == LV_OK && complete == 1u && nids <= st->max_items) {
                        for (i = 0u; i < nids; ++i) {
                            if (ids[i] == 0u) {
                                dup = 1;
                            }
                            for (j = 0u; j < i; ++j) {
                                if (ids[j] == ids[i]) {
                                    dup = 1;
                                }
                            }
                        }
                    }
                    if (herr == LV_OK && complete == 1u &&
                        nids <= st->max_items && dup == 0) {
                        err = rv_build_items(st, r, ids, nids, &scope_flag);
                        if (err == LV_OK) {
                            rv_lock(st);
                            r->frozen = 1u;
                            r->phase = (uint32_t)LV_REVOCATION_PHASE_FROZEN;
                            r->frozen_at = now;
                            r->scope_complete = 1u;
                            r->scope_incomplete = 0u;
                            r->updated_at = now;
                            rv_unlock(st);
                        } else if (err == RV_SCOPE_BAD) {
                            rv_lock(st);
                            r->frozen_at = now;
                            r->finished_at = now;
                            r->updated_at = now;
                            st->ctr.scope_refusals += 1u;
                            rv_unlock(st);
                            return LV_OK;
                        } else {
                            rv_lock(st);
                            rv_refuse_all_locked(r, (uint32_t)RV_BASIS_SCOPE_INCOMPLETE);
                            r->scope_incomplete = 1u;
                            r->finished_at = now;
                            r->updated_at = now;
                            st->ctr.scope_refusals += 1u;
                            rv_unlock(st);
                            return err;
                        }
                    } else {
                        /* Incomplete or inconsistent collected set: refuse
                         * before any inverse. */
                        rv_lock(st);
                        r->phase = (uint32_t)LV_REVOCATION_PHASE_REFUSED;
                        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_REFUSED;
                        r->complete = 0u;
                        r->scope_complete = 0u;
                        r->scope_incomplete = 1u;
                        r->gates_done = 1u;
                        r->finished_at = now;
                        r->updated_at = now;
                        st->ctr.scope_refusals += 1u;
                        rv_unlock(st);
                        return LV_OK;
                    }
                } else {
                    return rv_hook_failed(st, r, diag, LVMPS_REVOCATION_DETAIL_SCOPE,
                                          herr, hd.reason);
                }
            }
        } else {
            uint32_t scope_flag = 0u;
            err = rv_build_items(st, r, r->sel_ids, r->sel_count, &scope_flag);
            if (err == RV_SCOPE_BAD) {
                rv_lock(st);
                r->frozen_at = now;
                r->finished_at = now;
                r->updated_at = now;
                rv_unlock(st);
                return LV_OK;
            }
            if (err != LV_OK) {
                return err;
            }
            rv_lock(st);
            r->frozen = 1u;
            r->phase = (uint32_t)LV_REVOCATION_PHASE_FROZEN;
            r->frozen_at = now;
            r->scope_complete = 1u;
            r->scope_incomplete = 0u;
            r->updated_at = now;
            rv_unlock(st);
        }
    }

    /* ---------------- phase 2: policy gates before execution ----------- */
    rv_lock(st);
    if (r->order_valid == 0u || r->order == NULL) {
        rv_build_order_locked(r);
    }
    if (r->order_valid == 0u) {
        uint32_t mode = r->inde_mode;
        uint32_t i;
        uint64_t ids[LVMPS_REVOCATION_MAX_ITEMS];
        uint32_t n = r->item_count;
        for (i = 0u; i < n; ++i) {
            ids[i] = r->items[i].contribution_id;
        }
        if (mode == (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE) {
            rv_unlock(st);
            return rv_do_isolate(st, r, ids, n,
                                 (uint32_t)LV_REVOCATION_ISOLATE_COMBINATION,
                                 now, diag);
        }
        rv_refuse_all_locked(r, (uint32_t)RV_BASIS_DEPENDENCY_CYCLE);
        r->finished_at = now;
        r->updated_at = now;
        st->ctr.cycle_refusals += 1u;
        rv_unlock(st);
        return LV_OK;
    }
    rv_unlock(st);

    if (r->gates_done == 0u &&
        scope == (uint32_t)LV_REVOCATION_SCOPE_CONTRIBUTIONS) {
        uint32_t istat = rv_check_independence(st, r);
        rv_lock(st);
        r->independence_status = istat;
        if (istat != (uint32_t)LV_INDEPENDENCE_PROVEN) {
            st->ctr.independence_unproven += 1u;
        }
        rv_unlock(st);
        if (istat != (uint32_t)LV_INDEPENDENCE_PROVEN) {
            if (r->inde_mode == (uint32_t)LV_REVOCATION_INDEPENDENCE_ISOLATE) {
                uint32_t i;
                uint64_t ids[LVMPS_REVOCATION_MAX_ITEMS];
                uint32_t n = r->item_count;
                for (i = 0u; i < n; ++i) {
                    ids[i] = r->items[i].contribution_id;
                }
                return rv_do_isolate(st, r, ids, n,
                                     (uint32_t)LV_REVOCATION_ISOLATE_COMBINATION,
                                     now, diag);
            }
            rv_lock(st);
            rv_refuse_all_locked(
                r, istat == (uint32_t)LV_INDEPENDENCE_CONFLICT
                       ? (uint32_t)RV_BASIS_INDEPENDENCE_CONFLICT
                       : (uint32_t)RV_BASIS_INDEPENDENCE_UNPROVEN);
            r->finished_at = now;
            r->updated_at = now;
            rv_unlock(st);
            return LV_OK;
        }
    }

    /* Shared-write isolation modes act on the affected combination before any
     * inverse runs (REFUSE is handled per item during ordered execution). */
    if (r->gates_done == 0u &&
        r->shared_mode != (uint32_t)LV_REVOCATION_SHARED_WRITE_REFUSE) {
        uint64_t ids[LVMPS_REVOCATION_MAX_ITEMS];
        uint32_t n = 0u;
        uint32_t i;
        uint32_t mode = r->shared_mode ==
                                (uint32_t)LV_REVOCATION_SHARED_WRITE_SEQUENTIAL_REBUILD
                            ? (uint32_t)LV_REVOCATION_ISOLATE_SEQUENTIAL_REBUILD
                            : (uint32_t)LV_REVOCATION_ISOLATE_COMBINATION;
        rv_lock(st);
        for (i = 0u; i < r->item_count; ++i) {
            rv_item *it = &r->items[i];
            if ((it->shared_write != 0u || it->aliased != 0u) &&
                it->exclusive_recovery == 0u &&
                it->state == (uint32_t)LV_CONTRIBUTION_APPLIED) {
                ids[n++] = it->contribution_id;
            }
        }
        rv_unlock(st);
        if (n > 0u) {
            return rv_do_isolate(st, r, ids, n, mode, now, diag);
        }
    }

    rv_lock(st);
    r->gates_done = 1u;
    if (r->phase == (uint32_t)LV_REVOCATION_PHASE_FROZEN) {
        r->phase = (uint32_t)LV_REVOCATION_PHASE_DISPOSING;
    }
    r->updated_at = now;
    rv_unlock(st);

    /* ---------------- phase 3: ordered per-item disposal --------------- */
    err = rv_process_items(st, r, now, diag);
    rv_lock(st);
    if (err != LV_OK) {
        rv_mark_unprocessed_pending_locked(r);
        r->phase = (uint32_t)LV_REVOCATION_PHASE_FAILED;
        r->verdict = (uint32_t)LV_REVOCATION_VERDICT_FAILED;
        r->complete = 0u;
        r->finished_at = now;
        r->updated_at = now;
        r->runner_busy = 0u;
        rv_unlock(st);
        return err;
    }
    rv_finish_run_locked(r, now);
    r->runner_busy = 0u;
    rv_unlock(st);
    return LV_OK;
}

static lv_err rv_op_run(void *ctx, uint64_t revocation_id, lv_mono_time now,
                        lv_revocation_report *out, lv_diag *diag)
{
    rv_service *st = rv_singleton();
    rv_record *r;
    lv_err err;
    (void)ctx;

    rv_ok(diag);
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    r = rv_find_by_id_locked(st, revocation_id);
    if (r == NULL) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_REVOCATION_DETAIL_UNKNOWN);
    }
    if (now.boot_generation == 0u) {
        rv_unlock(st);
        return rv_cfg_args(st, diag);
    }
    if (rv_record_is_terminal(r) != 0 || r->runner_busy != 0u) {
        rv_fill_report_locked(r, out);
        rv_unlock(st);
        return LV_OK;
    }
    r->runner_busy = 1u;
    rv_unlock(st);

    err = rv_do_run(st, r, now, diag);
    rv_lock(st);
    r->runner_busy = 0u;
    rv_fill_report_locked(r, out);
    rv_unlock(st);
    return err;
}

/* ------------------------------------------------------ get / list ops */

static lv_err rv_op_get(void *ctx, uint64_t revocation_id,
                        lv_revocation_report *out, lv_diag *diag)
{
    rv_service *st = rv_singleton();
    rv_record *r;
    (void)ctx;
    rv_ok(diag);
    if (out == NULL) {
        return rv_cfg_args(st, diag);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    r = rv_find_by_id_locked(st, revocation_id);
    if (r == NULL) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_REVOCATION_DETAIL_UNKNOWN);
    }
    rv_fill_report_locked(r, out);
    rv_unlock(st);
    return LV_OK;
}

static lv_err rv_op_list_report_items(void *ctx, uint64_t revocation_id,
                                      lv_revocation_item *out, uint32_t cap,
                                      uint32_t *out_count, lv_diag *diag)
{
    rv_service *st = rv_singleton();
    rv_record *r;
    uint32_t i;
    uint32_t fill;
    (void)ctx;
    rv_ok(diag);
    if (out_count == NULL || (out == NULL && cap > 0u)) {
        return rv_cfg_args(st, diag);
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    r = rv_find_by_id_locked(st, revocation_id);
    if (r == NULL) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_REVOCATION_DETAIL_UNKNOWN);
    }
    if (out_count != NULL) {
        *out_count = r->item_count;
    }
    fill = cap < r->item_count ? cap : r->item_count;
    for (i = 0u; i < fill; ++i) {
        const rv_item *it = &r->items[i];
        lv_revocation_item *o = &out[i];
        memset(o, 0, sizeof(*o));
        o->struct_size = (uint32_t)sizeof(*o);
        o->flags = it->flags;
        o->category = it->category;
        o->state = it->state;
        o->contribution_id = it->contribution_id;
        o->effect_domain_id = it->effect_domain_id;
        o->execution_generation = it->execution_generation;
        o->op = it->op;
        o->domain = it->domain;
        o->resource_owner = it->resource_owner;
        o->handover_ref = it->handover_ref;
        o->record_generation = it->record_generation;
        o->observed_version = it->observed_version;
        o->attempts = it->attempts;
        o->status = it->status;
        o->reason = it->reason;
        o->basis = rv_basis_token(it->basis_id);
        rv_ev_out(&it->evidence, &o->evidence);
    }
    rv_unlock(st);
    if (cap < fill || cap < r->item_count) {
        return rv_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_LIST);
    }
    return LV_OK;
}

static lv_err rv_op_list_compensations(void *ctx, uint64_t revocation_id,
                                       lv_revocation_comp_item *out, uint32_t cap,
                                       uint32_t *out_count, lv_diag *diag)
{
    rv_service *st = rv_singleton();
    rv_record *r;
    uint32_t i;
    uint32_t total = 0u;
    uint32_t filled = 0u;
    (void)ctx;
    rv_ok(diag);
    if (out_count == NULL || (out == NULL && cap > 0u)) {
        return rv_cfg_args(st, diag);
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    r = rv_find_by_id_locked(st, revocation_id);
    if (r == NULL) {
        rv_unlock(st);
        return rv_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                       LVMPS_REVOCATION_DETAIL_UNKNOWN);
    }
    for (i = 0u; i < r->item_count; ++i) {
        const rv_item *it = &r->items[i];
        lv_revocation_comp_item *o;
        if (it->comp_flag == 0u) {
            continue;
        }
        total += 1u;
        if (filled >= cap) {
            continue;
        }
        o = &out[filled++];
        memset(o, 0, sizeof(*o));
        o->struct_size = (uint32_t)sizeof(*o);
        o->state = it->comp_state;
        o->outcome = it->comp_outcome;
        o->contribution_id = it->contribution_id;
        o->effect_domain_id = it->effect_domain_id;
        o->execution_generation = it->execution_generation;
        o->observed_version = it->comp_observed_version;
        o->attempts = it->attempts;
        rv_ev_out(&it->comp_evidence, &o->evidence);
    }
    if (out_count != NULL) {
        *out_count = total;
    }
    rv_unlock(st);
    if (cap < total) {
        return rv_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       LVMPS_REVOCATION_DETAIL_LIST);
    }
    return LV_OK;
}

static lv_err rv_op_stats(void *ctx, lv_revocation_stats *out, lv_diag *diag)
{
    rv_service *st = rv_singleton();
    uint32_t i;
    uint32_t j;
    (void)ctx;
    rv_ok(diag);
    if (out == NULL) {
        return rv_cfg_args(st, diag);
    }
    {
        uint32_t given = out->struct_size;
        memset(out, 0, sizeof(*out));
        out->struct_size = given != 0u ? given : (uint32_t)sizeof(*out);
    }
    rv_lock(st);
    if (st->configured == 0u) {
        rv_unlock(st);
        return rv_cfg_config(diag);
    }
    out->revocations = st->in_use;
    for (i = 0u; i < st->record_capacity; ++i) {
        const rv_record *r = &st->records[i];
        if (r->used == 0u) {
            continue;
        }
        if (r->phase == (uint32_t)LV_REVOCATION_PHASE_COMPLETED) {
            out->completed += 1u;
        } else if (r->phase == (uint32_t)LV_REVOCATION_PHASE_FAILED) {
            out->failed += 1u;
        } else if (r->phase == (uint32_t)LV_REVOCATION_PHASE_REFUSED) {
            out->refused += 1u;
        } else if (r->phase == (uint32_t)LV_REVOCATION_PHASE_ISOLATED) {
            out->isolated += 1u;
        } else if (r->phase == (uint32_t)LV_REVOCATION_PHASE_PENDING) {
            out->pending += 1u;
        } else {
            out->active += 1u;
        }
        out->items += r->item_count;
        for (j = 0u; j < r->item_count; ++j) {
            switch (r->items[j].category) {
            case LV_REVOCATION_CAT_UNDONE: out->undone += 1u; break;
            case LV_REVOCATION_CAT_SKIPPED: out->skipped += 1u; break;
            case LV_REVOCATION_CAT_REFUSED: out->refused_items += 1u; break;
            case LV_REVOCATION_CAT_RESIDUAL: out->residual += 1u; break;
            case LV_REVOCATION_CAT_COMPENSATED: out->compensated += 1u; break;
            case LV_REVOCATION_CAT_PENDING: out->pending_items += 1u; break;
            default: break;
            }
        }
    }
    out->dispose_calls = st->ctr.dispose_calls;
    out->compensation_calls = st->ctr.compensation_calls;
    out->query_calls = st->ctr.query_calls;
    out->retries = st->ctr.retries;
    out->isolates = st->ctr.isolates;
    out->independence_checks = st->ctr.independence_checks;
    out->independence_unproven = st->ctr.independence_unproven;
    out->shared_write_refusals = st->ctr.shared_write_refusals;
    out->cycle_refusals = st->ctr.cycle_refusals;
    out->scope_refusals = st->ctr.scope_refusals;
    out->resumes = st->ctr.resumes;
    out->recovery_missing = st->ctr.recovery_missing;
    out->recovery_conflict = st->ctr.recovery_conflict;
    out->capacity_rejects = st->ctr.capacity_rejects;
    out->args_rejects = st->ctr.args_rejects;
    rv_unlock(st);
    return LV_OK;
}

/* ---------------------------------------------------------- ops table */

static const lv_revocation_ops g_revocation_ops = {
    .api_version = LVMPS_REVOCATION_API_VERSION,
    .struct_size = (uint32_t)sizeof(lv_revocation_ops),
    .ctx = NULL,
    .configure = rv_op_configure,
    .begin = rv_op_begin,
    .run = rv_op_run,
    .get = rv_op_get,
    .list_report_items = rv_op_list_report_items,
    .list_compensations = rv_op_list_compensations,
    .export_state = rv_op_export_state,
    .resume = rv_op_resume,
    .stats = rv_op_stats
};

const lv_revocation_ops *lvmps_revocation_ops_v1(void)
{
    return &g_revocation_ops;
}

/* Implementation-side test reset: frees all records and leaves the service
 * unconfigured. NOT part of the public ABI; independent verification never
 * uses it (one process = one configure). */
void lvmps_revocation_internal_reset(void)
{
    rv_service *st = rv_singleton();
    uint32_t i;
    rv_lock(st);
    if (st->records != NULL) {
        for (i = 0u; i < st->record_capacity; ++i) {
            if (st->records[i].used != 0u) {
                rv_free_record(&st->records[i]);
            }
        }
        free(st->records);
    }
    st->records = NULL;
    st->record_capacity = 0u;
    st->configured = 0u;
    st->in_use = 0u;
    st->next_revocation_id = 0u;
    st->next_seq = 0u;
    memset(&st->cfg, 0, sizeof(st->cfg));
    memset(&st->ctr, 0, sizeof(st->ctr));
    rv_unlock(st);
}

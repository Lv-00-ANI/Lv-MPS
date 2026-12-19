/* lv-MPS v1.11 effect canonical codec (M6a.A). See internal/effect/
 * effect_internal.h and the M6a implementation report for the byte layout. */
#include "internal/effect/effect_internal.h"

#include <stdlib.h>
#include <string.h>

typedef struct ebuf {
    uint8_t *p;
    size_t len;
    size_t cap;
    int oom;
} ebuf;

static void eb_reserve(ebuf *b, size_t add)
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
    cap = b->cap == 0u ? 256u : b->cap;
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

static void eb_bytes(ebuf *b, const void *data, size_t n)
{
    if (n == 0u) {
        return;
    }
    eb_reserve(b, n);
    if (b->oom != 0) {
        return;
    }
    memcpy(b->p + b->len, data, n);
    b->len += n;
}

static void eb_u32(ebuf *b, uint32_t v)
{
    uint8_t t[4];
    uint32_t i;
    for (i = 0u; i < 4u; ++i) {
        t[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
    eb_bytes(b, t, 4u);
}

static void eb_u64(ebuf *b, uint64_t v)
{
    uint8_t t[8];
    uint32_t i;
    for (i = 0u; i < 8u; ++i) {
        t[i] = (uint8_t)((v >> (8u * i)) & 0xffu);
    }
    eb_bytes(b, t, 8u);
}

static void eb_cell(ebuf *b, const lv_cell_id *c)
{
    eb_u64(b, c->realm);
    eb_u64(b, c->instance);
    eb_u64(b, c->generation);
}

static void eb_op(ebuf *b, const lv_op_id *o)
{
    eb_u64(b, o->issuance_domain);
    eb_u64(b, o->boot_generation);
    eb_u64(b, o->sequence);
}

static void eb_str(ebuf *b, const char *s)
{
    size_t n = s == NULL ? 0u : strlen(s);
    eb_u32(b, (uint32_t)n);
    if (n > 0u) {
        eb_bytes(b, s, n);
    }
}

static void eb_blob(ebuf *b, const lv_effect_blob *blob)
{
    const uint8_t *d = blob->data;
    size_t n = blob->len;
    uint64_t dig = blob->digest;
    if (n == 0u || d == NULL) {
        n = 0u;
        d = NULL;
        if (dig == 0u) {
            dig = 0u;
        }
    } else if (dig == 0u) {
        dig = lvmps_fnv1a64(d, n);
    }
    eb_u32(b, blob->codec);
    eb_u32(b, (uint32_t)n);
    eb_u64(b, dig);
    if (n > 0u) {
        eb_bytes(b, d, n);
    }
}

static void eb_evidence(ebuf *b, const lv_evidence *e)
{
    size_t n = e->len;
    const uint8_t *d = e->data;
    uint64_t dig = e->digest;
    if (n == 0u || d == NULL) {
        n = 0u;
        d = NULL;
        dig = 0u;
    } else if (dig == 0u) {
        dig = lvmps_fnv1a64(d, n);
    }
    eb_u32(b, e->kind);
    eb_u32(b, e->version);
    eb_u32(b, e->flags);
    eb_u32(b, (uint32_t)n);
    eb_u64(b, dig);
    if (n > 0u) {
        eb_bytes(b, d, n);
    }
}

static void eb_entry(ebuf *b, const lv_disposal_entry *e)
{
    eb_u32(b, e->kind);
    eb_u32(b, e->path_class);
    eb_u32(b, e->api_version);
    eb_u32(b, e->flags);
    eb_str(b, e->entry_ref);
    eb_u64(b, e->entry_ref_hash);
    eb_u64(b, e->provider_id_hash);
    eb_u32(b, e->provider_version);
    eb_u32(b, 0u);
}

static void eb_time(ebuf *b, const lv_mono_time *t)
{
    eb_u64(b, t->ns);
    eb_u64(b, t->boot_generation);
}

static void eb_finish(ebuf *b, uint8_t **out, size_t *out_len)
{
    if (b->oom != 0) {
        free(b->p);
        b->p = NULL;
        b->len = 0u;
        *out = NULL;
        *out_len = 0u;
        return;
    }
    *out = b->p;
    *out_len = b->len;
}

static uint64_t eb_hash(ebuf *b)
{
    uint64_t h;
    if (b->oom != 0) {
        free(b->p);
        return 0u;
    }
    h = lvmps_fnv1a64(b->p, b->len);
    free(b->p);
    return h;
}

/* ------------------------------------------------------------- template */
static void enc_template(ebuf *b, const lv_disposal_template *t)
{
    eb_u32(b, (uint32_t)LVMPS_EFFECT_TEMPLATE_CODEC_V1);
    eb_u32(b, t->flags);
    eb_u32(b, t->disposal_kind);
    eb_u32(b, t->boundary);
    eb_u32(b, t->reversibility);
    eb_u32(b, t->effect_kind);
    eb_u32(b, t->target_type);
    eb_u32(b, t->queryable);
    eb_u32(b, t->idempotent);
    eb_u32(b, t->shadow_required);
    eb_u32(b, 0u);
    eb_u64(b, t->template_id);
    eb_u64(b, t->template_version);
    eb_cell(b, &t->target_domain);
    eb_str(b, t->idempotency_scope);
    eb_u64(b, t->idempotency_scope_hash);
    eb_str(b, t->responsible);
    eb_u64(b, t->responsible_hash);
    eb_blob(b, &t->impact);
    eb_entry(b, &t->entry);
}

uint64_t lvmps_effect_template_content_hash(const lv_disposal_template *t)
{
    ebuf b;
    if (t == NULL) {
        return 0u;
    }
    memset(&b, 0, sizeof(b));
    enc_template(&b, t);
    return eb_hash(&b);
}

lv_err lvmps_effect_template_encode(const lv_disposal_template *t,
                                    uint8_t **out, size_t *out_len)
{
    ebuf b;
    if (t == NULL || out == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&b, 0, sizeof(b));
    enc_template(&b, t);
    eb_finish(&b, out, out_len);
    return b.oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

/* --------------------------------------------------------- contribution */
static void enc_contribution(ebuf *b, const lv_contribution_record *r)
{
    uint32_t i;
    eb_u32(b, (uint32_t)LVMPS_EFFECT_RECORD_CODEC_V1);
    eb_u32(b, r->flags);
    eb_u32(b, r->state);
    eb_u32(b, r->disposal_kind);
    eb_u32(b, r->boundary);
    eb_u32(b, r->effect_kind);
    eb_u32(b, r->resolution);
    eb_u32(b, 0u);
    eb_u64(b, r->contribution_id);
    eb_u64(b, r->effect_domain_id);
    eb_cell(b, &r->domain);
    eb_cell(b, &r->task);
    eb_cell(b, &r->instance);
    eb_cell(b, &r->resource_owner);
    eb_u64(b, r->execution_generation);
    eb_op(b, &r->op);
    eb_u64(b, r->commit_ref);
    eb_str(b, r->target_ref);
    eb_u64(b, r->target_ref_hash);
    eb_u64(b, r->target_generation);
    eb_u64(b, r->expected_version);
    eb_blob(b, &r->read_set);
    eb_blob(b, &r->write_set);
    eb_u64(b, r->version);
    eb_u32(b, r->dep_count);
    for (i = 0u; i < r->dep_count; ++i) {
        eb_u64(b, r->deps[i].contribution_id);
        eb_u32(b, r->deps[i].kind);
        eb_u32(b, r->deps[i].flags);
    }
    eb_u64(b, r->disposal.template_id);
    eb_u64(b, r->disposal.template_version);
    eb_u64(b, r->disposal.template_hash);
    eb_u64(b, r->disposal.record_id);
    eb_u64(b, r->disposal.record_generation);
    eb_blob(b, &r->observable);
    eb_str(b, r->responsible);
    eb_u64(b, r->responsible_hash);
    eb_u64(b, r->handover_ref);
    eb_u64(b, r->shadow_ref);
    eb_str(b, r->idempotency_scope);
    eb_u64(b, r->idempotency_scope_hash);
    eb_str(b, r->dedup_key);
    eb_u64(b, r->dedup_key_hash);
    eb_str(b, r->resolution_source);
    eb_u64(b, r->resolution_source_hash);
    eb_evidence(b, &r->evidence);
    eb_evidence(b, &r->resolution_evidence);
    eb_time(b, &r->created_at);
    eb_time(b, &r->updated_at);
    eb_time(b, &r->response_deadline);
    eb_u64(b, r->record_generation);
}

uint64_t lvmps_effect_contribution_content_hash(const lv_contribution_record *r)
{
    ebuf b;
    if (r == NULL) {
        return 0u;
    }
    memset(&b, 0, sizeof(b));
    enc_contribution(&b, r);
    return eb_hash(&b);
}

lv_err lvmps_effect_contribution_encode(const lv_contribution_record *r,
                                        uint8_t **out, size_t *out_len)
{
    ebuf b;
    if (r == NULL || out == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&b, 0, sizeof(b));
    enc_contribution(&b, r);
    eb_finish(&b, out, out_len);
    return b.oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

/* ------------------------------------------------------ disposal record */
static void enc_record(ebuf *b, const lv_disposal_record *r)
{
    eb_u32(b, (uint32_t)LVMPS_EFFECT_RECORD_CODEC_V1);
    eb_u32(b, r->flags);
    eb_u32(b, r->state);
    eb_u32(b, r->disposal_kind);
    eb_u32(b, r->boundary);
    eb_u32(b, r->effect_kind);
    eb_u32(b, r->queryable);
    eb_u32(b, r->idempotent);
    eb_u64(b, r->record_id);
    eb_u64(b, r->record_generation);
    eb_u64(b, r->contribution_id);
    eb_u64(b, r->effect_domain_id);
    eb_op(b, &r->op);
    eb_cell(b, &r->domain);
    eb_cell(b, &r->task);
    eb_cell(b, &r->instance);
    eb_u64(b, r->execution_generation);
    eb_u64(b, r->template_id);
    eb_u64(b, r->template_version);
    eb_u64(b, r->template_hash);
    eb_entry(b, &r->entry);
    eb_str(b, r->target_ref);
    eb_u64(b, r->target_ref_hash);
    eb_u64(b, r->target_generation);
    eb_u64(b, r->expected_version);
    eb_blob(b, &r->baseline);
    eb_blob(b, &r->compensation);
    eb_blob(b, &r->canonical_input);
    eb_u64(b, r->recovery_version);
    eb_str(b, r->responsible);
    eb_u64(b, r->responsible_hash);
    eb_str(b, r->idempotency_scope);
    eb_u64(b, r->idempotency_scope_hash);
    eb_str(b, r->dedup_key);
    eb_u64(b, r->dedup_key_hash);
    eb_u64(b, r->shadow_ref);
    eb_evidence(b, &r->shadow_evidence);
    eb_u64(b, r->handover_ref);
    eb_evidence(b, &r->disposal_evidence);
    eb_time(b, &r->created_at);
    eb_time(b, &r->updated_at);
    eb_time(b, &r->response_deadline);
}

uint64_t lvmps_effect_record_content_hash(const lv_disposal_record *r)
{
    ebuf b;
    if (r == NULL) {
        return 0u;
    }
    memset(&b, 0, sizeof(b));
    enc_record(&b, r);
    return eb_hash(&b);
}

lv_err lvmps_effect_record_encode(const lv_disposal_record *r, uint8_t **out,
                                  size_t *out_len)
{
    ebuf b;
    if (r == NULL || out == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&b, 0, sizeof(b));
    enc_record(&b, r);
    eb_finish(&b, out, out_len);
    return b.oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

/* --------------------------------------------------------------- domain */
static void enc_domain(ebuf *b, const lv_effect_domain *d)
{
    eb_u32(b, (uint32_t)LVMPS_EFFECT_DOMAIN_CODEC_V1);
    eb_u32(b, d->state);
    eb_u32(b, d->flags);
    eb_u32(b, 0u);
    eb_u64(b, d->domain_id);
    eb_cell(b, &d->owner);
    eb_cell(b, &d->parent_owner);
    eb_u64(b, d->parent_domain_id);
    eb_cell(b, &d->instance);
    eb_cell(b, &d->task);
    eb_u64(b, d->execution_generation);
    eb_str(b, d->responsible);
    eb_u64(b, d->responsible_hash);
    eb_u64(b, d->handover_ref);
    eb_u64(b, d->contribution_count);
    eb_u64(b, d->open_contributions);
    eb_u64(b, d->pending_contributions);
    eb_time(b, &d->created_at);
    eb_time(b, &d->closed_at);
    eb_time(b, &d->response_deadline);
    eb_evidence(b, &d->evidence);
}

uint64_t lvmps_effect_domain_content_hash(const lv_effect_domain *d)
{
    ebuf b;
    if (d == NULL) {
        return 0u;
    }
    memset(&b, 0, sizeof(b));
    enc_domain(&b, d);
    return eb_hash(&b);
}

lv_err lvmps_effect_domain_encode(const lv_effect_domain *d, uint8_t **out,
                                  size_t *out_len)
{
    ebuf b;
    if (d == NULL || out == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&b, 0, sizeof(b));
    enc_domain(&b, d);
    eb_finish(&b, out, out_len);
    return b.oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

/* ------------------------------------------------------------- evidence */
static void enc_ref(ebuf *b, const lv_contribution_ref *r)
{
    eb_u64(b, r->contribution_id);
    eb_u64(b, r->effect_domain_id);
    eb_u64(b, r->execution_generation);
}

static void enc_evidence(ebuf *b, const lv_independence_evidence *e)
{
    eb_u32(b, (uint32_t)LVMPS_EFFECT_EVIDENCE_CODEC_V1);
    eb_u32(b, e->flags);
    eb_u32(b, e->scale);
    eb_u32(b, e->status);
    enc_ref(b, &e->a);
    enc_ref(b, &e->b);
    eb_u64(b, e->shared_write);
    eb_u64(b, e->exclusive_recovery_right);
    eb_u64(b, e->alias_detected);
    eb_u64(b, e->forward_commutative);
    eb_u64(b, e->inverse_a_valid_after_b);
    eb_u64(b, e->inverse_b_valid_after_a);
    eb_u64(b, e->undo_a_after_b_equals_b);
    eb_u64(b, e->undo_b_after_a_equals_a);
    eb_u64(b, e->local_results_unchanged);
    eb_u32(b, e->tests_run);
    eb_u32(b, 0u);
    eb_u64(b, e->first_diff_a);
    eb_u64(b, e->first_diff_b);
    eb_time(b, &e->observed_at);
    eb_u64(b, e->observed_boot_generation);
    eb_str(b, e->observer);
    eb_u64(b, e->observer_hash);
    eb_str(b, e->basis_ref);
    eb_evidence(b, &e->evidence);
}

uint64_t lvmps_effect_evidence_content_hash(const lv_independence_evidence *e)
{
    ebuf b;
    if (e == NULL) {
        return 0u;
    }
    memset(&b, 0, sizeof(b));
    enc_evidence(&b, e);
    return eb_hash(&b);
}

lv_err lvmps_effect_evidence_encode(const lv_independence_evidence *e,
                                    uint8_t **out, size_t *out_len)
{
    ebuf b;
    if (e == NULL || out == NULL || out_len == NULL) {
        return LV_E_INTERNAL;
    }
    memset(&b, 0, sizeof(b));
    enc_evidence(&b, e);
    eb_finish(&b, out, out_len);
    return b.oom != 0 ? LV_E_ARENA_FULL : LV_OK;
}

/* lv-MPS v1.11 in-memory append-only binding store (M4 auth provider host).
 *
 * Small fixed-capacity store for AuthBinding records used by the kernel
 * default authorization host: one active generation per logical key, older
 * generations retained for audit and never overriding a newer one. Persistent
 * recovery belongs to M6b (kernel/store.h), which consumes the pure
 * lvmps_binding_* codec helpers; this store is only the transient in-process
 * host record table for the kplug.kernel_auth instance.
 */
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/fixed_point.h>

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "../../internal/binding/binding_internal.h"

typedef struct bind_slot {
    bool used;
    lv_binding_record rec;
    uint8_t proof[LVMPS_BINDING_PROOF_MAX];
    uint8_t conditions[LVMPS_BINDING_CONDITIONS_MAX];
    char checker_ids[LVMPS_TYPE_BINDING_MAX_CHECKER_PINS]
                    [LVMPS_BINDING_CHECKER_ID_MAX];
} bind_slot;

struct lv_binding_store {
    pthread_mutex_t lock;
    bind_slot slots[LVMPS_BINDING_INTERNAL_MAX_RECORDS];
};

static lv_err sb_fail(lv_diag *diag, lv_err err, lv_reason reason,
                      const char *loc, const char *detail) {
    lvmps_binding_diag_set(diag, err, reason, loc, detail);
    return err;
}

/* Deep-copy rec into slot-owned storage and re-point borrowed pointers. */
static void slot_copy_into(bind_slot *slot, const lv_binding_record *rec) {
    memset(slot->proof, 0, sizeof(slot->proof));
    memset(slot->conditions, 0, sizeof(slot->conditions));
    memset(slot->checker_ids, 0, sizeof(slot->checker_ids));
    slot->rec = *rec;
    slot->used = true;
    switch (slot->rec.kind) {
    case LV_BINDING_KIND_AUTH_BINDING: {
        lv_auth_binding_payload *a = &slot->rec.u.auth;
        if (a->authority_proof.len > 0u) {
            memcpy(slot->proof, a->authority_proof.data,
                   a->authority_proof.len);
            a->authority_proof.data = slot->proof;
        } else {
            a->authority_proof.data = NULL;
        }
        break;
    }
    case LV_BINDING_KIND_DISPOSAL_BINDING: {
        lv_disposal_binding_payload *d = &slot->rec.u.disposal;
        if (d->authority_proof.len > 0u) {
            memcpy(slot->proof, d->authority_proof.data,
                   d->authority_proof.len);
            d->authority_proof.data = slot->proof;
        } else {
            d->authority_proof.data = NULL;
        }
        break;
    }
    case LV_BINDING_KIND_MODE_GRANT: {
        lv_mode_grant_payload *m = &slot->rec.u.mode;
        if (m->conditions.len > 0u) {
            memcpy(slot->conditions, m->conditions.ptr, m->conditions.len);
            m->conditions.ptr = slot->conditions;
        } else {
            m->conditions.ptr = NULL;
        }
        if (m->authority_proof.len > 0u) {
            memcpy(slot->proof, m->authority_proof.data,
                   m->authority_proof.len);
            m->authority_proof.data = slot->proof;
        } else {
            m->authority_proof.data = NULL;
        }
        break;
    }
    case LV_BINDING_KIND_TYPE_BINDING: {
        lv_type_binding_payload *t = &slot->rec.u.type;
        uint32_t i;
        for (i = 0u; i < t->checker_pin_count &&
                     i < LVMPS_TYPE_BINDING_MAX_CHECKER_PINS; ++i) {
            lv_checker_pin *p = &t->checker_pins[i];
            size_t len;
            if (p->checker_id == NULL) {
                continue;
            }
            len = strlen(p->checker_id);
            if (len >= LVMPS_BINDING_CHECKER_ID_MAX) {
                len = LVMPS_BINDING_CHECKER_ID_MAX - 1u;
            }
            memcpy(slot->checker_ids[i], p->checker_id, len);
            slot->checker_ids[i][len] = '\0';
            p->checker_id = slot->checker_ids[i];
        }
        break;
    }
    default:
        break;
    }
}

static bind_slot *find_current_locked(lv_binding_store *st, uint32_t kind,
                                      const lv_binding_key *key) {
    uint32_t i;
    bind_slot *best = NULL;
    for (i = 0u; i < LVMPS_BINDING_INTERNAL_MAX_RECORDS; ++i) {
        bind_slot *s = &st->slots[i];
        if (!s->used || s->rec.kind != kind ||
            !lvmps_binding_key_equal(&s->rec.key, key)) {
            continue;
        }
        if (best == NULL ||
            s->rec.record_generation > best->rec.record_generation) {
            best = s;
        }
    }
    return best;
}

static bind_slot *find_exact_locked(lv_binding_store *st, uint32_t kind,
                                    const lv_binding_key *key,
                                    uint64_t generation) {
    uint32_t i;
    for (i = 0u; i < LVMPS_BINDING_INTERNAL_MAX_RECORDS; ++i) {
        bind_slot *s = &st->slots[i];
        if (s->used && s->rec.kind == kind && s->rec.record_generation == generation &&
            lvmps_binding_key_equal(&s->rec.key, key)) {
            return s;
        }
    }
    return NULL;
}

static bind_slot *free_slot_locked(lv_binding_store *st) {
    uint32_t i;
    for (i = 0u; i < LVMPS_BINDING_INTERNAL_MAX_RECORDS; ++i) {
        if (!st->slots[i].used) {
            return &st->slots[i];
        }
    }
    return NULL;
}

lv_err lvmps_binding_store_create(lv_binding_store **out) {
    lv_binding_store *st;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    *out = NULL;
    st = (lv_binding_store *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    *out = st;
    return LV_OK;
}

void lvmps_binding_store_destroy(lv_binding_store *st) {
    if (st == NULL) {
        return;
    }
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
}

lv_err lvmps_binding_store_put(lv_binding_store *st,
                               const lv_binding_record *request,
                               lv_binding_record *out, lv_diag *diag) {
    lv_binding_record rec;
    lv_binding_validation val;
    lv_mono_time now;
    bind_slot *cur;
    bind_slot *slot;
    uint64_t gen;
    uint64_t hash;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || request == NULL || out == NULL) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.put.args", LVMPS_BINDING_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->record_generation != 0u || request->content_hash != 0u ||
        request->issued_at_ns != 0u ||
        (request->flags & LV_BINDING_FLAG_REVOKED) != 0u) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.put.request",
                       LVMPS_BINDING_DETAIL_ARGS);
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.put.clock", LVMPS_BINDING_DETAIL_ARGS);
    }
    rec = *request;
    rec.issued_at_ns = now.ns;
    if (rec.expires_at_ns != 0u && rec.boot_generation == 0u) {
        return sb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "binding.store.put.boot",
                       LVMPS_BINDING_DETAIL_CORRUPT);
    }

    if (pthread_mutex_lock(&st->lock) != 0) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.put.lock", LVMPS_BINDING_DETAIL_ARGS);
    }
    cur = find_current_locked(st, rec.kind, &rec.key);
    if (cur != NULL) {
        /* Identical active content is idempotent (same generation, no new
         * history entry). */
        lv_binding_record probe = rec;
        uint64_t probe_hash;
        probe.record_generation = cur->rec.record_generation;
        probe.issued_at_ns = cur->rec.issued_at_ns;
        probe.content_hash = 0u;
        probe_hash = lvmps_binding_content_hash(&probe);
        if (probe_hash != 0u && probe_hash == cur->rec.content_hash &&
            (cur->rec.flags & LV_BINDING_FLAG_REVOKED) == 0u) {
            *out = cur->rec;
            pthread_mutex_unlock(&st->lock);
            return LV_OK;
        }
        gen = cur->rec.record_generation + 1u;
    } else {
        gen = 1u;
    }
    rec.record_generation = gen;
    rec.content_hash = 0u;
    err = lvmps_binding_validate(&rec, &now, &val, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED ||
        (rec.flags & LV_BINDING_FLAG_REVOKED) != 0u) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                       "binding.store.put.revoked", LVMPS_BINDING_DETAIL_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                       "binding.store.put.expired", LVMPS_BINDING_DETAIL_EXPIRED);
    }
    hash = lvmps_binding_content_hash(&rec);
    if (hash == 0u) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "binding.store.put.hash", LVMPS_BINDING_DETAIL_CORRUPT);
    }
    rec.content_hash = hash;
    slot = free_slot_locked(st);
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "binding.store.put.full", LVMPS_BINDING_DETAIL_CAPACITY);
    }
    slot_copy_into(slot, &rec);
    *out = slot->rec;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_binding_store_get(lv_binding_store *st, uint32_t kind,
                               const lv_binding_key *key, uint64_t generation,
                               lv_binding_record *out, lv_diag *diag) {
    bind_slot *slot;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || key == NULL || out == NULL) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.get.args", LVMPS_BINDING_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    err = lvmps_binding_key_check(kind, key, diag);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.get.lock", LVMPS_BINDING_DETAIL_ARGS);
    }
    slot = generation == 0u ? find_current_locked(st, kind, key)
                            : find_exact_locked(st, kind, key, generation);
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "binding.store.get.absent", LVMPS_BINDING_DETAIL_ABSENT);
    }
    *out = slot->rec;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_binding_store_revoke(lv_binding_store *st, uint32_t kind,
                                  const lv_binding_key *key,
                                  uint64_t expected_generation,
                                  lv_binding_record *out, lv_diag *diag) {
    bind_slot *cur;
    bind_slot *slot;
    lv_binding_record rec;
    lv_binding_validation val;
    lv_mono_time now;
    uint64_t hash;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
    if (st == NULL || key == NULL) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.revoke.args", LVMPS_BINDING_DETAIL_ARGS);
    }
    err = lvmps_binding_key_check(kind, key, diag);
    if (err != LV_OK) {
        return err;
    }
    if (lvmps_clock_mono(&now) != LV_OK) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.revoke.clock", LVMPS_BINDING_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.revoke.lock", LVMPS_BINDING_DETAIL_ARGS);
    }
    cur = find_current_locked(st, kind, key);
    if (cur == NULL) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                       "binding.store.revoke.absent", LVMPS_BINDING_DETAIL_ABSENT);
    }
    if (expected_generation != 0u &&
        cur->rec.record_generation != expected_generation) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_CONSTRAINT_CHANGED, LV_REASON_BINDING_STALE,
                       "binding.store.revoke.cas", LVMPS_BINDING_DETAIL_GENERATION);
    }
    if ((cur->rec.flags & LV_BINDING_FLAG_REVOKED) != 0u) {
        if (out != NULL) {
            *out = cur->rec;
        }
        pthread_mutex_unlock(&st->lock);
        return LV_OK; /* idempotent: terminal revocation */
    }
    rec = cur->rec;
    rec.flags |= LV_BINDING_FLAG_REVOKED;
    rec.record_generation = cur->rec.record_generation + 1u;
    rec.issued_at_ns = now.ns;
    rec.content_hash = 0u;
    err = lvmps_binding_validate(&rec, &now, &val, diag);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return err;
    }
    hash = lvmps_binding_content_hash(&rec);
    if (hash == 0u) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "binding.store.revoke.hash",
                       LVMPS_BINDING_DETAIL_CORRUPT);
    }
    rec.content_hash = hash;
    slot = free_slot_locked(st);
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return sb_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "binding.store.revoke.full", LVMPS_BINDING_DETAIL_CAPACITY);
    }
    slot_copy_into(slot, &rec);
    if (out != NULL) {
        *out = slot->rec;
    }
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_binding_store_list(lv_binding_store *st, uint32_t kind,
                                const lv_binding_key *filter,
                                lv_binding_record *out, size_t cap,
                                size_t *out_count, lv_diag *diag) {
    uint32_t i;
    size_t total = 0u;
    size_t written = 0u;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out_count == NULL || (out == NULL && cap != 0u)) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.list.args", LVMPS_BINDING_DETAIL_ARGS);
    }
    *out_count = 0u;
    if (filter != NULL) {
        err = lvmps_binding_key_check(kind, filter, diag);
        if (err != LV_OK) {
            return err;
        }
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return sb_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                       "binding.store.list.lock", LVMPS_BINDING_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_BINDING_INTERNAL_MAX_RECORDS; ++i) {
        bind_slot *s = &st->slots[i];
        bind_slot *cur;
        if (!s->used || s->rec.kind != kind) {
            continue;
        }
        cur = find_current_locked(st, kind, &s->rec.key);
        if (cur != s) {
            continue; /* only the current generation is listed */
        }
        if (filter != NULL && !lvmps_binding_key_equal(filter, &s->rec.key)) {
            continue;
        }
        if (written < cap && out != NULL) {
            out[written] = s->rec;
            out[written].struct_size = (uint32_t)sizeof(out[written]);
            written++;
        }
        total++;
    }
    pthread_mutex_unlock(&st->lock);
    *out_count = total;
    if (written < total) {
        return sb_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                       "binding.store.list.capacity",
                       LVMPS_BINDING_DETAIL_CAPACITY);
    }
    return LV_OK;
}

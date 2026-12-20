/* lv-MPS v1.11 mode service: grant records, authority, lifecycle, stats (M4).
 *
 * Implements kernel/modes.h ops except cell_add/cell_mode/cross_check/gate hook
 * (modes_boundary.c). See internal/modes/modes_internal.h for the host API and
 * modes_priv.h for the internal contract.
 *
 * Key invariants:
 *   - Restricted is the default; a missing MODE_GRANT never upgrades.
 *   - A ModeGrant record is only ever LV_MODE_UNRESTRICTED; every generation
 *     is kept (append-only) and the newest generation for a logical key is
 *     current. Revocation appends a new REVOKED generation (old history is
 *     never rewritten).
 *   - Authority is re-validated on grant_issue and cell_add: kernel path
 *     (KERNEL_MATERIAL + KERNEL_PATH), domain owner (root Cell of the domain or
 *     per-instance registered owner), assembly (per-instance registration), or
 *     the domain-bound user authorization plugin (AuthBinding hash + non-empty
 *     owner basis + provider CAP_MODE_GRANT + ALLOW/LEGAL decision). Checker /
 *     type plugins are rejected distinctly; self-grants are rejected; a
 *     restricted parent never produces a derived or parent-issued child grant.
 *   - grant_check/cell_mode/hook validate the stored record (hash/fields/
 *     state/expiry/revocation), the Cell mode tag and lifecycle blocks; they
 *     do not re-run authority registries or user plugins (the gate hook is
 *     bounded/allocation-free/syscall-free and never calls a user plugin).
 */
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/modes.h>
#include <lvmps/kernel/plugin.h>

#include "../../internal/assembly/assembly_lookup.h"
#include "../../internal/modes/modes_internal.h"
#include "../../internal/protocol/service_registry.h"
#include "modes_priv.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ small helpers */

bool modes_cell_id_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

bool modes_cell_id_zero(lv_cell_id a) {
    return a.realm == 0u && a.instance == 0u && a.generation == 0u;
}

bool modes_mode_known(uint32_t mode) {
    return mode == (uint32_t)LV_MODE_RESTRICTED ||
           mode == (uint32_t)LV_MODE_UNRESTRICTED;
}

bool modes_key_valid(const lv_binding_key *key) {
    if (key == NULL || key->reserved != 0u || key->reserved2 != 0u) {
        return false;
    }
    switch (key->scope) {
    case (uint32_t)LV_BINDING_SCOPE_DOMAIN:
        /* domain 0 is the kernel-realm root domain and is valid only with a
         * KERNEL_MATERIAL grant (enforced by precheck/validate). */
        return key->realm != 0u && key->instance == 0u &&
               modes_cell_id_zero(key->cell) && key->component_id_hash == 0u &&
               key->component_version == 0u;
    case (uint32_t)LV_BINDING_SCOPE_CELL:
        return key->realm != 0u && lvmps_cell_id_valid(key->cell) &&
               key->realm == key->cell.realm && key->instance == 0u &&
               key->component_id_hash == 0u && key->component_version == 0u;
    case (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT:
        return key->realm != 0u && key->instance == 0u &&
               modes_cell_id_zero(key->cell) && key->component_id_hash != 0u &&
               key->component_version != 0u;
    default:
        return false;
    }
}

static bool modes_key_equal(const lv_binding_key *a, const lv_binding_key *b) {
    return a->scope == b->scope && a->realm == b->realm &&
           a->domain == b->domain && modes_cell_id_eq(a->cell, b->cell) &&
           a->instance == b->instance &&
           a->component_id_hash == b->component_id_hash &&
           a->component_version == b->component_version &&
           a->reserved == b->reserved && a->reserved2 == b->reserved2;
}

lv_err modes_cell_context(lv_mode_state *st, const lv_cell_id *cell,
                          lv_cell_info *out_info, lv_cell_id *out_root) {
    lv_cell_info info;
    lv_cell_id cur;
    uint32_t depth;

    if (st == NULL || cell == NULL || !lvmps_cell_id_valid(*cell)) {
        return LV_E_INTERNAL;
    }
    cur = *cell;
    for (depth = 0u; depth <= LVMPS_MODES_MAX_DEPTH; ++depth) {
        lv_err err = lvmps_cell_core_get(st->cells, &cur, &info);
        if (err != LV_OK) {
            return err;
        }
        if (depth == 0u && out_info != NULL) {
            *out_info = info;
        }
        if (modes_cell_id_zero(info.parent)) {
            if (out_root != NULL) {
                *out_root = cur;
            }
            return LV_OK;
        }
        cur = info.parent;
    }
    return LV_E_INTERNAL;
}

bool modes_root_recorded_domain(lv_mode_state *st, const lv_cell_id *root,
                                uint64_t *out_domain) {
    uint32_t i;
    bool found = false;
    if (st == NULL || root == NULL) {
        return false;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return false;
    }
    for (i = 0u; i < LVMPS_MODES_MAX_DOMAINS; ++i) {
        const modes_domain_slot *d = &st->domains[i];
        if (d->used != 0u && modes_cell_id_eq(d->root, *root)) {
            if (out_domain != NULL) {
                *out_domain = d->domain;
            }
            found = true;
            break;
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
    return found;
}

uint64_t modes_root_owned_domain(lv_mode_state *st, const lv_cell_id *root) {
    uint64_t recorded = 0u;
    if (root == NULL) {
        return 0u;
    }
    if (modes_root_recorded_domain(st, root, &recorded)) {
        return recorded;
    }
    return root->instance;
}

uint64_t modes_cell_domain(lv_mode_state *st, const lv_cell_id *cell,
                           const lv_cell_id *root) {
    uint64_t recorded = 0u;
    if (cell == NULL || root == NULL) {
        return 0u;
    }
    if (modes_root_recorded_domain(st, root, &recorded)) {
        return recorded;
    }
    if (modes_cell_id_eq(*cell, *root)) {
        return 0u;
    }
    return root->instance;
}

/* ------------------------------------------------------------- lifecycle */

static uint32_t modes_life_rank(uint32_t state) {
    switch (state) {
    case MODES_LIFE_STOPPED:
        return 1u;
    case MODES_LIFE_CLOSED:
        return 2u;
    case MODES_LIFE_STALE:
        return 3u;
    case MODES_LIFE_FAILED:
        return 4u;
    case MODES_LIFE_DESTROYED:
        return 5u;
    default:
        return 0u;
    }
}

void modes_lifecycle_error(uint32_t life_state, lv_err *out_err,
                           lv_reason *out_reason, const char **out_detail) {
    lv_err err = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    const char *detail = NULL;

    switch (life_state) {
    case MODES_LIFE_STOPPED:
    case MODES_LIFE_CLOSED:
        err = LV_E_DRAINING;
        reason = LV_REASON_NOT_READY;
        detail = LVMPS_MODE_DETAIL_GRANT_REVOKED;
        break;
    case MODES_LIFE_STALE:
        err = LV_E_OUT_OF_SCOPE;
        reason = LV_REASON_MODE_VIOLATION;
        detail = LVMPS_MODE_DETAIL_GRANT_REVOKED;
        break;
    case MODES_LIFE_FAILED:
    case MODES_LIFE_DESTROYED:
        err = LV_E_DESTROYED;
        reason = LV_REASON_NOT_READY;
        detail = LVMPS_MODE_DETAIL_GRANT_REVOKED;
        break;
    default:
        break;
    }
    if (out_err != NULL) {
        *out_err = err;
    }
    if (out_reason != NULL) {
        *out_reason = reason;
    }
    if (out_detail != NULL) {
        *out_detail = detail;
    }
}

uint32_t modes_lifecycle_state_locked(lv_mode_state *st,
                                      const lv_cell_id *cell) {
    uint32_t i;
    for (i = 0u; i < LVMPS_MODES_MAX_LIFECYCLE; ++i) {
        const modes_lifecycle_slot *s = &st->lifecycle[i];
        if (atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                 memory_order_acquire) != 0u &&
            atomic_load_explicit((_Atomic uint64_t *)&s->realm,
                                 memory_order_relaxed) == cell->realm &&
            atomic_load_explicit((_Atomic uint64_t *)&s->instance,
                                 memory_order_relaxed) == cell->instance &&
            atomic_load_explicit((_Atomic uint64_t *)&s->generation,
                                 memory_order_relaxed) == cell->generation) {
            return atomic_load_explicit((_Atomic uint32_t *)&s->state,
                                        memory_order_relaxed);
        }
    }
    return MODES_LIFE_NONE;
}

uint32_t modes_lifecycle_state_fast(lv_mode_state *st, const lv_cell_id *cell) {
    uint32_t attempt;
    for (attempt = 0u; attempt < LVMPS_MODES_SNAPSHOT_RETRIES; ++attempt) {
        uint32_t i;
        bool retry = false;
        for (i = 0u; i < LVMPS_MODES_MAX_LIFECYCLE; ++i) {
            const modes_lifecycle_slot *s = &st->lifecycle[i];
            uint32_t seq1 = atomic_load_explicit((_Atomic uint32_t *)&s->seq,
                                                 memory_order_acquire);
            uint32_t used;
            uint64_t realm;
            uint64_t instance;
            uint64_t generation;
            uint32_t state;
            uint32_t seq2;
            if ((seq1 & 1u) != 0u) {
                retry = true;
                break;
            }
            used = atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                        memory_order_relaxed);
            realm = atomic_load_explicit((_Atomic uint64_t *)&s->realm,
                                         memory_order_relaxed);
            instance = atomic_load_explicit((_Atomic uint64_t *)&s->instance,
                                            memory_order_relaxed);
            generation =
                atomic_load_explicit((_Atomic uint64_t *)&s->generation,
                                     memory_order_relaxed);
            state = atomic_load_explicit((_Atomic uint32_t *)&s->state,
                                         memory_order_relaxed);
            seq2 = atomic_load_explicit((_Atomic uint32_t *)&s->seq,
                                        memory_order_acquire);
            if (seq1 != seq2) {
                retry = true;
                break;
            }
            if (used != 0u && realm == cell->realm &&
                instance == cell->instance && generation == cell->generation) {
                return state;
            }
        }
        if (!retry) {
            return MODES_LIFE_NONE;
        }
    }
    /* A torn table that never settles fails closed (never "not blocked"). */
    return MODES_LIFE_STALE;
}

void modes_lifecycle_apply(lv_mode_state *st, const lv_cell_id *cell,
                           uint32_t state) {
    uint32_t i;
    uint32_t slot_idx = LVMPS_MODES_MAX_LIFECYCLE;
    const uint32_t new_rank = modes_life_rank(state);

    if (pthread_mutex_lock(&st->lock) != 0) {
        return;
    }
    for (i = 0u; i < LVMPS_MODES_MAX_LIFECYCLE; ++i) {
        modes_lifecycle_slot *s = &st->lifecycle[i];
        if (atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                 memory_order_relaxed) != 0u) {
            if (atomic_load_explicit((_Atomic uint64_t *)&s->realm,
                                     memory_order_relaxed) == cell->realm &&
                atomic_load_explicit((_Atomic uint64_t *)&s->instance,
                                     memory_order_relaxed) == cell->instance &&
                atomic_load_explicit((_Atomic uint64_t *)&s->generation,
                                     memory_order_relaxed) ==
                    cell->generation) {
                slot_idx = i;
                break;
            }
        } else if (slot_idx == LVMPS_MODES_MAX_LIFECYCLE) {
            slot_idx = i;
        }
    }
    if (slot_idx < LVMPS_MODES_MAX_LIFECYCLE) {
        modes_lifecycle_slot *s = &st->lifecycle[slot_idx];
        uint32_t seq = atomic_load_explicit((_Atomic uint32_t *)&s->seq,
                                            memory_order_relaxed);
        uint32_t old = atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                            memory_order_relaxed) != 0u
                           ? atomic_load_explicit((_Atomic uint32_t *)&s->state,
                                                  memory_order_relaxed)
                           : MODES_LIFE_NONE;
        if (atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                 memory_order_relaxed) == 0u ||
            new_rank > modes_life_rank(old)) {
            atomic_store_explicit((_Atomic uint32_t *)&s->seq, seq + 1u,
                                  memory_order_relaxed);
            atomic_store_explicit((_Atomic uint32_t *)&s->used, 1u,
                                  memory_order_relaxed);
            atomic_store_explicit((_Atomic uint64_t *)&s->realm, cell->realm,
                                  memory_order_relaxed);
            atomic_store_explicit((_Atomic uint64_t *)&s->instance,
                                  cell->instance, memory_order_relaxed);
            atomic_store_explicit((_Atomic uint64_t *)&s->generation,
                                  cell->generation, memory_order_relaxed);
            atomic_store_explicit((_Atomic uint32_t *)&s->state,
                                  new_rank > modes_life_rank(old) ? state : old,
                                  memory_order_relaxed);
            atomic_store_explicit((_Atomic uint32_t *)&s->seq, seq + 2u,
                                  memory_order_release);
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
}

/* ------------------------------------------------------- record deep copy */

static bool modes_rec_deep_copy(lv_binding_record *dst, uint8_t *proof,
                                uint8_t *cond, const lv_binding_record *src) {
    *dst = *src;
    dst->u.mode.authority_proof.data = NULL;
    dst->u.mode.conditions.ptr = NULL;
    if (src->kind != (uint32_t)LV_BINDING_KIND_MODE_GRANT) {
        return false;
    }
    if (src->u.mode.authority_proof.len > 0u) {
        if (src->u.mode.authority_proof.data == NULL ||
            src->u.mode.authority_proof.len > LVMPS_MODES_MAX_PROOF) {
            return false;
        }
        memcpy(proof, src->u.mode.authority_proof.data,
               src->u.mode.authority_proof.len);
        dst->u.mode.authority_proof.data = proof;
    }
    if (src->u.mode.conditions.len > 0u) {
        if (src->u.mode.conditions.ptr == NULL ||
            src->u.mode.conditions.len > LVMPS_MODES_MAX_COND) {
            return false;
        }
        memcpy(cond, src->u.mode.conditions.ptr, src->u.mode.conditions.len);
        dst->u.mode.conditions.ptr = cond;
    }
    return true;
}

static void modes_copy_from_copy(lv_binding_record *out,
                                 const modes_record_copy *copy) {
    *out = copy->rec;
    if (copy->rec.u.mode.authority_proof.len > 0u) {
        out->u.mode.authority_proof.data = copy->proof;
    } else {
        out->u.mode.authority_proof.data = NULL;
    }
    if (copy->rec.u.mode.conditions.len > 0u) {
        out->u.mode.conditions.ptr = copy->cond;
    } else {
        out->u.mode.conditions.ptr = NULL;
    }
}

/* Content equality of two grant records, ignoring generation/issued_at/hash
 * and the REVOKED flag (both callers compare active content). */
static bool modes_grant_content_equal(const lv_binding_record *a,
                                      const lv_binding_record *b) {
    const lv_mode_grant_payload *ma = &a->u.mode;
    const lv_mode_grant_payload *mb = &b->u.mode;
    if (a->kind != b->kind || a->record_version != b->record_version ||
        (a->flags & ~(uint32_t)LV_BINDING_FLAG_REVOKED) !=
            (b->flags & ~(uint32_t)LV_BINDING_FLAG_REVOKED) ||
        !modes_key_equal(&a->key, &b->key) ||
        a->expires_at_ns != b->expires_at_ns ||
        a->boot_generation != b->boot_generation ||
        ma->mode != mb->mode || ma->authority != mb->authority ||
        ma->scope_flags != mb->scope_flags ||
        ma->subject_relation != mb->subject_relation ||
        ma->grantor_id_hash != mb->grantor_id_hash ||
        !modes_cell_id_eq(ma->grantor_cell, mb->grantor_cell) ||
        ma->authority_binding_hash != mb->authority_binding_hash ||
        ma->parent_grant_generation != mb->parent_grant_generation ||
        ma->conditions_codec != mb->conditions_codec ||
        ma->conditions.len != mb->conditions.len ||
        ma->authority_proof.len != mb->authority_proof.len ||
        ma->authority_proof.kind != mb->authority_proof.kind ||
        ma->authority_proof.version != mb->authority_proof.version) {
        return false;
    }
    if (ma->conditions.len > 0u &&
        memcmp(ma->conditions.ptr, mb->conditions.ptr,
               ma->conditions.len) != 0) {
        return false;
    }
    if (ma->authority_proof.len > 0u &&
        memcmp(ma->authority_proof.data, mb->authority_proof.data,
               ma->authority_proof.len) != 0) {
        return false;
    }
    return true;
}

/* ----------------------------------------------------------- grant slots */

static void modes_slot_publish(modes_grant_slot *s,
                               const lv_binding_record *rec) {
    uint32_t seq = atomic_load_explicit((_Atomic uint32_t *)&s->seq,
                                        memory_order_relaxed);
    atomic_store_explicit((_Atomic uint32_t *)&s->seq, seq + 1u,
                          memory_order_relaxed);
    atomic_store_explicit((_Atomic uint32_t *)&s->f_scope, rec->key.scope,
                          memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_realm, rec->key.realm,
                          memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_domain, rec->key.domain,
                          memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_cell_realm,
                          rec->key.cell.realm, memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_cell_instance,
                          rec->key.cell.instance, memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_cell_generation,
                          rec->key.cell.generation, memory_order_relaxed);
    atomic_store_explicit((_Atomic uint32_t *)&s->f_flags, rec->flags,
                          memory_order_relaxed);
    atomic_store_explicit((_Atomic uint32_t *)&s->f_mode, rec->u.mode.mode,
                          memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_generation,
                          rec->record_generation, memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_expires_ns,
                          rec->expires_at_ns, memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_boot_generation,
                          rec->boot_generation, memory_order_relaxed);
    atomic_store_explicit((_Atomic uint64_t *)&s->f_content_hash,
                          rec->content_hash, memory_order_relaxed);
    atomic_store_explicit((_Atomic uint32_t *)&s->used, 1u,
                          memory_order_relaxed);
    atomic_store_explicit((_Atomic uint32_t *)&s->seq, seq + 2u,
                          memory_order_release);
}

bool modes_grant_current_exact_locked(lv_mode_state *st,
                                      const lv_binding_key *key, uint32_t *idx) {
    uint32_t i;
    uint32_t best = LVMPS_MODES_MAX_GRANTS;
    uint64_t best_gen = 0u;

    for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
        const modes_grant_slot *s = &st->grants[i];
        if (atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                 memory_order_relaxed) == 0u) {
            continue;
        }
        if (!modes_key_equal(&s->rec.key, key)) {
            continue;
        }
        if (s->rec.record_generation >= best_gen) {
            best_gen = s->rec.record_generation;
            best = i;
        }
    }
    if (best == LVMPS_MODES_MAX_GRANTS) {
        return false;
    }
    if (idx != NULL) {
        *idx = best;
    }
    return true;
}

void modes_grant_copy_locked(lv_mode_state *st, uint32_t idx,
                             modes_record_copy *out) {
    memset(out, 0, sizeof(*out));
    if (idx >= LVMPS_MODES_MAX_GRANTS ||
        atomic_load_explicit((_Atomic uint32_t *)&st->grants[idx].used,
                             memory_order_relaxed) == 0u) {
        return;
    }
    (void)modes_rec_deep_copy(&out->rec, out->proof, out->cond,
                              &st->grants[idx].rec);
}

bool modes_grant_lookup_exact_copy(lv_mode_state *st, const lv_binding_key *key,
                                   modes_record_copy *out) {
    uint32_t idx = 0u;
    bool found;

    if (pthread_mutex_lock(&st->lock) != 0) {
        return false;
    }
    found = modes_grant_current_exact_locked(st, key, &idx);
    if (found) {
        modes_grant_copy_locked(st, idx, out);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return found;
}

bool modes_grant_lookup_cell_copy(lv_mode_state *st, const lv_cell_id *cell,
                                  uint64_t domain, modes_record_copy *out,
                                  uint32_t *out_scope) {
    uint32_t i;
    uint32_t best_exact = LVMPS_MODES_MAX_GRANTS;
    uint32_t best_zero = LVMPS_MODES_MAX_GRANTS;
    uint64_t gen_exact = 0u;
    uint64_t gen_zero = 0u;
    uint32_t best_domain = LVMPS_MODES_MAX_GRANTS;
    uint64_t gen_domain = 0u;
    uint32_t chosen = LVMPS_MODES_MAX_GRANTS;

    if (pthread_mutex_lock(&st->lock) != 0) {
        return false;
    }
    for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
        const modes_grant_slot *s = &st->grants[i];
        const lv_binding_key *k;
        if (atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                 memory_order_relaxed) == 0u) {
            continue;
        }
        k = &s->rec.key;
        if (k->scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
            k->realm == cell->realm && modes_cell_id_eq(k->cell, *cell)) {
            if (k->domain == domain) {
                if (s->rec.record_generation >= gen_exact) {
                    gen_exact = s->rec.record_generation;
                    best_exact = i;
                }
            } else if (k->domain == 0u) {
                if (s->rec.record_generation >= gen_zero) {
                    gen_zero = s->rec.record_generation;
                    best_zero = i;
                }
            }
        } else if (k->scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
                   k->realm == cell->realm && k->domain == domain) {
            if (s->rec.record_generation >= gen_domain) {
                gen_domain = s->rec.record_generation;
                best_domain = i;
            }
        }
    }
    if (best_exact != LVMPS_MODES_MAX_GRANTS) {
        chosen = best_exact;
        if (out_scope != NULL) {
            *out_scope = (uint32_t)LV_BINDING_SCOPE_CELL;
        }
    } else if (best_zero != LVMPS_MODES_MAX_GRANTS) {
        chosen = best_zero;
        if (out_scope != NULL) {
            *out_scope = (uint32_t)LV_BINDING_SCOPE_CELL;
        }
    } else if (best_domain != LVMPS_MODES_MAX_GRANTS) {
        chosen = best_domain;
        if (out_scope != NULL) {
            *out_scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
        }
    }
    if (chosen != LVMPS_MODES_MAX_GRANTS) {
        modes_grant_copy_locked(st, chosen, out);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return chosen != LVMPS_MODES_MAX_GRANTS;
}

void modes_fast_grant_reset(modes_fast_grant *out) {
    memset(out, 0, sizeof(*out));
    out->state = (uint32_t)LV_BINDING_STATE_ABSENT;
}

void modes_fast_cell_grant(lv_mode_state *st, const lv_cell_id *cell,
                           const lv_cell_id *root, uint64_t domain,
                           modes_fast_grant *out) {
    uint32_t attempt;
    modes_fast_grant best_exact;
    modes_fast_grant best_zero;
    modes_fast_grant best_domain;
    bool have_exact = false;
    bool have_zero = false;
    bool have_domain = false;
    lv_mono_time now;

    modes_fast_grant_reset(out);
    memset(&best_exact, 0, sizeof(best_exact));
    memset(&best_zero, 0, sizeof(best_zero));
    memset(&best_domain, 0, sizeof(best_domain));
    if (modes_now(&now) != LV_OK) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        return;
    }
    (void)root;

    for (attempt = 0u; attempt < LVMPS_MODES_SNAPSHOT_RETRIES; ++attempt) {
        uint32_t i;
        bool retry = false;
        have_exact = false;
        have_zero = false;
        have_domain = false;
        for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
            const modes_grant_slot *s = &st->grants[i];
            uint32_t seq1 = atomic_load_explicit((_Atomic uint32_t *)&s->seq,
                                                 memory_order_acquire);
            uint32_t used;
            uint32_t scope;
            uint64_t realm;
            uint64_t kdomain;
            uint64_t crealm;
            uint64_t cinst;
            uint64_t cgen;
            uint64_t generation;
            uint32_t seq2;
            modes_fast_grant g;

            if ((seq1 & 1u) != 0u) {
                retry = true;
                break;
            }
            used = atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                        memory_order_relaxed);
            scope = atomic_load_explicit((_Atomic uint32_t *)&s->f_scope,
                                         memory_order_relaxed);
            realm = atomic_load_explicit((_Atomic uint64_t *)&s->f_realm,
                                         memory_order_relaxed);
            kdomain = atomic_load_explicit((_Atomic uint64_t *)&s->f_domain,
                                           memory_order_relaxed);
            crealm = atomic_load_explicit((_Atomic uint64_t *)&s->f_cell_realm,
                                          memory_order_relaxed);
            cinst = atomic_load_explicit((_Atomic uint64_t *)&s->f_cell_instance,
                                         memory_order_relaxed);
            cgen = atomic_load_explicit(
                (_Atomic uint64_t *)&s->f_cell_generation,
                memory_order_relaxed);
            generation = atomic_load_explicit(
                (_Atomic uint64_t *)&s->f_generation, memory_order_relaxed);
            seq2 = atomic_load_explicit((_Atomic uint32_t *)&s->seq,
                                        memory_order_acquire);
            if (seq1 != seq2) {
                retry = true;
                break;
            }
            if (used == 0u) {
                continue;
            }
            g.state = (uint32_t)LV_BINDING_STATE_ACTIVE;
            g.mode = atomic_load_explicit((_Atomic uint32_t *)&s->f_mode,
                                          memory_order_relaxed);
            g.key_scope = scope;
            g.flags = atomic_load_explicit((_Atomic uint32_t *)&s->f_flags,
                                           memory_order_relaxed);
            g.generation = generation;
            g.content_hash = atomic_load_explicit(
                (_Atomic uint64_t *)&s->f_content_hash, memory_order_relaxed);
            g.expires_ns = atomic_load_explicit(
                (_Atomic uint64_t *)&s->f_expires_ns, memory_order_relaxed);
            g.boot_generation = atomic_load_explicit(
                (_Atomic uint64_t *)&s->f_boot_generation,
                memory_order_relaxed);
            g.key_domain = kdomain;
            g.key_cell.realm = crealm;
            g.key_cell.instance = cinst;
            g.key_cell.generation = cgen;
            if (scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
                realm == cell->realm && crealm == cell->realm &&
                cinst == cell->instance && cgen == cell->generation) {
                if (kdomain == domain) {
                    if (!have_exact || generation >= best_exact.generation) {
                        best_exact = g;
                        have_exact = true;
                    }
                } else if (kdomain == 0u) {
                    if (!have_zero || generation >= best_zero.generation) {
                        best_zero = g;
                        have_zero = true;
                    }
                }
            } else if (scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
                       realm == cell->realm && kdomain == domain) {
                if (!have_domain || generation >= best_domain.generation) {
                    best_domain = g;
                    have_domain = true;
                }
            }
        }
        if (!retry) {
            break;
        }
    }
    if (attempt >= LVMPS_MODES_SNAPSHOT_RETRIES) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        return;
    }
    if (have_exact) {
        *out = best_exact;
    } else if (have_zero) {
        *out = best_zero;
    } else if (have_domain) {
        *out = best_domain;
    } else {
        return;
    }
    if ((out->flags & (uint32_t)LV_BINDING_FLAG_REVOKED) != 0u) {
        out->state = (uint32_t)LV_BINDING_STATE_REVOKED;
    } else if (out->expires_ns != 0u &&
               (out->boot_generation != now.boot_generation ||
                now.ns >= out->expires_ns)) {
        out->state = (uint32_t)LV_BINDING_STATE_EXPIRED;
    } else {
        out->state = (uint32_t)LV_BINDING_STATE_ACTIVE;
    }
}

/* ---------------------------------------------------- authority registry */

static bool modes_authority_lookup(lv_mode_state *st, uint32_t kind,
                                   uint64_t realm, uint64_t domain,
                                   uint64_t id_hash, modes_authority_slot *out) {
    uint32_t i;
    bool found = false;

    if (pthread_mutex_lock(&st->lock) != 0) {
        return false;
    }
    for (i = 0u; i < LVMPS_MODES_MAX_AUTHORITIES; ++i) {
        const modes_authority_slot *a = &st->authorities[i];
        if (a->used != 0u && a->kind == kind && a->realm == realm &&
            a->domain == domain && a->authority_id_hash == id_hash) {
            if (out != NULL) {
                *out = *a;
            }
            found = true;
            break;
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
    return found;
}

static void modes_authority_prune_cell(lv_mode_state *st,
                                       const lv_cell_id *cell) {
    uint32_t i;
    if (pthread_mutex_lock(&st->lock) != 0) {
        return;
    }
    for (i = 0u; i < LVMPS_MODES_MAX_AUTHORITIES; ++i) {
        modes_authority_slot *a = &st->authorities[i];
        if (a->used != 0u && !modes_cell_id_zero(a->authority_cell) &&
            modes_cell_id_eq(a->authority_cell, *cell)) {
            memset(a, 0, sizeof(*a));
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
}

lv_err lvmps_mode_service_register_authority(void *state,
                                             const lv_mode_authority_record *rec,
                                             lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)state;
    uint32_t i;
    uint32_t free_idx = LVMPS_MODES_MAX_AUTHORITIES;
    uint32_t match_idx = LVMPS_MODES_MAX_AUTHORITIES;

    if (!modes_state_usable(st) || rec == NULL) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.register_authority", LVMPS_MODE_DETAIL_ARGS);
    }
    if (rec->struct_size != (uint32_t)sizeof(*rec) || rec->reserved != 0u ||
        (rec->kind != (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY &&
         rec->kind != (uint32_t)LV_MODE_AUTHORITY_KIND_DOMAIN_OWNER) ||
        rec->realm == 0u || rec->authority_id_hash == 0u ||
        (!modes_cell_id_zero(rec->authority_cell) &&
         !lvmps_cell_id_valid(rec->authority_cell)) ||
        rec->evidence.len > 4096u ||
        (rec->evidence.len > 0u && rec->evidence.data == NULL)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.register_authority", LVMPS_MODE_DETAIL_ARGS);
    }
    if (rec->boot_generation != st->boot_generation) {
        return modes_fail(diag, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_BINDING_STALE,
                          "lvmps_mode.register_authority",
                          LVMPS_BINDING_DETAIL_GENERATION);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.register_authority", LVMPS_MODE_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_MODES_MAX_AUTHORITIES; ++i) {
        modes_authority_slot *a = &st->authorities[i];
        if (a->used != 0u && a->kind == rec->kind && a->realm == rec->realm &&
            a->domain == rec->domain &&
            a->authority_id_hash == rec->authority_id_hash) {
            match_idx = i;
            break;
        }
        if (a->used == 0u && free_idx == LVMPS_MODES_MAX_AUTHORITIES) {
            free_idx = i;
        }
    }
    if (match_idx == LVMPS_MODES_MAX_AUTHORITIES &&
        free_idx == LVMPS_MODES_MAX_AUTHORITIES) {
        (void)pthread_mutex_unlock(&st->lock);
        return modes_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          "lvmps_mode.register_authority",
                          LVMPS_MODE_DETAIL_CAPACITY);
    }
    {
        modes_authority_slot *a = &st->authorities[match_idx !=
                                                        LVMPS_MODES_MAX_AUTHORITIES
                                                    ? match_idx
                                                    : free_idx];
        memset(a, 0, sizeof(*a));
        a->used = 1u;
        a->kind = rec->kind;
        a->boot_generation = rec->boot_generation;
        a->realm = rec->realm;
        a->domain = rec->domain;
        a->authority_id_hash = rec->authority_id_hash;
        a->authority_cell = rec->authority_cell;
        a->evidence_len = (uint64_t)rec->evidence.len;
        a->evidence_digest = rec->evidence.digest;
    }
    (void)pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

lv_err lvmps_mode_service_unregister_authority(void *state, uint32_t kind,
                                               uint64_t realm, uint64_t domain,
                                               uint64_t authority_id_hash,
                                               lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)state;
    uint32_t i;
    bool removed = false;

    if (!modes_state_usable(st) || realm == 0u || authority_id_hash == 0u ||
        (kind != (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY &&
         kind != (uint32_t)LV_MODE_AUTHORITY_KIND_DOMAIN_OWNER)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.unregister_authority",
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.unregister_authority",
                          LVMPS_MODE_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_MODES_MAX_AUTHORITIES; ++i) {
        modes_authority_slot *a = &st->authorities[i];
        if (a->used != 0u && a->kind == kind && a->realm == realm &&
            a->domain == domain && a->authority_id_hash == authority_id_hash) {
            memset(a, 0, sizeof(*a));
            removed = true;
            break;
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
    if (!removed) {
        return modes_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "lvmps_mode.unregister_authority",
                          LVMPS_BINDING_DETAIL_ABSENT);
    }
    return LV_OK;
}

lv_err lvmps_mode_service_clear_authorities(void *state, lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)state;
    if (!modes_state_usable(st)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.clear_authorities",
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.clear_authorities",
                          LVMPS_MODE_DETAIL_ARGS);
    }
    memset(st->authorities, 0, sizeof(st->authorities));
    (void)pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

/* -------------------------------------------------------- authority check */

static lv_err modes_deny(lv_mode_state *st, _Atomic uint64_t *counter,
                         lv_diag *diag, lv_err err, lv_reason reason,
                         const char *location, const char *detail) {
    if (counter != NULL) {
        (void)atomic_fetch_add_explicit(counter, 1u, memory_order_relaxed);
    }
    return modes_fail(diag, err, reason, location, detail);
}

static bool modes_cell_live(const lv_cell_info *info) {
    return info->state == (uint32_t)LV_CELL_READY ||
           info->state == (uint32_t)LV_CELL_RUNNING;
}

/* Verify the governing grant generation of a parent/grantor Cell. */
static bool modes_cell_grant_generation_matches(lv_mode_state *st,
                                                const lv_cell_id *cell,
                                                const lv_mono_time *now,
                                                uint64_t generation) {
    lv_cell_info info;
    lv_cell_id root;
    modes_record_copy copy;
    lv_binding_validation val;
    uint64_t domain;

    if (modes_cell_context(st, cell, &info, &root) != LV_OK) {
        return false;
    }
    domain = modes_cell_domain(st, cell, &root);
    if (!modes_grant_lookup_cell_copy(st, cell, domain, &copy, NULL)) {
        return false;
    }
    if (copy.rec.record_generation != generation) {
        return false;
    }
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    if (lvmps_binding_validate(&copy.rec, now, &val, NULL) != LV_OK ||
        val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
        return false;
    }
    return true;
}

lv_err modes_authority_validate(lv_mode_state *st,
                                const lv_binding_record *rec,
                                const lv_mono_time *now, bool child_add,
                                bool parent_known, const lv_cell_info *parent,
                                const lv_cell_id *parent_id,
                                uint64_t subject_domain, bool call_provider,
                                lv_diag *diag) {
    const lv_mode_grant_payload *mp = &rec->u.mode;
    const lv_binding_key *key = &rec->key;
    const char *loc = "lvmps_mode.authority";

    if (mp->parent_grant_generation != 0u) {
        lv_cell_info pinfo;
        lv_cell_id pid;
        bool known = false;
        if (parent_known && parent != NULL && parent_id != NULL) {
            pinfo = *parent;
            pid = *parent_id;
            known = true;
        } else if (child_add) {
            return modes_deny(st, &st->restricted_parent_denied, diag,
                              LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_RESTRICTED_PARENT);
        } else if (lvmps_cell_id_valid(mp->grantor_cell)) {
            if (modes_cell_context(st, &mp->grantor_cell, &pinfo, NULL) ==
                LV_OK) {
                pid = mp->grantor_cell;
                known = true;
            }
        }
        if (known) {
            bool gen_ok = false;
            if (pinfo.mode == (uint32_t)LV_MODE_UNRESTRICTED) {
                gen_ok = modes_cell_grant_generation_matches(
                    st, &pid, now, mp->parent_grant_generation);
                /* A DOMAIN-scope derived grant shares the parent's logical key:
                 * once stored, the parent's current generation IS this derived
                 * record's generation. Accept that as the derivation link at
                 * creation time (the parent's pre-issue generation was
                 * parent_grant_generation). */
                if (!gen_ok && child_add &&
                    key->scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
                    rec->record_generation != 0u) {
                    gen_ok = modes_cell_grant_generation_matches(
                        st, &pid, now, rec->record_generation);
                }
            }
            if (!gen_ok) {
                return modes_deny(st, &st->restricted_parent_denied, diag,
                                  LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                                  loc, LVMPS_MODE_DETAIL_RESTRICTED_PARENT);
            }
        } else {
            return modes_deny(st, &st->restricted_parent_denied, diag,
                              LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_RESTRICTED_PARENT);
        }
    }
    if (parent_known && parent != NULL && parent_id != NULL &&
        lvmps_cell_id_valid(mp->grantor_cell) &&
        modes_cell_id_eq(mp->grantor_cell, *parent_id) &&
        parent->mode == (uint32_t)LV_MODE_RESTRICTED) {
        return modes_deny(st, &st->restricted_parent_denied, diag,
                          LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION, loc,
                          LVMPS_MODE_DETAIL_RESTRICTED_PARENT);
    }

    /* Self-grant: grantor is the subject cell/component, or declared/derived
     * relation bits say SELF/INSTALLED/BOUND for a domain auth plugin. */
    if (key->scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
        lvmps_cell_id_valid(mp->grantor_cell) &&
        modes_cell_id_eq(mp->grantor_cell, key->cell)) {
        return modes_deny(st, &st->self_grants_denied, diag, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_SELF_GRANT);
    }
    if (key->scope == (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT &&
        mp->grantor_id_hash == key->component_id_hash) {
        return modes_deny(st, &st->self_grants_denied, diag, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_SELF_GRANT);
    }
    if ((mp->subject_relation & (uint32_t)LV_MODE_SUBJECT_REL_SELF) != 0u) {
        return modes_deny(st, &st->self_grants_denied, diag, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_SELF_GRANT);
    }

    switch (mp->authority) {
    case (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH:
        if ((rec->flags & (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) == 0u) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
        }
        return LV_OK;
    case (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER: {
        modes_authority_slot as;
        if ((rec->flags & (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED);
        }
        if (subject_domain != 0u &&
            modes_authority_lookup(st,
                                   (uint32_t)LV_MODE_AUTHORITY_KIND_DOMAIN_OWNER,
                                   key->realm, subject_domain,
                                   mp->grantor_id_hash, &as)) {
            if (!modes_cell_id_zero(as.authority_cell)) {
                lv_cell_info ainfo;
                if (!modes_cell_id_eq(as.authority_cell, mp->grantor_cell)) {
                    return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                                      LV_REASON_OWNER_MISMATCH, loc,
                                      LVMPS_MODE_DETAIL_OWNER_BASIS);
                }
                if (modes_cell_context(st, &as.authority_cell, &ainfo,
                                       NULL) != LV_OK ||
                    !modes_cell_live(&ainfo)) {
                    return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                                      LV_REASON_MODE_VIOLATION, loc,
                                      LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
                }
            }
            return LV_OK;
        }
        if (subject_domain == 0u ||
            !lvmps_cell_id_valid(mp->grantor_cell)) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
        }
        {
            lv_cell_info ginfo;
            lv_cell_id groot;
            lv_cell_id croot;
            if (modes_cell_context(st, &mp->grantor_cell, &ginfo, &groot) !=
                    LV_OK ||
                !modes_cell_id_eq(groot, mp->grantor_cell) ||
                key->realm != mp->grantor_cell.realm ||
                modes_root_owned_domain(st, &mp->grantor_cell) !=
                    subject_domain ||
                !modes_cell_live(&ginfo)) {
                return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MODE_VIOLATION, loc,
                                  LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
            }
            if (key->scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
                (modes_cell_context(st, &key->cell, NULL, &croot) != LV_OK ||
                 !modes_cell_id_eq(croot, mp->grantor_cell))) {
                return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MODE_VIOLATION, loc,
                                  LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
            }
        }
        return LV_OK;
    }
    case (uint32_t)LV_BINDING_AUTHORITY_ASSEMBLY: {
        modes_authority_slot as;
        if ((rec->flags & (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED);
        }
        if (!modes_authority_lookup(st,
                                    (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY,
                                    key->realm, subject_domain,
                                    mp->grantor_id_hash, &as)) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
        }
        if (!modes_cell_id_zero(as.authority_cell)) {
            lv_cell_info ainfo;
            if (!modes_cell_id_eq(as.authority_cell, mp->grantor_cell)) {
                return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_OWNER_MISMATCH, loc,
                                  LVMPS_MODE_DETAIL_OWNER_BASIS);
            }
            if (modes_cell_context(st, &as.authority_cell, &ainfo, NULL) !=
                    LV_OK ||
                !modes_cell_live(&ainfo)) {
                return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MODE_VIOLATION, loc,
                                  LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
            }
        }
        return LV_OK;
    }
    case (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN: {
        lv_binding_record binding;
        lv_auth_mode_grant_facts facts;
        lv_auth_result res;
        lv_diag bdiag;
        lv_err berr;
        uint64_t rel;
        if ((rec->flags & (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED);
        }
        if (key->scope == (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
        }
        if ((mp->subject_relation &
             ((uint32_t)LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR |
              (uint32_t)LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR)) != 0u) {
            return modes_deny(st, &st->self_grants_denied, diag,
                              LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, loc,
                              LVMPS_MODE_DETAIL_SELF_GRANT);
        }
        if (!st->has_host || st->host.resolve_auth_binding == NULL) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED);
        }
        memset(&binding, 0, sizeof(binding));
        lvmps_diag_clear(&bdiag);
        berr = st->host.resolve_auth_binding(st->host.ctx, key->realm,
                                             subject_domain, &binding, &bdiag);
        if (berr != LV_OK) {
            if (berr == LV_E_TYPE_MISMATCH) {
                return modes_deny(st, NULL, diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH, loc,
                                  LVMPS_MODE_DETAIL_GRANT_CORRUPT);
            }
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED);
        }
        if (binding.struct_size != (uint32_t)sizeof(binding) ||
            binding.kind != (uint32_t)LV_BINDING_KIND_AUTH_BINDING ||
            binding.key.scope != (uint32_t)LV_BINDING_SCOPE_DOMAIN ||
            binding.key.realm != key->realm ||
            binding.key.domain != subject_domain ||
            binding.u.auth.auth_kind !=
                (uint32_t)LV_BINDING_AUTH_USER_PLUGIN ||
            (binding.u.auth.provider_caps &
             (uint32_t)LV_AUTH_M4_CAP_MODE_GRANT) == 0u) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED);
        }
        if (mp->grantor_id_hash != binding.u.auth.provider_id_hash ||
            mp->authority_binding_hash == 0u ||
            mp->authority_binding_hash != binding.content_hash) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OWNER_MISMATCH, loc,
                              LVMPS_MODE_DETAIL_OWNER_BASIS);
        }
        if (mp->authority_proof.len == 0u ||
            mp->authority_proof.data == NULL) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OWNER_MISMATCH, loc,
                              LVMPS_MODE_DETAIL_OWNER_BASIS);
        }
        rel = mp->subject_relation;
        if (st->host.subject_relation != NULL) {
            uint64_t hrel = 0u;
            lv_diag hdiag;
            lvmps_diag_clear(&hdiag);
            berr = st->host.subject_relation(st->host.ctx, rec, &hrel, &hdiag);
            if (berr != LV_OK) {
                return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MODE_VIOLATION, loc,
                                  LVMPS_MODE_DETAIL_OWNER_BASIS);
            }
            rel |= hrel;
        }
        if ((rel & ((uint32_t)LV_MODE_SUBJECT_REL_SELF |
                    (uint32_t)LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR |
                    (uint32_t)LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR)) != 0u) {
            return modes_deny(st, &st->self_grants_denied, diag,
                              LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, loc,
                              LVMPS_MODE_DETAIL_SELF_GRANT);
        }
        if (!call_provider) {
            return LV_OK;
        }
        if (st->host.authorize_mode_grant == NULL) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED);
        }
        memset(&facts, 0, sizeof(facts));
        facts.struct_size = (uint32_t)sizeof(facts);
        facts.flags = 0u;
        facts.requested_mode = mp->mode;
        facts.scope_flags = mp->scope_flags;
        facts.subject_realm = key->realm;
        facts.subject_domain = subject_domain;
        facts.subject_cell =
            key->scope == (uint32_t)LV_BINDING_SCOPE_CELL ? key->cell
                                                           : (lv_cell_id){0u, 0u, 0u};
        facts.parent_cell =
            parent_known && parent_id != NULL ? *parent_id
                                              : (lv_cell_id){0u, 0u, 0u};
        facts.parent_mode = parent_known && parent != NULL ? parent->mode : 0u;
        facts.subject_is_grantor =
            (key->scope == (uint32_t)LV_BINDING_SCOPE_CELL &&
             lvmps_cell_id_valid(mp->grantor_cell) &&
             modes_cell_id_eq(mp->grantor_cell, key->cell))
                ? 1u
                : 0u;
        facts.parent_grant_generation = mp->parent_grant_generation;
        facts.subject_relation = rel;
        facts.expires_at.ns = rec->expires_at_ns;
        facts.expires_at.boot_generation = rec->boot_generation;
        facts.policy_version = 0u;
        facts.reserved = 0u;
        memset(&res, 0, sizeof(res));
        res.verdict = LV_TRI_UNDECIDABLE;
        res.status = LV_E_INTERNAL;
        berr = st->host.authorize_mode_grant(st->host.ctx, &binding, rec,
                                             &facts, &res, &bdiag);
        if (berr != LV_OK) {
            if (berr == LV_E_TYPE_MISMATCH) {
                return modes_deny(st, NULL, diag, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH, loc,
                                  LVMPS_MODE_DETAIL_GRANT_CORRUPT);
            }
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED);
        }
        if (res.verdict != LV_TRI_LEGAL || res.status != LV_OK ||
            res.policy_version != facts.policy_version) {
            return modes_deny(st, NULL, diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED);
        }
        return LV_OK;
    }
    default:
        return modes_deny(st, NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          loc, LVMPS_MODE_DETAIL_ARGS);
    }
}

/* ------------------------------------------- L0-M4-09 binding revalidation */

/* Resolve the domain (realm, domain) governing a DOMAIN_AUTH_PLUGIN grant. */
static bool modes_grant_domain_for_binding(lv_mode_state *st,
                                           const lv_binding_record *rec,
                                           uint64_t *out_realm,
                                           uint64_t *out_domain) {
    if (rec->key.scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN) {
        *out_realm = rec->key.realm;
        *out_domain = rec->key.domain;
        return true;
    }
    if (rec->key.scope == (uint32_t)LV_BINDING_SCOPE_CELL) {
        lv_cell_id root;
        if (modes_cell_context(st, &rec->key.cell, NULL, &root) != LV_OK) {
            return false;
        }
        *out_realm = rec->key.realm;
        *out_domain = modes_cell_domain(st, &rec->key.cell, &root);
        return true;
    }
    return false;
}

bool modes_plugin_binding_valid(lv_mode_state *st,
                                const lv_binding_record *rec, lv_diag *diag) {
    lv_binding_record binding;
    lv_diag bdiag;
    lv_err err;
    uint64_t realm = 0u;
    uint64_t domain = 0u;

    (void)diag;
    if (rec == NULL) {
        return false;
    }
    if (rec->u.mode.authority !=
        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
        return true;
    }
    if (rec->u.mode.authority_proof.len == 0u ||
        rec->u.mode.authority_proof.data == NULL ||
        rec->u.mode.authority_binding_hash == 0u) {
        return false;
    }
    if (!st->has_host || st->host.resolve_auth_binding == NULL) {
        return false;
    }
    if (!modes_grant_domain_for_binding(st, rec, &realm, &domain)) {
        return false;
    }
    memset(&binding, 0, sizeof(binding));
    lvmps_diag_clear(&bdiag);
    err = st->host.resolve_auth_binding(st->host.ctx, realm, domain, &binding,
                                        &bdiag);
    if (err != LV_OK) {
        return false;
    }
    if (binding.struct_size != (uint32_t)sizeof(binding) ||
        binding.kind != (uint32_t)LV_BINDING_KIND_AUTH_BINDING ||
        binding.key.scope != (uint32_t)LV_BINDING_SCOPE_DOMAIN ||
        binding.key.realm != realm || binding.key.domain != domain ||
        binding.u.auth.auth_kind != (uint32_t)LV_BINDING_AUTH_USER_PLUGIN ||
        (binding.u.auth.provider_caps &
         (uint32_t)LV_AUTH_M4_CAP_MODE_GRANT) == 0u ||
        binding.content_hash == 0u ||
        binding.content_hash != rec->u.mode.authority_binding_hash ||
        binding.u.auth.provider_id_hash != rec->u.mode.grantor_id_hash) {
        return false;
    }
    return true;
}

/* Append a REVOKED generation for the current slot idx (caller holds lock). */
static bool modes_invalidate_current_locked(lv_mode_state *st, uint32_t idx,
                                            const lv_mono_time *now) {
    uint32_t free_idx = LVMPS_MODES_MAX_GRANTS;
    uint32_t i;
    modes_grant_slot *slot;
    lv_binding_record next;

    if (idx >= LVMPS_MODES_MAX_GRANTS ||
        atomic_load_explicit((_Atomic uint32_t *)&st->grants[idx].used,
                             memory_order_relaxed) == 0u ||
        (st->grants[idx].rec.flags &
         (uint32_t)LV_BINDING_FLAG_REVOKED) != 0u) {
        return false;
    }
    for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
        if (atomic_load_explicit((_Atomic uint32_t *)&st->grants[i].used,
                                 memory_order_relaxed) == 0u) {
            free_idx = i;
            break;
        }
    }
    if (free_idx == LVMPS_MODES_MAX_GRANTS) {
        return false;
    }
    next = st->grants[idx].rec;
    next.record_generation = next.record_generation + 1u;
    next.flags |= (uint32_t)LV_BINDING_FLAG_REVOKED;
    next.issued_at_ns = now->ns;
    next.content_hash = 0u;
    slot = &st->grants[free_idx];
    memset(slot, 0, sizeof(*slot));
    if (!modes_rec_deep_copy(&slot->rec, slot->proof, slot->cond, &next)) {
        memset(slot, 0, sizeof(*slot));
        return false;
    }
    slot->rec.struct_size = (uint32_t)sizeof(slot->rec);
    slot->rec.content_hash = lvmps_binding_content_hash(&slot->rec);
    if (slot->rec.content_hash == 0u) {
        memset(slot, 0, sizeof(*slot));
        return false;
    }
    modes_slot_publish(slot, &slot->rec);
    (void)atomic_fetch_add_explicit(&st->grants_revoked, 1u,
                                    memory_order_relaxed);
    return true;
}

static bool modes_append_invalidation(lv_mode_state *st,
                                      const lv_binding_key *key,
                                      uint64_t expected_generation,
                                      const lv_mono_time *now) {
    uint32_t idx = 0u;
    bool done = false;
    if (pthread_mutex_lock(&st->lock) != 0) {
        return false;
    }
    if (modes_grant_current_exact_locked(st, key, &idx) &&
        st->grants[idx].rec.record_generation == expected_generation) {
        done = modes_invalidate_current_locked(st, idx, now);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return done;
}

bool modes_revalidate_one(lv_mode_state *st, const lv_binding_key *key,
                          uint64_t expected_generation, bool *out_invalidated,
                          lv_diag *diag) {
    modes_record_copy copy;
    lv_binding_validation val;
    lv_mono_time now;
    bool invalid;

    if (out_invalidated != NULL) {
        *out_invalidated = false;
    }
    if (st == NULL || key == NULL) {
        return false;
    }
    memset(&copy, 0, sizeof(copy));
    if (!modes_grant_lookup_exact_copy(st, key, &copy)) {
        return false;
    }
    if (copy.rec.record_generation != expected_generation) {
        return false;
    }
    if (copy.rec.u.mode.authority !=
            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN ||
        (copy.rec.flags & (uint32_t)LV_BINDING_FLAG_REVOKED) != 0u) {
        return true;
    }
    if (modes_now(&now) != LV_OK) {
        return true;
    }
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    if (lvmps_binding_validate(&copy.rec, &now, &val, NULL) != LV_OK ||
        val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
        return true; /* already inactive/expired/revoked: nothing to invalidate */
    }
    invalid = !modes_plugin_binding_valid(st, &copy.rec, diag);
    if (invalid) {
        (void)modes_append_invalidation(st, key, expected_generation, &now);
    }
    if (out_invalidated != NULL) {
        *out_invalidated = invalid;
    }
    return true;
}

lv_err modes_revalidate_all_bindings(lv_mode_state *st, lv_diag *diag) {
    uint32_t i;

    if (!modes_state_usable(st)) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
        modes_record_copy copy;
        lv_binding_validation val;
        lv_mono_time now;
        uint32_t curidx = 0u;
        bool current = false;

        memset(&copy, 0, sizeof(copy));
        if (pthread_mutex_lock(&st->lock) != 0) {
            return LV_E_INTERNAL;
        }
        if (atomic_load_explicit((_Atomic uint32_t *)&st->grants[i].used,
                                 memory_order_relaxed) != 0u &&
            st->grants[i].rec.u.mode.authority ==
                (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN &&
            (st->grants[i].rec.flags &
             (uint32_t)LV_BINDING_FLAG_REVOKED) == 0u &&
            modes_grant_current_exact_locked(st, &st->grants[i].rec.key,
                                             &curidx) &&
            curidx == i) {
            current = true;
            modes_grant_copy_locked(st, i, &copy);
        }
        (void)pthread_mutex_unlock(&st->lock);
        if (!current) {
            continue;
        }
        if (modes_now(&now) != LV_OK) {
            continue;
        }
        memset(&val, 0, sizeof(val));
        val.struct_size = (uint32_t)sizeof(val);
        if (lvmps_binding_validate(&copy.rec, &now, &val, NULL) != LV_OK ||
            val.state != (uint32_t)LV_BINDING_STATE_ACTIVE) {
            continue;
        }
        if (!modes_plugin_binding_valid(st, &copy.rec, diag)) {
            (void)modes_append_invalidation(st, &copy.rec.key,
                                            copy.rec.record_generation, &now);
        }
    }
    return LV_OK;
}

lv_err lvmps_mode_service_revalidate_bindings(void *state, lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)state;
    if (!modes_state_usable(st)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "lvmps_mode.revalidate_bindings",
                          LVMPS_MODE_DETAIL_ARGS);
    }
    return modes_revalidate_all_bindings(st, diag);
}

/* ------------------------------------------------------- grant operations */

static lv_err modes_grant_precheck(lv_mode_state *st,
                                   const lv_binding_record *request,
                                   lv_diag *diag) {
    const lv_mode_grant_payload *mp = &request->u.mode;
    const char *loc = "lvmps_mode.grant_issue";

    if (mp->mode == (uint32_t)LV_MODE_RESTRICTED) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_RESTRICTED_NOT_GRANTED);
    }
    if (mp->mode != (uint32_t)LV_MODE_UNRESTRICTED) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    switch (mp->authority) {
    case (uint32_t)LV_BINDING_AUTHORITY_CHECKER_PLUGIN:
    case (uint32_t)LV_BINDING_AUTHORITY_TYPE_PLUGIN:
        return modes_deny(st, &st->plugin_declares_denied, diag,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_PLUGIN_DECLARES);
    case (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH:
        if (request->key.scope ==
            (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT) {
            if ((request->flags &
                 (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) == 0u) {
                return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MODE_VIOLATION, loc,
                                  LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED);
            }
        } else if ((request->flags &
                    (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) == 0u) {
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
        }
        break;
    case (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER:
    case (uint32_t)LV_BINDING_AUTHORITY_ASSEMBLY:
    case (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN:
        if (request->key.scope ==
            (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT) {
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED);
        }
        if ((request->flags &
             (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u) {
            return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_MODE_VIOLATION, loc,
                              LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED);
        }
        break;
    default:
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if ((request->flags &
         ~((uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL |
           (uint32_t)LV_BINDING_FLAG_REVOKED)) != 0u ||
        (request->flags & (uint32_t)LV_BINDING_FLAG_REVOKED) != 0u) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (request->key.scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN &&
        request->key.domain == 0u &&
        (request->flags & (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) == 0u) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (mp->grantor_id_hash == 0u) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if ((mp->subject_relation &
         ~((uint32_t)LV_MODE_SUBJECT_REL_SELF |
           (uint32_t)LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR |
           (uint32_t)LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR)) != 0u) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if ((mp->subject_relation & (uint32_t)LV_MODE_SUBJECT_REL_SELF) != 0u) {
        return modes_deny(st, &st->self_grants_denied, diag, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_SELF_GRANT);
    }
    if (mp->authority ==
            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN &&
        (mp->subject_relation &
         ((uint32_t)LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR |
          (uint32_t)LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR)) != 0u) {
        return modes_deny(st, &st->self_grants_denied, diag, LV_E_OUT_OF_SCOPE,
                          LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_SELF_GRANT);
    }
    return LV_OK;
}

static lv_err modes_grant_issue(void *ctx, const lv_binding_record *request,
                                lv_binding_record *out, lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.grant_issue";
    lv_binding_record cand;
    lv_binding_validation val;
    lv_diag vdiag;
    lv_mono_time now;
    lv_err err;

    if (!modes_state_usable(st) || request == NULL || out == NULL) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->kind != (uint32_t)LV_BINDING_KIND_MODE_GRANT ||
        request->record_version != LVMPS_BINDING_RECORD_VERSION_V1 ||
        request->record_generation != 0u || request->content_hash != 0u ||
        !modes_key_valid(&request->key)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    err = modes_grant_precheck(st, request, diag);
    if (err != LV_OK) {
        return err;
    }
    if (modes_now(&now) != LV_OK) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    cand = *request;
    cand.record_generation = 1u;
    if (cand.issued_at_ns == 0u) {
        cand.issued_at_ns = now.ns;
    }
    if (cand.boot_generation == 0u) {
        cand.boot_generation = now.boot_generation;
    }
    cand.content_hash = 0u;
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    lvmps_diag_clear(&vdiag);
    err = lvmps_binding_validate(&cand, &now, &val, &vdiag);
    if (err != LV_OK) {
        if (vdiag.detail != NULL &&
            strncmp(vdiag.detail, "mode.", 5u) == 0) {
            return modes_fail(diag, err, vdiag.reason, loc, vdiag.detail);
        }
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_MODE_DETAIL_GRANT_CORRUPT);
    }

    /* External authority + restricted-parent validation. */
    {
        bool parent_known = false;
        lv_cell_info pinfo;
        lv_cell_id pid = {0u, 0u, 0u};
        uint64_t sdom = 0u;
        if (request->key.scope == (uint32_t)LV_BINDING_SCOPE_CELL) {
            lv_cell_info cinfo;
            lv_cell_id root;
            err = modes_cell_context(st, &request->key.cell, &cinfo, &root);
            if (err != LV_OK) {
                return modes_fail(diag, LV_E_STALE_HANDLE,
                                  LV_REASON_HANDLE_STALE, loc,
                                  LVMPS_MODE_DETAIL_CELL_UNKNOWN);
            }
            sdom = modes_cell_domain(st, &request->key.cell, &root);
            if (request->key.domain != 0u && request->key.domain != sdom) {
                return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MODE_VIOLATION, loc,
                                  LVMPS_MODE_DETAIL_GRANT_SCOPE);
            }
            if (!modes_cell_id_zero(cinfo.parent)) {
                parent_known = true;
                pid = cinfo.parent;
                if (modes_cell_context(st, &pid, &pinfo, NULL) != LV_OK) {
                    return modes_fail(diag, LV_E_STALE_HANDLE,
                                      LV_REASON_HANDLE_STALE, loc,
                                      LVMPS_MODE_DETAIL_CELL_UNKNOWN);
                }
            }
        } else {
            sdom = request->key.domain;
        }
        err = modes_authority_validate(st, &cand, &now, false, parent_known,
                                       parent_known ? &pinfo : NULL,
                                       parent_known ? &pid : NULL, sdom, true,
                                       diag);
        if (err != LV_OK) {
            return err;
        }
        /* L0-M4-09: a DOMAIN_AUTH_PLUGIN ModeGrant can never outlive the
         * AuthBinding that authorizes it. The fast gate hook cannot call the
         * auth host, so the grant's own expiry is clamped to the binding's
         * expiry at issuance (binding no expiry -> grant expiry unchanged;
         * binding expiry earlier -> grant expires with the binding and uses the
         * binding's boot generation as its time basis). */
        if (cand.u.mode.authority ==
            (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
            lv_binding_record binding;
            lv_diag bdiag;
            lv_err berr;
            memset(&binding, 0, sizeof(binding));
            lvmps_diag_clear(&bdiag);
            berr = st->has_host && st->host.resolve_auth_binding != NULL
                       ? st->host.resolve_auth_binding(st->host.ctx,
                                                       cand.key.realm, sdom,
                                                       &binding, &bdiag)
                       : LV_E_OUT_OF_SCOPE;
            if (berr != LV_OK) {
                return modes_fail(diag, LV_E_OUT_OF_SCOPE,
                                  LV_REASON_MODE_VIOLATION, loc,
                                  LVMPS_MODE_DETAIL_PLUGIN_UNSUPPORTED);
            }
            if (binding.expires_at_ns != 0u &&
                (cand.expires_at_ns == 0u ||
                 cand.expires_at_ns > binding.expires_at_ns)) {
                cand.expires_at_ns = binding.expires_at_ns;
                if (binding.boot_generation != 0u) {
                    cand.boot_generation = binding.boot_generation;
                }
            }
        }
    }

    /* Idempotent re-issue of identical active content (after authority has
     * been re-validated) returns the existing generation without superseding. */
    {
        modes_record_copy cur;
        lv_binding_validation cv;
        bool found;
        memset(&cur, 0, sizeof(cur));
        found = modes_grant_lookup_exact_copy(st, &cand.key, &cur);
        if (found) {
            memset(&cv, 0, sizeof(cv));
            cv.struct_size = (uint32_t)sizeof(cv);
            if ((cur.rec.flags & (uint32_t)LV_BINDING_FLAG_REVOKED) == 0u &&
                modes_grant_content_equal(&cur.rec, &cand) &&
                lvmps_binding_validate(&cur.rec, &now, &cv, NULL) == LV_OK &&
                cv.state == (uint32_t)LV_BINDING_STATE_ACTIVE) {
                *out = cur.rec;
                if (cur.rec.u.mode.authority_proof.len > 0u) {
                    out->u.mode.authority_proof.data = cur.proof;
                }
                if (cur.rec.u.mode.conditions.len > 0u) {
                    out->u.mode.conditions.ptr = cur.cond;
                }
                out->struct_size = (uint32_t)sizeof(*out);
                return LV_OK;
            }
        }
    }

    /* Append a new generation. */
    if (pthread_mutex_lock(&st->lock) != 0) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    {
        uint32_t curidx = 0u;
        uint32_t free_idx = LVMPS_MODES_MAX_GRANTS;
        uint32_t i;
        modes_grant_slot *slot;
        uint64_t newgen = 1u;
        if (modes_grant_current_exact_locked(st, &cand.key, &curidx)) {
            newgen = st->grants[curidx].rec.record_generation + 1u;
        }
        for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
            if (atomic_load_explicit((_Atomic uint32_t *)&st->grants[i].used,
                                     memory_order_relaxed) == 0u) {
                free_idx = i;
                break;
            }
        }
        if (free_idx == LVMPS_MODES_MAX_GRANTS) {
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, loc,
                              LVMPS_MODE_DETAIL_CAPACITY);
        }
        cand.record_generation = newgen;
        cand.content_hash = 0u;
        slot = &st->grants[free_idx];
        memset(slot, 0, sizeof(*slot));
        if (!modes_rec_deep_copy(&slot->rec, slot->proof, slot->cond, &cand)) {
            memset(slot, 0, sizeof(*slot));
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, loc,
                              LVMPS_MODE_DETAIL_GRANT_CORRUPT);
        }
        slot->rec.struct_size = (uint32_t)sizeof(slot->rec);
        slot->rec.content_hash = lvmps_binding_content_hash(&slot->rec);
        if (slot->rec.content_hash == 0u) {
            memset(slot, 0, sizeof(*slot));
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, loc,
                              LVMPS_MODE_DETAIL_GRANT_CORRUPT);
        }
        modes_slot_publish(slot, &slot->rec);
        (void)atomic_fetch_add_explicit(&st->grants_issued, 1u,
                                        memory_order_relaxed);
        *out = slot->rec;
        if (slot->rec.u.mode.authority_proof.len > 0u) {
            out->u.mode.authority_proof.data = slot->proof;
        }
        if (slot->rec.u.mode.conditions.len > 0u) {
            out->u.mode.conditions.ptr = slot->cond;
        }
        out->struct_size = (uint32_t)sizeof(*out);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err modes_grant_get(void *ctx, const lv_binding_key *key,
                              lv_binding_record *out, lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.grant_get";
    modes_record_copy copy;
    lv_binding_validation val;
    lv_mono_time now;
    bool found;

    if (!modes_state_usable(st) || key == NULL || out == NULL ||
        !modes_key_valid(key)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    if (modes_now(&now) != LV_OK) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    memset(&copy, 0, sizeof(copy));
    found = modes_grant_lookup_exact_copy(st, key, &copy);
    if (!found) {
        return modes_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, loc,
                          LVMPS_BINDING_DETAIL_ABSENT);
    }
    if (copy.rec.u.mode.authority ==
        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
        bool invalidated = false;
        (void)modes_revalidate_one(st, key, copy.rec.record_generation,
                                   &invalidated, NULL);
        if (invalidated) {
            memset(&copy, 0, sizeof(copy));
            if (!modes_grant_lookup_exact_copy(st, key, &copy)) {
                return modes_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                  loc, LVMPS_BINDING_DETAIL_ABSENT);
            }
        }
    }
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    if (lvmps_binding_validate(&copy.rec, &now, &val, NULL) != LV_OK) {
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_BINDING_DETAIL_CORRUPT);
    }
    modes_copy_from_copy(out, &copy);
    out->struct_size = (uint32_t)sizeof(*out);
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_BINDING_DETAIL_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        return modes_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                          loc, LVMPS_BINDING_DETAIL_EXPIRED);
    }
    return LV_OK;
}

static lv_err modes_revoke_authorized(lv_mode_state *st,
                                      const lv_binding_record *cur,
                                      const lv_binding_revoke_spec *spec,
                                      lv_diag *diag) {
    const char *loc = "lvmps_mode.grant_revoke";
    const lv_mode_grant_payload *mp = &cur->u.mode;
    uint64_t domain = 0u;
    bool have_domain = false;

    if (spec->revoker_id_hash == mp->grantor_id_hash) {
        return LV_OK;
    }
    if (!modes_cell_id_zero(spec->revoker_cell) &&
        !modes_cell_id_zero(mp->grantor_cell) &&
        modes_cell_id_eq(spec->revoker_cell, mp->grantor_cell)) {
        return LV_OK;
    }
    if (cur->key.scope == (uint32_t)LV_BINDING_SCOPE_DOMAIN) {
        domain = cur->key.domain;
        have_domain = true;
    } else if (cur->key.scope == (uint32_t)LV_BINDING_SCOPE_CELL) {
        lv_cell_id root;
        if (modes_cell_context(st, &cur->key.cell, NULL, &root) == LV_OK) {
            domain = modes_cell_domain(st, &cur->key.cell, &root);
            have_domain = true;
        }
    }
    if (cur->key.scope ==
            (uint32_t)LV_BINDING_SCOPE_KERNEL_COMPONENT ||
        (cur->flags & (uint32_t)LV_BINDING_FLAG_KERNEL_MATERIAL) != 0u) {
        if (spec->authority == (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH) {
            return LV_OK;
        }
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_KERNEL_PATH_REQUIRED);
    }
    switch (spec->authority) {
    case (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER: {
        modes_authority_slot as;
        lv_cell_info rinfo;
        if (!have_domain) {
            break;
        }
        if (modes_authority_lookup(st,
                                   (uint32_t)LV_MODE_AUTHORITY_KIND_DOMAIN_OWNER,
                                   cur->key.realm, domain,
                                   spec->revoker_id_hash, &as)) {
            if (modes_cell_id_zero(as.authority_cell) ||
                modes_cell_id_eq(as.authority_cell, spec->revoker_cell)) {
                return LV_OK;
            }
        }
        if (lvmps_cell_id_valid(spec->revoker_cell) &&
            modes_cell_context(st, &spec->revoker_cell, &rinfo, NULL) ==
                LV_OK) {
            lv_cell_id groot;
            if (modes_cell_context(st, &spec->revoker_cell, NULL, &groot) ==
                    LV_OK &&
                modes_cell_id_eq(groot, spec->revoker_cell) &&
                modes_cell_live(&rinfo) && domain != 0u &&
                spec->revoker_cell.realm == cur->key.realm &&
                modes_root_owned_domain(st, &spec->revoker_cell) == domain) {
                return LV_OK;
            }
        }
        break;
    }
    case (uint32_t)LV_BINDING_AUTHORITY_ASSEMBLY: {
        modes_authority_slot as;
        if (!have_domain) {
            break;
        }
        if (modes_authority_lookup(st,
                                   (uint32_t)LV_MODE_AUTHORITY_KIND_ASSEMBLY,
                                   cur->key.realm, domain,
                                   spec->revoker_id_hash, &as) &&
            (modes_cell_id_zero(as.authority_cell) ||
             modes_cell_id_eq(as.authority_cell, spec->revoker_cell))) {
            return LV_OK;
        }
        break;
    }
    case (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH:
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                          loc, LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
    case (uint32_t)LV_BINDING_AUTHORITY_CHECKER_PLUGIN:
    case (uint32_t)LV_BINDING_AUTHORITY_TYPE_PLUGIN:
        return modes_deny(st, &st->plugin_declares_denied, diag,
                          LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_PLUGIN_DECLARES);
    default:
        break;
    }
    return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OWNER_MISMATCH, loc,
                      LVMPS_MODE_DETAIL_USER_AUTHORITY_REQUIRED);
}

static lv_err modes_grant_revoke(void *ctx, const lv_binding_key *key,
                                 uint64_t expected_generation,
                                 const lv_binding_revoke_spec *spec,
                                 lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.grant_revoke";
    modes_record_copy cur;
    lv_mono_time now;
    lv_err err;
    bool found;

    if (!modes_state_usable(st) || key == NULL || spec == NULL ||
        !modes_key_valid(key)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->reserved != 0u || spec->revoker_id_hash == 0u ||
        (spec->authority != (uint32_t)LV_BINDING_AUTHORITY_KERNEL_PATH &&
         spec->authority != (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_OWNER &&
         spec->authority != (uint32_t)LV_BINDING_AUTHORITY_ASSEMBLY &&
         spec->authority !=
             (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN &&
         spec->authority != (uint32_t)LV_BINDING_AUTHORITY_CHECKER_PLUGIN &&
         spec->authority != (uint32_t)LV_BINDING_AUTHORITY_TYPE_PLUGIN)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (modes_now(&now) != LV_OK) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    memset(&cur, 0, sizeof(cur));
    found = modes_grant_lookup_exact_copy(st, key, &cur);
    if (!found) {
        return modes_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, loc,
                          LVMPS_BINDING_DETAIL_ABSENT);
    }
    if (expected_generation != 0u &&
        expected_generation != cur.rec.record_generation) {
        return modes_fail(diag, LV_E_CONSTRAINT_CHANGED,
                          LV_REASON_BINDING_STALE, loc,
                          LVMPS_BINDING_DETAIL_GENERATION);
    }
    if ((cur.rec.flags & (uint32_t)LV_BINDING_FLAG_REVOKED) != 0u) {
        return LV_OK; /* idempotent: terminal for this generation */
    }
    err = modes_revoke_authorized(st, &cur.rec, spec, diag);
    if (err != LV_OK) {
        return err;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    {
        uint32_t idx = 0u;
        uint32_t free_idx = LVMPS_MODES_MAX_GRANTS;
        uint32_t i;
        modes_grant_slot *slot;
        lv_binding_record next;
        if (!modes_grant_current_exact_locked(st, key, &idx)) {
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY, loc,
                              LVMPS_BINDING_DETAIL_ABSENT);
        }
        if (st->grants[idx].rec.record_generation !=
            cur.rec.record_generation) {
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_CONSTRAINT_CHANGED,
                              LV_REASON_BINDING_STALE, loc,
                              LVMPS_BINDING_DETAIL_GENERATION);
        }
        for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
            if (atomic_load_explicit((_Atomic uint32_t *)&st->grants[i].used,
                                     memory_order_relaxed) == 0u) {
                free_idx = i;
                break;
            }
        }
        if (free_idx == LVMPS_MODES_MAX_GRANTS) {
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY, loc,
                              LVMPS_MODE_DETAIL_CAPACITY);
        }
        next = st->grants[idx].rec;
        next.record_generation = next.record_generation + 1u;
        next.flags |= (uint32_t)LV_BINDING_FLAG_REVOKED;
        next.issued_at_ns = now.ns;
        next.content_hash = 0u;
        slot = &st->grants[free_idx];
        memset(slot, 0, sizeof(*slot));
        if (!modes_rec_deep_copy(&slot->rec, slot->proof, slot->cond, &next)) {
            memset(slot, 0, sizeof(*slot));
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, loc,
                              LVMPS_MODE_DETAIL_GRANT_CORRUPT);
        }
        slot->rec.struct_size = (uint32_t)sizeof(slot->rec);
        slot->rec.content_hash = lvmps_binding_content_hash(&slot->rec);
        if (slot->rec.content_hash == 0u) {
            memset(slot, 0, sizeof(*slot));
            (void)pthread_mutex_unlock(&st->lock);
            return modes_fail(diag, LV_E_TYPE_MISMATCH,
                              LV_REASON_TYPE_MISMATCH, loc,
                              LVMPS_MODE_DETAIL_GRANT_CORRUPT);
        }
        modes_slot_publish(slot, &slot->rec);
        (void)atomic_fetch_add_explicit(&st->grants_revoked, 1u,
                                        memory_order_relaxed);
    }
    (void)pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err modes_grant_check(void *ctx, const lv_binding_key *key,
                                const lv_mono_time *now_opt,
                                lv_mode_check_result *out, lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.grant_check";
    lv_mono_time now;
    modes_record_copy cur;
    lv_binding_validation val;
    bool found;

    if (!modes_state_usable(st) || key == NULL || out == NULL) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (out->struct_size != (uint32_t)sizeof(*out) || out->flags != 0u) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->state = (uint32_t)LV_BINDING_STATE_ABSENT;
    out->mode = (uint32_t)LV_MODE_RESTRICTED;
    if (!modes_key_valid(key)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (now_opt != NULL) {
        if (now_opt->boot_generation == 0u) {
            return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                              LVMPS_MODE_DETAIL_ARGS);
        }
        now = *now_opt;
    } else if (modes_now(&now) != LV_OK) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    (void)atomic_fetch_add_explicit(&st->checks, 1u, memory_order_relaxed);
    if (key->scope == (uint32_t)LV_BINDING_SCOPE_CELL) {
        return modes_cell_eval(st, &key->cell, &now, out, diag);
    }
    memset(&cur, 0, sizeof(cur));
    found = modes_grant_lookup_exact_copy(st, key, &cur);
    if (!found) {
        out->status = LV_OK;
        out->reason = LV_REASON_NONE;
        return LV_OK;
    }
    if (cur.rec.u.mode.authority ==
        (uint32_t)LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN) {
        bool invalidated = false;
        (void)modes_revalidate_one(st, key, cur.rec.record_generation,
                                   &invalidated, NULL);
        if (invalidated) {
            memset(&cur, 0, sizeof(cur));
            if (!modes_grant_lookup_exact_copy(st, key, &cur)) {
                out->status = LV_OK;
                out->reason = LV_REASON_NONE;
                return LV_OK;
            }
        }
    }
    out->grant_generation = cur.rec.record_generation;
    out->grant_content_hash = cur.rec.content_hash;
    memset(&val, 0, sizeof(val));
    val.struct_size = (uint32_t)sizeof(val);
    if (lvmps_binding_validate(&cur.rec, &now, &val, NULL) != LV_OK) {
        out->state = (uint32_t)LV_BINDING_STATE_CORRUPT;
        out->status = LV_E_TYPE_MISMATCH;
        out->reason = LV_REASON_TYPE_MISMATCH;
        return modes_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          loc, LVMPS_MODE_DETAIL_GRANT_CORRUPT);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_REVOKED) {
        out->state = (uint32_t)LV_BINDING_STATE_REVOKED;
        out->status = LV_E_OUT_OF_SCOPE;
        out->reason = LV_REASON_OUT_OF_SCOPE;
        return modes_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE, loc,
                          LVMPS_MODE_DETAIL_GRANT_REVOKED);
    }
    if (val.state == (uint32_t)LV_BINDING_STATE_EXPIRED) {
        (void)atomic_fetch_add_explicit(&st->grants_expired, 1u,
                                        memory_order_relaxed);
        out->state = (uint32_t)LV_BINDING_STATE_EXPIRED;
        out->status = LV_E_LEASE_EXPIRED;
        out->reason = LV_REASON_LEASE_EXPIRED;
        return modes_fail(diag, LV_E_LEASE_EXPIRED, LV_REASON_LEASE_EXPIRED,
                          loc, LVMPS_MODE_DETAIL_GRANT_EXPIRED);
    }
    out->state = (uint32_t)LV_BINDING_STATE_ACTIVE;
    out->mode = cur.rec.u.mode.mode;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    return LV_OK;
}

/* ------------------------------------------------------------ lifecycle op */

static lv_err modes_notify_lifecycle(void *ctx,
                                     const lv_binding_lifecycle_event *event,
                                     lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.notify_lifecycle";
    lv_cell_info info;
    lv_err err;

    if (!modes_state_usable(st) || event == NULL) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (event->struct_size != (uint32_t)sizeof(*event) ||
        event->reserved != 0u ||
        (event->flags & (uint32_t)LV_BINDING_LIFECYCLE_FLAG_RESERVED_MASK) !=
            0u ||
        !lvmps_cell_id_valid(event->cell)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    /* L0-M4-09: re-verify DOMAIN_AUTH_PLUGIN ModeGrants against the current
     * domain AuthBinding on every lifecycle notification. Invalidated grants
     * are revoked (new REVOKED generation); restoration never revives them. */
    (void)modes_revalidate_all_bindings(st, NULL);
    err = lvmps_cell_core_get(st->cells, &event->cell, &info);
    if (err != LV_OK) {
        return modes_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          loc, LVMPS_MODE_DETAIL_CELL_UNKNOWN);
    }
    switch (event->kind) {
    case (uint32_t)LV_BINDING_LIFECYCLE_STOP_REQUESTED:
        modes_lifecycle_apply(st, &event->cell, MODES_LIFE_STOPPED);
        break;
    case (uint32_t)LV_BINDING_LIFECYCLE_ADMISSION_CLOSED:
        modes_lifecycle_apply(st, &event->cell, MODES_LIFE_CLOSED);
        break;
    case (uint32_t)LV_BINDING_LIFECYCLE_OWNER_TRANSFERRED:
        if ((event->flags &
             ((uint32_t)LV_BINDING_LIFECYCLE_FLAG_NEW_GENERATION |
              (uint32_t)LV_BINDING_LIFECYCLE_FLAG_NEW_IMAGE)) != 0u) {
            modes_lifecycle_apply(st, &event->cell, MODES_LIFE_STALE);
        }
        /* SAME_GENERATION: mode tag/generation unchanged; a cell-scoped grant
         * remains bound to the same cell generation. Mode is not ownership. */
        break;
    case (uint32_t)LV_BINDING_LIFECYCLE_REAUTH_REQUIRED:
        modes_lifecycle_apply(st, &event->cell, MODES_LIFE_STALE);
        break;
    case (uint32_t)LV_BINDING_LIFECYCLE_END_TERMINAL:
        modes_lifecycle_apply(st, &event->cell, MODES_LIFE_CLOSED);
        break;
    case (uint32_t)LV_BINDING_LIFECYCLE_FAILED:
        modes_lifecycle_apply(st, &event->cell, MODES_LIFE_FAILED);
        break;
    case (uint32_t)LV_BINDING_LIFECYCLE_DESTROYED:
        modes_lifecycle_apply(st, &event->cell, MODES_LIFE_DESTROYED);
        modes_authority_prune_cell(st, &event->cell);
        break;
    default:
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    return LV_OK;
}

/* ------------------------------------------------------------------ stats */

static lv_err modes_stats(void *ctx, lv_mode_stats *out, lv_diag *diag) {
    lv_mode_state *st = (lv_mode_state *)ctx;
    const char *loc = "lvmps_mode.stats";
    lv_mono_time now;
    uint32_t active = 0u;
    uint32_t i;

    if (!modes_state_usable(st) || out == NULL ||
        out->struct_size != (uint32_t)sizeof(*out)) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (modes_now(&now) != LV_OK) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return modes_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL, loc,
                          LVMPS_MODE_DETAIL_ARGS);
    }
    for (i = 0u; i < LVMPS_MODES_MAX_GRANTS; ++i) {
        const modes_grant_slot *s = &st->grants[i];
        uint32_t j;
        bool current = true;
        lv_binding_validation val;
        if (atomic_load_explicit((_Atomic uint32_t *)&s->used,
                                 memory_order_relaxed) == 0u) {
            continue;
        }
        for (j = 0u; j < LVMPS_MODES_MAX_GRANTS; ++j) {
            const modes_grant_slot *o = &st->grants[j];
            if (j == i ||
                atomic_load_explicit((_Atomic uint32_t *)&o->used,
                                     memory_order_relaxed) == 0u) {
                continue;
            }
            if (modes_key_equal(&o->rec.key, &s->rec.key) &&
                o->rec.record_generation > s->rec.record_generation) {
                current = false;
                break;
            }
        }
        if (!current) {
            continue;
        }
        memset(&val, 0, sizeof(val));
        val.struct_size = (uint32_t)sizeof(val);
        if (lvmps_binding_validate(&s->rec, &now, &val, NULL) == LV_OK &&
            val.state == (uint32_t)LV_BINDING_STATE_ACTIVE) {
            active += 1u;
        }
    }
    (void)pthread_mutex_unlock(&st->lock);
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->active_grants = active;
    out->grants_issued = atomic_load_explicit(&st->grants_issued,
                                              memory_order_relaxed);
    out->grants_revoked = atomic_load_explicit(&st->grants_revoked,
                                               memory_order_relaxed);
    out->grants_expired = atomic_load_explicit(&st->grants_expired,
                                               memory_order_relaxed);
    out->self_grants_denied = atomic_load_explicit(&st->self_grants_denied,
                                                   memory_order_relaxed);
    out->plugin_declares_denied =
        atomic_load_explicit(&st->plugin_declares_denied,
                             memory_order_relaxed);
    out->restricted_parent_denied =
        atomic_load_explicit(&st->restricted_parent_denied,
                             memory_order_relaxed);
    out->cells_created_unrestricted =
        atomic_load_explicit(&st->cells_created_unrestricted,
                             memory_order_relaxed);
    out->checks = atomic_load_explicit(&st->checks, memory_order_relaxed);
    out->cross_denied = atomic_load_explicit(&st->cross_denied,
                                             memory_order_relaxed);
    out->capability_launder_denied =
        atomic_load_explicit(&st->capability_launder_denied,
                             memory_order_relaxed);
    return LV_OK;
}

/* ------------------------------------------------------ create / destroy */

lv_err lvmps_mode_service_notify_lifecycle(void *state,
                                           const lv_binding_lifecycle_event *ev,
                                           lv_diag *diag) {
    return modes_notify_lifecycle(state, ev, diag);
}

lv_err lvmps_mode_service_create(const lv_kernel_plugin_env *env,
                                 const lvmps_modes_auth_host *host,
                                 void **out_state,
                                 lv_mode_service_ops **out_ops) {
    lv_mode_state *st;
    modes_hook_token *token;
    lv_gate_hook hook;
    lv_diag hdiag;
    lv_err err;

    if (env == NULL || out_state == NULL || out_ops == NULL ||
        env->struct_size < (uint32_t)sizeof(*env) || env->cells == NULL ||
        env->gate == NULL || env->handles == NULL) {
        return LV_E_INTERNAL;
    }
    if (host != NULL && host->struct_size != (uint32_t)sizeof(*host)) {
        return LV_E_INTERNAL;
    }
    *out_state = NULL;
    *out_ops = NULL;
    st = (lv_mode_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_POOL_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->magic = LVMPS_MODES_MAGIC;
    st->boot_generation = lvmps_boot_generation();
    if (st->boot_generation == 0u) {
        (void)pthread_mutex_destroy(&st->lock);
        free(st);
        return LV_E_INTERNAL;
    }
    st->cells = env->cells;
    st->gate = env->gate;
    st->handles = env->handles;
    st->faults = env->faults;
    if (host != NULL) {
        st->host = *host;
        st->has_host = true;
    }
    token = (modes_hook_token *)calloc(1u, sizeof(*token));
    if (token == NULL) {
        (void)pthread_mutex_destroy(&st->lock);
        free(st);
        return LV_E_POOL_FULL;
    }
    atomic_store_explicit(&token->state, st, memory_order_release);
    st->hook_token = token;

    memset(&hook, 0, sizeof(hook));
    hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = (uint32_t)LV_GATE_HOOK_AUTH;
    hook.path_class = (uint32_t)LV_HOOK_PATH_FAST;
    hook.flags = 0u;
    hook.id = LVMPS_MODES_HOOK_ID;
    hook.id_hash = lvmps_fnv1a64(hook.id, strlen(hook.id));
    hook.version = LVMPS_MODES_HOOK_VERSION;
    hook.ctx = token;
    hook.evaluate = lvmps_mode_gate_evaluate;
    lvmps_diag_clear(&hdiag);
    err = lvmps_gate_add_hook(env->gate, &hook, &hdiag);
    if (err != LV_OK) {
        /* No gate can reference the token yet; clean it up. */
        atomic_store_explicit(&token->state, NULL, memory_order_release);
        free(token);
        (void)pthread_mutex_destroy(&st->lock);
        free(st);
        return err;
    }

    st->ops.api_version = LVMPS_MODE_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(st->ops);
    st->ops.ctx = st;
    st->ops.grant_issue = modes_grant_issue;
    st->ops.grant_get = modes_grant_get;
    st->ops.grant_revoke = modes_grant_revoke;
    st->ops.grant_check = modes_grant_check;
    st->ops.cell_add = modes_cell_add;
    st->ops.cell_mode = modes_cell_mode;
    st->ops.cross_check = modes_cross_check;
    st->ops.notify_lifecycle = modes_notify_lifecycle;
    st->ops.stats = modes_stats;
    atomic_store_explicit(&st->active, 1u, memory_order_release);
    err = lvmps_host_service_register((uint32_t)LV_HOST_SVC_MODES, &st->ops,
                                      env->arena, env->cells, env->gate);
    if (err != LV_OK) {
        atomic_store_explicit(&st->active, 0u, memory_order_release);
        atomic_store_explicit(&token->state, NULL, memory_order_release);
        (void)pthread_mutex_destroy(&st->lock);
        free(st);
        return err;
    }
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

lv_err lvmps_mode_service_destroy(void *state) {
    lv_mode_state *st = (lv_mode_state *)state;
    modes_hook_token *token;

    if (st == NULL || st->magic != LVMPS_MODES_MAGIC) {
        return LV_E_INTERNAL;
    }
    lvmps_host_service_unregister((uint32_t)LV_HOST_SVC_MODES, &st->ops);
    st->magic = 0u;
    (void)atomic_exchange_explicit(&st->active, 0u, memory_order_acq_rel);
    token = st->hook_token;
    if (token != NULL) {
        /* The token is intentionally retained: the gate has no remove-hook
         * operation and a stale hook observes state == NULL and fails closed
         * instead of dereferencing freed state. */
        atomic_store_explicit(&token->state, NULL, memory_order_release);
    }
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
    return LV_OK;
}

const lv_mode_service_ops *lvmps_mode_service_ops_for(const lv_arena *arena,
                                                      lv_cell_core *cells,
                                                      lv_gate *gate) {
    return (const lv_mode_service_ops *)lvmps_host_service_lookup(
        (uint32_t)LV_HOST_SVC_MODES, arena, cells, gate);
}

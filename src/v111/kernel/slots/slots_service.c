/* lv-MPS v1.11 kernel service: slots, stable proxy backends and leases (M3).
 *
 * Implements include/lvmps/kernel/slots.h. See slots_internal.h for the shared
 * state layout and the handover integration points. All operations serialise
 * on st->lock; no callbacks are invoked while the lock is held. Leases are
 * service-level in-flight references, not gate tickets and not permissions.
 */
#include <lvmps/kernel/slots.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/kernel/plugin.h>

#include "../../internal/slots/slots_internal.h"

#include <stdlib.h>
#include <string.h>

#define SLOTS_REGISTRY_MAX 16u

static pthread_mutex_t g_slots_registry_lock = PTHREAD_MUTEX_INITIALIZER;
static const lv_slots_ops *g_slots_registry[SLOTS_REGISTRY_MAX];

/* ------------------------------------------------------------- diagnostics */

static lv_err slots_fail(lv_diag *diag, lv_err err, lv_reason reason,
                         const char *location, const char *detail) {
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = LVMPS_SLOTS_COMPONENT;
        diag->component_version = 1u;
        diag->location = location;
        diag->detail = detail;
    }
    return err;
}

static lv_mono_time slots_now(void) {
    lv_mono_time t;
    memset(&t, 0, sizeof(t));
    (void)lvmps_clock_mono(&t);
    return t;
}

static int slots_cell_eq(lv_cell_id a, lv_cell_id b) {
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

static int slots_pin_output_size(const void *out, size_t size) {
    uint32_t declared;
    if (out == NULL) {
        return 0;
    }
    memcpy(&declared, out, sizeof(declared));
    return declared == 0u || declared == (uint32_t)size;
}

/* Copy a bounded non-empty ASCII name (no truncation). */
static int slots_copy_name(char *dst, size_t dst_cap, const char *src,
                           size_t max_len) {
    size_t len;
    if (src == NULL || dst_cap < 2u || max_len + 1u > dst_cap) {
        return 0;
    }
    len = strnlen(src, max_len + 1u);
    if (len == 0u || len > max_len) {
        return 0;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
    return 1;
}

/* A Cell is live for binding/acquire purposes iff READY or RUNNING. */
static lv_err slots_check_live(lv_cell_core *cells, lv_cell_id id,
                               lv_cell_info *out) {
    lv_cell_info info;
    lv_err err;
    memset(&info, 0, sizeof(info));
    err = lvmps_cell_core_get(cells, &id, &info);
    if (err != LV_OK) {
        return LV_E_STALE_HANDLE;
    }
    if (info.state != (uint32_t)LV_CELL_READY &&
        info.state != (uint32_t)LV_CELL_RUNNING) {
        return LV_E_STALE_HANDLE;
    }
    if (out != NULL) {
        *out = info;
    }
    return LV_OK;
}

/* ------------------------------------------------------ lease accounting */

static uint64_t slots_count_leases_locked(const lv_slots_service *st,
                                          uint64_t slot_id, uint64_t gen,
                                          int all_gens, int before_gen) {
    uint64_t count = 0u;
    uint32_t i;
    for (i = 0u; i < st->cap_leases; ++i) {
        const lv_slot_lease_entry *le = &st->leases[i];
        if (le->state != (uint32_t)LV_SLOT_LEASE_LIVE ||
            le->slot_id != slot_id) {
            continue;
        }
        if (all_gens) {
            count++;
        } else if (before_gen) {
            if (le->binding_gen < gen) {
                count++;
            }
        } else if (le->binding_gen == gen) {
            count++;
        }
    }
    return count;
}

static int slots_backend_pinned_locked(const lv_slots_service *st,
                                       lv_cell_id broker, lv_cell_id backend,
                                       uint64_t pv, uint64_t ch) {
    uint32_t i;
    int pinned = 0;
    for (i = 0u; i < st->cap_leases; ++i) {
        const lv_slot_lease_entry *le = &st->leases[i];
        if (le->state != (uint32_t)LV_SLOT_LEASE_LIVE) {
            continue;
        }
        if (le->backend.realm == 0u || le->backend.instance == 0u ||
            le->backend.generation == 0u) {
            continue;
        }
        if (slots_cell_eq(le->provider, broker) &&
            slots_cell_eq(le->backend, backend) &&
            le->protocol_version == pv && le->content_hash == ch) {
            pinned = 1;
            break;
        }
    }
    return pinned;
}

/* ----------------------------------------------------------- slot lookup */

static lv_slot_entry *slots_find_slot_locked(lv_slots_service *st,
                                             uint64_t slot_id) {
    uint32_t i;
    for (i = 0u; i < st->cap_slots; ++i) {
        if (st->slots[i].used != 0u && st->slots[i].slot_id == slot_id) {
            return &st->slots[i];
        }
    }
    return NULL;
}

static lv_slot_entry *slots_find_key_locked(lv_slots_service *st,
                                            uint64_t realm,
                                            const char *service_key) {
    uint32_t i;
    for (i = 0u; i < st->cap_slots; ++i) {
        if (st->slots[i].used != 0u && st->slots[i].realm == realm &&
            strcmp(st->slots[i].service_key, service_key) == 0) {
            return &st->slots[i];
        }
    }
    return NULL;
}

static lv_broker_group *slots_find_group_locked(lv_slots_service *st,
                                                lv_cell_id broker,
                                                uint64_t pv, uint64_t ch) {
    uint32_t i;
    for (i = 0u; i < st->cap_groups; ++i) {
        lv_broker_group *g = &st->groups[i];
        if (g->used != 0u && slots_cell_eq(g->broker, broker) &&
            g->protocol_version == pv && g->content_hash == ch) {
            return g;
        }
    }
    return NULL;
}

static lv_broker_group *slots_ensure_group_locked(lv_slots_service *st,
                                                  lv_cell_id broker,
                                                  uint64_t pv, uint64_t ch,
                                                  lv_err *out_err) {
    lv_broker_group *g = slots_find_group_locked(st, broker, pv, ch);
    uint32_t i;
    if (g != NULL) {
        *out_err = LV_OK;
        return g;
    }
    for (i = 0u; i < st->cap_groups; ++i) {
        if (st->groups[i].used == 0u) {
            g = &st->groups[i];
            memset(g, 0, sizeof(*g));
            g->used = 1u;
            g->broker = broker;
            g->protocol_version = pv;
            g->content_hash = ch;
            st->used_groups++;
            *out_err = LV_OK;
            return g;
        }
    }
    *out_err = LV_E_POOL_FULL;
    return NULL;
}

static lv_broker_backend_entry *slots_find_backend_locked(
    lv_slots_service *st, lv_cell_id broker, lv_cell_id backend, uint64_t pv,
    uint64_t ch) {
    uint32_t i;
    for (i = 0u; i < st->cap_backends; ++i) {
        lv_broker_backend_entry *b = &st->backends[i];
        if (b->used != 0u && slots_cell_eq(b->broker, broker) &&
            slots_cell_eq(b->backend, backend) &&
            b->protocol_version == pv && b->content_hash == ch) {
            return b;
        }
    }
    return NULL;
}

static uint32_t slots_count_broker_backends_locked(const lv_slots_service *st,
                                                   lv_cell_id broker) {
    uint32_t i;
    uint32_t n = 0u;
    for (i = 0u; i < st->cap_backends; ++i) {
        if (st->backends[i].used != 0u &&
            slots_cell_eq(st->backends[i].broker, broker)) {
            n++;
        }
    }
    return n;
}

/* -------------------------------------------------------------- fillers */

static void slots_fill_info_locked(const lv_slots_service *st,
                                   const lv_slot_entry *e,
                                   lv_slot_info *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->state = e->state;
    out->provider_kind =
        (e->state == (uint32_t)LV_SLOT_STATE_BOUND ||
         e->state == (uint32_t)LV_SLOT_STATE_DRAINING ||
         e->state == (uint32_t)LV_SLOT_STATE_DRAINED)
            ? e->provider_kind
            : 0u;
    out->slot_id = e->slot_id;
    out->realm = e->realm;
    out->slot_epoch = e->slot_epoch;
    out->binding_gen = e->binding_gen;
    out->provider = e->provider;
    out->protocol_version = e->protocol_version;
    out->content_hash = e->content_hash;
    out->interface_hash = e->interface_hash;
    out->handover_class = e->handover_class;
    out->reserved = 0u;
    out->lease_count =
        slots_count_leases_locked(st, e->slot_id, e->binding_gen, 0, 0);
    out->service_key = e->service_key;
    out->protocol_id = e->protocol_id;
    out->published_at = e->published_at;
}

static void slots_fill_binding_locked(const lv_slots_service *st,
                                      const lv_slot_entry *e,
                                      lv_slot_binding *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->state = e->state;
    out->provider_kind =
        (e->state == (uint32_t)LV_SLOT_STATE_BOUND ||
         e->state == (uint32_t)LV_SLOT_STATE_DRAINING ||
         e->state == (uint32_t)LV_SLOT_STATE_DRAINED)
            ? e->provider_kind
            : 0u;
    out->slot_id = e->slot_id;
    out->realm = e->realm;
    out->slot_epoch = e->slot_epoch;
    out->binding_gen = e->binding_gen;
    out->provider = e->provider;
    out->binding_flags = e->binding_flags;
    out->handover_class = e->handover_class;
    out->protocol_version = e->protocol_version;
    out->content_hash = e->content_hash;
    out->interface_hash = e->interface_hash;
    out->reserved = 0u;
    out->reserved2 = 0u;
    out->lease_count =
        slots_count_leases_locked(st, e->slot_id, e->binding_gen, 0, 0);
    out->bind_op = e->bind_op;
    out->published_at = e->published_at;
    out->service_key = e->service_key;
    out->protocol_id = e->protocol_id;
}

static void slots_fill_lease_locked(const lv_slot_entry *e,
                                    const lv_slot_lease_entry *le,
                                    lv_slot_lease *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = le->flags;
    out->lease_id = le->lease_id;
    out->slot_id = le->slot_id;
    out->slot_epoch = le->slot_epoch;
    out->binding_gen = le->binding_gen;
    out->provider_kind = le->provider_kind;
    out->binding_flags = le->binding_flags;
    out->handover_class = le->handover_class;
    out->reserved = 0u;
    out->provider = le->provider;
    out->backend = le->backend;
    out->backend_gen = le->backend_gen;
    out->protocol_version = le->protocol_version;
    out->content_hash = le->content_hash;
    out->interface_hash = le->interface_hash;
    out->consumer = le->consumer;
    out->op = le->op;
    out->acquired_at = le->acquired_at;
    out->service_key = e->service_key;
    out->protocol_id = e->protocol_id;
}

static void slots_fill_backend_locked(const lv_slots_service *st,
                                      const lv_broker_backend_entry *b,
                                      lv_broker_backend_record *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->broker = b->broker;
    out->backend = b->backend;
    out->protocol_version = b->protocol_version;
    out->content_hash = b->content_hash;
    out->weight = b->weight;
    out->backend_gen = b->backend_gen;
    out->pinned_leases = (uint64_t)slots_backend_pinned_locked(
        st, b->broker, b->backend, b->protocol_version, b->content_hash);
    out->registered_op = b->registered_op;
    out->registered_at = b->registered_at;
}

static void slots_fill_current_locked(const lv_broker_group *g,
                                      lv_broker_current *out) {
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    out->flags = 0u;
    out->broker = g->broker;
    out->protocol_version = g->protocol_version;
    out->content_hash = g->content_hash;
    out->backend = g->current_backend;
    out->backend_gen = g->group_gen;
    out->state = g->has_current != 0u ? 1u : 0u;
    out->reserved = 0u;
    out->selected_at = g->selected_at;
}

/* ------------------------------------------------------------- registry */

static lv_err slots_registry_add(const lv_slots_ops *ops) {
    uint32_t i;
    lv_err err = LV_OK;
    if (pthread_mutex_lock(&g_slots_registry_lock) != 0) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < SLOTS_REGISTRY_MAX; ++i) {
        if (g_slots_registry[i] == ops) {
            pthread_mutex_unlock(&g_slots_registry_lock);
            return LV_OK;
        }
        if (g_slots_registry[i] == NULL) {
            g_slots_registry[i] = ops;
            pthread_mutex_unlock(&g_slots_registry_lock);
            return LV_OK;
        }
    }
    err = LV_E_POOL_FULL;
    pthread_mutex_unlock(&g_slots_registry_lock);
    return err;
}

static void slots_registry_remove(const lv_slots_ops *ops) {
    uint32_t i;
    if (pthread_mutex_lock(&g_slots_registry_lock) != 0) {
        return;
    }
    for (i = 0u; i < SLOTS_REGISTRY_MAX; ++i) {
        if (g_slots_registry[i] == ops) {
            g_slots_registry[i] = NULL;
        }
    }
    pthread_mutex_unlock(&g_slots_registry_lock);
}

const lv_slots_ops *lvmps_slots_default_ops(void) {
    const lv_slots_ops *ops = NULL;
    uint32_t i;
    if (pthread_mutex_lock(&g_slots_registry_lock) != 0) {
        return NULL;
    }
    for (i = 0u; i < SLOTS_REGISTRY_MAX; ++i) {
        if (g_slots_registry[i] != NULL) {
            ops = g_slots_registry[i];
            break;
        }
    }
    pthread_mutex_unlock(&g_slots_registry_lock);
    return ops;
}

const lv_slots_ops *lvmps_slots_ops_for(const lv_arena *arena,
                                        lv_cell_core *cells, lv_gate *gate) {
    const lv_slots_ops *found = NULL;
    uint32_t matches = 0u;
    uint32_t i;
    if (pthread_mutex_lock(&g_slots_registry_lock) != 0) {
        return NULL;
    }
    for (i = 0u; i < SLOTS_REGISTRY_MAX; ++i) {
        const lv_slots_ops *ops = g_slots_registry[i];
        const lv_slots_service *st;
        if (ops == NULL || ops->ctx == NULL) {
            continue;
        }
        st = (const lv_slots_service *)ops->ctx;
        if (st->arena == arena && st->cells == cells && st->gate == gate) {
            matches++;
            found = ops;
        }
    }
    pthread_mutex_unlock(&g_slots_registry_lock);
    return matches == 1u ? found : NULL;
}

/* ----------------------------------------------------------- service ops */

static lv_err slots_op_configure(void *ctx, const lv_slots_config *cfg,
                                 lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    uint32_t cap_slots;
    uint32_t cap_leases;
    uint32_t cap_per_broker;
    uint32_t cap_groups;
    uint32_t cap_backends;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || cfg == NULL) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.configure", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (cfg->struct_size != (uint32_t)sizeof(*cfg) || cfg->flags != 0u ||
        cfg->reserved != 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.configure", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (cfg->cells == NULL || cfg->cells != st->cells) {
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.configure", LVMPS_DETAIL_SLOT_ARGS);
    }
    cap_slots = cfg->max_slots == 0u ? LVMPS_SLOTS_MAX_SLOTS : cfg->max_slots;
    cap_leases = cfg->max_leases == 0u ? LVMPS_SLOTS_MAX_LEASES
                                       : cfg->max_leases;
    cap_per_broker = cfg->max_backends == 0u
                         ? LVMPS_SLOTS_MAX_BROKER_BACKENDS
                         : cfg->max_backends;
    if (cap_slots > LVMPS_SLOTS_MAX_SLOTS) {
        cap_slots = LVMPS_SLOTS_MAX_SLOTS;
    }
    if (cap_leases > LVMPS_SLOTS_MAX_LEASES) {
        cap_leases = LVMPS_SLOTS_MAX_LEASES;
    }
    if (cap_per_broker > LVMPS_SLOTS_MAX_BROKER_BACKENDS) {
        cap_per_broker = LVMPS_SLOTS_MAX_BROKER_BACKENDS;
    }
    cap_groups = cap_slots * cap_per_broker;
    cap_backends = cap_groups;

    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.configure", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured != 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.configure", LVMPS_DETAIL_SLOT_ARGS);
    }
    st->slots = (lv_slot_entry *)calloc(cap_slots, sizeof(*st->slots));
    st->leases = (lv_slot_lease_entry *)calloc(cap_leases, sizeof(*st->leases));
    st->groups = (lv_broker_group *)calloc(cap_groups, sizeof(*st->groups));
    st->backends =
        (lv_broker_backend_entry *)calloc(cap_backends, sizeof(*st->backends));
    if (st->slots == NULL || st->leases == NULL || st->groups == NULL ||
        st->backends == NULL) {
        free(st->slots);
        free(st->leases);
        free(st->groups);
        free(st->backends);
        st->slots = NULL;
        st->leases = NULL;
        st->groups = NULL;
        st->backends = NULL;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                          "slots.configure", LVMPS_DETAIL_SLOT_CAPACITY);
    }
    st->arena = cfg->arena;
    st->gate = cfg->gate;
    st->faults = cfg->faults;
    st->cap_slots = cap_slots;
    st->cap_leases = cap_leases;
    st->cap_backends_per_broker = cap_per_broker;
    st->cap_groups = cap_groups;
    st->cap_backends = cap_backends;
    st->configured = 1u;
    pthread_mutex_unlock(&st->lock);

    err = slots_registry_add(&st->ops);
    if (err != LV_OK) {
        if (pthread_mutex_lock(&st->lock) == 0) {
            st->configured = 0u;
            pthread_mutex_unlock(&st->lock);
        }
        return slots_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          "slots.configure", LVMPS_DETAIL_SLOT_CAPACITY);
    }
    return LV_OK;
}

static lv_err slots_op_create_slot(void *ctx, const lv_slot_spec *spec,
                                   uint64_t *out_slot_id, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_entry *e = NULL;
    uint32_t i;
    uint64_t new_id;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out_slot_id == NULL) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.create_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    *out_slot_id = 0u;
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        spec->realm == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.create_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.create_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.create_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (spec->service_key == NULL || spec->protocol_id == NULL ||
        strnlen(spec->service_key, LVMPS_SLOT_SERVICE_KEY_MAX + 1u) == 0u ||
        strnlen(spec->service_key, LVMPS_SLOT_SERVICE_KEY_MAX + 1u) >
            LVMPS_SLOT_SERVICE_KEY_MAX ||
        strnlen(spec->protocol_id, LVMPS_PROTOCOL_ID_MAX + 1u) == 0u ||
        strnlen(spec->protocol_id, LVMPS_PROTOCOL_ID_MAX + 1u) >
            LVMPS_PROTOCOL_ID_MAX) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.create_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (slots_find_key_locked(st, spec->realm, spec->service_key) != NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          "slots.create_slot", LVMPS_DETAIL_SLOT_DUPLICATE);
    }
    for (i = 0u; i < st->cap_slots; ++i) {
        if (st->slots[i].used == 0u) {
            e = &st->slots[i];
            break;
        }
    }
    if (e == NULL) {
        st->capacity_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          "slots.create_slot", LVMPS_DETAIL_SLOT_CAPACITY);
    }
    new_id = st->next_slot_id + 1u;
    if (new_id == 0u) {
        new_id = 1u;
    }
    st->next_slot_id = new_id;
    memset(e, 0, sizeof(*e));
    e->used = 1u;
    e->state = (uint32_t)LV_SLOT_STATE_EMPTY;
    e->slot_id = new_id;
    e->realm = spec->realm;
    (void)slots_copy_name(e->service_key, sizeof(e->service_key),
                          spec->service_key, LVMPS_SLOT_SERVICE_KEY_MAX);
    (void)slots_copy_name(e->protocol_id, sizeof(e->protocol_id),
                          spec->protocol_id, LVMPS_PROTOCOL_ID_MAX);
    e->slot_epoch = 1u;
    e->binding_gen = 0u;
    st->used_slots++;
    pthread_mutex_unlock(&st->lock);
    *out_slot_id = new_id;
    return LV_OK;
}

static lv_err slots_op_get_slot(void *ctx, uint64_t slot_id,
                                lv_slot_info *out, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_entry *e;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL || slot_id == 0u ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.get_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.get_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.get_slot", LVMPS_DETAIL_SLOT_ARGS);
    }
    e = slots_find_slot_locked(st, slot_id);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.get_slot", LVMPS_DETAIL_SLOT_UNKNOWN);
    }
    slots_fill_info_locked(st, e, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_get_binding(void *ctx, uint64_t slot_id,
                                   lv_slot_binding *out, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_entry *e;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL || slot_id == 0u ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.get_binding", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.get_binding", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.get_binding", LVMPS_DETAIL_SLOT_ARGS);
    }
    e = slots_find_slot_locked(st, slot_id);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.get_binding", LVMPS_DETAIL_SLOT_UNKNOWN);
    }
    slots_fill_binding_locked(st, e, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_resolve(void *ctx, uint64_t realm,
                               const char *service_key, lv_slot_binding *out,
                               lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_entry *e;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL || realm == 0u || service_key == NULL ||
        service_key[0] == '\0' || !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.resolve", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.resolve", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.resolve", LVMPS_DETAIL_SLOT_ARGS);
    }
    e = slots_find_key_locked(st, realm, service_key);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MISSING_COVERAGE,
                          "slots.resolve", LVMPS_DETAIL_SLOT_UNKNOWN);
    }
    if (e->state == (uint32_t)LV_SLOT_STATE_BOUND) {
        slots_fill_binding_locked(st, e, out);
        pthread_mutex_unlock(&st->lock);
        return LV_OK;
    }
    if (e->state == (uint32_t)LV_SLOT_STATE_DRAINING ||
        e->state == (uint32_t)LV_SLOT_STATE_DRAINED) {
        err = slots_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                         "slots.resolve", LVMPS_DETAIL_SLOT_STATE);
    } else {
        err = slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                         "slots.resolve", LVMPS_DETAIL_SLOT_STATE);
    }
    st->state_rejects++;
    pthread_mutex_unlock(&st->lock);
    return err;
}

static lv_err slots_op_bind(void *ctx, const lv_slot_bind_spec *spec,
                            lv_slot_binding *out, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_entry *e;
    lv_cell_info cinfo;
    lv_err err;
    uint64_t epoch;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.bind", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec) ||
        (spec->flags & ~(uint32_t)LV_SLOT_BIND_IDENTITY_SENSITIVE_HINT) != 0u ||
        spec->slot_id == 0u || !lvmps_cell_id_valid(spec->provider) ||
        (spec->provider_kind != (uint32_t)LV_PROVIDER_DIRECT &&
         spec->provider_kind != (uint32_t)LV_PROVIDER_BROKER) ||
        spec->protocol_version == 0u || spec->content_hash == 0u ||
        spec->interface_hash == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.bind", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (spec->handover_class > (uint32_t)LV_PROTOCOL_HANDOVER_REINIT_ONLY) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.bind", LVMPS_DETAIL_SLOT_ARGS);
    }
    err = slots_check_live(st->cells, spec->provider, &cinfo);
    if (err != LV_OK) {
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.bind", LVMPS_DETAIL_SLOT_PROVIDER);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.bind", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.bind", LVMPS_DETAIL_SLOT_ARGS);
    }
    e = slots_find_slot_locked(st, spec->slot_id);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.bind", LVMPS_DETAIL_SLOT_UNKNOWN);
    }
    if (e->state == (uint32_t)LV_SLOT_STATE_BOUND ||
        e->state == (uint32_t)LV_SLOT_STATE_DRAINING ||
        e->state == (uint32_t)LV_SLOT_STATE_DRAINED) {
        st->state_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                          "slots.bind", LVMPS_DETAIL_SLOT_STATE);
    }
    if (spec->expected_slot_epoch != 0u &&
        spec->expected_slot_epoch != e->slot_epoch) {
        st->stale_binding_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                          "slots.bind", LVMPS_DETAIL_SLOT_BINDING);
    }
    if (spec->provider.realm != e->realm) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          "slots.bind", LVMPS_DETAIL_SLOT_SCOPE);
    }
    epoch = e->slot_epoch;
    if (e->state == (uint32_t)LV_SLOT_STATE_UNBOUND) {
        epoch = e->slot_epoch + 1u;
        if (epoch == 0u) {
            epoch = 1u;
        }
        e->slot_epoch = epoch;
    }
    e->state = (uint32_t)LV_SLOT_STATE_BOUND;
    e->provider = spec->provider;
    e->provider_kind = spec->provider_kind;
    e->handover_class = spec->handover_class;
    e->binding_flags = 0u;
    e->binding_gen += 1u;
    e->protocol_version = spec->protocol_version;
    e->content_hash = spec->content_hash;
    e->interface_hash = spec->interface_hash;
    e->bind_op = spec->op;
    e->published_at = slots_now();
    st->binds++;
    slots_fill_binding_locked(st, e, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_acquire(void *ctx,
                               const lv_slot_acquire_request *request,
                               lv_slot_lease *out, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_entry *e;
    lv_slot_lease_entry *le = NULL;
    lv_cell_info cinfo;
    lv_err err;
    lv_cell_id backend;
    uint64_t backend_gen = 0u;
    int pin_backend = 0;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || request == NULL || out == NULL ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.acquire", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        (request->flags & ~(uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE) !=
            0u ||
        request->slot_id == 0u || request->reserved != 0u ||
        !lvmps_cell_id_valid(request->consumer)) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.acquire", LVMPS_DETAIL_SLOT_ARGS);
    }
    err = slots_check_live(st->cells, request->consumer, &cinfo);
    if (err != LV_OK) {
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.acquire", LVMPS_DETAIL_SLOT_PROVIDER);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.acquire", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.acquire", LVMPS_DETAIL_SLOT_ARGS);
    }
    e = slots_find_slot_locked(st, request->slot_id);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.acquire", LVMPS_DETAIL_SLOT_UNKNOWN);
    }
    if (request->consumer.realm != e->realm) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          "slots.acquire", LVMPS_DETAIL_SLOT_SCOPE);
    }
    if (e->state == (uint32_t)LV_SLOT_STATE_EMPTY ||
        e->state == (uint32_t)LV_SLOT_STATE_UNBOUND) {
        st->state_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.acquire", LVMPS_DETAIL_SLOT_STATE);
    }
    if (e->state != (uint32_t)LV_SLOT_STATE_BOUND) {
        st->state_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                          "slots.acquire", LVMPS_DETAIL_SLOT_STATE);
    }
    if (request->expected_binding_gen != 0u &&
        request->expected_binding_gen != e->binding_gen) {
        st->stale_binding_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                          "slots.acquire", LVMPS_DETAIL_SLOT_BINDING);
    }
    if (request->required_provider.realm != 0u ||
        request->required_provider.instance != 0u ||
        request->required_provider.generation != 0u) {
        if (!slots_cell_eq(request->required_provider, e->provider)) {
            pthread_mutex_unlock(&st->lock);
            return slots_fail(diag, LV_E_OUT_OF_SCOPE,
                              LV_REASON_OUT_OF_SCOPE, "slots.acquire",
                              LVMPS_DETAIL_SLOT_PROVIDER);
        }
    }
    if (request->expected_content_hash != 0u &&
        request->expected_content_hash != e->content_hash) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          "slots.acquire", LVMPS_DETAIL_SLOT_PROTOCOL);
    }
    err = slots_check_live(st->cells, e->provider, NULL);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.acquire", LVMPS_DETAIL_SLOT_PROVIDER);
    }
    memset(&backend, 0, sizeof(backend));
    if (e->provider_kind == (uint32_t)LV_PROVIDER_BROKER) {
        err = lvmps_slots_internal_broker_current_locked(
            st, e->provider, e->protocol_version, e->content_hash, &backend,
            &backend_gen);
        if (err != LV_OK) {
            /* No current backend for this broker binding (or no group yet):
             * fail closed as "no current backend" (E_NOT_READY/slot.broker). */
            pthread_mutex_unlock(&st->lock);
            return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                              "slots.acquire", LVMPS_DETAIL_SLOT_BROKER);
        }
        if (request->required_backend_gen != 0u &&
            request->required_backend_gen != backend_gen) {
            st->stale_binding_rejects++;
            pthread_mutex_unlock(&st->lock);
            return slots_fail(diag, LV_E_STALE_HANDLE,
                              LV_REASON_BINDING_STALE, "slots.acquire",
                              LVMPS_DETAIL_SLOT_BROKER);
        }
        err = slots_check_live(st->cells, backend, NULL);
        if (err != LV_OK) {
            pthread_mutex_unlock(&st->lock);
            return slots_fail(diag, LV_E_STALE_HANDLE,
                              LV_REASON_HANDLE_STALE, "slots.acquire",
                              LVMPS_DETAIL_SLOT_BROKER);
        }
        pin_backend =
            ((request->flags & (uint32_t)LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE) !=
                 0u ||
             request->required_backend_gen != 0u);
    } else if (request->required_backend_gen != 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          "slots.acquire", LVMPS_DETAIL_SLOT_BROKER);
    }
    for (i = 0u; i < st->cap_leases; ++i) {
        if (st->leases[i].state == (uint32_t)LV_SLOT_LEASE_FREE) {
            le = &st->leases[i];
            break;
        }
    }
    if (le == NULL) {
        uint32_t best = 0u;
        int have = 0;
        for (i = 0u; i < st->cap_leases; ++i) {
            if (st->leases[i].state == (uint32_t)LV_SLOT_LEASE_RELEASED &&
                (!have || st->leases[i].release_seq <
                              st->leases[best].release_seq)) {
                best = i;
                have = 1;
            }
        }
        if (have) {
            le = &st->leases[best];
        }
    }
    if (le == NULL) {
        st->capacity_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          "slots.acquire", LVMPS_DETAIL_SLOT_CAPACITY);
    }
    memset(le, 0, sizeof(*le));
    le->state = (uint32_t)LV_SLOT_LEASE_LIVE;
    le->flags = request->flags;
    le->lease_id = st->next_lease_id + 1u;
    if (le->lease_id == 0u) {
        le->lease_id = 1u;
    }
    st->next_lease_id = le->lease_id;
    le->slot_id = e->slot_id;
    le->slot_epoch = e->slot_epoch;
    le->binding_gen = e->binding_gen;
    le->provider_kind = e->provider_kind;
    le->binding_flags = e->binding_flags;
    le->handover_class = e->handover_class;
    le->provider = e->provider;
    le->backend = pin_backend ? backend : (lv_cell_id){0u, 0u, 0u};
    le->backend_gen = pin_backend ? backend_gen : 0u;
    le->protocol_version = e->protocol_version;
    le->content_hash = e->content_hash;
    le->interface_hash = e->interface_hash;
    le->consumer = request->consumer;
    le->acquired_at = slots_now();
    slots_fill_lease_locked(e, le, out);
    st->acquires++;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_release(void *ctx, const lv_slot_lease *lease,
                               lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_lease_entry *le = NULL;
    lv_slot_entry *e;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || lease == NULL) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.release", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (lease->struct_size != (uint32_t)sizeof(*lease) || lease->lease_id == 0u ||
        lease->slot_id == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.release", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.release", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.release", LVMPS_DETAIL_SLOT_ARGS);
    }
    e = slots_find_slot_locked(st, lease->slot_id);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.release", LVMPS_DETAIL_SLOT_LEASE);
    }
    for (i = 0u; i < st->cap_leases; ++i) {
        if (st->leases[i].lease_id == lease->lease_id) {
            le = &st->leases[i];
            break;
        }
    }
    if (le == NULL || le->state == (uint32_t)LV_SLOT_LEASE_FREE) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.release", LVMPS_DETAIL_SLOT_LEASE);
    }
    if (le->state == (uint32_t)LV_SLOT_LEASE_RELEASED) {
        st->double_release_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.release", LVMPS_DETAIL_SLOT_LEASE);
    }
    if (lease->slot_epoch != le->slot_epoch ||
        lease->binding_gen != le->binding_gen ||
        lease->provider_kind != le->provider_kind ||
        lease->binding_flags != le->binding_flags ||
        lease->handover_class != le->handover_class ||
        !slots_cell_eq(lease->provider, le->provider) ||
        !slots_cell_eq(lease->backend, le->backend) ||
        lease->backend_gen != le->backend_gen ||
        lease->protocol_version != le->protocol_version ||
        lease->content_hash != le->content_hash ||
        lease->interface_hash != le->interface_hash ||
        !slots_cell_eq(lease->consumer, le->consumer) ||
        (lease->service_key != NULL &&
         strcmp(lease->service_key, e->service_key) != 0) ||
        (lease->protocol_id != NULL &&
         strcmp(lease->protocol_id, e->protocol_id) != 0)) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.release", LVMPS_DETAIL_SLOT_LEASE);
    }
    le->state = (uint32_t)LV_SLOT_LEASE_RELEASED;
    le->release_seq = ++st->release_seq;
    st->released_ring[st->released_ring_pos] = le->lease_id;
    st->released_ring_pos =
        (st->released_ring_pos + 1u) % LVMPS_SLOTS_RELEASED_RING;
    if (st->released_ring_count < LVMPS_SLOTS_RELEASED_RING) {
        st->released_ring_count++;
    }
    st->releases++;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_unbind(void *ctx,
                              const lv_slot_unbind_request *request,
                              lv_slot_binding *out, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_slot_entry *e;
    uint64_t live;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || request == NULL || out == NULL ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.unbind", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || request->slot_id == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.unbind", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.unbind", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.unbind", LVMPS_DETAIL_SLOT_ARGS);
    }
    e = slots_find_slot_locked(st, request->slot_id);
    if (e == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.unbind", LVMPS_DETAIL_SLOT_UNKNOWN);
    }
    if (e->state == (uint32_t)LV_SLOT_STATE_DRAINING ||
        e->state == (uint32_t)LV_SLOT_STATE_DRAINED) {
        st->state_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                          "slots.unbind", LVMPS_DETAIL_SLOT_STATE);
    }
    if (e->state != (uint32_t)LV_SLOT_STATE_BOUND) {
        st->state_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.unbind", LVMPS_DETAIL_SLOT_STATE);
    }
    if (request->expected_binding_gen != 0u &&
        request->expected_binding_gen != e->binding_gen) {
        st->stale_binding_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_BINDING_STALE,
                          "slots.unbind", LVMPS_DETAIL_SLOT_BINDING);
    }
    if ((e->binding_flags & (uint32_t)LV_SLOT_BINDING_FLAG_TRIAL_ONLY) != 0u) {
        /* A fence is in force (handover before commit); the trial binding must
         * be committed or aborted before the slot can be unbound. */
        st->state_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                          "slots.unbind", LVMPS_DETAIL_SLOT_STATE);
    }
    live = slots_count_leases_locked(st, e->slot_id, 0u, 1, 0);
    if (live != 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                          "slots.unbind", LVMPS_DETAIL_SLOT_LEASE);
    }
    e->state = (uint32_t)LV_SLOT_STATE_UNBOUND;
    e->provider_kind = 0u;
    e->binding_flags = 0u;
    memset(&e->provider, 0, sizeof(e->provider));
    st->unbinds++;
    slots_fill_binding_locked(st, e, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_list_slots(void *ctx, uint64_t realm, lv_slot_info *out,
                                  size_t cap, size_t *out_count,
                                  lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    size_t total = 0u;
    size_t w = 0u;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out_count == NULL || (out == NULL && cap > 0u)) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.list_slots", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.list_slots", LVMPS_DETAIL_SLOT_ARGS);
    }
    *out_count = 0u;
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.list_slots", LVMPS_DETAIL_SLOT_ARGS);
    }
    for (i = 0u; i < st->cap_slots; ++i) {
        if (st->slots[i].used != 0u &&
            (realm == 0u || st->slots[i].realm == realm)) {
            total++;
        }
    }
    *out_count = total;
    for (i = 0u; i < st->cap_slots && w < cap; ++i) {
        if (st->slots[i].used != 0u &&
            (realm == 0u || st->slots[i].realm == realm)) {
            slots_fill_info_locked(st, &st->slots[i], &out[w]);
            w++;
        }
    }
    pthread_mutex_unlock(&st->lock);
    if (w < total) {
        return slots_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                          "slots.list_slots", LVMPS_DETAIL_SLOT_CAPACITY);
    }
    return LV_OK;
}

static lv_err slots_op_broker_add_backend(void *ctx,
                                          const lv_broker_backend_spec *spec,
                                          lv_broker_backend_record *out,
                                          lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_cell_info binfo;
    lv_cell_info kbinfo;
    lv_broker_group *g;
    lv_broker_backend_entry *be = NULL;
    lv_err err;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || spec == NULL || out == NULL ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_add_backend", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (spec->struct_size != (uint32_t)sizeof(*spec) || spec->flags != 0u ||
        !lvmps_cell_id_valid(spec->broker) ||
        !lvmps_cell_id_valid(spec->backend) || spec->protocol_version == 0u ||
        spec->content_hash == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_add_backend", LVMPS_DETAIL_SLOT_ARGS);
    }
    err = slots_check_live(st->cells, spec->broker, &binfo);
    if (err != LV_OK) {
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_add_backend",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    err = slots_check_live(st->cells, spec->backend, &kbinfo);
    if (err != LV_OK) {
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_add_backend",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    if (binfo.id.realm != kbinfo.id.realm) {
        return slots_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                          "slots.broker_add_backend",
                          LVMPS_DETAIL_SLOT_SCOPE);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_add_backend", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.broker_add_backend", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (slots_find_backend_locked(st, spec->broker, spec->backend,
                                  spec->protocol_version,
                                  spec->content_hash) != NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                          "slots.broker_add_backend",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    if (slots_count_broker_backends_locked(st, spec->broker) >=
            st->cap_backends_per_broker ||
        st->used_backends >= st->cap_backends) {
        st->capacity_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          "slots.broker_add_backend",
                          LVMPS_DETAIL_SLOT_CAPACITY);
    }
    g = slots_ensure_group_locked(st, spec->broker, spec->protocol_version,
                                  spec->content_hash, &err);
    if (g == NULL) {
        st->capacity_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          "slots.broker_add_backend",
                          LVMPS_DETAIL_SLOT_CAPACITY);
    }
    for (i = 0u; i < st->cap_backends; ++i) {
        if (st->backends[i].used == 0u) {
            be = &st->backends[i];
            break;
        }
    }
    if (be == NULL) {
        st->capacity_rejects++;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                          "slots.broker_add_backend",
                          LVMPS_DETAIL_SLOT_CAPACITY);
    }
    g->group_gen += 1u;
    memset(be, 0, sizeof(*be));
    be->used = 1u;
    be->broker = spec->broker;
    be->backend = spec->backend;
    be->protocol_version = spec->protocol_version;
    be->content_hash = spec->content_hash;
    be->weight = spec->weight;
    be->backend_gen = g->group_gen;
    be->registered_op = spec->op;
    be->registered_at = slots_now();
    st->used_backends++;
    st->backend_adds++;
    slots_fill_backend_locked(st, be, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_broker_remove_backend(
    void *ctx, const lv_broker_remove_request *request, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_broker_group *g;
    lv_broker_backend_entry *be;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || request == NULL) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || !lvmps_cell_id_valid(request->broker) ||
        !lvmps_cell_id_valid(request->backend) ||
        request->protocol_version == 0u || request->content_hash == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    err = slots_check_live(st->cells, request->broker, NULL);
    if (err != LV_OK) {
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    g = slots_find_group_locked(st, request->broker, request->protocol_version,
                                request->content_hash);
    if (g == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    be = slots_find_backend_locked(st, request->broker, request->backend,
                                   request->protocol_version,
                                   request->content_hash);
    if (be == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    if (slots_backend_pinned_locked(st, request->broker, request->backend,
                                    request->protocol_version,
                                    request->content_hash)) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_DRAINING, LV_REASON_NOT_READY,
                          "slots.broker_remove_backend",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    g->group_gen += 1u;
    if (g->has_current != 0u &&
        slots_cell_eq(g->current_backend, request->backend)) {
        g->has_current = 0u;
        memset(&g->current_backend, 0, sizeof(g->current_backend));
        memset(&g->selected_at, 0, sizeof(g->selected_at));
    }
    memset(be, 0, sizeof(*be));
    st->used_backends--;
    st->backend_removes++;
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_broker_select(void *ctx,
                                     const lv_broker_select_request *request,
                                     lv_broker_current *out, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_broker_group *g;
    lv_broker_backend_entry *be;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || request == NULL || out == NULL ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_select", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (request->struct_size != (uint32_t)sizeof(*request) ||
        request->flags != 0u || !lvmps_cell_id_valid(request->broker) ||
        !lvmps_cell_id_valid(request->backend) ||
        request->protocol_version == 0u || request->content_hash == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_select", LVMPS_DETAIL_SLOT_ARGS);
    }
    err = slots_check_live(st->cells, request->broker, NULL);
    if (err != LV_OK) {
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_select", LVMPS_DETAIL_SLOT_BROKER);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_select", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.broker_select", LVMPS_DETAIL_SLOT_ARGS);
    }
    g = slots_find_group_locked(st, request->broker, request->protocol_version,
                                request->content_hash);
    if (g == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_select", LVMPS_DETAIL_SLOT_BROKER);
    }
    be = slots_find_backend_locked(st, request->broker, request->backend,
                                   request->protocol_version,
                                   request->content_hash);
    if (be == NULL) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                          "slots.broker_select", LVMPS_DETAIL_SLOT_BROKER);
    }
    g->group_gen += 1u;
    g->has_current = 1u;
    g->current_backend = request->backend;
    g->selected_at = slots_now();
    st->backend_switches++;
    slots_fill_current_locked(g, out);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err slots_op_broker_get_current(void *ctx, lv_cell_id broker,
                                          uint64_t protocol_version,
                                          uint64_t content_hash,
                                          lv_broker_current *out,
                                          lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    lv_broker_group *g;
    uint32_t has_current;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL ||
        !slots_pin_output_size(out, sizeof(*out)) ||
        !lvmps_cell_id_valid(broker) || protocol_version == 0u ||
        content_hash == 0u) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_get_current", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_get_current", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.broker_get_current",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    g = slots_find_group_locked(st, broker, protocol_version, content_hash);
    if (g == NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
        out->broker = broker;
        out->protocol_version = protocol_version;
        out->content_hash = content_hash;
        out->state = 0u;
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.broker_get_current",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    slots_fill_current_locked(g, out);
    has_current = g->has_current;
    pthread_mutex_unlock(&st->lock);
    if (has_current == 0u) {
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.broker_get_current",
                          LVMPS_DETAIL_SLOT_BROKER);
    }
    return LV_OK;
}

static lv_err slots_op_broker_list_backends(void *ctx, lv_cell_id broker,
                                            uint64_t content_hash,
                                            lv_broker_backend_record *out,
                                            size_t cap, size_t *out_count,
                                            lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    size_t total = 0u;
    size_t w = 0u;
    uint32_t i;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out_count == NULL || (out == NULL && cap > 0u) ||
        !lvmps_cell_id_valid(broker)) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_list_backends",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.broker_list_backends",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    *out_count = 0u;
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.broker_list_backends",
                          LVMPS_DETAIL_SLOT_ARGS);
    }
    for (i = 0u; i < st->cap_backends; ++i) {
        if (st->backends[i].used != 0u &&
            slots_cell_eq(st->backends[i].broker, broker) &&
            (content_hash == 0u ||
             st->backends[i].content_hash == content_hash)) {
            total++;
        }
    }
    *out_count = total;
    for (i = 0u; i < st->cap_backends && w < cap; ++i) {
        if (st->backends[i].used != 0u &&
            slots_cell_eq(st->backends[i].broker, broker) &&
            (content_hash == 0u ||
             st->backends[i].content_hash == content_hash)) {
            slots_fill_backend_locked(st, &st->backends[i], &out[w]);
            w++;
        }
    }
    pthread_mutex_unlock(&st->lock);
    if (w < total) {
        return slots_fail(diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                          "slots.broker_list_backends",
                          LVMPS_DETAIL_SLOT_CAPACITY);
    }
    return LV_OK;
}

static lv_err slots_op_stats(void *ctx, lv_slots_stats *out, lv_diag *diag) {
    lv_slots_service *st = (lv_slots_service *)ctx;
    uint32_t i;
    lv_slots_stats s;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL ||
        !slots_pin_output_size(out, sizeof(*out))) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.stats", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return slots_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                          "slots.stats", LVMPS_DETAIL_SLOT_ARGS);
    }
    if (st->configured == 0u) {
        pthread_mutex_unlock(&st->lock);
        return slots_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                          "slots.stats", LVMPS_DETAIL_SLOT_ARGS);
    }
    memset(&s, 0, sizeof(s));
    s.struct_size = (uint32_t)sizeof(s);
    for (i = 0u; i < st->cap_slots; ++i) {
        if (st->slots[i].used == 0u) {
            continue;
        }
        s.slots++;
        if (st->slots[i].state == (uint32_t)LV_SLOT_STATE_BOUND) {
            s.bound_slots++;
        } else if (st->slots[i].state == (uint32_t)LV_SLOT_STATE_DRAINING ||
                   st->slots[i].state == (uint32_t)LV_SLOT_STATE_DRAINED) {
            s.draining_slots++;
        } else if (st->slots[i].state == (uint32_t)LV_SLOT_STATE_UNBOUND) {
            s.unbound_slots++;
        }
    }
    s.binds = st->binds;
    s.acquires = st->acquires;
    s.releases = st->releases;
    s.unbinds = st->unbinds;
    s.backend_adds = st->backend_adds;
    s.backend_removes = st->backend_removes;
    s.backend_switches = st->backend_switches;
    s.stale_binding_rejects = st->stale_binding_rejects;
    s.double_release_rejects = st->double_release_rejects;
    s.state_rejects = st->state_rejects;
    s.capacity_rejects = st->capacity_rejects;
    pthread_mutex_unlock(&st->lock);
    *out = s;
    return LV_OK;
}

/* --------------------------------------------------------- service create */

lv_err lvmps_slots_service_create(const lv_kernel_plugin_env *env,
                                  lv_slots_service **out) {
    lv_slots_service *st;
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    *out = NULL;
    if (env == NULL || env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->cells == NULL) {
        return LV_E_NOT_READY;
    }
    st = (lv_slots_service *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(st);
        return LV_E_INTERNAL;
    }
    st->cells = env->cells;
    st->ops.api_version = LVMPS_SLOTS_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_slots_ops);
    st->ops.ctx = st;
    st->ops.configure = slots_op_configure;
    st->ops.create_slot = slots_op_create_slot;
    st->ops.get_slot = slots_op_get_slot;
    st->ops.get_binding = slots_op_get_binding;
    st->ops.resolve = slots_op_resolve;
    st->ops.bind = slots_op_bind;
    st->ops.acquire = slots_op_acquire;
    st->ops.release = slots_op_release;
    st->ops.unbind = slots_op_unbind;
    st->ops.list_slots = slots_op_list_slots;
    st->ops.broker_add_backend = slots_op_broker_add_backend;
    st->ops.broker_remove_backend = slots_op_broker_remove_backend;
    st->ops.broker_select = slots_op_broker_select;
    st->ops.broker_get_current = slots_op_broker_get_current;
    st->ops.broker_list_backends = slots_op_broker_list_backends;
    st->ops.stats = slots_op_stats;
    *out = st;
    return LV_OK;
}

void lvmps_slots_service_destroy(lv_slots_service *st) {
    if (st == NULL) {
        return;
    }
    slots_registry_remove(&st->ops);
    (void)pthread_mutex_destroy(&st->lock);
    free(st->slots);
    free(st->leases);
    free(st->groups);
    free(st->backends);
    free(st);
}

/* ----------------------------------------------------- handover accessors */

lv_err lvmps_slots_internal_find_locked(lv_slots_service *st, uint64_t slot_id,
                                        lv_slot_entry **out) {
    lv_slot_entry *e;
    if (out != NULL) {
        *out = NULL;
    }
    if (st == NULL || out == NULL || slot_id == 0u) {
        return LV_E_INTERNAL;
    }
    e = slots_find_slot_locked(st, slot_id);
    if (e == NULL) {
        return LV_E_STALE_HANDLE;
    }
    *out = e;
    return LV_OK;
}

uint64_t lvmps_slots_internal_live_leases_locked(const lv_slots_service *st,
                                                 uint64_t slot_id,
                                                 uint64_t binding_gen,
                                                 int all_gens) {
    if (st == NULL || st->leases == NULL) {
        return 0u;
    }
    return slots_count_leases_locked(st, slot_id, binding_gen, all_gens, 0);
}

uint64_t lvmps_slots_internal_live_leases_before_locked(
    const lv_slots_service *st, uint64_t slot_id, uint64_t gen_exclusive) {
    if (st == NULL || st->leases == NULL) {
        return 0u;
    }
    return slots_count_leases_locked(st, slot_id, gen_exclusive, 0, 1);
}

lv_err lvmps_slots_internal_broker_current_locked(
    const lv_slots_service *st, lv_cell_id broker, uint64_t protocol_version,
    uint64_t content_hash, lv_cell_id *out_backend, uint64_t *out_gen) {
    lv_broker_group *g;
    if (st == NULL || out_backend == NULL || out_gen == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out_backend, 0, sizeof(*out_backend));
    *out_gen = 0u;
    if (protocol_version == 0u || content_hash == 0u) {
        return LV_E_INTERNAL;
    }
    g = slots_find_group_locked((lv_slots_service *)st, broker,
                                protocol_version, content_hash);
    if (g == NULL) {
        return LV_E_STALE_HANDLE;
    }
    if (g->has_current == 0u) {
        return LV_E_NOT_READY;
    }
    *out_backend = g->current_backend;
    *out_gen = g->group_gen;
    return LV_OK;
}

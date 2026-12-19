/* lv-MPS v1.11 internal header: service slots, stable proxies and binding
 * generations (M3, kplug.slots_handover slots part).
 *
 * Host-side state shared with the handover implementation in the same
 * kplug.slots_handover instance. All fields are protected by st->lock except
 * the immutable configuration pointers written by configure() while holding
 * the lock. Never included by public headers or user plugins.
 *
 * Design notes:
 *   - slot entries are keyed by slot_id; (realm, service_key) is unique
 *     forever (slots are not deleted).
 *   - binding generation is monotonic per slot and only advances on a new
 *     publication (bind, fence, abort republish). Unbind keeps the dead
 *     generation so a later bind advances it.
 *   - slot_epoch starts at 1 and advances when a terminal UNBOUND slot is
 *     reused by bind.
 *   - leases are accounted to (slot_id, binding_gen); released entries are
 *     retained (and reclaimed only when the lease table is exhausted) so a
 *     repeated release is rejected as a stale lease.
 *   - broker backends live in a (broker, protocol_version, content_hash)
 *     group; every successful add/remove/select advances the group's
 *     backend_gen. A current backend is only set by broker_select.
 *   - all lease counters are derived by scanning the lease table while the
 *     slot lock is held; there are no duplicated counters to drift.
 */
#ifndef LVMPS_INTERNAL_SLOTS_H
#define LVMPS_INTERNAL_SLOTS_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>
#include <lvmps/kernel/slots.h>

#include <pthread.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_SLOTS_COMPONENT "lvmps.kernel.slots"

/* Lease table entry states. */
enum {
    LV_SLOT_LEASE_FREE = 0,
    LV_SLOT_LEASE_LIVE = 1,
    LV_SLOT_LEASE_RELEASED = 2
};

/* Ring of recently released lease ids used only to count double releases
 * after the entry has been reclaimed. */
#define LVMPS_SLOTS_RELEASED_RING 32u

typedef struct lv_slot_entry {
    uint32_t used;
    uint32_t state; /* lv_slot_state */
    uint64_t slot_id;
    uint64_t realm;
    char service_key[LVMPS_SLOT_SERVICE_KEY_MAX + 1u];
    char protocol_id[LVMPS_PROTOCOL_ID_MAX + 1u];
    uint32_t provider_kind;   /* lv_provider_kind; 0 when EMPTY/UNBOUND */
    uint32_t handover_class;  /* lv_protocol_handover_class */
    uint32_t binding_flags;   /* LV_SLOT_BINDING_FLAG_* */
    lv_cell_id provider;      /* direct provider or broker Cell */
    uint64_t slot_epoch;
    uint64_t binding_gen;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    lv_op_id bind_op;
    lv_mono_time published_at;
} lv_slot_entry;

typedef struct lv_slot_lease_entry {
    uint32_t state; /* LV_SLOT_LEASE_* */
    uint32_t flags; /* LV_SLOT_ACQUIRE_* */
    uint64_t lease_id;
    uint64_t slot_id;
    uint64_t slot_epoch;
    uint64_t binding_gen;
    uint32_t provider_kind;
    uint32_t binding_flags;
    uint32_t handover_class;
    uint32_t reserved;
    lv_cell_id provider;
    lv_cell_id backend;
    uint64_t backend_gen;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    lv_cell_id consumer;
    lv_op_id op; /* always zero: a lease is not a gate ticket */
    lv_mono_time acquired_at;
    uint64_t release_seq;
} lv_slot_lease_entry;

typedef struct lv_broker_group {
    uint32_t used;
    uint32_t has_current;
    lv_cell_id broker;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t group_gen;
    lv_cell_id current_backend;
    lv_mono_time selected_at;
} lv_broker_group;

typedef struct lv_broker_backend_entry {
    uint32_t used;
    uint32_t reserved;
    lv_cell_id broker;
    lv_cell_id backend;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t weight;
    uint64_t backend_gen;
    lv_op_id registered_op;
    lv_mono_time registered_at;
} lv_broker_backend_entry;

typedef struct lv_slots_service {
    lv_slots_ops ops; /* first member: ops.ctx == this */
    pthread_mutex_t lock;
    uint32_t configured;
    lv_arena *arena;
    lv_cell_core *cells; /* host cells; configure must pass the same pointer */
    lv_gate *gate;
    lv_fault_log *faults;
    uint32_t cap_slots;
    uint32_t cap_leases;
    uint32_t cap_backends_per_broker;
    uint32_t cap_groups;
    uint32_t cap_backends;
    uint32_t used_slots;
    uint32_t used_groups;
    uint32_t used_backends;
    uint64_t next_slot_id;
    uint64_t next_lease_id;
    uint64_t next_group_id;
    uint64_t release_seq;
    uint64_t released_ring[LVMPS_SLOTS_RELEASED_RING];
    uint32_t released_ring_pos;
    uint32_t released_ring_count;
    lv_slot_entry *slots;
    lv_slot_lease_entry *leases;
    lv_broker_group *groups;
    lv_broker_backend_entry *backends;
    uint64_t binds;
    uint64_t acquires;
    uint64_t releases;
    uint64_t unbinds;
    uint64_t backend_adds;
    uint64_t backend_removes;
    uint64_t backend_switches;
    uint64_t stale_binding_rejects;
    uint64_t double_release_rejects;
    uint64_t state_rejects;
    uint64_t capacity_rejects;
} lv_slots_service;

/* Create a slots service bound to the host environment (env->cells is
 * required; the service starts unconfigured). On success *out receives the
 * service and its ops (ops.ctx == service). Destroy unregisters the default
 * ops, frees tables and the service. */
lv_err lvmps_slots_service_create(const lv_kernel_plugin_env *env,
                                  lv_slots_service **out);
void lvmps_slots_service_destroy(lv_slots_service *st);

/* Process-local registry of configured, live slots services. The default is
 * the first still-registered service in registration order; ops_for matches
 * on the exact (arena, cells, gate) pointers passed to slots.configure() and
 * returns NULL on zero or more than one match. Both are fail closed. */
const lv_slots_ops *lvmps_slots_default_ops(void);
const lv_slots_ops *lvmps_slots_ops_for(const lv_arena *arena,
                                        lv_cell_core *cells, lv_gate *gate);

/* Internal accessors for the handover implementation (same kplug instance).
 * The *_locked helpers require st->lock to be held by the caller. */
lv_err lvmps_slots_internal_find_locked(lv_slots_service *st, uint64_t slot_id,
                                        lv_slot_entry **out);
uint64_t lvmps_slots_internal_live_leases_locked(const lv_slots_service *st,
                                                 uint64_t slot_id,
                                                 uint64_t binding_gen,
                                                 int all_gens);
uint64_t lvmps_slots_internal_live_leases_before_locked(
    const lv_slots_service *st, uint64_t slot_id, uint64_t gen_exclusive);
lv_err lvmps_slots_internal_broker_current_locked(
    const lv_slots_service *st, lv_cell_id broker, uint64_t protocol_version,
    uint64_t content_hash, lv_cell_id *out_backend, uint64_t *out_gen);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_SLOTS_H */

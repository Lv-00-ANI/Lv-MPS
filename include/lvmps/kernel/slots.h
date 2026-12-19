/* lv-MPS v1.11 public contract: service slots, stable proxies and binding
 * generations (kplug.slots_handover slots part).
 *
 * Layer: kernel (kernel plugin kplug.slots_handover; slots/stable proxy).
 * Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * A slot is the stable name of a service protocol within a logical domain
 * (realm). Each active slot has exactly ONE current logical service binding:
 * either a direct provider Cell or a stable broker Cell (a normal plugin that
 * owns backend selection/routing, not a mandatory outer meta-system entry).
 * External callers resolve: service key -> realm -> direct provider or stable
 * broker -> provider identity/generation (D13 10.1/10.3; MPS-25/26).
 *
 * Service rights are not resource rights and not lifecycle rights:
 *   - acquire() performs the slot-side part of admission in one synchronous
 *     boundary: select the current binding, confirm it still accepts, take a
 *     live reference and register in-flight against that binding generation
 *     (lv_slot_lease). It issues no gate ticket and grants no operation
 *     permission; the gate remains the sole operation admission.
 *   - release() ends the lease; old leases stay accounted to their original
 *     binding generation and are never reused by a newer generation.
 *   - A lease pins the provider context/Cell: unbind and broker backend
 *     removal do not reclaim a context with live leases (E_DRAINING).
 *
 * Binding generations: binding_gen is monotonic per slot and starts at 1 on
 * the first publication. It advances on every new publication (rebind after
 * unbind/abort, handover fence, handover abort-republish). Slot reuse after
 * terminal unbind advances slot_epoch and clears the handover object; old
 * binding generations and old leases/tickets of earlier epochs are invalid.
 * M3 gate pin: for operations through a slot, lv_gate_versions.service_gen
 * carries the slot binding_gen (M1 left service_gen caller-defined); the task
 * authorization binding_gen remains a separate field. A fence/republication
 * makes the old service_gen stale and must be rejected by gate version
 * revalidation or slot acquire, never retried under the new generation.
 * The gate is still the only commit/ticket point; slot in-flight is the
 * service-level reference count used for draining.
 *
 * Stable broker: a slot may bind to a broker Cell. The broker registers
 * backends for a protocol; backend changes advance backend_gen WITHOUT
 * changing the slot binding_gen, so consumers that accept a stable proxy need
 * not reinstall (MPS-25). Identity-sensitive consumers must not have backend
 * changes hidden: acquire with LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE returns the
 * current backend identity and backend_gen, and the lease stays pinned to the
 * backend it observed. A broker never enlarges the caller's authority for the
 * backend; backend access still passes type/authorization/constraint checks.
 *
 * ABI: LVMPS_SLOTS_API_VERSION=1; struct_size must equal the current size;
 * reserved fields must be 0. Error mapping:
 *   bad args / struct_size / flags / reserved / zero ids
 *                                              -> E_INTERNAL (slot.args)
 *   unknown slot id / stale lease / stale epoch
 *                                              -> E_STALE_HANDLE (slot.unknown /
 *                                                 slot.lease / slot.binding)
 *   unknown (realm, service_key)               -> E_OUT_OF_SCOPE / MISSING_COVERAGE
 *                                                 (slot.unknown)
 *   duplicate slot (realm, service_key)        -> E_TYPE_MISMATCH / TYPE_MISMATCH
 *                                                 (slot.duplicate)
 *   bind on BOUND/DRAINING/DRAINED slot        -> E_DRAINING (slot.state)
 *   acquire on EMPTY/UNBOUND slot              -> E_NOT_READY (slot.state)
 *   acquire on DRAINING/DRAINED slot           -> E_DRAINING (slot.state)
 *   stale expected binding_gen / slot_epoch    -> E_STALE_HANDLE / BINDING_STALE
 *                                                 (slot.binding)
 *   provider Cell unknown/dead                 -> E_STALE_HANDLE (slot.provider)
 *   provider realm/protocol/interface mismatch -> E_OUT_OF_SCOPE (slot.scope /
 *                                                 slot.protocol)
 *   expected content hash mismatch             -> E_TYPE_MISMATCH (slot.protocol)
 *   required provider/backend not satisfied    -> E_OUT_OF_SCOPE (slot.provider)
 *                                                 or E_STALE_HANDLE (slot.broker)
 *   unbind with live leases                    -> E_DRAINING (slot.lease)
 *   broker remove with pinned leases           -> E_DRAINING (slot.broker)
 *   broker backend duplicate / unknown         -> E_TYPE_MISMATCH (slot.broker)
 *                                                 or E_STALE_HANDLE (slot.broker)
 *   no current backend for broker binding      -> E_NOT_READY (slot.broker)
 *   capacity (slots/backends/leases) exhausted -> E_POOL_FULL / CAPACITY
 *                                                 (slot.capacity)
 */
#ifndef LVMPS_KERNEL_SLOTS_H
#define LVMPS_KERNEL_SLOTS_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_SLOTS_API_VERSION 1u
#define LVMPS_SLOTS_OPS_SYMBOL "lvmps_slots_ops_v1"

#define LVMPS_SLOT_SERVICE_KEY_MAX 96u
#define LVMPS_SLOTS_MAX_SLOTS 128u
#define LVMPS_SLOTS_MAX_BROKER_BACKENDS 64u
#define LVMPS_SLOTS_MAX_LEASES 256u

#define LVMPS_DETAIL_SLOT_ARGS "slot.args"
#define LVMPS_DETAIL_SLOT_UNKNOWN "slot.unknown"
#define LVMPS_DETAIL_SLOT_DUPLICATE "slot.duplicate"
#define LVMPS_DETAIL_SLOT_STATE "slot.state"
#define LVMPS_DETAIL_SLOT_BINDING "slot.binding"
#define LVMPS_DETAIL_SLOT_PROTOCOL "slot.protocol"
#define LVMPS_DETAIL_SLOT_PROVIDER "slot.provider"
#define LVMPS_DETAIL_SLOT_LEASE "slot.lease"
#define LVMPS_DETAIL_SLOT_BROKER "slot.broker"
#define LVMPS_DETAIL_SLOT_SCOPE "slot.scope"
#define LVMPS_DETAIL_SLOT_CAPACITY "slot.capacity"

typedef enum lv_slot_state {
    LV_SLOT_STATE_NONE = 0,
    LV_SLOT_STATE_EMPTY = 1,    /* created; never bound */
    LV_SLOT_STATE_BOUND = 2,    /* accepts new admission for the current binding */
    LV_SLOT_STATE_DRAINING = 3, /* handover started; old admission closed */
    LV_SLOT_STATE_DRAINED = 4,  /* handover drained; waiting for fence/abort */
    LV_SLOT_STATE_UNBOUND = 5   /* terminal for this epoch; reusable with a new epoch */
} lv_slot_state;

typedef enum lv_provider_kind {
    LV_PROVIDER_DIRECT = 1,
    LV_PROVIDER_BROKER = 2
} lv_provider_kind;

/* Binding flags. TRIAL_ONLY is set by handover fence: the candidate is the
 * only service provider but may only run trial/isolatable work; handover
 * commit clears the flag and allows external effects. Callers and the
 * effects/disposal layer must honor it; the gate itself does not interpret
 * slot flags (M6a integration point). */
enum {
    LV_SLOT_BINDING_FLAG_NONE = 0,
    LV_SLOT_BINDING_FLAG_TRIAL_ONLY = 1u << 0,
    LV_SLOT_BINDING_FLAG_RESERVED_MASK = ~1u
};

/* Create an empty slot. A slot is identified by (realm, service_key); the
 * protocol identity is stable for the slot. Max lengths/bounds apply. */
typedef struct lv_slot_spec {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t realm;
    const char *service_key;
    const char *protocol_id;
    lv_evidence evidence;
} lv_slot_spec;

typedef struct lv_slot_info {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state;         /* lv_slot_state */
    uint32_t provider_kind; /* lv_provider_kind; 0 when EMPTY/UNBOUND */
    uint64_t slot_id;
    uint64_t realm;
    uint64_t slot_epoch;
    uint64_t binding_gen;
    lv_cell_id provider;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint32_t handover_class; /* lv_protocol_handover_class */
    uint32_t reserved;
    uint64_t lease_count;
    const char *service_key;
    const char *protocol_id;
    lv_mono_time published_at;
} lv_slot_info;

/* Current logical binding snapshot. Returned copies contain no internal
 * pointers except borrowed service_key/protocol_id. */
typedef struct lv_slot_binding {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state;         /* lv_slot_state */
    uint32_t provider_kind; /* lv_provider_kind */
    uint64_t slot_id;
    uint64_t realm;
    uint64_t slot_epoch;
    uint64_t binding_gen;
    lv_cell_id provider; /* direct provider or broker Cell */
    uint32_t binding_flags; /* LV_SLOT_BINDING_FLAG_* */
    uint32_t handover_class;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint32_t reserved;
    uint32_t reserved2;
    uint64_t lease_count;
    lv_op_id bind_op;
    lv_mono_time published_at;
    const char *service_key;
    const char *protocol_id;
} lv_slot_binding;

/* Publish a provider to an EMPTY or UNBOUND slot (single atomic register
 * write; no partially visible binding). A slot already BOUND/DRAINING/DRAINED
 * rejects with E_DRAINING: replacement must use handover. The provider Cell
 * must be live and in the slot realm. expected_slot_epoch may be 0 (any) or
 * the exact current slot_epoch for compare-and-publish. On success a new
 * binding_gen is assigned (monotonic; 1 on first bind). */
enum {
    LV_SLOT_BIND_NONE = 0,
    LV_SLOT_BIND_IDENTITY_SENSITIVE_HINT = 1u << 0, /* recommend exposing backend identity */
    LV_SLOT_BIND_RESERVED_MASK = ~1u
};

typedef struct lv_slot_bind_spec {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t slot_id;
    lv_cell_id provider;
    uint32_t provider_kind;   /* lv_provider_kind */
    uint32_t handover_class;  /* lv_protocol_handover_class */
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint64_t expected_slot_epoch; /* 0 = any; else must match */
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_slot_bind_spec;

/* Lease acquire request. expected_binding_gen 0 = current; non-zero must match
 * the current binding generation exactly (old generation is rejected, never
 * retried). required_provider 0 = any; else the current binding's provider
 * must equal it. expected_content_hash 0 = any; else must match. */
enum {
    LV_SLOT_ACQUIRE_NONE = 0,
    LV_SLOT_ACQUIRE_IDENTITY_SENSITIVE = 1u << 0, /* broker must expose/pin backend */
    LV_SLOT_ACQUIRE_RESERVED_MASK = ~1u
};

typedef struct lv_slot_acquire_request {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t slot_id;
    lv_cell_id consumer;
    uint64_t expected_binding_gen;
    lv_cell_id required_provider;
    uint64_t expected_content_hash;
    uint64_t required_backend_gen; /* 0 = any; broker binding only */
    uint64_t reserved;
} lv_slot_acquire_request;

/* Service-level admission lease. NOT a gate ticket and NOT a permission: a
 * caller still needs a gate-admitted ticket to execute a governed effect.
 * The lease pins the provider context and counts as in-flight on its binding
 * generation. backend is zero for direct bindings. */
typedef struct lv_slot_lease {
    uint32_t struct_size;
    uint32_t flags; /* LV_SLOT_ACQUIRE_* */
    uint64_t lease_id;
    uint64_t slot_id;
    uint64_t slot_epoch;
    uint64_t binding_gen;
    uint32_t provider_kind;
    uint32_t binding_flags; /* LV_SLOT_BINDING_FLAG_* at acquire */
    uint32_t handover_class;
    uint32_t reserved;
    lv_cell_id provider;
    lv_cell_id backend;    /* broker current backend at acquire; 0 if direct */
    uint64_t backend_gen;  /* 0 if direct */
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    lv_cell_id consumer;
    lv_op_id op;
    lv_mono_time acquired_at;
    const char *service_key;
    const char *protocol_id;
} lv_slot_lease;

/* Explicit unbind. Requires BOUND state and zero live leases (else E_DRAINING).
 * After UNBOUND the old binding generation is dead; a later bind() advances
 * slot_epoch and binding_gen. */
typedef struct lv_slot_unbind_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t slot_id;
    uint64_t expected_binding_gen; /* 0 = current; else must match */
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_slot_unbind_request;

/* -------------------------------------------------------------- brokers */

/* Register a backend for a broker and protocol definition. The broker Cell
 * must be live in some realm; the backend Cell must be live. Adding a backend
 * advances the broker's backend_gen for that protocol definition. Backends are
 * keyed by (broker, protocol_version, content_hash, backend). */
typedef struct lv_broker_backend_spec {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id broker;
    lv_cell_id backend;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t weight; /* selection hint for the broker; 0 = default */
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_broker_backend_spec;

typedef struct lv_broker_backend_record {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id broker;
    lv_cell_id backend;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t weight;
    uint64_t backend_gen;
    uint64_t pinned_leases;
    lv_op_id registered_op;
    lv_mono_time registered_at;
} lv_broker_backend_record;

typedef struct lv_broker_select_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id broker;
    uint64_t protocol_version;
    uint64_t content_hash;
    lv_cell_id backend; /* backend to make current; must be registered */
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_broker_select_request;

typedef struct lv_broker_remove_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id broker;
    uint64_t protocol_version;
    uint64_t content_hash;
    lv_cell_id backend;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_broker_remove_request;

typedef struct lv_broker_current {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id broker;
    lv_cell_id backend;
    uint64_t backend_gen;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint32_t state; /* 1 = current */
    uint32_t reserved;
    lv_mono_time selected_at;
} lv_broker_current;

typedef struct lv_slots_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;        /* optional; fault context only */
    lv_fault_log *faults; /* optional */
    uint32_t max_slots;
    uint32_t max_leases;
    uint32_t max_backends;
    uint32_t reserved;
} lv_slots_config;

typedef struct lv_slots_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t slots;
    uint32_t bound_slots;
    uint32_t draining_slots;
    uint32_t unbound_slots;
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
} lv_slots_stats;

/* Slots ops. Shared with lv_handover_ops from the same kplug.slots_handover
 * instance (same slot/binding registry). configure() must succeed first.
 * getAll/find use the list convention: *out_count total; short buffer fills
 * cap entries and returns LV_E_ARENA_FULL. */
typedef struct lv_slots_ops {
    uint32_t api_version; /* LVMPS_SLOTS_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_slots_config *cfg, lv_diag *diag);
    lv_err (*create_slot)(void *ctx, const lv_slot_spec *spec,
                          uint64_t *out_slot_id, lv_diag *diag);
    lv_err (*get_slot)(void *ctx, uint64_t slot_id, lv_slot_info *out,
                       lv_diag *diag);
    lv_err (*get_binding)(void *ctx, uint64_t slot_id,
                          lv_slot_binding *out, lv_diag *diag);
    /* Resolve by (realm, service_key) only. Cross-realm resolution cannot be
     * expressed; a bare key in another realm is never returned. Requires
     * BOUND state (DRAINING/DRAINED -> E_DRAINING; EMPTY/UNBOUND -> E_NOT_READY). */
    lv_err (*resolve)(void *ctx, uint64_t realm, const char *service_key,
                      lv_slot_binding *out, lv_diag *diag);
    lv_err (*bind)(void *ctx, const lv_slot_bind_spec *spec,
                   lv_slot_binding *out, lv_diag *diag);
    lv_err (*acquire)(void *ctx, const lv_slot_acquire_request *request,
                      lv_slot_lease *out, lv_diag *diag);
    lv_err (*release)(void *ctx, const lv_slot_lease *lease, lv_diag *diag);
    lv_err (*unbind)(void *ctx, const lv_slot_unbind_request *request,
                     lv_slot_binding *out, lv_diag *diag);
    lv_err (*list_slots)(void *ctx, uint64_t realm, lv_slot_info *out,
                         size_t cap, size_t *out_count, lv_diag *diag);

    /* ---- stable broker backends ---- */
    lv_err (*broker_add_backend)(void *ctx,
                                 const lv_broker_backend_spec *spec,
                                 lv_broker_backend_record *out,
                                 lv_diag *diag);
    lv_err (*broker_remove_backend)(void *ctx,
                                    const lv_broker_remove_request *request,
                                    lv_diag *diag);
    lv_err (*broker_select)(void *ctx,
                            const lv_broker_select_request *request,
                            lv_broker_current *out, lv_diag *diag);
    lv_err (*broker_get_current)(void *ctx, lv_cell_id broker,
                                 uint64_t protocol_version,
                                 uint64_t content_hash,
                                 lv_broker_current *out, lv_diag *diag);
    lv_err (*broker_list_backends)(void *ctx, lv_cell_id broker,
                                   uint64_t content_hash,
                                   lv_broker_backend_record *out, size_t cap,
                                   size_t *out_count, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_slots_stats *out, lv_diag *diag);
} lv_slots_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_SLOTS_H */
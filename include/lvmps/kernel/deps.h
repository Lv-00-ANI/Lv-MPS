/* lv-MPS v1.11 public contract: dependency edges, provider publications,
 * indexes, incremental refresh and the kplug.deps service (D/R/V; M5).
 *
 * Layer: kernel service (owned by kplug.deps; consumed by slots_handover,
 * lifecycle, effects/revocation integration and the host). Maturity: M5 new
 * contract (M5.1, pending lead freeze). M1-M4/M6b headers and semantics are
 * unchanged. Views and resolution bindings are declared in kernel/views.h.
 *
 * D13 v1.11 5.5/9.1/9.2/10.3/20.1-20.3; MPS-03/10/36/37. kplug.deps is the
 * authority for declared dependency edges D, provider publications, candidate
 * and actual-reference indexes, refresh propagation and per-Cell views. It does
 * not own slots (kplug.slots_handover remains the authority for the current
 * logical service binding), lifecycle, authorization or effects. Slot
 * publication/withdrawal and broker backend changes are bridged into
 * announce_provider()/withdraw_provider() carrying the slot binding generation
 * as provider_gen (and backend_gen for broker backends). The bridge is a
 * notification of an authoritative publication; kplug.deps never invents a
 * provider binding and never negotiates authority.
 *
 * Dependency edge D (lv_dep_edge): (consumer Cell, role, key(realm,
 * service_key), exact protocol content identity, required/optional
 * capabilities, identity-sensitive declaration, optional provider/backend
 * pins, opaque constraint_ref). An edge is a declaration about availability,
 * not a permission and not a grant: type/ownership, authorization and
 * constraint checks stay separate and are never replaced by a SATISFIED view.
 * Required edges missing keep the view UNSATISFIED (waiting); optional edges
 * absent become OPTIONAL_ABSENT and follow their declared default; neither
 * silently widens authority.
 *
 * Returned records (edges, publications, resolutions, views) borrow strings
 * and capability-name arrays owned by the service; they stay valid until the
 * next mutating call on the same instance or unload, so callers copy what they
 * retain. Inputs are borrowed for the duration of the call only.
 *
 * Key and realm isolation (MPS-03): every edge, publication, resolve, refresh
 * change, candidate index query, actual-ref query and view is scoped by a
 * non-zero logical realm. There is no bare-name resolution operation. A
 * resolution in realm B never consults a provider of realm A, even for the same
 * service_key or the same protocol/value; a missing provider in B is
 * UNSATISFIED, never a cross-realm hit. Same key with a different protocol
 * content identity is a conflict (deps.protocol_conflict), never merged.
 *
 * Provider publication (lv_dep_provider_publication): the current logical
 * binding for (realm, service_key). There is at most one current publication
 * per key. announce_provider() replacing a current publication models a slot
 * rebind: provider/provider_gen must change monotonically (provider_gen must
 * be greater than the replaced one, or the call is rejected with
 * deps.provider_gen); same provider/provider_gen with a new broker backend is
 * a backend switch. Re-announcing the same (realm, key, provider, provider_gen)
 * with different protocol identity or capabilities and no backend switch is a
 * conflict (deps.publication_conflict); a new provider generation must use a
 * greater provider_gen. A broker backend switch keeps provider/provider_gen
 * and moves to a new backend (backend may become zero = no current backend)
 * with a strictly greater backend_gen (when a previous backend existed). A
 * switch to a non-zero backend MUST set LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED
 * and carry protocol/permission revalidation evidence from the broker/
 * handover path (capabilities may change with that switch); otherwise the
 * announcement is rejected (E_NOT_READY / deps.revalidation_missing) and the
 * previous publication stays current. Withdrawing a provider removes only its
 * discoverability: old committed views and retiring entries are untouched
 * until refresh/publish/release.
 *
 * Resolution (resolve_service and refresh): service key -> realm -> current
 * publication (direct provider or stable broker) -> provider identity/
 * generation. Rules:
 *   - No current publication for (realm, key):
 *       required edge -> UNSATISFIED / deps.provider_absent
 *       optional edge -> OPTIONAL_ABSENT / deps.optional_absent
 *   - Provider Cell not live/ready (when cfg.cells is configured, or the
 *     provider's committed view is not ready; see provider readiness below):
 *       required -> UNSATISFIED / deps.provider_not_ready (candidate provider
 *       kept for cycle/wait analysis)
 *   - Required protocol content hash differs from the publication's:
 *       CONFLICT / deps.protocol_conflict; interface_hash mismatch with equal
 *       content hash -> CONFLICT / deps.interface_conflict
 *   - Required capability not offered by the publication:
 *       UNRESOLVABLE / deps.capability_missing
 *   - PIN_PROVIDER and provider/provider_gen do not match the pin:
 *       CONFLICT / deps.pin_conflict (required_provider_gen 0 accepts any
 *       generation of the pinned provider)
 *   - Broker binding:
 *       backend absent -> required UNSATISFIED / deps.backend_absent
 *       (optional OPTIONAL_ABSENT)
 *       PIN_BACKEND and backend/backend_gen do not match -> CONFLICT /
 *       deps.backend_pin_conflict
 *       identity-sensitive or pinned backend with backend_visible == 0 ->
 *       UNRESOLVABLE / deps.identity_hidden
 *   - Requirements and pins are checked together; the first failure in this
 *     order determines state and state_detail (protocol, capability, provider
 *     pin, backend, identity visibility), so detail tokens are deterministic.
 *
 * Provider readiness and cycles: a direct provider (or broker/backend Cell) is
 * ready when the publication is current and its Cell is live (if cfg.cells is
 * configured) and the Cell's committed view has no unsatisfied required
 * edge (EMPTY/SATISFIED; epoch 0 with declared required edges counts as not
 * yet ready). A waiting required edge whose only candidate provider is not
 * ready is UNSATISFIED / deps.provider_not_ready unless the wait graph forms a
 * cycle, in which case every edge in the cycle is CYCLE / deps.cycle with a
 * concrete chain (views.h). A provider with an independent ready binding
 * breaks the cycle. The wait graph uses the candidate provider Cell of each
 * waiting required edge; only required edges participate. Once resolved, a
 * cycle does not cause repeated refresh/retry; a later refresh with new
 * providers or committed views recomputes it.
 *
 * Refresh (incremental, MPS-37): refresh() accepts explicit change keys
 * (protocol definition, protocol instance, provider, realm mapping, task
 * plan) or REFRESH_ALL. Change keys are deduplicated; the affected set is
 * computed from the candidate dependency index (all active declared edges for
 * the changed realm/key/protocol, including waiting edges) and the actual
 * reference index (committed and retiring resolutions bound to the changed
 * provider/generation), then propagated along provider-consumer relations
 * (a refreshed Cell that is a provider/backend of a publication pulls in the
 * edges currently resolved to that publication and the key's declared edges),
 * iterated to a fixpoint and deduplicated. Each affected Cell is recomputed
 * once per refresh; unaffected Cells keep their desired entries, desired_round
 * and epoch. Business calls never scan the dependency graph and never call
 * kplug.deps: a business operation reads the committed view (or the gate's
 * cached versions); refresh is driven by change notifications/maintenance.
 * Refresh updates desired only; committed changes only on publish_view().
 *
 * Binding generations and resolution identity: each edge has binding_gen
 * starting at 1. A refresh keeps the current desired resolution (same
 * resolution_id and binding_gen) when the resolved identity is unchanged
 * (same state, provider/provider_gen, source, protocol identity, satisfied
 * capabilities, and for identity-sensitive/pinned-backend edges the same
 * backend/backend_gen); it mints a new resolution_id and binding_gen+1 when
 * the binding changes (including a provider generation change, identity-
 * sensitive backend switch, pin/protocol/capability/state change). For a
 * non-identity-sensitive broker edge, an internal backend switch that still
 * satisfies protocol and capabilities keeps the same resolution_id and
 * binding_gen (stable proxy hides the backend); backend fields are updated
 * only when backend_visible=1 and REVALIDATED is recorded. Committed entries
 * keep their old resolution records; when publish_view() replaces an entry,
 * the old one moves to retiring with its old provider/generation for cleanup.
 *
 * Stale/late resolution cannot overwrite a newer binding: provider_gen is
 * monotonic per key on replacement, binding_gen is monotonic per edge, a
 * refresh assigns a new round and publish_view() is a CAS on the committed
 * epoch/round; an older round or older provider generation is rejected rather
 * than overwriting the current state. A late-arriving provider/refresh only
 * changes desired for the next round.
 *
 * Views and publish: see kernel/views.h. get_view()/list_view_entries() read
 * the committed, desired or retiring sets; list operations fill up to cap
 * entries, return the total in *out_count, and return LV_E_ARENA_FULL with
 * reason CAPACITY / detail deps.list when the buffer is short (no partial
 * success). publish_view() is atomic: either the old committed epoch remains
 * or the entire new round becomes committed; a crash or failure before the
 * swap leaves the old view, never a mixed view. Persistent recovery of
 * declarations/committed epochs is M6b integration; kplug.deps is the
 * in-memory authority described here.
 *
 * ABI: LVMPS_DEPS_API_VERSION=1; struct_size must equal the current size;
 * reserved fields must be 0; configure() must succeed first. Error mapping
 * (closed lv_err/lv_reason set; stable detail tokens):
 *   bad args/struct_size/flags/reserved/zero realm/empty or too long strings/
 *   capability bounds                                 -> E_INTERNAL / INTERNAL
 *                                                        (deps.args)
 *   configure twice / not configured                 -> E_NOT_READY / NOT_READY
 *                                                        (deps.config)
 *   missing protocol identity (empty id/zero hash)   -> E_OUT_OF_SCOPE /
 *                                                        MISSING_COVERAGE
 *                                                        (deps.protocol_required)
 *   cell unknown (cfg.cells configured)              -> E_STALE_HANDLE /
 *                                                        HANDLE_STALE
 *                                                        (deps.cell_unknown)
 *   duplicate active (consumer, role, realm, key)    -> E_TYPE_MISMATCH /
 *                                                        TYPE_MISMATCH
 *                                                        (deps.edge_duplicate)
 *   unknown edge                                     -> E_STALE_HANDLE /
 *                                                        HANDLE_STALE
 *                                                        (deps.edge_unknown)
 *   edge already withdrawn                           -> E_STALE_HANDLE /
 *                                                        HANDLE_STALE
 *                                                        (deps.edge_withdrawn)
 *   edge generation CAS mismatch                     -> E_CONSTRAINT_CHANGED /
 *                                                        BINDING_STALE
 *                                                        (deps.edge_gen)
 *   provider absent on get/withdraw                  -> E_NOT_READY / NOT_READY
 *                                                        (deps.provider_absent)
 *   publication conflict (content changed for same
 *   provider_gen, or provider replacement with
 *   non-advancing provider_gen, or non-broker
 *   backend fields)                                  -> E_TYPE_MISMATCH /
 *                                                        TYPE_MISMATCH
 *                                                        (deps.publication_conflict
 *                                                         / deps.provider_gen)
 *   broker backend switch without REVALIDATED       -> E_NOT_READY / NOT_READY
 *                                                        (deps.revalidation_missing)
 *   expected provider_gen mismatch                   -> E_CONSTRAINT_CHANGED /
 *                                                        BINDING_STALE
 *                                                        (deps.provider_gen)
 *   publish expected_epoch mismatch                  -> E_CONSTRAINT_CHANGED /
 *                                                        BINDING_STALE
 *                                                        (deps.epoch)
 *   publish expected_round mismatch                  -> E_CONSTRAINT_CHANGED /
 *                                                        BINDING_STALE
 *                                                        (deps.round)
 *   desired contains mixed rounds                    -> E_TYPE_MISMATCH /
 *                                                        TYPE_MISMATCH
 *                                                        (deps.mixed_round)
 *   release without CLEANUP_VERIFIED                 -> E_OUT_OF_SCOPE /
 *                                                        OUT_OF_SCOPE
 *                                                        (deps.cleanup_unverified)
 *   release unknown / already released               -> E_STALE_HANDLE /
 *                                                        HANDLE_STALE
 *                                                        (deps.resolution_unknown)
 *   refresh with no changes and no REFRESH_ALL       -> E_INTERNAL / INTERNAL
 *                                                        (deps.args)
 *   capacity exhausted                               -> E_POOL_FULL / CAPACITY
 *                                                        (deps.capacity)
 *   list buffer too small (get/list/query ops)       -> E_ARENA_FULL / CAPACITY
 *                                                        (deps.list; total count
 *                                                         still reported)
 *   state/status detail on entries and edges          -> views.h tokens
 */
#ifndef LVMPS_KERNEL_DEPS_H
#define LVMPS_KERNEL_DEPS_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/views.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_DEPS_API_VERSION 1u
#define LVMPS_DEPS_OPS_SYMBOL "lvmps_deps_ops_v1"

#define LVMPS_DEPS_DEFAULT_MAX_EDGES 512u
#define LVMPS_DEPS_DEFAULT_MAX_PROVIDERS 256u
#define LVMPS_DEPS_DEFAULT_MAX_CELLS 256u

/* API/error detail tokens (entry state_detail tokens are in views.h). */
#define LVMPS_DEP_DETAIL_ARGS "deps.args"
#define LVMPS_DEP_DETAIL_CONFIG "deps.config"
#define LVMPS_DEP_DETAIL_CAPACITY "deps.capacity"
#define LVMPS_DEP_DETAIL_LIST "deps.list"
#define LVMPS_DEP_DETAIL_PROTOCOL_REQUIRED "deps.protocol_required"
#define LVMPS_DEP_DETAIL_CELL_UNKNOWN "deps.cell_unknown"
#define LVMPS_DEP_DETAIL_EDGE_DUPLICATE "deps.edge_duplicate"
#define LVMPS_DEP_DETAIL_EDGE_UNKNOWN "deps.edge_unknown"
#define LVMPS_DEP_DETAIL_EDGE_WITHDRAWN "deps.edge_withdrawn"
#define LVMPS_DEP_DETAIL_EDGE_GEN "deps.edge_gen"
#define LVMPS_DEP_DETAIL_PROVIDER_UNKNOWN "deps.provider_unknown"
#define LVMPS_DEP_DETAIL_PROVIDER_GEN "deps.provider_gen"
#define LVMPS_DEP_DETAIL_PUBLICATION_CONFLICT "deps.publication_conflict"
#define LVMPS_DEP_DETAIL_EPOCH "deps.epoch"
#define LVMPS_DEP_DETAIL_ROUND "deps.round"
#define LVMPS_DEP_DETAIL_MIXED_ROUND "deps.mixed_round"
#define LVMPS_DEP_DETAIL_CLEANUP_UNVERIFIED "deps.cleanup_unverified"
#define LVMPS_DEP_DETAIL_RESOLUTION_UNKNOWN "deps.resolution_unknown"

/* Provider publication flags. A broker backend switch (same provider and
 * provider_gen, different backend/backend_gen) must set BACKEND_REVALIDATED
 * and attach evidence that protocol compatibility and permissions were
 * revalidated for the new backend; otherwise announce_provider fails closed
 * and the old publication remains current. */
enum {
    LV_DEP_PROVIDER_FLAG_NONE = 0,
    LV_DEP_PROVIDER_FLAG_BACKEND_REVALIDATED = 1u << 0,
    LV_DEP_PROVIDER_FLAG_RESERVED_MASK = ~1u
};

/* Dependency edge D. Input to declare_edge: edge_id, edge_gen, active,
 * withdrawn_*, timestamps are ignored/assigned by the service. Consumer must
 * be a valid non-zero Cell (and exist in cfg.cells when configured). realm
 * must be non-zero; service_key, role and protocol.protocol_id non-empty and
 * bounded; protocol.content_hash non-zero; interface_hash 0 or exact. The
 * capability-name arrays must contain count non-empty bounded unique names.
 * PIN_PROVIDER requires required_provider non-zero; PIN_BACKEND requires
 * required_backend non-zero. constraint_ref is opaque (0 = none); it is
 * echoed into resolutions and never interpreted as authority. */
typedef struct lv_dep_edge {
    uint32_t struct_size;
    uint32_t flags; /* LV_DEP_EDGE_FLAG_* */
    uint64_t edge_id;
    uint64_t edge_gen;
    lv_cell_id consumer;
    const char *role;
    uint64_t realm;
    const char *service_key;
    lv_protocol_ref protocol;
    const char *const *required_capabilities;
    uint32_t required_capability_count;
    uint32_t optional_capability_count;
    const char *const *optional_capabilities;
    uint64_t constraint_ref;
    lv_cell_id required_provider;
    uint64_t required_provider_gen;
    lv_cell_id required_backend;
    uint64_t required_backend_gen;
    uint32_t active;           /* 1 active, 0 withdrawn */
    uint32_t withdrawn_reason; /* lv_reason */
    lv_op_id declared_op;
    lv_op_id withdrawn_op;
    lv_evidence evidence;
    lv_mono_time declared_at;
    lv_mono_time withdrawn_at;
    uint32_t reserved;
    uint32_t reserved2;
} lv_dep_edge;

/* Withdraw request. expected_edge_gen 0 accepts any current generation; a
 * non-zero value must equal the edge's current edge_gen. Withdrawal removes
 * the edge from the candidate index and from future desired computation; the
 * current committed view is untouched until refresh + publish_view, after
 * which the old entry moves to retiring when it carried a provider reference. */
typedef struct lv_dep_edge_withdraw {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t edge_id;
    uint64_t expected_edge_gen;
    lv_reason reason;
    uint32_t reserved;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
} lv_dep_edge_withdraw;

/* Provider publication: the current logical binding for (realm, service_key).
 * Input: publication_id and published_at are assigned by the service.
 * protocol must match the definition implemented by the provider (provider
 * Cell for DIRECT; broker Cell / current backend for BROKER). provider_gen is
 * non-zero and identifies the provider generation (slot binding generation
 * for a slot-backed provider); provider/backend Cell identities must be valid
 * non-zero. For DIRECT, backend/backend_gen must be zero and backend_visible
 * 0. For BROKER, backend/backend_gen may be zero (no current backend ->
 * consumers wait) and backend_visible says whether the backend identity/gen
 * is exposed. capabilities are the offered optional/required capability
 * names of the current provider/backend; callers requiring a capability not
 * listed are UNRESOLVABLE. Broker backend switch: same provider/provider_gen,
 * new backend (zero = no current backend) and greater backend_gen, REVALIDATED
 * flag set when the new backend is non-zero, evidence attached. */
typedef struct lv_dep_provider_publication {
    uint32_t struct_size;
    uint32_t flags; /* LV_DEP_PROVIDER_FLAG_* */
    uint64_t publication_id; /* out */
    uint64_t realm;
    const char *service_key;
    lv_protocol_ref protocol;
    uint32_t provider_kind; /* lv_dep_provider_kind: DIRECT or BROKER */
    uint32_t reserved;
    lv_cell_id provider; /* direct provider or stable broker Cell */
    uint64_t provider_gen;
    uint64_t slot_id;
    uint64_t slot_epoch;
    lv_cell_id backend; /* broker current backend; zero if direct/none */
    uint64_t backend_gen; /* zero if direct/none */
    uint32_t backend_visible;
    uint32_t capability_count;
    const char *const *capabilities;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    lv_mono_time published_at; /* out */
    uint32_t reserved2;
    uint32_t reserved3;
} lv_dep_provider_publication;

typedef struct lv_dep_provider_withdraw {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t realm;
    const char *service_key;
    uint64_t expected_provider_gen; /* 0 = any; else must match current */
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    uint32_t reserved;
    uint32_t reserved2;
} lv_dep_provider_withdraw;

/* Change keys driving incremental refresh (MPS-37). Kinds:
 *   PROTOCOL_DEFINITION: protocol_id (required), protocol_version/content_hash
 *     (new identity; version 0 = any); affects active edges whose required
 *     protocol_id (and version when non-zero) matches, in realm when non-zero.
 *   PROTOCOL_INSTANCE: realm + service_key (or protocol_id when key empty);
 *     affects edges in that realm/key.
 *   PROVIDER: realm + service_key and/or provider/provider_gen; affects edges
 *     for that key plus actual references bound to provider/provider_gen.
 *   REALM_MAPPING: realm (+ optional service_key); affects edges of that
 *     realm/key.
 *   TASK_PLAN: consumer Cell (+ optional realm/key); affects that consumer's
 *     edges.
 * Unspecified fields (zero/empty) act as wildcards only where noted; an
 * all-wildcard change is rejected with deps.args. Change keys are deduplicated
 * by canonical identity before propagation. */
typedef enum lv_dep_change_kind {
    LV_DEP_CHANGE_NONE = 0,
    LV_DEP_CHANGE_PROTOCOL_DEFINITION = 1,
    LV_DEP_CHANGE_PROTOCOL_INSTANCE = 2,
    LV_DEP_CHANGE_PROVIDER = 3,
    LV_DEP_CHANGE_REALM_MAPPING = 4,
    LV_DEP_CHANGE_TASK_PLAN = 5
} lv_dep_change_kind;

typedef struct lv_dep_change {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t kind;  /* lv_dep_change_kind */
    uint32_t reserved;
    uint64_t realm;
    const char *service_key;
    const char *protocol_id;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    lv_cell_id provider;
    uint64_t provider_gen;
    lv_cell_id consumer;
    lv_evidence evidence;
} lv_dep_change;

enum {
    LV_DEP_REFRESH_NONE = 0,
    LV_DEP_REFRESH_ALL = 1u << 0, /* ignore changes and recompute all edges */
    LV_DEP_REFRESH_RESERVED_MASK = ~1u
};

typedef struct lv_dep_refresh_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_DEP_REFRESH_* */
    const lv_dep_change *changes;
    uint32_t change_count;
    lv_op_id op;
    lv_cell_id actor;
} lv_dep_refresh_request;

/* Refresh result. affected_count is the total size of the recomputed closure
 * (always deduplicated); the caller-provided array receives the first
 * affected_returned entries (<= cap). A short affected array is NOT an error:
 * refresh performs all updates and reports the total. changed_count counts
 * affected cells whose desired entries/states differ from before the refresh.
 * Per-status counts refer to the resulting desired views of affected cells.
 * round is the resolution round assigned to the refreshed entries (0 when
 * nothing was affected). Unaffected cells keep their desired_round and
 * entries unchanged. */
typedef struct lv_dep_refresh_result {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t round;
    uint32_t changes_received;
    uint32_t changes_unique;
    uint32_t changes_collapsed;
    uint32_t affected_count;
    uint32_t affected_returned;
    uint32_t changed_count;
    uint32_t satisfied_cells;
    uint32_t unsatisfied_cells;
    uint32_t conflicted_cells;
    uint32_t unresolvable_cells;
    uint32_t cycle_cells;
    uint32_t empty_cells;
    uint32_t reserved;
    lv_diag diag;
} lv_dep_refresh_result;

/* Actual-reference index entry: a committed or retiring resolution bound to a
 * provider/generation. Used to stop new admission, drain and clean up; it
 * includes retiring references and is not limited to still-accepting users. */
typedef struct lv_dep_actual_ref {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t placement; /* lv_view_kind: COMMITTED or RETIRING */
    uint32_t state;     /* lv_dep_state */
    lv_cell_id consumer;
    uint64_t edge_id;
    uint64_t resolution_id;
    uint64_t binding_gen;
    uint64_t provider_gen;
    lv_cell_id provider;
    lv_cell_id backend;
    uint64_t backend_gen;
    uint64_t view_epoch;
    uint64_t realm;
    const char *service_key;
    uint32_t reserved;
    uint32_t reserved2;
} lv_dep_actual_ref;

/* Query for actual_refs. provider must be non-zero; provider_gen must be
 * non-zero (0 is rejected: querying "any generation" would let an old
 * generation be cleaned by a new-generation scan). backend/backend_gen are
 * optional filters (both zero = match any backend; for a direct provider they
 * must be zero). Both committed and retiring references are always returned;
 * there is no option to restrict the result to still-accepting consumers. */
typedef struct lv_dep_ref_query {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id provider;
    uint64_t provider_gen;
    lv_cell_id backend;
    uint64_t backend_gen;
    uint32_t reserved;
    uint32_t reserved2;
} lv_dep_ref_query;

typedef struct lv_deps_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_cell_core *cells;   /* optional; when set, Cell existence/readiness checked */
    lv_fault_log *faults;  /* optional; fault context only */
    uint32_t max_edges;
    uint32_t max_providers;
    uint32_t max_cells;
    uint32_t reserved;
} lv_deps_config;

typedef struct lv_deps_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t edges_total;
    uint32_t edges_active;
    uint32_t edges_withdrawn;
    uint32_t providers_current;
    uint32_t views;
    uint64_t declarations;
    uint64_t withdrawals;
    uint64_t provider_announces;
    uint64_t provider_withdrawals;
    uint64_t backend_switches;
    uint64_t resolves;
    uint64_t refreshes;
    uint64_t changes;
    uint64_t changes_collapsed;
    uint64_t affected_cells;
    uint64_t changed_cells;
    uint64_t publishes;
    uint64_t published_epochs;
    uint64_t retiring_added;
    uint64_t retiring_released;
    uint64_t cycle_detections;
    uint64_t conflict_states;
    uint64_t unresolvable_states;
    uint64_t unsatisfied_states;
    uint64_t stale_epoch_rejects;
    uint64_t stale_provider_rejects;
    uint64_t capacity_rejects;
    uint64_t args_rejects;
} lv_deps_stats;

/* kplug.deps operations (symbol lvmps_deps_ops_v1). All operations are
 * linearizable and invoke no plugin callbacks. configure() must succeed once
 * before other calls. List convention for get/list/candidate_index/actual_refs:
 * *out_count always receives the total; if cap is short, fills cap entries and
 * returns LV_E_ARENA_FULL with reason CAPACITY / detail deps.list (no partial
 * success). refresh() is the one exception (see lv_dep_refresh_result).
 *
 *   declare_edge/withdraw_edge/announce_provider/withdraw_provider mutate the
 *     catalog only; they do not publish views. Callers refresh() and then
 *     publish_view() at a safe boundary.
 *   resolve_service(edge) is a pure single-edge resolution against the current
 *     catalog and committed provider readiness; it mutates nothing and returns
 *     resolution_id=0/edge_id=0/round=0/binding_gen=0. It never reports CYCLE
 *     (cycle analysis is view-level, in refresh); all other states/details
 *     match refresh's per-edge resolution.
 *   refresh() updates desired only and returns the deduplicated affected
 *     closure; publish_view() switches desired to committed atomically;
 *     get_view()/list_view_entries() expose desired, committed and retiring;
 *     release_retiring() drops one retiring entry only after cleanup is
 *     verified by the caller.
 */
typedef struct lv_deps_ops {
    uint32_t api_version; /* LVMPS_DEPS_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_deps_config *cfg, lv_diag *diag);
    lv_err (*declare_edge)(void *ctx, const lv_dep_edge *edge,
                           lv_dep_edge *out, lv_diag *diag);
    lv_err (*withdraw_edge)(void *ctx, const lv_dep_edge_withdraw *request,
                            lv_dep_edge *out, lv_diag *diag);
    lv_err (*get_edge)(void *ctx, uint64_t edge_id, lv_dep_edge *out,
                       lv_diag *diag);
    lv_err (*list_edges)(void *ctx, const lv_cell_id *consumer,
                         lv_dep_edge *out, size_t cap, size_t *out_count,
                         lv_diag *diag);
    lv_err (*announce_provider)(void *ctx,
                                const lv_dep_provider_publication *pub,
                                lv_dep_provider_publication *out,
                                lv_diag *diag);
    lv_err (*withdraw_provider)(void *ctx,
                                const lv_dep_provider_withdraw *request,
                                lv_diag *diag);
    lv_err (*get_provider)(void *ctx, uint64_t realm,
                           const char *service_key,
                           lv_dep_provider_publication *out, lv_diag *diag);
    lv_err (*resolve_service)(void *ctx, const lv_dep_edge *edge,
                              lv_resolution_binding *out, lv_diag *diag);
    /* affected may be NULL when affected_cap == 0; refresh still applies all
     * updates and reports totals. */
    lv_err (*refresh)(void *ctx, const lv_dep_refresh_request *request,
                      lv_dep_refresh_result *out, lv_cell_id *affected,
                      size_t affected_cap, lv_diag *diag);
    lv_err (*get_view)(void *ctx, lv_cell_id cell, lv_view_info *out,
                       lv_diag *diag);
    lv_err (*list_view_entries)(void *ctx, lv_cell_id cell, uint32_t kind,
                                lv_view_entry *out, size_t cap,
                                size_t *out_count, lv_diag *diag);
    lv_err (*publish_view)(void *ctx,
                           const lv_view_publish_request *request,
                           lv_view_publish_result *out, lv_diag *diag);
    lv_err (*release_retiring)(void *ctx,
                               const lv_deps_release_retiring *request,
                               lv_diag *diag);
    lv_err (*candidate_index)(void *ctx, uint64_t realm,
                              const char *service_key, lv_dep_edge *out,
                              size_t cap, size_t *out_count, lv_diag *diag);
    lv_err (*actual_refs)(void *ctx, const lv_dep_ref_query *query,
                          lv_dep_actual_ref *out, size_t cap,
                          size_t *out_count, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_deps_stats *out, lv_diag *diag);
} lv_deps_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_DEPS_H */

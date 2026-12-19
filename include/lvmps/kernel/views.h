/* lv-MPS v1.11 public contract: dependency resolution bindings and execution
 * domain views (D/R/V: R and V records; kplug.deps; M5).
 *
 * Layer: kernel (shared declaration data for kernel plugins; kplug.deps is
 * the authority for views). Maturity: M5 new contract (M5.1, pending lead
 * freeze). M1-M4/M6b headers and semantics are unchanged.
 *
 * This header defines the resolved binding R and the execution-domain view V
 * (desired / committed / retiring plus epoch and status). Dependency edges D,
 * provider publications, indexes, refresh and the kplug.deps operations live in
 * kernel/deps.h, which includes this header. D13 v1.11 9.1/9.2/20.1-20.3;
 * MPS-03/10/36/37.
 *
 * Ownership and epoch (D13 9.1/20.1):
 *   - Every Cell owns its own view, epoch and state set. Parent and child may
 *     share read-only definitions, but a parent's committed change never
 *     silently replaces a child's committed view; each child switches at its
 *     own admission point or exits. No operation in kplug.deps writes another
 *     Cell's view.
 *   - committed is frozen within one epoch. Active operations read only the
 *     committed view. Changes are written to desired only; a new epoch becomes
 *     committed only when publish_view() switches atomically at a safe
 *     boundary. Two resolution rounds are never mixed: every resolution entry
 *     carries the round in which it was computed, and a view is published from
 *     exactly one round.
 *   - A late/stale resolution cannot overwrite a newer binding: binding_gen is
 *     monotonic per edge, provider_gen is monotonic per key on replacement,
 *     and publish_view() is a CAS on the committed epoch/round. An older
 *     round is rejected, not merged; a late provider only changes desired for
 *     the next round.
 *   - retiring keeps old provider generations and old references for cleanup
 *     only (old provider exit order: withdraw discoverability, notify actual
 *     users, wait for release/handover of original-generation references,
 *     settle local in-flight work, run local disposal, release upstream
 *     references). Retiring entries are never used for new admission and are
 *     never dropped implicitly; release_retiring() requires explicit evidence
 *     that cleanup completed.
 *   - View state distinguishes SATISFIED, UNSATISFIED (waiting), CONFLICT,
 *     UNRESOLVABLE and CYCLE. An empty set never represents failure: a view
 *     with declared edges always carries an entry per edge (including
 *     waiting/unresolved entries); EMPTY is reserved for zero declared edges.
 *   - Dependency availability is not authority: a SATISFIED view means the
 *     service can be resolved; every governed operation still passes the gate,
 *     type/ownership checks, authorization and constraint checks. A refresh
 *     never substitutes for authorization or constraint updates.
 *
 * Provider, proxy and identity sensitivity (D13 10.3/20.2):
 *   - Resolution order: service key -> logical realm -> direct provider or
 *     stable broker -> provider identity/generation. A realm is mandatory in
 *     every edge, resolution, publication and query; there is no bare-name
 *     resolve operation and resolution never falls back to another realm.
 *   - For a direct binding, provider is the direct provider Cell and
 *     provider_gen is the provider generation observed (slot binding
 *     generation or equivalent). For a stable broker binding, provider is the
 *     broker Cell and provider_gen is the broker binding generation
 *     (binding_gen is unchanged when the broker switches internal backends).
 *     backend/backend_gen expose the broker's current backend when the broker
 *     publishes backend_visible=1.
 *   - An identity-sensitive edge requires the backend identity/generation to
 *     be visible; a broker that hides its backend cannot satisfy it
 *     (UNRESOLVABLE, deps.identity_hidden). Any backend change for an
 *     identity-sensitive edge or for a pinned backend produces a new
 *     resolution (binding_gen advances) and is therefore visible to the
 *     consumer.
 *   - For a non-identity-sensitive edge whose protocol permits a stable proxy,
 *     an internal backend switch that still satisfies the required protocol
 *     and capabilities does not force the consumer to reinstall: the same
 *     resolution (same resolution_id/binding_gen/provider/provider_gen) is
 *     kept after protocol/permission revalidation. An incompatible backend
 *     produces a new resolution in CONFLICT/UNRESOLVABLE state.
 *   - Provider generations are part of identity: replacing a provider with a
 *     new generation (even with the same name, protocol and value) is a
 *     binding change and advances binding_gen.
 *
 * State mapping (per entry):
 *   SATISFIED          required/optional edge resolved to a live provider that
 *                      satisfies protocol identity, capabilities and pins.
 *   OPTIONAL_ABSENT    optional edge with no provider; declared optional
 *                      default applies; it does not fail the view and never
 *                      widens authority.
 *   UNSATISFIED        required edge waiting: provider absent, provider Cell
 *                      not ready, or broker backend absent. May become
 *                      satisfied by a later refresh.
 *   CONFLICT           definite incompatibility: pinned provider/backend does
 *                      not match, or the key's current provider implements a
 *                      different protocol definition/interface than required.
 *   UNRESOLVABLE       cannot resolve under current rules: unknown realm,
 *                      missing protocol definition, required capability not
 *                      offered, identity-sensitive edge behind a hidden
 *                      backend, or revalidation missing.
 *   CYCLE              required dependencies form a cycle with a concrete chain
 *                      (cells[] and edge_ids[]); no infinite retry.
 *   RETIRING           old committed resolution kept for cleanup only.
 *
 * View status aggregation over an entry set (committed or desired):
 *   EMPTY            zero declared edges (legitimately empty, not failure)
 *   SATISFIED        no CYCLE/CONFLICT/UNRESOLVABLE entry and every required
 *                    entry is SATISFIED (optional entries may be
 *                    OPTIONAL_ABSENT)
 *   UNSATISFIED      otherwise, at least one required entry UNSATISFIED
 *   CONFLICT         no CYCLE, at least one CONFLICT
 *   UNRESOLVABLE     no CYCLE/CONFLICT, at least one UNRESOLVABLE
 *   CYCLE            at least one CYCLE entry (highest precedence)
 *   Precedence: CYCLE > CONFLICT > UNRESOLVABLE > UNSATISFIED > SATISFIED.
 *   Before the first refresh, declared_edges > 0 yields desired UNSATISFIED
 *   with desired_round == 0 and desired_count == 0. Before the first publish,
 *   epoch == 0 and status is EMPTY if there are no declared edges, otherwise
 *   UNSATISFIED.
 *
 * Cycle chain encoding: cycle_len entries (1..LVMPS_VIEW_MAX_CYCLE);
 * cycle_cells[i] requires service through cycle_edge_ids[i] whose candidate
 * provider is cycle_cells[(i + 1) % cycle_len]. A longer cycle is reported as
 * the prefix that closes back to cycle_cells[0] when that fits; otherwise
 * CYCLE is still set and cycle_len is 0 (chain truncated, detail deps.cycle).
 *
 * Error mapping for the kplug.deps operations is defined in kernel/deps.h.
 * Detail tokens used in resolution state_detail are listed below; a
 * non-satisfied entry always carries a static token, a satisfied entry uses
 * NULL.
 */
#ifndef LVMPS_KERNEL_VIEWS_H
#define LVMPS_KERNEL_VIEWS_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_VIEW_MAX_CYCLE 16u
#define LVMPS_DEP_SERVICE_KEY_MAX 96u
#define LVMPS_DEP_ROLE_MAX 64u
#define LVMPS_DEP_PROTOCOL_ID_MAX 96u
#define LVMPS_DEP_CAPABILITY_MAX 32u
#define LVMPS_DEP_CAPABILITY_NAME_MAX 64u

/* Static detail tokens for resolution entries (state_detail) and errors. */
#define LVMPS_DEP_DETAIL_PROVIDER_ABSENT "deps.provider_absent"
#define LVMPS_DEP_DETAIL_PROVIDER_NOT_READY "deps.provider_not_ready"
#define LVMPS_DEP_DETAIL_BACKEND_ABSENT "deps.backend_absent"
#define LVMPS_DEP_DETAIL_IDENTITY_HIDDEN "deps.identity_hidden"
#define LVMPS_DEP_DETAIL_PROTOCOL_CONFLICT "deps.protocol_conflict"
#define LVMPS_DEP_DETAIL_INTERFACE_CONFLICT "deps.interface_conflict"
#define LVMPS_DEP_DETAIL_CAPABILITY_MISSING "deps.capability_missing"
#define LVMPS_DEP_DETAIL_PIN_CONFLICT "deps.pin_conflict"
#define LVMPS_DEP_DETAIL_BACKEND_PIN_CONFLICT "deps.backend_pin_conflict"
#define LVMPS_DEP_DETAIL_REVALIDATION_MISSING "deps.revalidation_missing"
#define LVMPS_DEP_DETAIL_OPTIONAL_ABSENT "deps.optional_absent"
#define LVMPS_DEP_DETAIL_CYCLE "deps.cycle"
#define LVMPS_DEP_DETAIL_CONFLICT "deps.conflict"

/* View kinds. Desired is the candidate next view, committed is the active
 * frozen view, retiring carries old cleanup references. */
typedef enum lv_view_kind {
    LV_VIEW_KIND_DESIRED = 1,
    LV_VIEW_KIND_COMMITTED = 2,
    LV_VIEW_KIND_RETIRING = 3
} lv_view_kind;

/* Per-entry state. RETIRING is used only for entries listed as RETIRING. */
typedef enum lv_dep_state {
    LV_DEP_STATE_NONE = 0,
    LV_DEP_STATE_UNSATISFIED = 1,
    LV_DEP_STATE_SATISFIED = 2,
    LV_DEP_STATE_OPTIONAL_ABSENT = 3,
    LV_DEP_STATE_CONFLICT = 4,
    LV_DEP_STATE_UNRESOLVABLE = 5,
    LV_DEP_STATE_CYCLE = 6,
    LV_DEP_STATE_RETIRING = 7
} lv_dep_state;

/* Overall view status (see header comment for aggregation). */
typedef enum lv_view_status {
    LV_VIEW_STATUS_NONE = 0,
    LV_VIEW_STATUS_EMPTY = 1,
    LV_VIEW_STATUS_SATISFIED = 2,
    LV_VIEW_STATUS_UNSATISFIED = 3,
    LV_VIEW_STATUS_CONFLICT = 4,
    LV_VIEW_STATUS_UNRESOLVABLE = 5,
    LV_VIEW_STATUS_CYCLE = 6
} lv_view_status;

/* Provider kind values mirror lv_provider_kind (kernel/slots.h) without
 * making this header depend on the slots contract: 1 = direct provider,
 * 2 = stable broker. */
typedef enum lv_dep_provider_kind {
    LV_DEP_PROVIDER_NONE = 0,
    LV_DEP_PROVIDER_DIRECT = 1,
    LV_DEP_PROVIDER_BROKER = 2
} lv_dep_provider_kind;

/* Resolution source: direct provider binding or stable broker. */
typedef enum lv_resolution_source {
    LV_RESOLUTION_SOURCE_NONE = 0,
    LV_RESOLUTION_SOURCE_DIRECT = 1,
    LV_RESOLUTION_SOURCE_BROKER = 2
} lv_resolution_source;

/* Edge policy flags (shared by lv_dep_edge in kernel/deps.h and the user
 * declaration in plugin/dependencies.h; same numeric values, documented
 * mapping). PIN_PROVIDER requires required_provider; PIN_BACKEND requires
 * required_backend and only applies to a broker binding. */
enum {
    LV_DEP_EDGE_FLAG_NONE = 0,
    LV_DEP_EDGE_FLAG_REQUIRED = 1u << 0,           /* else optional */
    LV_DEP_EDGE_FLAG_IDENTITY_SENSITIVE = 1u << 1, /* backend change visible */
    LV_DEP_EDGE_FLAG_PIN_PROVIDER = 1u << 2,       /* exact provider */
    LV_DEP_EDGE_FLAG_PIN_BACKEND = 1u << 3,        /* exact broker backend */
    LV_DEP_EDGE_FLAG_RESERVED_MASK = ~0x0Fu
};

/* Resolution flags (R.flags). */
enum {
    LV_RESOLUTION_FLAG_NONE = 0,
    LV_RESOLUTION_FLAG_IDENTITY_SENSITIVE = 1u << 0,
    LV_RESOLUTION_FLAG_PIN_PROVIDER = 1u << 1,
    LV_RESOLUTION_FLAG_PIN_BACKEND = 1u << 2,
    LV_RESOLUTION_FLAG_BACKEND_VISIBLE = 1u << 3, /* backend/backend_gen exposed */
    LV_RESOLUTION_FLAG_STABLE_PROXY = 1u << 4,    /* resolved through broker */
    LV_RESOLUTION_FLAG_REVALIDATED = 1u << 5,     /* revalidated after backend switch */
    LV_RESOLUTION_FLAG_RESERVED_MASK = ~0x3Fu
};

/* Resolved binding R (D13 20.1). A copy returned from kplug.deps is
 * self-contained except for borrowed strings and capability-name arrays, which
 * are owned by the service and valid while it is loaded. resolution_id is a
 * service-unique binding record id; binding_gen is monotonic per edge and
 * starts at 1; round is the resolution round in which R was computed; view
 * epoch is recorded by the enclosing view entry/record, not here.
 *
 * For non-satisfied states, provider/provider_gen/backend/backend_gen are zero
 * unless a candidate provider was identified; state_detail carries a static
 * detail token. last_error/last_reason mirror the resolution failure. For
 * SATISFIED and OPTIONAL_ABSENT, last_error is LV_OK and state_detail NULL.
 * For RETIRING, state is LV_DEP_STATE_RETIRING, the old provider fields are
 * preserved, and the entry is a cleanup reference only.
 *
 * backend_visible is 1 only for a broker binding whose current backend
 * identity/generation is exposed; it is 0 for direct bindings. An
 * identity-sensitive broker resolution must have backend_visible==1 and a
 * non-zero backend/backend_gen. For a non-identity-sensitive broker the
 * backend fields may be zero (hidden); the resolution is still bound to the
 * broker identity and provider_gen.
 */
typedef struct lv_resolution_binding {
    uint32_t struct_size;
    uint32_t flags; /* LV_RESOLUTION_FLAG_* */
    uint64_t resolution_id;
    uint64_t edge_id;
    uint64_t edge_gen;
    uint64_t binding_gen;
    uint64_t round;
    lv_cell_id consumer;
    const char *role;
    uint64_t realm;
    const char *service_key;
    lv_protocol_ref protocol;
    const char *const *required_capabilities;
    uint32_t required_capability_count;
    uint32_t optional_capability_count;
    const char *const *optional_capabilities;
    uint64_t constraint_ref; /* opaque requirement; never authority */
    uint32_t source;         /* lv_resolution_source */
    uint32_t provider_kind;  /* lv_dep_provider_kind */
    lv_cell_id provider;
    uint64_t provider_gen;
    uint64_t slot_id;
    uint64_t slot_epoch;
    lv_cell_id backend;
    uint64_t backend_gen;
    uint32_t backend_visible;
    uint32_t state;       /* lv_dep_state */
    lv_err last_error;
    uint32_t last_reason; /* lv_reason */
    const char *state_detail; /* static token; NULL when satisfied */
    lv_evidence evidence;
    lv_mono_time resolved_at;
    uint32_t reserved;
    uint32_t reserved2;
} lv_resolution_binding;

/* View entry: one resolved (or waiting/unresolved) R plus its placement.
 * view_epoch is the committed epoch in which the entry was placed (committed
 * entries) or from which it was retired (retiring entries); it is 0 for
 * desired entries. flags is reserved (must be 0). */
typedef struct lv_view_entry {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t kind;       /* lv_view_kind */
    uint32_t state;      /* lv_dep_state; same as resolution.state */
    uint64_t view_epoch; /* 0 for desired; committed/old epoch otherwise */
    lv_resolution_binding resolution;
} lv_view_entry;

/* View summary. epoch is the committed epoch (0 = never published).
 * desired_round is the round of the current desired entries (0 = not yet
 * refreshed); committed_round is the round committed at epoch. cycle_* report
 * the concrete cycle chain when status or desired_status is CYCLE (desired
 * chain preferred, then committed); cycle_source is the lv_view_kind that
 * reported the chain or 0. declared_edges counts active (non-withdrawn) edges
 * of the consumer. Counts are totals, not bounded by caller buffers. */
typedef struct lv_view_info {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    uint64_t epoch;
    uint64_t desired_round;
    uint64_t committed_round;
    uint32_t status;
    uint32_t desired_status;
    uint32_t declared_edges;
    uint32_t committed_count;
    uint32_t desired_count;
    uint32_t retiring_count;
    uint32_t cycle_len;
    uint32_t cycle_source;
    lv_cell_id cycle_cells[LVMPS_VIEW_MAX_CYCLE];
    uint64_t cycle_edge_ids[LVMPS_VIEW_MAX_CYCLE];
    lv_mono_time published_at;
    lv_mono_time desired_at;
    uint32_t reserved;
    uint32_t reserved2;
} lv_view_info;

/* Publish request: switch the current desired round to committed at a safe
 * boundary (no active operation may still read the old committed view; the
 * caller/coordinator guarantees the boundary). expected_epoch must equal the
 * current committed epoch (CAS) else E_CONSTRAINT_CHANGED / deps.epoch;
 * expected_round 0 selects the current desired round, non-zero must match it
 * else deps.round. Publishing an UNSATISFIED/CONFLICT/... view is allowed (the
 * committed view then reports that status and activation must refuse); it is
 * never silently treated as satisfied. If desired_round == committed_round
 * (nothing new to publish), the call is a no-op with published=0 and unchanged
 * epoch. Otherwise the epoch advances by 1 atomically: committed entries
 * absent from the new committed set move to retiring when they carried a
 * provider reference (provider/provider_gen non-zero) and are dropped
 * otherwise; entries referencing the same resolution identity stay committed.
 * Old retiring entries are never dropped by a publish. */
typedef struct lv_view_publish_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    uint64_t expected_epoch;
    uint64_t expected_round;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    uint32_t reserved;
    uint32_t reserved2;
} lv_view_publish_request;

typedef struct lv_view_publish_result {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t published;        /* 1 = new epoch; 0 = no unpublished desired */
    uint32_t retired_added;    /* old committed entries moved to retiring */
    uint32_t retired_dropped;  /* old unresolved entries dropped (no refs) */
    uint32_t status;           /* committed status after the call */
    uint32_t desired_status;   /* desired status after the call */
    uint32_t reserved;
    uint64_t old_epoch;
    uint64_t new_epoch;
    uint64_t round;
    lv_diag diag;
} lv_view_publish_result;

/* Release one retiring entry after cleanup. The caller must have verified that
 * the old binding generation has zero live references/leases and completed
 * local cleanup; flags must include LV_DEPS_RELEASE_CLEANUP_VERIFIED (else
 * E_OUT_OF_SCOPE / deps.cleanup_unverified). expected_binding_gen must equal
 * the retaining entry's binding_gen. A retiring entry is never released
 * automatically and release is one-time; a second release is
 * E_STALE_HANDLE / deps.resolution_unknown. An entry whose old generation
 * still has live references must not be released; kplug.deps records the
 * caller's verification and evidence and does not infer drain from time. */
enum {
    LV_DEPS_RELEASE_NONE = 0,
    LV_DEPS_RELEASE_CLEANUP_VERIFIED = 1u << 0,
    LV_DEPS_RELEASE_RESERVED_MASK = ~1u
};

typedef struct lv_deps_release_retiring {
    uint32_t struct_size;
    uint32_t flags; /* must include CLEANUP_VERIFIED */
    lv_cell_id cell;
    uint64_t resolution_id;
    uint64_t expected_binding_gen;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    uint32_t reserved;
    uint32_t reserved2;
} lv_deps_release_retiring;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_VIEWS_H */

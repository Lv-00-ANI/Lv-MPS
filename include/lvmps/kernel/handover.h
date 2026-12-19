/* lv-MPS v1.11 public contract: slot handover (kplug.slots_handover handover part).
 *
 * Layer: kernel (same kplug.slots_handover instance as kernel/slots.h).
 * Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * A handover moves one slot's service right from the old provider to a
 * candidate in phases (D13 10.2/10.5; MPS-11/47):
 *
 *   prepare : candidate verified; old admission closed; phase DRAINING.
 *   drain   : old in-flight, delayed writes and background work all zero;
 *             baseline frozen; phase DRAINED.
 *   fence   : target not expired and state/rights taken over; the single
 *             atomic publish point; candidate becomes the only trial provider
 *             at binding_gen+1; phase FENCED.
 *   commit  : target generation still valid, decision verifiable; external
 *             effects allowed; phase COMMITTED; in-bound abort no longer
 *             possible.
 *   retire  : old references zero; old write right revoked; cleanup accounted;
 *             phase RETIRED.
 *   abort   : only before commit; candidate stopped and reversed; old provider
 *             republished with a NEW binding generation (or the unexpired
 *             original binding retained when no switch occurred); phase
 *             ABORTED. If restore/cleanup fails, phase ISOLATED: no new
 *             rights are issued until recovery; the failure is never reported
 *             as a successful withdrawal.
 *
 * Service right vs lifecycle/control: a handover transfers the SLOT service
 * right only. It never changes lifecycle ownership, domain/control ownership,
 * type/checker definitions or authorization records. A meta-protocol control
 * transfer reuses the same prepare/takeover/publish/commit discipline, but
 * its controller switch is committed by the protocol system install_meta; a
 * handover of a meta slot does not by itself change the controller.
 *
 * Compatibility (MPS-47): an ORDINARY handover requires identical:
 *   - type pins (id, version, content_hash),  - auth / constraint / disposal
 *     versions,                              - mode,
 *   - protocol definition content_hash,      - protocol interface_hash,
 *   - handover class rules (see below).
 * Type, checker, authorization or required-interface changes are NOT silently
 * crossed by an ordinary handover. A CONTROLLED_UPDATE handover carries a
 * governed binding-update operation and evidence; the old instance keeps its
 * old type pin, the new instance uses the new one, and every changed binding
 * must be verified by the revalidation hook at fence and commit. Even a
 * controlled update never crosses a changed required interface: that requires
 * reclassification and a new assembly plan. Handover class rules:
 *   UNKNOWN never handovers; REINIT_ONLY requires STATE_LOSS_ACK and declares
 *   state loss; SERIALIZABLE requires state_export/state_restore callbacks;
 *   converting SERIALIZABLE to REINIT_ONLY additionally requires STATE_LOSS_ACK.
 *   Capability additions with the same interface/semantics may be accepted
 *   only with DEFINITION_ADDITIVE + protocol-compat evidence.
 *
 * Revalidation: the configured revalidate hook is called at prepare, fence and
 * commit (and abort when restoring the old provider). It must re-check the
 * current authorization/lease/quota/type/checker/mode bindings and return a
 * gate-shaped lv_hook_decision. Absence of a hook fails configure; a
 * non-LEGAL/non-OK decision fails closed at that phase and never commits.
 * The handover record stores the decision evidence. The hook is called
 * outside any handover lock; it must not re-enter the same handover.
 *
 * Drain: the configured probe reports delayed-write/background counts for both
 * the old and new sides; the engine adds live slot leases per binding
 * generation from the shared slots registry. DRAINED is declared only when
 * old in-flight, delayed writes and background work are all zero. "No writes
 * for a while", a timeout or a cancelled caller is never proof of drain.
 *
 * ABI: LVMPS_HANDOVER_API_VERSION=1; struct_size must equal the current size;
 * reserved fields must be 0. configure() must succeed first; slots ops and
 * handover ops must come from the same kplug.slots_handover instance.
 * Error mapping:
 *   bad args/struct_size/flags/reserved/zero ids   -> E_INTERNAL (handover.args)
 *   unknown handover id                            -> E_STALE_HANDLE (handover.unknown)
 *   unknown slot / binding gen mismatch            -> E_STALE_HANDLE (handover.slot)
 *   candidate Cell unknown/dead/not in realm/same
 *     as old provider                               -> E_STALE_HANDLE or
 *                                                      E_OUT_OF_SCOPE (handover.provider)
 *   unknown/unsupported handover class             -> E_NOT_READY (handover.class)
 *   compatibility violation (type/auth/constraint/
 *     disposal/mode/interface/definition change)    -> E_TYPE_MISMATCH,
 *                                                      E_CONSTRAINT_CHANGED or
 *                                                      E_OUT_OF_SCOPE (handover.compat)
 *   governance control missing/invalid/stale        -> E_INTERNAL or E_OUT_OF_SCOPE
 *                                                      (handover.control)
 *   revalidate hook absent/non-LEGAL/non-OK         -> E_NOT_READY (absent),
 *                                                      hook status or E_OUT_OF_SCOPE
 *                                                      (PROBLEM) / E_UNJUDGED
 *                                                      (UNDECIDABLE); detail
 *                                                      handover.revalidate
 *   drain not complete (call again)                -> LV_OK with phase DRAINING
 *                                                      and counts; never DRAINED
 *   abort/fence/retire prerequisite not met
 *     (candidate or old still in flight, decision
 *     unknown, phase mismatch)                      -> E_DRAINING / E_NOT_READY
 *                                                      (handover.drain /
 *                                                      handover.decision /
 *                                                      handover.phase)
 *   abort after COMMITTED or retire before COMMITTED -> E_NOT_READY (handover.phase)
 *   state export/restore failure                    -> E_ARENA_FULL or callback
 *                                                      status (handover.baseline)
 *   restore/revalidate/cleanup failure on abort     -> abort returns error and
 *                                                      phase becomes ISOLATED
 *                                                      (out->phase); no virtual
 *                                                      rollback
 *   retire with residual cleanup                    -> error + retire_pending=1,
 *                                                      phase stays COMMITTED;
 *                                                      retry allowed; old never
 *                                                      reopens
 *   capacity exhausted                              -> E_POOL_FULL (handover.capacity)
 */
#ifndef LVMPS_KERNEL_HANDOVER_H
#define LVMPS_KERNEL_HANDOVER_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/slots.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_HANDOVER_API_VERSION 1u
#define LVMPS_HANDOVER_OPS_SYMBOL "lvmps_handover_ops_v1"
#define LVMPS_HANDOVER_MAX 32u

#define LVMPS_DETAIL_HANDOVER_ARGS "handover.args"
#define LVMPS_DETAIL_HANDOVER_UNKNOWN "handover.unknown"
#define LVMPS_DETAIL_HANDOVER_PHASE "handover.phase"
#define LVMPS_DETAIL_HANDOVER_SLOT "handover.slot"
#define LVMPS_DETAIL_HANDOVER_PROVIDER "handover.provider"
#define LVMPS_DETAIL_HANDOVER_CLASS "handover.class"
#define LVMPS_DETAIL_HANDOVER_COMPAT "handover.compat"
#define LVMPS_DETAIL_HANDOVER_CONTROL "handover.control"
#define LVMPS_DETAIL_HANDOVER_REVALIDATE "handover.revalidate"
#define LVMPS_DETAIL_HANDOVER_DRAIN "handover.drain"
#define LVMPS_DETAIL_HANDOVER_STATE "handover.state"
#define LVMPS_DETAIL_HANDOVER_DECISION "handover.decision"
#define LVMPS_DETAIL_HANDOVER_RETIRE "handover.retire"
#define LVMPS_DETAIL_HANDOVER_BASELINE "handover.baseline"
#define LVMPS_DETAIL_HANDOVER_ABORT "handover.abort"
#define LVMPS_DETAIL_HANDOVER_CAPACITY "handover.capacity"

typedef enum lv_handover_phase {
    LV_HANDOVER_PHASE_NONE = 0,
    LV_HANDOVER_PHASE_INIT = 1,      /* transient at prepare; not returned */
    LV_HANDOVER_PHASE_DRAINING = 2,  /* old admission closed */
    LV_HANDOVER_PHASE_DRAINED = 3,   /* old drained; baseline frozen */
    LV_HANDOVER_PHASE_FENCED = 4,    /* candidate is the only trial provider */
    LV_HANDOVER_PHASE_COMMITTED = 5, /* committed; external effects allowed */
    LV_HANDOVER_PHASE_RETIRED = 6,   /* old references zero; old retired */
    LV_HANDOVER_PHASE_ABORTED = 7,   /* old restored at a new binding gen */
    LV_HANDOVER_PHASE_ISOLATED = 8   /* abort restore/cleanup failed; no new rights */
} lv_handover_phase;

/* Compatibility flags. */
enum {
    LV_HANDOVER_COMPAT_NONE = 0,
    /* A governed binding update operation authorizes the changed bindings;
     * old instance keeps old pins, new instance uses new pins. */
    LV_HANDOVER_COMPAT_CONTROLLED_UPDATE = 1u << 0,
    /* Explicit acknowledgement of state loss for REINIT_ONLY. */
    LV_HANDOVER_COMPAT_STATE_LOSS_ACK = 1u << 1,
    /* Protocol definition changed additively (same interface/semantics,
     * protocol-compat LEGAL with reclassify_required=0); evidence attached. */
    LV_HANDOVER_COMPAT_DEFINITION_ADDITIVE = 1u << 2,
    LV_HANDOVER_COMPAT_MASK = 0x07u
};

/* Compatibility declaration for a handover. See the header comment for the
 * ordinary vs controlled rules. old_* describe the currently bound provider;
 * new_* describe the candidate. Type pins use M2 lv_type_pin exact matching. */
typedef struct lv_handover_compat {
    uint32_t struct_size;
    uint32_t flags; /* LV_HANDOVER_COMPAT_* */
    uint32_t old_mode;
    uint32_t new_mode;
    uint32_t old_handover_class; /* lv_protocol_handover_class */
    uint32_t new_handover_class;
    lv_type_pin old_type_pin;
    lv_type_pin new_type_pin;
    uint64_t old_auth_version;
    uint64_t new_auth_version;
    uint64_t old_constraint_version;
    uint64_t new_constraint_version;
    uint64_t old_disposal_version;
    uint64_t new_disposal_version;
    uint64_t old_protocol_version;
    uint64_t new_protocol_version;
    uint64_t old_protocol_content_hash;
    uint64_t new_protocol_content_hash;
    uint64_t old_protocol_interface_hash;
    uint64_t new_protocol_interface_hash;
    lv_op_id controlled_update_op; /* required with CONTROLLED_UPDATE */
    lv_evidence controlled_update_evidence;
    lv_evidence definition_additive_evidence; /* required with DEFINITION_ADDITIVE */
    uint32_t reserved;
    uint32_t reserved2;
} lv_handover_compat;

/* Governance evidence for a handover step; the operation was admitted by the
 * gate before this call. auth_version must be non-zero; control_gen is
 * recorded for audit and does not change control ownership. */
typedef struct lv_handover_control {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;
    uint64_t auth_version; /* non-zero */
    uint64_t control_gen;  /* recorded; not changed by handover */
    lv_evidence evidence;
} lv_handover_control;

/* Baseline declaration (D13 10.2: coverage, exclusions, serialization version
 * and digest algorithm must be declared before migration). scope bits say what
 * the baseline covers; exclusions is a required non-empty statement ("none"
 * allowed). digest_algo values: 0 = none (STATELESS/REINIT_ONLY), 1 = FNV-1a
 * 64 over the exported baseline bytes. format is the canonical serialization
 * format; non-zero for SERIALIZABLE. The baseline bytes are frozen at DRAINED;
 * they restore business state only, never revoked authorization or replay
 * generations. */
enum {
    LV_HANDOVER_BASELINE_STATE = 1u << 0,
    LV_HANDOVER_BASELINE_DEFERRED_WRITES = 1u << 1,
    LV_HANDOVER_BASELINE_BACKGROUND = 1u << 2,
    LV_HANDOVER_BASELINE_MASK = 0x07u
};

#define LVMPS_HANDOVER_DIGEST_NONE 0u
#define LVMPS_HANDOVER_DIGEST_FNV1A64 1u

typedef struct lv_handover_baseline_decl {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t format;
    uint32_t digest_algo;
    uint32_t scope; /* LV_HANDOVER_BASELINE_* */
    uint32_t reserved;
    const char *exclusions;
} lv_handover_baseline_decl;

/* Prepare request. Candidate must differ from the old provider and belong to
 * the slot realm. expected_binding_gen must equal the current slot binding
 * generation (non-zero). On success the slot moves BOUND -> DRAINING and the
 * old binding stays recorded; nothing is switched. */
typedef struct lv_handover_prepare {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t slot_id;
    uint64_t expected_binding_gen;
    lv_cell_id candidate;
    uint32_t candidate_kind; /* lv_provider_kind */
    uint32_t handover_class; /* lv_protocol_handover_class */
    lv_handover_compat compat;
    lv_handover_baseline_decl baseline;
    lv_handover_control control;
    lv_evidence candidate_evidence;
} lv_handover_prepare;

/* Fence request: from DRAINED to FENCED. takeover_evidence is the verified
 * state/resource takeover evidence from the candidate; revalidation runs at
 * fence. The fence is the single atomic publish point. */
typedef struct lv_handover_fence {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_handover_control control;
    lv_evidence takeover_evidence;
    uint32_t reserved;
    uint32_t reserved2;
} lv_handover_fence;

/* Commit request: from FENCED to COMMITTED. decision_op/decision_evidence
 * record the verifiable commit decision; an unknown decision must be queried
 * first and is never guessed, and rollback/forward-commit never run together. */
typedef struct lv_handover_commit {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_handover_control control;
    lv_op_id decision_op;
    lv_evidence decision_evidence;
    uint32_t reserved;
    uint32_t reserved2;
} lv_handover_commit;

/* Abort request: allowed only before commit. At FENCED the candidate must be
 * stopped and its in-flight/pending/background work zero (else E_DRAINING).
 * candidate_stopped_evidence is required at FENCED. On success the old
 * provider is republished at a new binding generation and the slot returns to
 * BOUND; a failed restore/revalidation/cleanup yields ISOLATED with residual
 * responsibility (never a virtual rollback). */
typedef struct lv_handover_abort {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_handover_control control;
    lv_reason reason;
    uint32_t reserved;
    lv_evidence candidate_stopped_evidence;
    lv_evidence cleanup_evidence;
} lv_handover_abort;

/* Retire request: from COMMITTED to RETIRED when the old binding generation
 * has zero leases and old pending/background work is zero. Cleanup failure
 * leaves retire_pending set and phase COMMITTED; it never reopens the old
 * generation. */
typedef struct lv_handover_retire {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_handover_control control;
    lv_evidence cleanup_evidence;
    uint32_t reserved;
    uint32_t reserved2;
} lv_handover_retire;

/* Counts observed by the probe. old_* refer to the old binding generation
 * (provider before fence); new_* refer to the candidate/new binding. The
 * engine adds slot lease counts per generation to in_flight; DRAINED requires
 * old in_flight/pending_writes/background all zero. */
typedef struct lv_handover_counts {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t old_in_flight;
    uint64_t old_pending_writes;
    uint64_t old_background;
    uint64_t new_in_flight;
    uint64_t new_pending_writes;
    uint64_t new_background;
    lv_evidence evidence;
} lv_handover_counts;

/* Revalidation points passed to the hook. */
typedef enum lv_handover_point {
    LV_HANDOVER_POINT_PREPARE = 1,
    LV_HANDOVER_POINT_FENCE = 2,
    LV_HANDOVER_POINT_COMMIT = 3,
    LV_HANDOVER_POINT_ABORT = 4,
    LV_HANDOVER_POINT_RETIRE = 5
} lv_handover_point;

/* Complete handover record. Pointers are owned by the service; compat and
 * baseline are copied. baseline_digest is computed over the frozen baseline
 * bytes (0 when no baseline). residual_items/cleanup_ref record cleanup
 * responsibility left outside the attempt (opaque to recovery integration). */
typedef struct lv_handover_info {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t phase;          /* lv_handover_phase */
    uint32_t handover_class; /* lv_protocol_handover_class */
    uint64_t handover_id;
    uint64_t slot_id;
    uint64_t slot_epoch;
    uint64_t old_binding_gen;
    uint64_t new_binding_gen;       /* 0 until fence; candidate generation after */
    uint64_t restored_binding_gen;  /* non-zero after successful abort */
    uint32_t old_provider_kind;
    uint32_t new_provider_kind;
    lv_cell_id old_provider;
    lv_cell_id candidate; /* new provider */
    lv_handover_compat compat;
    lv_handover_baseline_decl baseline;
    uint64_t baseline_format;
    uint64_t baseline_digest_algo;
    uint64_t baseline_len;
    uint64_t baseline_digest;
    lv_handover_control prepare_ctl;
    lv_handover_control drain_ctl;
    lv_handover_control fence_ctl;
    lv_handover_control commit_ctl;
    lv_handover_control abort_ctl;
    lv_handover_control retire_ctl;
    lv_op_id decision_op;
    lv_evidence takeover_evidence;
    lv_evidence abort_evidence;
    lv_evidence retire_evidence;
    lv_handover_counts last_counts;
    lv_hook_decision last_revalidate;
    lv_err last_error;
    uint32_t last_reason;
    uint32_t retire_pending;
    uint64_t residual_items;
    uint64_t cleanup_ref;
    lv_mono_time created_at;
    lv_mono_time drained_at;
    lv_mono_time fenced_at;
    lv_mono_time committed_at;
    lv_mono_time retired_at;
    lv_mono_time aborted_at;
    lv_mono_time updated_at;
} lv_handover_info;

/* Handover configuration. revalidate and probe are REQUIRED (configure fails
 * closed without them). state_export/state_restore are required for
 * SERIALIZABLE (and checked at prepare); export follows lv_bytes_out
 * semantics (buf=NULL/cap=0 queries required size; short buffer -> E_ARENA_FULL
 * with out->len=required and no partial state). The engine may use arena for
 * its baseline storage. slots ops and handover ops share one instance. */
typedef struct lv_handover_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    lv_err (*revalidate)(void *ctx, const lv_handover_info *info,
                         const lv_handover_compat *compat, uint32_t point,
                         lv_hook_decision *out);
    void *revalidate_ctx;
    lv_err (*probe)(void *ctx, const lv_handover_info *info,
                    lv_handover_counts *out);
    void *probe_ctx;
    lv_err (*state_export)(void *ctx, const lv_handover_info *info,
                           lv_bytes_out *out, lv_diag *diag);
    lv_err (*state_restore)(void *ctx, const lv_handover_info *info,
                            lv_bytes_in state, lv_diag *diag);
    void *state_ctx;
    uint32_t max_handovers;
    uint32_t reserved;
} lv_handover_config;

typedef struct lv_handover_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t active;
    uint32_t fenced;
    uint32_t committed;
    uint32_t retired;
    uint32_t aborted;
    uint32_t isolated;
    uint64_t prepared;
    uint64_t drained;
    uint64_t fenced_total;
    uint64_t committed_total;
    uint64_t retired_total;
    uint64_t aborted_total;
    uint64_t isolated_total;
    uint64_t prepare_rejects;
    uint64_t revalidate_rejects;
    uint64_t drain_pending_observations;
    uint64_t abort_rejects;
    uint64_t capacity_rejects;
} lv_handover_stats;

/* Handover ops. Handover ids are assigned by prepare. drain() is a poll: when
 * not yet drained it returns LV_OK with out->phase DRAINING and counts; once
 * zero it freezes the baseline and returns phase DRAINED. All mutations require
 * a valid control record and a valid phase. */
typedef struct lv_handover_ops {
    uint32_t api_version; /* LVMPS_HANDOVER_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_handover_config *cfg,
                        lv_diag *diag);
    lv_err (*prepare)(void *ctx, const lv_handover_prepare *spec,
                      lv_handover_info *out, lv_diag *diag);
    lv_err (*drain)(void *ctx, uint64_t handover_id,
                    const lv_handover_control *control,
                    lv_handover_info *out, lv_diag *diag);
    lv_err (*fence)(void *ctx, uint64_t handover_id,
                    const lv_handover_fence *spec, lv_handover_info *out,
                    lv_diag *diag);
    lv_err (*commit)(void *ctx, uint64_t handover_id,
                     const lv_handover_commit *spec, lv_handover_info *out,
                     lv_diag *diag);
    lv_err (*abort)(void *ctx, uint64_t handover_id,
                    const lv_handover_abort *spec, lv_handover_info *out,
                    lv_diag *diag);
    lv_err (*retire)(void *ctx, uint64_t handover_id,
                     const lv_handover_retire *spec, lv_handover_info *out,
                     lv_diag *diag);
    lv_err (*get)(void *ctx, uint64_t handover_id, lv_handover_info *out,
                  lv_diag *diag);
    /* Export the frozen baseline bytes (for independent verification and
     * recovery). lv_bytes_out semantics; STATELESS/REINIT_ONLY return len 0. */
    lv_err (*export_baseline)(void *ctx, uint64_t handover_id,
                              lv_bytes_out *out, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_handover_stats *out, lv_diag *diag);
} lv_handover_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_HANDOVER_H */
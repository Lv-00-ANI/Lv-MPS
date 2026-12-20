/* lv-MPS v1.11 public contract: nine-stage assembly and four-segment config.
 *
 * Layer: kernel (kernel plugin kplug.meta_loader / assembly orchestration).
 * Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * Assembly is the staged construction of a coherent, governable set of
 * protocol definitions, module groups, implementations, admission rules and
 * service entries for one realm (D13 5.2; P-013 D8). Nine stages, in order:
 *
 *   1 READ_CONFIG           freeze one config version; validate carriers,
 *                           sources and permissions; merge the four segments.
 *   2 ROUTE_SKELETON        establish the domain and default resolution rules;
 *                           unresolved protocol names are not expanded here.
 *   3 LOAD_GROUP_PROTOCOLS  resolve protocol definitions in dependency order;
 *                           the meta protocol constructs and verifies this
 *                           realm's protocol instances; cycles report the
 *                           blocking chain. Protocol precedes implementation.
 *   4 LOAD_PLUGIN_DECLS     validate ownership, required capabilities and
 *                           entry evidence; form the qualified candidate set.
 *   5 REGISTER_IMPLS        register provider declarations against already
 *                           existing definitions; this stage cannot create a
 *                           definition or a type.
 *   6 ACTIVATE_COMPONENTS   activate only components needed for assembly,
 *                           with restricted internal assembly capability only;
 *                           no unrestricted business access is granted.
 *   7 LOAD_GROUP_CONFIG     resolve each group's parameter tree with per-key
 *                           provenance; empty groups are recorded explicitly.
 *   8 INSTALL_ADMISSION     compile/install allow views, verify the mandatory
 *                           gate path, check type/authorization/disposal/mode
 *                           bindings and resource disposition.
 *   9 ENABLE_ENTRIES        publish only fully ready instances and service
 *                           entries; business work is accepted only after.
 *
 * Invariants:
 *   - Protocol before implementation; valid authorization before business is
 *     admitted. Within one stage independent units may be prepared in
 *     parallel; the public advance() is sequential and deterministic.
 *   - Each stage records input version, expected items, executed items,
 *     failures and cleanup responsibility.
 *   - A stage failure triggers reverse withdrawal of all completed stages in
 *     this attempt. No half-built service is published; the previous version's
 *     service relations are retained. Unfinished external cleanup is recorded
 *     as residual responsibility, never silently dropped; the attempt becomes
 *     ABORTED (all undone) or ISOLATED (residual remains). An explicit abort()
 *     before completion follows the same reverse-withdrawal path.
 *   - Definitions are content-addressed and append-only: rollback never
 *     deletes a registered definition; it withdraws newly published instances
 *     and unbinds new entries.
 *   - Input arrays are sets: the engine canonicalizes by stable identity and
 *     rejects duplicates, so permutations of the same legal input produce the
 *     same candidate set, sources, content addresses and published bindings
 *     (MPS-04 pos_permutation_invariant). Changing one definition/declaration
 *     field changes the observed result.
 *
 * M10 C2 additive contract: real deep verification at stage 8, publish only
 * fully ready items at stage 9, observable named reasons, no synthetic
 * auth_version.
 *   - Stage 8 INSTALL_ADMISSION no longer trusts admission fields as a tuple
 *     write. For every admission the engine obtains a five-dimension
 *     verification report from the configured lv_assembly_verifier (or, when
 *     none is configured, from the kernel-resolved real type/auth/binding/
 *     disposal/mode/constraint services; if those cannot be resolved the
 *     stage fails closed). Dimensions: TYPE (type pin registered, exact
 *     version/content hash, checker registered/available/version/closure/root
 *     and a VALID check view), AUTH (explicit kernel-default or user-plugin
 *     AuthBinding / installed auth snapshot present and active), DISPOSAL
 *     (explicit DisposalBinding when admission.disposal_version != 0),
 *     MODE (admission.mode equals the Cell mode; UNRESTRICTED requires an
 *     active, authority-valid ModeGrant) and CONSTRAINT (allow view compiled
 *     and installed, gate version tuple installed and the mandatory gate path
 *     present). Every dimension records state/status/reason/diag and observed
 *     identity; the full report is stored and can be read with
 *     get_verification()/verify_admission() even after a failure.
 *   - The engine never synthesizes auth_version=1 (or any constant). The gate
 *     tuple's auth_version is the REAL observed installed authorization
 *     version (nonzero on READY); admission.auth_version is an expected value:
 *     0 adopts the real observed version, non-zero must equal it. Missing,
 *     corrupt, expired, revoked, version-mismatched or unavailable bindings
 *     fail closed at stage 8 with the dimension's mapped status/reason and
 *     detail LVMPS_DETAIL_ASSEMBLY_BINDING. On any failure the attempt is
 *     reverse-withdrawn (no admission tuple/view from the failed attempt is
 *     published; the previous version's views/tuples are restored) and the
 *     old version remains active. Protocol governance records produced by the
 *     engine use the Cell's verified authorization version, never a constant.
 *   - Stage 9 ENABLE_ENTRIES is all-or-nothing: every entry is checked for
 *     readiness BEFORE anything is published (provider Cell RUNNING, stage-8
 *     admission installed and verification all_ready==1, implementation
 *     declared, required slot/protocol services available, no duplicate
 *     publication). If any entry is not ready the stage fails with a named
 *     status/reason (detail assembly.relation / assembly.binding), publishes
 *     ZERO entries and reverse-withdraws; a partial publish is never visible.
 *     Only when all entries are ready are all of them published.
 *   - Verification is pure read/validation plus the existing constraint view
 *     install in stage 8; it never invokes user hooks/checkers, never changes
 *     registry contents, never creates permission and never bypasses the gate.
 *     It may allocate only bounded service-owned storage. The verifier
 *     callback must be deterministic for unchanged inputs.
 *   - Dimension/state/error mapping is documented at the new types below.
 *     Closed lv_err/lv_reason sets are not extended; all stage-8 failures use
 *     existing detail tokens (assembly.binding, assembly.scope, assembly.args,
 *     assembly.capacity, assembly.phase, assembly.relation, assembly.unknown,
 *     assembly.stage) and the verifier's own lv_diag.
 *
 * Four-segment config (D13 6.2 parameter composition):
 *   Ordered segments: ENTRY (harness) -> MODULE_GROUP -> RUN_GROUP -> PLUGIN.
 *   Each segment is key-sorted; within a segment duplicate keys are rejected;
 *   a later segment replaces an earlier segment's cell as a whole. Missing
 *   segments are empty; the segment order cannot be permuted (M1/M2/M3 merge
 *   order: later wins; identical material merged again is unchanged). Every
 *   final key records its winning segment, carrier, key location and version.
 *   A self-declared scope that conflicts with the segment where the entry
 *   appears is rejected before merging. Config provenance never replaces
 *   authorization containment (Cp/Ct) checks.
 *
 * ABI: LVMPS_ASSEMBLY_API_VERSION=1; struct_size must equal the current size;
 * reserved fields must be 0. Error mapping:
 *   bad args / struct_size / flags / reserved / zero ids
 *                                            -> E_INTERNAL (assembly.args)
 *   config: wrong segment count/order, duplicate
 *     key in a segment, self-scope conflict, carrier
 *     empty, value over bound                  -> E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *                                                 (assembly.config) or
 *                                                 E_INTERNAL (assembly.args)
 *   request: duplicate definition/group/impl, empty body,
 *     scope mismatch (realm vs cell), missing parent
 *                                              -> E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *                                                 (assembly.scope) or
 *                                                 E_TYPE_MISMATCH (assembly.request)
 *   stage called out of order / after terminal -> E_NOT_READY / NOT_READY
 *                                                 (assembly.phase)
 *   missing protocol definition for impl/entry,
 *     missing group for binding, missing admission
 *     for entry, missing required service/type     -> E_NOT_READY / NOT_READY
 *                                                 (assembly.relation)
 *   protocol/type/check/auth/disposal/mode binding
 *     verification failure in stage 8/9         -> the binding's own status
 *                                                 (e.g. E_TYPE_MISMATCH,
 *                                                 E_CONSTRAINT_CHANGED,
 *                                                 E_OUT_OF_SCOPE, E_UNJUDGED)
 *                                                 detail assembly.binding
 *   stage action failed (first error preserved) -> that status; record
 *                                                 last_error/reason/diag
 *   rollback incomplete / residual responsibility
 *                                              -> LV_OK with state ISOLATED and
 *                                                 residual_items/cleanup_ref
 *   capacity exhausted                         -> E_POOL_FULL / CAPACITY
 *                                                 (assembly.capacity)
 *   unknown assembly id                        -> E_STALE_HANDLE (assembly.unknown)
 */
#ifndef LVMPS_KERNEL_ASSEMBLY_H
#define LVMPS_KERNEL_ASSEMBLY_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/constraint.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_ASSEMBLY_API_VERSION 1u
#define LVMPS_ASSEMBLY_OPS_SYMBOL "lvmps_assembly_ops_v1"

#define LVMPS_ASSEMBLY_STAGE_COUNT 9u
#define LVMPS_CONFIG_SEGMENT_COUNT 4u
#define LVMPS_ASSEMBLY_MAX_DEFINITIONS 64u
#define LVMPS_ASSEMBLY_MAX_GROUPS 32u
#define LVMPS_ASSEMBLY_MAX_IMPLEMENTATIONS 32u
#define LVMPS_ASSEMBLY_MAX_COMPONENTS 32u
#define LVMPS_ASSEMBLY_MAX_GROUP_BINDINGS 32u
#define LVMPS_ASSEMBLY_MAX_ADMISSIONS 32u
#define LVMPS_ASSEMBLY_MAX_ENTRIES 32u
#define LVMPS_ASSEMBLY_MAX_CONFIG_ENTRIES 256u
#define LVMPS_CONFIG_KEY_MAX 96u
#define LVMPS_CONFIG_VALUE_MAX 512u
#define LVMPS_CONFIG_CARRIER_MAX 96u
#define LVMPS_CONFIG_LOCATION_MAX 96u

#define LVMPS_DETAIL_ASSEMBLY_ARGS "assembly.args"
#define LVMPS_DETAIL_ASSEMBLY_CONFIG "assembly.config"
#define LVMPS_DETAIL_ASSEMBLY_REQUEST "assembly.request"
#define LVMPS_DETAIL_ASSEMBLY_SCOPE "assembly.scope"
#define LVMPS_DETAIL_ASSEMBLY_PHASE "assembly.phase"
#define LVMPS_DETAIL_ASSEMBLY_RELATION "assembly.relation"
#define LVMPS_DETAIL_ASSEMBLY_BINDING "assembly.binding"
#define LVMPS_DETAIL_ASSEMBLY_UNKNOWN "assembly.unknown"
#define LVMPS_DETAIL_ASSEMBLY_CAPACITY "assembly.capacity"
#define LVMPS_DETAIL_ASSEMBLY_STAGE "assembly.stage"

/* Four ordered config segments (harness -> module -> group -> plugin). */
typedef enum lv_config_segment {
    LV_CONFIG_SEGMENT_ENTRY = 1,
    LV_CONFIG_SEGMENT_MODULE_GROUP = 2,
    LV_CONFIG_SEGMENT_RUN_GROUP = 3,
    LV_CONFIG_SEGMENT_PLUGIN = 4
} lv_config_segment;

/* One config cell. segment must equal the containing layer's segment; scope
 * is the self-declared scope name and must match the segment meaning
 * ("entry", "module_group", "run_group", "plugin"); a mismatch is a scope
 * conflict. key/value/carrier/key_location are non-empty bounded strings;
 * version is the carrier/segment version (may be 0 if carrier has none). */
typedef struct lv_config_entry {
    uint32_t struct_size;
    uint32_t segment; /* lv_config_segment */
    uint32_t flags;   /* must be 0 */
    uint32_t reserved;
    const char *key;
    const char *value;
    const char *carrier;
    const char *key_location;
    const char *scope;
    uint64_t version;
} lv_config_entry;

typedef struct lv_config_layer {
    const lv_config_entry *entries;
    uint32_t count;
    uint32_t reserved;
} lv_config_layer;

/* Four-segment configuration input. segment_count must be 4; segments[0..3]
 * are ENTRY, MODULE_GROUP, RUN_GROUP, PLUGIN in that order. config_version is
 * non-zero and fixed for this assembly (the input version recorded in stage 1
 * and in every stage record). */
typedef struct lv_assembly_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t config_version;
    uint32_t segment_count; /* must be 4 */
    uint32_t reserved;
    const lv_config_layer *segments;
} lv_assembly_config;

/* Resolved value and its provenance. Pointers are owned by the service. */
typedef struct lv_config_provenance {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t winning_segment; /* lv_config_segment */
    uint32_t reserved;
    const char *key;
    const char *value;
    const char *carrier;
    const char *key_location;
    const char *scope;
    uint64_t version;
} lv_config_provenance;

/* Nine assembly stages (D13 5.2). Values are stable; new stages require a new
 * contract version rather than renumbering. */
typedef enum lv_assembly_stage {
    LV_ASSEMBLY_STAGE_READ_CONFIG = 1,
    LV_ASSEMBLY_STAGE_ROUTE_SKELETON = 2,
    LV_ASSEMBLY_STAGE_LOAD_GROUP_PROTOCOLS = 3,
    LV_ASSEMBLY_STAGE_LOAD_PLUGIN_DECLS = 4,
    LV_ASSEMBLY_STAGE_REGISTER_IMPLS = 5,
    LV_ASSEMBLY_STAGE_ACTIVATE_COMPONENTS = 6,
    LV_ASSEMBLY_STAGE_LOAD_GROUP_CONFIG = 7,
    LV_ASSEMBLY_STAGE_INSTALL_ADMISSION = 8,
    LV_ASSEMBLY_STAGE_ENABLE_ENTRIES = 9
} lv_assembly_stage;

/* Assembly attempt state. COMPLETED is terminal; ABORTED has no residual
 * responsibility; ISOLATED retains residual cleanup responsibility. A failed
 * or completed assembly cannot be resumed; a new attempt is required. */
typedef enum lv_assembly_state {
    LV_ASSEMBLY_STATE_NONE = 0,
    LV_ASSEMBLY_STATE_READY = 1,
    LV_ASSEMBLY_STATE_RUNNING = 2,
    LV_ASSEMBLY_STATE_COMPLETED = 3,
    LV_ASSEMBLY_STATE_ABORTED = 4,
    LV_ASSEMBLY_STATE_ISOLATED = 5
} lv_assembly_state;

typedef enum lv_assembly_stage_outcome {
    LV_ASSEMBLY_OUTCOME_PENDING = 0,
    LV_ASSEMBLY_OUTCOME_EXECUTED = 1,     /* stage completed */
    LV_ASSEMBLY_OUTCOME_FAILED = 2,       /* stage failed; reverse withdrawal ran */
    LV_ASSEMBLY_OUTCOME_SKIPPED = 3,      /* not reached / empty stage */
    LV_ASSEMBLY_OUTCOME_RESIDUAL = 4      /* withdrawal left residual cleanup */
} lv_assembly_stage_outcome;

/* Implementation declaration supplied to assembly. cell/load_id identify the
 * already-loaded plugin; impls/type_pins are the same claims registered with
 * the protocol system in stage 5. handover_class must match the protocols. */
typedef struct lv_assembly_implementation {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    uint64_t load_id;
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t handover_class;
    uint32_t impl_count;
    uint32_t type_pin_count;
    const lv_protocol_impl_ref *impls;
    const lv_type_pin *type_pins;
    uint32_t roles;
    uint32_t reserved;
} lv_assembly_implementation;

/* Assembly component activated in stage 6 (only restricted internal assembly
 * capability; never unrestricted business access). */
enum {
    LV_ASSEMBLY_COMPONENT_NONE = 0,
    LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY = 1u << 0,
    LV_ASSEMBLY_COMPONENT_RESERVED_MASK = ~1u
};

typedef struct lv_assembly_component {
    uint32_t struct_size;
    uint32_t flags; /* LV_ASSEMBLY_COMPONENT_INTERNAL_ONLY required */
    lv_cell_id cell;
    uint32_t roles;
    uint32_t reserved;
} lv_assembly_component;

typedef struct lv_assembly_group_binding {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *group_id;
    uint64_t group_version;
    uint32_t reserved;
    uint32_t reserved2;
} lv_assembly_group_binding;

/* Admission rule installed in stage 8: compile/install the allow view for the
 * cell, run the five-dimension deep verification (M10 C2), and set the Cell's
 * gate version tuple from the REAL observed versions. auth_version is an
 * expected installed authorization version: 0 adopts the real observed
 * version; non-zero must equal it. A missing/corrupt/expired/revoked or
 * version-mismatched authorization binding (explicit kernel default vs user
 * provider) fails stage 8 closed (no synthetic auth_version=1 fallback).
 * type_pin (if declared) is verified exactly; disposal_version, when non-zero,
 * expects the observed DisposalBinding record_generation; mode is verified
 * against the Cell and a ModeGrant for UNRESTRICTED. service_gen is the slot
 * binding generation for slot-bound cells (M3 pin) or a non-zero local service
 * generation. */
typedef struct lv_assembly_admission {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    lv_type_pin type_pin; /* optional; zero type_id means "no type pin" */
    lv_allow_view_spec view;
    uint64_t auth_version; /* expected installed auth version; 0 = adopt the real observed version (never synthesized) */
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t disposal_version;
    uint64_t service_gen;
    uint32_t mode; /* lv_mode */
    uint32_t reserved;
    lv_evidence evidence;
} lv_assembly_admission;

/* Service entry enabled in stage 9. The realm protocol instance for
 * (protocol_version, content_hash) constructed in stage 3 is published; when
 * slot_id != 0 the provider Cell is bound to that slot with the definition.
 * The provider must be RUNNING, have an admission rule installed in stage 8,
 * and implement the definition (declared in stage 5). Entry flags:
 *   ENABLE_ENTRY_ONLY: publish the instance without a slot binding (slot_id
 *   must be 0); no other flags are defined. */
enum {
    LV_ASSEMBLY_ENTRY_NONE = 0,
    LV_ASSEMBLY_ENTRY_PROTOCOL_ONLY = 1u << 0,
    LV_ASSEMBLY_ENTRY_RESERVED_MASK = ~1u
};

typedef struct lv_assembly_service_entry {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id provider;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t slot_id;        /* 0 if PROTOCOL_ONLY */
    const char *service_key; /* required non-empty when slot_id != 0 */
    uint32_t reserved;
    uint32_t reserved2;
} lv_assembly_service_entry;

/* Complete assembly request. All pointers/arrays are borrowed for begin() and
 * copied/frozen by the engine; arrays are sets canonicalized by identity. */
typedef struct lv_assembly_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t realm;
    lv_cell_id parent; /* RUNNING parent Cell for protocol-instance children */
    lv_assembly_config config;
    uint32_t definition_count;
    const lv_protocol_definition *definitions;
    uint32_t group_count;
    const lv_module_group *groups;
    uint32_t implementation_count;
    const lv_assembly_implementation *implementations;
    uint32_t component_count;
    const lv_assembly_component *components;
    uint32_t group_binding_count;
    const lv_assembly_group_binding *group_bindings;
    uint32_t admission_count;
    const lv_assembly_admission *admissions;
    uint32_t entry_count;
    const lv_assembly_service_entry *entries;
    uint32_t reserved;
    uint32_t reserved2;
} lv_assembly_request;

/* Per-stage record. input_version is the frozen config version (stage 1) or
 * the version of that stage's input (definition/group/admission snapshot).
 * expected/executed/failed/undone count the stage's work items; residual_items
 * counts cleanup obligations left outside the attempt. cleanup_ref is an opaque
 * responsibility-ledger reference (0 if none) that recovery may claim. */
typedef struct lv_assembly_stage_record {
    uint32_t struct_size;
    uint32_t stage;   /* lv_assembly_stage */
    uint32_t outcome; /* lv_assembly_stage_outcome */
    uint32_t flags;
    uint64_t assembly_id;
    uint64_t input_version;
    uint64_t items_expected;
    uint64_t items_executed;
    uint64_t items_failed;
    uint64_t items_undone;
    uint64_t residual_items;
    uint64_t cleanup_ref;
    lv_op_id op;
    lv_err last_error;
    uint32_t reason; /* lv_reason */
    uint32_t reserved;
    lv_diag diag;
    lv_evidence evidence;
    lv_mono_time started_at;
    lv_mono_time finished_at;
} lv_assembly_stage_record;

typedef struct lv_assembly_info {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state;         /* lv_assembly_state */
    uint32_t stages_completed; /* 0..9 */
    uint64_t assembly_id;
    uint64_t realm;
    uint64_t config_version;
    uint64_t items_expected;
    uint64_t items_executed;
    uint64_t items_failed;
    uint64_t items_undone;
    uint64_t residual_items;
    uint64_t cleanup_ref;
    lv_err last_error;
    uint32_t last_reason;
    uint32_t reserved;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    lv_mono_time started_at;
    lv_mono_time finished_at;
} lv_assembly_info;

typedef struct lv_assembly_abort {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;
    lv_cell_id actor;
    lv_reason reason;
    uint32_t reserved;
    lv_evidence evidence;
} lv_assembly_abort;

typedef struct lv_assembly_rollback_report {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state; /* LV_ASSEMBLY_STATE_ABORTED or ISOLATED */
    uint32_t stages_undone;
    uint64_t assembly_id;
    uint64_t items_undone;
    uint64_t residual_items;
    uint64_t cleanup_ref;
    lv_err last_error;
    uint32_t reason;
    uint32_t reserved;
    lv_diag diag;
} lv_assembly_rollback_report;

typedef struct lv_assembly_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t active;
    uint32_t completed;
    uint32_t aborted;
    uint32_t isolated;
    uint64_t attempts;
    uint64_t stage_failures;
    uint64_t rollbacks;
    uint64_t residual_items;
    uint64_t config_merges;
    uint64_t config_rejects;
    uint64_t entry_enables;
    uint64_t admission_installs;
    uint64_t capacity_rejects;
} lv_assembly_stats;

/* ------------------- M10 C2: stage-8 verification (additive) ------------- */

#define LVMPS_ASSEMBLY_VERIFIER_API_VERSION 1u
#define LVMPS_ASSEMBLY_VERIFY_DIM_COUNT 5u

/* Five binding dimensions verified for each admission at stage 8. */
typedef enum lv_assembly_verify_dimension {
    LV_ASSEMBLY_VERIFY_TYPE = 1,       /* type pin/registration/checker/closure/view */
    LV_ASSEMBLY_VERIFY_AUTH = 2,       /* explicit AuthBinding / installed auth snapshot */
    LV_ASSEMBLY_VERIFY_DISPOSAL = 3,   /* DisposalBinding when a disposal version is declared */
    LV_ASSEMBLY_VERIFY_MODE = 4,       /* Cell mode + ModeGrant for unrestricted */
    LV_ASSEMBLY_VERIFY_CONSTRAINT = 5  /* allow view install + gate tuple/path */
} lv_assembly_verify_dimension;

/* Verification state per dimension. READY is the only passing state. */
typedef enum lv_assembly_verify_state {
    LV_ASSEMBLY_VERIFY_NONE = 0,
    LV_ASSEMBLY_VERIFY_READY = 1,        /* verified present, exact, active and usable */
    LV_ASSEMBLY_VERIFY_ABSENT = 2,       /* required record/binding is missing */
    LV_ASSEMBLY_VERIFY_MISMATCH = 3,     /* version/identity/content differs from expectation */
    LV_ASSEMBLY_VERIFY_CORRUPT = 4,      /* record exists but is corrupt/invalid */
    LV_ASSEMBLY_VERIFY_UNAVAILABLE = 5,  /* provider/checker/service cannot be used */
    LV_ASSEMBLY_VERIFY_UNDECIDABLE = 6,  /* cannot be decided; fail closed */
    LV_ASSEMBLY_VERIFY_NOT_APPLICABLE = 7 /* dimension not required by this admission */
} lv_assembly_verify_state;

enum {
    LV_ASSEMBLY_VERIFY_ITEM_FLAG_NONE = 0,
    LV_ASSEMBLY_VERIFY_ITEM_FLAG_REQUIRED = 1u << 0,       /* required for this admission */
    LV_ASSEMBLY_VERIFY_ITEM_FLAG_DEFAULT_BINDING = 1u << 1,/* explicit kernel-default binding observed */
    LV_ASSEMBLY_VERIFY_ITEM_FLAG_USER_BINDING = 1u << 2,   /* user-plugin binding observed */
    LV_ASSEMBLY_VERIFY_ITEM_FLAG_FALLBACK_DEFAULT = 1u << 3,/* recorded default disposal fallback */
    LV_ASSEMBLY_VERIFY_ITEM_FLAG_RESERVED_MASK = ~0x0Fu
};

/* One dimension's verification result. expected_version is the admission's
 * declared expectation (0 = none/adopt observed); observed_version is the
 * real version/generation read from the registry/binding service; both 0 when
 * not applicable. observed_ref_hash is the observed content hash or identity
 * hash (e.g. type content hash, binding content hash, view id) when known.
 * checked=1 iff the dimension was actually evaluated against real state (0
 * for NOT_APPLICABLE or when the verifier could not run). status is LV_OK
 * iff state is READY or NOT_APPLICABLE; otherwise a closed lv_err with a
 * closed lv_reason and diag. diag.detail is the existing assembly.binding
 * token for stage-8 failures (the verifier's own diag may be preserved in
 * evidence/last_failure). */
typedef struct lv_assembly_verify_item {
    uint32_t struct_size;
    uint32_t dimension;         /* lv_assembly_verify_dimension */
    uint32_t state;             /* lv_assembly_verify_state */
    uint32_t flags;             /* LV_ASSEMBLY_VERIFY_ITEM_FLAG_* */
    lv_err status;              /* LV_OK iff READY or NOT_APPLICABLE */
    lv_reason reason;           /* lv_reason */
    uint64_t expected_version;
    uint64_t observed_version;
    uint64_t observed_generation; /* binding record_generation / registry generation; 0 if none */
    uint64_t observed_ref_hash;
    lv_diag diag;
    lv_evidence evidence;
    uint64_t reserved;
} lv_assembly_verify_item;

/* Complete stage-8 verification report for one admission. all_ready==1 iff
 * every item is READY or NOT_APPLICABLE (i.e. every REQUIRED item is READY).
 * first_failed_dimension/first_status/first_reason describe the first required
 * item that is not READY (0/LV_OK/NONE when all_ready==1). The summary version
 * fields are the REAL observed versions used for the gate tuple:
 *   auth_version      always non-zero on READY (never synthesized as 1);
 *   type_version      observed pin version, 0 only when no pin was declared;
 *   disposal_version  observed DisposalBinding record_generation, 0 only when
 *                     admission.disposal_version was 0 (not applicable);
 *   constraint_version observed installed allow-view constraint version;
 *   mode              observed Cell mode (must equal admission.mode);
 *   view_epoch        gate view epoch installed by the constraint binding.
 * The report is copied into service storage; get_verification returns a copy
 * whose diag/evidence pointers are borrowed until the next call/close. */
typedef struct lv_assembly_verify_report {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    uint32_t all_ready;
    uint32_t first_failed_dimension;
    lv_err first_status;
    lv_reason first_reason;
    uint32_t mode;
    uint32_t reserved;
    uint64_t auth_version;
    uint64_t type_version;
    uint64_t disposal_version;
    uint64_t constraint_version;
    uint64_t view_epoch;
    uint64_t observed_generation;
    lv_assembly_verify_item items[LVMPS_ASSEMBLY_VERIFY_DIM_COUNT];
    lv_diag diag;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_assembly_verify_report;

/* Kernel-supplied verifier. The assembly service calls verify() for each
 * admission during stage 8 and from verify_admission(). It must inspect REAL
 * state: type registry (verify_type_pin/get_check_view/resolve_root),
 * authorization binding/auth snapshot (kernel default or user plugin, absent
 * vs explicit default distinguished), disposal binding, mode service/grant,
 * constraint service/gate versions. It must not install views or mutate the
 * gate/registry; stage 8 performs the install after all_ready==1.
 *
 * verify() returns LV_OK when verification completed (out is a complete
 * report; out->all_ready may be 0). A non-LV_OK return means the verifier
 * itself could not run (missing service, invalid args); stage 8 then fails
 * closed with that error/reason. Required per-dimension mapping (closed set):
 *   TYPE:
 *     absent pin target / missing checker        -> E_UNJUDGED / CHECKER_UNAVAILABLE
 *                                                   or E_OUT_OF_SCOPE / MISSING_COVERAGE
 *     version/hash/content mismatch              -> E_CONSTRAINT_CHANGED / VERSION_MISMATCH
 *                                                   or E_TYPE_MISMATCH / TYPE_MISMATCH
 *     checker/view invalid/unavailable           -> E_UNJUDGED / CHECKER_UNAVAILABLE
 *     no pin declared                            -> NOT_APPLICABLE (observed 0)
 *   AUTH:
 *     absent AuthBinding/installed auth          -> E_NOT_READY / AUTH_MISSING
 *     corrupt binding                            -> E_TYPE_MISMATCH / TYPE_MISMATCH
 *     expired                                    -> E_LEASE_EXPIRED / LEASE_EXPIRED
 *     revoked                                    -> E_OUT_OF_SCOPE / AUTH_DENIED
 *     version differs from admission.auth_version (when non-zero)
 *                                                -> E_CONSTRAINT_CHANGED / VERSION_MISMATCH
 *     provider unavailable                       -> E_UNJUDGED / AUTH_UNAVAILABLE
 *   DISPOSAL (required iff admission.disposal_version != 0):
 *     absent binding                             -> E_NOT_READY / DISPOSAL_UNAVAILABLE
 *     corrupt binding                            -> E_TYPE_MISMATCH / TYPE_MISMATCH
 *     record_generation differs from expected    -> E_CONSTRAINT_CHANGED / VERSION_MISMATCH
 *     provider unavailable                       -> E_UNJUDGED / DISPOSAL_UNAVAILABLE
 *     explicit KERNEL_DEFAULT binding            -> READY with DEFAULT_BINDING |
 *                                                   FALLBACK_DEFAULT, observed_version
 *                                                   = record_generation
 *     not declared (admission.disposal_version 0) -> NOT_APPLICABLE
 *   MODE:
 *     admission.mode != Cell mode                -> E_OUT_OF_SCOPE / MODE_VIOLATION
 *     UNRESTRICTED without active valid grant    -> E_OUT_OF_SCOPE / MODE_VIOLATION
 *     expired/revoked grant                      -> E_LEASE_EXPIRED / LEASE_EXPIRED
 *                                                   or E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *     RESTRICTED with restricted Cell            -> READY (observed_version 0)
 *   CONSTRAINT:
 *     constraint service/gate missing            -> E_NOT_READY / NOT_READY
 *     allow view compile/install failure         -> that constraint status
 *     gate tuple install failure                 -> that gate status
 *     installed                                  -> READY, observed_version =
 *                                                   binding.constraint_version
 * stage 8 then uses report.auth_version/type_version/disposal_version/
 * constraint_version/view_epoch/mode as the gate tuple; a READY dimension with
 * observed_version==0 where non-zero is required is treated as UNAVAILABLE.
 */
typedef struct lv_assembly_verifier {
    uint32_t api_version; /* LVMPS_ASSEMBLY_VERIFIER_API_VERSION */
    uint32_t struct_size; /* must equal sizeof(lv_assembly_verifier) */
    void *ctx;
    lv_err (*verify)(void *ctx, const lv_assembly_admission *admission,
                     lv_assembly_verify_report *out, lv_diag *diag);
} lv_assembly_verifier;

typedef struct lv_assembly_service_config {
    uint32_t struct_size;
    uint32_t flags;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    uint32_t max_assemblies;
    uint32_t reserved;
    /* M10 C2 (appended): optional explicit verifier. NULL = kernel-resolved
     * real services (type/auth/disposal/mode/constraint) must be available or
     * stage 8 fails closed. A non-NULL verifier must have a valid
     * api_version/struct_size and verify callback; invalid -> configure fails
     * LV_E_INTERNAL (assembly.args). Borrowed for the service lifetime. */
    const lv_assembly_verifier *verifier;
} lv_assembly_service_config;

/* Assembly service ops. configure() must succeed once before any other
 * operation. begin() freezes the normalized request; advance() executes the
 * next stage (1..9) and returns its record; on failure it performs reverse
 * withdrawal and returns the stage error (the record is still filled and
 * assembly state becomes ABORTED or ISOLATED). abort() explicitly withdraws a
 * non-terminal attempt; after COMPLETED it returns E_NOT_READY. merge_config()
 * exposes the four-segment merge result without starting an assembly. */
typedef struct lv_assembly_ops {
    uint32_t api_version; /* LVMPS_ASSEMBLY_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_assembly_service_config *cfg,
                        lv_diag *diag);
    lv_err (*begin)(void *ctx, const lv_assembly_request *request,
                    lv_assembly_info *out, lv_diag *diag);
    lv_err (*advance)(void *ctx, uint64_t assembly_id,
                      lv_assembly_stage_record *out, lv_diag *diag);
    lv_err (*abort)(void *ctx, uint64_t assembly_id,
                    const lv_assembly_abort *request,
                    lv_assembly_rollback_report *out, lv_diag *diag);
    lv_err (*get)(void *ctx, uint64_t assembly_id, lv_assembly_info *out,
                  lv_diag *diag);
    lv_err (*get_stage)(void *ctx, uint64_t assembly_id, uint32_t stage,
                        lv_assembly_stage_record *out, lv_diag *diag);
    lv_err (*merge_config)(void *ctx, const lv_assembly_config *config,
                           lv_config_provenance *out, size_t cap,
                           size_t *out_count, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_assembly_stats *out, lv_diag *diag);
    /* ---- M10 C2 (appended) ---- */
    /* Pure pre-check of one admission against real state: runs the same
     * five-dimension verification as stage 8 with zero mutation (no view
     * install, no gate tuple write, no attempt state change). Returns LV_OK
     * when verification completed (out->all_ready may be 0), or the
     * verifier's failure status; args bad -> E_INTERNAL (assembly.args). */
    lv_err (*verify_admission)(void *ctx,
                               const lv_assembly_admission *admission,
                               lv_assembly_verify_report *out, lv_diag *diag);
    /* Read the stored stage-8 verification report for (assembly_id, cell).
     * Unknown assembly -> E_STALE_HANDLE (assembly.unknown); cell not yet
     * verified in this attempt -> E_NOT_READY (assembly.phase/relation).
     * Reports are retained for the assembly record lifetime (also after a
     * failed/aborted attempt) for observation. */
    lv_err (*get_verification)(void *ctx, uint64_t assembly_id,
                               const lv_cell_id *cell,
                               lv_assembly_verify_report *out, lv_diag *diag);
} lv_assembly_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_ASSEMBLY_H */

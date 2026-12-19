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
 * cell, verify its type pin (if non-zero), and set the Cell's gate version
 * tuple. The Cell's authorization binding (M1 kernel default; M4 user
 * providers) must already exist when auth_version != 0; a missing binding is
 * reported by the gate hook at run time and stage 8 fails closed when it can
 * verify the absence. service_gen is the slot binding generation for
 * slot-bound cells (M3 pin) or a non-zero local service generation. */
typedef struct lv_assembly_admission {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_cell_id cell;
    lv_type_pin type_pin; /* optional; zero type_id means "no type pin" */
    lv_allow_view_spec view;
    uint64_t auth_version;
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

typedef struct lv_assembly_service_config {
    uint32_t struct_size;
    uint32_t flags;
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    uint32_t max_assemblies;
    uint32_t reserved;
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
} lv_assembly_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_ASSEMBLY_H */
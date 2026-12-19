/* lv-MPS v1.11 public contract: protocol system (kplug.protocol_system).
 *
 * Layer: kernel (kernel plugin kplug.protocol_system; kernel protocol material).
 * Maturity: M3 new contract (M3.1, pending lead freeze).
 *
 * The protocol system is the governance boundary for protocol objects in one
 * or more logical domains (D13 5.1.5-5.3.2). It owns:
 *   - the immutable protocol definition registry (content-addressed; old
 *     definitions are retained; a definition never creates an instance);
 *   - protocol instances bound to a realm and a definition (runtime Cell
 *     roles; the definition is not an execution domain);
 *   - implementation declarations (implements(x, d)) as untrusted claims;
 *   - module-group definitions, membership predicates and candidate indexes;
 *   - per-realm meta-protocol governance (controller, control_gen, audited
 *     installs) and the domain table.
 *
 * Responsibilities A-G (D13 5.3; seven blocks, not seven processes):
 *   A entry/self-check  : configure + selfcheck + initial root domain creation.
 *   B module-group load : register_group / evaluate_member / classify.
 *   C plugin load       : register_implementation (after meta_loader validated
 *                         the plugin ABI/entry; declarations are claims).
 *   D unload            : revoke_implementation / remove_group / retire_instance.
 *   E activation        : create_instance / publish_instance.
 *   F bootstrap         : install_meta (old/current rules + old/current kernel
 *                         authorization; candidate never self-validates).
 *   G domain table      : register_domain / get_domain (by realm identity;
 *                         bare-name cross-domain lookup is deliberately absent).
 *
 * Governance: every mutating operation carries lv_protocol_governance with a
 * non-zero op id, actor, auth_version and the realm's current control_gen and
 * controller. A stale control_gen or old controller is rejected
 * (E_OUT_OF_SCOPE / protocol.control_stale): after a meta replacement the old
 * controller's commands are no longer accepted (MPS-27). A governance record
 * is evidence of an already-admitted operation; these ops do not grant
 * authority themselves and every governed effect still passes the gate.
 *
 * Protocol-before-implementation: register_implementation, create_instance and
 * publish_instance require the referenced definition content_hash to be
 * registered; registering a definition never makes an implementation or
 * provider appear. Three conditions remain distinct (MPS-26): definition
 * registered, instance published, provider selected, and runtime authorization
 * is checked separately by the gate.
 *
 * Module groups: membership is a predicate over declarations, exact required
 * type pins and required evidence; it is not ownership. A group never holds
 * member lifecycle; group exit never destroys instances (MPS-22).
 *
 * Protocol system instances are scoped to a realm for instances, domains and
 * governance; definitions are content-addressed and therefore reusable by
 * several realms (the same d may be referenced by different p in different
 * realms). A definition/instance/group relation in one realm never makes an
 * object effective in another realm.
 *
 * ABI: LVMPS_PROTOCOL_SYSTEM_API_VERSION=1; struct_size must equal the current
 * structure size; reserved fields must be 0. Error mapping (closed lv_err set
 * unchanged; detail token in lv_diag.detail):
 *   bad args / struct_size / flags / reserved / zero required id
 *                                              -> E_INTERNAL (protocol.args)
 *   unsupported definition format/encoding or contract
 *                                              -> E_TYPE_MISMATCH / VERSION_MISMATCH
 *                                                 (protocol.version)
 *   malformed definition/group/decl (empty or
 *     over-bound strings, duplicate names, missing
 *     semantics, bad capability hash, no methods, bad
 *     instances/duplicates, hash mismatch)     -> E_TYPE_MISMATCH / TYPE_MISMATCH
 *                                                 (protocol.definition)
 *   same (id, version) with different content  -> E_TYPE_MISMATCH / VERSION_MISMATCH
 *                                                 (protocol.duplicate)
 *   unknown definition/instance/group/impl/domain
 *                                              -> E_OUT_OF_SCOPE / MISSING_COVERAGE
 *                                                 (protocol.unknown)
 *   operation phase violated (impl before
 *     definition, publish without definition,
 *     instance before domain, retire before
 *     withdraw, duplicate active handover)     -> E_NOT_READY / NOT_READY
 *                                                 (protocol.phase / protocol.state)
 *   stale control_gen / old controller / foreign realm
 *                                              -> E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *                                                 (protocol.control_stale)
 *   candidate self-validation / self-publish   -> E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *                                                 (protocol.self_publish)
 *   checks_failed != 0 or unsupported A0-A3    -> E_OUT_OF_SCOPE / OUT_OF_SCOPE
 *                                                 (protocol.validate)
 *   withdraw/retire/remove with missing or
 *     insufficient attestation when relations
 *     may exist                                -> E_NOT_READY / NOT_READY
 *                                                 (protocol.relation)
 *   conflicting existing relation/declaration  -> E_TYPE_MISMATCH / TYPE_MISMATCH
 *                                                 (protocol.conflict)
 *   capacity exhausted                         -> E_POOL_FULL / CAPACITY
 *                                                 (protocol.capacity)
 *   unknown candidate cell                     -> E_STALE_HANDLE (protocol.candidate)
 *   compare errors: unknown hash               -> E_OUT_OF_SCOPE (protocol.unknown)
 *   compare itself returns LV_OK with result.verdict LEGAL/PROBLEM/UNDECIDABLE.
 */
#ifndef LVMPS_KERNEL_PROTOCOL_H
#define LVMPS_KERNEL_PROTOCOL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/image.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_PROTOCOL_SYSTEM_API_VERSION 1u
#define LVMPS_PROTOCOL_SYSTEM_OPS_SYMBOL "lvmps_protocol_system_ops_v1"

#define LVMPS_PROTOCOL_SYSTEM_MAX_DEFINITIONS 256u
#define LVMPS_PROTOCOL_SYSTEM_MAX_INSTANCES 256u
#define LVMPS_PROTOCOL_SYSTEM_MAX_GROUPS 128u
#define LVMPS_PROTOCOL_SYSTEM_MAX_IMPLEMENTATIONS 128u
#define LVMPS_PROTOCOL_SYSTEM_MAX_DOMAINS 32u
#define LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS 32u
#define LVMPS_PROTOCOL_SYSTEM_MAX_META_INSTALLS 32u

/* Stable diagnostic detail tokens (lv_diag.detail). */
#define LVMPS_DETAIL_PROTOCOL_ARGS "protocol.args"
#define LVMPS_DETAIL_PROTOCOL_VERSION "protocol.version"
#define LVMPS_DETAIL_PROTOCOL_DEFINITION "protocol.definition"
#define LVMPS_DETAIL_PROTOCOL_DUPLICATE "protocol.duplicate"
#define LVMPS_DETAIL_PROTOCOL_UNKNOWN "protocol.unknown"
#define LVMPS_DETAIL_PROTOCOL_PHASE "protocol.phase"
#define LVMPS_DETAIL_PROTOCOL_STATE "protocol.state"
#define LVMPS_DETAIL_PROTOCOL_CONTROL_STALE "protocol.control_stale"
#define LVMPS_DETAIL_PROTOCOL_SELF_PUBLISH "protocol.self_publish"
#define LVMPS_DETAIL_PROTOCOL_VALIDATE "protocol.validate"
#define LVMPS_DETAIL_PROTOCOL_RELATION "protocol.relation"
#define LVMPS_DETAIL_PROTOCOL_CONFLICT "protocol.conflict"
#define LVMPS_DETAIL_PROTOCOL_CAPACITY "protocol.capacity"
#define LVMPS_DETAIL_PROTOCOL_CANDIDATE "protocol.candidate"
#define LVMPS_DETAIL_PROTOCOL_MEMBER "protocol.member"
#define LVMPS_DETAIL_PROTOCOL_GROUP "protocol.group"
#define LVMPS_DETAIL_PROTOCOL_SCOPE "protocol.scope"

/* Governance evidence attached to a mutating operation. realm selects the
 * domain whose controller/control_gen must match. For global registries
 * (definitions, groups, implementations) realm must be the registering
 * authority's realm. control_gen/controller must equal the realm's current
 * values; a stale generation is rejected and never retried with new rights. */
typedef struct lv_protocol_governance {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t realm;
    lv_op_id op;          /* valid non-zero governing operation id */
    lv_cell_id actor;     /* governor/meta-protocol/authority Cell */
    uint64_t control_gen; /* current governance generation (non-zero) */
    lv_cell_id controller;/* expected current controller */
    uint64_t auth_version;/* non-zero admitted authorization version */
    uint32_t mode;        /* lv_mode */
    uint32_t reserved;
    lv_evidence evidence;
} lv_protocol_governance;

/* Attestation required before retiring/withdrawing a relation that may have
 * live users. The protocol system cannot inspect slots/handover; the caller
 * must attest that new resolution/admission is closed and actual users have
 * exited or transferred. Missing attestation fails closed (protocol.relation).
 * A false attestation is a boundary violation handled by the normal fault
 * machinery; the protocol system never silently assumes zero users. */
enum {
    LV_PROTOCOL_ATTEST_NONE = 0,
    LV_PROTOCOL_ATTEST_NO_USERS = 1u << 0,     /* zero actual users */
    LV_PROTOCOL_ATTEST_DRAINED = 1u << 1,      /* drained by handover/lifecycle */
    LV_PROTOCOL_ATTEST_TRANSFERRED = 1u << 2,  /* users moved to a successor */
    LV_PROTOCOL_ATTEST_NO_BINDINGS = 1u << 3,  /* no active slot/group binding */
    LV_PROTOCOL_ATTEST_MASK = 0x0Fu
};

typedef struct lv_protocol_attestation {
    uint32_t struct_size;
    uint32_t flags; /* one or more LV_PROTOCOL_ATTEST_* required */
    uint32_t reserved;
    uint32_t reserved2;
    lv_op_id op;
    lv_evidence evidence; /* required unless a flag alone is sufficient */
} lv_protocol_attestation;

/* ------------------------------------------------------- protocol instances */

typedef enum lv_protocol_instance_state {
    LV_PROTOCOL_INSTANCE_NONE = 0,
    LV_PROTOCOL_INSTANCE_CONSTRUCTED = 1, /* unpublished; no realm resolution */
    LV_PROTOCOL_INSTANCE_PUBLISHED = 2,   /* resolvable in its realm */
    LV_PROTOCOL_INSTANCE_WITHDRAWN = 3,   /* new resolution closed; users drain */
    LV_PROTOCOL_INSTANCE_RETIRED = 4      /* terminal; history retained */
} lv_protocol_instance_state;

/* Composition member: an instance referenced by a composite protocol
 * instance. Members must be in the same realm and their definitions present;
 * a composite may expose a declared subset of member methods and must list
 * remaining external requirements. Conflicting same-name methods with
 * different signatures are rejected, never overridden by load order. */
typedef struct lv_protocol_member_ref {
    uint64_t instance_id;
    uint64_t realm;
    uint64_t content_hash;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_protocol_member_ref;

/* Construct an unpublished protocol instance. cell must be an existing Cell
 * in realm (not DESTROYED/FAILED) with role PROTOCOL_INSTANCE; construction
 * does not change the Cell state and grants no service right. The definition
 * must already be registered. member_count == 0 is a non-composite instance.
 * On success instance_id is assigned; the instance is CONSTRUCTED and is not
 * yet resolvable in the realm. */
typedef struct lv_protocol_instance_spec {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_protocol_governance gov;
    uint64_t realm;
    lv_cell_id cell;
    const char *protocol_id;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint32_t handover_class; /* must equal the definition handover class */
    uint32_t member_count;   /* 0..LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS */
    const lv_protocol_member_ref *members;
    uint32_t exposed_method_count;
    const char *const *exposed_methods;
    uint32_t remaining_requirement_count;
    const char *const *remaining_requirements;
    uint32_t reserved;
    uint32_t reserved2;
} lv_protocol_instance_spec;

/* Instance record. Pointers are owned by the protocol system. generation is
 * the instance Cell generation; an instance never changes its Cell identity
 * or definition. created_at/published_at are monotonic boot-scoped times. */
typedef struct lv_protocol_instance_record {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state;          /* lv_protocol_instance_state */
    uint32_t handover_class; /* lv_protocol_handover_class */
    uint64_t instance_id;
    uint64_t realm;
    lv_cell_id cell;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint64_t generation;
    uint64_t control_gen;   /* control generation at construction */
    lv_op_id created_op;
    lv_cell_id governor;
    const char *protocol_id;
    uint32_t member_count;
    uint32_t exposed_method_count;
    uint32_t remaining_requirement_count;
    uint32_t reserved;
    const lv_protocol_member_ref *members;
    const char *const *exposed_methods;
    const char *const *remaining_requirements;
    lv_mono_time created_at;
    lv_mono_time published_at; /* zero until published */
    lv_mono_time retired_at;   /* zero until retired */
} lv_protocol_instance_record;

/* --------------------------------------------------- implementation claims */

/* Register a loaded implementation's declaration. The cell must be an existing
 * Cell in gov.realm; every impl_ref.content_hash must already be registered
 * (protocol-before-implementation; otherwise E_NOT_READY/protocol.phase). An
 * implementation may declare several protocols; each is checked separately.
 * Registering a declaration never creates/validates a definition, never
 * selects a provider and never grants authority. Same cell/protocol with the
 * same declaration is idempotent; a different declaration conflicts
 * (protocol.conflict). Requires gov.control_gen/controller match. */
typedef struct lv_protocol_impl_decl {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_protocol_governance gov;
    lv_cell_id cell;
    uint64_t load_id; /* meta_loader load id (0 if not loaded by meta_loader) */
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t handover_class; /* must match each declared definition */
    uint32_t impl_count;     /* 1..LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS */
    const lv_protocol_impl_ref *impls;
    uint32_t type_pin_count; /* 0..LVMPS_PROTOCOL_SYSTEM_MAX_MEMBERS */
    const lv_type_pin *type_pins;
    uint32_t reserved;
    uint32_t reserved2;
    lv_evidence declaration_evidence; /* loader validation evidence; a claim, not a proof */
} lv_protocol_impl_decl;

typedef struct lv_protocol_impl_record {
    uint32_t struct_size;
    uint32_t flags;
    lv_cell_id cell;
    uint64_t load_id;
    uint64_t realm;
    uint64_t plugin_id_hash;
    const char *plugin_id;
    uint32_t plugin_version;
    uint32_t handover_class;
    uint32_t impl_count;
    uint32_t type_pin_count;
    const lv_protocol_impl_ref *impls;
    const lv_type_pin *type_pins;
    uint64_t declared_at_op; /* op sequence/op id is in declaration; 0 reserved */
    uint32_t reserved;
    uint32_t reserved2;
} lv_protocol_impl_record;

/* ------------------------------------------------------- meta installation */

enum {
    LV_META_INSTALL_INITIAL_ROOT = 1u << 0, /* first root: no prior controller */
    LV_META_INSTALL_REPLACE = 1u << 1,      /* replace by old/current rules */
    LV_META_INSTALL_FLAG_MASK = 3u
};

/* Install/replace the meta-protocol controller of a realm (block F).
 *   - INITIAL_ROOT is allowed only when the realm has no controller yet;
 *     old_control_gen/rules_control_gen may be 0 and the initial root is the
 *     trusted bootstrap material (D13 5.3). All other operations require the
 *     realm's controller/control_gen.
 *   - REPLACE requires old_control_gen == current control_gen, gov matching
 *     the current controller, rules_control_gen == current control_gen, and
 *     gov.actor != candidate_cell: the candidate's own new rules never
 *     validate or approve the candidate (no self-publish). checks_passed
 *     carries the A0-A3 bits run by old/current rules and kernel
 *     authorization (M6c); checks_failed must be 0. M3 records the evidence
 *     and does not claim A0-A3 completeness by itself.
 * On commit control_gen advances monotonically and controller becomes
 * candidate_cell; old control commands are then rejected. The install record
 * is retained for audit. */
typedef struct lv_meta_install_spec {
    uint32_t struct_size;
    uint32_t flags; /* LV_META_INSTALL_* */
    lv_protocol_governance gov;
    uint64_t realm;
    uint64_t old_control_gen;
    lv_cell_id candidate_cell;
    uint64_t candidate_instance_id; /* optional; 0 if not an instance */
    const char *candidate_protocol_id;
    uint64_t candidate_protocol_version;
    uint64_t candidate_content_hash;
    const char *rules_ref;
    uint64_t rules_control_gen;
    uint64_t kernel_auth_ref;
    uint32_t checks_passed; /* LV_BOOT_CHECK_* bits from old/current rules */
    uint32_t checks_failed;
    uint32_t mode;
    uint32_t reserved;
    lv_evidence evidence;
} lv_meta_install_spec;

typedef struct lv_meta_install_record {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t outcome; /* 1 = committed */
    uint32_t reserved;
    uint64_t install_id;
    uint64_t realm;
    uint64_t old_control_gen;
    uint64_t new_control_gen;
    lv_cell_id old_controller;
    lv_cell_id new_controller;
    lv_cell_id candidate_cell;
    uint64_t candidate_content_hash;
    uint64_t rules_control_gen;
    uint64_t kernel_auth_ref;
    uint32_t checks_passed;
    uint32_t checks_failed;
    uint32_t mode;
    uint32_t reserved2;
    lv_op_id op;
    lv_cell_id actor;
    lv_evidence evidence;
    lv_mono_time installed_at;
} lv_meta_install_record;

/* ------------------------------------------------------------- domain table */

enum {
    LV_PROTOCOL_DOMAIN_INITIAL_ROOT = 1u << 0, /* trusted initial domain root */
    LV_PROTOCOL_DOMAIN_FLAG_MASK = 1u
};

/* Register a logical domain (realm). The first registration for a realm must
 * carry INITIAL_ROOT (trusted initial material) and sets the initial
 * controller/control_gen; it cannot be repeated. Later changes to controller
 * go through install_meta. domain_name is display/audit data only: this API
 * has no bare-name lookup; callers always resolve by realm identity, so
 * cross-domain ambiguity is impossible here (block G). */
typedef struct lv_protocol_domain_spec {
    uint32_t struct_size;
    uint32_t flags; /* LV_PROTOCOL_DOMAIN_* */
    uint64_t realm;
    const char *domain_name; /* non-empty, bounded */
    lv_cell_id system_cell;  /* protocol system Cell for this realm */
    lv_cell_id controller;
    uint64_t control_gen;    /* non-zero; initial generation (e.g. 1) */
    uint64_t reserved;
    lv_evidence evidence;
} lv_protocol_domain_spec;

typedef struct lv_protocol_domain_record {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t realm;
    const char *domain_name;
    lv_cell_id system_cell;
    lv_cell_id controller;
    uint64_t control_gen;
    uint64_t installed_at_op;
    lv_mono_time created_at;
} lv_protocol_domain_record;

/* ------------------------------------------------------------ system info */

/* Selfcheck invariant bits (block A). All requested checks must pass for a
 * CLEAN result; each failure names a detail token and never mutates state. */
enum {
    LV_META_SELFCHECK_GOVERNANCE = 1u << 0,
    LV_META_SELFCHECK_DEFINITIONS = 1u << 1,
    LV_META_SELFCHECK_INSTANCES = 1u << 2,
    LV_META_SELFCHECK_GROUPS = 1u << 3,
    LV_META_SELFCHECK_IMPLS = 1u << 4,
    LV_META_SELFCHECK_DOMAINS = 1u << 5,
    LV_META_SELFCHECK_ALL = 0x3Fu
};

typedef struct lv_meta_selfcheck_report {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t checks;       /* LV_META_SELFCHECK_* requested */
    uint32_t failed;       /* bits that failed */
    uint64_t definition_count;
    uint64_t instance_count;
    uint64_t published_instances;
    uint64_t group_count;
    uint64_t implementation_count;
    uint64_t domain_count;
    uint64_t meta_install_count;
    lv_diag diag;
} lv_meta_selfcheck_report;

typedef struct lv_protocol_system_info {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t realm;
    uint64_t control_gen;
    lv_cell_id controller;
    lv_cell_id system_cell;
    uint64_t definition_count;
    uint64_t instance_count;
    uint64_t published_instances;
    uint64_t group_count;
    uint64_t implementation_count;
    uint64_t meta_install_count;
    lv_mono_time sampled_at;
} lv_protocol_system_info;

typedef struct lv_protocol_system_stats {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t definitions;
    uint64_t instances;
    uint64_t published;
    uint64_t withdrawn;
    uint64_t retired;
    uint64_t groups;
    uint64_t implementations;
    uint64_t domains;
    uint64_t meta_installs;
    uint64_t rejected_operations;
    uint64_t identity_mismatches;
    uint64_t stale_control_rejects;
    uint64_t self_publish_rejects;
    uint64_t member_evaluations;
    uint64_t members;
    uint64_t undecidable_members;
    uint64_t conflict_members;
    uint64_t capacity_rejects;
} lv_protocol_system_stats;

typedef struct lv_protocol_system_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;        /* optional; used for fault facts / admission context */
    lv_fault_log *faults; /* optional; failures still fail closed without it */
    uint32_t max_definitions;
    uint32_t max_instances;
    uint32_t max_groups;
    uint32_t max_implementations;
    uint32_t max_domains;
    uint32_t reserved;
} lv_protocol_system_config;

/* Protocol system ops. ctx is plugin-private. configure must succeed once
 * before any other operation (unconfigured -> E_NOT_READY). Records returned
 * through out pointers are copies whose pointer fields are owned by the
 * service and valid for its lifetime. List functions follow the CellCore
 * convention: *out_count receives the total; if cap is too small, cap entries
 * are filled and LV_E_ARENA_FULL is returned. */
typedef struct lv_protocol_system_ops {
    uint32_t api_version; /* LVMPS_PROTOCOL_SYSTEM_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*configure)(void *ctx, const lv_protocol_system_config *cfg,
                        lv_diag *diag);

    /* ---- definitions ---- */
    lv_err (*register_definition)(void *ctx,
                                  const lv_protocol_definition *def,
                                  const lv_protocol_governance *gov,
                                  lv_protocol_record *out, lv_diag *diag);
    lv_err (*get_definition)(void *ctx, const char *protocol_id,
                             uint64_t protocol_version,
                             lv_protocol_record *out, lv_diag *diag);
    lv_err (*get_definition_by_hash)(void *ctx, uint64_t content_hash,
                                     lv_protocol_record *out,
                                     lv_diag *diag);
    /* Compare two registered definitions. purpose is LV_PROTOCOL_COMPARE_*.
     * Returns LV_OK with out->verdict (LEGAL/PROBLEM/UNDECIDABLE); only
     * argument/unknown-hash errors return a non-OK status. */
    lv_err (*compare_definitions)(void *ctx, uint64_t consumer_content_hash,
                                  uint64_t provider_content_hash,
                                  uint32_t purpose, lv_protocol_compat *out,
                                  lv_diag *diag);

    /* ---- instances ---- */
    lv_err (*create_instance)(void *ctx,
                              const lv_protocol_instance_spec *spec,
                              lv_protocol_instance_record *out,
                              lv_diag *diag);
    lv_err (*publish_instance)(void *ctx, uint64_t instance_id,
                               const lv_protocol_governance *gov,
                               lv_protocol_instance_record *out,
                               lv_diag *diag);
    lv_err (*withdraw_instance)(void *ctx, uint64_t instance_id,
                                const lv_protocol_governance *gov,
                                const lv_protocol_attestation *att,
                                lv_protocol_instance_record *out,
                                lv_diag *diag);
    lv_err (*retire_instance)(void *ctx, uint64_t instance_id,
                              const lv_protocol_governance *gov,
                              const lv_protocol_attestation *att,
                              lv_protocol_instance_record *out,
                              lv_diag *diag);
    lv_err (*get_instance)(void *ctx, uint64_t instance_id,
                           lv_protocol_instance_record *out, lv_diag *diag);
    lv_err (*list_instances)(void *ctx, uint64_t realm,
                             lv_protocol_instance_record *out, size_t cap,
                             size_t *out_count, lv_diag *diag);

    /* ---- implementation claims ---- */
    lv_err (*register_implementation)(void *ctx,
                                      const lv_protocol_impl_decl *decl,
                                      lv_protocol_impl_record *out,
                                      lv_diag *diag);
    lv_err (*revoke_implementation)(void *ctx, lv_cell_id cell,
                                    uint64_t load_id,
                                    const lv_protocol_governance *gov,
                                    lv_diag *diag);
    lv_err (*get_implementation)(void *ctx, lv_cell_id cell,
                                 lv_protocol_impl_record *out, lv_diag *diag);

    /* ---- module groups ---- */
    lv_err (*register_group)(void *ctx, const lv_module_group *group,
                             const lv_protocol_governance *gov,
                             lv_module_group_record *out, lv_diag *diag);
    lv_err (*get_group)(void *ctx, const char *group_id,
                        uint64_t group_version,
                        lv_module_group_record *out, lv_diag *diag);
    /* Evaluate one candidate against a group's predicate. Returns LV_OK with
     * out->state (MEMBER/NOT_MEMBER/UNDECIDABLE/CONFLICT); invalid args or
     * unknown group/candidate return an error. */
    lv_err (*evaluate_member)(void *ctx, const char *group_id,
                              uint64_t group_version, lv_cell_id candidate,
                              lv_group_member_eval *out, lv_diag *diag);
    /* Classify candidates in a realm (0 = all realms) for a group. Returns
     * LV_OK with the evaluation rows; list convention for capacity. */
    lv_err (*classify)(void *ctx, const char *group_id, uint64_t group_version,
                       uint64_t realm, lv_group_member_eval *out, size_t cap,
                       size_t *out_count, lv_diag *diag);
    lv_err (*remove_group)(void *ctx, const char *group_id,
                           uint64_t group_version,
                           const lv_protocol_governance *gov,
                           const lv_protocol_attestation *att,
                           lv_diag *diag);

    /* ---- meta governance / domain table ---- */
    lv_err (*register_domain)(void *ctx,
                              const lv_protocol_domain_spec *spec,
                              lv_protocol_domain_record *out, lv_diag *diag);
    lv_err (*get_domain)(void *ctx, uint64_t realm,
                         lv_protocol_domain_record *out, lv_diag *diag);
    lv_err (*install_meta)(void *ctx, const lv_meta_install_spec *spec,
                           lv_meta_install_record *out, lv_diag *diag);
    lv_err (*get_meta_install)(void *ctx, uint64_t install_id,
                               lv_meta_install_record *out, lv_diag *diag);

    /* ---- observation ---- */
    lv_err (*get_system_info)(void *ctx, uint64_t realm,
                              lv_protocol_system_info *out, lv_diag *diag);
    lv_err (*selfcheck)(void *ctx, uint64_t realm, uint32_t checks,
                        lv_meta_selfcheck_report *out, lv_diag *diag);
    lv_err (*stats)(void *ctx, lv_protocol_system_stats *out, lv_diag *diag);
} lv_protocol_system_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_PROTOCOL_H */
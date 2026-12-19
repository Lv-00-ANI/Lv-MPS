/* lv-MPS v1.11 public contract: type system data contract.
 *
 * Layer: type (shared by the kernel type system, checker plugins and type
 * authorities). Maturity: M1 frozen (type registration records, CIC model
 * reference, checker binding, composition, ownership derivation, base type
 * catalogue, root/self-certification rules) plus additive M2 declarations
 * (ownership extension, canonical type snapshots, compiled check views,
 * TypePin, explicit M2 caps). Every M1 field, value and rule is unchanged.
 *
 * A type is a constraint set: a CIC model (approximate, with an explicit model
 * scope and residual declaration) plus checker plugins that judge concrete
 * objects/operations at the boundary. Types are declarative data: they are not
 * executable objects, they do not prove behavior correctness and they do not
 * execute constraints or dispositions. All pointers in registration/record
 * structures are borrowed for the call (registration) or owned by the type
 * system for its lifetime (records); callers must not free or retain them
 * across unload.
 *
 * Root and self-certification rules (M1):
 *   - Base types (LV_BASE_TYPE_* IDs) and base checkers are the root; they are
 *     registered only during the bootstrap phase and are sealed before user
 *     registration is allowed. Base IDs and the [0x1001..0x100B] range are
 *     reserved: user registrations must not use them.
 *   - A user type must bind a registered rooted checker and its composition
 *     must include registered member types; both chains must resolve to the
 *     base root. Missing checker, missing dependency, missing member, self
 *     reference, mutual/cyclic dependency and unrooted chains are rejected.
 *   - A user candidate cannot certify itself: base registration after seal,
 *     user claims of BASE_ROOT, base ID reuse and base-name spoofing are
 *     rejected. Sequential registration plus dependency closure makes cycles
 *     unrepresentable (a dependency must already be registered).
 *   - Checklists are bound to immutable type versions; any model, checker,
 *     composition or dependency change requires a new type_version. Same
 *     (type_id, type_version) is immutable: identical content is idempotent,
 *     different content is a type mismatch.
 *
 * M1 content hashes use FNV-1a 64 (lvmps_fnv1a64), consistent with the M0
 * evidence/identity hashes; this is an integrity/traceability aid, not a
 * cryptographic content address. M2 may add a cryptographic content address
 * through a new record/format version without changing M1 version semantics.
 *
 * M2 additions (all optional/zero-default for M1 callers):
 *   - Explicit M2 caps (LVMPS_TYPE_*_MAX) mirror the bounded capacities the
 *     type system already enforces; snapshot validation and tests use them.
 *   - Ownership extension: per-dimension holder/derivation declarations,
 *     structured action -> dimension requirements and an effect-attribution
 *     rule. An all-zero extension keeps the exact M1 profile and the exact M1
 *     content hash; when present, the ownership extension block is appended
 *     to the M1 content hash input after the marker
 *     LVMPS_TYPE_OWNERSHIP_HASH_MARKER (see kernel/type.h for the rule).
 *   - Canonical type snapshot container (format/schema version, deterministic
 *     payload, payload hash and snapshot hash). Snapshots carry type and
 *     checker definitions only: no checker function pointers, no pins, no
 *     Cells/tasks, no leases/grants, no faults, no caches. Import never
 *     creates executable checker records and never resurrects anything; see
 *     kernel/type.h for the exact import/merge rules.
 *   - Compiled check view records: immutable, versioned, content-hashed
 *     resolutions of "type version + checker binding + dependency closure +
 *     model + CIC evidence + representation version". Views are derived data
 *     (rebuildable, never authority); the type record and checker registry
 *     remain authoritative.
 *   - TypePin: explicit (type_id, type_version, content_hash) fixed reference;
 *     pins never resolve "latest" and never change versions.
 */
#ifndef LVMPS_TYPE_H
#define LVMPS_TYPE_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Type contract version. The type schema version in the program image is
 * LVMPS_TYPE_SCHEMA_VERSION (common.h); this constant versions the M1 type
 * registration data contract below (unchanged in M2). */
#define LVMPS_TYPE_CONTRACT_VERSION 1u

/* M2 bounded field capacities (bytes exclude the terminating NUL). They mirror
 * the bounds the type system validates; larger input is rejected, never
 * truncated. */
#define LVMPS_TYPE_ID_MAX 96u    /* checker_id, dependency checker ids */
#define LVMPS_TYPE_NAME_MAX 128u /* type_id_name */
#define LVMPS_TYPE_TEXT_MAX 256u /* scope text, ownership rule text */
#define LVMPS_TYPE_ITEM_MAX 96u  /* one list/rule/action item */
#define LVMPS_TYPE_LIST_MAX 16u  /* items per list (scope/composition/ownership) */
#define LVMPS_TYPE_MEMBER_MAX 16u
#define LVMPS_TYPE_ACTION_MAX 16u

/* Stable diag.detail tokens for M2 operations (snapshot, check view, TypePin).
 * The (status, reason) pair is the primary contract; when an M2 operation
 * rejects, diag.detail carries the matching token below so that distinct
 * rejection causes stay distinguishable without extending the closed error set
 * or lv_reason. M2 NEVER adds new lv_reason or lv_err values: every failure
 * maps onto the existing closed sets (common.h). */
#define LVMPS_DETAIL_SNAPSHOT_ARGS "snapshot.args"
#define LVMPS_DETAIL_SNAPSHOT_MAGIC "snapshot.magic"
#define LVMPS_DETAIL_SNAPSHOT_VERSION "snapshot.version"
#define LVMPS_DETAIL_SNAPSHOT_MALFORMED "snapshot.malformed"
#define LVMPS_DETAIL_SNAPSHOT_HASH "snapshot.hash"
#define LVMPS_DETAIL_SNAPSHOT_RECORD "snapshot.record"
#define LVMPS_DETAIL_SNAPSHOT_CLOSURE "snapshot.closure"
#define LVMPS_DETAIL_SNAPSHOT_CONFLICT "snapshot.conflict"
#define LVMPS_DETAIL_SNAPSHOT_BASE "snapshot.base"
#define LVMPS_DETAIL_SNAPSHOT_ROOT "snapshot.root"
#define LVMPS_DETAIL_SNAPSHOT_PHASE "snapshot.phase"
#define LVMPS_DETAIL_SNAPSHOT_CAPACITY "snapshot.capacity"
#define LVMPS_DETAIL_SNAPSHOT_SIZE "snapshot.size"
#define LVMPS_DETAIL_SNAPSHOT_CHECKER "snapshot.checker"
#define LVMPS_DETAIL_SNAPSHOT_CIC "snapshot.cic"
#define LVMPS_DETAIL_VIEW_ARGS "view.args"
#define LVMPS_DETAIL_VIEW_UNKNOWN "view.unknown"
#define LVMPS_DETAIL_VIEW_STALE "view.stale"
#define LVMPS_DETAIL_VIEW_INVALID "view.invalid"
#define LVMPS_DETAIL_VIEW_CIC_PROBLEM "view.cic_problem"
#define LVMPS_DETAIL_VIEW_CIC_UNDECIDABLE "view.cic_undecidable"
#define LVMPS_DETAIL_VIEW_CHECKER_MISSING "view.checker_missing"
#define LVMPS_DETAIL_VIEW_BINDING "view.binding"
#define LVMPS_DETAIL_VIEW_CAPACITY "view.capacity"
#define LVMPS_DETAIL_PIN_ARGS "pin.args"
#define LVMPS_DETAIL_PIN_MISSING "pin.missing"
#define LVMPS_DETAIL_PIN_MISMATCH "pin.mismatch"

/* ---------------------------------------------------------------- snapshot */

/* Canonical type snapshot container v1. The container is a byte string, not a
 * C struct: fixed little-endian fields, no padding, no process pointers and
 * no handles. LVMPS_TYPE_SNAPSHOT_FORMAT_V1 versions the container; schema
 * versions the payload record layout; type_contract is the type contract
 * version above. A snapshot is append-only history evidence: export never
 * mutates state, and import only appends records or moves a type's current
 * version forward to a newer snapshot current (never backwards; see
 * kernel/type.h). */
#define LVMPS_TYPE_SNAPSHOT_FORMAT_V1 1u
#define LVMPS_TYPE_SNAPSHOT_SCHEMA_V1 1u
#define LVMPS_TYPE_SNAPSHOT_MAGIC "LVMPS-TS"
#define LVMPS_TYPE_SNAPSHOT_MAGIC_LEN 8u
#define LVMPS_TYPE_SNAPSHOT_HEADER_BYTES 64u
#define LVMPS_TYPE_SNAPSHOT_MAX_BYTES (4u * 1024u * 1024u)

/* FNV-1a 64 marker hashed before the M2 ownership extension block (only when
 * the extension is present; M1 types without an extension keep the exact M1
 * content hash). Bytes: "M2OW" in little-endian order. */
#define LVMPS_TYPE_OWNERSHIP_HASH_MARKER 0x4d324f57u
/* Canonical CIC model reference. bytes is the lv-MPS canonical model encoding
 * (lvcic-model) with no process pointers, no names in identity and no CIC
 * handles; the concrete AST encoding belongs to the CIC front end, while the
 * public contract fixes the reference identity below. length must be > 0 and
 * content_hash must be non-zero and equal to lvmps_fnv1a64(bytes, len). */
#define LVMPS_CIC_MODEL_FORMAT_CANON_V1 1u
#define LVMPS_CIC_MODEL_ENCODING_V1 1u
/* lv_judge_request.view_codec used by the type system when it asks the fixed
 * point judge (LV_JUDGE_TYPE) to validate a type model. view bytes are the
 * canonical model bytes; operation facts are empty in M1 (facts_codec 0). */
#define LVMPS_TYPE_MODEL_VIEW_CODEC_V1 1u
/* Fixed model-validation budget used by the type system (M1). The decider
 * must respect the request budget and report exhaustion as UNDECIDABLE with
 * LV_REASON_BUDGET_EXHAUSTED; facts/state are never upgraded by the caller. */
#define LVMPS_TYPE_MODEL_BUDGET_STEPS 200000ull
#define LVMPS_TYPE_MODEL_BUDGET_BYTES 65536ull
#define LVMPS_TYPE_MODEL_BUDGET_DEPTH 128u

typedef struct lv_cic_model_ref {
    uint32_t format;           /* LVMPS_CIC_MODEL_FORMAT_CANON_V1 */
    uint32_t encoding_version; /* LVMPS_CIC_MODEL_ENCODING_V1 */
    const uint8_t *bytes;      /* canonical model bytes, borrowed */
    size_t len;                /* > 0 */
    uint64_t content_hash;     /* lvmps_fnv1a64(bytes, len); non-zero */
} lv_cic_model_ref;

/* Model scope declaration. The model is allowed to be approximate, but the
 * approximation must be registered: summary states what is modeled;
 * residual_note states the unmodeled residual and why it is acceptable or how
 * it is handled; abstractions/residuals/obligations list named items.
 * obligations may be empty only when residual_note explains that no CIC
 * proof obligation is claimed; summary and residual_note are mandatory. */
typedef struct lv_model_scope {
    const char *const *abstractions;
    uint32_t abstraction_count;
    const char *const *residuals;
    uint32_t residual_count;
    const char *const *obligations;
    uint32_t obligation_count;
    const char *summary;       /* required, non-empty */
    const char *residual_note; /* required, non-empty */
    uint32_t flags;            /* must be 0 */
    uint32_t reserved;
} lv_model_scope;

/* ------------------------------------------------------------- base types */

/* M1 base type catalogue. Base types are the kernel-provided resource and
 * ownership root; user types are added through the type system and must
 * resolve to this root. Base IDs are stable and reserved; handle_type_tag for
 * base types equals the base ID. The catalogue is reported by
 * lvmps_base_type_catalog(); required == 1 marks the M1 required root set
 * (memory, cpu, handle, ownership). GPU and the remaining base types are
 * part of the catalogue and may be registered when available; unavailable
 * base types must be reported by the type system, not silently approximated
 * by a user type. */
enum lv_base_type_id {
    LV_BASE_TYPE_MEMORY = 0x1001u,
    LV_BASE_TYPE_CPU = 0x1002u,
    LV_BASE_TYPE_GPU = 0x1003u,
    LV_BASE_TYPE_PATH = 0x1004u,
    LV_BASE_TYPE_HANDLE = 0x1005u,
    LV_BASE_TYPE_QUOTA = 0x1006u,
    LV_BASE_TYPE_EFFECT = 0x1007u,
    LV_BASE_TYPE_OWNERSHIP = 0x1008u,
    LV_BASE_TYPE_SERVICE = 0x1009u,
    LV_BASE_TYPE_EXTERNAL_IO = 0x100Au,
    LV_BASE_TYPE_EXEC = 0x100Bu
};

#define LVMPS_BASE_TYPE_FIRST 0x1001u
#define LVMPS_BASE_TYPE_LAST 0x100Bu
#define LVMPS_BASE_TYPE_COUNT 11u
#define LVMPS_BASE_TYPE_IS_BASE(id) \
    (((id) >= LVMPS_BASE_TYPE_FIRST) && ((id) <= LVMPS_BASE_TYPE_LAST))

#define LVMPS_BASE_TYPE_MEMORY_NAME "base.memory"
#define LVMPS_BASE_TYPE_CPU_NAME "base.cpu"
#define LVMPS_BASE_TYPE_GPU_NAME "base.gpu"
#define LVMPS_BASE_TYPE_PATH_NAME "base.path"
#define LVMPS_BASE_TYPE_HANDLE_NAME "base.handle"
#define LVMPS_BASE_TYPE_QUOTA_NAME "base.quota"
#define LVMPS_BASE_TYPE_EFFECT_NAME "base.effect"
#define LVMPS_BASE_TYPE_OWNERSHIP_NAME "base.ownership"
#define LVMPS_BASE_TYPE_SERVICE_NAME "base.service"
#define LVMPS_BASE_TYPE_EXTERNAL_IO_NAME "base.external_io"
#define LVMPS_BASE_TYPE_EXEC_NAME "base.exec"

typedef struct lv_base_type_entry {
    uint64_t type_id;        /* lv_base_type_id value */
    uint32_t handle_type_tag;/* == type_id (fits in 32 bits) */
    uint32_t required;       /* 1 = required in the M1 base root */
    const char *name;        /* static canonical name */
    uint32_t flags;          /* must be 0 */
    uint32_t reserved;
} lv_base_type_entry;

/* Return the static M1 base catalogue. Out pointers must be non-NULL. */
lv_err lvmps_base_type_catalog(const lv_base_type_entry **out_entries,
                               uint32_t *out_count);

/* ------------------------------------------------------- checker metadata */

typedef enum lv_checker_path_class {
    LV_CHECKER_FAST = 1, /* bounded: no heap alloc/blocking/syscall */
    LV_CHECKER_SLOW = 2  /* may allocate/block/cross process; slow path only */
} lv_checker_path_class;

typedef struct lv_checker_budget {
    uint64_t steps; /* declared step bound; required non-zero */
    uint64_t bytes; /* declared byte bound; required non-zero */
    uint32_t depth; /* declared recursion/depth bound; >= 1 */
    uint32_t reserved;
} lv_checker_budget;

/* Checker dependency. checker_id must be non-empty and checker_id_hash must
 * equal lvmps_fnv1a64(checker_id); the dependency must already be registered
 * with version >= min_version. Dependencies must correspond to the type
 * composition, be closed, acyclic and rooted at a base checker. */
typedef struct lv_checker_dep {
    const char *checker_id;
    uint64_t checker_id_hash;
    uint32_t min_version;
    uint32_t reserved;
} lv_checker_dep;

/* Checker reference used inside a type registration request. The bindings
 * are resolved and validated against the registered checker record; the type
 * record exposes the full lv_checker_binding. */
enum {
    LV_CHECKER_REF_FLAG_NONE = 0,
    LV_CHECKER_REF_FLAG_BASE_ROOT = 1u << 0,
    LV_CHECKER_REF_FLAG_RESERVED_MASK = ~1u
};

typedef struct lv_checker_ref {
    const char *checker_id;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t flags; /* LV_CHECKER_REF_FLAG_* */
} lv_checker_ref;

/* Checker binding as recorded in a type record. content_hash is the checker
 * content hash (the same value as lv_checker_ops.content_hash), not the type
 * registration content hash. deps is borrowed from the checker registry. */
typedef struct lv_checker_binding {
    const char *checker_id;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t path_class; /* lv_checker_path_class */
    uint64_t content_hash;
    lv_checker_budget budget;
    const lv_checker_dep *deps;
    uint32_t dependency_count;
    uint32_t flags; /* LV_CHECKER_REF_FLAG_* */
} lv_checker_binding;

/* -------------------------------------------------------- composition */

typedef enum lv_type_member_role {
    LV_TYPE_MEMBER_COMPONENT = 1,
    LV_TYPE_MEMBER_FIELD = 2,
    LV_TYPE_MEMBER_PROTOCOL = 3,
    LV_TYPE_MEMBER_EFFECT = 4
} lv_type_member_role;

/* Reference to a registered constituent type version (always an already
 * registered version in M1; a candidate cannot reference itself). */
typedef struct lv_type_ref {
    uint64_t type_id;
    uint64_t type_version;
    uint32_t role;  /* lv_type_member_role */
    uint32_t flags; /* must be 0 */
} lv_type_ref;

/* Type composition. A registration is incomplete when every composition list
 * is empty. A user type must have at least one member type and its member
 * chain must resolve to a base type; base types may have zero members. */
typedef struct lv_type_composition {
    const char *const *constructors;
    uint32_t constructor_count;
    const char *const *fields;
    uint32_t field_count;
    const char *const *protocols;
    uint32_t protocol_count;
    const char *const *effect_specs;
    uint32_t effect_spec_count;
    const lv_type_ref *members;
    uint32_t member_count;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_type_composition;

/* ---------------------------------------------------------- ownership */

/* Five ownership dimensions (D13 v1.11 19.2): resource, effect, lifecycle,
 * definition and domain/governance. Ownership is derived from the type
 * declaration; the type layer only judges admissibility, actual transfers and
 * END actions are executed by the kernel resource/ownership mechanisms. */
enum {
    LV_OWNERSHIP_DIM_RESOURCE = 1u << 0,
    LV_OWNERSHIP_DIM_EFFECT = 1u << 1,
    LV_OWNERSHIP_DIM_LIFECYCLE = 1u << 2,
    LV_OWNERSHIP_DIM_DEFINITION = 1u << 3,
    LV_OWNERSHIP_DIM_DOMAIN = 1u << 4,
    LV_OWNERSHIP_DIM_MASK = 0x1Fu
};

/* M2 ownership extension. It is optional: an all-zero extension (NULL/0
 * fields) is the exact M1 profile. "Present" means any of dim_decl_count,
 * action_rule_count or effect_attribution_rules is non-zero/non-NULL; when
 * present it must be COMPLETE: dim_decls covers every declared dimension
 * exactly once and effect_attribution_rules is non-empty (action_rules may be
 * empty). A partial extension is rejected (E_TYPE_MISMATCH/MISSING_COVERAGE).
 * When present it completes the M1 declaration with the data the type layer
 * needs to derive and judge ownership without executing it:
 *
 *   - dim_decls: one declaration per declared ownership dimension
 *     (dim_decl_count == popcount(dimensions), each bit exactly once). Each
 *     declaration names the default holder for that dimension (e.g.
 *     "resource_owner", "creating_cell", "type_authority", "domain_owner";
 *     free-form non-empty text) and the derivation rule.
 *   - flags per dimension:
 *       SEPARABLE          the dimension may be held by an owner other than
 *                          the type's default owner (subject to action rules
 *                          and authorization);
 *       COATTACHED         the dimension must stay with the same owner as the
 *                          type's default owner; mutually exclusive with
 *                          SEPARABLE;
 *       NON_TRANSFERABLE   ownership of this dimension cannot be transferred
 *                          (END remains possible);
 *       END_ON_TERMINATE   an END action is required for this dimension when
 *                          the object terminates.
 *   - action_rules: structured requirements for named actions ("transfer",
 *     "end", "delegate", or a type-specific action). dimension_mask is the
 *     non-zero subset of declared dimensions whose owners must authorize the
 *     action; actual authorization is decided by the authorization plugin and
 *     kernel mechanism, never by the type layer. Action names are unique.
 *   - effect_attribution_rules: non-empty text declaring how effects and
 *     contributions are attributed to owners; required when the extension is
 *     present (M1 derivation_rules remain the fallback for the all-zero
 *     M1 profile).
 *
 * The type layer only judges admissibility of these declarations; actual
 * ownership transfers, END execution and authorization are performed by the
 * kernel resource/ownership mechanisms. Empty strings and unknown flag bits
 * are rejected. Strings/arrays are borrowed for registration and copied on
 * success (snapshot export uses the stored copies). */
enum {
    LV_OWNERSHIP_DIM_FLAG_NONE = 0,
    LV_OWNERSHIP_DIM_FLAG_SEPARABLE = 1u << 0,
    LV_OWNERSHIP_DIM_FLAG_COATTACHED = 1u << 1,
    LV_OWNERSHIP_DIM_FLAG_NON_TRANSFERABLE = 1u << 2,
    LV_OWNERSHIP_DIM_FLAG_END_ON_TERMINATE = 1u << 3,
    LV_OWNERSHIP_DIM_FLAG_RESERVED_MASK = ~0x0Fu
};

typedef struct lv_ownership_dim_decl {
    uint32_t dimension; /* exactly one lv_ownership_dim bit */
    uint32_t flags;     /* LV_OWNERSHIP_DIM_FLAG_* */
    const char *default_holder;  /* non-empty, <= LVMPS_TYPE_TEXT_MAX */
    const char *derivation_rule; /* non-empty, <= LVMPS_TYPE_TEXT_MAX */
} lv_ownership_dim_decl;

typedef struct lv_ownership_action_rule {
    const char *action;      /* non-empty, <= LVMPS_TYPE_ITEM_MAX */
    uint32_t dimension_mask; /* non-zero subset of declared dimensions */
    uint32_t flags;          /* must be 0 */
} lv_ownership_action_rule;

/* Ownership description. dimensions must be a non-zero subset of the five
 * dimensions; default_owner must be non-empty and describe the default holder
 * or derivation rule; at least one transfer/END/obligation/derivation rule
 * must be declared. Rules are static borrowed strings; empty string entries
 * are rejected.
 *
 * The dim_decls/action_rules/effect_attribution_rules tail is the M2
 * extension described above; zero/NULL means "M1 profile" and is valid. */
typedef struct lv_type_ownership {
    uint32_t dimensions;
    uint32_t flags; /* must be 0 */
    const char *default_owner;
    const char *const *transfer_rules;
    uint32_t transfer_rule_count;
    const char *const *end_actions;
    uint32_t end_action_count;
    const char *const *obligations;
    uint32_t obligation_count;
    const char *const *derivation_rules;
    uint32_t derivation_rule_count;
    /* M2 extension (zero/NULL = absent). */
    const lv_ownership_dim_decl *dim_decls;
    uint32_t dim_decl_count;
    const lv_ownership_action_rule *action_rules;
    uint32_t action_rule_count;
    const char *effect_attribution_rules;
} lv_type_ownership;

/* ----------------------------------------------------- type registration */

typedef enum lv_type_origin {
    LV_TYPE_ORIGIN_BASE_ROOT = 1, /* base type + base-root checker; bootstrap only */
    LV_TYPE_ORIGIN_USER = 2       /* user type; sealed phase only; rooted chain */
} lv_type_origin;

enum {
    LV_TYPE_FLAG_NONE = 0,
    LV_TYPE_FLAG_BASE_ROOT = 1u << 0,
    LV_TYPE_FLAG_RESERVED_MASK = ~1u
};

typedef enum lv_type_status {
    LV_TYPE_STATUS_NONE = 0,
    LV_TYPE_STATUS_REGISTERED = 1, /* validated and immutable */
    LV_TYPE_STATUS_SUPERSEDED = 2  /* a newer version exists; old record retained */
} lv_type_status;
/* M1/M2: a successful registration returns REGISTERED (the current version of
 * that type_id). When a newer version of the same type_id is registered, the
 * previously current version is marked SUPERSEDED; all old versions remain
 * retrievable, immutable, and usable by existing pins/instances and by the
 * gate (an old instance pinned to an old type_version keeps its old checker
 * binding and valid check view). Only one version per type_id is current at a
 * time; versions are opaque and no ordering is inferred from the numbers. The
 * current marker moves only on registration of a new version or on a snapshot
 * import whose history is provably newer (see kernel/type.h). */

/* Type registration request. All strings/arrays are borrowed for the call and
 * copied into type-system-owned storage on success. type_id is stable; base
 * IDs are reserved to BASE_ROOT registrations. handle_type_tag is non-zero and
 * identifies the type for handles/gate target_type: base types use their base
 * ID; user tags must be outside the base range (>= 0x2000) and must not
 * collide with another type_id. Multiple versions of one type share the same
 * type_id and handle_type_tag. */
typedef struct lv_type_registration {
    uint32_t struct_size;
    uint32_t origin;          /* lv_type_origin */
    uint32_t flags;           /* LV_TYPE_FLAG_*; BASE_ROOT must match origin */
    uint32_t handle_type_tag; /* non-zero; see above */
    uint64_t type_id;         /* stable identity; non-zero */
    uint64_t type_version;    /* non-zero; immutable for (type_id, version) */
    const char *type_id_name; /* non-empty canonical name, e.g. base.memory */
    lv_cic_model_ref model;
    lv_model_scope scope;
    lv_checker_ref checker;
    lv_type_composition composition;
    lv_type_ownership ownership;
    uint32_t reserved;
    uint32_t reserved2;
} lv_type_registration;

/* Type record returned by the type system. All pointers are owned by the type
 * system and remain valid while the type system is loaded (the type itself is
 * immutable once registered). content_hash is assigned deterministically by
 * the type system over the canonical registration content (FNV-1a 64); it is
 * non-zero and changes when any model, scope, checker, composition or
 * ownership input changes. For a type with an all-zero M2 ownership extension
 * the hash is exactly the M1 hash; when the extension is present it is
 * appended to the hash input after LVMPS_TYPE_OWNERSHIP_HASH_MARKER. The
 * record exposes the stored ownership including the M2 extension; snapshots
 * and pins bind content_hash, so any extension change requires a new version. */
typedef struct lv_type_record {
    uint32_t struct_size;
    uint32_t origin;
    uint32_t flags;
    uint32_t handle_type_tag;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash;
    const char *type_id_name;
    lv_cic_model_ref model;
    lv_model_scope scope;
    lv_checker_binding checker;
    lv_type_composition composition;
    lv_type_ownership ownership;
    uint32_t status; /* lv_type_status */
    uint32_t reserved;
} lv_type_record;

/* ------------------------------------------------- M2 snapshot data types */

/* Snapshot header mirror. The canonical container header is 64 bytes:
 *   off  size field
 *   0    8    magic "LVMPS-TS" (ASCII bytes, no NUL)
 *   8    4    format (LVMPS_TYPE_SNAPSHOT_FORMAT_V1)
 *   12   4    schema (LVMPS_TYPE_SNAPSHOT_SCHEMA_V1)
 *   16   4    type_contract (LVMPS_TYPE_CONTRACT_VERSION)
 *   20   4    flags (0)
 *   24   8    generation (registry content generation the snapshot was taken at)
 *   32   4    checker_count
 *   36   4    type_count
 *   40   8    payload_len
 *   48   8    payload_hash  = FNV1a64(payload)
 *   56   8    snapshot_hash = FNV1a64(header bytes 0..55 || payload)
 *   64   ...  payload
 *
 * The payload is a deterministic concatenation of little-endian fixed fields
 * and length-prefixed strings/lists, with no padding, no pointers and no
 * handles. Canonical order:
 *   payload = checker_section || type_section
 *   checker_section = u32 count || checker_record[count] sorted ascending by
 *       (checker_id byte order, then checker_version); ids unique per version.
 *   checker_record =
 *       str checker_id, u64 checker_id_hash, u32 checker_version,
 *       u32 origin, u32 flags, u32 path_class, u64 content_hash,
 *       u64 type_id, u64 type_version,
 *       u64 budget.steps, u64 budget.bytes, u32 budget.depth, u32 reserved(0),
 *       u32 dep_count || dep[dep_count]:
 *           str checker_id, u64 checker_id_hash, u32 min_version, u32 reserved(0)
 *   type_section = u32 count || type_record[count] sorted ascending by
 *       (type_id, then type_version); ids unique per version.
 *   type_record =
 *       u32 origin, u32 flags, u32 status (1 REGISTERED/current, 2 SUPERSEDED),
 *       u32 handle_type_tag, u64 type_id, u64 type_version, u64 content_hash,
 *       str type_id_name,
 *       model: u32 format, u32 encoding_version, u32 len, u8 bytes[len],
 *              u64 content_hash,
 *       scope: str_list abstractions, str_list residuals, str_list obligations,
 *              str summary, str residual_note,
 *       checker binding: str checker_id, u64 checker_id_hash,
 *              u32 checker_version, u32 path_class, u64 content_hash,
 *              budget (u64 steps, u64 bytes, u32 depth, u32 reserved(0)),
 *              u32 dep_count || dep[dep_count] (str id, u64 hash,
 *                  u32 min_version, u32 reserved(0)),
 *              u32 flags,
 *       composition: str_list constructors, str_list fields,
 *              str_list protocols, str_list effect_specs,
 *              u32 member_count || member[member_count]:
 *                  u64 type_id, u64 type_version, u32 role, u32 flags,
 *       ownership (M1): u32 dimensions, u32 flags, str default_owner,
 *              str_list transfer_rules, str_list end_actions,
 *              str_list obligations, str_list derivation_rules,
 *       ownership (M2 extension, always encoded):
 *              u32 dim_decl_count || dim_decl[dim_decl_count]:
 *                  u32 dimension, u32 flags, str default_holder,
 *                  str derivation_rule,
 *              u32 action_rule_count || action_rule[action_rule_count]:
 *                  str action, u32 dimension_mask, u32 flags,
 *              str effect_attribution_rules (len 0 = absent).
 *   str = u32 len || u8 bytes[len] (no NUL; len <= LVMPS_TYPE_TEXT_MAX for
 *         text; per-field bounds from the caps above; empty allowed only where
 *         the M1 data contract allows an empty list/text).
 *   str_list = u32 count || str[count].
 * Every string/item/array is bounded by the caps above; counts beyond the caps
 * are malformed. The payload must end exactly at payload_len (no trailing
 * bytes). status must mark exactly one current (REGISTERED) version per
 * type_id. Export includes every registered checker and type record, including
 * SUPERSEDED versions, so a snapshot is self-contained: all checkers referenced
 * by types and all dependencies, members and base roots are present in the
 * snapshot.
 *
 * Hashes use lvmps_fnv1a64 (the same non-cryptographic integrity hash as M1);
 * structural validation, root validation and CIC revalidation are the
 * authority, not the hash. A snapshot never contains checker function
 * pointers, pins, Cells/tasks, leases, grants, faults, caches or live views. */

typedef struct lv_type_snapshot_info {
    uint32_t struct_size;
    uint32_t format;
    uint32_t schema;
    uint32_t type_contract;
    uint32_t flags;
    uint32_t checker_count;
    uint32_t type_count;
    uint32_t current_type_count; /* distinct type_ids with a current version */
    uint64_t generation;
    uint64_t payload_len;
    uint64_t payload_hash;
    uint64_t snapshot_hash;
    uint64_t reserved;
} lv_type_snapshot_info;

/* Import options (M2). flags is LV_TYPE_SNAPSHOT_IMPORT_* below. struct_size
 * must equal sizeof(lv_type_snapshot_import). expected_generation /
 * expected_snapshot_hash are optional preconditions (0 = not checked). */
enum {
    LV_TYPE_SNAPSHOT_IMPORT_FLAG_NONE = 0,
    LV_TYPE_SNAPSHOT_IMPORT_VERIFY_ONLY = 1u << 0, /* validate + plan, no mutation */
    LV_TYPE_SNAPSHOT_IMPORT_RESERVED_MASK = ~1u
};

typedef struct lv_type_snapshot_import {
    uint32_t struct_size;
    uint32_t flags; /* LV_TYPE_SNAPSHOT_IMPORT_* */
    uint64_t expected_generation;
    uint64_t expected_snapshot_hash;
    uint64_t reserved;
    uint64_t reserved2;
} lv_type_snapshot_import;

/* Import result. Import never appends checker records: every checker in the
 * snapshot must already be registered (base checkers by kernel materials, user
 * checkers by their plugin path) with identical metadata; verified_checkers
 * counts those matches. appended_types+matched_types must equal the snapshot
 * type_count. status_updates counts existing records transitioned
 * REGISTERED -> SUPERSEDED because the snapshot is newer. new_current_types
 * counts type_ids whose current version changes or is first established
 * (including newly introduced type_ids); unchanged_current_types counts
 * type_ids whose current version was already the snapshot current. Under
 * VERIFY_ONLY all counts describe the plan and registry_generation is the
 * current (unchanged) generation; otherwise it is the post-import generation.
 * flags is 0. */
typedef struct lv_type_snapshot_import_result {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t verified_checkers;
    uint32_t appended_types;
    uint32_t matched_types;
    uint32_t status_updates;
    uint32_t new_current_types;
    uint32_t unchanged_current_types;
    uint64_t registry_generation;
    uint64_t snapshot_generation;
    uint64_t snapshot_hash;
    uint64_t reserved;
} lv_type_snapshot_import_result;

/* ----------------------------------------------- explicit version pin (M2) */

/* TypePin: fixed reference to one immutable type version and its content
 * hash. Pins are separate structure records (structure repo, M4/M6b); they
 * are never stored in a type snapshot and never resolved to "latest". A pin
 * that does not match the registry exactly is rejected, never repaired. */
#define LVMPS_TYPE_PIN_FORMAT_V1 1u

typedef struct lv_type_pin {
    uint32_t struct_size;
    uint32_t format; /* LVMPS_TYPE_PIN_FORMAT_V1 */
    uint64_t type_id;
    uint64_t type_version;
    uint64_t content_hash;
    uint64_t reserved; /* must be 0 */
} lv_type_pin;

/* --------------------------------------------- compiled check view (M2) */

/* A compiled check view is the immutable, versioned resolution of a type
 * version for the gate's fast CHECK hook: type identity + content hash,
 * bound checker (id/version/content hash/path class/budget), checker
 * dependency closure, model identity, root identity, the CIC evidence triple
 * bound at validation and the representation version. The gate hook never
 * interprets the model: it resolves a VALID view for (target tag,
 * versions.type_version) and invokes the bound checker with the view's
 * binding and budget.
 *
 * Views are derived data (a rebuildable cache): the type record and checker
 * registry are authoritative. A view is rebuilt from authoritative inputs and
 * never certifies itself. Invalidating or replacing a view never mutates the
 * type record or any existing version, and registering a new type version
 * never invalidates the view of an older version (old instances stay pinned;
 * MPS-42). Explicit invalidation, CIC evidence change or binding loss make the
 * gate hook reject with LV_E_CONSTRAINT_CHANGED (see kernel/type.h).
 *
 * view_epoch is the type system's compiled-view-set epoch: it increments when
 * a new view is compiled or when a view is invalidated/marked invalid. It is
 * NOT the gate Cell's lv_gate_versions.view_epoch (that is the task binding
 * epoch assigned by the constraint binding, M1 semantics); the two epochs are
 * different domains and are never compared numerically. The gate's
 * versions.view_epoch is passed unchanged into the checker query and gate
 * version changes are enforced by the gate commit and the constraint hook. */
#define LVMPS_CHECK_VIEW_FORMAT_V1 1u
#define LVMPS_CHECK_VIEW_REPR_V1 1u

typedef enum lv_check_view_state {
    LV_CHECK_VIEW_VALID = 1,   /* usable by the gate hook */
    LV_CHECK_VIEW_STALE = 2,   /* invalidated or superseded; recompile needed */
    LV_CHECK_VIEW_INVALID = 3  /* binding/model/checker/CIC no longer usable */
} lv_check_view_state;

/* Selector for get/invalidate/revalidate. All-zero selectors mean "every
 * view". view_id selects exactly one view; else type_id (type_version 0 means
 * every version of that type) selects views by type. target_state != 0 limits
 * invalidation to views currently in that state. flags must be 0. */
typedef struct lv_check_view_filter {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t view_id;
    uint64_t type_id;
    uint64_t type_version;
    uint32_t target_state;
    uint32_t reserved;
} lv_check_view_filter;

/* Compile request. struct_size must equal sizeof(lv_check_view_spec);
 * flags=0; type_id/type_version select a registered type version;
 * view_format/representation must be the current V1 constants (other formats
 * are rejected as VERSION_MISMATCH, never reinterpreted). */
typedef struct lv_check_view_spec {
    uint32_t struct_size;
    uint32_t flags;
    uint64_t type_id;
    uint64_t type_version;
    uint32_t view_format;    /* LVMPS_CHECK_VIEW_FORMAT_V1 */
    uint32_t representation; /* LVMPS_CHECK_VIEW_REPR_V1 */
    uint32_t reserved;
    uint32_t reserved2;
} lv_check_view_spec;

/* View descriptor. Strings are owned by the type system and valid while it is
 * loaded. state != VALID carries stale_reason (an lv_reason; 0 behaves as
 * VERSION_MISMATCH). content_hash is the deterministic canonical view content
 * hash (format, representation, type/checker/model/closure/root identities and
 * CIC evidence triple; excludes view_id/view_version/view_epoch/state/state
 * counters). closure_hash is FNV-1a 64 over the sorted dependency closure
 * (bound checker plus transitive dependencies, ascending by checker_id then
 * checker_version, each contributing id, id_hash, version, content_hash). */
typedef struct lv_check_view_info {
    uint32_t struct_size;
    uint32_t view_format;    /* LVMPS_CHECK_VIEW_FORMAT_V1 */
    uint32_t representation; /* LVMPS_CHECK_VIEW_REPR_V1 */
    uint32_t state;          /* lv_check_view_state */
    uint64_t view_id;
    uint64_t view_version;
    uint64_t view_epoch;
    uint64_t type_id;
    uint64_t type_version;
    uint64_t type_content_hash;
    const char *checker_id;
    uint64_t checker_id_hash;
    uint32_t checker_version;
    uint32_t path_class; /* lv_checker_path_class */
    uint64_t checker_content_hash;
    lv_checker_budget budget;
    uint64_t model_content_hash;
    uint32_t model_format;
    uint32_t model_encoding_version;
    uint64_t closure_hash;
    uint32_t closure_count;
    uint32_t root_depth;
    uint64_t root_type_id;
    uint64_t root_type_version;
    const char *root_checker_id;
    uint32_t root_checker_version;
    uint32_t cic_evidence_kind;    /* lv_evidence_kind (CIC) */
    uint32_t cic_evidence_version; /* evidence.version bound at validation */
    uint32_t stale_reason;         /* lv_reason when state != VALID, else NONE */
    uint64_t cic_evidence_digest;
    uint64_t content_hash;
    uint64_t created_generation;
    uint64_t validated_generation;
} lv_check_view_info;

/* Operation result for invalidate/revalidate. invalidate: matched = views
 * matching the filter, invalidated = VALID views moved to STALE (or views in
 * target_state moved to STALE), other counts 0. revalidate: matched = latest
 * view per selected (type_id,type_version); still_valid = revalidation
 * confirmed the binding/evidence unchanged; recompiled = a new view was
 * compiled (old one becomes STALE); failed = revalidation failed and the view
 * is INVALID (also counted in invalidated), last_error/last_reason describe
 * the last failure. revalidate returns LV_OK when it processed the filter,
 * even if individual views failed; see kernel/type.h for the error mapping. */
typedef struct lv_check_view_result {
    uint32_t struct_size;
    uint32_t flags; /* 0 */
    uint32_t matched;
    uint32_t still_valid;
    uint32_t recompiled;
    uint32_t invalidated;
    uint32_t failed;
    uint32_t reserved;
    uint64_t view_epoch;
    lv_err last_error;
    uint32_t last_reason;
    uint32_t reserved2;
} lv_check_view_result;

/* Compiled check view counters (monotonic; for evidence and tests). */
typedef struct lv_check_view_stats {
    uint32_t struct_size;
    uint32_t view_count;
    uint32_t valid_views;
    uint32_t stale_views;
    uint32_t invalid_views;
    uint32_t reserved;
    uint64_t view_epoch;
    uint64_t compiles;         /* new views compiled */
    uint64_t compile_hits;     /* compile request satisfied by an existing valid view */
    uint64_t invalidations;    /* views invalidated explicitly or marked invalid */
    uint64_t revalidations;    /* revalidate operations processed */
    uint64_t revalidate_ok;    /* revalidations confirmed unchanged */
    uint64_t recompiled;       /* revalidations that compiled a new view */
    uint64_t revalidate_failed;/* revalidations that made a view INVALID */
    uint64_t state_rejects;    /* gate hook rejections caused by non-VALID views */
} lv_check_view_stats;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_TYPE_H */

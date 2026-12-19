/* lv-MPS v1.11 public contract: protocol, module-group and meta-protocol data.
 *
 * Layer: shared public declaration data (user plugin ABI and kernel services).
 * Maturity: M3 new contract (M3.1, pending lead freeze). ASCII-only, C17.
 *
 * This header defines the type-level declaration records that user protocol
 * implementations, user meta-protocols, the protocol system, the assembly
 * service, slots/handover and independent observers share. It contains no
 * execution policy and no kernel pointers. It mirrors D13 v1.11 5.1-5.3 and
 * P-013 D8; it does not redefine type.h M1/M2 semantics.
 *
 * Normative records:
 *   - protocol definition (d): immutable typed declaration; identity is
 *     (protocol_id, protocol_version) plus the canonical content_hash. A new
 *     content forms a new content address; old definitions are retained.
 *   - protocol instance (p): bound to a realm and definition; a runtime Cell
 *     role, never the definition itself (kernel/protocol.h).
 *   - protocol system: organizes effective instances in a realm (kernel/protocol.h).
 *   - module group (G): membership predicate over declarations, types and
 *     required evidence; membership never implies ownership or lifecycle
 *     (kernel/protocol.h; MPS-22).
 *   - meta-protocol (m): a plugin acting on protocol objects within a granted
 *     governance scope; it gains no business authority and no privilege from
 *     being "meta" (plugin/meta.h; kernel/protocol.h).
 *
 * Hashing (never a security primitive; structural/provenance checks apply):
 *   str = u32 little-endian length || bytes. All integers little-endian.
 *   FNV-1a 64 is lvmps_fnv1a64() from common.h.
 *
 *   interface_hash = FNV1a64( concat over required methods sorted ascending by
 *       signature bytes, ties by name bytes, of [u32 signature_len ||
 *       signature bytes] ). Only required method signatures (each signature
 *       string is the full canonical method signature including its name)
 *       enter the interface hash; flags, effects, capabilities and semantic
 *       text do not. D13 5.1.
 *
 *   content_hash = FNV1a64( canonical_definition ), where
 *     canonical_definition =
 *       "LVMPS-PD" (8 bytes)
 *       || u32 definition_format || u32 encoding_version
 *       || u32 LVMPS_PROTOCOL_CONTRACT_VERSION
 *       || str protocol_id || u64 protocol_version || u32 major || u32 minor
 *       || u32 handover_class || u32 0
 *       || u32 method_count || for each method sorted by (name, signature):
 *            str name || str signature || u32 flags || u32 effect_kind
 *       || u32 capability_count || for each capability sorted by name:
 *            str name || u64 name_hash || u32 flags
 *       || seven semantic strings in this order:
 *            applicable_scope, io, pre_post, timing, effects, ownership,
 *            observation
 *       || u64 interface_hash
 *
 *   group content_hash = FNV1a64( canonical_group ), where
 *     canonical_group =
 *       "LVMPS-MG" (8 bytes) || u32 group format
 *       || u32 LVMPS_PROTOCOL_CONTRACT_VERSION
 *       || str group_id || u64 group_version || u32 match_mode || u32 flags
 *       || u32 protocol_count || for each requirement sorted by
 *            (protocol_id, content_hash, protocol_version):
 *              str protocol_id || u64 protocol_version || u64 content_hash
 *              || u32 flags || u32 required_capability_count
 *              || required capability names sorted ascending (each str)
 *       || u32 required_type_count || type pins sorted by (type_id,
 *            type_version): [u64 type_id, u64 type_version, u64 content_hash,
 *            u64 0]
 *       || u32 conflict_count || protocol ids sorted ascending (each str)
 *
 * These canonical byte forms are pinned by the contract so an independent
 * verifier can recompute both hashes with lvmps_fnv1a64(). The protocol
 * system validates that a caller-supplied or recorded hash matches the
 * canonical recomputation; a mismatch is a mismatch, never repaired.
 *
 * Worked example (non-normative test vector; recompute with the rules above):
 *   protocol_id="demo.echo", protocol_version=1, major=1, minor=0,
 *   handover_class=STATELESS(1), methods=[{name="echo",
 *   signature="echo(bytes)->bytes", flags=0, effect_kind=0}],
 *   capabilities=[{name="notify", name_hash=FNV1a64("notify"),
 *   flags=0}], semantics: applicable_scope="demo realm",
 *   io="bytes in; bytes out",
 *   pre_post="caller authorized; success means returned",
 *   timing="idempotent by op id", effects="none",
 *   ownership="borrow during call",
 *   observation="content equality; re-resolve on failure".
 *   name_hash("notify")       = 0xa8c0303dbbba6c3c
 *   interface_hash            = 0xf8981fd328e72666
 *   content_hash              = 0xcb94d434eaa05c25
 * Any mismatch between a recorded hash and the canonical recomputation is a
 * mismatch and must be rejected, never repaired.
 */
#ifndef LVMPS_PROTOCOL_H
#define LVMPS_PROTOCOL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/type.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_PROTOCOL_CONTRACT_VERSION 1u
#define LVMPS_PROTOCOL_DEFINITION_FORMAT_V1 1u
#define LVMPS_PROTOCOL_DEFINITION_ENCODING_V1 1u
#define LVMPS_PROTOCOL_GROUP_FORMAT_V1 1u
#define LVMPS_PROTOCOL_CONTENT_MAGIC "LVMPS-PD"
#define LVMPS_PROTOCOL_GROUP_MAGIC "LVMPS-MG"

#define LVMPS_PROTOCOL_ID_MAX 96u
#define LVMPS_PROTOCOL_METHOD_NAME_MAX 64u
#define LVMPS_PROTOCOL_SIGNATURE_MAX 192u
#define LVMPS_PROTOCOL_CAPABILITY_NAME_MAX 64u
#define LVMPS_PROTOCOL_TEXT_MAX 512u
#define LVMPS_PROTOCOL_METHOD_MAX 32u
#define LVMPS_PROTOCOL_CAPABILITY_MAX 32u
#define LVMPS_MODULE_GROUP_ID_MAX 96u
#define LVMPS_MODULE_GROUP_PROTOCOL_MAX 16u
#define LVMPS_MODULE_GROUP_CAPABILITY_MAX 32u
#define LVMPS_MODULE_GROUP_TYPE_MAX 16u
#define LVMPS_MODULE_GROUP_CONFLICT_MAX 16u

/* Observational role bits. Roles are additive, never exclusive and never a
 * permission: a Cell may be a protocol system and a business provider at the
 * same time. CellCore treats roles as opaque bits and grants nothing from
 * them; every governed effect still passes the gate (D13 5.1.5/17.4). */
enum {
    LVMPS_ROLE_NONE = 0,
    LVMPS_ROLE_BUSINESS = 1u << 0,
    LVMPS_ROLE_TASK = 1u << 1,
    LVMPS_ROLE_PROTOCOL_INSTANCE = 1u << 2,
    LVMPS_ROLE_PROTOCOL_SYSTEM = 1u << 3,
    LVMPS_ROLE_META_PROTOCOL = 1u << 4,
    LVMPS_ROLE_KERNEL_PLUGIN = 1u << 5,
    LVMPS_ROLE_AUTH_PLUGIN = 1u << 6,
    LVMPS_ROLE_CHECKER = 1u << 7,
    LVMPS_ROLE_DISPOSAL_PLUGIN = 1u << 8,
    LVMPS_ROLE_BROKER = 1u << 9,
    LVMPS_ROLE_MASK = 0x3FFu
};

/* Protocol handover class (D13 10.2). UNKNOWN is never guessed: an unknown
 * class is not compatible with any ordinary handover. STATELESS needs no
 * state transfer; SERIALIZABLE drains then exports/restores; REINIT_ONLY
 * declares state loss and requires verified rebuild conditions. */
typedef enum lv_protocol_handover_class {
    LV_PROTOCOL_HANDOVER_UNKNOWN = 0,
    LV_PROTOCOL_HANDOVER_STATELESS = 1,
    LV_PROTOCOL_HANDOVER_SERIALIZABLE = 2,
    LV_PROTOCOL_HANDOVER_REINIT_ONLY = 3
} lv_protocol_handover_class;

/* Protocol method effect class; numeric values mirror gate lv_effect_kind. */
typedef enum lv_protocol_effect_kind {
    LV_PROTOCOL_EFFECT_NONE = 0,
    LV_PROTOCOL_EFFECT_STATE = 1,
    LV_PROTOCOL_EFFECT_EXTERNAL = 2
} lv_protocol_effect_kind;

/* Method flags. These describe declared properties; they do not enforce
 * behaviour and never replace runtime authorization/constraints. */
enum {
    LV_PROTOCOL_METHOD_NONE = 0,
    LV_PROTOCOL_METHOD_MUTATING = 1u << 0,
    LV_PROTOCOL_METHOD_IDEMPOTENT = 1u << 1,
    LV_PROTOCOL_METHOD_REQUIRES_BINDING = 1u << 2,
    LV_PROTOCOL_METHOD_RESERVED_MASK = ~7u
};

/* One required method of the protocol interface. name is the dispatch name;
 * signature is the full canonical signature string (including method name)
 * that enters interface_hash. Both are non-empty, bounded, ASCII and unique
 * per definition (name unique; signature bytes participate in ordering). */
typedef struct lv_protocol_method {
    const char *name;
    const char *signature;
    uint32_t flags;       /* LV_PROTOCOL_METHOD_* */
    uint32_t effect_kind; /* lv_protocol_effect_kind */
    uint32_t reserved;
    uint32_t reserved2;
} lv_protocol_method;

/* Optional capability declared by a protocol version. name_hash must equal
 * lvmps_fnv1a64(name); names are unique per definition. Capabilities are
 * optional behavior of the protocol: a consumer/group may require one, and a
 * candidate must declare it, but a protocol version may be used without it. */
typedef struct lv_protocol_capability {
    const char *name;
    uint64_t name_hash;
    uint32_t flags; /* must be 0 */
    uint32_t reserved;
} lv_protocol_capability;

/* The semantic clauses every protocol version must communicate (D13 5.1.2).
 * All seven are required non-empty bounded strings. They are copied into
 * registry-owned storage on registration and are part of content_hash; a
 * byte difference makes mechanical compatibility UNDECIDABLE (never silently
 * equivalent). Text is declarative data, never executable config. */
typedef struct lv_protocol_semantics {
    const char *applicable_scope; /* identity and applicable domain/scope */
    const char *io;               /* inputs/outputs, valid ranges, failure branches, output ownership */
    const char *pre_post;         /* who may call; what success means */
    const char *timing;           /* ordering, idempotency keys, validity */
    const char *effects;          /* possible mutations, context, disposal and visibility */
    const char *ownership;        /* borrow/hold/transfer/return moments */
    const char *observation;      /* equivalence, re-resolution, invalidation */
} lv_protocol_semantics;

/* Protocol definition registration request. All strings/arrays are borrowed
 * for the call and copied by the protocol system. definitions are immutable:
 * same (protocol_id, protocol_version) with same canonical content is
 * idempotent; different content is a conflict (VERSION_MISMATCH) and requires
 * a new protocol_version. major/minor are human-readable aliases only and
 * never decide compatibility; content_hash/interface_hash are authoritative. */
typedef struct lv_protocol_definition {
    uint32_t struct_size;
    uint32_t flags;            /* must be 0 */
    uint32_t definition_format;/* LVMPS_PROTOCOL_DEFINITION_FORMAT_V1 */
    uint32_t encoding_version; /* LVMPS_PROTOCOL_DEFINITION_ENCODING_V1 */
    const char *protocol_id;   /* non-empty, bounded, unique per version */
    uint64_t protocol_version; /* non-zero opaque version identity */
    uint32_t major;
    uint32_t minor;
    uint32_t handover_class;   /* lv_protocol_handover_class */
    uint32_t method_count;     /* 1..LVMPS_PROTOCOL_METHOD_MAX */
    const lv_protocol_method *methods;
    uint32_t capability_count; /* 0..LVMPS_PROTOCOL_CAPABILITY_MAX */
    const lv_protocol_capability *capabilities;
    lv_protocol_semantics semantics;
    uint32_t reserved;
    uint32_t reserved2;
} lv_protocol_definition;

/* Registered protocol definition record. Pointers/arrays are owned by the
 * protocol system and remain valid while it is loaded. content_hash and
 * interface_hash are computed by the protocol system per the canonical rules
 * above (caller-supplied values do not exist in the request). */
typedef struct lv_protocol_record {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t definition_format;
    uint32_t encoding_version;
    uint64_t protocol_version;
    uint32_t major;
    uint32_t minor;
    uint64_t content_hash;
    uint64_t interface_hash;
    uint32_t handover_class;
    uint32_t method_count;
    uint32_t capability_count;
    uint32_t reserved;
    const char *protocol_id;
    const lv_protocol_method *methods;
    const lv_protocol_capability *capabilities;
    lv_protocol_semantics semantics;
} lv_protocol_record;

/* Compact reference to a protocol definition by content identity. */
typedef struct lv_protocol_ref {
    const char *protocol_id;
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t interface_hash;
} lv_protocol_ref;

/* Protocol implementation claim (implements(x, d)): implemented by a loaded
 * plugin or instance Cell. A declaration is an untrusted claim checked by the
 * protocol system and membership predicates; it never creates a definition,
 * never selects a provider and never grants authority. interface_hash may be
 * zero in a declaration (the system derives it from the registered
 * definition); a non-zero value must match. capabilities lists optional
 * capabilities the implementation declares. */
typedef struct lv_protocol_impl_ref {
    const char *protocol_id;
    uint64_t protocol_version;
    uint64_t content_hash;   /* non-zero: exact definition content address */
    uint64_t interface_hash; /* 0 or exact registered interface_hash */
    uint32_t capability_count;
    uint32_t flags;          /* must be 0 */
    const char *const *capabilities; /* declared optional capability names */
} lv_protocol_impl_ref;

/* Compatibility purpose flags (kernel/protocol.h compare_definitions). */
enum {
    LV_PROTOCOL_COMPARE_NONE = 0,
    /* Can a provider definition satisfy a consumer's requirement? Extra
     * provider methods/capabilities are allowed; missing/changed required
     * methods, missing capabilities, weakened handover or differing semantic
     * clauses are not a pass. */
    LV_PROTOCOL_COMPARE_REQUIREMENT = 1u << 0,
    /* Can a provider definition replace the consumer definition in an
     * ordinary handover without reclassification? The required interface
     * must be identical (no extra or missing required methods), capabilities
     * must be a superset, semantics must be equal and handover class must not
     * be weakened. */
    LV_PROTOCOL_COMPARE_HANDOVER = 1u << 1,
    LV_PROTOCOL_COMPARE_MASK = 3u
};

typedef enum lv_protocol_compat_kind {
    LV_PROTOCOL_COMPAT_UNKNOWN = 0,
    LV_PROTOCOL_COMPAT_SAME = 1,                /* identical content */
    LV_PROTOCOL_COMPAT_CAPABILITY_ADDED = 2,    /* same interface/semantics; capabilities added */
    LV_PROTOCOL_COMPAT_PROVIDER_SUPERSET = 3,   /* provider adds required methods (requirement only) */
    LV_PROTOCOL_COMPAT_INCOMPATIBLE_SURFACE = 4,/* required method missing/changed/extra */
    LV_PROTOCOL_COMPAT_INCOMPATIBLE_CAPABILITY = 5, /* required capability missing */
    LV_PROTOCOL_COMPAT_INCOMPATIBLE_HANDOVER = 6,   /* handover class weakened */
    LV_PROTOCOL_COMPAT_SEMANTICS_CHANGED = 7,   /* semantic clauses differ */
    LV_PROTOCOL_COMPAT_UNDECIDABLE = 8          /* unknown class or insufficient evidence */
} lv_protocol_compat_kind;

/* Comparison result. verdict is authoritative: LEGAL = compatible for the
 * requested purpose; PROBLEM = a definite incompatibility; UNDECIDABLE =
 * cannot be mechanically established (semantic text change, unknown handover
 * class, missing definition). Only LEGAL permits selection/handover.
 * reclassify_required is set when a new consumer requirement must be
 * reclassified before ordinary handover (e.g. extra required methods). */
typedef struct lv_protocol_compat {
    uint32_t struct_size;
    uint32_t flags; /* LV_PROTOCOL_COMPARE_* purpose */
    lv_tri verdict;
    uint32_t kind;  /* lv_protocol_compat_kind */
    uint32_t reclassify_required;
    uint32_t reserved;
    uint64_t consumer_content_hash;
    uint64_t consumer_interface_hash;
    uint64_t provider_content_hash;
    uint64_t provider_interface_hash;
    uint64_t consumer_handover_class;
    uint64_t provider_handover_class;
    lv_diag diag;
} lv_protocol_compat;

/* --------------------------------------------------------- module groups */

/* One required protocol in a module-group membership predicate. The
 * requirement names an exact definition content hash (and optionally an
 * exact protocol_version; 0 means any version carrying that content) and the
 * optional capabilities the candidate implementation must declare. */
typedef struct lv_group_protocol_req {
    const char *protocol_id;
    uint64_t protocol_version; /* 0 = any version with content_hash */
    uint64_t content_hash;     /* non-zero exact definition content address */
    uint32_t required_capability_count; /* <= LVMPS_MODULE_GROUP_CAPABILITY_MAX */
    uint32_t flags;            /* must be 0 */
    const char *const *required_capabilities;
} lv_group_protocol_req;

/* Module group definition. group_id + group_version identify the definition;
 * content_hash is computed by the protocol system. match_mode decides whether
 * ALL or ANY protocol requirements must be met. A candidate must additionally
 * carry every required type pin (exact) and must not declare any forbidden
 * protocol (conflict_protocol_ids). Membership is not ownership: the group
 * never holds member lifecycle; removing a group or a member never destroys an
 * instance (MPS-22). Group definitions are immutable once registered. */
enum {
    LV_GROUP_MATCH_ALL = 1,
    LV_GROUP_MATCH_ANY = 2
};

typedef struct lv_module_group {
    uint32_t struct_size;
    uint32_t flags;          /* must be 0 */
    const char *group_id;    /* non-empty, bounded */
    uint64_t group_version;  /* non-zero opaque version */
    uint32_t match_mode;     /* LV_GROUP_MATCH_ALL | LV_GROUP_MATCH_ANY */
    uint32_t protocol_count; /* 1..LVMPS_MODULE_GROUP_PROTOCOL_MAX */
    const lv_group_protocol_req *protocols;
    uint32_t required_type_count; /* 0..LVMPS_MODULE_GROUP_TYPE_MAX */
    const lv_type_pin *required_types;
    uint32_t conflict_count; /* 0..LVMPS_MODULE_GROUP_CONFLICT_MAX */
    const char *const *conflict_protocol_ids;
    uint32_t reserved;
    uint32_t reserved2;
} lv_module_group;

typedef struct lv_module_group_record {
    uint32_t struct_size;
    uint32_t flags;
    const char *group_id;
    uint64_t group_version;
    uint64_t content_hash;
    uint32_t match_mode;
    uint32_t protocol_count;
    const lv_group_protocol_req *protocols;
    uint32_t required_type_count;
    const lv_type_pin *required_types;
    uint32_t conflict_count;
    const char *const *conflict_protocol_ids;
} lv_module_group_record;

/* Membership state. A certain violation wins over unknown; insufficient
 * material is UNDECIDABLE and is never listed as a proven candidate. CONFLICT
 * means the declaration contradicts itself (e.g. implements and forbids the
 * same protocol or claims a capability the definition does not define). */
typedef enum lv_member_state {
    LV_MEMBER_NOT_MEMBER = 0,
    LV_MEMBER_MEMBER = 1,
    LV_MEMBER_UNDECIDABLE = 2,
    LV_MEMBER_CONFLICT = 3
} lv_member_state;

typedef struct lv_group_member_eval {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state;  /* lv_member_state */
    uint32_t reason; /* lv_reason */
    const char *group_id;
    uint64_t group_version;
    uint64_t group_content_hash;
    lv_cell_id candidate;
    const char *plugin_id;
    uint64_t plugin_id_hash;
    lv_diag diag;
} lv_group_member_eval;

/* ----------------------------------------------------------- meta protocol */

/* The seven responsibilities (blocks A-G) of the meta-protocol / loading
 * kernel material (D13 5.3). They are responsibilities mapped onto operations,
 * not seven resident processes. kernel/protocol.h documents the mapping. */
typedef enum lv_meta_block {
    LV_META_BLOCK_A_ENTRY_SELFCHECK = 1,
    LV_META_BLOCK_B_GROUP_LOAD = 2,
    LV_META_BLOCK_C_PLUGIN_LOAD = 3,
    LV_META_BLOCK_D_UNLOAD = 4,
    LV_META_BLOCK_E_ACTIVATE = 5,
    LV_META_BLOCK_F_BOOTSTRAP = 6,
    LV_META_BLOCK_G_DOMAIN_TABLE = 7
} lv_meta_block;

/* Governed meta operations on protocol objects. A meta-protocol plugin acts on
 * protocol definitions, instances, protocol systems, module groups and
 * implementations; it never gains business resource rights from the metadata
 * role. The concrete method payloads are those of the meta protocol
 * definition; every invocation still passes the gate. */
typedef enum lv_meta_op_kind {
    LV_META_OP_VERIFY = 1,
    LV_META_OP_INSTANTIATE = 2,
    LV_META_OP_COMPOSE = 3,
    LV_META_OP_REPLACE = 4,
    LV_META_OP_RETIRE = 5,
    LV_META_OP_DOMAIN_TABLE = 6
} lv_meta_op_kind;

enum {
    LV_META_TARGET_DEFINITION = 1,
    LV_META_TARGET_INSTANCE = 2,
    LV_META_TARGET_PROTOCOL_SYSTEM = 3,
    LV_META_TARGET_MODULE_GROUP = 4,
    LV_META_TARGET_IMPLEMENTATION = 5
};

/* Identity of a protocol object a meta operation acts upon. All fields are
 * borrowed for the call; unknown/foreign objects are rejected. */
typedef struct lv_meta_target {
    uint32_t struct_size;
    uint32_t kind; /* LV_META_TARGET_* */
    uint64_t reserved;
    uint64_t realm;
    uint64_t instance_id;    /* instance/system target; 0 otherwise */
    uint64_t protocol_version;
    uint64_t content_hash;
    uint64_t group_version;
    const char *protocol_id; /* definition/group/implementation target */
    const char *group_id;
    lv_cell_id candidate;    /* implementation target; zero otherwise */
} lv_meta_target;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PROTOCOL_H */
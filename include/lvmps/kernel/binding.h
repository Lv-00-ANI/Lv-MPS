/* lv-MPS v1.11 public contract: key binding structure records (M4).
 *
 * Layer: kernel (shared structure-record declarations; consumed by
 * kplug.kernel_auth, kplug.constraint/type, kplug.faults/effects (M6a),
 * kplug.store/recovery (M6b) and the mode service). Maturity: M4 (new).
 * M1/M2 headers and semantics are unchanged.
 *
 * A key binding is an authoritative, versioned structure record that selects
 * a provider or fixes a mode/type/checker binding for a scope:
 *
 *   AuthBinding     (domain/component/cell -> kernel_default_explicit | user
 *                    auth plugin provider; issuer/authority/gen)
 *   DisposalBinding (domain/component/cell -> kernel default | disposal plugin)
 *   ModeGrant       (domain/cell/kernel component -> explicit unrestricted mode
 *                    authority, grantor, scope, conditions, expiry, gen)
 *   TypeBinding     (instance/cell -> exact type_id/type_version/content_hash
 *                    and exact checker pins: the M4 persistent form of TypePin
 *                    plus checker bindings; lv_type_pin from type.h is the
 *                    exact type-version pin and is not redefined here)
 *
 * These records are NOT grant/ACL/capability structures. User authorization
 * plugins define and evaluate their own authorization structure; AuthBinding
 * only selects which provider is authoritative for a scope. The kernel default
 * authorization model (kernel/auth.h) uses P/T/B/L records, from which a grant
 * is derived; no grant/ACL layout is imposed on user plugins.
 *
 * Presence, explicit default and failure semantics (D13 v1.11 6.7/8.5/12.5/
 * 19.3; P-013 D4/D7; MPS-33/39/40/46/51/54):
 *   - ABSENT (no record for the key) is "missing". It is NOT "unspecified" and
 *     NOT an implicit kernel default. Missing AuthBinding: fail closed
 *     (AUTH_MISSING); never fall back to kernel default allow. Missing
 *     DisposalBinding: kernel default disposition, recorded as "default
 *     disposition" (never "no fault" and never completion). Missing ModeGrant:
 *     restricted (the default); never auto-upgrade. Missing TypeBinding:
 *     block; never resolve "latest".
 *   - An explicit "use kernel default authorization" is an ACTIVE record with
 *     auth_kind = LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT (kind AUTH_BINDING)
 *     and provider_id_hash = LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH. An explicit
 *     kernel-default disposal binding uses disposal_kind =
 *     LV_BINDING_DISPOSAL_KERNEL_DEFAULT. "Explicit default" and "missing"
 *     are distinct and observable (detail tokens binding.absent vs
 *     binding.default, and different states).
 *   - CORRUPT (bad bytes/hash/format/fields) fails closed for every kind.
 *     DisposalBinding corruption additionally falls back to the kernel default
 *     disposition and records it. Corrupt current generation never silently
 *     selects an older or newer generation.
 *   - EXPIRED (time-bound record whose expiry boundary passed, or whose
 *     monotonic clock basis boot_generation differs from the current clock)
 *     and REVOKED records are inactive: fail closed per kind; no automatic
 *     fallback or upgrade. A record with expires_at_ns == 0 has no expiry and
 *     survives restart (recovery restores the same mode/provider/pin).
 *   - Recovery restores the exact binding (same record_generation/content_hash,
 *     same provider version, same mode, same type version and checker pins).
 *     Newer provider/type/mode versions are never selected automatically; a
 *     switch/upgrade is an explicit new record generation with authority.
 *   - Where a binding is supplied by the kernel/host boot path and the binding
 *     is absent/corrupt, the consumer fails closed; it must not interpret
 *     absence as "use kernel default".
 *
 * Authority (D13 6.7/19.3; P-013 D4):
 *   - KERNEL_COMPONENT scope (kernel components and kernel materials) is
 *     managed only by the kernel path: AuthBinding/DisposalBinding/ModeGrant
 *     with authority KERNEL_PATH; a user authorization plugin cannot manage,
 *     replace or bind kernel components. User binding for KERNEL_COMPONENT
 *     scope is rejected (binding.user_manages_kernel); a user provider that
 *     claims LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH is rejected
 *     (binding.user_replaces_kernel).
 *   - User scopes (DOMAIN/COMPONENT/CELL) are governed by the domain owner,
 *     its configured assembly path, or (within recorded owner authority) its
 *     bound authorization plugin. A domain authorization plugin cannot bind
 *     itself or a provider whose id equals its own authority id
 *     (binding.self_binding); it must carry a non-empty authority_proof basis
 *     from the domain owner.
 *   - MODE grants additionally forbid self-grants: grantor == subject cell or
 *     subject component/provider id, and (for DOMAIN_AUTH_PLUGIN) a subject
 *     relation of SELF/INSTALLED_BY_GRANTOR/BOUND_BY_GRANTOR, are rejected
 *     (mode.self_grant). Checker/type plugin authorities are never valid mode
 *     authorities (mode.plugin_declares). A restricted parent never
 *     auto-produces an unrestricted child; a domain/cell grant is never
 *     inherited from a parent grant (mode.restricted_parent / no inheritance;
 *     see kernel/modes.h for creation rules).
 *   - The service/mode layer verifies authority against authoritative
 *     records (domain owner, assembly, AuthBinding, installation relation,
 *     CellCore parent/mode); this header validates only self-contained record
 *     invariants. Relative authority rules that need external state are
 *     stated in kernel/auth.h and kernel/modes.h.
 *
 * Provider acquisition (M3 integration): v1 auth/disposal/checker ops come
 * from lv_meta_loader_ext_ops.get_hook_ops (kernel/retire.h); the optional
 * M4 user auth ops (lvmps_auth_m4_v1) is resolved for an ACTIVE loaded plugin
 * with lv_meta_loader_ext_ops.resolve_symbol(load_id, LVMPS_AUTH_M4_SYMBOL,
 * &out) (M3.2). Missing symbol -> provider_caps = 0 and M4-special queries
 * fail closed. A bound provider must be held with lv_retire_guard_ops
 * (AUTH_PROVIDER/DISPOSAL_PROVIDER) and released after unbind/drain; the
 * pointer is never cached across unload.
 *
 * Key and versioning:
 *   - Logical key = (kind, lv_binding_key). The key fields are all part of
 *     identity: scope, realm, domain, cell (3 ids), instance,
 *     component_id_hash, component_version.
 *   - record_generation is monotonic per logical key (>= 1). Each key has one
 *     active generation; older generations are retained for audit/history but
 *     never override a newer one. A new binding/switch/revocation is a new
 *     record generation (or a new record with REVOKED); the old record must
 *     not be deleted or rewritten. Content changes at the same generation are
 *     rejected (binding.generation).
 *   - record_version is the schema version for the kind (1 = this header);
 *     format/codec versions are LVMPS_BINDING_FORMAT_V1 /
 *     LVMPS_BINDING_CODEC_VERSION (1). Unknown versions are rejected
 *     (binding.version), never guessed.
 *   - content_hash is FNV-1a 64 over the canonical bytes preceding the
 *     trailing content_hash field (see canonical layout below). FNV-1a is an
 *     integrity/traceability digest, not a security primitive; authority,
 *     structure, type/checker binding and root checks remain authoritative.
 *
 * Canonical layout (little-endian, no padding; "str" = u32 length + bytes,
 * "bytes" = u32 length + bytes, "evidence" = kind u32 + version u32 + digest
 * u64 + length u32 + bytes; all reserved fields must be zero):
 *
 *   u32 format = LVMPS_BINDING_FORMAT_V1
 *   u32 kind
 *   u32 record_version
 *   u32 flags
 *   key: scope u32, reserved u32, realm u64, domain u64, cell.realm u64,
 *        cell.instance u64, cell.generation u64, instance u64,
 *        component_id_hash u64, component_version u32, reserved2 u32
 *   u64 record_generation
 *   u64 issued_at_ns
 *   u64 expires_at_ns
 *   u64 boot_generation
 *   kind payload:
 *     AUTH_BINDING:     auth_kind u32, authority u32, provider_path_class u32,
 *                       provider_api_version u32, provider_version u32,
 *                       provider_caps u32, provider_id_hash u64,
 *                       issuer_id_hash u64, issuer_cell (3 * u64),
 *                       authority_proof evidence, reserved u64, reserved2 u64
 *     DISPOSAL_BINDING: disposal_kind u32, authority u32,
 *                       provider_path_class u32, provider_api_version u32,
 *                       provider_version u32, reserved u32,
 *                       provider_id_hash u64, issuer_id_hash u64,
 *                       issuer_cell (3 * u64), authority_proof evidence,
 *                       reserved2 u64
 *     MODE_GRANT:       mode u32, authority u32, scope_flags u32,
 *                       subject_relation u32, grantor_id_hash u64,
 *                       grantor_cell (3 * u64), authority_binding_hash u64,
 *                       parent_grant_generation u64, reserved u64,
 *                       conditions bytes, conditions_codec u32,
 *                       reserved2 u32, authority_proof evidence, reserved3 u64
 *     TYPE_BINDING:     format u32, pin_flags u32, type_id u64,
 *                       type_version u64, type_content_hash u64,
 *                       type_model_hash u64, checker_pin_count u32,
 *                       reserved u32, then each pin in ascending
 *                       (checker_id bytes, checker_version) order:
 *                       checker_id str, checker_id_hash u64,
 *                       checker_version u32, path_class u32,
 *                       content_hash u64, flags u32, reserved u32;
 *                       then reserved2 u64
 *   u64 content_hash = FNV-1a 64 over all preceding bytes
 *
 *   Service request records (bind_provider / grant_issue / mode grant_issue)
 *   use the same field set with record_generation == 0, content_hash == 0 and
 *   issued_at_ns == 0; the service validates the same field invariants as
 *   below, then assigns record_generation, issued_at_ns and content_hash to
 *   produce the persisted record. lvmps_binding_encode/decode/validate operate
 *   on persisted records (record_generation != 0).
 *
 *   Pointers in a decoded record (authority_proof.data, conditions.ptr and
 *   each checker_pins[i].checker_id) borrow from the input buffer passed to
 *   decode; they are valid while that buffer is alive. Encode copies them.
 *   Types with caps: proof <= LVMPS_BINDING_PROOF_MAX bytes, conditions <=
 *   LVMPS_BINDING_CONDITIONS_MAX bytes, checker pins 1..16, checker_id
 *   non-empty and <= LVMPS_BINDING_CHECKER_ID_MAX bytes.
 *
 * Error/detail mapping (closed lv_err/lv_reason set; detail tokens below):
 *   invalid args / struct_size / flags / NULL required pointers
 *       -> LV_E_INTERNAL / LV_REASON_INTERNAL (binding.args)
 *   buffer too small (encode/decode) / table full
 *       -> LV_E_ARENA_FULL / LV_REASON_CAPACITY (binding.capacity)
 *   bad format/kind/record_version/key/scope/field combination or
 *   content_hash mismatch
 *       -> LV_E_TYPE_MISMATCH / LV_REASON_TYPE_MISMATCH (binding.corrupt /
 *          binding.version / binding.key / binding.scope)
 *   provider/authority rule violation (user plugin for kernel scope,
 *   provider claims kernel auth id, self-binding, forbidden plugin authority)
 *       -> LV_E_OUT_OF_SCOPE / LV_REASON_OUT_OF_SCOPE
 *          (binding.authority / binding.user_manages_kernel /
 *           binding.user_replaces_kernel / binding.self_binding /
 *           binding.kernel_component)
 *   missing record (store/query level) -> LV_E_NOT_READY / LV_REASON_NOT_READY
 *       (binding.absent)
 *   expired record -> LV_E_LEASE_EXPIRED / LV_REASON_LEASE_EXPIRED
 *       (binding.expired)
 *   revoked record -> LV_E_OUT_OF_SCOPE / LV_REASON_OUT_OF_SCOPE
 *       (binding.revoked)
 *   record_generation conflict / expected generation mismatch
 *       -> LV_E_CONSTRAINT_CHANGED / LV_REASON_BINDING_STALE
 *          (binding.generation)
 *   explicit kernel default selected and used -> LV_OK; recorded as
 *       binding.default in reports (never used for a missing record).
 *
 * The persistence envelope (store record header, magic, durability) is owned
 * by kernel/store.h (M6b); its payload is exactly the canonical bytes emitted
 * by lvmps_binding_encode(). Store keys are (kind, key); storage keeps an
 * append-only history per key and returns the current generation; absent
 * (binding.absent) and corrupt (binding.corrupt) must stay distinguishable.
 */
#ifndef LVMPS_KERNEL_BINDING_H
#define LVMPS_KERNEL_BINDING_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/type.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/disposal.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_BINDING_API_VERSION 1u
#define LVMPS_BINDING_FORMAT_V1 1u
#define LVMPS_BINDING_CODEC_VERSION 1u
#define LVMPS_BINDING_RECORD_VERSION_V1 1u
#define LVMPS_BINDING_MAX_BYTES 8192u
#define LVMPS_BINDING_PROOF_MAX 512u
#define LVMPS_BINDING_CONDITIONS_MAX 256u
#define LVMPS_BINDING_CHECKER_ID_MAX 96u
#define LVMPS_TYPE_BINDING_FORMAT_V1 1u
#define LVMPS_TYPE_BINDING_MAX_CHECKER_PINS 16u

/* Kernel default authorization provider identity (kplug.kernel_auth). */
#define LVMPS_KERNEL_AUTH_PROVIDER_ID "kplug.kernel_auth"
#define LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH UINT64_C(0xf04b5d7ad3765230)

typedef enum lv_binding_kind {
    LV_BINDING_KIND_AUTH_BINDING = 1,
    LV_BINDING_KIND_DISPOSAL_BINDING = 2,
    LV_BINDING_KIND_MODE_GRANT = 3,
    LV_BINDING_KIND_TYPE_BINDING = 4
} lv_binding_kind;

/* Scope of a binding key. Identity fields not used by a scope must be zero:
 *   DOMAIN:           realm, domain; no cell/instance/component
 *   COMPONENT:        realm, domain, component_id_hash, component_version
 *   KERNEL_COMPONENT: realm, component_id_hash, component_version
 *                     (domain may be 0 = kernel realm)
 *   CELL:             valid cell with realm == cell.realm; domain optional;
 *                     no instance/component
 *   INSTANCE:         realm, instance; domain optional; no cell/component */
typedef enum lv_binding_scope_kind {
    LV_BINDING_SCOPE_DOMAIN = 1,
    LV_BINDING_SCOPE_COMPONENT = 2,
    LV_BINDING_SCOPE_KERNEL_COMPONENT = 3,
    LV_BINDING_SCOPE_CELL = 4,
    LV_BINDING_SCOPE_INSTANCE = 5
} lv_binding_scope_kind;

/* Authority basis recorded with a binding. CHECKER_PLUGIN and TYPE_PLUGIN are
 * recognized only so that attempts by checker/type plugins to declare binding
 * or mode authority are rejected with a distinct cause; they are never valid
 * authorities for any record in this header. */
typedef enum lv_binding_authority {
    LV_BINDING_AUTHORITY_NONE = 0,
    LV_BINDING_AUTHORITY_KERNEL_PATH = 1,
    LV_BINDING_AUTHORITY_DOMAIN_OWNER = 2,
    LV_BINDING_AUTHORITY_DOMAIN_AUTH_PLUGIN = 3,
    LV_BINDING_AUTHORITY_ASSEMBLY = 4,
    LV_BINDING_AUTHORITY_CHECKER_PLUGIN = 5,
    LV_BINDING_AUTHORITY_TYPE_PLUGIN = 6
} lv_binding_authority;

enum {
    LV_BINDING_FLAG_NONE = 0,
    LV_BINDING_FLAG_REVOKED = 1u << 0,       /* terminal: inactive for new work */
    LV_BINDING_FLAG_KERNEL_MATERIAL = 1u << 1, /* kernel component/material binding */
    LV_BINDING_FLAG_RESERVED_MASK = ~3u
};

/* AuthBinding kind: explicit kernel default and user authorization plugin are
 * distinct; there is no implicit default for an absent record. Values mirror
 * lv_auth_binding_kind in kernel/auth.h (KERNEL_DEFAULT = 1, USER_PLUGIN = 2). */
typedef enum lv_binding_auth_kind {
    LV_BINDING_AUTH_KERNEL_DEFAULT_EXPLICIT = 1,
    LV_BINDING_AUTH_USER_PLUGIN = 2
} lv_binding_auth_kind;

/* DisposalBinding kind. Kernel default is the fixed fallback used when the
 * binding is absent/corrupt/unavailable; it must still be recorded. */
typedef enum lv_binding_disposal_kind {
    LV_BINDING_DISPOSAL_KERNEL_DEFAULT = 1,
    LV_BINDING_DISPOSAL_PLUGIN = 2
} lv_binding_disposal_kind;

/* Mode grant scope flags and subject-relation bits (LV_MODE_SCOPE_FLAG_*,
 * LV_MODE_SUBJECT_REL_*) are declared in plugin/auth.h because they also
 * appear in mode-grant decision facts delivered to user auth plugins. A mode
 * grant never auto-propagates to children; a restricted parent never
 * auto-produces an unrestricted child. See kernel/modes.h for the
 * authoritative creation/check rules. */

typedef struct lv_binding_key {
    uint32_t scope;              /* lv_binding_scope_kind */
    uint32_t reserved;           /* must be 0 */
    uint64_t realm;
    uint64_t domain;
    lv_cell_id cell;             /* CELL scope */
    uint64_t instance;           /* INSTANCE scope */
    uint64_t component_id_hash;  /* COMPONENT/KERNEL_COMPONENT scope */
    uint32_t component_version;  /* COMPONENT/KERNEL_COMPONENT scope */
    uint32_t reserved2;          /* must be 0 */
} lv_binding_key;

typedef struct lv_auth_binding_payload {
    uint32_t auth_kind;            /* lv_binding_auth_kind */
    uint32_t authority;            /* lv_binding_authority */
    uint32_t provider_path_class;  /* lv_auth_path_class */
    uint32_t provider_api_version; /* LVMPS_AUTH_API_VERSION */
    uint32_t provider_version;     /* provider implementation version; non-zero */
    uint32_t provider_caps;        /* LV_AUTH_M4_CAP_* for user plugins; 0 default */
    uint64_t provider_id_hash;     /* kernel default: LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH;
                                    * user plugin: FNV-1a 64 of provider_id */
    uint64_t issuer_id_hash;       /* issuing authority identity; non-zero */
    lv_cell_id issuer_cell;        /* optional domain-owner/assembly cell; zero if none */
    lv_evidence authority_proof;   /* bounded; borrowed (see header) */
    uint64_t reserved;             /* must be 0 */
    uint64_t reserved2;            /* must be 0 */
} lv_auth_binding_payload;

typedef struct lv_disposal_binding_payload {
    uint32_t disposal_kind;        /* lv_binding_disposal_kind */
    uint32_t authority;            /* lv_binding_authority */
    uint32_t provider_path_class;  /* lv_disposal_path_class; 0 for kernel default */
    uint32_t provider_api_version; /* LVMPS_DISPOSAL_API_VERSION; 0 for default */
    uint32_t provider_version;     /* plugin version; 0 for kernel default */
    uint32_t reserved;             /* must be 0 */
    uint64_t provider_id_hash;     /* plugin id hash; 0 for kernel default */
    uint64_t issuer_id_hash;       /* issuing authority identity; non-zero */
    lv_cell_id issuer_cell;        /* optional; zero if none */
    lv_evidence authority_proof;   /* bounded; borrowed (see header) */
    uint64_t reserved2;            /* must be 0 */
} lv_disposal_binding_payload;

typedef struct lv_mode_grant_payload {
    uint32_t mode;              /* must be LV_MODE_UNRESTRICTED */
    uint32_t authority;         /* lv_binding_authority; never plugin/checker/type */
    uint32_t scope_flags;       /* LV_MODE_SCOPE_FLAG_* */
    uint32_t subject_relation;  /* LV_MODE_SUBJECT_REL_* */
    uint64_t grantor_id_hash;   /* grantor identity; non-zero */
    lv_cell_id grantor_cell;    /* optional; zero for owner/assembly config */
    uint64_t authority_binding_hash; /* DOMAIN_AUTH_PLUGIN: AuthBinding content_hash; else 0 */
    uint64_t parent_grant_generation; /* 0 = independent/root; non-zero = derived from parent grant */
    uint64_t reserved;          /* must be 0 */
    lv_bytes_in conditions;     /* borrowed; <= LVMPS_BINDING_CONDITIONS_MAX; may be empty */
    uint32_t conditions_codec;  /* 0 if empty; non-zero codec if non-empty */
    uint32_t reserved2;         /* must be 0 */
    lv_evidence authority_proof; /* domain-owner basis; required non-empty for DOMAIN_AUTH_PLUGIN */
    uint64_t reserved3;         /* must be 0 */
} lv_mode_grant_payload;

/* Exact checker pin: (checker_id, checker_version, content_hash) plus the
 * path class recorded at binding time; matches lv_checker_binding in type.h.
 * checker pins are stored sorted by (checker_id bytes, checker_version). */
typedef struct lv_checker_pin {
    const char *checker_id;     /* borrowed; non-empty; <= LVMPS_BINDING_CHECKER_ID_MAX */
    uint64_t checker_id_hash;   /* FNV-1a 64 of checker_id */
    uint32_t checker_version;   /* non-zero */
    uint32_t path_class;        /* lv_checker_path_class */
    uint64_t content_hash;      /* checker content hash; non-zero */
    uint32_t flags;             /* must be 0 */
    uint32_t reserved;          /* must be 0 */
} lv_checker_pin;

typedef struct lv_type_binding_payload {
    uint32_t format;            /* LVMPS_TYPE_BINDING_FORMAT_V1 */
    uint32_t pin_flags;         /* must be 0 */
    uint64_t type_id;
    uint64_t type_version;
    uint64_t type_content_hash; /* lv_type_pin.content_hash */
    uint64_t type_model_hash;   /* optional; 0 when not recorded */
    uint32_t checker_pin_count; /* 1..LVMPS_TYPE_BINDING_MAX_CHECKER_PINS */
    uint32_t reserved;          /* must be 0 */
    lv_checker_pin checker_pins[LVMPS_TYPE_BINDING_MAX_CHECKER_PINS];
    uint64_t reserved2;         /* must be 0 */
} lv_type_binding_payload;

/* Versioned binding record. struct_size == sizeof(lv_binding_record); all
 * fields of the union other than the active kind are ignored and must not be
 * serialized. A record with content_hash == 0 may be passed to encode/validate
 * (the service computes it); a non-zero value must match the canonical hash or
 * the record is corrupt. record_generation must be non-zero. */
typedef struct lv_binding_record {
    uint32_t struct_size;
    uint32_t kind;              /* lv_binding_kind */
    uint32_t record_version;    /* LVMPS_BINDING_RECORD_VERSION_V1 */
    uint32_t flags;             /* LV_BINDING_FLAG_* */
    lv_binding_key key;
    uint64_t record_generation;
    uint64_t content_hash;
    uint64_t issued_at_ns;
    uint64_t expires_at_ns;
    uint64_t boot_generation;
    union {
        lv_auth_binding_payload auth;
        lv_disposal_binding_payload disposal;
        lv_mode_grant_payload mode;
        lv_type_binding_payload type;
    } u;
} lv_binding_record;

/* Binding state as observed by a query/validation/decoder. ABSENT is produced
 * by a query/store lookup when no record exists for the key; it is never
 * returned by decode/validate of an existing record. */
typedef enum lv_binding_state {
    LV_BINDING_STATE_ABSENT = 1,
    LV_BINDING_STATE_ACTIVE = 2,
    LV_BINDING_STATE_EXPIRED = 3,
    LV_BINDING_STATE_REVOKED = 4,
    LV_BINDING_STATE_CORRUPT = 5
} lv_binding_state;

typedef struct lv_binding_validation {
    uint32_t struct_size;
    uint32_t state;             /* lv_binding_state */
    lv_err status;
    lv_reason reason;
    uint64_t content_hash;      /* recomputed canonical hash */
    uint64_t record_generation;
    uint32_t flags;
    uint32_t reserved;
} lv_binding_validation;

/* Revocation request shared by auth/mode/binding services. Only the issuer
 * (or an authorized authority) may revoke; expected_generation is a
 * compare-and-swap guard (0 = current generation). Revocation is terminal for
 * the affected record generation; revocation does not erase independent
 * grant accounting or the issuer's ledger (D13 6.6/19.2). */
typedef struct lv_binding_revoke_spec {
    uint32_t struct_size;
    uint32_t flags;             /* must be 0 */
    lv_cell_id revoker_cell;    /* optional */
    uint64_t revoker_id_hash;   /* revoker identity; non-zero */
    uint32_t authority;         /* lv_binding_authority */
    uint32_t reason;            /* lv_reason */
    lv_evidence evidence;       /* borrowed */
    lv_mono_time effective_at;  /* zero = now */
    uint64_t reserved;          /* must be 0 */
} lv_binding_revoke_spec;

/* Lifecycle event notification. M3 emits lv_lifecycle_event (kernel/lifecycle.h);
 * the M4 host maps the auth-relevant subset into this normalized event and
 * forwards it to auth/mode notify_lifecycle (M3 lv_lifecycle_event ->
 * lv_binding_lifecycle_event mapping: TASK_CREATED + NEW_GENERATION /
 * REAUTH_REQUIRED -> REAUTH_REQUIRED; STOP_REQUESTED -> STOP_REQUESTED;
 * ADMISSION_CLOSED -> ADMISSION_CLOSED; OWNER_TRANSFERRED -> OWNER_TRANSFERRED
 * with SAME_GENERATION/NEW_GENERATION/NEW_IMAGE; END_TERMINAL -> END_TERMINAL;
 * FAILED -> FAILED; DESTROYED -> DESTROYED; irrelevant events are ignored).
 * Semantics:
 *   STOP_REQUESTED/ADMISSION_CLOSED: new admissions of the cell/subtree are
 *       blocked by CellCore/gate; bindings/grants for the stopped cell are no
 *       longer usable, but issuer-side independent grant accounting is kept;
 *       parent/sibling cannot borrow (PARENT_STOP/CHILD flags are informational).
 *   OWNER_TRANSFERRED + SAME_GENERATION: independent grants remain valid under
 *       their issuer constraints; parent-delegated grants do NOT carry over
 *       (new parent must re-delegate); service/control ownership transfer does
 *       not transfer authorization.
 *   REAUTH_REQUIRED / NEW_GENERATION / NEW_IMAGE: all T/B bindings for the
 *       affected cell/instance become stale; the issuer must reissue; old
 *       authorization is not carried across the generation/image change.
 *   DESTROYED: B/L for the cell are dropped; independent grant ledger entries
 *       are retained (not erased) and no longer usable.
 *   FAILED: fail closed for new work; cleanup/pending responsibility retained.
 */
typedef enum lv_binding_lifecycle_kind {
    LV_BINDING_LIFECYCLE_STOP_REQUESTED = 1,
    LV_BINDING_LIFECYCLE_ADMISSION_CLOSED = 2,
    LV_BINDING_LIFECYCLE_OWNER_TRANSFERRED = 3,
    LV_BINDING_LIFECYCLE_REAUTH_REQUIRED = 4,
    LV_BINDING_LIFECYCLE_END_TERMINAL = 5,
    LV_BINDING_LIFECYCLE_FAILED = 6,
    LV_BINDING_LIFECYCLE_DESTROYED = 7
} lv_binding_lifecycle_kind;

enum {
    LV_BINDING_LIFECYCLE_FLAG_NONE = 0,
    LV_BINDING_LIFECYCLE_FLAG_SAME_GENERATION = 1u << 0,
    LV_BINDING_LIFECYCLE_FLAG_NEW_GENERATION = 1u << 1,
    LV_BINDING_LIFECYCLE_FLAG_NEW_IMAGE = 1u << 2,
    LV_BINDING_LIFECYCLE_FLAG_PARENT_STOP = 1u << 3,
    LV_BINDING_LIFECYCLE_FLAG_CHILD = 1u << 4,
    LV_BINDING_LIFECYCLE_FLAG_TERMINAL = 1u << 5,
    LV_BINDING_LIFECYCLE_FLAG_RESERVED_MASK = ~0x3Fu
};

typedef struct lv_binding_lifecycle_event {
    uint32_t struct_size;
    uint32_t kind;              /* lv_binding_lifecycle_kind */
    uint32_t flags;             /* LV_BINDING_LIFECYCLE_FLAG_* */
    uint32_t reason;            /* lv_reason */
    lv_cell_id cell;
    lv_cell_id parent;
    lv_cell_id old_owner;
    lv_cell_id new_owner;
    lv_cell_id lifecycle_owner;
    uint64_t generation;
    uint64_t new_generation;
    uint64_t image_ref;
    lv_op_id op;
    uint64_t reserved;
} lv_binding_lifecycle_event;

/* Detail tokens (lv_diag.detail; stable strings; status/reason primary). */
#define LVMPS_BINDING_DETAIL_ARGS "binding.args"
#define LVMPS_BINDING_DETAIL_CAPACITY "binding.capacity"
#define LVMPS_BINDING_DETAIL_ABSENT "binding.absent"
#define LVMPS_BINDING_DETAIL_CORRUPT "binding.corrupt"
#define LVMPS_BINDING_DETAIL_VERSION "binding.version"
#define LVMPS_BINDING_DETAIL_EXPIRED "binding.expired"
#define LVMPS_BINDING_DETAIL_REVOKED "binding.revoked"
#define LVMPS_BINDING_DETAIL_DEFAULT "binding.default"
#define LVMPS_BINDING_DETAIL_AUTHORITY "binding.authority"
#define LVMPS_BINDING_DETAIL_KEY "binding.key"
#define LVMPS_BINDING_DETAIL_SCOPE "binding.scope"
#define LVMPS_BINDING_DETAIL_GENERATION "binding.generation"
#define LVMPS_BINDING_DETAIL_KERNEL_COMPONENT "binding.kernel_component"
#define LVMPS_BINDING_DETAIL_USER_MANAGES_KERNEL "binding.user_manages_kernel"
#define LVMPS_BINDING_DETAIL_USER_REPLACES_KERNEL "binding.user_replaces_kernel"
#define LVMPS_BINDING_DETAIL_SELF_BINDING "binding.self_binding"

/* Pure record helpers (implemented by the M4 binding/store layer).
 *
 * lvmps_binding_content_hash: FNV-1a 64 of canonical bytes excluding the
 * trailing content_hash; returns 0 for NULL record or an unknown kind.
 *
 * lvmps_binding_encode: canonicalizes record per the layout above; accepts
 * content_hash == 0 or a matching non-zero value; on any inconsistency returns
 * LV_E_TYPE_MISMATCH/LV_REASON_TYPE_MISMATCH (binding.corrupt) and does not
 * write. out->cap too small -> zero bytes written, out->len = required,
 * LV_E_ARENA_FULL/LV_REASON_CAPACITY (binding.capacity). out may be queried
 * with buf == NULL, cap == 0.
 *
 * lvmps_binding_decode: validates format/version/lengths/order/fields/hash and
 * returns pointers borrowed from in. On failure out is zeroed and no partial
 * record is returned. Truncated/trailing/corrupt/non-canonical input ->
 * LV_E_TYPE_MISMATCH/LV_REASON_TYPE_MISMATCH (binding.corrupt). Unknown format
 * or record version -> LV_E_TYPE_MISMATCH/LV_REASON_VERSION_MISMATCH
 * (binding.version).
 *
 * lvmps_binding_validate: checks self-contained record invariants, recomputes
 * the content hash (mismatch -> binding.corrupt) and fills out->state:
 *   REVOKED if LV_BINDING_FLAG_REVOKED; else
 *   EXPIRED if expires_at_ns != 0 and (now == NULL? LV_E_INTERNAL
 *           binding.args, or now->boot_generation != record.boot_generation or
 *           now->ns >= expires_at_ns); else ACTIVE.
 * Returns LV_OK for a structurally valid record (even if EXPIRED/REVOKED);
 * external-state checks (provider present, exact versions, parent mode,
 * authority records) belong to the service and fail closed there. ABSENT is
 * not a validate result.
 *
 * kind-specific self-contained invariants validated by encode/validate:
 *   AUTH_BINDING:
 *     - key scope in {DOMAIN, COMPONENT, KERNEL_COMPONENT, CELL};
 *     - KERNEL_COMPONENT requires FLAG_KERNEL_MATERIAL, authority
 *       KERNEL_PATH, auth_kind KERNEL_DEFAULT_EXPLICIT, provider id/hash/API/
 *       path class matching the kernel default provider; user binding for
 *       this scope -> binding.user_manages_kernel;
 *     - KERNEL_PATH is allowed only when FLAG_KERNEL_MATERIAL is set and is
 *       required for KERNEL_COMPONENT; non-kernel scopes without
 *       FLAG_KERNEL_MATERIAL use DOMAIN_OWNER, ASSEMBLY or DOMAIN_AUTH_PLUGIN
 *       (a kernel-path grant for a user scope -> binding.authority /
 *       mode.user_authority_required);
 *     - KERNEL_DEFAULT_EXPLICIT requires provider_id_hash ==
 *       LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH, provider_version != 0,
 *       provider_api_version == LVMPS_AUTH_API_VERSION, provider_path_class
 *       == LV_AUTH_FAST, provider_caps == 0, authority in {KERNEL_PATH (with
 *       FLAG_KERNEL_MATERIAL), DOMAIN_OWNER, ASSEMBLY, DOMAIN_AUTH_PLUGIN};
 *     - USER_PLUGIN requires non-kernel scope, provider_id_hash != 0 and !=
 *       LVMPS_KERNEL_AUTH_PROVIDER_ID_HASH (else binding.user_replaces_kernel),
 *       provider_version != 0, provider_api_version == LVMPS_AUTH_API_VERSION,
 *       provider_path_class in {LV_AUTH_FAST, LV_AUTH_SLOW}, provider_caps
 *       only known LV_AUTH_M4_CAP_* bits, authority in {DOMAIN_OWNER,
 *       ASSEMBLY, DOMAIN_AUTH_PLUGIN}; DOMAIN_AUTH_PLUGIN requires
 *       authority_proof.len > 0 and provider_id_hash != issuer_id_hash
 *       (binding.self_binding);
 *     - issuer_id_hash != 0; issuer_cell zero or valid.
 *   DISPOSAL_BINDING:
 *     - key scope like AuthBinding; KERNEL_COMPONENT requires KERNEL_MATERIAL,
 *       authority KERNEL_PATH, disposal_kind KERNEL_DEFAULT, provider fields 0;
 *       KERNEL_PATH is allowed only with FLAG_KERNEL_MATERIAL;
 *     - KERNEL_DEFAULT: provider_id_hash/provider_version/provider_api_version/
 *       provider_path_class all 0, provider_id_hash 0, authority in
 *       {KERNEL_PATH (with FLAG_KERNEL_MATERIAL), DOMAIN_OWNER, ASSEMBLY,
 *       DOMAIN_AUTH_PLUGIN};
 *     - PLUGIN: non-kernel scope, provider_id_hash != 0, provider_version != 0,
 *       provider_api_version == LVMPS_DISPOSAL_API_VERSION, provider_path_class
 *       in {LV_DISPOSAL_FAST, LV_DISPOSAL_SLOW}, authority in {DOMAIN_OWNER,
 *       ASSEMBLY, DOMAIN_AUTH_PLUGIN}; DOMAIN_AUTH_PLUGIN requires
 *       authority_proof.len > 0 and provider_id_hash != issuer_id_hash;
 *     - issuer_id_hash != 0; issuer_cell zero or valid.
 *   MODE_GRANT:
 *     - key scope in {DOMAIN, CELL, KERNEL_COMPONENT}; mode ==
 *       LV_MODE_UNRESTRICTED; scope_flags only known bits;
 *     - KERNEL_COMPONENT requires KERNEL_MATERIAL and authority KERNEL_PATH;
 *       DOMAIN/CELL with KERNEL_MATERIAL requires KERNEL_PATH; without
 *       KERNEL_MATERIAL authority must be DOMAIN_OWNER, ASSEMBLY or
 *       DOMAIN_AUTH_PLUGIN;
 *     - authority CHECKER_PLUGIN/TYPE_PLUGIN -> LV_E_OUT_OF_SCOPE/
 *       LV_REASON_OUT_OF_SCOPE (mode.plugin_declares); NONE/other invalid
 *       authority -> binding.authority; grantor_id_hash != 0;
 *     - subject_relation only known bits; any SELF bit -> mode.self_grant; for
 *       DOMAIN_AUTH_PLUGIN any INSTALLED_BY_GRANTOR/BOUND_BY_GRANTOR bit ->
 *       mode.self_grant and authority_binding_hash != 0 and authority_proof
 *       non-empty; for DOMAIN_AUTH_PLUGIN grantor_cell must not equal key.cell
 *       (CELL scope) and grantor_id_hash must not equal key.component_id_hash
 *       (KERNEL_COMPONENT scope);
 *     - parent_grant_generation may be 0 (independent) or non-zero (derived;
 *       service enforces restricted-parent rule);
 *     - conditions len <= max; len == 0 <=> conditions_codec == 0.
 *   TYPE_BINDING:
 *     - key scope in {INSTANCE, CELL}; format == LVMPS_TYPE_BINDING_FORMAT_V1;
 *       pin_flags == 0; type_id/type_version/type_content_hash != 0;
 *       checker_pin_count in 1..16; each pin: non-empty id (<= max), id hash
 *       matches FNV-1a 64 of id, version != 0, path_class in {FAST, SLOW},
 *       content_hash != 0, flags == 0, reserved == 0; pins strictly ascending
 *       by (checker_id bytes, checker_version) and unique; type_model_hash may
 *       be 0; reserved fields 0.
 *   Common:
 *     - key fields outside the scope must be zero; scope validity as above;
 *       flags only LV_BINDING_FLAG_*; record_generation != 0; record_version
 *       == 1; issued_at_ns and boot_generation: when expires_at_ns != 0,
 *       boot_generation must be non-zero (time basis); no requirement that
 *       boot_generation equals the current clock (issuance metadata).
 */
uint64_t lvmps_binding_content_hash(const lv_binding_record *record);
lv_err lvmps_binding_encode(const lv_binding_record *record, lv_bytes_out *out,
                            lv_diag *diag);
lv_err lvmps_binding_decode(lv_bytes_in in, lv_binding_record *out,
                            lv_diag *diag);
lv_err lvmps_binding_validate(const lv_binding_record *record,
                              const lv_mono_time *now,
                              lv_binding_validation *out, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_BINDING_H */

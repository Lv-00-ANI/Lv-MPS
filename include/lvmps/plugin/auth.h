/* lv-MPS v1.11 public contract: user authorization provider hook ABI.
 *
 * Layer: user plugin ABI. Maturity: M1 frozen (hook shape and failure
 * semantics); user authorization plugin binding/host wiring is M4. M1 provides
 * the minimal kernel default authorization service in kernel/auth.h; this
 * header is not wired by M1 startup.
 *
 * The mechanism hook only answers "is this operation allowed / denied /
 * undecidable, with reason, policy version and evidence". It does not fix
 * grant/ACL/capability structures; an authorization plugin may implement any
 * structure using kernel mechanisms. Kernel default authorization is kernel
 * material; user authorization plugins bind per domain/component and cannot
 * manage, replace or override kernel components.
 *
 * Failure semantics: a missing/corrupt binding or a failing/undecidable user
 * authorization plugin fails closed for its governed domain and reports the
 * exception; it never falls back to kernel-default authorization as a pass.
 * Explicit "use kernel default authorization" is a distinct recorded binding.
 * Parent/child/sibling authorization must not be borrowed; independent
 * authorization may exceed the parent's transferable scope.
 *
 * Path class: fast must be bounded (no heap allocation/blocking/syscall,
 * declared budget); slow is evaluated outside the commit lock and counted.
 * Strict-hot deployments reject slow hooks. A non-OK status, an invalid
 * verdict or a non-LEGAL verdict never allows. policy_version identifies the
 * policy snapshot the decision was computed against; the gate revalidates the
 * version tuple at commit, and a change returns LV_E_CONSTRAINT_CHANGED.
 *
 * Entry symbol exported by an authorization hook module:
 *   const lv_auth_ops *lvmps_auth_v1(void);
 */
#ifndef LVMPS_PLUGIN_AUTH_H
#define LVMPS_PLUGIN_AUTH_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_AUTH_API_VERSION 1u
#define LVMPS_AUTH_SYMBOL "lvmps_auth_v1"

typedef enum lv_auth_path_class {
    LV_AUTH_FAST = 1,
    LV_AUTH_SLOW = 2
} lv_auth_path_class;

typedef struct lv_auth_budget {
    uint64_t steps;
    uint64_t bytes;
    uint32_t depth;
    uint32_t reserved;
} lv_auth_budget;

/* Query. All slices are borrowed for the call. policy_version identifies the
 * authorization policy snapshot the decision is bound to; the gate revalidates
 * the version tuple at commit. kind is the protocol-defined operation kind. */
typedef struct lv_auth_query {
    lv_op_id op;
    lv_cell_id subject;      /* acting execution domain/task */
    lv_cell_id owner;        /* owner of target, if known (may be zero) */
    lv_handle target;        /* target capability (may be zero) */
    uint32_t kind;           /* operation kind (protocol defined) */
    uint32_t mode;           /* lv_mode */
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t view_epoch;
    uint64_t policy_version;
    lv_mono_time deadline;
    lv_mono_time now;
    lv_bytes_in facts;       /* encoded operation facts; facts_codec */
    uint32_t facts_codec;
    uint32_t flags;
    lv_auth_budget budget;
} lv_auth_query;

typedef enum lv_auth_action {
    LV_AUTH_ALLOW = 1,
    LV_AUTH_DENY = 2,
    LV_AUTH_UNDECIDED = 3,
    LV_AUTH_WAIT = 4,
    LV_AUTH_REBIND = 5
} lv_auth_action;

/* Result. verdict is authoritative for allow/deny; a non-OK status or
 * non-LEGAL verdict never allows. policy_version is the version the decision
 * was computed against and must match the binding; a change requires redecision
 * (gate returns E_CONSTRAINT_CHANGED). */
typedef struct lv_auth_result {
    lv_tri verdict;
    uint32_t action;       /* lv_auth_action */
    lv_err status;
    lv_reason reason;
    uint64_t policy_version;
    uint32_t flags;
    uint32_t reserved;
    lv_evidence evidence;
    lv_diag diag;
} lv_auth_result;

typedef enum lv_auth_observe_kind {
    LV_AUTH_OBSERVE_BOUND = 1,
    LV_AUTH_OBSERVE_REVOKED = 2,
    LV_AUTH_OBSERVE_CONVERGED = 3,
    LV_AUTH_OBSERVE_RECOVERED = 4
} lv_auth_observe_kind;

typedef struct lv_auth_observe {
    uint32_t kind; /* lv_auth_observe_kind */
    uint32_t flags;
    uint64_t version;
    lv_cell_id domain;
    lv_bytes_in evidence;
} lv_auth_observe;

/* Authorization provider operations. decide must always fill out; on error or
 * budget exhaustion it must fail closed (no ALLOW). observe is optional and
 * must not be assumed to have run before decide. */
typedef struct lv_auth_ops {
    uint32_t api_version; /* LVMPS_AUTH_API_VERSION */
    uint32_t path_class;  /* lv_auth_path_class */
    uint32_t version;
    uint32_t flags;
    const char *provider_id;    /* non-empty static string */
    uint64_t provider_id_hash;  /* FNV-1a 64 of provider_id */
    void *ctx;
    lv_err (*decide)(void *ctx, const lv_auth_query *query,
                     lv_auth_result *out);
    lv_err (*observe)(void *ctx, const lv_auth_observe *event);
} lv_auth_ops;

typedef const lv_auth_ops *(*lv_auth_entry_fn)(void);

/* ==========================================================================
 * M4 additive contract: user authorization plugin binding, multi-source
 * decisions, cross-object modification facts and mode-grant participation.
 * M1 declarations above are unchanged (LVMPS_AUTH_API_VERSION stays 1; the v1
 * lv_auth_ops symbol lvmps_auth_v1 remains the entry point).
 *
 * Binding and authority (D13 v1.11 6.7/8.2/8.3/12.5/19.2/19.3; P-013 D3/D4):
 *   - A user authorization plugin is loaded through the user plugin ABI
 *     (LV_PLUGIN_HOOK_AUTH, lvmps_auth_v1) and bound per domain/component/cell
 *     by the authorization host through an AuthBinding structure record
 *     (kernel/binding.h). Several user auth plugins may coexist on different
 *     scopes. An AuthBinding is either an explicit kernel-default selection
 *     or a user-plugin binding; the two are distinct records.
 *   - Missing or corrupt binding fails closed for the governed scope and is
 *     reported (AUTH_MISSING / AUTH_UNAVAILABLE); it is never treated as
 *     "unspecified", never silently falls back to kernel-default allow and
 *     never falls back to another provider. "Unspecified" user choice must be
 *     materialized by the assembly/domain owner as an explicit kernel-default
 *     AuthBinding before operations are admitted.
 *   - Kernel components and kernel materials are always managed by the kernel
 *     authorization plugin; user authorization plugins cannot bind, manage,
 *     replace or take over kernel components or claim the kernel auth provider
 *     identity. A provider id/name/language/origin/role never grants authority.
 *   - Switching provider or provider version is an explicit new binding
 *     generation (no auto-upgrade). Switching provider or version invalidates
 *     decisions bound to the old provider: new admissions redecide or fail
 *     with E_CONSTRAINT_CHANGED; already-admitted operations converge by the
 *     declared response deadline. A bound provider that becomes unavailable
 *     or fails causes its scope to fail closed and report the exception; it
 *     does not fall back to kernel-default allow. Unload/reference protection
 *     of a still-bound provider is enforced by the host (M3/M4).
 *   - observe() is a notification only. decide() must not assume observe()
 *     ran, and observe() is not authority. A non-OK status, invalid verdict or
 *     non-LEGAL verdict never allows. Budget exhaustion fails closed.
 *   - Path class: fast must be bounded (declared budget, no heap allocation,
 *     blocking or syscall); slow is evaluated outside the commit lock and
 *     counted. A strict-hot deployment must not install/bind a slow provider;
 *     the host rejects a slow binding for strict-hot or fails closed.
 *
 * Multi-source, delegation and independence:
 *   - The kernel default model evaluates all effective authorizations of the
 *     subject; a user provider implementing its own structure is free to do
 *     the same. Parent/sibling borrowing is never permitted. Independent
 *     authorization from another owner/authority may exceed the parent's
 *     transferable scope and is unaffected by the parent revoking its own
 *     delegation; lifecycle stopping of the parent still stops all child
 *     rights (enforced by the gate/CellCore). Explicit deny wins; missing
 *     coverage is not a pass.
 *
 * Cross-object modification (query flag LV_AUTH_QUERY_FLAG_CROSS_OBJECT,
 * facts codec LVMPS_AUTH_FACTS_CODEC_OP_V1):
 *   - Any plugin, including ordinary plugins, tasks, protocol instances and
 *     user meta-protocol/meta-content/authorization plugins, may modify another
 *     object/protocol/domain relation after obtaining the corresponding
 *     authorization and passing the governed flow. The mechanism imposes no
 *     "owner only" hard rule: the provider decides from the grant and the
 *     required process, not from the caller's identity class. No authorization
 *     or no governed flow => target effect zero. Kernel/meta/role identities
 *     confer no implicit permission.
 *   - lv_auth_op_facts carries the operation key (effect_kind/target_type/
 *     units), target owner/object/revision and the required process reference.
 *     If LV_AUTH_OP_FLAG_REQUIRE_PROCESS is set and required_process == 0 (or
 *     the provider cannot verify the flow), the decision must deny; a revision
 *     bound (LV_AUTH_OP_FLAG_REVISION_BOUND) is revalidated at the actual
 *     governed resource entry, not only at task start.
 *
 * Mode grants (query flag LV_AUTH_QUERY_FLAG_MODE_GRANT, facts codec
 * LVMPS_AUTH_FACTS_CODEC_MODE_GRANT_V1, only with LV_AUTH_M4_CAP_MODE_GRANT):
 *   - A domain-bound user authorization plugin may participate in explicit
 *     non-restricted mode grants within the domain owner's authority (answer
 *     ALLOW/LEGAL). It cannot declare a mode by itself and cannot grant to
 *     itself, to components it installs or to components it binds; the mode
 *     service enforces those structural prohibitions and the restricted-parent
 *     rule regardless of the plugin's verdict. A denial or undecided result
 *     blocks the grant; the service never transforms a denial into a grant.
 *
 * M4 capability declaration: v1 ops remain valid for ordinary decisions. M4
 * special queries (cross-object, mode grant) are delivered only to a provider
 * that exports the optional lvmps_auth_m4_v1 entry with the matching
 * LV_AUTH_M4_CAP_* bit. The host resolves that optional entry from the loaded
 * plugin (optional symbol resolution; pointer valid while loaded, not cached
 * across unload) and records the declared caps in AuthBinding.provider_caps.
 * A v1-only provider is never sent M4-special queries and cannot allow them;
 * the host fails closed (auth.provider_unsupported).
 *
 * Facts codecs (canonical bytes; little-endian, no padding; struct_size must
 * equal sizeof of the struct; encode/decode helpers below):
 *   0  none (M1; not used for M4 special queries)
 *   1  LVMPS_AUTH_FACTS_CODEC_OP_V1       -> lv_auth_op_facts
 *   2  LVMPS_AUTH_FACTS_CODEC_MODE_GRANT_V1 -> lv_auth_mode_grant_facts
 * A provider must treat an unknown query flag or facts codec as unsupported
 * and fail closed (never allow). Fields inconsistent with the query (subject,
 * target, mode) fail closed.
 *
 * policy_version: every decision is bound to the policy snapshot it was
 * computed against; result.policy_version must match query.policy_version for
 * an ALLOW. On change the gate revalidates and returns E_CONSTRAINT_CHANGED;
 * an old permit never rides a new policy version.
 *
 * Error mapping for M4 facts/host paths:
 *   invalid args / bad struct_size / NULL       -> LV_E_INTERNAL
 *   facts buffer too small                      -> LV_E_ARENA_FULL
 *   provider lacks m4 capability for special op -> fail closed (AUTH_UNAVAILABLE)
 *   provider unavailable/failed/non-OK          -> fail closed (AUTH_UNAVAILABLE)
 *   missing/corrupt binding                     -> fail closed (AUTH_MISSING)
 */

/* M4 entry symbol for optional capability declaration and special decisions.
 * A provider that exports it must also export lvmps_auth_v1. */
#define LVMPS_AUTH_M4_API_VERSION 1u
#define LVMPS_AUTH_M4_SYMBOL "lvmps_auth_m4_v1"

/* Facts codecs. */
#define LVMPS_AUTH_FACTS_CODEC_NONE 0u
#define LVMPS_AUTH_FACTS_CODEC_OP_V1 1u
#define LVMPS_AUTH_FACTS_CODEC_MODE_GRANT_V1 2u

/* Query flags (lv_auth_query.flags). */
enum {
    LV_AUTH_QUERY_FLAG_NONE = 0,
    LV_AUTH_QUERY_FLAG_CROSS_OBJECT = 1u << 0,
    LV_AUTH_QUERY_FLAG_MODE_GRANT = 1u << 1,
    LV_AUTH_QUERY_FLAG_DELEGATED_ONLY = 1u << 2,
    LV_AUTH_QUERY_FLAG_INDEPENDENT_SOURCE = 1u << 3,
    LV_AUTH_QUERY_FLAG_CONVERGENCE = 1u << 4,
    LV_AUTH_QUERY_FLAG_RESERVED_MASK = ~0x1Fu
};

/* Result flags (lv_auth_result.flags). Informational/observational only; never
 * turn a non-LEGAL verdict or non-OK status into an allow. */
enum {
    LV_AUTH_RESULT_FLAG_NONE = 0,
    LV_AUTH_RESULT_FLAG_EXPLICIT_DEFAULT = 1u << 0,
    LV_AUTH_RESULT_FLAG_DELEGATED_SOURCE = 1u << 1,
    LV_AUTH_RESULT_FLAG_INDEPENDENT_SOURCE = 1u << 2,
    LV_AUTH_RESULT_FLAG_POLICY_CHANGED = 1u << 3,
    LV_AUTH_RESULT_FLAG_RESPONSE_DEADLINE = 1u << 4,
    LV_AUTH_RESULT_FLAG_RESERVED_MASK = ~0x1Fu
};

/* M4 provider capability bits (lv_auth_m4_ops.caps and AuthBinding record).
 * Unknown bits are rejected at binding. */
enum {
    LV_AUTH_M4_CAP_NONE = 0,
    LV_AUTH_M4_CAP_CROSS_OBJECT = 1u << 0,
    LV_AUTH_M4_CAP_MODE_GRANT = 1u << 1,
    LV_AUTH_M4_CAP_RESERVED_MASK = ~3u
};

/* Mode grant scope flags (shared with kernel/binding.h). */
enum {
    LV_MODE_SCOPE_FLAG_NONE = 0,
    LV_MODE_SCOPE_FLAG_CELL_ONLY = 1u << 0,
    LV_MODE_SCOPE_FLAG_DOMAIN_SUBTREE = 1u << 1,
    LV_MODE_SCOPE_FLAG_NO_DELEGATION = 1u << 2,
    LV_MODE_SCOPE_FLAG_RESERVED_MASK = ~7u
};

/* Subject relation to a mode grantor: derived by the issuing authority from
 * authoritative installation/binding records, never invented by the grantee.
 * SELF = grantor == subject; INSTALLED/BOUND = grantor installed or bound the
 * subject component. A DOMAIN_AUTH_PLUGIN grantor may not grant unrestricted
 * mode when any bit is set. */
enum {
    LV_MODE_SUBJECT_REL_NONE = 0,
    LV_MODE_SUBJECT_REL_SELF = 1u << 0,
    LV_MODE_SUBJECT_REL_INSTALLED_BY_GRANTOR = 1u << 1,
    LV_MODE_SUBJECT_REL_BOUND_BY_GRANTOR = 1u << 2,
    LV_MODE_SUBJECT_REL_RESERVED_MASK = ~7u
};

/* Operation facts (codec LVMPS_AUTH_FACTS_CODEC_OP_V1). Also used for
 * cross-object modification with LV_AUTH_OP_FLAG_CROSS_OBJECT. All fields are
 * plain values; no borrowed slices. */
enum {
    LV_AUTH_OP_FLAG_NONE = 0,
    LV_AUTH_OP_FLAG_CROSS_OBJECT = 1u << 0,
    LV_AUTH_OP_FLAG_TARGET_OWNER_KNOWN = 1u << 1,
    LV_AUTH_OP_FLAG_REQUIRE_PROCESS = 1u << 2,
    LV_AUTH_OP_FLAG_REVISION_BOUND = 1u << 3,
    LV_AUTH_OP_FLAG_RESERVED_MASK = ~0xFu
};

typedef struct lv_auth_op_facts {
    uint32_t struct_size;      /* sizeof(lv_auth_op_facts) */
    uint32_t flags;            /* LV_AUTH_OP_FLAG_* */
    uint32_t effect_kind;      /* lv_effect_kind of the requested effect */
    uint32_t target_type;      /* target handle type tag; 0 if not handle-bound */
    uint64_t units;            /* requested quota units (0 allowed) */
    uint64_t target_object_id; /* stable target object id; 0 if handle-only */
    uint64_t target_revision;  /* expected target revision/generation; 0 unbound */
    lv_cell_id target_owner;   /* current target owner; zero if unknown */
    uint64_t required_process; /* governed flow/process ref; 0 = none */
    uint64_t process_version;  /* process/protocol version; 0 if none */
    uint64_t authority_ref;    /* ownership/authority proof reference; 0 if none */
    uint64_t policy_version;   /* policy snapshot expected by actor */
    lv_mono_time response_deadline; /* convergence deadline for in-flight ops */
    uint64_t reserved;         /* must be 0 */
} lv_auth_op_facts;

/* Mode grant decision facts (codec LVMPS_AUTH_FACTS_CODEC_MODE_GRANT_V1). The
 * query carries subject = proposed subject cell (or zero for domain-scoped
 * grant), mode = requested mode (LV_MODE_UNRESTRICTED), and this facts struct
 * carries the proposed grant scope/expiry. The provider answers whether the
 * domain authority allows this explicit grant; structural prohibitions remain
 * enforced by the mode service. */
typedef struct lv_auth_mode_grant_facts {
    uint32_t struct_size;      /* sizeof(lv_auth_mode_grant_facts) */
    uint32_t flags;            /* must be 0 */
    uint32_t requested_mode;   /* LV_MODE_UNRESTRICTED */
    uint32_t scope_flags;      /* LV_MODE_SCOPE_FLAG_* */
    uint64_t subject_realm;
    uint64_t subject_domain;
    lv_cell_id subject_cell;   /* zero for domain-scoped grant */
    lv_cell_id parent_cell;    /* parent of prospective child; zero root/domain */
    uint32_t parent_mode;      /* lv_mode of parent; 0 if no parent */
    uint32_t subject_is_grantor; /* 1 if subject == grantor (must be denied) */
    uint64_t parent_grant_generation; /* 0 independent; non-zero derived */
    uint64_t subject_relation; /* LV_MODE_SUBJECT_REL_* */
    lv_mono_time expires_at;   /* zero = no expiry */
    uint64_t policy_version;
    uint64_t reserved;         /* must be 0 */
} lv_auth_mode_grant_facts;

/* M4 provider operations. Exported by lvmps_auth_m4_v1() when the plugin
 * supports M4 special queries. decide_m4 must always fill out and fail closed
 * (no ALLOW on error, budget exhaustion, unknown flags/facts or insufficient
 * information); it is called outside the commit lock. */
typedef struct lv_auth_m4_ops {
    uint32_t api_version; /* LVMPS_AUTH_M4_API_VERSION */
    uint32_t struct_size;
    uint32_t caps;        /* LV_AUTH_M4_CAP_* */
    uint32_t flags;       /* must be 0 */
    void *ctx;
    lv_err (*decide_m4)(void *ctx, const lv_auth_query *query,
                        lv_auth_result *out);
} lv_auth_m4_ops;

typedef const lv_auth_m4_ops *(*lv_auth_m4_entry_fn)(void);

/* Facts encode/decode helpers (pure, same-process ABI). Encode uses
 * lv_bytes_out semantics (short buffer -> zero writes, out->len = required,
 * LV_E_ARENA_FULL). Decode validates struct_size/flags/reserved and length;
 * malformed input -> LV_E_TYPE_MISMATCH. Helpers are callable by user plugins
 * (exported by the host library) and by the host. */
lv_err lvmps_auth_op_facts_encode(const lv_auth_op_facts *facts,
                                  lv_bytes_out *out, lv_diag *diag);
lv_err lvmps_auth_op_facts_decode(lv_bytes_in in, lv_auth_op_facts *out,
                                  lv_diag *diag);
lv_err lvmps_auth_mode_grant_facts_encode(const lv_auth_mode_grant_facts *facts,
                                          lv_bytes_out *out, lv_diag *diag);
lv_err lvmps_auth_mode_grant_facts_decode(lv_bytes_in in,
                                          lv_auth_mode_grant_facts *out,
                                          lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PLUGIN_AUTH_H */

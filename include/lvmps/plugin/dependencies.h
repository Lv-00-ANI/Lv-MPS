/* lv-MPS v1.11 public contract: user dependency declaration, service
 * exposure and cross-domain compensation adapter ABI (M5).
 *
 * Layer: user plugin ABI. Maturity: M5 new contract (M5.1, pending lead
 * freeze). M1-M4 headers and semantics are unchanged.
 *
 * A user plugin remains an ordinary user plugin: lvmps_user_plugin_v1
 * (plugin/plugin.h) with desc.call and its declared hooks. This header adds an
 * OPTIONAL extension symbol, lvmps_dependencies_v1, resolved by the host /
 * kplug.deps for an ACTIVE loaded plugin. It does not add a hook bit, does not
 * change the frozen base-descriptor hooks mask, and does not create a second
 * governed call entry: every governed invocation still uses desc.call through
 * the gate. The extension symbol is absent for plugins that only declare
 * plugin-id dependencies in desc.dependencies; absence means no dependency
 * declarations, no service exposures and no compensation adapter (fail
 * closed, never an implicit default).
 *
 * What the extension declares (all declarations are untrusted claims, never
 * authority, never a permission, never a provider publication):
 *
 *   1. Dependency declarations (lv_dep_plugin_decl): the services this
 *      plugin's Cell requires. The host maps each declaration to a kplug.deps
 *      dependency edge (kernel/deps.h) for the plugin's Cell before/at
 *      activation. Required dependencies missing keep the plugin's committed
 *      view UNSATISFIED (not activated); optional dependencies absent follow
 *      their declared default and never silently widen authority. Identity
 *      sensitivity, provider/backend pins and constraint_ref are passed
 *      through verbatim; the kernel flags have the same numeric values as
 *      LV_DEP_EDGE_FLAG_* in kernel/views.h (mapped 1:1 by the host).
 *      A declaration never grants access to a service: resolution success
 *      still requires type/ownership, authorization and constraint checks.
 *
 *   2. Service exposures (lv_service_exposure): the services this plugin
 *      claims to expose in a realm (logical domain), with exact protocol
 *      identity, offered capabilities and direct/broker kind. An exposure is
 *      a claim for the host/slots to publish; it is not a slot binding and not
 *      a provider generation. The actual current binding is published through
 *      kplug.slots_handover and bridged to kplug.deps announce_provider (with
 *      the slot binding generation as provider_gen). The protocol system
 *      validates the identity; a claim never selects itself as provider,
 *      never publishes itself and never grants authority.
 *
 *   3. Cross-domain / out-of-bound compensation adapter (lv_compensation_ops,
 *      optional): used by M5 revocation orchestration when an effect is outside
 *      the in-bound reversible domain or belongs to another domain/resource
 *      owner. It is NOT an in-bound inverse: in-bound inverse and per-operation
 *      disposal records are M6a (kernel/effect.h, disposal records). A
 *      compensation adapter must:
 *        - act only on the declared target scope and the contribution/effect
 *          domain referenced by opaque refs; never on unrelated effects;
 *        - evaluate compensation under the governed authorization version of
 *          the request; it never enlarges the caller's or owner's authority
 *          and never bypasses the gate for a governed effect;
 *        - distinguish NOT_APPLIED / APPLIED / COMPENSATED / PENDING / UNKNOWN;
 *          UNKNOWN or PENDING is never completion, and the responsibility
 *          remains pending (never reported as undone);
 *        - query before retrying when the outcome is unknown; retry only when
 *          the operation is declared idempotent or a query confirms the target
 *          is not already compensated; bounded retries (max_retries);
 *        - never delete or alter fault facts, never allow/exempt a blocked
 *          operation, never return an allow/exempt outcome (the ABI has none);
 *        - run outside kernel/handover locks on the slow path; it must be
 *          bounded and must not recursively invoke revocation;
 *        - fail closed: a failing, timed-out or unavailable adapter yields
 *          PENDING/UNKNOWN responsibility, never completion and never a
 *          synthetic success. Default behavior is to keep the item pending.
 *      Unknown external effects remain pending responsibility; an external
 *      query may later resolve them; they are never dropped because the local
 *      domain was closed or the provider was replaced.
 *      A plugin exposing compensation must declare LV_PLUGIN_HOOK_OUTBOUND in
 *      the base descriptor hooks; the host verifies this. Missing symbol,
 *      missing hook or null callbacks make compensation unavailable (default
 *      pending), not allowed.
 *
 * Compensation states and outcomes:
 *   state:   UNKNOWN (cannot determine), NOT_APPLIED (target still in applied
 *            state / not yet compensated), APPLIED (external effect applied),
 *            COMPENSATED (target compensated), PARTIAL (partially compensated),
 *            PENDING (in progress / unknown but responsible).
 *   outcome: COMPENSATED / ALREADY_COMPENSATED are the only "compensated"
 *            outcomes and require evidence; PENDING / UNKNOWN keep pending
 *            responsibility; REFUSED / FAILED leave residual responsibility.
 *            A non-OK status never implies NOT_APPLIED or completion.
 *
 * Queryability and retry: an adapter that does not declare
 * LV_COMPENSATION_CAP_QUERYABLE has an unreliable query; M5 then only retries
 * when LV_COMPENSATION_CAP_IDEMPOTENT is declared (bounded retries), otherwise
 * the item stays PENDING. A non-OK result status never implies COMPENSATED
 * or NOT_APPLIED, even if the outcome/state fields claim one (fail closed:
 * retain pending responsibility). verify() is optional and must be NULL
 * unless LV_COMPENSATION_CAP_VERIFY is set; a set CAP requires the callback.
 * Descriptor codecs are versioned per producer: in the M5 revocation route,
 * target_codec = 1 encodes target = the effect target_ref bytes, and
 * idempotency_codec = 1 encodes idempotency_key = the effect dedup_key bytes;
 * external_ref may be empty when the adapter resolves the target itself.
 *
 * All slices (target/external_ref/idempotency_key/evidence) are borrowed for
 * the duration of the callback; output buffers follow lv_bytes_out semantics
 * where applicable (compensation results carry evidence, not owned buffers).
 * The adapter must not retain instance pointers after fini.
 *
 * Exit symbol: const lv_dependencies_desc *lvmps_dependencies_v1(void);
 * The host validates api_version/struct_size, plugin identity/version against
 * the base descriptor, and bounds of all counts/strings; invalid or unknown
 * extension versions are rejected (fail closed: no declarations/exposures/
 * compensation are registered). Unknown fields must be zero.
 */
#ifndef LVMPS_PLUGIN_DEPENDENCIES_H
#define LVMPS_PLUGIN_DEPENDENCIES_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/plugin.h>
#include <lvmps/protocol.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_DEPENDENCY_PLUGIN_API_VERSION 1u
#define LVMPS_DEPENDENCY_PLUGIN_SYMBOL "lvmps_dependencies_v1"

/* Declaration flags; same numeric values as LV_DEP_EDGE_FLAG_* in
 * kernel/views.h (mapped 1:1 by the host). PIN_PROVIDER requires
 * required_provider; PIN_BACKEND requires required_backend. */
enum {
    LV_DEP_PLUGIN_DECL_NONE = 0,
    LV_DEP_PLUGIN_DECL_REQUIRED = 1u << 0,
    LV_DEP_PLUGIN_DECL_IDENTITY_SENSITIVE = 1u << 1,
    LV_DEP_PLUGIN_DECL_PIN_PROVIDER = 1u << 2,
    LV_DEP_PLUGIN_DECL_PIN_BACKEND = 1u << 3,
    LV_DEP_PLUGIN_DECL_RESERVED_MASK = ~0x0Fu
};

/* Provider kind values mirror lv_provider_kind (kernel/slots.h) without
 * including kernel headers in the user ABI. */
enum {
    LV_DEP_PLUGIN_PROVIDER_DIRECT = 1u,
    LV_DEP_PLUGIN_PROVIDER_BROKER = 2u
};

/* Declared dependency of this plugin's Cell. realm non-zero; service_key and
 * role non-empty and bounded; protocol.protocol_id non-empty,
 * protocol.content_hash non-zero; capabilities are non-empty unique names.
 * constraint_ref is opaque (0 = none). The host validates and maps this to
 * lv_dep_edge (edge_id/edge_gen assigned by kplug.deps). */
typedef struct lv_dep_plugin_decl {
    uint32_t struct_size;
    uint32_t flags; /* LV_DEP_PLUGIN_DECL_* */
    const char *role;
    uint64_t realm;
    const char *service_key;
    lv_protocol_ref protocol;
    const char *const *required_capabilities;
    uint32_t required_capability_count;
    uint32_t optional_capability_count;
    const char *const *optional_capabilities;
    lv_cell_id required_provider;
    uint64_t required_provider_gen;
    lv_cell_id required_backend;
    uint64_t required_backend_gen;
    uint64_t constraint_ref;
    uint32_t reserved;
    uint32_t reserved2;
} lv_dep_plugin_decl;

/* Claimed service exposure. The host may publish this through slots/handover
 * and bridge the current binding into kplug.deps; it is not itself a binding,
 * not a provider generation and not a grant. provider_kind is DIRECT or
 * BROKER; capabilities are offered capability names. protocol identity must
 * match a registered definition or publication is refused. */
typedef struct lv_service_exposure {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t realm;
    const char *service_key;
    lv_protocol_ref protocol;
    uint32_t provider_kind; /* LV_DEP_PLUGIN_PROVIDER_* */
    uint32_t capability_count;
    const char *const *capabilities;
    uint32_t reserved;
    uint32_t reserved2;
} lv_service_exposure;

/* ------------------------------------------------- cross-domain compensation */

typedef enum lv_compensation_state {
    LV_COMPENSATION_STATE_UNKNOWN = 0,
    LV_COMPENSATION_STATE_NOT_APPLIED = 1,
    LV_COMPENSATION_STATE_APPLIED = 2,
    LV_COMPENSATION_STATE_COMPENSATED = 3,
    LV_COMPENSATION_STATE_PARTIAL = 4,
    LV_COMPENSATION_STATE_PENDING = 5
} lv_compensation_state;

typedef enum lv_compensation_outcome {
    LV_COMPENSATION_OUTCOME_NONE = 0,
    LV_COMPENSATION_OUTCOME_COMPENSATED = 1,
    LV_COMPENSATION_OUTCOME_ALREADY_COMPENSATED = 2,
    LV_COMPENSATION_OUTCOME_PENDING = 3,
    LV_COMPENSATION_OUTCOME_REFUSED = 4,
    LV_COMPENSATION_OUTCOME_UNKNOWN = 5,
    LV_COMPENSATION_OUTCOME_FAILED = 6
} lv_compensation_outcome;

enum {
    LV_COMPENSATION_CAP_NONE = 0,
    LV_COMPENSATION_CAP_QUERYABLE = 1u << 0,    /* query() is reliable */
    LV_COMPENSATION_CAP_IDEMPOTENT = 1u << 1,   /* blind retry is safe */
    LV_COMPENSATION_CAP_VERIFY = 1u << 2,       /* verify() implemented */
    LV_COMPENSATION_CAP_CROSS_DOMAIN = 1u << 3, /* may coordinate another domain */
    LV_COMPENSATION_CAP_EXTERNAL = 1u << 4,     /* compensates external effects */
    LV_COMPENSATION_CAP_RESERVED_MASK = ~0x1Fu
};

/* Compensation request. contribution_ref/effect_domain_ref are opaque host
 * references (never kernel pointers); the adapter must not decode or invent
 * them. owner is the Cell/task that owns the contribution; domain_owner is the
 * resource/other-domain owner to coordinate with (zero if none). auth_version
 * is the governed authorization version under which this compensation is
 * requested; it is not a replacement for gate checks on governed effects.
 * target/external_ref/idempotency_key are borrowed, versioned slices. */
typedef struct lv_compensation_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t contribution_ref;
    uint64_t effect_domain_ref;
    lv_cell_id owner;
    lv_op_id op;
    lv_cell_id actor;
    uint64_t auth_version;
    lv_cell_id domain_owner;
    lv_bytes_in target;
    uint32_t target_codec;
    uint32_t reserved;
    lv_bytes_in external_ref;
    uint32_t external_ref_codec;
    uint32_t reserved2;
    uint64_t expected_version;
    lv_bytes_in idempotency_key;
    uint32_t idempotency_codec;
    uint32_t reserved3;
    lv_evidence evidence;
    uint64_t budget_steps;
    lv_mono_time now;
    uint32_t reserved4;
    uint32_t reserved5;
} lv_compensation_request;

/* Query result: state reports the observed target state; observed_version is
 * the version seen (0 if unknown). A non-OK status means the state could not
 * be determined (treat as UNKNOWN, never as NOT_APPLIED/COMPENSATED). */
typedef struct lv_compensation_query_result {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t state; /* lv_compensation_state */
    uint32_t reserved;
    uint64_t observed_version;
    lv_err status;
    lv_reason reason;
    uint32_t reserved2;
    uint32_t reserved3;
    lv_evidence evidence;
    lv_diag diag;
} lv_compensation_query_result;

/* Compensation result. Only COMPENSATED / ALREADY_COMPENSATED are compensated
 * outcomes and require evidence; PENDING/UNKNOWN retain pending
 * responsibility; REFUSED/FAILED leave residual responsibility. retry_after_ns
 * is a hint only (0 = no hint); retries remain bounded by max_retries and
 * require idempotency or a confirming query. */
typedef struct lv_compensation_result {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t outcome; /* lv_compensation_outcome */
    uint32_t state;   /* lv_compensation_state after the call */
    uint64_t observed_version;
    uint64_t retry_after_ns;
    lv_err status;
    lv_reason reason;
    uint32_t reserved;
    uint32_t reserved2;
    lv_evidence evidence;
    lv_diag diag;
} lv_compensation_result;

/* Optional verification result: verified=1 only when the adapter has
 * independently observed the compensated state; status non-OK or verified=0 is
 * "not verified" (never success). */
typedef struct lv_compensation_verify_result {
    uint32_t struct_size;
    uint32_t flags;
    uint32_t verified;
    uint32_t state; /* lv_compensation_state */
    uint64_t observed_version;
    lv_err status;
    lv_reason reason;
    uint32_t reserved;
    uint32_t reserved2;
    lv_evidence evidence;
    lv_diag diag;
} lv_compensation_verify_result;

/* Compensation adapter ops. api_version must equal the extension api_version;
 * caps declares query/idempotency/verify/cross-domain/external abilities;
 * max_retries is the adapter's bound (bounded by the caller too). query and
 * compensate are required; verify is optional and only valid when
 * LV_COMPENSATION_CAP_VERIFY is set. All callbacks run outside locks on the
 * slow path and receive instance_state from the base plugin init. */
typedef struct lv_compensation_ops {
    uint32_t api_version; /* LVMPS_DEPENDENCY_PLUGIN_API_VERSION */
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t caps;  /* LV_COMPENSATION_CAP_* */
    uint32_t max_retries;
    uint32_t reserved;
    lv_err (*query)(void *instance_state,
                    const lv_compensation_request *request,
                    lv_compensation_query_result *out, lv_diag *diag);
    lv_err (*compensate)(void *instance_state,
                         const lv_compensation_request *request,
                         lv_compensation_result *out, lv_diag *diag);
    lv_err (*verify)(void *instance_state,
                     const lv_compensation_request *request,
                     lv_compensation_verify_result *out, lv_diag *diag);
} lv_compensation_ops;

/* Extension descriptor exported as lvmps_dependencies_v1. plugin_id/hash/
 * version must match the base plugin descriptor. dependency_decls and
 * service_exposures may be NULL when count is 0; compensation is optional.
 * A plugin exporting compensation must also declare LV_PLUGIN_HOOK_OUTBOUND
 * in the base descriptor. Counts/bounds are validated by the host. */
typedef struct lv_dependencies_desc {
    uint32_t api_version; /* LVMPS_DEPENDENCY_PLUGIN_API_VERSION */
    uint32_t struct_size; /* >= sizeof(lv_dependencies_desc) */
    uint32_t flags;       /* must be 0 */
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t reserved;
    uint32_t dependency_decl_count;
    uint32_t service_exposure_count;
    const lv_dep_plugin_decl *dependency_decls;
    const lv_service_exposure *service_exposures;
    const lv_compensation_ops *compensation; /* optional */
    uint32_t reserved2;
    uint32_t reserved3;
} lv_dependencies_desc;

typedef const lv_dependencies_desc *(*lv_dependencies_entry_fn)(void);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_PLUGIN_DEPENDENCIES_H */

/* lv-MPS v1.11 public contract: trust anchors, isolation and deployment
 * records (M6c).
 *
 * Layer: kernel/host supply declarations (consumed by Stage-0/host, kplug.control,
 * kplug.boot_update, the meta loader and deployment tooling). Maturity: M6c
 * contract (pending lead freeze). Not part of the user plugin ABI.
 *
 * D13 v1.11 6.7/10.6/11.2-11.3/12/18 and P-013 D4/D5/D6; MPS-29/49/51.
 *
 * Two independent axes. Constraint mode (LV_MODE_RESTRICTED /
 * LV_MODE_UNRESTRICTED, kernel/modes.h) and trust/isolation (this header) are
 * separate axes:
 *   - unrestricted is NOT trusted and NOT isolated; restricted is NOT
 *     physically isolated;
 *   - trust is never inferred from the mode, language, name, origin or the
 *     presence of a signature. It is declared by the operator/deployment
 *     policy and recorded explicitly (trust_class + trust anchor);
 *   - untrusted native/Python code still requires an independent (or
 *     isolated) process, minimal OS permissions and an actually enforced
 *     resource entry. If that isolation cannot be achieved, loading is
 *     refused. No silent downgrade to a weaker isolation form or to
 *     same-process execution is allowed;
 *   - a restriction-mode grant never satisfies a trust/isolation requirement
 *     and an isolation deployment never upgrades a constraint mode.
 *
 * Trust anchors and signatures. lv_trust_anchor is a DECLARATION by the
 * operator/deployment policy. The kernel/lower layer never resolves keys,
 * never computes or validates cryptographic signatures and never treats a
 * signature reference (or a trust anchor record) as trust by itself. Who
 * verifies signatures (deployment, operator, user policy) is recorded in
 * lv_deployment_record.signature_policy / verification_responsibility, and any
 * verification claim belongs to that policy owner (evidence); the lower layer
 * always reports lower_layer_signature_verified == 0. Release images carry a
 * detached signature reference (kernel/image.h); dev images are forced
 * unsigned (LV_DEPLOY_FLAG_DEV_UNSIGNED). Bootstrap never presumes a candidate
 * trusted: the candidate's own deployment declaration is not the operator
 * anchor, and the operator anchor is supplied out of band (see update.h/host.h).
 *
 * Deployment record. lv_deployment_record pins the deployment identity and
 * image/artifacts, the constraint-mode axis, trust class, isolation form,
 * language/bridge, signature/verification responsibility, failure policy,
 * OS permissions, resource entries, external dependency declarations and
 * operator/trust-anchor reference. It is the single declaration validated
 * before a component is loaded (kernel update candidate, host-spawned process,
 * or meta-loader/in-process admission). It reuses existing fields/tables; it
 * adds no new mechanism.
 *
 * Minimal OS permissions vs actual resource entry (D13 11.2/11.3):
 *   - OS permission profile: uid/gid, no_new_privs, dropped/kept capabilities,
 *     optional seccomp filter, namespaces, read-only root, network denial.
 *   - Resource entry declarations: CPU/memory/pids/IO cgroup limits, rlimits,
 *     fd table bounds or equivalent; a resource entry is required for
 *     untrusted code and must be ACTUALLY ENFORCED by the owner, not merely
 *     declared or observed.
 *   - lv_isolation_applied is the host-reported actual state after applying
 *     the controls. Observation/audit alone does not satisfy an enforcement
 *     requirement (observed_only / OBSERVED_ONLY -> refuse). Syscall filtering
 *     and namespace isolation are pre-limits; they never replace the kernel's
 *     real path/type/ownership/authorization checks, and observation evidence
 *     never replaces blocking.
 *   - If hard requirements conflict or an OS control is unavailable, the
 *     decision is REFUSE with the concrete unsatisfied requirement
 *     (deploy.unsatisfiable / deploy.isolation_required), never a silent lower
 *     isolation or lower reliability choice. A deployment may support only a
 *     subset of the OS mechanisms; the unsupported required control is what is
 *     reported.
 *
 * Signature responsibility (not verified here):
 *   - LV_SIGNATURE_POLICY_NONE: no signature required (dev / unsigned).
 *   - LV_SIGNATURE_POLICY_DEPLOYMENT_VERIFY / OPERATOR_VERIFY / USER_POLICY:
 *     the named policy owner verifies the detached signature over the release
 *     manifest before admission; the record must name the responsibility and
 *     reference the verification evidence. The kernel checks only record
 *     shape/consistency and that the responsibility is explicit; it never
 *     verifies the signature and never reports 0 as verified.
 *   - A signature reference existing is never trust; an unverified release may
 *     only be admitted when the failure policy explicitly says so (and the
 *     risk is the operator's). With LV_SIGNATURE_POLICY required and no
 *     verification evidence, admission is refused (deploy.signature_not_verified).
 *
 * Failure policy. Failure to meet a trust/isolation requirement always refuses
 * loading by default (LV_DEPLOY_FAILURE_REFUSE_LOAD). An explicit
 * LV_DEPLOY_FAILURE_REFUSE_LOAD is the only behavior for untrusted code; the
 * deployment record states the refusal conditions explicitly
 * (failure_conditions). "Allow with declared risk" is only expressible for a
 * host-trusted component under a policy owner and never for untrusted code.
 *
 * Error mapping (closed lv_err/lv_reason set; stable detail tokens):
 *   bad args / struct_size / flags / reserved / bounds        -> LV_E_INTERNAL
 *                                                               (deploy.args)
 *   record incomplete / missing required field / empty string -> LV_E_TYPE_MISMATCH/
 *                                                               MISSING_COVERAGE
 *                                                               (deploy.<field>)
 *   trust anchor invalid/expired or anchor mismatch           -> LV_E_OUT_OF_SCOPE/
 *                                                               AUTH_MISSING or
 *                                                               OWNER_MISMATCH
 *                                                               (deploy.trust_anchor*,
 *                                                                deploy.anchor_missing,
 *                                                                deploy.anchor_expired)
 *   untrusted without required isolation / OS permissions /
 *     resource entries                                        -> LV_E_OUT_OF_SCOPE/
 *                                                               MODE_VIOLATION
 *                                                               (deploy.isolation_required,
 *                                                                deploy.os_permissions,
 *                                                                deploy.resource_entry)
 *   resource entry declared but not actually enforced /
 *     observation only                                        -> LV_E_OUT_OF_SCOPE/
 *                                                               MODE_VIOLATION
 *                                                               (deploy.resource_not_enforced,
 *                                                                deploy.observation_not_enforcement)
 *   signature policy responsibility missing or required
 *     verification evidence absent                            -> LV_E_NOT_READY/
 *                                                               AUTH_MISSING
 *                                                               (deploy.signature_responsibility,
 *                                                                deploy.signature_not_verified)
 *   non-restricted mode offered in place of required isolation
 *     for untrusted code, or trust inferred from mode/signature/
 *     language/origin                                        -> refused; flags on the
 *                                                               decision are always 0
 *                                                               (deploy.mode_trust_conflation,
 *                                                                deploy.isolation_required)
 *   OS mechanism required but unavailable                     -> LV_E_OUT_OF_SCOPE/
 *                                                               MISSING_COVERAGE
 *                                                               (deploy.unsatisfiable)
 *   lvmps_deployment_validate / requirements / check return LV_OK when a
 *   decision or requirement set was produced (ADMIT or REFUSE); only argument
 *   errors return LV_E_INTERNAL. Callers MUST refuse loading on REFUSE.
 */
#ifndef LVMPS_KERNEL_TRUST_H
#define LVMPS_KERNEL_TRUST_H

#include <lvmps/common.h>
#include <lvmps/kernel/image.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_TRUST_API_VERSION 1u
#define LVMPS_TRUST_ANCHOR_ID_MAX 128u
#define LVMPS_TRUST_REF_MAX 512u
#define LVMPS_TRUST_TEXT_MAX 1024u
#define LVMPS_TRUST_EVIDENCE_MAX 512u
#define LVMPS_DEPLOYMENT_ID_MAX 128u
#define LVMPS_DEPLOYMENT_MAX_ARTIFACTS 256u
#define LVMPS_DEPLOYMENT_MAX_EXTERNAL_DEPS 64u
#define LVMPS_DEPLOYMENT_MAX_RESOURCE_ENTRIES 32u
#define LVMPS_DEPLOYMENT_BRIDGE_MAX 128u

/* Stable diag.detail tokens. */
#define LVMPS_DEPLOY_DETAIL_ARGS "deploy.args"
#define LVMPS_DEPLOY_DETAIL_ANCHOR "deploy.trust_anchor"
#define LVMPS_DEPLOY_DETAIL_ANCHOR_MISSING "deploy.anchor_missing"
#define LVMPS_DEPLOY_DETAIL_ANCHOR_EXPIRED "deploy.anchor_expired"
#define LVMPS_DEPLOY_DETAIL_ANCHOR_MISMATCH "deploy.trust_anchor_mismatch"
#define LVMPS_DEPLOY_DETAIL_OPERATOR "deploy.operator"
#define LVMPS_DEPLOY_DETAIL_IMAGE "deploy.image"
#define LVMPS_DEPLOY_DETAIL_ARTIFACTS "deploy.artifacts"
#define LVMPS_DEPLOY_DETAIL_MODE_AXIS "deploy.mode_axis"
#define LVMPS_DEPLOY_DETAIL_TRUST_CLASS "deploy.trust_class"
#define LVMPS_DEPLOY_DETAIL_ISOLATION_FORM "deploy.isolation_form"
#define LVMPS_DEPLOY_DETAIL_LANGUAGE "deploy.language"
#define LVMPS_DEPLOY_DETAIL_BRIDGE "deploy.bridge"
#define LVMPS_DEPLOY_DETAIL_ISOLATION_REQUIRED "deploy.isolation_required"
#define LVMPS_DEPLOY_DETAIL_OS_PERMISSIONS "deploy.os_permissions"
#define LVMPS_DEPLOY_DETAIL_RESOURCE_ENTRY "deploy.resource_entry"
#define LVMPS_DEPLOY_DETAIL_RESOURCE_NOT_ENFORCED "deploy.resource_not_enforced"
#define LVMPS_DEPLOY_DETAIL_OBSERVATION_NOT_ENFORCEMENT "deploy.observation_not_enforcement"
#define LVMPS_DEPLOY_DETAIL_SIGNATURE_RESPONSIBILITY "deploy.signature_responsibility"
#define LVMPS_DEPLOY_DETAIL_SIGNATURE_NOT_VERIFIED "deploy.signature_not_verified"
#define LVMPS_DEPLOY_DETAIL_SIGNATURE_REF "deploy.signature_ref"
#define LVMPS_DEPLOY_DETAIL_EXTERNAL_DEP "deploy.external_dep"
#define LVMPS_DEPLOY_DETAIL_FAILURE_POLICY "deploy.failure_policy"
#define LVMPS_DEPLOY_DETAIL_EVIDENCE "deploy.evidence"
#define LVMPS_DEPLOY_DETAIL_MODE_TRUST_CONFLATION "deploy.mode_trust_conflation"
#define LVMPS_DEPLOY_DETAIL_UNSATISFIABLE "deploy.unsatisfiable"

/* ---------------------------------------------------------------- anchors */

/* Trust anchor kind. The anchor is an operator/deployment declaration; none
 * of these kinds is resolved or cryptographically verified by the kernel. */
typedef enum lv_trust_anchor_kind {
    LV_TRUST_ANCHOR_NONE = 0,
    LV_TRUST_ANCHOR_OPERATOR_POLICY = 1, /* operator/deployment policy declaration */
    LV_TRUST_ANCHOR_KEY = 2,             /* key reference; verification is the policy owner's job */
    LV_TRUST_ANCHOR_IMAGE_SOURCE = 3,    /* operator-selected image source/commit */
    LV_TRUST_ANCHOR_OTHER = 4
} lv_trust_anchor_kind;

enum {
    LV_TRUST_ANCHOR_FLAG_NONE = 0,
    LV_TRUST_ANCHOR_FLAG_DEV_LOCAL = 1u << 0, /* explicit local/dev anchor; not a release trust claim */
    LV_TRUST_ANCHOR_FLAG_RESERVED_MASK = ~1u
};

/* Explicit operator/deployment trust anchor. anchor_id/operator_id are
 * required and bounded; key_ref/policy_ref/scope are opaque declarations that
 * this layer never resolves. fingerprint is optional (SHA-256 of anchor
 * material/policy bytes) and is only compared for consistency, never used as
 * a proof. expires_at.seconds == 0 means no expiry (wall clock is for
 * deployment/audit only, never a runtime lease decision). */
typedef struct lv_trust_anchor {
    uint32_t struct_size;
    uint32_t kind;    /* lv_trust_anchor_kind */
    uint32_t flags;   /* LV_TRUST_ANCHOR_FLAG_* */
    uint32_t reserved;
    const char *anchor_id;   /* required, non-empty, <= LVMPS_TRUST_ANCHOR_ID_MAX */
    const char *operator_id; /* required, non-empty, <= max */
    const char *key_ref;     /* optional opaque key reference; never resolved */
    const char *policy_ref;  /* optional opaque policy document reference */
    const char *scope;       /* optional scope text (realm/commits/components) */
    lv_digest fingerprint;   /* optional SHA-256; checked only when has_fingerprint */
    uint32_t has_fingerprint;
    uint32_t reserved2;
    lv_wall_time declared_at;
    lv_wall_time expires_at; /* seconds == 0 -> none */
    lv_evidence evidence;    /* operator declaration evidence; borrowed */
} lv_trust_anchor;

/* Validate anchor shape/completeness. Does not resolve keys, verify
 * signatures or decide trust. Returns LV_OK or LV_E_INTERNAL (args) /
 * LV_E_TYPE_MISMATCH + MISSING_COVERAGE (deploy.trust_anchor / deploy.operator). */
lv_err lvmps_trust_anchor_validate(const lv_trust_anchor *anchor, lv_diag *diag);

/* ------------------------------------------------- trust and isolation axes */

/* Declared trust class. It is set by the operator/deployment policy; it is
 * never inferred from mode, language, name, origin or signatures. */
typedef enum lv_trust_class {
    LV_TRUST_CLASS_NONE = 0,
    LV_TRUST_CLASS_TRUSTED_HOST = 1, /* operator-declared host-trusted; same-process allowed */
    LV_TRUST_CLASS_UNTRUSTED = 2     /* untrusted native/Python; isolation + min OS perms + enforced resource entry required */
} lv_trust_class;

/* Isolation form. A host-trusted component may run in-process; untrusted
 * native/Python code must use an independent or isolated process. A managed
 * (batch) process is not sufficient for untrusted code. */
typedef enum lv_isolation_form {
    LV_ISOLATION_SAME_PROCESS = 1,        /* host-trusted plugins only */
    LV_ISOLATION_MANAGED_PROCESS = 2,     /* batch worker; not for untrusted code */
    LV_ISOLATION_INDEPENDENT_PROCESS = 3, /* separate process + min OS permissions + enforced resource entry */
    LV_ISOLATION_ISOLATED_PROCESS = 4     /* independent + OS sandbox (seccomp/namespaces/cgroup/RO, as available) */
} lv_isolation_form;

/* Component language. Language is not a trust or exemption axis: every
 * language still needs its deployment declaration, isolation and the same
 * type/ownership/constraint/gate checks. */
typedef enum lv_component_language {
    LV_COMPONENT_LANG_C = 1,      /* C direct plugin / kernel material */
    LV_COMPONENT_LANG_PYTHON = 2, /* CPython bridge */
    LV_COMPONENT_LANG_OTHER = 3
} lv_component_language;

/* Who verifies the detached release signature. The lower layer never does. */
typedef enum lv_signature_policy {
    LV_SIGNATURE_POLICY_NONE = 0,              /* dev/unsigned; no release verification claim */
    LV_SIGNATURE_POLICY_DEPLOYMENT_VERIFY = 1, /* deployment verifies before admission */
    LV_SIGNATURE_POLICY_OPERATOR_VERIFY = 2,   /* operator verifies before admission */
    LV_SIGNATURE_POLICY_USER_POLICY = 3        /* user policy verifies; kernel not responsible */
} lv_signature_policy;

/* Failure behavior when a trust/isolation requirement is not met. Untrusted
 * code is always REFUSE_LOAD; the only alternative is an explicit policy for
 * host-trusted components and never lowers isolation silently. */
typedef enum lv_deployment_failure_policy {
    LV_DEPLOY_FAILURE_REFUSE_LOAD = 1,          /* default: refuse loading */
    LV_DEPLOY_FAILURE_ALLOW_TRUSTED_DECLARED = 2 /* host-trusted only; risk is the policy owner's */
} lv_deployment_failure_policy;

/* OS permission controls (declaration and applied state use the same bits). */
enum {
    LV_OS_PERM_FLAG_NONE = 0,
    LV_OS_PERM_FLAG_NO_NEW_PRIVS = 1u << 0,
    LV_OS_PERM_FLAG_DROP_CAPS = 1u << 1,
    LV_OS_PERM_FLAG_SECCOMP = 1u << 2,
    LV_OS_PERM_FLAG_READ_ONLY_ROOT = 1u << 3,
    LV_OS_PERM_FLAG_NO_NETWORK = 1u << 4,
    LV_OS_PERM_FLAG_RESERVED_MASK = ~0x1Fu
};

enum {
    LV_OS_NAMESPACE_NONE = 0,
    LV_OS_NAMESPACE_USER = 1u << 0,
    LV_OS_NAMESPACE_PID = 1u << 1,
    LV_OS_NAMESPACE_NET = 1u << 2,
    LV_OS_NAMESPACE_MOUNT = 1u << 3,
    LV_OS_NAMESPACE_IPC = 1u << 4,
    LV_OS_NAMESPACE_UTS = 1u << 5,
    LV_OS_NAMESPACE_MASK = 0x3Fu
};

/* Minimal OS permission profile declared for a component. uid/gid are
 * required (>= 0); euid/egid < 0 means "same as uid/gid". capability_mask
 * lists kept capabilities (0 = none). seccomp_profile_ref is required when
 * LV_OS_PERM_FLAG_SECCOMP is set. read_only_paths/ref is optional text. */
typedef struct lv_os_permission_profile {
    uint32_t struct_size;
    uint32_t flags; /* LV_OS_PERM_FLAG_* */
    int64_t uid;
    int64_t gid;
    int64_t euid;
    int64_t egid;
    uint64_t capability_mask;
    const char *seccomp_profile_ref;
    lv_digest seccomp_profile_digest;
    uint32_t has_seccomp_digest;
    uint32_t namespace_mask; /* LV_OS_NAMESPACE_* */
    const char *read_only_paths;
    lv_evidence evidence;
    uint64_t reserved;
} lv_os_permission_profile;

/* Resource entry kinds. A resource entry is the owner's ACTUAL enforced
 * resource admission (cgroup/rlimit/fd table or equivalent), not merely a
 * declared limit. ENFORCED_BY_OWNER is required for untrusted code. */
typedef enum lv_resource_entry_kind {
    LV_RESOURCE_ENTRY_CGROUP_CPU = 1,
    LV_RESOURCE_ENTRY_CGROUP_MEMORY = 2,
    LV_RESOURCE_ENTRY_CGROUP_PIDS = 3,
    LV_RESOURCE_ENTRY_CGROUP_IO = 4,
    LV_RESOURCE_ENTRY_RLIMIT = 5,
    LV_RESOURCE_ENTRY_FD_TABLE = 6,
    LV_RESOURCE_ENTRY_OTHER = 7
} lv_resource_entry_kind;

enum {
    LV_RESOURCE_ENTRY_FLAG_NONE = 0,
    LV_RESOURCE_ENTRY_FLAG_REQUIRED = 1u << 0,       /* mandatory for this deployment */
    LV_RESOURCE_ENTRY_FLAG_ENFORCED_BY_OWNER = 1u << 1, /* actually enforced (not observed) */
    LV_RESOURCE_ENTRY_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_resource_entry_decl {
    uint32_t struct_size;
    uint32_t kind;  /* lv_resource_entry_kind */
    uint32_t flags; /* LV_RESOURCE_ENTRY_FLAG_* */
    uint32_t reserved;
    const char *entry_ref; /* required; e.g. cgroup path/controller or rlimit name */
    uint64_t limit_value;  /* required; 0 may mean explicit deny for some kinds */
    uint32_t unit;         /* implementation-defined unit id; 0 = unspecified */
    uint32_t reserved2;
    lv_evidence evidence;  /* baseline/evidence; actual enforcement is in lv_isolation_applied */
} lv_resource_entry_decl;

/* External dependency declaration (MPS-18). Declares dependencies assumed by
 * the deployment (OS isolation/clock, storage medium, structure repo, language
 * runtime, CIC, git, signing/release, ...). assumed/realized/violated is a
 * declaration state; the deployment policy owner maintains it. */
typedef enum lv_external_dep_kind {
    LV_EXTERNAL_DEP_LINUX_ISOLATION = 1,
    LV_EXTERNAL_DEP_CLOCK = 2,
    LV_EXTERNAL_DEP_STORAGE_MEDIUM = 3,
    LV_EXTERNAL_DEP_STRUCTURE_REPO = 4,
    LV_EXTERNAL_DEP_LANGUAGE_RUNTIME = 5,
    LV_EXTERNAL_DEP_CIC_KERNEL = 6,
    LV_EXTERNAL_DEP_GIT = 7,
    LV_EXTERNAL_DEP_SIGNING_RELEASE = 8,
    LV_EXTERNAL_DEP_OTHER = 9
} lv_external_dep_kind;

typedef enum lv_external_dep_status {
    LV_EXTERNAL_DEP_ASSUMED = 1,
    LV_EXTERNAL_DEP_REALIZED = 2,
    LV_EXTERNAL_DEP_VIOLATED = 3
} lv_external_dep_status;

typedef struct lv_external_dependency_decl {
    uint32_t struct_size;
    uint32_t kind;   /* lv_external_dep_kind */
    uint32_t status; /* lv_external_dep_status */
    uint32_t flags;  /* must be 0 */
    const char *identity;     /* required; canonical dependency identity */
    const char *version;      /* required for runtime/kernel/git; bounded */
    const char *contract_ref; /* reference to the dependency contract */
    const char *evidence_ref; /* evidence location for the stated status */
} lv_external_dependency_decl;

/* ----------------------------------------------------- deployment record */

enum {
    LV_DEPLOY_FLAG_NONE = 0,
    LV_DEPLOY_FLAG_DEV_UNSIGNED = 1u << 0,   /* dev image: forced unsigned */
    LV_DEPLOY_FLAG_RELEASE_SIGNED = 1u << 1, /* release image: detached signature reference present */
    LV_DEPLOY_FLAG_SIGNATURE_POLICY_CLAIMED = 1u << 2, /* policy owner claims verification; kernel does NOT verify; evidence required */
    LV_DEPLOY_FLAG_RESERVED_MASK = ~7u
};

/* Deployment declaration. All pointers are borrowed for the call that
 * validates/checks the record. The record is NOT authority by itself: the
 * operator anchor (passed separately to lvmps_deployment_check) must match
 * trust_anchor_ref and the policy owner is responsible for any verification
 * claim. mode_axis is recorded separately from trust_class/isolation_form and
 * is never used to derive either; there is no flag that expresses "trusted
 * because unrestricted" or "isolated because restricted".
 *
 * Required fields: deployment_id, operator_id, trust_anchor_ref, image_commit,
 * artifacts (non-empty), mode_axis (valid lv_mode), trust_class,
 * isolation_form, language, signature_policy, failure_policy, image_manifest_root
 * (for release images), signature_ref (for release-signed declarations),
 * bridge_ref (for Python/OTHER languages), failure_conditions,
 * verification_responsibility, os_permissions (for INDEPENDENT/ISOLATED forms),
 * resource_entries (for untrusted classes; ENFORCED_BY_OWNER), evidence
 * (non-empty declaration evidence). */
typedef struct lv_deployment_record {
    uint32_t struct_size;
    uint32_t flags; /* LV_DEPLOY_FLAG_* */
    const char *deployment_id; /* required, non-empty, <= LVMPS_DEPLOYMENT_ID_MAX */
    const char *operator_id;   /* required, non-empty */
    const char *trust_anchor_ref; /* required; matches the operator anchor id */
    lv_digest trust_anchor_fingerprint; /* optional; must match anchor when has_* */
    uint32_t has_trust_anchor_fingerprint;
    uint32_t mode_axis;        /* lv_mode; declared constraint-mode axis (independent) */
    uint32_t trust_class;      /* lv_trust_class */
    uint32_t isolation_form;   /* lv_isolation_form */
    uint32_t language;         /* lv_component_language */
    uint32_t signature_policy; /* lv_signature_policy */
    uint32_t failure_policy;   /* lv_deployment_failure_policy */
    const char *image_commit;  /* required; pinned ProgramImage commit */
    const lv_artifact *artifacts; /* required; non-empty; image artifact set */
    uint32_t artifact_count;
    uint32_t reserved;
    const char *image_manifest_root; /* required for release; canonical manifest content digest hex */
    const char *signature_ref;       /* required for release-signed declarations; opaque, never trusted by presence */
    const char *bridge_ref;          /* required for non-C languages (e.g. bridge_python version) */
    const char *failure_conditions;  /* required; explicit refusal/allow conditions */
    const char *verification_responsibility; /* required; who verifies signature/trust anchor */
    const lv_os_permission_profile *os_permissions; /* required for INDEPENDENT/ISOLATED forms */
    const lv_resource_entry_decl *resource_entries; /* required for untrusted; actual enforcement required */
    uint32_t resource_entry_count;
    uint32_t reserved2;
    const lv_external_dependency_decl *external_deps;
    uint32_t external_dep_count;
    uint32_t reserved3;
    lv_evidence verification_evidence; /* policy owner's verification evidence; kernel does not verify it */
    lv_evidence evidence;              /* operator/deployment declaration evidence */
} lv_deployment_record;

/* Derived minimum requirements for a deployment record. */
enum {
    LV_DEPLOY_REQ_FLAG_NONE = 0,
    LV_DEPLOY_REQ_FLAG_REQUIRE_ACTUAL_ENFORCEMENT = 1u << 0,
    LV_DEPLOY_REQ_FLAG_RESERVED_MASK = ~1u
};

typedef struct lv_deployment_requirements {
    uint32_t struct_size;
    uint32_t flags;                    /* LV_DEPLOY_REQ_FLAG_* */
    uint32_t trust_class;
    uint32_t min_isolation_form;       /* trusted -> SAME_PROCESS; untrusted -> INDEPENDENT_PROCESS */
    uint32_t required_os_flags;        /* minimum OS controls for untrusted/isolated */
    uint32_t required_namespace_mask;
    uint32_t required_resource_entries;/* >= 1 for untrusted */
    uint32_t require_actual_enforcement; /* 1 for untrusted: observation-only does not satisfy */
    uint32_t require_signature_evidence; /* 1 when the signature policy requires verification */
    uint32_t reserved;
} lv_deployment_requirements;

/* Host-reported actual isolation state after applying the controls. The host
 * fills this from what the OS actually enforced (not from the declaration).
 * applied_* fields must be a subset of the declared/required controls;
 * observed_only=1 or flags without VERIFIED means the requirement was not
 * actually enforced. evidence is supporting observation/attestation and is
 * never authority by itself. */
enum {
    LV_ISOLATION_APPLIED_FLAG_NONE = 0,
    LV_ISOLATION_APPLIED_FLAG_VERIFIED = 1u << 0,    /* host verified the applied state */
    LV_ISOLATION_APPLIED_FLAG_OS_ATTESTED = 1u << 1, /* OS/attestation evidence available */
    LV_ISOLATION_APPLIED_FLAG_RESERVED_MASK = ~3u
};

typedef struct lv_isolation_applied {
    uint32_t struct_size;
    uint32_t flags;                  /* LV_ISOLATION_APPLIED_FLAG_* */
    uint32_t form;                   /* lv_isolation_form actually applied */
    uint32_t trust_class;            /* as declared at admission */
    uint32_t applied_os_flags;       /* OS controls actually enforced (subset of LV_OS_PERM_*) */
    uint32_t applied_namespace_mask; /* namespaces actually applied */
    uint64_t capability_mask;        /* capabilities actually kept */
    uint32_t applied_resource_entries; /* count of resource entries actually enforced */
    uint32_t observed_only;          /* 1 if any required control is observation-only */
    uint32_t seccomp_enforced;       /* 1 iff a seccomp filter is actually active */
    uint32_t no_new_privs_enforced;  /* 1 iff no_new_privs is actually set */
    const char *seccomp_profile_ref;
    lv_digest seccomp_profile_digest;
    uint32_t has_seccomp_digest;
    uint32_t reserved;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_isolation_applied;

/* Admission decision. ADMIT/REFUSE is produced for every well-formed call;
 * the decision is never inferred from mode/language/origin/signature. The
 * lower-layer fields are always 0: the kernel did not verify a signature and
 * did not infer trust from mode, signature, language or origin. Refusal is
 * the default for any unmet requirement; there is no "allow" outcome for
 * untrusted code. */
typedef enum lv_deployment_decision_kind {
    LV_DEPLOY_DECISION_NONE = 0,
    LV_DEPLOY_DECISION_ADMIT = 1,
    LV_DEPLOY_DECISION_REFUSE = 2
} lv_deployment_decision_kind;

enum {
    LV_DEPLOY_DECISION_FLAG_NONE = 0,
    LV_DEPLOY_DECISION_FLAG_REFUSED = 1u << 0,
    LV_DEPLOY_DECISION_FLAG_ISOLATION_UNAVAILABLE = 1u << 1,
    LV_DEPLOY_DECISION_FLAG_SIGNATURE_UNVERIFIED_BY_LOWER = 1u << 2, /* always set: kernel never verifies */
    LV_DEPLOY_DECISION_FLAG_RESERVED_MASK = ~7u
};

/* Refusal bitmask. One or more bits explain a REFUSE decision. */
enum {
    LV_DEPLOY_REFUSE_NONE = 0,
    LV_DEPLOY_REFUSE_ARGS = 1u << 0,
    LV_DEPLOY_REFUSE_TRUST_ANCHOR = 1u << 1,
    LV_DEPLOY_REFUSE_TRUST_ANCHOR_MISMATCH = 1u << 2,
    LV_DEPLOY_REFUSE_OPERATOR = 1u << 3,
    LV_DEPLOY_REFUSE_IMAGE = 1u << 4,
    LV_DEPLOY_REFUSE_ARTIFACTS = 1u << 5,
    LV_DEPLOY_REFUSE_MODE_AXIS = 1u << 6,
    LV_DEPLOY_REFUSE_TRUST_CLASS = 1u << 7,
    LV_DEPLOY_REFUSE_ISOLATION_FORM = 1u << 8,
    LV_DEPLOY_REFUSE_ISOLATION_REQUIRED = 1u << 9,
    LV_DEPLOY_REFUSE_OS_PERMISSIONS = 1u << 10,
    LV_DEPLOY_REFUSE_RESOURCE_ENTRY = 1u << 11,
    LV_DEPLOY_REFUSE_RESOURCE_NOT_ENFORCED = 1u << 12,
    LV_DEPLOY_REFUSE_OBSERVATION_ONLY = 1u << 13,
    LV_DEPLOY_REFUSE_SIGNATURE = 1u << 14,
    LV_DEPLOY_REFUSE_BRIDGE = 1u << 15,
    LV_DEPLOY_REFUSE_FAILURE_POLICY = 1u << 16,
    LV_DEPLOY_REFUSE_EXTERNAL_DEP = 1u << 17,
    LV_DEPLOY_REFUSE_EVIDENCE = 1u << 18,
    LV_DEPLOY_REFUSE_MODE_TRUST_CONFLATION = 1u << 19,
    LV_DEPLOY_REFUSE_UNSATISFIABLE = 1u << 20,
    LV_DEPLOY_REFUSE_RESERVED_MASK = ~0x1FFFFFu
};

typedef struct lv_deployment_decision {
    uint32_t struct_size;
    uint32_t decision;     /* lv_deployment_decision_kind */
    uint32_t flags;        /* LV_DEPLOY_DECISION_FLAG_* */
    uint32_t refusal_mask; /* LV_DEPLOY_REFUSE_* bits */
    lv_err status;         /* mapped status for REFUSE; LV_OK for ADMIT */
    lv_reason reason;      /* mapped reason for REFUSE; NONE for ADMIT */
    uint32_t lower_layer_signature_verified; /* always 0 */
    uint32_t trust_inferred_from_mode;       /* always 0 */
    uint32_t trust_inferred_from_signature;  /* always 0 */
    uint32_t trust_inferred_from_language;   /* always 0 */
    uint32_t trust_inferred_from_origin;     /* always 0 */
    uint32_t reserved;
    const char *detail;    /* stable token of the first refusal, or NULL on ADMIT */
    lv_diag diag;
    uint64_t reserved2;
} lv_deployment_decision;

/* Validate record shape/completeness and declaration consistency. Does not
 * resolve anchors, verify signatures, check actual OS controls or decide
 * admission. Returns LV_OK or LV_E_INTERNAL (args) / LV_E_TYPE_MISMATCH
 * (MISSING_COVERAGE; deploy.<field>) for incomplete/inconsistent records.
 * A declaration of an untrusted component in a same/managed process is
 * structurally valid here; lvmps_deployment_check refuses it
 * (deploy.isolation_required). Trust is never derived from mode_axis here. */
lv_err lvmps_deployment_validate(const lv_deployment_record *record,
                                 lv_diag *diag);

/* Derive minimum requirements from a validated record. Returns LV_OK or
 * LV_E_INTERNAL (args) / LV_E_TYPE_MISMATCH (invalid record). */
lv_err lvmps_deployment_requirements(const lv_deployment_record *record,
                                     lv_deployment_requirements *out,
                                     lv_diag *diag);

/* Decide admission from the declaration, the operator's trust anchor and the
 * host-reported actual isolation. operator_anchor is required and supplied by
 * the operator/deployment; the candidate's own record/anchor is not authority
 * (a record whose trust_anchor_ref/fingerprint does not match the operator
 * anchor is refused: deploy.trust_anchor_mismatch). actual is required for
 * untrusted/independent/isolated forms; its applied controls must satisfy the
 * derived requirements (untrusted: min isolation form, required OS flags,
 * enforced resource entries, no observation-only). Returns LV_OK whenever a
 * decision was produced (ADMIT or REFUSE); argument errors -> LV_E_INTERNAL.
 * Callers MUST refuse loading on REFUSE. Refusal of an untrusted component
 * declared in a same/managed process reports isolation_required; if such a
 * declaration also offers an UNRESTRICTED mode_axis in place of isolation,
 * mode_trust_conflation is additionally set. mode_axis is otherwise ignored
 * for trust/isolation requirements. */
lv_err lvmps_deployment_check(const lv_deployment_record *record,
                              const lv_trust_anchor *operator_anchor,
                              const lv_isolation_applied *actual,
                              lv_deployment_decision *out,
                              lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_TRUST_H */

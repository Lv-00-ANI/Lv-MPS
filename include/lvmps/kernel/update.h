/* lv-MPS v1.11 public contract: kernel update / bootstrap (kplug.boot_update).
 *
 * Layer: kernel (kernel plugin kplug.boot_update; provider exports
 * LVMPS_UPDATE_OPS_SYMBOL; consumed by Stage-0/host and the kernel update
 * path). Maturity: M6c contract (pending lead freeze). Not part of the user
 * plugin ABI.
 *
 * D13 v1.11 5.3/5.6/10.6/12.5/18.2 and P-013 D1/D5/D6; MPS-19/31/49.
 *
 * M0 boot.h selects/verifies a trusted image, loads initial material and
 * commits an A0-only boot attempt. M6c kplug.boot_update adds the kernel
 * update/bootstrap contract on top of that:
 *
 *   1. CANDIDATE STAGING. A candidate kernel material set (new kernel
 *      authorization plugin, base types/base checkers, meta-protocol/loader,
 *      other kernel C plugins, kernel image/artifacts) is staged in an
 *      isolated staging location. Before the commit point it is NOT active:
 *      its new rules are not used by the live system and it cannot accept
 *      business calls.
 *   2. A0-A3 CHECKS UNDER OLD/CURRENT RULES.
 *        A0 loadable: image format, ABI/codec/type-schema, artifact digests,
 *           symbols/entries/metadata, dependency and fixed-point mechanism
 *           support, no destructive change, plus deployment/trust-isolation
 *           admission of the candidate (trust.h; bootstrap never presumes the
 *           candidate trusted).
 *        A1 self-check runnable: the candidate is started for self-check in
 *           isolated staging under a bounded budget (fixed point, initial
 *           material, type/checker root, required kernel components). Failure
 *           or budget exhaustion -> no commit. The candidate's own new rules
 *           must not validate or approve its own installation.
 *        A2 product satisfies old rules: the old/current rule generation
 *           pre-declares the checkable A2 contract (manifest/declaration
 *           shape and versions, type/protocol/mode compatibility, resource
 *           budgets, behavior contract/observation surface, install location
 *           and permission requirements). The candidate product is verified
 *           against that contract by the old rules. Missing, mismatched or
 *           undecidable items are rejected; candidate-supplied claims are
 *           inputs to verification, never authority.
 *        A3 not a byte-copy: candidate and old product are compared on the
 *           old-rule-declared allowed observation surfaces. A byte-identical
 *           product fails; a difference only in version strings/metadata
 *           fails; a substantive difference on a declared substantive surface
 *           (with the old product reference verified) passes. Version strings
 *           do not constitute substantive difference. A legal control and a
 *           single-point mutation are test evidence, not candidate choices.
 *   3. NO SELF-APPROVAL. The validating rule reference and kernel
 *      authorization reference are captured from the ACTIVE generation (or
 *      the trusted initial root at first bootstrap) before staging and are
 *      never taken from the candidate. Candidate's new rule refs are inputs
 *      only. Supplying the candidate's new rules as the validating rules,
 *      installing candidate rules before commit, or grounding approval on the
 *      candidate's own new kernel auth/base checkers is rejected
 *      (update.self_approval / update.candidate_rules_active).
 *   4. COMPATIBILITY BOOTSTRAP (MPS-31). Any compatible source version may
 *      bootstrap to a compatible target version (no adjacent-version chain is
 *      required). Compatibility is decided from actual dependencies: target
 *      required fixed-point mechanisms supported by the current bottom, no
 *      destructive semantic change, ABI/codec/image-format/type-schema and
 *      type/protocol-mode compatibility, and verifiable required
 *      capabilities/manifests/compat declaration. Version numbers/distance are
 *      informational only and never decide. Incompatible targets are rejected
 *      or require an explicit migration plan; undecidable is rejected.
 *   5. COMMIT, OLD-GENERATION RETENTION, ROLLBACK. The commit point atomically
 *      publishes a new generation (new image + new rules effective) and
 *      retains the old generation. Before commit, failure/abort leaves the old
 *      generation active and the candidate never active. After commit, abort is
 *      rejected; rollback/forward-commit creates a NEW commit (reverse commit)
 *      and a new generation - history is never rewritten. The old generation
 *      is retained until the new generation can serve independently and its
 *      responsibilities are complete; release of the old generation requires
 *      that proof. Two active roots/generations are forbidden at every point.
 *      A commit whose result is unknown (crash/IO uncertainty) is queried; it
 *      is never reported as success and never runs rollback and forward-commit
 *      at the same time.
 *   6. EVIDENCE. Each round records image/artifacts, old/current rules and
 *      kernel-authorization references, A0-A3 inputs/results/evidence, the
 *      commit point, environment, and failure/withdraw reason.
 *
 * Integration:
 *   - boot.h/image.h: A0/A1 use the M0 ProgramImage/boot-attempt and
 *     boot-A0 rules; A0-A3 bits are LV_BOOT_CHECK_A0..A3 and lv_boot_attempt
 *     carries rules_ref/kernel_auth_ref/old_image_commit/evidence. M0 boot
 *     behavior is unchanged; kplug.boot_update orchestrates A1-A3 and
 *     generations.
 *   - artifact.h: image artifacts/release are verified through lv_artifact_ops
 *     (verify_image_artifacts / verify_release); the kernel still never
 *     verifies signatures (trust.h records the policy owner's responsibility).
 *   - store.h: attempt/generation/evidence records and control of the rule
 *     binding are persisted at the required durability; an unknown durable
 *     write is not success. git commits/rollbacks use kernel/git.h through the
 *     kernel repo path (history only grows).
 *   - binding.h/auth.h: old/current kernel authorization is the active
 *     KERNEL_COMPONENT AUTH_BINDING; only the kernel path may replace kernel
 *     material. Candidate kernel auth/base types/checkers are installed by the
 *     commit and must not be used to validate themselves.
 *   - retire.h: old-generation kernel material (kernel auth provider, base
 *     types/base checkers) that still has live retire holds is never retired
 *     or unloaded by an update; live holds block release
 *     (update.old_refs_live). Retire/tombstone semantics stay in retire.h and
 *     the type/auth hosts; update does not bypass them.
 *   - initial.h: kplug.boot_update is the reserved LV_INIT_BOOT_UPDATE
 *     catalogue entry (not part of the M1 required startup group). An M6c
 *     startup may load boot_update after the required initial root.
 *   - protocol.h: install_meta REPLACE takes A0-A3 bits/evidence produced here
 *     by old/current rules and kernel authorization; the candidate cannot
 *     publish itself. Control generation and meta-process rebuild are
 *     process.h; update does not move business in-flight work.
 *   - trust.h: the candidate's deployment record is validated and checked
 *     against the operator trust anchor; untrusted candidates need actual
 *     isolation; dev/release signature rules and verification responsibility
 *     are recorded, never inferred.
 *
 * A2 contract pinning (P-013 candidate): the A2 contract is the old/current
 * rule generation's pre-declared list of checkable items using the kinds
 * below: MANIFEST (declaration/manifest schema and versions), TYPE_PROTOCOL
 * (type/protocol/mode compatibility), BUDGET (resource budgets), BEHAVIOR
 * (behavior contract/observation surface), INSTALL (install location and
 * permission requirements), CUSTOM (old-rule-defined extra check). Each item
 * has a stable item_id, required bit, expectation and optional expected
 * reference/digest. The candidate product supplies, per item, an actual
 * reference/digest, declared budget/permissions/observation reference. The old
 * rules verify and any missing/mismatched/undecidable required item rejects A2.
 *
 * Canonical hash inputs (little-endian, no padding; str = u32 len + bytes;
 * digest = 40-byte lv_digest; FNV-1a 64 as in common.h, traceability/integrity
 * only, not a security primitive):
 *   A2 contract_hash = FNV1a64( u32 item_count ||
 *     for each item sorted ascending by item_id bytes:
 *       u32 kind || u32 required || str item_id || str expectation ||
 *       str expected_ref || u32 has_expected_digest ||
 *       (digest if has_expected_digest) )
 *   artifact_set_digest (product and generation) = FNV1a64( u32 count ||
 *     for each (name, SHA-256 digest) sorted ascending by name bytes:
 *       str name || digest )
 *   takeover_list_digest (process.h) = FNV1a64 over the complete takeover
 *     list sorted by cell id: (realm, instance, generation, instance_generation,
 *     execution_generation, image_commit, process pid/start_time/boot_generation);
 *     the persistent registration codec is implementation-versioned.
 *   Other rule/hash fields (rules_content_hash, declaration_digest) are FNV-1a
 *   64 of the canonical declaration bytes defined by that declaration's codec
 *   version; their format is recorded in the update evidence.
 *
 * M10 C4 additive contract (API version 2): A1 is REAL candidate execution.
 *   - lv_update_a1_request is extended (appended) with a required
 *     lv_update_a1_exec_context: real kernel plugin loader, real CellCore +
 *     handle table + gate + fault log, a host isolation executor (launch/stop)
 *     and the deployment/staging isolation context. A1 launches the staged
 *     candidate in an isolated candidate execution domain (Cell), loads the
 *     candidate entry plugin through the real loader under the old/current
 *     gate and rules, runs the bounded self-check, and stops/cleans the
 *     candidate. It must never install candidate rules in the live system:
 *     candidate_rules_active is 0 throughout and in the result.
 *   - A legacy request without an execution context (old struct_size or
 *     exec == NULL) is NOT a pass: check_a1 fails closed with
 *     LV_E_NOT_READY / LV_REASON_NOT_READY (update.a1) and
 *     result.a1_state == LV_UPDATE_A1_EXEC_NOT_STARTED. Staged structural
 *     self-check/metering alone is never A1 evidence.
 *   - Budgets budget_steps/budget_bytes/budget_depth remain non-zero and
 *     bounded: the real execution is metered; exceeding any budget stops and
 *     cleans the candidate, records the used budget, and fails with
 *     LV_E_NOT_READY / LV_REASON_BUDGET_EXHAUSTED (update.a1_budget).
 *   - Failure, refusal, unknown launch result or budget exhaustion never
 *     commits and never changes the active generation/rules: the old
 *     generation remains active with candidate_rules_active=0. Cleanup
 *     (exec->stop) is attempted for every successful launch; if cleanup fails
 *     the result records a1_cleanup_done=0 and the residual responsibility is
 *     kept (detail update.a1), never silently dropped and never reported as a
 *     pass.
 *   - The result (lv_update_check_result, appended fields) records whether the
 *     candidate actually started (a1_started/launch_id/cell/load_id), the
 *     actual applied isolation form, the state (passed/failed/budget/refused/
 *     unknown/stopped), plugins loaded, real budget used (steps/bytes/depth)
 *     and elapsed time, plus the existing first_failure/detail/diag/reason.
 *     LV_OK from check_a1 iff passed==1 and a1_state==PASSED and
 *     a1_started==1; a result that claims pass without a real launch is
 *     invalid and treated as fail closed.
 *   - The executor launch must perform the same deployment/operator-anchor/
 *     trust/isolation admission as the trust.h contract (REFUSE -> no launch,
 *     a1_state REFUSED, LV_E_OUT_OF_SCOPE / MODE_VIOLATION or MISSING_COVERAGE
 *     with update.deployment_refused); it never downgrades isolation.
 *   - No new lv_err/lv_reason is introduced; new detail strings are not needed
 *     (existing update.a1 / update.a1_budget / update.deployment_refused are
 *     reused). A1 failure detail remains update.a1; budget detail
 *     update.a1_budget.
 *
 * State machine:
 *   IDLE -> STAGED -> CHECKING -> CHECKED -> COMMITTING -> COMMITTED
 *   STAGED/CHECKING/CHECKED -> ABORTED (pre-commit; old remains active)
 *   STAGED/CHECKING/CHECKED -> REJECTED (A0-A3/compat failed)
 *   STAGING/CHECKING/COMMITTING -> FAILED (staging/commit failure; old
 *                                      remains active; no partial activation)
 *   COMMITTED -> ROLLED_BACK (a reverse commit created a new generation;
 *                             not an in-place rollback of history)
 *   Checks must run in order A0 -> A1 -> A2 -> A3 (compat may run before or
 *   with A0); all four bits must pass before commit. A3 is evaluated under the
 *   old/current rules.
 *
 * Error mapping (closed lv_err/lv_reason set; stable detail tokens):
 *   bad args / struct_size / flags / reserved / bounds       -> LV_E_INTERNAL
 *                                                               (update.args)
 *   attempt/generation/rule state mismatch (CAS/phase)       -> LV_E_CONSTRAINT_CHANGED/
 *                                                               BINDING_STALE or
 *                                                               LV_E_NOT_READY
 *                                                               (update.stage,
 *                                                                update.commit,
 *                                                                update.abort_after_commit)
 *   old/current rules or kernel auth missing, stale or
 *     replaced before commit                                 -> LV_E_NOT_READY/
 *                                                               AUTH_MISSING or
 *                                                               CONSTRAINT_CHANGED
 *                                                               (update.old_rules_missing,
 *                                                                update.old_rules_mismatch,
 *                                                                update.old_kernel_auth_missing,
 *                                                                update.old_kernel_auth_mismatch)
 *   candidate new rules used as validating rules / candidate
 *     rules already active before commit                     -> LV_E_OUT_OF_SCOPE/
 *                                                               OWNER_MISMATCH
 *                                                               (update.self_approval,
 *                                                                update.candidate_rules_active)
 *   candidate deployment/trust/isolation refused             -> LV_E_OUT_OF_SCOPE/
 *                                                               MODE_VIOLATION or
 *                                                               MISSING_COVERAGE
 *                                                               (update.deployment_refused;
 *                                                                deploy.* from trust.h)
 *   compatibility failure                                    -> LV_E_TYPE_MISMATCH/
 *                                                               VERSION_MISMATCH
 *                                                               (update.compat_abi,
 *                                                                update.compat_codec,
 *                                                                update.compat_image_format,
 *                                                                update.compat_type_schema,
 *                                                                update.compat_mechanism,
 *                                                                update.compat_capability,
 *                                                                update.compat_mode,
 *                                                                update.compat_manifest,
 *                                                                update.compat_undecidable)
 *   incompatible but an explicit migration plan exists       -> LV_OK decision
 *                                                               MIGRATION_REQUIRED (not
 *                                                               auto-executed)
 *   A0/A1/A2/A3 failure or budget exhausted                  -> LV_E_NOT_READY/
 *                                                               UNJUDGED or
 *                                                               OUT_OF_SCOPE or
 *                                                               BUDGET_EXHAUSTED
 *                                                               (update.a0, update.a1,
 *                                                                update.a1_budget,
 *                                                                update.a2, update.a2_item,
 *                                                                update.a2_missing,
 *                                                                update.a3, update.a3_copy,
 *                                                                update.a3_version_only,
 *                                                                update.a3_mismatch,
 *                                                                update.a3_undecidable)
 *   out-of-order check / missing prerequisite                -> LV_E_NOT_READY
 *                                                               (update.check_order)
 *   commit result unknown / IO uncertainty                   -> LV_E_NOT_READY/
 *                                                               UNKNOWN_OUTCOME
 *                                                               (update.commit_unknown;
 *                                                                query status; never
 *                                                                success, never two
 *                                                                active roots)
 *   abort after commit                                       -> LV_E_NOT_READY
 *                                                               (update.abort_after_commit;
 *                                                                use rollback/reverse
 *                                                                commit)
 *   rollback target not retained / CAS mismatch              -> LV_E_NOT_READY or
 *                                                               LV_E_CONSTRAINT_CHANGED
 *                                                               (update.rollback)
 *   old generation not releasable (not independent / duties
 *     incomplete / live retire holds on old kernel material) -> LV_E_NOT_READY
 *                                                               (update.old_release_blocked,
 *                                                                update.old_refs_live)
 *   durable record/binding persistence unavailable/unknown   -> LV_E_NOT_READY or
 *                                                               LV_E_OUT_OF_SCOPE/
 *                                                               MISSING_COVERAGE
 *                                                               (update.durability,
 *                                                                update.record_missing,
 *                                                                store.*, binding.*)
 *   attempt/generation/evidence unknown                     -> LV_E_STALE_HANDLE
 *                                                               (update.unknown)
 */
#ifndef LVMPS_KERNEL_UPDATE_H
#define LVMPS_KERNEL_UPDATE_H

#include <lvmps/common.h>
#include <lvmps/kernel/artifact.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/boot.h>
#include <lvmps/kernel/image.h>
#include <lvmps/kernel/initial.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>
#include <lvmps/kernel/trust.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_UPDATE_API_VERSION_V1 1u
#define LVMPS_UPDATE_API_VERSION 2u /* M10 C4: appended A1 execution context/result fields */
#define LVMPS_UPDATE_OPS_SYMBOL "lvmps_boot_update_ops_v1"
#define LVMPS_UPDATE_RECORD_FORMAT_V1 1u
#define LVMPS_UPDATE_MAX_A2_ITEMS 64u
#define LVMPS_UPDATE_MAX_A3_SURFACES 64u
#define LVMPS_UPDATE_MAX_COMPAT_MODES 64u
#define LVMPS_UPDATE_MAX_CAPABILITIES 64u
#define LVMPS_UPDATE_MAX_RETAINED 8u
#define LVMPS_UPDATE_MAX_EVIDENCE_ITEMS 64u
#define LVMPS_UPDATE_REF_MAX 256u
#define LVMPS_UPDATE_TEXT_MAX 1024u

/* Stable diag.detail tokens. */
#define LVMPS_UPDATE_DETAIL_ARGS "update.args"
#define LVMPS_UPDATE_DETAIL_CAPACITY "update.capacity"
#define LVMPS_UPDATE_DETAIL_STAGE "update.stage"
#define LVMPS_UPDATE_DETAIL_NOT_READY "update.not_ready"
#define LVMPS_UPDATE_DETAIL_OLD_RULES_MISSING "update.old_rules_missing"
#define LVMPS_UPDATE_DETAIL_OLD_RULES_MISMATCH "update.old_rules_mismatch"
#define LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISSING "update.old_kernel_auth_missing"
#define LVMPS_UPDATE_DETAIL_OLD_KERNEL_AUTH_MISMATCH "update.old_kernel_auth_mismatch"
#define LVMPS_UPDATE_DETAIL_SELF_APPROVAL "update.self_approval"
#define LVMPS_UPDATE_DETAIL_CANDIDATE_RULES_ACTIVE "update.candidate_rules_active"
#define LVMPS_UPDATE_DETAIL_DEPLOYMENT_REFUSED "update.deployment_refused"
#define LVMPS_UPDATE_DETAIL_COMPAT "update.compat"
#define LVMPS_UPDATE_DETAIL_COMPAT_ABI "update.compat_abi"
#define LVMPS_UPDATE_DETAIL_COMPAT_CODEC "update.compat_codec"
#define LVMPS_UPDATE_DETAIL_COMPAT_IMAGE_FORMAT "update.compat_image_format"
#define LVMPS_UPDATE_DETAIL_COMPAT_TYPE_SCHEMA "update.compat_type_schema"
#define LVMPS_UPDATE_DETAIL_COMPAT_MECHANISM "update.compat_mechanism"
#define LVMPS_UPDATE_DETAIL_COMPAT_CAPABILITY "update.compat_capability"
#define LVMPS_UPDATE_DETAIL_COMPAT_MODE "update.compat_mode"
#define LVMPS_UPDATE_DETAIL_COMPAT_MANIFEST "update.compat_manifest"
#define LVMPS_UPDATE_DETAIL_COMPAT_UNDECIDABLE "update.compat_undecidable"
#define LVMPS_UPDATE_DETAIL_A0 "update.a0"
#define LVMPS_UPDATE_DETAIL_A1 "update.a1"
#define LVMPS_UPDATE_DETAIL_A1_BUDGET "update.a1_budget"
#define LVMPS_UPDATE_DETAIL_A2 "update.a2"
#define LVMPS_UPDATE_DETAIL_A2_ITEM "update.a2_item"
#define LVMPS_UPDATE_DETAIL_A2_MISSING "update.a2_missing"
#define LVMPS_UPDATE_DETAIL_A3 "update.a3"
#define LVMPS_UPDATE_DETAIL_A3_COPY "update.a3_copy"
#define LVMPS_UPDATE_DETAIL_A3_VERSION_ONLY "update.a3_version_only"
#define LVMPS_UPDATE_DETAIL_A3_MISMATCH "update.a3_mismatch"
#define LVMPS_UPDATE_DETAIL_A3_UNDECIDABLE "update.a3_undecidable"
#define LVMPS_UPDATE_DETAIL_CHECK_ORDER "update.check_order"
#define LVMPS_UPDATE_DETAIL_COMMIT_DONE "update.commit_done"
#define LVMPS_UPDATE_DETAIL_ABORT_AFTER_COMMIT "update.abort_after_commit"
#define LVMPS_UPDATE_DETAIL_COMMIT_UNKNOWN "update.commit_unknown"
#define LVMPS_UPDATE_DETAIL_ROLLBACK "update.rollback"
#define LVMPS_UPDATE_DETAIL_OLD_RELEASE_BLOCKED "update.old_release_blocked"
#define LVMPS_UPDATE_DETAIL_OLD_REFS_LIVE "update.old_refs_live"
#define LVMPS_UPDATE_DETAIL_DURABILITY "update.durability"
#define LVMPS_UPDATE_DETAIL_RECORD_MISSING "update.record_missing"
#define LVMPS_UPDATE_DETAIL_UNKNOWN "update.unknown"

/* ---------------------------------------------------------------- states */

typedef enum lv_update_state {
    LV_UPDATE_IDLE = 0,
    LV_UPDATE_STAGED = 1,     /* candidate staged; not active; rules not effective */
    LV_UPDATE_CHECKING = 2,   /* A0-A3 in progress under old/current rules */
    LV_UPDATE_CHECKED = 3,    /* A0-A3 passed; ready to commit; still not active */
    LV_UPDATE_COMMITTING = 4, /* commit decision in progress; unknown must be queried */
    LV_UPDATE_COMMITTED = 5,  /* new generation active; old generation retained */
    LV_UPDATE_REJECTED = 6,   /* A0-A3/compat failed; old remains active */
    LV_UPDATE_FAILED = 7,     /* staging/self-check/commit failure; no partial activation */
    LV_UPDATE_ABORTED = 8,    /* withdrawn before commit; old remains active */
    LV_UPDATE_ROLLED_BACK = 9 /* reverse commit created a new generation; history kept */
} lv_update_state;

typedef enum lv_update_gen_state {
    LV_UPDATE_GEN_ACTIVE = 1,     /* unique active generation */
    LV_UPDATE_GEN_RETAINED = 2,   /* old generation retained while new serves */
    LV_UPDATE_GEN_RETIRED = 3,    /* released after new serves independently; history kept */
    LV_UPDATE_GEN_REJECTED = 4,   /* candidate rejected/not committed */
    LV_UPDATE_GEN_ABORTED = 5,    /* candidate withdrawn before commit */
    LV_UPDATE_GEN_FAILED = 6,     /* candidate failed; not active */
    LV_UPDATE_GEN_ROLLED_BACK = 7 /* generation replaced by a reverse commit; retained/retirable */
} lv_update_gen_state;

enum {
    LV_UPDATE_GEN_FLAG_NONE = 0,
    LV_UPDATE_GEN_FLAG_INITIAL_ROOT = 1u << 0,   /* trusted initial root (no prior generation) */
    LV_UPDATE_GEN_FLAG_ROLLBACK = 1u << 1,       /* created by a rollback/reverse commit */
    LV_UPDATE_GEN_FLAG_REVERSE_COMMIT = 1u << 2, /* git history only grows; new commit */
    LV_UPDATE_GEN_FLAG_OLD_RETAINED = 1u << 3,   /* previous generation retained */
    LV_UPDATE_GEN_FLAG_RULES_EFFECTIVE = 1u << 4,/* this generation's rules are effective */
    LV_UPDATE_GEN_FLAG_RESERVED_MASK = ~0x1Fu
};

/* Gate/kernel-authorization governance for an update operation. The update
 * path itself runs through the kernel gate under the kernel authorization
 * plugin; this record carries the admitted operation and evidence. */
typedef struct lv_update_governance {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_op_id op;    /* valid operation id */
    lv_cell_id actor; /* valid kernel/auth actor cell */
    uint64_t auth_version; /* non-zero */
    uint64_t control_gen;  /* current control generation (process.h) */
    lv_evidence evidence;
} lv_update_governance;

/* ------------------------------------------------------------- rule refs */

/* A rule set / kernel-authorization generation reference. For the VALIDATING
 * side this names the old/current rules and old/current kernel authorization
 * (captured from the active generation or trusted initial root); for the
 * CANDIDATE side it names what the candidate would install. Never use the
 * candidate's ref as the validating ref. kernel_auth_ref is the active
 * KERNEL_COMPONENT AUTH_BINDING reference/content hash; base types/checkers
 * hashes pin the old/current roots. */
typedef struct lv_update_rule_ref {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t rule_generation;       /* monotonic; non-zero */
    const char *image_commit;       /* image providing these rules; required */
    const char *rules_ref;          /* opaque rule declaration reference; required */
    uint64_t rules_content_hash;    /* FNV-1a 64 of the rule declaration; non-zero */
    uint64_t kernel_auth_ref;       /* kernel authorization reference; non-zero */
    uint64_t kernel_auth_binding_hash; /* AUTH_BINDING content_hash; non-zero */
    uint64_t kernel_auth_provider_version;
    uint64_t base_types_hash;       /* base types content hash; non-zero */
    uint64_t base_checkers_hash;    /* base checkers content hash; non-zero */
    uint64_t reserved;
} lv_update_rule_ref;

/* ---------------------------------------------------------------- A2 */

/* A2 contract item kinds (old/current rules pre-declare these BEFORE the
 * candidate is evaluated). */
typedef enum lv_update_a2_kind {
    LV_UPDATE_A2_NONE = 0,
    LV_UPDATE_A2_MANIFEST = 1,      /* declaration/manifest shape and versions */
    LV_UPDATE_A2_TYPE_PROTOCOL = 2, /* type/protocol/mode compatibility */
    LV_UPDATE_A2_BUDGET = 3,        /* resource budgets */
    LV_UPDATE_A2_BEHAVIOR = 4,      /* behavior contract / observation surface */
    LV_UPDATE_A2_INSTALL = 5,       /* install location and permission requirements */
    LV_UPDATE_A2_CUSTOM = 6         /* old-rule-defined extra check */
} lv_update_a2_kind;

typedef struct lv_update_a2_item {
    uint32_t struct_size;
    uint32_t kind;     /* lv_update_a2_kind */
    uint32_t required; /* 1 = candidate must satisfy; 0 = optional */
    uint32_t reserved;
    const char *item_id;     /* required, unique within contract, <= ref max */
    const char *expectation; /* old-rule requirement text/ref; required */
    const char *expected_ref;/* optional expected location/declaration reference */
    lv_digest expected_digest; /* optional expected digest */
    uint32_t has_expected_digest;
    uint32_t reserved2;
    lv_evidence rule_evidence; /* old rule basis; borrowed */
} lv_update_a2_item;

/* Old/current pre-declared A2 contract. Rules out the candidate's new rules:
 * the contract is captured with the active generation (or trusted initial
 * root) before staging and cannot be replaced by a candidate-supplied one.
 * contract_hash is FNV-1a 64 over the canonical list (ordered by item_id);
 * the service validates it against the captured contract. */
typedef struct lv_update_a2_contract {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t rule_generation; /* validating rule generation; non-zero */
    uint64_t contract_hash;   /* non-zero */
    const lv_update_a2_item *items;
    uint32_t item_count;      /* 1..LVMPS_UPDATE_MAX_A2_ITEMS */
    uint32_t reserved;
    lv_evidence evidence;
} lv_update_a2_contract;

/* Candidate product declaration for one A2 item (candidate-supplied input to
 * verification; never authority). */
typedef struct lv_update_product_item {
    uint32_t struct_size;
    uint32_t kind;     /* lv_update_a2_kind */
    uint32_t reserved;
    uint32_t reserved2;
    const char *item_id;       /* matches contract item_id; required */
    const char *actual_ref;    /* artifact/declaration/location/behavior reference; required */
    lv_digest actual_digest;   /* digest of actual product content where applicable */
    uint32_t has_actual_digest;
    uint32_t reserved3;
    uint64_t budget_units;     /* declared budget where applicable; 0 = none */
    const char *budget_kind;   /* optional budget dimension */
    const char *permissions;   /* declared install permissions where applicable */
    const char *observation_ref; /* behavior contract/observation evidence reference */
    lv_evidence evidence;
} lv_update_product_item;

/* Candidate product as a whole. artifact_set_digest is FNV-1a 64 over sorted
 * (name, SHA-256) pairs; declaration_digest pins the declaration set. */
typedef struct lv_update_product {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *image_commit; /* must equal candidate image commit */
    const char *artifact_set_ref;
    uint64_t artifact_set_digest;
    const char *declaration_ref;
    uint64_t declaration_digest;
    const char *type_manifest_ref;
    const char *protocol_manifest_ref;
    const lv_update_product_item *items;
    uint32_t item_count;
    uint32_t reserved;
    lv_evidence evidence;
} lv_update_product;

typedef enum lv_update_a2_outcome {
    LV_UPDATE_A2_OUTCOME_NONE = 0,
    LV_UPDATE_A2_OUTCOME_PASS = 1,
    LV_UPDATE_A2_OUTCOME_FAIL = 2,
    LV_UPDATE_A2_OUTCOME_UNDECIDABLE = 3
} lv_update_a2_outcome;

typedef struct lv_update_a2_item_result {
    uint32_t struct_size;
    uint32_t outcome; /* lv_update_a2_outcome */
    uint32_t kind;    /* lv_update_a2_kind */
    uint32_t reserved;
    const char *item_id;
    lv_err status;
    lv_reason reason;
    const char *detail; /* stable token or NULL */
    lv_evidence evidence;
} lv_update_a2_item_result;

/* ------------------------------------------------------------------ A3 */

/* Allowed observation surfaces for A3. A surface marked version_metadata=1
 * carries only version strings/numbers or other non-substantive metadata and
 * cannot establish substantive difference. Content surfaces (artifact bytes,
 * manifests/declarations, type/checker/kernel-auth/base rules, protocol
 * definitions, config) can. */
typedef enum lv_update_a3_surface_kind {
    LV_UPDATE_A3_SURFACE_NONE = 0,
    LV_UPDATE_A3_SURFACE_ARTIFACT_BYTES = 1,
    LV_UPDATE_A3_SURFACE_MANIFEST_DECLARATION = 2,
    LV_UPDATE_A3_SURFACE_TYPE_DEFINITION = 3,
    LV_UPDATE_A3_SURFACE_CHECKER_CONTENT = 4,
    LV_UPDATE_A3_SURFACE_KERNEL_AUTH_RULES = 5,
    LV_UPDATE_A3_SURFACE_BASE_TYPES = 6,
    LV_UPDATE_A3_SURFACE_BASE_CHECKERS = 7,
    LV_UPDATE_A3_SURFACE_PROTOCOL_DEFINITION = 8,
    LV_UPDATE_A3_SURFACE_CONFIG_DECLARATION = 9,
    LV_UPDATE_A3_SURFACE_VERSION_METADATA = 10 /* excluded from substantive difference */
} lv_update_a3_surface_kind;

typedef struct lv_update_a3_surface {
    uint32_t struct_size;
    uint32_t kind;             /* lv_update_a3_surface_kind */
    uint32_t version_metadata; /* 1 = non-substantive metadata surface */
    uint32_t reserved;
    const char *name;          /* artifact/declaration/surface identity; required */
    const char *old_ref;       /* old product reference; required */
    lv_digest old_digest;      /* required for content surfaces */
    uint32_t has_old_digest;
    uint32_t reserved2;
    lv_evidence evidence;      /* old-rule observation evidence */
    uint64_t reserved3;
} lv_update_a3_surface;

/* Candidate-side observation for one surface (input to verification, never
 * authority). Matched to an old-rule surface by (kind, name); observations
 * not declared as an allowed surface are ignored and can never establish a
 * substantive difference. Missing observations/digests on a required content
 * surface -> A3_UNDECIDABLE (reject). */
typedef struct lv_update_a3_observation {
    uint32_t struct_size;
    uint32_t kind;             /* lv_update_a3_surface_kind */
    uint32_t reserved;
    uint32_t reserved2;
    const char *name;          /* matches the allowed surface name; required */
    const char *candidate_ref; /* candidate product reference; required */
    lv_digest candidate_digest;
    uint32_t has_candidate_digest;
    uint32_t reserved3;
    lv_evidence evidence;
    uint64_t reserved4;
} lv_update_a3_observation;

/* A3 basis declared by old/current rules: the old product reference and the
 * allowed observation surfaces with old observations. The old product must be
 * verified (old_product_verified=1) and the reference must match the retained
 * old generation (commit/artifact-set digest); otherwise A3 fails closed. */
typedef struct lv_update_a3_basis {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t old_generation;        /* retained old generation; non-zero */
    const char *old_image_commit;   /* required; matches retained old generation */
    uint64_t old_artifact_set_digest;
    const char *old_declaration_ref;
    uint64_t old_declaration_digest;
    uint32_t old_product_verified;  /* 1 iff old product digests were verified */
    uint32_t reserved;
    const lv_update_a3_surface *surfaces;
    uint32_t surface_count;         /* 1..LVMPS_UPDATE_MAX_A3_SURFACES */
    uint32_t reserved2;
    lv_evidence evidence;
} lv_update_a3_basis;

typedef enum lv_update_a3_class {
    LV_UPDATE_A3_NONE = 0,
    LV_UPDATE_A3_IDENTICAL = 1,    /* byte-copy of old product -> reject */
    LV_UPDATE_A3_VERSION_ONLY = 2, /* only version metadata differs -> reject */
    LV_UPDATE_A3_SUBSTANTIVE = 3,  /* substantive difference on allowed surface -> pass */
    LV_UPDATE_A3_UNDECIDABLE = 4   /* missing/unverifiable evidence -> reject */
} lv_update_a3_class;

/* -------------------------------------------------------------- compat */

typedef enum lv_update_compat_class {
    LV_UPDATE_COMPAT_NONE = 0,
    LV_UPDATE_COMPAT_COMPATIBLE = 1,
    LV_UPDATE_COMPAT_INCOMPATIBLE = 2,
    LV_UPDATE_COMPAT_MIGRATION_REQUIRED = 3, /* explicit migration plan exists; not auto-run */
    LV_UPDATE_COMPAT_UNDECIDABLE = 4        /* reject */
} lv_update_compat_class;

/* A type/protocol/mode compatibility requirement. Current and target content
 * hashes/versions are compared by the old rules; compat_class is the old-rule
 * classification of the relation (SAME / ADDITIVE / INCOMPATIBLE /
 * UNDECIDABLE). ADDITIVE is compatible; INCOMPATIBLE or UNDECIDABLE is not.
 * Version numbers alone never decide. */
typedef enum lv_update_mode_kind {
    LV_UPDATE_MODE_TYPE = 1,
    LV_UPDATE_MODE_PROTOCOL = 2,
    LV_UPDATE_MODE_CONSTRAINT_MODE = 3
} lv_update_mode_kind;

typedef enum lv_update_compat_relation {
    LV_UPDATE_COMPAT_REL_NONE = 0,
    LV_UPDATE_COMPAT_REL_SAME = 1,
    LV_UPDATE_COMPAT_REL_ADDITIVE = 2,
    LV_UPDATE_COMPAT_REL_INCOMPATIBLE = 3,
    LV_UPDATE_COMPAT_REL_UNDECIDABLE = 4
} lv_update_compat_relation;

typedef struct lv_update_compat_mode {
    uint32_t struct_size;
    uint32_t kind;      /* lv_update_mode_kind */
    uint32_t compat_class; /* lv_update_compat_relation */
    uint32_t reserved;
    const char *identity; /* type/protocol/mode identity; required */
    uint64_t current_content_hash;
    uint64_t target_content_hash;
    uint32_t current_version;
    uint32_t target_version;
} lv_update_compat_mode;

typedef struct lv_update_compat_decl {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t required_mechanisms_mask; /* fixed-point mechanisms the target needs */
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t image_format;
    uint32_t codec_version;
    uint32_t type_schema_version;
    const uint64_t *required_capabilities;
    uint32_t capability_count;
    uint32_t reserved;
    const lv_update_compat_mode *mode_requirements;
    uint32_t mode_count;
    uint32_t reserved2;
    const char *compat_manifest_ref; /* required; image.compat_manifest must reference a verifiable declaration */
    const char *migration_plan_ref;  /* explicit migration plan when incompatible; optional */
    lv_evidence evidence;
    uint64_t reserved3;
} lv_update_compat_decl;

/* Current bottom capabilities (what the running fixed point / kernel supports)
 * and target requirements. */
typedef struct lv_update_current_bottom {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t supported_mechanisms_mask;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t abi_patch;
    uint32_t image_format;
    uint32_t codec_version;
    uint32_t type_schema_version;
    const uint64_t *supported_capabilities;
    uint32_t capability_count;
    uint32_t reserved;
    const lv_update_compat_mode *mode_current;
    uint32_t mode_count;
    uint32_t reserved2;
} lv_update_current_bottom;

enum {
    LV_UPDATE_COMPAT_FAIL_NONE = 0,
    LV_UPDATE_COMPAT_FAIL_MECHANISM = 1u << 0,
    LV_UPDATE_COMPAT_FAIL_ABI = 1u << 1,
    LV_UPDATE_COMPAT_FAIL_CODEC = 1u << 2,
    LV_UPDATE_COMPAT_FAIL_IMAGE_FORMAT = 1u << 3,
    LV_UPDATE_COMPAT_FAIL_TYPE_SCHEMA = 1u << 4,
    LV_UPDATE_COMPAT_FAIL_CAPABILITY = 1u << 5,
    LV_UPDATE_COMPAT_FAIL_MODE = 1u << 6,
    LV_UPDATE_COMPAT_FAIL_MANIFEST = 1u << 7,
    LV_UPDATE_COMPAT_FAIL_UNDECIDABLE = 1u << 8,
    LV_UPDATE_COMPAT_FAIL_RESERVED_MASK = ~0x1FFu
};

typedef struct lv_update_compat_result {
    uint32_t struct_size;
    uint32_t flags;          /* must be 0 */
    uint32_t compat;         /* lv_update_compat_class */
    uint32_t failure_mask;   /* LV_UPDATE_COMPAT_FAIL_* bits */
    uint64_t missing_mechanisms;
    uint32_t missing_capabilities;
    uint32_t mode_failures;
    uint32_t abi_mismatch;
    uint32_t codec_mismatch;
    uint32_t image_format_mismatch;
    uint32_t type_schema_mismatch;
    uint32_t version_only_used; /* always 0: version distance never decides */
    uint32_t reserved;
    uint32_t jump_versions;     /* informational version distance; never decides */
    uint32_t reserved2;
    const char *first_failure;  /* stable token or NULL */
    const char *migration_plan_ref;
    lv_evidence evidence;
    uint64_t reserved3;
} lv_update_compat_result;

/* ------------------------------------------------------------- generations */

/* One committed generation. Unique ACTIVE generation at any time; previous
 * generations are RETAINED until released. can_serve_independently and
 * responsibilities_complete must be proven before release. */
typedef struct lv_update_generation {
    uint32_t struct_size;
    uint32_t state; /* lv_update_gen_state */
    uint32_t flags; /* LV_UPDATE_GEN_FLAG_* */
    uint32_t reserved;
    uint64_t generation;             /* monotonic; non-zero */
    uint64_t previous_generation;    /* 0 for initial root */
    uint64_t rollback_of_generation; /* non-zero iff created by rollback */
    const char *image_commit;        /* required */
    const char *commit_ref;          /* git commit for this generation; required for DURABLE generations */
    lv_update_rule_ref rules;        /* rules effective for this generation */
    uint64_t artifact_set_digest;    /* FNV-1a 64 over sorted (name, SHA-256); non-zero */
    uint32_t can_serve_independently;/* 1 iff proven */
    uint32_t responsibilities_complete; /* 1 iff proven */
    uint32_t old_generation_retained;/* 1 iff previous generation retained */
    uint32_t reserved2;
    lv_mono_time committed_at;
    lv_mono_time released_at;
    lv_evidence evidence;
    uint64_t reserved3;
} lv_update_generation;

/* Candidate staged for update. image/initial_plan/staging_path/new_rules are
 * required. new_rules is what the candidate would install; it is never the
 * validating rule set. staging_path must be an isolated staging location, not
 * the live image; candidate is not active before commit. deployment is the
 * candidate deployment record validated against the operator anchor. */
typedef struct lv_update_candidate {
    uint32_t struct_size;
    uint32_t flags; /* LV_UPDATE_CANDIDATE_FLAG_* */
    const lv_program_image *image;
    const lv_initial_plan *initial_plan;
    const char *staging_path;
    lv_update_rule_ref new_rules;
    const lv_deployment_record *deployment;
    lv_evidence evidence;
    uint64_t reserved;
} lv_update_candidate;

enum {
    LV_UPDATE_CANDIDATE_FLAG_NONE = 0,
    LV_UPDATE_CANDIDATE_FLAG_INITIAL_BOOTSTRAP = 1u << 0, /* trusted initial root; no prior generation */
    LV_UPDATE_CANDIDATE_FLAG_RESERVED_MASK = ~1u
};

/* Update attempt record (one round). Captures the old/current validating rule
 * and kernel authorization refs at stage time, the candidate's new rule refs,
 * A0-A3 results, compatibility, A3 class, commit point and outcome. */
typedef struct lv_update_attempt {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t attempt_id; /* assigned; non-zero */
    uint32_t state;      /* lv_update_state */
    uint32_t checks_passed; /* LV_BOOT_CHECK_* bits actually run and passed */
    uint32_t checks_failed; /* LV_BOOT_CHECK_* bits run and failed */
    uint32_t checks_run;    /* LV_BOOT_CHECK_* bits run */
    uint64_t old_generation;
    uint64_t new_generation; /* assigned at commit; 0 before */
    uint64_t old_rule_generation;
    uint64_t new_rule_generation;
    uint64_t old_kernel_auth_ref;
    uint64_t new_kernel_auth_ref;
    const char *old_image_commit;
    const char *new_image_commit;
    const char *candidate_staging_path;
    const char *deployment_id;
    const char *commit_ref;  /* git commit at the commit point; NULL before */
    uint32_t compat_class;   /* lv_update_compat_class */
    uint32_t a3_class;       /* lv_update_a3_class */
    uint64_t a2_contract_hash;
    uint32_t candidate_rules_active; /* 0 until COMMITTED; must never be 1 before */
    uint32_t old_generation_retained;/* 1 after commit/abort/failure */
    uint32_t active_generation_after;/* active generation after the operation; 0 if unknown */
    uint32_t reserved;
    lv_err last_error;
    lv_reason reason;
    const char *detail;      /* stable token or NULL */
    lv_mono_time created_at;
    lv_mono_time updated_at;
    lv_evidence evidence;
    uint64_t reserved2;
} lv_update_attempt;

/* ------------------------------------------------------------- check I/O */

/* Common A0-A3 check result. validated_by is the old/current rule reference
 * captured before staging; validated_kernel_auth_ref is the old/current kernel
 * authorization reference. candidate_rules_active is always 0 (candidate rules
 * never validate or run before commit). checks_passed/checks_failed update the
 * attempt only when the criterion actually ran. */
typedef struct lv_update_check_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_UPDATE_CHECK_FLAG_* */
    uint32_t criterion; /* LV_BOOT_CHECK_A0..A3 */
    uint32_t passed;    /* 1 iff the criterion passed; 0 otherwise */
    uint32_t checks_passed; /* attempt bits after the call */
    uint32_t checks_failed;
    lv_tri verdict;
    lv_err status;
    lv_reason reason;
    uint64_t validated_rule_generation;
    uint64_t validated_kernel_auth_ref;
    uint64_t validated_rules_content_hash;
    uint32_t candidate_rules_active; /* always 0 */
    uint32_t old_generation_retained;
    uint32_t compared_count;
    uint32_t differing_count;
    uint64_t budget_used_steps; /* A1 only */
    uint64_t budget_used_bytes; /* A1 only */
    const char *first_failure;  /* stable token or NULL */
    const char *detail;         /* borrowed; NULL if none */
    lv_evidence evidence;
    lv_diag diag;
    lv_mono_time checked_at;
    uint64_t reserved;
    /* ---- M10 C4 (appended): real A1 candidate execution observation ----
     * Only valid on check_a1 results (other criteria leave these zero). A1 is
     * a pass only when passed==1, a1_started==1, a1_state==PASSED and
     * candidate_rules_active==0. budget_used_steps/bytes above and
     * a1_budget_used_depth are ACTUAL used amounts from the execution. */
    uint32_t a1_started;         /* 1 iff a candidate execution domain was actually launched */
    uint32_t a1_state;           /* lv_update_a1_exec_state */
    uint32_t a1_isolation_form;  /* actual applied lv_isolation_form observed at launch */
    uint32_t a1_cleanup_done;    /* 1 iff candidate stop/cleanup completed; 0 leaves residual */
    uint64_t a1_launch_id;
    uint64_t a1_load_id;         /* real plugin loader record id of candidate entry; 0 if none */
    lv_cell_id a1_cell;
    uint64_t a1_budget_used_depth;
    uint64_t a1_elapsed_ns;
    uint64_t a1_plugins_loaded;
    uint64_t reserved2;
} lv_update_check_result;

enum {
    LV_UPDATE_CHECK_FLAG_NONE = 0,
    LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS = 1u << 0, /* A0: verify artifacts/release through artifact ops */
    LV_UPDATE_CHECK_FLAG_VERIFY_OLD_PRODUCT = 1u << 1, /* A3: require old product digests verified */
    LV_UPDATE_CHECK_FLAG_RESERVED_MASK = ~3u
};

/* Stage request. Governance is required; candidate is validated/captured; the
 * old/current rule/kernel-auth references are captured from the config/active
 * generation, never from the candidate. */
typedef struct lv_update_stage_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_update_governance gov;
    const lv_update_candidate *candidate;
    uint32_t reserved;
    uint32_t reserved2;
} lv_update_stage_request;

/* A0 request. image/initial plan/staging path come from the staged candidate.
 * staging_isolation is the host-reported actual isolation of the staging
 * environment used for the candidate (trust.h); the candidate deployment is
 * checked against the operator anchor. A0 requires loadable format/ABI/codec/
 * schema, verified artifact digests, mechanism support and an admitted
 * deployment. */
typedef struct lv_update_a0_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_UPDATE_CHECK_FLAG_VERIFY_ARTIFACTS */
    uint64_t attempt_id;
    const lv_isolation_applied *staging_isolation;
    uint64_t required_mechanisms_mask;
    uint32_t reserved;
    uint32_t reserved2;
} lv_update_a0_request;

/* ---- M10 C4: A1 real candidate execution context (appended contract) ---- */

#define LVMPS_UPDATE_A1_EXEC_API_VERSION 1u

typedef struct lv_update_a1_exec_ops lv_update_a1_exec_ops;
typedef struct lv_update_a1_exec_record lv_update_a1_exec_record;
typedef struct lv_update_a1_exec_context lv_update_a1_exec_context;
typedef struct lv_update_a1_request lv_update_a1_request;

/* Observed state of the candidate execution domain during/after A1. Only
 * PASSED is a pass; UNKNOWN/STOPPED/REFUSED/BUDGET_EXHAUSTED/FAILED/NOT_STARTED
 * never pass and never commit. */
typedef enum lv_update_a1_exec_state {
    LV_UPDATE_A1_EXEC_NONE = 0,
    LV_UPDATE_A1_EXEC_NOT_STARTED = 1,      /* no launch (missing context/refused) */
    LV_UPDATE_A1_EXEC_RUNNING = 2,          /* launched; self-check in progress */
    LV_UPDATE_A1_EXEC_PASSED = 3,           /* real candidate execution self-check passed */
    LV_UPDATE_A1_EXEC_FAILED = 4,           /* candidate self-check failed */
    LV_UPDATE_A1_EXEC_BUDGET_EXHAUSTED = 5, /* metered budget exceeded */
    LV_UPDATE_A1_EXEC_REFUSED = 6,          /* deployment/isolation/loader refused */
    LV_UPDATE_A1_EXEC_UNKNOWN = 7,          /* launch/result unknown; never pass */
    LV_UPDATE_A1_EXEC_STOPPED = 8           /* stopped/cleaned after failure/abort */
} lv_update_a1_exec_state;

/* Observed candidate execution record. Points/lengths are borrowed for the
 * callback call only (unless documented otherwise). record.cell must be valid
 * iff record.started==1. load_id is the real plugin loader record of the
 * candidate entry plugin (0 if none was loaded). budget_* are actual used
 * amounts, never planned amounts. isolation_form is the ACTUAL applied
 * isolation form (trust.h), not the declared one. */
struct lv_update_a1_exec_record {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t state; /* lv_update_a1_exec_state */
    uint32_t started; /* 1 iff a real candidate execution domain was launched */
    uint32_t isolation_form; /* actual applied lv_isolation_form */
    uint32_t isolation_observed_only; /* 1 if isolation was observation only (never a pass) */
    lv_cell_id cell;
    uint64_t launch_id;      /* executor-assigned; non-zero iff started */
    uint64_t load_id;        /* real plugin loader record id of candidate entry; 0 if none */
    uint64_t plugins_loaded; /* candidate plugin load records actually created */
    uint64_t steps_used;
    uint64_t bytes_used;
    uint64_t depth_used;
    uint64_t elapsed_ns;
    lv_err status;   /* candidate self-check status; LV_OK only on PASSED */
    lv_reason reason;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved;
};

/* Required A1 execution context (M10 C4). All kernel pointers must be the
 * real old/current services: loader (real kernel plugin loader), cells
 * (real CellCore), handles, gate (old/current rules), faults. exec is the
 * host isolation executor. staging_isolation is the host-reported actual
 * isolation state used for the candidate staging (trust.h); candidate entry
 * artifact/path/symbol identify the staged kernel plugin to load through the
 * real loader. max_candidate_plugins bounds how many candidate plugins may be
 * loaded (>= 1). The candidate runs under the OLD/CURRENT versions in the
 * gate; candidate new rules are not installed. */
struct lv_update_a1_exec_context {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_plugin_loader *loader;
    lv_cell_core *cells;
    lv_handle_table *handles;
    lv_gate *gate;
    lv_fault_log *faults;
    const lv_update_a1_exec_ops *exec;
    const lv_isolation_applied *staging_isolation;
    const char *candidate_entry_artifact; /* artifact name in candidate image */
    const char *candidate_entry_path;     /* resolved staged path */
    const char *candidate_entry_symbol;   /* NULL = lvmps_kernel_plugin_v1 */
    uint32_t max_candidate_plugins;       /* >= 1, bounded */
    uint32_t reserved;
    lv_evidence evidence;
    uint64_t reserved2;
};

/* A1 request. Runs the candidate self-check in isolated staging under the
 * old/current rules and a bounded budget (all three budgets must be non-zero
 * and within the configured bound). The candidate's new rules are not active
 * in the live system and cannot approve the candidate. M10 C4: exec must
 * point to a complete lv_update_a1_exec_context (real loader/CellCore/gate/
 * executor/deployment context); a request whose struct_size stops before
 * exec or with exec == NULL fails closed (update.a1) and is never A1 pass
 * evidence. */
struct lv_update_a1_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t attempt_id;
    uint64_t budget_steps; /* non-zero; bounded */
    uint64_t budget_bytes; /* non-zero; bounded */
    uint64_t budget_depth; /* non-zero; bounded */
    const char *staging_path; /* required; must equal the staged staging path */
    uint32_t reserved;
    uint32_t reserved2;
    /* ---- M10 C4 (appended; API version 2) ---- */
    const lv_update_a1_exec_context *exec; /* required; NULL/legacy size -> fail closed */
    uint64_t reserved3;
};

/* Isolation executor (host-provided kernel adapter). launch() starts the
 * candidate in an isolated staging execution domain (separate process/Cell as
 * required by the deployment/isolation admission; never activates candidate
 * rules in the live system). It fills *record with real observations and
 * returns LV_OK only when a candidate execution domain was actually started
 * (record.state RUNNING/PASSED/FAILED...; record.cell valid). stop() is called
 * for every successful launch (success or failure), bounded, and must leave
 * the candidate stopped/cleaned; a stop failure is returned and recorded as
 * residual responsibility, never reported as a pass. The executor must not
 * unload old/current kernel materials or change live bindings. */
struct lv_update_a1_exec_ops {
    uint32_t api_version; /* LVMPS_UPDATE_A1_EXEC_API_VERSION */
    uint32_t struct_size; /* must equal sizeof(lv_update_a1_exec_ops) */
    void *ctx;
    lv_err (*launch)(void *ctx, const lv_update_a1_request *request,
                     const lv_update_a1_exec_context *exec,
                     lv_update_a1_exec_record *out, lv_diag *diag);
    lv_err (*stop)(void *ctx, const lv_update_a1_exec_record *launched,
                   lv_update_a1_exec_record *out, lv_diag *diag);
};

/* A2 request. contract must equal the old/current pre-declared contract
 * captured at stage (contract_hash/rule_generation match); a candidate-supplied
 * different contract is rejected (update.self_approval). Product is the
 * candidate's declaration/evidence to verify. out_items may be NULL with
 * out_item_cap == 0; if cap is too small, fills cap entries and returns
 * LV_E_ARENA_FULL with *out_item_count = total. */
typedef struct lv_update_a2_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t attempt_id;
    const lv_update_a2_contract *contract;
    const lv_update_product *product;
    lv_update_a2_item_result *out_items;
    uint32_t out_item_cap;
    uint32_t reserved;
    uint32_t *out_item_count; /* optional; total item results */
    uint32_t reserved2;
} lv_update_a2_request;

/* A3 request. basis is old-rule declared; product/candidate_surfaces are the
 * candidate's product declaration and per-surface observations (inputs to
 * verification, never authority). A byte-identical product fails
 * (A3_IDENTICAL); a version-metadata-only difference fails (A3_VERSION_ONLY);
 * missing/unverifiable digests on a required content surface fail
 * (A3_UNDECIDABLE); only a verified substantive difference on an allowed
 * substantive surface passes. Extra candidate observations outside the basis
 * never establish substantive difference. */
typedef struct lv_update_a3_request {
    uint32_t struct_size;
    uint32_t flags; /* LV_UPDATE_CHECK_FLAG_VERIFY_OLD_PRODUCT */
    uint64_t attempt_id;
    const lv_update_a3_basis *basis;
    const lv_update_product *product;
    const lv_update_a3_observation *candidate_surfaces;
    uint32_t candidate_surface_count;
    uint32_t reserved;
    uint32_t reserved2;
} lv_update_a3_request;

/* Compatibility request. Version numbers are present for audit only; the
 * decision is based on actual mechanisms/ABI/codec/format/schema/capabilities/
 * modes/manifest. Incompatible with a valid migration plan -> MIGRATION_REQUIRED
 * (LV_OK decision; not auto-executed). */
typedef struct lv_update_compat_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t attempt_id;
    const lv_update_compat_decl *decl;
    const lv_update_current_bottom *current;
    const char *source_version; /* informational only; never decides */
    const char *target_version; /* informational only; never decides */
    uint32_t reserved;
    uint32_t reserved2;
} lv_update_compat_request;

/* ------------------------------------------------------- commit / abort */

typedef struct lv_update_commit_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_update_governance gov;
    uint64_t attempt_id;
    uint64_t expected_old_generation;      /* CAS; must equal active generation */
    uint64_t expected_old_rule_generation; /* CAS; old/current rule generation */
    uint64_t expected_old_kernel_auth_ref; /* CAS; old/current kernel auth ref */
    uint32_t required_durability;          /* >= AT2 for records; must be sufficient for commit */
    uint32_t reserved;
    lv_evidence decision_evidence;         /* commit decision evidence; required */
    uint64_t reserved2;
} lv_update_commit_request;

typedef struct lv_update_commit_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_UPDATE_COMMIT_FLAG_* */
    uint32_t state; /* lv_update_state */
    uint32_t checks_passed;
    uint32_t checks_failed;
    uint64_t attempt_id;
    uint64_t old_generation;
    uint64_t new_generation;
    uint64_t rules_effective_generation;
    const char *commit_ref; /* git commit at the commit point */
    const char *image_commit;
    uint32_t candidate_rules_active; /* 1 after commit point; new rules now effective */
    uint32_t old_generation_retained; /* 1 */
    lv_mono_time committed_at;
    lv_evidence evidence;
    uint64_t reserved;
} lv_update_commit_result;

enum {
    LV_UPDATE_COMMIT_FLAG_NONE = 0,
    LV_UPDATE_COMMIT_FLAG_OLD_RETAINED = 1u << 0,
    LV_UPDATE_COMMIT_FLAG_RULES_EFFECTIVE = 1u << 1,
    LV_UPDATE_COMMIT_FLAG_COMMIT_UNKNOWN = 1u << 2, /* result unknown; query status; never success */
    LV_UPDATE_COMMIT_FLAG_RESERVED_MASK = ~7u
};

typedef struct lv_update_abort_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_update_governance gov;
    uint64_t attempt_id;
    uint64_t expected_old_generation;
    uint32_t required_durability;
    uint32_t reserved;
    const char *reason_text; /* optional; <= text max */
    lv_evidence candidate_stopped_evidence; /* required: candidate staging stopped/cleaned */
    uint64_t reserved2;
} lv_update_abort_request;

typedef struct lv_update_abort_result {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint32_t state; /* LV_UPDATE_ABORTED */
    uint32_t reserved;
    uint64_t attempt_id;
    uint64_t active_generation; /* old/current remains active */
    uint32_t candidate_rules_active; /* 0 */
    uint32_t old_generation_retained; /* 1 */
    lv_evidence evidence;
} lv_update_abort_result;

/* Rollback/forward-commit after commit: creates a NEW commit and a new
 * generation restoring the target retained generation's image/rules. History
 * is never rewritten. The current active generation is retained. Abort is not
 * allowed after commit; rollback never runs together with forward commit. */
typedef struct lv_update_rollback_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_update_governance gov;
    uint64_t from_generation;      /* must equal current active generation */
    uint64_t to_generation;        /* retained target generation; non-zero */
    uint32_t required_durability;
    uint32_t reserved;
    lv_evidence decision_evidence; /* required */
    uint64_t reserved2;
} lv_update_rollback_request;

typedef struct lv_update_rollback_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_UPDATE_ROLLBACK_FLAG_* */
    uint32_t state; /* lv_update_state */
    uint32_t reserved;
    uint64_t from_generation;
    uint64_t to_generation;
    uint64_t new_generation; /* new generation created by the reverse commit */
    uint64_t rules_effective_generation;
    const char *commit_ref;  /* new commit; history preserved */
    const char *image_commit;/* restored target image commit */
    uint32_t old_generation_retained; /* 1: the replaced generation stays retained */
    uint32_t history_rewritten;       /* always 0 */
    lv_mono_time committed_at;
    lv_evidence evidence;
} lv_update_rollback_result;

enum {
    LV_UPDATE_ROLLBACK_FLAG_NONE = 0,
    LV_UPDATE_ROLLBACK_FLAG_REVERSE_COMMIT = 1u << 0, /* always set */
    LV_UPDATE_ROLLBACK_FLAG_HISTORY_PRESERVED = 1u << 1, /* always set */
    LV_UPDATE_ROLLBACK_FLAG_RESERVED_MASK = ~3u
};

/* Release a retained old generation only after the active generation is proven
 * to serve independently and its responsibilities are complete. History stays
 * in git after release; the released generation is RETIRED and never becomes
 * writable/active again. */
typedef struct lv_update_release_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_update_governance gov;
    uint64_t generation;        /* retained generation to release */
    uint64_t active_generation; /* CAS: current active generation */
    uint32_t required_durability;
    uint32_t reserved;
    lv_evidence serves_independently_evidence;  /* required */
    lv_evidence responsibilities_complete_evidence; /* required */
    uint64_t reserved2;
} lv_update_release_request;

typedef struct lv_update_release_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_UPDATE_RELEASE_FLAG_* */
    uint64_t generation;
    uint64_t active_generation;
    uint32_t released;         /* 1 iff state became RETIRED */
    uint32_t history_retained; /* always 1: git history/audit kept */
    lv_mono_time released_at;
    lv_evidence evidence;
    uint64_t reserved;
} lv_update_release_result;

enum {
    LV_UPDATE_RELEASE_FLAG_NONE = 0,
    LV_UPDATE_RELEASE_FLAG_RETIRED = 1u << 0,
    LV_UPDATE_RELEASE_FLAG_RETENTION_BLOCKED = 1u << 1,
    LV_UPDATE_RELEASE_FLAG_RESERVED_MASK = ~3u
};

/* ------------------------------------------------------------- evidence */

typedef struct lv_update_evidence_item {
    uint32_t struct_size;
    uint32_t criterion; /* LV_BOOT_CHECK_* or 0 for general/environment/commit */
    uint32_t ok;        /* 1 passed / 0 failed / 2 informational */
    uint32_t reserved;
    const char *name;   /* item/image/rule/artifact name */
    const char *ref;    /* reference/location */
    lv_digest digest;
    uint32_t has_digest;
    uint32_t reserved2;
    const char *detail; /* stable token or text */
    lv_evidence evidence;
} lv_update_evidence_item;

/* Complete evidence for one update round: image/artifacts, old/current rule
 * and kernel-auth references, A0-A3 inputs/results/evidence, compatibility,
 * commit point, environment and failure/withdraw reason. Pointers are borrowed
 * from service-owned storage until the next call on the handle or close. */
typedef struct lv_update_evidence {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t attempt_id;
    uint32_t state; /* lv_update_state */
    uint32_t reserved;
    const char *image_commit;
    const char *old_image_commit;
    const char *staging_path;
    const char *commit_ref;
    const char *old_rules_ref;
    const char *new_rules_ref;
    uint64_t old_rule_generation;
    uint64_t new_rule_generation;
    uint64_t old_kernel_auth_ref;
    uint64_t new_kernel_auth_ref;
    uint32_t checks_passed;
    uint32_t checks_failed;
    uint32_t compat_class;
    uint32_t a3_class;
    const char *environment;     /* toolchain/kernel/deployment environment note */
    const char *failure_reason;  /* NULL if none */
    const char *withdraw_reason; /* NULL if none */
    const char *detail;
    const lv_update_evidence_item *items;
    uint32_t item_count;
    uint32_t reserved2;
    lv_evidence evidence;
    uint64_t reserved3;
} lv_update_evidence;

/* --------------------------------------------------------------- config */

/* Service configuration. The active rule set, A2 contract and kernel-auth
 * binding are the OLD/CURRENT authority captured before staging (at initial
 * bootstrap they describe the trusted initial root; operator_anchor is always
 * supplied out of band and never taken from the candidate). */
typedef struct lv_update_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;
    const lv_store_ops *store;      /* required: durable attempt/generation/evidence records */
    lv_store *store_handle;         /* required */
    const lv_artifact_ops *artifacts; /* required for A0 artifact/release verification */
    const char *kernel_repo_path;   /* required: kernel git repo (commit/rollback; history only grows) */
    const char *structure_repo_path;/* optional: structure repo for persisted rule/binding records */
    const lv_trust_anchor *operator_anchor; /* required */
    const lv_update_rule_ref *active_rules; /* old/current rules + kernel auth; required */
    const lv_update_a2_contract *active_a2; /* old/current pre-declared A2 contract; required */
    const lv_binding_record *active_kernel_auth; /* old/current KERNEL_COMPONENT AUTH_BINDING; required */
    const lv_retire_guard_ops *retire; /* optional: live-reference guard; holds block old material release */
    uint32_t required_durability;   /* >= AT2 for records; commit must be durable */
    uint32_t max_retained_generations; /* >= 1, <= LVMPS_UPDATE_MAX_RETAINED */
    lv_err (*clock)(void *ctx, lv_mono_time *out);
    void *clock_ctx;
    uint64_t reserved;
} lv_update_config;

typedef struct lv_update lv_update;

/* Update service operations (kplug.boot_update; symbol LVMPS_UPDATE_OPS_SYMBOL).
 * No operation lets a candidate validate itself, installs candidate rules
 * before commit, deletes history, or makes an old generation writable again. */
typedef struct lv_update_ops {
    uint32_t api_version; /* LVMPS_UPDATE_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    lv_err (*open)(void *ctx, const lv_update_config *cfg,
                   lv_update **out, lv_diag *diag);
    lv_err (*close)(lv_update *update, lv_diag *diag);

    /* Stage a candidate and capture the old/current validating rule + kernel
     * auth refs. Candidate is not active and its rules are not effective. */
    lv_err (*stage)(lv_update *update,
                    const lv_update_stage_request *request,
                    lv_update_attempt *out, lv_diag *diag);

    /* A0: loadable + deployment/trust-isolation admission. */
    lv_err (*check_a0)(lv_update *update,
                       const lv_update_a0_request *request,
                       lv_update_check_result *out, lv_diag *diag);

    /* A1: isolated staged self-check under old rules and bounded budget. */
    lv_err (*check_a1)(lv_update *update,
                       const lv_update_a1_request *request,
                       lv_update_check_result *out, lv_diag *diag);

    /* A2: product verified against the old-rule pre-declared contract. */
    lv_err (*check_a2)(lv_update *update,
                       const lv_update_a2_request *request,
                       lv_update_check_result *out, lv_diag *diag);

    /* A3: substantive difference vs old product (copy/version-only rejected). */
    lv_err (*check_a3)(lv_update *update,
                       const lv_update_a3_request *request,
                       lv_update_check_result *out, lv_diag *diag);

    /* Compatibility bootstrap from actual dependencies (MPS-31). */
    lv_err (*check_compat)(lv_update *update,
                           const lv_update_compat_request *request,
                           lv_update_compat_result *out, lv_diag *diag);

    /* Commit: requires all A0-A3 passed, old/current rules still current,
     * candidate rules not active; publishes a new generation and makes the
     * candidate rules effective; retains the old generation. Unknown result ->
     * update.commit_unknown (query status; never success). */
    lv_err (*commit)(lv_update *update,
                     const lv_update_commit_request *request,
                     lv_update_commit_result *out, lv_diag *diag);

    /* Abort before commit only; stops/cleans candidate staging; candidate
     * rules never active; old generation remains active. */
    lv_err (*abort)(lv_update *update,
                    const lv_update_abort_request *request,
                    lv_update_abort_result *out, lv_diag *diag);

    /* Rollback/forward-commit after commit: a reverse commit + new generation;
     * history preserved; the replaced generation is retained. */
    lv_err (*rollback)(lv_update *update,
                       const lv_update_rollback_request *request,
                       lv_update_rollback_result *out, lv_diag *diag);

    /* Release a retained generation only after the active generation can
     * serve independently and responsibilities are complete. */
    lv_err (*release_old)(lv_update *update,
                          const lv_update_release_request *request,
                          lv_update_release_result *out, lv_diag *diag);

    /* Observation. */
    lv_err (*status)(const lv_update *update, lv_update_attempt *out,
                     lv_diag *diag);
    lv_err (*list_generations)(const lv_update *update,
                               lv_update_generation *out, uint32_t cap,
                               uint32_t *out_count, lv_diag *diag);
    lv_err (*get_active_generation)(const lv_update *update,
                                    lv_update_generation *out, lv_diag *diag);
    lv_err (*get_evidence)(const lv_update *update, uint64_t attempt_id,
                           lv_update_evidence *out, lv_diag *diag);
} lv_update_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_UPDATE_H */

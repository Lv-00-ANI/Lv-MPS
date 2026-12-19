/* lv-MPS v1.11 public contract: post-block disposal plugin host.
 *
 * Layer: kernel (kernel plugin kplug.faults; optional export
 * LVMPS_DISPOSAL_HOST_OPS_SYMBOL = "lvmps_disposal_host_ops_v1"; consumed by
 * the gate/loop host, kplug.effects/outbox, M6c control and M9 verification).
 * Maturity: M6a contract (new; pending lead freeze). Not part of the user
 * plugin ABI (user hooks are in plugin/disposal.h).
 *
 * Authority: D13 v1.11 8.7/9.5/10.3/10.6/12.5; P-013 D3/D7; architecture 10.3;
 * T5 MPS-52/53/54. The host is the ONLY caller of user disposal plugins. It
 * resolves the DisposalBinding (kernel/binding.h), enforces the invocation
 * order, response deadline, bounded retries and fallback, records the result
 * in the append-only fault audit trail (kernel/fault.h), emits a related
 * "disposal plugin failed" fact on failure/timeout/unavailability, and never
 * allows/exempts the blocked operation or alters/deletes a fault fact.
 *
 * Invocation order (mandatory, fail closed):
 *   1. The kernel has already blocked/contained the violation and recorded the
 *      full fault fact (fault_id exists). The host reads the fact; an unknown
 *      fault id is rejected before any plugin call. The original operation
 *      remains blocked/contained for the entire call; there is no allow,
 *      unblock, resume, exempt or continue outcome anywhere in this contract.
 *      For phase EFFECTIVE/BYPASS (effect already happened) or UNKNOWN, the
 *      kernel default containment action (ISOLATE / PENDING / RECOVER /
 *      REBUILD etc.) is applied/recorded BEFORE the plugin is called; the
 *      plugin receives default_containment_applied = 1 and may only add or
 *      substitute post-block handling. It can never re-label a bypass/incident
 *      as a pre-effect block or claim no effect.
 *   2. Resolve the DisposalBinding for the fact at the current clock
 *      (store.get_binding with kind DISPOSAL_BINDING; the same binding is
 *      restored by recovery; no auto-upgrade):
 *        - explicit key supplied in the request, else
 *        - kernel-component facts (LV_FAULT_FACT_FLAG_KERNEL_COMPONENT): only
 *          the KERNEL_COMPONENT scope (realm, component_id_hash/version) is
 *          consulted; a user binding for kernel scope is rejected by
 *          binding.h and would not be returned;
 *        - otherwise CELL (subject cell) first, then COMPONENT when
 *          component_id_hash != 0 (domain + component id/version), then DOMAIN
 *          (realm + root domain instance). The first existing record stops
 *          the search; absence at all scopes is ABSENT.
 *      Binding state semantics (D13 12.5; binding.h):
 *        ACTIVE + KERNEL_DEFAULT -> kernel default disposition applied and
 *            recorded as "default disposition" (explicit default record;
 *            result flag EXPLICIT_DEFAULT; follow-up fact NOT emitted).
 *        ACTIVE + PLUGIN -> provider resolved and invoked (below).
 *        ABSENT -> kernel default disposition applied and recorded; result
 *            flag BINDING_ABSENT; no follow-up "plugin failed" fact (no
 *            plugin was bound).
 *        CORRUPT -> kernel default disposition applied and recorded; flag
 *            BINDING_CORRUPT; never selects an older/newer generation; no
 *            fallback to a plugin.
 *        EXPIRED / REVOKED -> default applied and recorded; flags; no plugin.
 *        Store unavailable/unknown -> default applied and recorded; flag
 *            BINDING_UNAVAILABLE; never "no binding" silently; the result
 *            explicitly records the default application.
 *      A missing/corrupt/expired/revoked disposal binding is NOT a failure of
 *      a plugin; it is the documented default-disposition path and is recorded
 *      as such. It never means "no fault".
 *   3. Effective response deadline: request.deadline, else fact.response_deadline,
 *      else now + config.default_timeout_ns; all zero is invalid (fault.args).
 *      Deadline and now must share the current boot generation; a different
 *      boot generation invalidates the clock basis (fail closed: no plugin
 *      call; default applied; flag PLUGIN_TIMEOUT; related fact emitted with
 *      DISPOSAL_PLUGIN_FAILED). Expiry boundary is now >= deadline. A missed
 *      deadline never resolves or reclassifies the fact.
 *   4. For a PLUGIN binding: resolve provider ops via config.resolve_provider
 *      (v1 lv_disposal_ops and/or extended lv_disposal_ext_ops), validate
 *      provider identity against the binding (plugin_id_hash, version,
 *      api_version, path_class, categories), and take a retire-guard hold for
 *      LV_RETIRE_TARGET_DISPOSAL_PROVIDER (provider id/hash/version + load_id
 *      + cell) while the provider is used; release it after the call/drain.
 *      Provider unavailable, identity mismatch, missing guard, or a binding
 *      that cannot be satisfied -> fallback default + related
 *      DISPOSAL_PLUGIN_FAILED fact (plugin failure/unavailability is recorded,
 *      never silently ignored).
 *   5. Invoke the provider outside all locks (prefer extended hook when
 *      available, else v1) with bounded budget/steps and the response deadline.
 *      The host does not hold any lock across the callback; callbacks must not
 *      recurse into the host. A reentrant host call is rejected as failure.
 *      Allowed plugin outcomes only:
 *        HANDLED  -> plugin performed its declared post-block action; default
 *                    containment remains in force; actual_action = allowed
 *                    plugin action when one is declared (REPORT/ISOLATE/
 *                    TERMINATE/PENDING/HANDOVER), else default_action.
 *        DEFERRED -> accepted for bounded async handling; NOT done; default
 *                    containment remains; result is not "handled"; no recursive
 *                    retry; responsibility stays with the fact/pending ledger.
 *        FAILED   -> plugin failed; fallback default is applied; a related
 *                    DISPOSAL_PLUGIN_FAILED fact is emitted; fallback_used=1.
 *      A non-OK status, an invalid/unknown outcome/action, an allow-like
 *      action (never defined), or an over-deadline return is treated as
 *      FAILED/timeout. Retries are bounded: only when the plugin returned
 *      FAILED with LV_DISPOSAL_RESULT_FLAG_RETRYABLE and attempts remain
 *      (min(request.max_attempts or provider.max_retries + 1,
 *      config.max_attempts_cap)); the deadline is checked before every
 *      attempt; there is no unbounded or recursive retry. HANDLED/DEFERRED are
 *      never retried.
 *   6. Apply default fallback if needed and record everything: append audit
 *      events (DEFAULT_DISPOSITION / PLUGIN_ATTEMPT / PLUGIN_RESULT /
 *      PLUGIN_FAILED / FALLBACK_DEFAULT) to the fault's append-only audit;
 *      emit a related fault fact with category DISPOSAL_PLUGIN_FAILED,
 *      related_fault_id = original fault id, default_action/actual_action =
 *      the effective default action, fallback_used = 1, disposition plugin
 *      id/version recorded, phase/effect_state copied consistently from the
 *      original fact (a bypass stays a bypass; a blocked pre-effect case stays
 *      blocked), and evidence describing the failure/timeout. If that fact
 *      cannot be recorded (fault table full/unavailable), the result sets
 *      FOLLOWUP_UNRECORDED and the call fails closed; the host never claims
 *      the failure was recorded.
 *   7. Return a result describing binding state, default/actual action,
 *      outcome, attempts, timeout/fallback flags, follow-up fact id and
 *      deadline/elapsed time. The original operation is always reported as
 *      still blocked/contained (original_blocked = 1); there is no success
 *      outcome for the blocked operation.
 *
 * Never: invoke a plugin before the fact is recorded; allow/exempt/unblock;
 * change type/authorization/constraint/mode judgments; delete/suppress/alter a
 * fault fact; run a plugin with no binding (unless explicitly bound); recurse
 * into the host; retry without bound; claim a timed-out/deferred/failed plugin
 * was handled; report a default disposition as "no fault" or "completed".
 *
 * Error/detail mapping (closed lv_err/lv_reason set; stable tokens):
 *   invalid args/struct_size/flags/reserved/NULL required context/clock
 *       -> LV_E_INTERNAL / LV_REASON_INTERNAL (disposal.args)
 *   unknown fault id -> LV_E_STALE_HANDLE / LV_REASON_HANDLE_STALE
 *       (disposal.fault_unknown)
 *   missing/invalid deadline -> LV_E_INTERNAL (disposal.deadline_missing)
 *   binding lookup storage failure -> default applied + flag
 *       BINDING_UNAVAILABLE; call returns LV_OK with default_applied = 1 and
 *       the explicit binding-unavailable detail/flag (the disposition path
 *       succeeded as default; the storage fault itself is a separate fact)
 *   provider unavailable/mismatch/guard missing -> fallback default; call
 *       returns LV_E_NOT_READY / LV_REASON_NOT_READY (disposal.provider_unavailable)
 *       or LV_E_OUT_OF_SCOPE (disposal.provider_mismatch) with fallback_used=1
 *       and the follow-up fact recorded when possible; if the follow-up fact is
 *       unrecorded -> LV_E_ARENA_FULL / LV_REASON_FAULT_LOG_FULL
 *       (disposal.followup_unrecorded) and FOLLOWUP_UNRECORDED.
 *   plugin FAILED/over-deadline -> fallback default; LV_E_NOT_READY
 *       (disposal.plugin_failed / disposal.plugin_timeout) with fallback_used=1;
 *       follow-up fact recorded or FOLLOWUP_UNRECORDED.
 *   plugin HANDLED/DEFERRED -> LV_OK with outcome HANDLED/DEFERRED,
 *       default_applied=0 (when plugin path taken), original_blocked=1;
 *       DEFERRED is not done and retains responsibility.
 *   absent/corrupt/expired/revoked binding or explicit kernel default ->
 *       LV_OK with default_applied=1, corresponding state/flags, follow-up none.
 *   audit append full -> LV_E_ARENA_FULL / LV_REASON_CAPACITY
 *       (disposal.capacity); fact remains recorded; result flags note it.
 *   host invoked reentrantly -> LV_E_NOT_READY / LV_REASON_NOT_READY
 *       (disposal.reentrant)
 */

#ifndef LVMPS_KERNEL_DISPOSAL_H
#define LVMPS_KERNEL_DISPOSAL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/retire.h>
#include <lvmps/kernel/store.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_DISPOSAL_HOST_API_VERSION 1u
#define LVMPS_DISPOSAL_HOST_OPS_SYMBOL "lvmps_disposal_host_ops_v1"

#define LVMPS_DISPOSAL_HOST_DETAIL_ARGS "disposal.args"
#define LVMPS_DISPOSAL_HOST_DETAIL_CAPACITY "disposal.capacity"
#define LVMPS_DISPOSAL_HOST_DETAIL_FAULT_UNKNOWN "disposal.fault_unknown"
#define LVMPS_DISPOSAL_HOST_DETAIL_DEADLINE_MISSING "disposal.deadline_missing"
#define LVMPS_DISPOSAL_HOST_DETAIL_DEADLINE_EXPIRED "disposal.deadline_expired"
#define LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_UNAVAILABLE "disposal.provider_unavailable"
#define LVMPS_DISPOSAL_HOST_DETAIL_PROVIDER_MISMATCH "disposal.provider_mismatch"
#define LVMPS_DISPOSAL_HOST_DETAIL_GUARD_UNAVAILABLE "disposal.guard_unavailable"
#define LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_FAILED "disposal.plugin_failed"
#define LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_TIMEOUT "disposal.plugin_timeout"
#define LVMPS_DISPOSAL_HOST_DETAIL_PLUGIN_DEFERRED "disposal.plugin_deferred"
#define LVMPS_DISPOSAL_HOST_DETAIL_FALLBACK_DEFAULT "disposal.fallback_default"
#define LVMPS_DISPOSAL_HOST_DETAIL_FOLLOWUP_UNRECORDED "disposal.followup_unrecorded"
#define LVMPS_DISPOSAL_HOST_DETAIL_REENTRANT "disposal.reentrant"
#define LVMPS_DISPOSAL_HOST_DETAIL_BINDING_STATE "disposal.binding_state"

typedef struct lv_disposal_host lv_disposal_host;

/* Provider resolution callback. Called for an ACTIVE PLUGIN DisposalBinding.
 * The host supplies the validated binding; the callback returns the loaded
 * provider v1 and/or extended ops pointer plus its load id/cell. Pointers are
 * valid while the plugin remains loaded and a retire guard hold is held; the
 * host never caches them across unload. A callback failure/absent ops means
 * provider unavailable -> fallback default + follow-up fact. */
typedef lv_err (*lv_disposal_provider_resolve_fn)(
    void *ctx, const lv_binding_record *binding,
    const lv_disposal_ops **out_v1, const lv_disposal_ext_ops **out_ext,
    uint64_t *out_load_id, lv_cell_id *out_cell, lv_diag *diag);

typedef struct lv_disposal_host_config {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    lv_arena *arena;               /* required */
    const lv_faults_ops *faults;   /* required: append-only facts/audit */
    lv_faults *faults_handle;      /* required */
    const lv_store_ops *store;     /* required: DisposalBinding lookup */
    lv_store *store_handle;        /* required */
    const lv_retire_guard_ops *retire; /* required for plugin bindings; NULL -> plugin path falls back to default with follow-up fact */
    lv_disposal_provider_resolve_fn resolve_provider; /* required for plugin bindings */
    void *resolve_ctx;
    uint64_t host_id_hash;         /* non-zero host identity */
    uint64_t default_timeout_ns;   /* 0 = none; used when request and fact deadlines are zero */
    uint32_t default_budget_steps; /* >= 1; used when request budget is zero */
    uint32_t max_attempts_cap;     /* >= 1; hard upper bound on attempts incl. first */
    lv_err (*clock)(void *ctx, lv_mono_time *out); /* required */
    void *clock_ctx;
    uint64_t reserved;
} lv_disposal_host_config;

enum {
    LV_DISPOSAL_HOST_REQUEST_FLAG_NONE = 0,
    LV_DISPOSAL_HOST_REQUEST_FLAG_RESERVED_MASK = 0u
};

typedef struct lv_disposal_host_request {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    uint64_t fault_id; /* existing full fault fact; checked before any plugin call */
    lv_binding_key binding_key; /* optional explicit resolution key; scope == 0 => host resolves CELL/COMPONENT/DOMAIN/KERNEL_COMPONENT */
    lv_mono_time deadline; /* response deadline; 0 => fact.response_deadline => now + default_timeout_ns */
    uint32_t budget_steps; /* 0 => default_budget_steps */
    uint32_t max_attempts; /* 0 => provider max_retries + 1 capped by max_attempts_cap; 1 = single attempt */
    lv_cell_id requester;  /* optional */
    uint64_t requester_id_hash; /* optional requester identity */
    lv_evidence evidence;  /* optional caller evidence for the audit */
    uint64_t reserved;
} lv_disposal_host_request;

enum {
    LV_DISPOSAL_HOST_RESULT_FLAG_NONE = 0,
    LV_DISPOSAL_HOST_RESULT_FLAG_DEFAULT_APPLIED = 1u << 0,      /* kernel default action in force */
    LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_ABSENT = 1u << 1,
    LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_CORRUPT = 1u << 2,
    LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_EXPIRED = 1u << 3,
    LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_REVOKED = 1u << 4,
    LV_DISPOSAL_HOST_RESULT_FLAG_BINDING_UNAVAILABLE = 1u << 5,  /* store/lookup unavailable; default applied */
    LV_DISPOSAL_HOST_RESULT_FLAG_EXPLICIT_DEFAULT = 1u << 6,     /* ACTIVE kernel-default binding record */
    LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_UNAVAILABLE = 1u << 7,
    LV_DISPOSAL_HOST_RESULT_FLAG_PROVIDER_MISMATCH = 1u << 8,
    LV_DISPOSAL_HOST_RESULT_FLAG_GUARD_UNAVAILABLE = 1u << 9,
    LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_HANDLED = 1u << 10,
    LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_DEFERRED = 1u << 11,
    LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_FAILED = 1u << 12,
    LV_DISPOSAL_HOST_RESULT_FLAG_PLUGIN_TIMEOUT = 1u << 13,
    LV_DISPOSAL_HOST_RESULT_FLAG_FALLBACK_DEFAULT = 1u << 14,
    LV_DISPOSAL_HOST_RESULT_FLAG_RETRY_EXHAUSTED = 1u << 15,
    LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_RECORDED = 1u << 16,
    LV_DISPOSAL_HOST_RESULT_FLAG_FOLLOWUP_UNRECORDED = 1u << 17,
    LV_DISPOSAL_HOST_RESULT_FLAG_REENTRANT = 1u << 18,
    LV_DISPOSAL_HOST_RESULT_FLAG_AUDIT_INCOMPLETE = 1u << 19,
    LV_DISPOSAL_HOST_RESULT_FLAG_STILL_BLOCKED = 1u << 20,       /* always set: operation remains blocked/contained */
    LV_DISPOSAL_HOST_RESULT_FLAG_RESERVED_MASK = ~0x1FFFFFu
};

typedef struct lv_disposal_host_result {
    uint32_t struct_size;
    uint32_t flags; /* LV_DISPOSAL_HOST_RESULT_FLAG_* */
    uint32_t binding_state; /* lv_binding_state; 0 = unavailable/unknown */
    uint32_t binding_kind;  /* lv_binding_disposal_kind; 0 if absent/corrupt/unavailable */
    uint32_t default_action;/* lv_fault_action from the kernel default table */
    uint32_t actual_action; /* lv_fault_action in force after handling */
    uint32_t outcome;       /* lv_disposal_outcome (HANDLED/DEFERRED/FAILED; default-only = HANDLED with DEFAULT_APPLIED) */
    uint32_t fallback_used; /* 1 iff default applied because plugin failed/timed out/unavailable */
    uint32_t timed_out;     /* 1 iff deadline missed/expired */
    uint32_t attempts;      /* plugin attempts actually made (0 if no plugin invoked) */
    uint32_t default_applied;/* 1 iff the kernel default action is in force */
    uint32_t original_blocked;/* always 1: the original operation remains blocked/contained */
    uint64_t fault_id;
    uint64_t followup_fault_id; /* related DISPOSAL_PLUGIN_FAILED fact or 0 */
    uint64_t binding_hash;      /* resolved binding content hash; 0 if none */
    uint64_t binding_generation;
    uint64_t provider_id_hash;  /* 0 if no plugin invoked */
    uint32_t provider_version;
    uint32_t provider_path;     /* lv_disposal_path_class; 0 if none */
    lv_mono_time deadline;
    lv_mono_time now;
    uint64_t elapsed_ns;
    lv_evidence evidence;
    lv_diag diag;
    uint64_t reserved2;
} lv_disposal_host_result;

typedef struct lv_disposal_host_stats {
    uint64_t handled;
    uint64_t default_no_binding;
    uint64_t explicit_default;
    uint64_t binding_corrupt;
    uint64_t binding_expired_revoked;
    uint64_t binding_unavailable;
    uint64_t provider_unavailable;
    uint64_t plugin_invocations;
    uint64_t plugin_handled;
    uint64_t plugin_deferred;
    uint64_t plugin_failed;
    uint64_t plugin_timeouts;
    uint64_t fallbacks;
    uint64_t followups_recorded;
    uint64_t followups_unrecorded;
    uint64_t reentrant_rejects;
    uint64_t audit_append_failures;
} lv_disposal_host_stats;

typedef struct lv_disposal_host_ops {
    uint32_t api_version; /* LVMPS_DISPOSAL_HOST_API_VERSION */
    uint32_t struct_size;
    void *ctx;

    lv_err (*open)(void *ctx, const lv_disposal_host_config *cfg,
                   lv_disposal_host **out, lv_diag *diag);
    lv_err (*close)(lv_disposal_host *host, lv_diag *diag);

    /* Handle one existing fault fact (post-block only). See order above.
     * The original operation remains blocked/contained; there is no allow
     * result. */
    lv_err (*handle)(lv_disposal_host *host,
                     const lv_disposal_host_request *request,
                     lv_disposal_host_result *out, lv_diag *diag);

    /* Resolve the current DisposalBinding for a fact without invoking a
     * plugin (read-only observation; same scope order as handle). Returns
     * out_state via lv_binding_validation. Missing -> E_NOT_READY/binding.absent;
     * corrupt -> E_TYPE_MISMATCH/binding.corrupt. */
    lv_err (*get_binding)(const lv_disposal_host *host, uint64_t fault_id,
                          const lv_mono_time *now,
                          lv_binding_validation *out_state,
                          lv_binding_record *out, lv_diag *diag);

    lv_err (*stats)(const lv_disposal_host *host,
                    lv_disposal_host_stats *out, lv_diag *diag);
} lv_disposal_host_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_DISPOSAL_H */

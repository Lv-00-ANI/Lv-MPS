/* lv-MPS v1.11 internal header: kernel default authorization model (M4).
 *
 * Private to the src/v111/kernel/auth sources and the kplug.kernel_auth host bridge in
 * src/v111/kernel/auth/auth_service.c. Never included by public headers or
 * user plugins.
 *
 * The model implements the M4 addendum of kernel/auth.h: P/T/B/L records,
 * parent-delegated and independent multi-source grants, revocation/expiry/
 * response deadlines, policy versions and compiled decision plans, cross-object
 * OP facts decisions, the AuthBinding provider host and lifecycle handling.
 * State is per model instance (one per kplug.kernel_auth mapping); the single
 * model mutex serializes control-plane operations. The AUTH hook takes the
 * mutex for its bounded lookup/decision (no allocation, no syscall on the fast
 * kernel-default path); slow user providers are called outside the lock.
 */
#ifndef LVMPS_INTERNAL_AUTH_MODEL_H
#define LVMPS_INTERNAL_AUTH_MODEL_H

#include <lvmps/common.h>
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/binding.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>

#include <pthread.h>
#include <stdatomic.h>

#include "../binding/binding_internal.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_AUTH_COMPONENT "lvmps.kernel.auth"
#define LVMPS_AUTH_SERVICE_PROTOCOL_VERSION 1u
#define LVMPS_AUTH_MAX_P 16u
#define LVMPS_AUTH_MAX_GRANT_ENTRIES 256u
#define LVMPS_AUTH_MAX_B 128u
#define LVMPS_AUTH_MAX_PLANS 128u
#define LVMPS_AUTH_MAX_LEDGERS 128u
#define LVMPS_AUTH_MAX_PROVIDERS 128u
#define LVMPS_AUTH_MAX_MARKS 64u

/* Extra internal detail tokens (not part of the frozen public token set; used
 * only where the public error table does not name a more specific token). */
#define LVMPS_AUTH_DETAIL_DENIED "auth.denied"
#define LVMPS_AUTH_DETAIL_NO_COVERAGE "auth.no_coverage"
#define LVMPS_AUTH_DETAIL_EXPIRED "auth.grant_expired"
#define LVMPS_AUTH_DETAIL_CELL_STOPPED "auth.cell_stopped"
#define LVMPS_AUTH_DETAIL_CLOCK "auth.clock"

/* Lifecycle marks on the auth model (not permission bits). */
enum {
    AUTH_MARK_NONE = 0,
    AUTH_MARK_BLOCKED = 1u << 0,     /* stop/admission_closed/end/failed/destroyed */
    AUTH_MARK_STALE = 1u << 1,       /* reauth/new generation/new image */
    AUTH_MARK_TRANSFERRED = 1u << 2  /* owner transferred (same generation) */
};

typedef struct auth_p_slot {
    bool used;
    lv_auth_capability_snapshot snap; /* cp points to cp[] */
    lv_allow_entry cp[LVMPS_AUTH_MAX_CP_ENTRIES];
} auth_p_slot;

typedef struct auth_grant_entry {
    bool used;
    bool revoked;
    bool stale; /* invalidated by lifecycle (reauth/new gen/stop/destroy) */
    bool expired_counted;
    lv_auth_grant g; /* ct points to ct[]; authority_proof points to proof[] */
    lv_allow_entry ct[LVMPS_AUTH_MAX_CT_ENTRIES];
    uint8_t proof[LVMPS_BINDING_PROOF_MAX];
    uint64_t content_hash;
} auth_grant_entry;

typedef struct auth_b_entry {
    bool used;
    lv_auth_local_binding b;
} auth_b_entry;

typedef struct auth_plan_entry {
    bool used;
    lv_auth_decision_plan p;
} auth_plan_entry;

typedef struct auth_ledger_entry {
    bool used;
    lv_auth_runtime_ledger l;
    uint64_t consumed_units;
    uint64_t pending_convergence_ops;
    lv_mono_time response_deadline;
    uint64_t last_converged_op_seq;
} auth_ledger_entry;

typedef struct auth_provider_side {
    bool used;
    lv_binding_key key;
    uint64_t generation;
    uint64_t content_hash;
    uint32_t auth_kind;
    uint64_t provider_id_hash;
    uint32_t provider_version;
    const lv_auth_ops *v1;
    const lv_auth_m4_ops *m4;
    uint64_t load_id;
    uint64_t hold_id;
} auth_provider_side;

/* AuthBinding lifecycle causes carried by the binding-change notifier
 * (L0-M4-09): bind replaced/new generation, unbind/revocation, or the bound
 * provider became unavailable (provider lifecycle invalidation). */
#ifndef LVMPS_AUTH_BINDING_CAUSE_DEFINED
#define LVMPS_AUTH_BINDING_CAUSE_DEFINED
enum {
    LV_AUTH_BINDING_CAUSE_REPLACED = 1,
    LV_AUTH_BINDING_CAUSE_REVOKED = 2,
    LV_AUTH_BINDING_CAUSE_UNAVAILABLE = 3
};
#endif

#ifndef LVMPS_AUTH_BINDING_NOTIFY_FN_DEFINED
#define LVMPS_AUTH_BINDING_NOTIFY_FN_DEFINED
typedef void (*lv_auth_binding_notify_fn)(
    void *ctx, const lv_binding_key *key, uint64_t old_generation,
    uint64_t old_content_hash, uint64_t new_generation,
    uint64_t new_content_hash, uint32_t cause);
#endif

typedef struct auth_cell_mark {
    bool used;
    lv_cell_id cell;
    uint32_t flags;
} auth_cell_mark;

/* One decision source evaluation. */
typedef struct auth_source_eval {
    uint32_t source_kind; /* lv_auth_source_kind */
    lv_tri verdict;       /* LEGAL=allow, PROBLEM=deny, UNDECIDABLE=no coverage */
    bool matched;
    uint64_t grant_id;
    uint64_t auth_version;
    uint64_t issuer_id_hash;
    lv_err status;
    lv_reason reason;
    const char *detail;
    bool allow_source;
    bool deny_source;
    bool unavailable;
    bool depth_exceeded; /* delegated parent chain exceeded the named bound */
} auth_source_eval;

/* One effective grant candidate collected for a query. */
typedef struct auth_source_ref {
    auth_grant_entry *entry;
    uint64_t grant_id;
    uint64_t auth_version;
    bool pinned;
} auth_source_ref;

#define AUTH_MAX_SOURCES LVMPS_AUTH_MAX_SOURCES

struct auth_model_state {
    lv_kernel_auth_model_ops ops; /* first: ops.ctx == state */
    pthread_mutex_t lock;
    bool active;
    bool strict_hot;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    lv_binding_store *store;

    /* P */
    uint64_t next_p_version;
    auth_p_slot p[LVMPS_AUTH_MAX_P];

    /* T */
    uint64_t next_grant_id;
    auth_grant_entry grants[LVMPS_AUTH_MAX_GRANT_ENTRIES];

    /* B / ledger */
    uint64_t next_effective_gen;
    /* M10.3: set (once) when any M4 B binding has been installed. The AUTH
     * hook's M1 compatibility fast path reads this atomically: while zero no
     * B exists, so lvmps_auth_model_has_b() can answer false without taking
     * the model mutex. Once set it always falls back to the locked scan. */
    _Atomic uint32_t b_ever_used;
    auth_b_entry b[LVMPS_AUTH_MAX_B];
    auth_ledger_entry ledgers[LVMPS_AUTH_MAX_LEDGERS];

    /* policy */
    uint64_t policy_version;       /* 0 = implicit empty policy */
    uint64_t policy_generation;    /* monotonic; 0 until first install */
    uint64_t prev_policy_version;
    uint64_t policy_hash;
    uint64_t policy_installed_ns;
    uint64_t policy_boot_gen;

    /* plans */
    uint64_t next_plan_version;
    auth_plan_entry plans[LVMPS_AUTH_MAX_PLANS];

    /* provider binding side table */
    auth_provider_side prov[LVMPS_AUTH_MAX_PROVIDERS];

    /* lifecycle marks */
    auth_cell_mark marks[LVMPS_AUTH_MAX_MARKS];

    /* AuthBinding lifecycle notifier (invoked outside the model lock after a
     * binding generation changes; used by the wrapper to revalidate
     * DOMAIN_AUTH_PLUGIN ModeGrants, L0-M4-09). */
    lv_auth_binding_notify_fn binding_notify;
    void *binding_notify_ctx;

    /* stats */
    lv_auth_model_stats st;
};

/* ---- model lifecycle (auth_model.c) ---- */
lv_err lvmps_auth_model_create(const lv_kernel_plugin_env *env,
                               void **out_state,
                               lv_kernel_auth_model_ops **out_ops);
lv_err lvmps_auth_model_destroy(void *state);
void lvmps_auth_model_set_strict_hot(void *state, bool strict);
void lvmps_auth_model_set_binding_notifier(void *state,
                                           lv_auth_binding_notify_fn notify,
                                           void *ctx);

/* ---- shared helpers (auth_model.c) ---- */
lv_err lvmps_auth_model_now(lv_mono_time *out);
bool lvmps_auth_model_cell_blocked_locked(const struct auth_model_state *st,
                                          const lv_cell_id *cell);
bool lvmps_auth_model_chain_ready_locked(const struct auth_model_state *st,
                                         const lv_cell_id *cell);
lv_err lvmps_auth_model_cell_ready_locked(const struct auth_model_state *st,
                                          const lv_cell_id *cell,
                                          bool require_running);
auth_grant_entry *lvmps_auth_model_grant_latest_locked(
    struct auth_model_state *st, uint64_t grant_id);
auth_grant_entry *lvmps_auth_model_grant_exact_locked(
    struct auth_model_state *st, uint64_t grant_id, uint64_t auth_version);
bool lvmps_auth_model_grant_is_current_locked(const struct auth_model_state *st,
                                              const auth_grant_entry *e);
bool lvmps_auth_model_grant_expired_locked(const struct auth_model_state *st,
                                           const auth_grant_entry *e,
                                           const lv_mono_time *now);
void lvmps_auth_model_grant_output(const struct auth_model_state *st,
                                   const auth_grant_entry *e,
                                   const lv_mono_time *now,
                                   bool is_latest, lv_auth_grant *out);
auth_b_entry *lvmps_auth_model_find_b_locked(struct auth_model_state *st,
                                             const lv_cell_id *subject);
auth_ledger_entry *lvmps_auth_model_find_ledger_locked(
    struct auth_model_state *st, const lv_cell_id *subject);
auth_plan_entry *lvmps_auth_model_find_plan_locked(struct auth_model_state *st,
                                                  const lv_cell_id *subject);
void lvmps_auth_model_mark_cell_locked(struct auth_model_state *st,
                                      const lv_cell_id *cell, uint32_t flags);
void lvmps_auth_model_invalidate_grants_locked(struct auth_model_state *st,
                                               const lv_cell_id *cell,
                                               bool delegated_only);
void lvmps_auth_model_drop_b_locked(struct auth_model_state *st,
                                    const lv_cell_id *subject, bool drop_ledger);
void lvmps_auth_model_note_convergence_locked(struct auth_model_state *st,
                                              const lv_cell_id *subject,
                                              lv_mono_time deadline);

/* Resolve the AuthBinding that governs a subject Cell: CELL scope first, then
 * DOMAIN scope where domain = instance of the subject's root ancestor Cell.
 * On success out_binding/out_side are filled; side may be NULL for kernel
 * default bindings or when the caller does not need the ops pointers. */
lv_err lvmps_auth_model_resolve_actor_binding_locked(
    struct auth_model_state *st, const lv_cell_id *actor,
    lv_binding_record *out_binding, auth_provider_side **out_side,
    const lv_mono_time *now, lv_diag *diag);

/* ---- B / policy / plan / provider host / lifecycle (auth_model_bind.c) ---- */
lv_err lvmps_auth_model_compile_plan_locked(struct auth_model_state *st,
                                            auth_b_entry *be,
                                            uint64_t binding_hash,
                                            const lv_binding_record *binding,
                                            const lv_mono_time *now,
                                            lv_auth_decision_plan *out,
                                            lv_diag *diag);

/* ---- decisions (auth_model_decide.c) ---- */
lv_err lvmps_auth_model_decide_locked(struct auth_model_state *st,
                                      const lv_auth_query *query,
                                      lv_auth_result *out, lv_diag *diag);
lv_err lvmps_auth_model_explain_locked(struct auth_model_state *st,
                                       const lv_auth_query *query,
                                       lv_auth_source_info *out, size_t cap,
                                       size_t *out_count,
                                       lv_auth_result *out_result,
                                       lv_diag *diag);
/* AUTH hook fast-path evaluation for subjects that have a full M4 B. Returns
 * LV_OK with *out filled (LEGAL/PROBLEM/UNDECIDABLE or non-OK status), or a
 * non-OK error only for internal failure. Provider calls happen outside the
 * model lock. */
lv_err lvmps_auth_model_hook_eval_locked(struct auth_model_state *st,
                                         const lv_gate_request *request,
                                         lv_hook_decision *out);


/* ---- model ops entry points (auth_model_bind.c / auth_model_decide.c) ---- */
lv_err lvmps_auth_model_op_task_bind(void *ctx, const lv_auth_local_binding *in,
                                     lv_auth_local_binding *out, lv_diag *diag);
lv_err lvmps_auth_model_op_task_unbind(void *ctx, const lv_cell_id *subject,
                                       lv_diag *diag);
lv_err lvmps_auth_model_op_task_get_binding(void *ctx, const lv_cell_id *subject,
                                            lv_auth_local_binding *out,
                                            lv_diag *diag);
lv_err lvmps_auth_model_op_ledger_get(void *ctx, const lv_cell_id *subject,
                                      lv_auth_runtime_ledger *out, lv_diag *diag);
lv_err lvmps_auth_model_op_policy_install(void *ctx,
                                          const lv_auth_policy_spec *spec,
                                          lv_auth_policy_info *out,
                                          lv_diag *diag);
lv_err lvmps_auth_model_op_plan_compile(void *ctx, const lv_cell_id *subject,
                                        lv_auth_decision_plan *out,
                                        lv_diag *diag);
lv_err lvmps_auth_model_op_plan_get(void *ctx, const lv_cell_id *subject,
                                    lv_auth_decision_plan *out, lv_diag *diag);
lv_err lvmps_auth_model_op_decide(void *ctx, const lv_auth_query *query,
                                  lv_auth_result *out, lv_diag *diag);
lv_err lvmps_auth_model_op_explain(void *ctx, const lv_auth_query *query,
                                   lv_auth_source_info *out, size_t cap,
                                   size_t *out_count,
                                   lv_auth_result *out_result, lv_diag *diag);
lv_err lvmps_auth_model_op_bind_provider(void *ctx,
                                         const lv_binding_record *request,
                                         const lv_auth_ops *provider_ops,
                                         const lv_auth_m4_ops *m4_ops,
                                         lv_binding_record *out, lv_diag *diag);
lv_err lvmps_auth_model_op_get_provider_binding(void *ctx,
                                                const lv_binding_key *key,
                                                lv_binding_record *out,
                                                lv_diag *diag);
lv_err lvmps_auth_model_op_unbind_provider(void *ctx,
                                           const lv_binding_key *key,
                                           uint64_t expected_generation,
                                           const lv_binding_revoke_spec *spec,
                                           lv_diag *diag);
lv_err lvmps_auth_model_op_list_provider_bindings(void *ctx,
                                                  const lv_binding_key *filter,
                                                  lv_binding_record *out,
                                                  size_t cap, size_t *out_count,
                                                  lv_diag *diag);
lv_err lvmps_auth_model_op_notify_lifecycle(
    void *ctx, const lv_binding_lifecycle_event *event, lv_diag *diag);

bool lvmps_auth_model_has_b(void *state, const lv_cell_id *subject);

/* L0-M4-09: invalidate every current user AuthBinding matching a provider
 * identity (hash; version 0 = any) because the provider became unavailable /
 * its lifecycle ended. Appends REVOKED generations and notifies the binding
 * change callback outside the lock. Returns LV_OK even when no binding
 * matched; *out_invalidated (optional) receives the count. */
lv_err lvmps_auth_model_provider_unavailable(void *state,
                                             uint64_t provider_id_hash,
                                             uint32_t provider_version,
                                             lv_diag *diag);

/* Trigger the registered binding-change callback with a synthetic event
 * (zero key/generations) and the given cause so the host revalidates
 * dependent records (used when a binding is observed missing/expired/revoked
 * at admission time). No-op when no callback is registered. */
void lvmps_auth_model_kick_binding_notify(void *state, uint32_t cause);

/* ---- provider host helpers (auth_model_bind.c) ---- */
lv_err lvmps_auth_model_resolve_provider(struct auth_model_state *st,
                                         const lv_binding_key *key,
                                         lv_binding_record *out_binding,
                                         const lv_auth_ops **out_v1,
                                         const lv_auth_m4_ops **out_m4,
                                         lv_diag *diag);
lv_err lvmps_auth_model_resolve_actor(struct auth_model_state *st,
                                      const lv_cell_id *actor,
                                      lv_binding_record *out_binding,
                                      const lv_auth_ops **out_v1,
                                      const lv_auth_m4_ops **out_m4,
                                      lv_diag *diag);
lv_err lvmps_auth_model_authorize_mode_grant(
    struct auth_model_state *st, const lv_binding_record *binding,
    const lv_binding_record *grant_request,
    const lv_auth_mode_grant_facts *facts, lv_auth_result *out, lv_diag *diag);
lv_err lvmps_auth_model_subject_relation(
    struct auth_model_state *st, const lv_binding_record *grant_request,
    uint64_t *out_relation, lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_AUTH_MODEL_H */

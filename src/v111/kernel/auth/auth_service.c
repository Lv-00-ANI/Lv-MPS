/* lv-MPS v1.11 kernel default authorization service (M1 v1 ops + M4 model).
 *
 * Implements kernel/auth.h in one kplug.kernel_auth instance:
 *   - M1 surface: explicit LV_AUTH_BINDING_KERNEL_DEFAULT bindings per
 *     restricted task Cell, v1 bind/get_binding/unbind/stats (unchanged
 *     semantics and error mapping);
 *   - M4 model (auth_model*.c): P/T/B/L, multi-source delegation/independence,
 *     revocation/expiry, policy/plan, provider binding host, lifecycle;
 *   - one unified fast AUTH gate hook: a subject with a full M4 B is decided by
 *     the model/provider host; a subject with only an M1 explicit binding keeps
 *     the M1 semantics; missing/corrupt/stale never allow and never fall back.
 *
 * Per-instance state: independent tables and model, one mutex, hook token.
 * The hook performs bounded in-memory lookups/decisions; user provider
 * callbacks are invoked outside the model lock (auth_model_decide.c).
 */
#include <lvmps/kernel/auth.h>
#include <lvmps/kernel/cell.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/kernel/plugin.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "../../internal/auth/auth_internal.h"
#include "../../internal/auth/auth_model_internal.h"
#include "../../internal/assembly/assembly_lookup.h"
#include "../../internal/cell/cell_internal.h"
#include "../../internal/protocol/service_registry.h"

#define LVMPS_AUTH_COMPONENT "lvmps.kernel.auth"
#define LVMPS_AUTH_MAX_BINDINGS 256u
#define LVMPS_AUTH_HOOK_ID "kplug.kernel_auth.auth"
#define LVMPS_AUTH_HOOK_VERSION 1u
#define LVMPS_AUTH_SNAPSHOT_RETRIES 64u

/* One M1 binding slot. All shared fields are atomic so concurrent lock-free
 * readers never race with a writer; seq (even = stable, odd = write in
 * progress) validates that a multi-field snapshot is consistent. */
typedef struct auth_binding_slot {
    _Atomic uint32_t seq;
    _Atomic uint32_t used;
    _Atomic uint64_t realm;
    _Atomic uint64_t instance;
    _Atomic uint64_t generation;
    _Atomic uint32_t kind;
    _Atomic uint32_t flags;
    _Atomic uint64_t policy_version;
    _Atomic uint64_t binding_gen;
    _Atomic uint64_t task_gen;
    _Atomic uint64_t auth_version;
} auth_binding_slot;

typedef struct auth_snapshot {
    bool found;
    uint32_t kind;
    uint32_t flags;
    uint64_t policy_version;
    uint64_t binding_gen;
    uint64_t task_gen;
    uint64_t auth_version;
} auth_snapshot;

typedef struct auth_service_state auth_service_state;

/* Hook context indirection: ctx stays valid (inactive) after destroy(). */
typedef struct auth_hook_token {
    _Atomic(auth_service_state *) state;
} auth_hook_token;

struct auth_service_state {
    lv_kernel_auth_ops ops; /* first member: ops.ctx == state */
    pthread_mutex_t lock;
    _Atomic uint32_t active;
    _Atomic uint32_t binding_count;
    _Atomic uint64_t binds;
    _Atomic uint64_t allows;
    _Atomic uint64_t denies;
    _Atomic uint64_t undecidable;
    lv_cell_core *cells;
    const lv_arena *arena;
    lv_gate *gate;
    auth_hook_token *hook_token;
    uint64_t next_auth_version;
    auth_binding_slot slots[LVMPS_AUTH_MAX_BINDINGS];
    /* M4 model: independent state with its own lock and binding store. */
    void *model_state;
    lv_kernel_auth_model_ops *model_ops;
};

/* ------------------------------------------------------------- diagnostics */

static lv_err auth_fail(lv_diag *diag, lv_err err, lv_reason reason,
                        const char *location, const char *detail) {
    if (diag != NULL) {
        lvmps_diag_clear(diag);
        diag->status = err;
        diag->reason = reason;
        diag->component = LVMPS_AUTH_COMPONENT;
        diag->component_version = 1u;
        diag->location = location;
        diag->detail = detail;
    }
    return err;
}

/* --------------------------------------------------------- lock-free reads */

static bool auth_lookup(const auth_service_state *st, const lv_cell_id *task,
                        auth_snapshot *out) {
    uint32_t attempt;
    memset(out, 0, sizeof(*out));
    for (attempt = 0u; attempt < LVMPS_AUTH_SNAPSHOT_RETRIES; ++attempt) {
        uint32_t i;
        bool retry = false;
        for (i = 0u; i < LVMPS_AUTH_MAX_BINDINGS; ++i) {
            const auth_binding_slot *slot = &st->slots[i];
            uint32_t seq1 = atomic_load_explicit(&slot->seq, memory_order_acquire);
            uint32_t used;
            uint64_t realm;
            uint64_t instance;
            uint64_t generation;
            uint32_t seq2;
            if ((seq1 & 1u) != 0u) {
                retry = true;
                break;
            }
            used = atomic_load_explicit(&slot->used, memory_order_relaxed);
            realm = atomic_load_explicit(&slot->realm, memory_order_relaxed);
            instance = atomic_load_explicit(&slot->instance, memory_order_relaxed);
            generation = atomic_load_explicit(&slot->generation, memory_order_relaxed);
            if (used == 0u || realm != task->realm ||
                instance != task->instance || generation != task->generation) {
                continue;
            }
            out->kind = atomic_load_explicit(&slot->kind, memory_order_relaxed);
            out->flags = atomic_load_explicit(&slot->flags, memory_order_relaxed);
            out->policy_version =
                atomic_load_explicit(&slot->policy_version, memory_order_relaxed);
            out->binding_gen =
                atomic_load_explicit(&slot->binding_gen, memory_order_relaxed);
            out->task_gen =
                atomic_load_explicit(&slot->task_gen, memory_order_relaxed);
            out->auth_version =
                atomic_load_explicit(&slot->auth_version, memory_order_relaxed);
            atomic_thread_fence(memory_order_acquire);
            seq2 = atomic_load_explicit(&slot->seq, memory_order_acquire);
            if (seq1 != seq2 || (seq2 & 1u) != 0u) {
                retry = true;
                break;
            }
            out->found = true;
            return true;
        }
        if (!retry) {
            return true;
        }
    }
    memset(out, 0, sizeof(*out));
    return false;
}

/* ------------------------------------------------------- writer helpers */

static void auth_slot_write(auth_binding_slot *slot, bool used,
                            const lv_cell_id *task, uint32_t kind,
                            uint32_t flags, uint64_t policy_version,
                            uint64_t binding_gen, uint64_t task_gen,
                            uint64_t auth_version) {
    uint32_t seq = atomic_load_explicit(&slot->seq, memory_order_relaxed);
    atomic_store_explicit(&slot->seq, seq + 1u, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    if (used) {
        atomic_store_explicit(&slot->used, 1u, memory_order_relaxed);
        atomic_store_explicit(&slot->realm, task->realm, memory_order_relaxed);
        atomic_store_explicit(&slot->instance, task->instance,
                              memory_order_relaxed);
        atomic_store_explicit(&slot->generation, task->generation,
                              memory_order_relaxed);
    } else {
        atomic_store_explicit(&slot->used, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->realm, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->instance, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->generation, 0u, memory_order_relaxed);
    }
    atomic_store_explicit(&slot->kind, kind, memory_order_relaxed);
    atomic_store_explicit(&slot->flags, flags, memory_order_relaxed);
    atomic_store_explicit(&slot->policy_version, policy_version,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->binding_gen, binding_gen, memory_order_relaxed);
    atomic_store_explicit(&slot->task_gen, task_gen, memory_order_relaxed);
    atomic_store_explicit(&slot->auth_version, auth_version,
                          memory_order_relaxed);
    atomic_store_explicit(&slot->seq, seq + 2u, memory_order_release);
}

static void auth_reset_slots_locked(auth_service_state *st) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_BINDINGS; ++i) {
        auth_binding_slot *slot = &st->slots[i];
        atomic_store_explicit(&slot->seq, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->used, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->realm, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->instance, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->generation, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->kind, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->flags, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->policy_version, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->binding_gen, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->task_gen, 0u, memory_order_relaxed);
        atomic_store_explicit(&slot->auth_version, 0u, memory_order_relaxed);
    }
}

static auth_binding_slot *auth_find_slot_locked(auth_service_state *st,
                                                const lv_cell_id *task) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_BINDINGS; ++i) {
        auth_binding_slot *slot = &st->slots[i];
        if (atomic_load_explicit(&slot->used, memory_order_relaxed) != 0u &&
            atomic_load_explicit(&slot->realm, memory_order_relaxed) ==
                task->realm &&
            atomic_load_explicit(&slot->instance, memory_order_relaxed) ==
                task->instance &&
            atomic_load_explicit(&slot->generation, memory_order_relaxed) ==
                task->generation) {
            return slot;
        }
    }
    return NULL;
}

static auth_binding_slot *auth_free_slot_locked(auth_service_state *st) {
    uint32_t i;
    for (i = 0u; i < LVMPS_AUTH_MAX_BINDINGS; ++i) {
        auth_binding_slot *slot = &st->slots[i];
        if (atomic_load_explicit(&slot->used, memory_order_relaxed) == 0u) {
            return slot;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------- AUTH hook */

static void auth_hook_set_missing(lv_hook_decision *out, lv_reason reason,
                                  const char *detail) {
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = reason;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    lvmps_diag_clear(&out->diag);
    out->diag.status = LV_OK;
    out->diag.reason = reason;
    out->diag.component = LVMPS_AUTH_COMPONENT;
    out->diag.component_version = 1u;
    out->diag.location = "auth_hook.evaluate";
    out->diag.detail = detail;
}

static lv_err auth_hook_evaluate(void *ctx, const lv_gate_request *request,
                                 lv_hook_decision *out) {
    auth_hook_token *token = (auth_hook_token *)ctx;
    auth_service_state *st;
    auth_snapshot snap;
    bool ok;
    uint8_t evidence_bytes[32];

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_OK;
    out->reason = LV_REASON_AUTH_MISSING;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    if (request == NULL || token == NULL) {
        return LV_OK; /* fail closed */
    }
    st = atomic_load_explicit(&token->state, memory_order_acquire);
    if (st == NULL ||
        atomic_load_explicit(&st->active, memory_order_acquire) == 0u ||
        !lvmps_cell_id_valid(request->actor)) {
        if (st != NULL) {
            atomic_fetch_add_explicit(&st->undecidable, 1u,
                                      memory_order_relaxed);
        }
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_AUTH_MISSING, 0u,
                          LVMPS_AUTH_COMPONENT, "auth_hook.evaluate");
        return LV_OK;
    }

    /* M4: a subject with a full local binding B is decided by the model and
     * its provider host (B is authoritative over an M1 v1 binding). */
    if (st->model_state != NULL &&
        lvmps_auth_model_has_b(st->model_state, &request->actor)) {
        lv_err merr = lvmps_auth_model_hook_eval_locked(st->model_state,
                                                        request, out);
        if (merr != LV_OK) {
            auth_hook_set_missing(out, LV_REASON_AUTH_UNAVAILABLE,
                                  LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
        }
        return LV_OK;
    }

    /* M1 compatibility path: explicit KERNEL_DEFAULT binding + version tuple. */
    ok = auth_lookup(st, &request->actor, &snap);
    if (!ok || !snap.found ||
        snap.kind != (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT ||
        snap.flags != 0u ||
        snap.auth_version != request->versions.auth_version ||
        snap.binding_gen != request->versions.binding_gen ||
        snap.task_gen != request->versions.task_gen) {
        atomic_fetch_add_explicit(&st->undecidable, 1u,
                                  memory_order_relaxed);
        lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_AUTH_MISSING, 0u,
                          LVMPS_AUTH_COMPONENT, "auth_hook.evaluate");
        return LV_OK;
    }
    {
        uint64_t words[4];
        uint32_t w;
        words[0] = snap.policy_version;
        words[1] = snap.binding_gen;
        words[2] = snap.task_gen;
        words[3] = snap.auth_version;
        for (w = 0u; w < 4u; ++w) {
            uint64_t v = words[w];
            uint32_t b;
            for (b = 0u; b < 8u; ++b) {
                evidence_bytes[w * 8u + b] = (uint8_t)(v >> (8u * b));
            }
        }
        out->evidence.digest =
            lvmps_fnv1a64(evidence_bytes, sizeof(evidence_bytes));
    }
    atomic_fetch_add_explicit(&st->allows, 1u, memory_order_relaxed);
    out->verdict = LV_TRI_LEGAL;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    lvmps_mk_diag_set(&out->diag, LV_OK, LV_REASON_NONE, 0u,
                      LVMPS_AUTH_COMPONENT, "auth_hook.evaluate");
    return LV_OK;
}

/* ------------------------------------------------------------------ v1 ops */

static lv_err auth_op_bind(void *ctx, const lv_auth_binding_record *binding,
                           lv_auth_binding_record *out, lv_diag *diag) {
    auth_service_state *st = (auth_service_state *)ctx;
    lv_auth_binding_record in;
    lv_cell_info info;
    lv_err err;
    uint32_t kind;
    auth_binding_slot *slot;
    uint64_t version;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || binding == NULL || out == NULL) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.bind.args", "service/binding/out is NULL");
    }
    in = *binding; /* out may alias binding */
    memset(out, 0, sizeof(*out));
    if (in.struct_size != (uint32_t)sizeof(in) || in.flags != 0u ||
        in.reserved != 0u || in.reserved2 != 0u) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.bind.struct", "bad struct_size or reserved fields");
    }
    kind = in.kind;
    if (kind != (uint32_t)LV_AUTH_BINDING_KERNEL_DEFAULT) {
        return auth_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_OUT_OF_SCOPE,
                         "auth.bind.kind",
                         "M1 accepts only explicit KERNEL_DEFAULT bindings");
    }
    if (in.policy_version == 0u || in.binding_gen == 0u || in.task_gen == 0u) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.bind.versions",
                         "policy_version/binding_gen/task_gen must be non-zero");
    }
    if (!lvmps_cell_id_valid(in.task)) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.bind.task", "task Cell id is invalid");
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.bind.lock", "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return auth_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                         "auth.bind.inactive", "kernel_auth service is not active");
    }
    err = lvmps_cell_core_get(st->cells, &in.task, &info);
    if (err != LV_OK) {
        pthread_mutex_unlock(&st->lock);
        return auth_fail(diag, err,
                         err == LV_E_STALE_HANDLE ? LV_REASON_HANDLE_STALE
                                                  : LV_REASON_INTERNAL,
                         "auth.bind.cell", "task Cell lookup failed");
    }
    if (info.mode != (uint32_t)LV_MODE_RESTRICTED) {
        pthread_mutex_unlock(&st->lock);
        return auth_fail(diag, LV_E_OUT_OF_SCOPE, LV_REASON_MODE_VIOLATION,
                         "auth.bind.mode",
                         "only restricted task Cells can bind in M1");
    }
    slot = auth_find_slot_locked(st, &in.task);
    if (slot == NULL) {
        slot = auth_free_slot_locked(st);
        if (slot == NULL) {
            pthread_mutex_unlock(&st->lock);
            return auth_fail(diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                             "auth.bind.capacity",
                             "authorization binding table is full");
        }
        atomic_fetch_add_explicit(&st->binding_count, 1u,
                                  memory_order_relaxed);
    }
    version = st->next_auth_version + 1u;
    if (version == 0u) {
        version = 1u;
    }
    st->next_auth_version = version;
    auth_slot_write(slot, true, &in.task, kind, 0u, in.policy_version,
                    in.binding_gen, in.task_gen, version);
    atomic_fetch_add_explicit(&st->binds, 1u, memory_order_relaxed);
    pthread_mutex_unlock(&st->lock);

    out->struct_size = (uint32_t)sizeof(*out);
    out->kind = kind;
    out->flags = 0u;
    out->reserved = 0u;
    out->task = in.task;
    out->policy_version = in.policy_version;
    out->binding_gen = in.binding_gen;
    out->task_gen = in.task_gen;
    out->auth_version = version;
    out->reserved2 = 0u;
    return LV_OK;
}

static lv_err auth_op_get_binding(void *ctx, const lv_cell_id *task,
                                  lv_auth_binding_record *out, lv_diag *diag) {
    auth_service_state *st = (auth_service_state *)ctx;
    auth_snapshot snap;
    lv_cell_id id;
    bool ok;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || task == NULL || out == NULL) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.get_binding.args", "service/task/out is NULL");
    }
    id = *task;
    memset(out, 0, sizeof(*out));
    if (!lvmps_cell_id_valid(id)) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.get_binding.task", "task Cell id is invalid");
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.get_binding.lock", "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return auth_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                         "auth.get_binding.inactive",
                         "kernel_auth service is not active");
    }
    ok = auth_lookup(st, &id, &snap);
    pthread_mutex_unlock(&st->lock);
    if (!ok) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.get_binding.snapshot",
                         "binding snapshot could not be read consistently");
    }
    if (!snap.found) {
        return auth_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                         "auth.get_binding.missing",
                         "no explicit authorization binding for task");
    }
    out->struct_size = (uint32_t)sizeof(*out);
    out->kind = snap.kind;
    out->flags = snap.flags;
    out->reserved = 0u;
    out->task = id;
    out->policy_version = snap.policy_version;
    out->binding_gen = snap.binding_gen;
    out->task_gen = snap.task_gen;
    out->auth_version = snap.auth_version;
    out->reserved2 = 0u;
    return LV_OK;
}

static lv_err auth_op_unbind(void *ctx, const lv_cell_id *task,
                             lv_diag *diag) {
    auth_service_state *st = (auth_service_state *)ctx;
    lv_cell_id id;
    auth_binding_slot *slot;
    lv_cell_id zero;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || task == NULL) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.unbind.args", "service or task is NULL");
    }
    id = *task;
    if (!lvmps_cell_id_valid(id)) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.unbind.task", "task Cell id is invalid");
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.unbind.lock", "service lock failed");
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u) {
        pthread_mutex_unlock(&st->lock);
        return auth_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                         "auth.unbind.inactive",
                         "kernel_auth service is not active");
    }
    slot = auth_find_slot_locked(st, &id);
    if (slot == NULL) {
        pthread_mutex_unlock(&st->lock);
        return auth_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                         "auth.unbind.missing", "no binding for task");
    }
    memset(&zero, 0, sizeof(zero));
    auth_slot_write(slot, false, &zero, 0u, 0u, 0u, 0u, 0u, 0u);
    atomic_fetch_sub_explicit(&st->binding_count, 1u, memory_order_relaxed);
    pthread_mutex_unlock(&st->lock);
    return LV_OK;
}

static lv_err auth_op_stats(void *ctx, lv_kernel_auth_stats *out,
                            lv_diag *diag) {
    auth_service_state *st = (auth_service_state *)ctx;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (st == NULL || out == NULL) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.stats.args", "service or out is NULL");
    }
    if (out->struct_size != (uint32_t)sizeof(*out)) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.stats.struct", "bad struct_size");
    }
    out->bindings = atomic_load_explicit(&st->binding_count,
                                         memory_order_relaxed);
    out->binds = atomic_load_explicit(&st->binds, memory_order_relaxed);
    out->allows = atomic_load_explicit(&st->allows, memory_order_relaxed);
    out->denies = atomic_load_explicit(&st->denies, memory_order_relaxed);
    out->undecidable = atomic_load_explicit(&st->undecidable,
                                            memory_order_relaxed);
    return LV_OK;
}

/* ------------------------------------------------------ host helper calls */

static auth_service_state *as_state(void *auth_state) {
    auth_service_state *st = (auth_service_state *)auth_state;
    if (st == NULL || st->model_state == NULL) {
        return NULL;
    }
    return st;
}

lv_err lvmps_auth_service_get_model_ops(
    void *state, lv_kernel_auth_model_ops **out_model_ops) {
    auth_service_state *st = (auth_service_state *)state;
    if (out_model_ops != NULL) {
        *out_model_ops = NULL;
    }
    if (st == NULL || out_model_ops == NULL || st->model_state == NULL) {
        return LV_E_INTERNAL;
    }
    *out_model_ops = st->model_ops;
    return LV_OK;
}

lv_err lvmps_auth_service_resolve_binding(void *auth_state, uint64_t realm,
                                          uint64_t domain,
                                          lv_binding_record *out,
                                          lv_diag *diag) {
    auth_service_state *st = as_state(auth_state);
    lv_binding_key key;
    if (st == NULL || out == NULL || realm == 0u || domain == 0u) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.host.resolve_binding.args",
                         LVMPS_AUTH_DETAIL_ARGS);
    }
    memset(&key, 0, sizeof(key));
    key.scope = (uint32_t)LV_BINDING_SCOPE_DOMAIN;
    key.realm = realm;
    key.domain = domain;
    return lvmps_auth_model_resolve_provider(st->model_state, &key, out, NULL,
                                             NULL, diag);
}

lv_err lvmps_auth_service_resolve_provider(void *auth_state,
                                           const lv_binding_key *key,
                                           lv_binding_record *out_binding,
                                           const lv_auth_ops **out_v1,
                                           const lv_auth_m4_ops **out_m4,
                                           lv_diag *diag) {
    auth_service_state *st = as_state(auth_state);
    if (st == NULL) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.host.resolve_provider.inactive",
                         LVMPS_AUTH_DETAIL_ARGS);
    }
    return lvmps_auth_model_resolve_provider(st->model_state, key,
                                             out_binding, out_v1, out_m4,
                                             diag);
}

lv_err lvmps_auth_service_authorize_mode_grant(
    void *auth_state, const lv_binding_record *binding,
    const lv_binding_record *grant_request,
    const lv_auth_mode_grant_facts *facts, lv_auth_result *out,
    lv_diag *diag) {
    auth_service_state *st = as_state(auth_state);
    if (st == NULL) {
        return auth_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_UNAVAILABLE,
                         "auth.host.authorize_mode_grant.inactive",
                         LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
    }
    return lvmps_auth_model_authorize_mode_grant(st->model_state, binding,
                                                 grant_request, facts, out,
                                                 diag);
}

lv_err lvmps_auth_service_subject_relation(
    void *auth_state, const lv_binding_record *grant_request,
    uint64_t *out_relation, lv_diag *diag) {
    auth_service_state *st = as_state(auth_state);
    if (st == NULL) {
        if (out_relation != NULL) {
            *out_relation = 0u;
        }
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.host.subject_relation.inactive",
                         LVMPS_AUTH_DETAIL_ARGS);
    }
    return lvmps_auth_model_subject_relation(st->model_state, grant_request,
                                             out_relation, diag);
}

lv_err lvmps_auth_service_notify_lifecycle(
    void *auth_state, const lv_binding_lifecycle_event *event, lv_diag *diag) {
    auth_service_state *st = as_state(auth_state);
    if (st == NULL) {
        return auth_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.host.notify_lifecycle.inactive",
                         LVMPS_AUTH_DETAIL_ARGS);
    }
    return lvmps_auth_model_op_notify_lifecycle(st->model_state, event, diag);
}

/* ------------------------------------------- L0-M4-09 binding lifecycle */

lv_err lvmps_auth_service_set_binding_notifier(
    void *state, lv_auth_binding_notify_fn notify, void *ctx) {
    auth_service_state *st = as_state(state);
    if (st == NULL) {
        return auth_fail(NULL, LV_E_INTERNAL, LV_REASON_INTERNAL,
                         "auth.host.set_binding_notifier.inactive",
                         LVMPS_AUTH_DETAIL_ARGS);
    }
    lvmps_auth_model_set_binding_notifier(st->model_state, notify, ctx);
    return LV_OK;
}

lv_err lvmps_auth_service_provider_unavailable(void *state,
                                               uint64_t provider_id_hash,
                                               uint32_t provider_version,
                                               lv_diag *diag) {
    auth_service_state *st = as_state(state);
    if (st == NULL) {
        return auth_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_UNAVAILABLE,
                         "auth.host.provider_unavailable.inactive",
                         LVMPS_AUTH_DETAIL_PROVIDER_UNAVAILABLE);
    }
    return lvmps_auth_model_provider_unavailable(st->model_state,
                                                 provider_id_hash,
                                                 provider_version, diag);
}

/* ---------------------------------------- assembly lookup / observation */

const lv_kernel_auth_ops *lvmps_auth_service_ops_for(const lv_arena *arena,
                                                     lv_cell_core *cells,
                                                     lv_gate *gate) {
    return (const lv_kernel_auth_ops *)lvmps_host_service_lookup(
        (uint32_t)LV_HOST_SVC_AUTH, arena, cells, gate);
}

static lv_err auth_obs_fail(lv_diag *diag, lv_err err, lv_reason reason,
                            const char *loc, const char *detail) {
    return auth_fail(diag, err, reason, loc, detail);
}

lv_err lvmps_auth_service_observe_actor(void *auth_state,
                                         const lv_cell_id *actor,
                                         lvmps_auth_actor_observation *out,
                                         lv_diag *diag) {
    auth_service_state *st = as_state(auth_state);
    lv_diag rd;
    auth_snapshot snap;
    bool ok;
    lv_err err;

    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
        out->struct_size = (uint32_t)sizeof(*out);
    }
    if (st == NULL || actor == NULL || out == NULL ||
        !lvmps_cell_id_valid(*actor)) {
        return auth_obs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "auth.observe.args", LVMPS_AUTH_DETAIL_ARGS);
    }
    if (atomic_load_explicit(&st->active, memory_order_acquire) == 0u ||
        st->model_state == NULL || st->model_ops == NULL) {
        return auth_obs_fail(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                             "auth.observe.inactive",
                             "kernel_auth service is not active");
    }
    /* M4: an installed local binding B is authoritative over an M1 snapshot.
     * The backing AuthBinding is re-resolved so missing/corrupt/expired/
     * revoked/provider-unavailable are reported with the auth mapping. */
    if (lvmps_auth_model_has_b(st->model_state, actor)) {
        lv_auth_local_binding lb;
        lv_binding_record rec;
        memset(&lb, 0, sizeof(lb));
        lb.struct_size = (uint32_t)sizeof(lb);
        lvmps_diag_clear(&rd);
        err = st->model_ops->task_get_binding(st->model_ops->ctx, actor, &lb,
                                               &rd);
        if (err != LV_OK) {
            if (diag != NULL) {
                *diag = rd;
            }
            return err;
        }
        memset(&rec, 0, sizeof(rec));
        lvmps_diag_clear(&rd);
        err = lvmps_auth_model_resolve_actor(st->model_state, actor, &rec,
                                              NULL, NULL, &rd);
        if (err != LV_OK) {
            if (diag != NULL) {
                *diag = rd;
            }
            return err;
        }
        out->source = (uint32_t)LVMPS_AUTH_ACTOR_SOURCE_M4_BINDING;
        out->binding_kind = rec.u.auth.auth_kind;
        out->flags = 0u;
        out->auth_version = lb.auth_version;
        out->binding_gen = lb.binding_gen;
        out->task_gen = lb.task_gen;
        out->observed_generation = rec.record_generation;
        out->content_hash = rec.content_hash;
        if (diag != NULL) {
            lvmps_diag_clear(diag);
        }
        return LV_OK;
    }
    /* M1 explicit snapshot (installed kernel-default task binding). */
    ok = auth_lookup(st, actor, &snap);
    if (!ok) {
        return auth_obs_fail(diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                             "auth.observe.snapshot",
                             "binding snapshot could not be read");
    }
    if (snap.found) {
        out->source = (uint32_t)LVMPS_AUTH_ACTOR_SOURCE_M1_BINDING;
        out->binding_kind = snap.kind;
        out->flags = snap.flags;
        out->auth_version = snap.auth_version;
        out->binding_gen = snap.binding_gen;
        out->task_gen = snap.task_gen;
        out->observed_generation = 0u;
        out->content_hash = 0u;
        if (diag != NULL) {
            lvmps_diag_clear(diag);
        }
        return LV_OK;
    }
    /* Distinguish a present-but-bad domain AuthBinding from genuine absence. */
    memset(&rd, 0, sizeof(rd));
    {
        lv_binding_record rec;
        memset(&rec, 0, sizeof(rec));
        err = lvmps_auth_model_resolve_actor(st->model_state, actor, &rec,
                                              NULL, NULL, &rd);
        if (err != LV_OK) {
            if (diag != NULL) {
                *diag = rd;
            }
            return err;
        }
    }
    /* A live AuthBinding without an installed local binding B cannot
     * authorize the gate AUTH hook: fail closed as missing authorization. */
    return auth_obs_fail(diag, LV_E_NOT_READY, LV_REASON_AUTH_MISSING,
                         "auth.observe.missing",
                         "no installed authorization snapshot for actor");
}
/* -------------------------------------------------------------- lifetime */

lv_err lvmps_auth_service_create(const lv_kernel_plugin_env *env,
                                 void **out_state,
                                 lv_kernel_auth_ops **out_ops) {
    auth_service_state *st;
    auth_hook_token *token;
    lv_gate_hook hook;
    lv_diag diag;
    lv_err err;

    if (out_state != NULL) {
        *out_state = NULL;
    }
    if (out_ops != NULL) {
        *out_ops = NULL;
    }
    if (env == NULL || out_state == NULL || out_ops == NULL ||
        env->api_version != LVMPS_KERNEL_PLUGIN_API_VERSION ||
        env->struct_size < (uint32_t)sizeof(*env)) {
        return LV_E_INTERNAL;
    }
    if (env->gate == NULL || env->cells == NULL) {
        return LV_E_NOT_READY; /* fail closed: no gate/cells, no hook */
    }
    st = (auth_service_state *)calloc(1u, sizeof(*st));
    if (st == NULL) {
        return LV_E_ARENA_FULL;
    }
    token = (auth_hook_token *)calloc(1u, sizeof(*token));
    if (token == NULL) {
        free(st);
        return LV_E_ARENA_FULL;
    }
    if (pthread_mutex_init(&st->lock, NULL) != 0) {
        free(token);
        free(st);
        return LV_E_INTERNAL;
    }
    st->ops.api_version = LVMPS_KERNEL_AUTH_API_VERSION;
    st->ops.struct_size = (uint32_t)sizeof(lv_kernel_auth_ops);
    st->ops.ctx = st;
    st->ops.bind = auth_op_bind;
    st->ops.get_binding = auth_op_get_binding;
    st->ops.unbind = auth_op_unbind;
    st->ops.stats = auth_op_stats;
    st->cells = env->cells;
    st->arena = env->arena;
    st->gate = env->gate;
    st->hook_token = token;
    auth_reset_slots_locked(st);

    err = lvmps_auth_model_create(env, &st->model_state, &st->model_ops);
    if (err != LV_OK) {
        (void)pthread_mutex_destroy(&st->lock);
        free(token);
        free(st);
        return err;
    }

    memset(&hook, 0, sizeof(hook));
    hook.api_version = LVMPS_GATE_HOOK_API_VERSION;
    hook.kind = (uint32_t)LV_GATE_HOOK_AUTH;
    hook.path_class = (uint32_t)LV_HOOK_PATH_FAST;
    hook.flags = 0u;
    hook.id = LVMPS_AUTH_HOOK_ID;
    hook.id_hash = lvmps_fnv1a64(LVMPS_AUTH_HOOK_ID,
                                 strlen(LVMPS_AUTH_HOOK_ID));
    hook.version = LVMPS_AUTH_HOOK_VERSION;
    hook.ctx = token;
    hook.evaluate = auth_hook_evaluate;
    lvmps_diag_clear(&diag);
    err = lvmps_gate_add_hook(env->gate, &hook, &diag);
    if (err != LV_OK) {
        (void)lvmps_auth_model_destroy(st->model_state);
        (void)pthread_mutex_destroy(&st->lock);
        free(token);
        free(st);
        return err;
    }
    err = lvmps_host_service_register((uint32_t)LV_HOST_SVC_AUTH, &st->ops,
                                      st->arena, st->cells, st->gate);
    if (err != LV_OK) {
        (void)lvmps_auth_model_destroy(st->model_state);
        (void)pthread_mutex_destroy(&st->lock);
        /* The gate hook token must stay allocated with a NULL state. */
        free(st);
        return err;
    }
    atomic_store_explicit(&token->state, st, memory_order_release);
    atomic_store_explicit(&st->active, 1u, memory_order_release);
    *out_state = st;
    *out_ops = &st->ops;
    return LV_OK;
}

lv_err lvmps_auth_service_destroy(void *state) {
    auth_service_state *st = (auth_service_state *)state;
    auth_hook_token *token;
    void *model_state;

    if (st == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&st->lock) != 0) {
        return LV_E_INTERNAL;
    }
    atomic_store_explicit(&st->active, 0u, memory_order_release);
    lvmps_host_service_unregister((uint32_t)LV_HOST_SVC_AUTH, &st->ops);
    auth_reset_slots_locked(st);
    atomic_store_explicit(&st->binding_count, 0u, memory_order_relaxed);
    st->cells = NULL;
    token = st->hook_token;
    st->hook_token = NULL;
    model_state = st->model_state;
    st->model_state = NULL;
    st->model_ops = NULL;
    pthread_mutex_unlock(&st->lock);
    if (token != NULL) {
        /* Keep the token allocated: an M1 gate hook cannot be removed, so a
         * stale hook must observe inactive instead of freed state. */
        atomic_store_explicit(&token->state, NULL, memory_order_release);
    }
    if (model_state != NULL) {
        (void)lvmps_auth_model_destroy(model_state);
    }
    (void)pthread_mutex_destroy(&st->lock);
    free(st);
    return LV_OK;
}

/* lv-MPS v1.11 M7: bridge core (sessions, handle identity accounting,
 * diagnostics, C identity bridge, call shape validation).
 *
 * Design invariants (see README.md for the full contract):
 *   - One bridge instance is one language session. Language runtimes are
 *     shared at the Python layer (bridge_python.c); handle accounts are
 *     per session and keyed by (language, complete lv_handle identity).
 *   - Every inbound handle occurrence reserves one count BEFORE any target
 *     code runs; every outbound handle occurrence must match an occurrence
 *     reserved by the same call (identity equality, not value summary) and is
 *     released only after the full output has been validated and written.
 *     Whatever happens, all holds of a call are released before it returns.
 *   - No bridge lock is held while CPython or a target runs. Handle account
 *     operations are leaf critical sections.
 *   - Failure mapping is explicit (closed error set + lv_reason); no failure
 *     is converted into LV_OK and no partial writeback is reported as success.
 *   - The C identity bridge is the fast path (no interpreter, no allocation):
 *     it validates the call/value/handles and copies the canonical args value
 *     unchanged to the caller-provided out buffer, with full handle accounting.
 *
 * ASCII-only by contract.
 */
#include "internal/bridge/bridge_internal.h"
#include "internal/bridge/bridge_service.h"

#include <stdlib.h>
#include <string.h>

#define C_IDENTITY_ENTRY "identity"
#define C_IDENTITY_ENTRY_ALT "c"

static pthread_mutex_t g_default_mu = PTHREAD_MUTEX_INITIALIZER;
static bridge_session g_default_c;
static bridge_session g_default_py;
static lv_bridge_ops g_default_c_ops;
static lv_bridge_ops g_default_py_ops;

/* --------------------------------------------------------- handle identity */

bool bridge_handle_is_zero(const lv_handle *h)
{
    if (h == NULL) {
        return true;
    }
    return h->issuance_domain == 0u && h->boot_generation == 0u &&
           h->pool_epoch == 0u && h->resource_id == 0u &&
           h->generation == 0u && h->type == 0u && h->mode == 0u &&
           h->flags == 0u;
}

bool bridge_handle_valid(const lv_handle *h)
{
    if (h == NULL) {
        return false;
    }
    if (h->issuance_domain == 0u || h->boot_generation == 0u ||
        h->resource_id == 0u || h->generation == 0u || h->type == 0u) {
        return false;
    }
    if (!bridge_mode_valid(h->mode)) {
        return false;
    }
    if ((h->flags & LV_HANDLE_FLAG_RESERVED_MASK) != 0u) {
        return false;
    }
    return true;
}

bool bridge_handle_equal(const lv_handle *a, const lv_handle *b)
{
    if (a == NULL || b == NULL) {
        return false;
    }
    return a->issuance_domain == b->issuance_domain &&
           a->boot_generation == b->boot_generation &&
           a->pool_epoch == b->pool_epoch &&
           a->resource_id == b->resource_id &&
           a->generation == b->generation && a->type == b->type &&
           a->mode == b->mode && a->flags == b->flags;
}

/* -------------------------------------------------------- error/diag helpers */

bool bridge_mode_valid(uint32_t mode)
{
    return mode == (uint32_t)LV_MODE_RESTRICTED ||
           mode == (uint32_t)LV_MODE_UNRESTRICTED;
}

bool bridge_err_closed(lv_err err)
{
    switch (err) {
    case LV_OK:
    case LV_E_STALE_HANDLE:
    case LV_E_TYPE_MISMATCH:
    case LV_E_OWNER_MISMATCH:
    case LV_E_OUT_OF_SCOPE:
    case LV_E_UNJUDGED:
    case LV_E_CONSTRAINT_CHANGED:
    case LV_E_LEASE_EXPIRED:
    case LV_E_NOT_READY:
    case LV_E_DRAINING:
    case LV_E_DESTROYED:
    case LV_E_POOL_GONE:
    case LV_E_POOL_EPOCH:
    case LV_E_POOL_FULL:
    case LV_E_NOT_POOLABLE:
    case LV_E_DEPTH_EXCEEDED:
    case LV_E_ARENA_FULL:
    case LV_E_INTERNAL:
        return true;
    default:
        return false;
    }
}

lv_err bridge_err_normalize(lv_err err)
{
    if (err == LV_OK) {
        return LV_OK;
    }
    return bridge_err_closed(err) ? err : LV_E_INTERNAL;
}

lv_reason bridge_reason_for_err(lv_err err)
{
    switch (err) {
    case LV_OK:
        return LV_REASON_NONE;
    case LV_E_STALE_HANDLE:
        return LV_REASON_HANDLE_STALE;
    case LV_E_TYPE_MISMATCH:
        return LV_REASON_TYPE_MISMATCH;
    case LV_E_OWNER_MISMATCH:
        return LV_REASON_OWNER_MISMATCH;
    case LV_E_OUT_OF_SCOPE:
        return LV_REASON_OUT_OF_SCOPE;
    case LV_E_UNJUDGED:
        return LV_REASON_UNDECIDABLE;
    case LV_E_CONSTRAINT_CHANGED:
        return LV_REASON_CONSTRAINT_CHANGED;
    case LV_E_LEASE_EXPIRED:
        return LV_REASON_LEASE_EXPIRED;
    case LV_E_NOT_READY:
        return LV_REASON_NOT_READY;
    case LV_E_DRAINING:
        return LV_REASON_NOT_READY;
    case LV_E_DESTROYED:
        return LV_REASON_NOT_READY;
    case LV_E_POOL_FULL:
        return LV_REASON_CAPACITY;
    case LV_E_ARENA_FULL:
        return LV_REASON_CAPACITY;
    case LV_E_DEPTH_EXCEEDED:
        return LV_REASON_DEPTH_EXCEEDED;
    case LV_E_INTERNAL:
    default:
        return LV_REASON_INTERNAL;
    }
}

bool bridge_reason_valid(lv_reason reason)
{
    return (uint32_t)reason <= (uint32_t)LV_REASON_SLOW_PATH_DISALLOWED;
}

const char *bridge_session_detail(bridge_session *s, const char *detail)
{
    uint32_t idx;
    char *slot;

    if (s == NULL || detail == NULL) {
        return NULL;
    }
    if (pthread_mutex_lock(&s->diag_lock) != 0) {
        return detail;
    }
    idx = s->diag_next % LVMPS_BRIDGE_DIAG_RING;
    s->diag_next += 1u;
    slot = s->diag_ring[idx];
    (void)memcpy(slot, detail, LVMPS_BRIDGE_DIAG_DETAIL_MAX);
    slot[LVMPS_BRIDGE_DIAG_DETAIL_MAX - 1u] = '\0';
    (void)pthread_mutex_unlock(&s->diag_lock);
    return slot;
}

lv_diag *bridge_diag_fill(bridge_session *s, lv_diag *diag, lv_err err,
                          lv_reason reason, uint32_t flags,
                          uint32_t budget_kind, const char *component,
                          uint32_t component_version, const char *detail)
{
    if (diag == NULL) {
        return NULL;
    }
    lvmps_diag_clear(diag);
    diag->status = err;
    diag->reason = bridge_reason_valid(reason) ? reason
                                               : bridge_reason_for_err(err);
    diag->budget_kind = budget_kind;
    diag->flags = flags;
    diag->component_version = component_version;
    diag->line = 0u;
    diag->component = component != NULL ? component : LVMPS_BRIDGE_COMPONENT;
    diag->detail = detail != NULL ? bridge_session_detail(s, detail) : NULL;
    diag->location = NULL;
    return diag;
}

lv_err bridge_fail_diag(bridge_session *s, lv_diag *diag, lv_err err,
                        lv_reason reason, const char *component,
                        const char *detail)
{
    err = bridge_err_normalize(err);
    if (err == LV_OK) {
        err = LV_E_INTERNAL;
    }
    if (s != NULL) {
        bridge_session_note_failure(s);
    }
    (void)bridge_diag_fill(s, diag, err,
                           bridge_reason_valid(reason) ? reason
                                                       : bridge_reason_for_err(err),
                           0u, (uint32_t)LV_BUDGET_NONE,
                           component != NULL ? component : LVMPS_BRIDGE_COMPONENT,
                           LVMPS_BRIDGE_COMPONENT_VERSION, detail);
    return err;
}

void bridge_result_clear(lv_bridge_result *out)
{
    uint8_t *buf;
    size_t cap;

    if (out == NULL) {
        return;
    }
    buf = out->out.buf;
    cap = out->out.cap;
    memset(out, 0, sizeof(*out));
    out->out.buf = buf;
    out->out.cap = cap;
    lvmps_diag_clear(&out->diag);
}

lv_err bridge_result_fail(bridge_session *s, lv_bridge_result *out, lv_err err,
                          lv_reason reason, uint32_t flags,
                          uint32_t budget_kind, const char *component,
                          const char *detail)
{
    err = bridge_err_normalize(err);
    if (err == LV_OK) {
        err = LV_E_INTERNAL;
    }
    if (s != NULL) {
        bridge_session_note_failure(s);
    }
    if (out != NULL) {
        bridge_result_clear(out);
        out->status = err;
        out->reason = bridge_reason_valid(reason) ? reason
                                                  : bridge_reason_for_err(err);
        out->flags = flags;
        out->reserved = 0u;
        (void)bridge_diag_fill(s, &out->diag, err, out->reason, flags,
                               budget_kind,
                               component != NULL ? component
                                                 : LVMPS_BRIDGE_COMPONENT,
                               LVMPS_BRIDGE_COMPONENT_VERSION, detail);
    }
    return err;
}

/* ---------------------------------------------------------- handle account */

static bridge_handle_entry *acct_find_locked(bridge_session *s,
                                             const lv_handle *h)
{
    uint32_t i;

    for (i = 0u; i < LVMPS_BRIDGE_MAX_ACCOUNT_ENTRIES; ++i) {
        if (s->account[i].count != 0u &&
            bridge_handle_equal(&s->account[i].handle, h)) {
            return &s->account[i];
        }
    }
    return NULL;
}

static void acct_init(bridge_session *s)
{
    /* entries are zeroed in session init; nothing else needed */
    (void)s;
}

lv_err bridge_account_add(bridge_session *s, const lv_handle *h, uint32_t n)
{
    bridge_handle_entry *e;
    lv_err err = LV_OK;

    if (s == NULL || h == NULL || n == 0u || !bridge_handle_valid(h)) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->acct_lock) != 0) {
        return LV_E_INTERNAL;
    }
    e = acct_find_locked(s, h);
    if (e != NULL) {
        if (e->count > UINT32_MAX - n) {
            err = LV_E_POOL_FULL;
        } else {
            e->count += n;
        }
    } else if (s->account_used >= LVMPS_BRIDGE_MAX_ACCOUNT_ENTRIES) {
        err = LV_E_POOL_FULL;
    } else {
        uint32_t i;
        for (i = 0u; i < LVMPS_BRIDGE_MAX_ACCOUNT_ENTRIES; ++i) {
            if (s->account[i].count == 0u) {
                s->account[i].handle = *h;
                s->account[i].count = n;
                s->account_used += 1u;
                break;
            }
        }
        if (i == LVMPS_BRIDGE_MAX_ACCOUNT_ENTRIES) {
            err = LV_E_POOL_FULL;
        }
    }
    if (err == LV_OK) {
        s->outstanding += n;
        s->inbound_total += n;
    } else {
        s->account_rejections += 1u;
    }
    (void)pthread_mutex_unlock(&s->acct_lock);
    return err;
}

lv_err bridge_account_remove(bridge_session *s, const lv_handle *h,
                             uint32_t n)
{
    bridge_handle_entry *e;
    lv_err err = LV_OK;

    if (s == NULL || h == NULL || n == 0u) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->acct_lock) != 0) {
        return LV_E_INTERNAL;
    }
    e = acct_find_locked(s, h);
    if (e == NULL || e->count < n) {
        err = LV_E_STALE_HANDLE;
    } else {
        e->count -= n;
        s->outbound_total += n;
        if (s->outstanding >= n) {
            s->outstanding -= n;
        } else {
            s->outstanding = 0u;
            err = LV_E_INTERNAL;
        }
        if (e->count == 0u) {
            e->handle = (lv_handle){0};
            if (s->account_used > 0u) {
                s->account_used -= 1u;
            }
        }
    }
    (void)pthread_mutex_unlock(&s->acct_lock);
    return err;
}

uint32_t bridge_account_get(bridge_session *s, const lv_handle *h)
{
    bridge_handle_entry *e;
    uint32_t out = 0u;

    if (s == NULL || h == NULL) {
        return 0u;
    }
    if (pthread_mutex_lock(&s->acct_lock) != 0) {
        return 0u;
    }
    e = acct_find_locked(s, h);
    if (e != NULL) {
        out = e->count;
    }
    (void)pthread_mutex_unlock(&s->acct_lock);
    return out;
}

lv_err bridge_account_hold_many(bridge_session *s, const lv_handle *hs,
                                uint32_t n, bridge_held *held)
{
    uint32_t i;
    lv_err err;

    if (s == NULL || held == NULL || (n > 0u && hs == NULL) ||
        n > LVMPS_BRIDGE_MAX_HELD) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < n; ++i) {
        err = bridge_account_add(s, &hs[i], 1u);
        if (err != LV_OK) {
            uint32_t j;
            for (j = 0u; j < i; ++j) {
                (void)bridge_account_remove(s, &held[j].handle, 1u);
            }
            return err;
        }
        held[i].handle = hs[i];
        held[i].used = 0u;
    }
    return LV_OK;
}

lv_err bridge_held_release_all(bridge_session *s, const bridge_held *held,
                               uint32_t held_n, lv_diag *diag)
{
    uint32_t i;
    lv_err first = LV_OK;

    if (s == NULL || (held_n > 0u && held == NULL)) {
        return LV_E_INTERNAL;
    }
    for (i = 0u; i < held_n; ++i) {
        lv_err err = bridge_account_remove(s, &held[i].handle, 1u);
        if (err != LV_OK && first == LV_OK) {
            first = err;
        }
    }
    if (first != LV_OK && diag != NULL) {
        (void)bridge_fail_diag(s, diag, first, LV_REASON_INTERNAL,
                               LVMPS_BRIDGE_COMPONENT,
                               "handle account rollback failed");
    }
    return first;
}

lv_err bridge_account_release_held(bridge_session *s, bridge_held *held,
                                   uint32_t n)
{
    return bridge_held_release_all(s, held, n, NULL);
}

lv_err bridge_held_validate_output(const bridge_held *held, uint32_t held_n,
                                   const lv_handle *out, uint32_t out_n,
                                   uint8_t *used, lv_diag *diag)
{
    uint32_t i;
    uint32_t j;

    if ((held_n > 0u && held == NULL) || (out_n > 0u && out == NULL) ||
        used == NULL || out_n > held_n) {
        if (diag != NULL) {
            (void)bridge_diag_fill(NULL, diag, LV_E_STALE_HANDLE,
                                   LV_REASON_HANDLE_STALE, 0u,
                                   (uint32_t)LV_BUDGET_NONE,
                                   LVMPS_BRIDGE_COMPONENT,
                                   LVMPS_BRIDGE_COMPONENT_VERSION,
                                   "output handle is not held by the call");
        }
        return LV_E_STALE_HANDLE;
    }
    for (j = 0u; j < held_n; ++j) {
        used[j] = 0u;
    }
    for (i = 0u; i < out_n; ++i) {
        bool found = false;
        if (!bridge_handle_valid(&out[i])) {
            if (diag != NULL) {
                (void)bridge_diag_fill(NULL, diag, LV_E_STALE_HANDLE,
                                       LV_REASON_HANDLE_STALE, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       LVMPS_BRIDGE_COMPONENT,
                                       LVMPS_BRIDGE_COMPONENT_VERSION,
                                       "output handle is structurally invalid");
            }
            return LV_E_STALE_HANDLE;
        }
        for (j = 0u; j < held_n; ++j) {
            if (used[j] == 0u &&
                bridge_handle_equal(&held[j].handle, &out[i])) {
                used[j] = 1u;
                found = true;
                break;
            }
        }
        if (!found) {
            if (diag != NULL) {
                (void)bridge_diag_fill(NULL, diag, LV_E_STALE_HANDLE,
                                       LV_REASON_HANDLE_STALE, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       LVMPS_BRIDGE_COMPONENT,
                                       LVMPS_BRIDGE_COMPONENT_VERSION,
                                       "output handle was not held by this call");
            }
            return LV_E_STALE_HANDLE;
        }
    }
    return LV_OK;
}

/* ----------------------------------------------------------- session core */

void bridge_session_struct_init(bridge_session *s, uint32_t language)
{
    if (s == NULL) {
        return;
    }
    memset(s, 0, sizeof(*s));
    s->magic = LVMPS_BRIDGE_SESSION_MAGIC;
    s->language = language;
    s->state = (uint32_t)BRIDGE_SESSION_NEW;
    (void)pthread_mutex_init(&s->lock, NULL);
    (void)pthread_mutex_init(&s->acct_lock, NULL);
    (void)pthread_mutex_init(&s->diag_lock, NULL);
    acct_init(s);
}

static void bridge_fill_ops(lv_bridge_ops *ops, uint32_t language, void *ctx)
{
    memset(ops, 0, sizeof(*ops));
    ops->api_version = LVMPS_BRIDGE_API_VERSION;
    ops->language = language;
    ops->path_class = language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON
                          ? (uint32_t)LV_BRIDGE_SLOW
                          : (uint32_t)LV_BRIDGE_FAST;
    ops->flags = 0u;
    ops->bridge_id = language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON
                         ? "bridge.python"
                         : "bridge.c.identity";
    ops->bridge_id_hash =
        lvmps_fnv1a64(ops->bridge_id, strlen(ops->bridge_id));
    ops->version = 1u;
    ops->reserved = 0u;
    ops->ctx = ctx;
    if (language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
        ops->init = bridge_py_session_init;
        ops->invoke = bridge_py_session_invoke;
        ops->fini = bridge_py_session_fini;
    } else {
        ops->init = bridge_c_session_init;
        ops->invoke = bridge_c_session_invoke;
        ops->fini = bridge_c_session_fini;
    }
}

const lv_bridge_ops *bridge_default_ops(uint32_t language)
{
    const lv_bridge_ops *out = NULL;

    (void)pthread_mutex_lock(&g_default_mu);
    if (language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
        if (g_default_py.magic != LVMPS_BRIDGE_SESSION_MAGIC) {
            bridge_session_struct_init(&g_default_py,
                                       (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON);
            bridge_fill_ops(&g_default_py_ops,
                            (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON,
                            &g_default_py);
            g_default_py.ops = g_default_py_ops;
        }
        out = &g_default_py_ops;
    } else if (language == (uint32_t)LV_BRIDGE_LANGUAGE_C) {
        if (g_default_c.magic != LVMPS_BRIDGE_SESSION_MAGIC) {
            bridge_session_struct_init(&g_default_c,
                                       (uint32_t)LV_BRIDGE_LANGUAGE_C);
            bridge_fill_ops(&g_default_c_ops,
                            (uint32_t)LV_BRIDGE_LANGUAGE_C, &g_default_c);
            g_default_c.ops = g_default_c_ops;
        }
        out = &g_default_c_ops;
    }
    (void)pthread_mutex_unlock(&g_default_mu);
    return out;
}

lv_err bridge_session_open(uint32_t language, lv_bridge_ops **out_ops)
{
    bridge_session *s;

    if (out_ops == NULL) {
        return LV_E_INTERNAL;
    }
    *out_ops = NULL;
    if (language != (uint32_t)LV_BRIDGE_LANGUAGE_C &&
        language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
        return LV_E_INTERNAL;
    }
    s = (bridge_session *)calloc(1u, sizeof(*s));
    if (s == NULL) {
        return LV_E_ARENA_FULL;
    }
    bridge_session_struct_init(s, language);
    bridge_fill_ops(&s->ops, language, s);
    *out_ops = &s->ops;
    return LV_OK;
}

lv_err bridge_session_close(lv_bridge_ops *ops)
{
    bridge_session *s;

    if (ops == NULL) {
        return LV_E_INTERNAL;
    }
    s = (bridge_session *)ops->ctx;
    if (s == NULL || s->magic != LVMPS_BRIDGE_SESSION_MAGIC) {
        return LV_E_INTERNAL;
    }
    if (ops != &s->ops) {
        return LV_E_INTERNAL; /* default/static sessions cannot be closed */
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (s->state != (uint32_t)BRIDGE_SESSION_NEW &&
        s->state != (uint32_t)BRIDGE_SESSION_FINISHED) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_NOT_READY;
    }
    if (s->inflight != 0u || s->active_plugins != 0u || s->outstanding != 0u) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_NOT_READY;
    }
    (void)pthread_mutex_unlock(&s->lock);
    s->magic = 0u;
    (void)pthread_mutex_destroy(&s->lock);
    (void)pthread_mutex_destroy(&s->acct_lock);
    (void)pthread_mutex_destroy(&s->diag_lock);
    free(s);
    return LV_OK;
}

bridge_session *bridge_session_from_ops(const lv_bridge_ops *ops)
{
    bridge_session *s;

    if (ops == NULL || ops->ctx == NULL) {
        return NULL;
    }
    s = (bridge_session *)ops->ctx;
    if (s->magic != LVMPS_BRIDGE_SESSION_MAGIC) {
        return NULL;
    }
    return s;
}

lv_err bridge_session_enter_call(bridge_session *s)
{
    if (s == NULL) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (s->state != (uint32_t)BRIDGE_SESSION_ACTIVE) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_NOT_READY;
    }
    if (s->inflight == UINT32_MAX) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_POOL_FULL;
    }
    s->inflight += 1u;
    s->stat_calls += 1u;
    (void)pthread_mutex_unlock(&s->lock);
    return LV_OK;
}

void bridge_session_end_call(bridge_session *s)
{
    if (s == NULL) {
        return;
    }
    if (pthread_mutex_lock(&s->lock) == 0) {
        if (s->inflight > 0u) {
            s->inflight -= 1u;
        }
        (void)pthread_mutex_unlock(&s->lock);
    }
}

/* Session-level failure/writeback counters. Each failed operation is counted
 * exactly once at its outer boundary (bridge_result_fail / plugin adapter /
 * role adapters / raw execute); callers must not count the same failure twice. */
void bridge_session_note_failure(bridge_session *s)
{
    if (s == NULL) {
        return;
    }
    if (pthread_mutex_lock(&s->lock) == 0) {
        s->stat_failures += 1u;
        (void)pthread_mutex_unlock(&s->lock);
    }
}

void bridge_session_note_writeback_short(bridge_session *s)
{
    if (s == NULL) {
        return;
    }
    if (pthread_mutex_lock(&s->lock) == 0) {
        s->stat_writeback_short += 1u;
        (void)pthread_mutex_unlock(&s->lock);
    }
}

/* --------------------------------------------------- call shape validation */

lv_err bridge_call_validate_shape(const lv_bridge_call *call, bool python,
                                  lv_diag *diag)
{
    if (call == NULL) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_BRIDGE_COMPONENT, "call is NULL");
    }
    if (!lvmps_op_id_valid(call->op)) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_BRIDGE_COMPONENT,
                                "call op id is not valid");
    }
    if (!lvmps_cell_id_valid(call->caller)) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_BRIDGE_COMPONENT,
                                "call caller id is not valid");
    }
    if (!bridge_mode_valid(call->mode)) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_BRIDGE_COMPONENT,
                                "call mode is not valid");
    }
    if (call->codec_version != LVMPS_CODEC_VERSION) {
        return bridge_fail_diag(NULL, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_ABI_INCOMPATIBLE,
                                LVMPS_BRIDGE_COMPONENT,
                                "call codec_version is incompatible");
    }
    if (call->flags != 0u || call->reserved != 0u) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_BRIDGE_COMPONENT,
                                "call flags/reserved must be zero");
    }
    if (call->entry == NULL || call->entry[0] == '\0') {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_BRIDGE_COMPONENT,
                                "call entry is missing");
    }
    if (call->args.len == 0u) {
        if (call->args_codec != 0u) {
            return bridge_fail_diag(NULL, diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_ABI_INCOMPATIBLE,
                                    LVMPS_BRIDGE_COMPONENT,
                                    "empty args must carry args_codec 0");
        }
    } else {
        if (call->args.ptr == NULL) {
            return bridge_fail_diag(NULL, diag, LV_E_INTERNAL,
                                    LV_REASON_INTERNAL,
                                    LVMPS_BRIDGE_COMPONENT,
                                    "args pointer is NULL with non-zero length");
        }
        if (call->args_codec != (uint32_t)LVMPS_CODEC_VERSION) {
            return bridge_fail_diag(NULL, diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_ABI_INCOMPATIBLE,
                                    LVMPS_BRIDGE_COMPONENT,
                                    "args_codec is incompatible");
        }
    }
    if (!bridge_handle_is_zero(&call->target)) {
        if (!bridge_handle_valid(&call->target)) {
            return bridge_fail_diag(NULL, diag, LV_E_STALE_HANDLE,
                                    LV_REASON_HANDLE_STALE,
                                    LVMPS_BRIDGE_COMPONENT,
                                    "target handle is structurally invalid");
        }
        if (call->target.mode != call->mode) {
            return bridge_fail_diag(NULL, diag, LV_E_OUT_OF_SCOPE,
                                    LV_REASON_MODE_VIOLATION,
                                    LVMPS_BRIDGE_COMPONENT,
                                    "target mode does not match call mode");
        }
    }
    if (python) {
        if (strncmp(call->entry, "call:", 5u) != 0) {
            return bridge_fail_diag(NULL, diag, LV_E_TYPE_MISMATCH,
                                    LV_REASON_TYPE_MISMATCH,
                                    LVMPS_BRIDGE_COMPONENT,
                                    "python call entry must start with 'call:'");
        }
    }
    return LV_OK;
}

lv_err bridge_call_validate_args(const lv_bridge_call *call, lv_handle *hs,
                                 uint32_t *out_n, lv_diag *diag)
{
    lv_err err;
    uint32_t count = 0u;

    if (call == NULL || out_n == NULL) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                LVMPS_BRIDGE_COMPONENT,
                                "args validation arguments are invalid");
    }
    *out_n = 0u;
    if (call->args.len == 0u) {
        return LV_OK;
    }
    err = bridge_value_validate(call->args, &count, diag);
    if (err != LV_OK) {
        return err;
    }
    if (count > LVMPS_BRIDGE_VALUE_MAX_HANDLES || hs == NULL) {
        return bridge_fail_diag(NULL, diag, LV_E_ARENA_FULL,
                                LV_REASON_CAPACITY, LVMPS_BRIDGE_COMPONENT,
                                "too many handles in call arguments");
    }
    err = bridge_value_collect_handles(call->args, hs,
                                       LVMPS_BRIDGE_VALUE_MAX_HANDLES,
                                       &count, diag);
    if (err != LV_OK) {
        return err;
    }
    *out_n = count;
    return LV_OK;
}

/* -------------------------------------------------------- C identity bridge */

lv_err bridge_c_session_init(void *ctx)
{
    bridge_session *s = (bridge_session *)ctx;

    if (s == NULL || s->magic != LVMPS_BRIDGE_SESSION_MAGIC ||
        s->language != (uint32_t)LV_BRIDGE_LANGUAGE_C) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (s->state != (uint32_t)BRIDGE_SESSION_NEW &&
        s->state != (uint32_t)BRIDGE_SESSION_FINISHED) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_NOT_READY;
    }
    s->state = (uint32_t)BRIDGE_SESSION_ACTIVE;
    (void)pthread_mutex_unlock(&s->lock);
    return LV_OK;
}

lv_err bridge_c_session_fini(void *ctx)
{
    bridge_session *s = (bridge_session *)ctx;
    lv_err err = LV_OK;

    if (s == NULL || s->magic != LVMPS_BRIDGE_SESSION_MAGIC ||
        s->language != (uint32_t)LV_BRIDGE_LANGUAGE_C) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (s->state == (uint32_t)BRIDGE_SESSION_ACTIVE) {
        if (s->inflight != 0u) {
            err = LV_E_DRAINING;
        } else if (s->active_plugins != 0u || s->outstanding != 0u) {
            err = LV_E_NOT_READY;
        } else {
            s->state = (uint32_t)BRIDGE_SESSION_FINISHED;
        }
    } else if (s->state == (uint32_t)BRIDGE_SESSION_FINALIZING) {
        err = LV_E_DRAINING;
    }
    (void)pthread_mutex_unlock(&s->lock);
    return err;
}

lv_err bridge_c_session_invoke(void *ctx, const lv_bridge_call *call,
                               lv_bridge_result *out)
{
    bridge_session *s = (bridge_session *)ctx;
    bridge_held held[LVMPS_BRIDGE_MAX_HELD];
    lv_handle hs[LVMPS_BRIDGE_VALUE_MAX_HANDLES];
    lv_diag diag;
    uint32_t hn = 0u;
    size_t required;
    lv_err err;

    if (s == NULL || s->magic != LVMPS_BRIDGE_SESSION_MAGIC ||
        s->language != (uint32_t)LV_BRIDGE_LANGUAGE_C) {
        return bridge_result_fail(NULL, out, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                  0u, (uint32_t)LV_BUDGET_NONE,
                                  LVMPS_BRIDGE_COMPONENT,
                                  "C bridge context is invalid");
    }
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    bridge_result_clear(out);
    lvmps_diag_clear(&diag);
    err = bridge_call_validate_shape(call, false, &diag);
    if (err != LV_OK) {
        return bridge_result_fail(s, out, err, diag.reason, diag.flags,
                                  diag.budget_kind, LVMPS_BRIDGE_COMPONENT,
                                  diag.detail);
    }
    if (strcmp(call->entry, C_IDENTITY_ENTRY) != 0 &&
        strcmp(call->entry, C_IDENTITY_ENTRY_ALT) != 0) {
        return bridge_result_fail(s, out, LV_E_TYPE_MISMATCH,
                                  LV_REASON_TYPE_MISMATCH, 0u,
                                  (uint32_t)LV_BUDGET_NONE,
                                  LVMPS_BRIDGE_COMPONENT,
                                  "unknown C identity bridge entry");
    }
    if (out->out.buf == NULL && out->out.cap > 0u) {
        return bridge_result_fail(s, out, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                  0u, (uint32_t)LV_BUDGET_NONE,
                                  LVMPS_BRIDGE_COMPONENT,
                                  "out buffer is NULL with non-zero capacity");
    }
    err = bridge_call_validate_args(call, hs, &hn, &diag);
    if (err != LV_OK) {
        return bridge_result_fail(s, out, err, diag.reason, diag.flags,
                                  diag.budget_kind, LVMPS_BRIDGE_COMPONENT,
                                  diag.detail);
    }
    err = bridge_session_enter_call(s);
    if (err != LV_OK) {
        return bridge_result_fail(s, out, err, bridge_reason_for_err(err), 0u,
                                  (uint32_t)LV_BUDGET_NONE,
                                  LVMPS_BRIDGE_COMPONENT,
                                  "C bridge session is not active");
    }
    err = bridge_account_hold_many(s, hs, hn, held);
    if (err != LV_OK) {
        bridge_session_end_call(s);
        return bridge_result_fail(s, out, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                  0u, (uint32_t)LV_BUDGET_NONE,
                                  LVMPS_BRIDGE_COMPONENT,
                                  "handle account is full or saturated");
    }
    /* Identity: out handles are exactly the args handles (same occurrences). */
    {
        uint8_t used[LVMPS_BRIDGE_MAX_HELD];
        err = bridge_held_validate_output(held, hn, hs, hn, used, &diag);
    }
    if (err != LV_OK) {
        (void)bridge_held_release_all(s, held, hn, NULL);
        bridge_session_end_call(s);
        return bridge_result_fail(s, out, err, LV_REASON_HANDLE_STALE, 0u,
                                  (uint32_t)LV_BUDGET_NONE,
                                  LVMPS_BRIDGE_COMPONENT,
                                  "identity handle check failed");
    }
    required = call->args.len;
    if (out->out.cap < required) {
        out->out.len = required;
        out->status = LV_E_ARENA_FULL;
        out->reason = LV_REASON_CAPACITY;
        out->flags = 0u;
        bridge_diag_fill(s, &out->diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                         0u, (uint32_t)LV_BUDGET_NONE,
                         LVMPS_BRIDGE_COMPONENT,
                         LVMPS_BRIDGE_COMPONENT_VERSION,
                         "writeback buffer is too small; no partial output written");
        bridge_session_note_writeback_short(s);
        bridge_session_note_failure(s);
        (void)bridge_held_release_all(s, held, hn, NULL);
        bridge_session_end_call(s);
        return LV_E_ARENA_FULL;
    }
    if (required > 0u) {
        memcpy(out->out.buf, call->args.ptr, required);
    }
    out->out.len = required;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->flags = 0u;
    bridge_diag_fill(s, &out->diag, LV_OK, LV_REASON_NONE, 0u,
                     (uint32_t)LV_BUDGET_NONE, LVMPS_BRIDGE_COMPONENT,
                     LVMPS_BRIDGE_COMPONENT_VERSION, NULL);
    (void)bridge_held_release_all(s, held, hn, NULL);
    bridge_session_end_call(s);
    return LV_OK;
}

const lv_bridge_ops *bridge_c_identity_ops_internal(void)
{
    return bridge_default_ops((uint32_t)LV_BRIDGE_LANGUAGE_C);
}

/* ---------------------------------------------------------------- service */

const lv_bridge_ops *lvmps_bridge_c_identity_v1(void)
{
    return bridge_default_ops((uint32_t)LV_BRIDGE_LANGUAGE_C);
}

lv_err lvmps_bridge_c_session_open(lv_bridge_ops **out_ops)
{
    return bridge_session_open((uint32_t)LV_BRIDGE_LANGUAGE_C, out_ops);
}

lv_err lvmps_bridge_c_session_close(lv_bridge_ops *ops)
{
    return bridge_session_close(ops);
}

lv_err lvmps_bridge_session_stats(const lv_bridge_ops *ops,
                                  lv_bridge_stats *out)
{
    bridge_session *s = bridge_session_from_ops(ops);

    if (s == NULL || out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    out->language = s->language;
    out->state = s->state;
    out->inflight = s->inflight;
    out->active_plugins = s->active_plugins;
    out->calls = s->stat_calls;
    out->failures = s->stat_failures;
    out->writeback_short = s->stat_writeback_short;
    out->handle_stale = s->stat_handle_stale;
    out->exceptions = s->stat_exceptions;
    out->timeouts = s->stat_timeouts;
    out->budget_exceeded = s->stat_budget_exceeded;
    out->outbound_handles = s->outbound_total;
    out->inbound_handles = s->inbound_total;
    (void)pthread_mutex_unlock(&s->lock);
    if (pthread_mutex_lock(&s->acct_lock) == 0) {
        out->outstanding_handles =
            s->outstanding > UINT32_MAX ? UINT32_MAX : (uint32_t)s->outstanding;
        (void)pthread_mutex_unlock(&s->acct_lock);
    }
    if (s->language == (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
        out->interpreter_owned = bridge_py_runtime_owned() ? 1u : 0u;
        out->interpreter_sessions = bridge_py_runtime_sessions();
    }
    return LV_OK;
}

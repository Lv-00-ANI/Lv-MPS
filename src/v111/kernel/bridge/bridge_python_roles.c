/* lv-MPS v1.11 M7: Python slow-path role adapters (checker/auth/disposal).
 *
 * Each adapter binds a loaded Python plugin to the corresponding public hook
 * ABI (plugin/checker.h, plugin/auth.h, plugin/disposal.h). Python is an
 * interpreter-backed, possibly allocating/blocking hook and is therefore
 * ALWAYS slow-path:
 *   - checker/auth/disposal ops report path_class = LV_*_SLOW; metadata that
 *     claims "fast" is rejected at load/getter time;
 *   - a strict-hot gate rejects the slow hook (SLOW_PATH_DISALLOWED) before
 *     any Python code runs;
 *   - Python checkers are governed by the query budget (trace-enforced steps
 *     and depth; a Python exception or swallowed budget exception still fails
 *     closed);
 *   - auth failures never carry ALLOW and checker failures never carry LEGAL;
 *   - disposal has no allow/exempt/delete outcome and any failure maps to
 *     FAILED so the caller falls back to the kernel default;
 *   - evidence bytes from Python are represented by a digest only (no
 *     borrowed pointer into Python memory); state/evidence cannot outlive the
 *     call.
 *
 * No plugin/session lock is held while Python runs. ASCII-only by contract.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>

#include "internal/bridge/bridge_internal.h"
#include "internal/bridge/bridge_plugin_internal.h"
#include "internal/bridge/bridge_python_internal.h"
#include "internal/bridge/bridge_service.h"

#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROLE_COMPONENT LVMPS_BRIDGE_PY_COMPONENT
#define ROLE_COMP_VERSION LVMPS_BRIDGE_PY_COMPONENT_VERSION

/* ------------------------------------------------------------ small helpers */

static PyObject *role_bytes(const uint8_t *p, size_t n)
{
    if (n == 0u) {
        return PyBytes_FromStringAndSize("", 0);
    }
    if (p == NULL) {
        return NULL;
    }
    return PyBytes_FromStringAndSize((const char *)p, (Py_ssize_t)n);
}

static int role_set_u64(PyObject *dict, const char *key, uint64_t v)
{
    PyObject *o = PyLong_FromUnsignedLongLong((unsigned long long)v);
    int rc;

    if (o == NULL) {
        return -1;
    }
    rc = PyDict_SetItemString(dict, key, o);
    Py_DECREF(o);
    return rc;
}

static int role_set_bytes(PyObject *dict, const char *key, const uint8_t *p,
                          size_t n)
{
    PyObject *o = role_bytes(p, n);
    int rc;

    if (o == NULL) {
        return -1;
    }
    rc = PyDict_SetItemString(dict, key, o);
    Py_DECREF(o);
    return rc;
}

static int role_get_u64(PyObject *dict, const char *key, uint64_t *out)
{
    PyObject *v;
    unsigned long long x;

    if (dict == NULL || out == NULL) {
        return -1;
    }
    v = PyDict_GetItemString(dict, key);
    if (v == NULL) {
        return 0;
    }
    if (!PyLong_Check(v) || PyBool_Check(v)) {
        return -1;
    }
    x = PyLong_AsUnsignedLongLong(v);
    if (x == (unsigned long long)-1 && PyErr_Occurred() != NULL) {
        PyErr_Clear();
        return -1;
    }
    *out = (uint64_t)x;
    return 1;
}

static int role_get_i64(PyObject *dict, const char *key, int64_t *out)
{
    PyObject *v;
    int overflow = 0;
    long long x;

    if (dict == NULL || out == NULL) {
        return -1;
    }
    v = PyDict_GetItemString(dict, key);
    if (v == NULL) {
        return 0;
    }
    if (!PyLong_Check(v) || PyBool_Check(v)) {
        return -1;
    }
    x = PyLong_AsLongLongAndOverflow(v, &overflow);
    if (overflow != 0 || (x == -1 && PyErr_Occurred() != NULL)) {
        PyErr_Clear();
        return -1;
    }
    *out = (int64_t)x;
    return 1;
}

static int role_get_evidence_digest(PyObject *dict, uint64_t *digest)
{
    PyObject *v = PyDict_GetItemString(dict, "evidence");
    const uint8_t *p;
    size_t n;
    static const uint8_t empty = 0u;

    if (v == NULL) {
        *digest = 0u;
        return 0;
    }
    if (!PyBytes_Check(v)) {
        return -1;
    }
    p = (const uint8_t *)PyBytes_AS_STRING(v);
    n = (size_t)PyBytes_GET_SIZE(v);
    if (n == 0u) {
        p = &empty;
    }
    *digest = lvmps_fnv1a64(p, n);
    return 1;
}

static int role_parse_verdict(PyObject *dict, const char *key, lv_tri *out)
{
    PyObject *v = PyDict_GetItemString(dict, key);
    int64_t x;

    if (v == NULL) {
        return 0;
    }
    if (PyLong_Check(v) && !PyBool_Check(v)) {
        int overflow = 0;
        long long y = PyLong_AsLongLongAndOverflow(v, &overflow);
        if (overflow != 0 || (y == -1 && PyErr_Occurred() != NULL)) {
            PyErr_Clear();
            return -1;
        }
        if (y == 0 || y == 1 || y == 2) {
            *out = (lv_tri)y;
            return 1;
        }
        return -1;
    }
    if (PyUnicode_Check(v)) {
        const char *s = PyUnicode_AsUTF8(v);
        if (s == NULL) {
            PyErr_Clear();
            return -1;
        }
        if (strcmp(s, "legal") == 0) {
            *out = LV_TRI_LEGAL;
            return 1;
        }
        if (strcmp(s, "problem") == 0) {
            *out = LV_TRI_PROBLEM;
            return 1;
        }
        if (strcmp(s, "undecidable") == 0) {
            *out = LV_TRI_UNDECIDABLE;
            return 1;
        }
        return -1;
    }
    (void)x;
    return -1;
}

static int role_parse_action(PyObject *dict, const char *key, uint32_t *out)
{
    PyObject *v = PyDict_GetItemString(dict, key);

    if (v == NULL) {
        return 0;
    }
    if (PyLong_Check(v) && !PyBool_Check(v)) {
        int overflow = 0;
        long long y = PyLong_AsLongLongAndOverflow(v, &overflow);
        if (overflow != 0 || (y == -1 && PyErr_Occurred() != NULL)) {
            PyErr_Clear();
            return -1;
        }
        if (y >= (long long)LV_AUTH_ALLOW && y <= (long long)LV_AUTH_REBIND) {
            *out = (uint32_t)y;
            return 1;
        }
        return -1;
    }
    if (PyUnicode_Check(v)) {
        const char *s = PyUnicode_AsUTF8(v);
        if (s == NULL) {
            PyErr_Clear();
            return -1;
        }
        if (strcmp(s, "allow") == 0) {
            *out = (uint32_t)LV_AUTH_ALLOW;
            return 1;
        }
        if (strcmp(s, "deny") == 0) {
            *out = (uint32_t)LV_AUTH_DENY;
            return 1;
        }
        if (strcmp(s, "undecided") == 0) {
            *out = (uint32_t)LV_AUTH_UNDECIDED;
            return 1;
        }
        if (strcmp(s, "wait") == 0) {
            *out = (uint32_t)LV_AUTH_WAIT;
            return 1;
        }
        if (strcmp(s, "rebind") == 0) {
            *out = (uint32_t)LV_AUTH_REBIND;
            return 1;
        }
        return -1;
    }
    return -1;
}

static int role_parse_disposal_outcome(PyObject *dict, const char *key,
                                       uint32_t *out)
{
    PyObject *v = PyDict_GetItemString(dict, key);

    if (v == NULL) {
        return 0;
    }
    if (PyLong_Check(v) && !PyBool_Check(v)) {
        int overflow = 0;
        long long y = PyLong_AsLongLongAndOverflow(v, &overflow);
        if (overflow != 0 || (y == -1 && PyErr_Occurred() != NULL)) {
            PyErr_Clear();
            return -1;
        }
        if (y >= (long long)LV_DISPOSAL_HANDLED &&
            y <= (long long)LV_DISPOSAL_FAILED) {
            *out = (uint32_t)y;
            return 1;
        }
        return -1;
    }
    if (PyUnicode_Check(v)) {
        const char *s = PyUnicode_AsUTF8(v);
        if (s == NULL) {
            PyErr_Clear();
            return -1;
        }
        if (strcmp(s, "handled") == 0) {
            *out = (uint32_t)LV_DISPOSAL_HANDLED;
            return 1;
        }
        if (strcmp(s, "deferred") == 0) {
            *out = (uint32_t)LV_DISPOSAL_DEFERRED;
            return 1;
        }
        if (strcmp(s, "failed") == 0) {
            *out = (uint32_t)LV_DISPOSAL_FAILED;
            return 1;
        }
        return -1;
    }
    return -1;
}

static void role_fill_diag(bridge_py_plugin *p, lv_diag *diag, lv_err err,
                           lv_reason reason, uint32_t budget_kind,
                           const char *detail)
{
    if (err != LV_OK && p != NULL && p->session != NULL) {
        bridge_session_note_failure(p->session);
    }
    if (diag == NULL) {
        return;
    }
    (void)bridge_diag_fill(p != NULL ? p->session : NULL, diag, err,
                           reason, 0u, budget_kind, ROLE_COMPONENT,
                           ROLE_COMP_VERSION, detail);
}

/* ------------------------------------------------------------- checker role */

static lv_err checker_fail(bridge_py_plugin *p, lv_verdict *out, lv_err err,
                           lv_reason reason, uint32_t budget_kind,
                           const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = err;
    out->reason = bridge_reason_valid(reason) ? reason
                                              : bridge_reason_for_err(err);
    role_fill_diag(p, &out->diag, err, out->reason, budget_kind, detail);
    return out->status;
}

/* Build the checker query dict (helper above is intentionally not used). */
static PyObject *checker_make_query(const lv_checker_query *query,
                                    uint64_t steps, uint32_t depth)
{
    PyObject *d = PyDict_New();
    PyObject *op = NULL;
    PyObject *subject = NULL;
    PyObject *target = NULL;
    PyObject *facts = NULL;
    PyObject *budget = NULL;

    if (d == NULL) {
        return NULL;
    }
    op = Py_BuildValue("(KKK)", (unsigned long long)query->op.issuance_domain,
                       (unsigned long long)query->op.boot_generation,
                       (unsigned long long)query->op.sequence);
    subject = Py_BuildValue("(KKK)", (unsigned long long)query->subject.realm,
                            (unsigned long long)query->subject.instance,
                            (unsigned long long)query->subject.generation);
    target = bridge_handle_is_zero(&query->target)
                 ? Py_NewRef(Py_None)
                 : bridge_py_handle_obj(&query->target);
    facts = role_bytes(query->facts.ptr, query->facts.len);
    budget = PyDict_New();
    if (op == NULL || subject == NULL || target == NULL || facts == NULL ||
        budget == NULL) {
        goto fail;
    }
    if (PyDict_SetItemString(d, "op", op) != 0 ||
        PyDict_SetItemString(d, "subject", subject) != 0 ||
        PyDict_SetItemString(d, "target", target) != 0 ||
        PyDict_SetItemString(d, "facts", facts) != 0 ||
        role_set_u64(budget, "steps", steps) != 0 ||
        role_set_u64(budget, "bytes", query->budget.bytes) != 0 ||
        role_set_u64(budget, "depth", depth) != 0 ||
        PyDict_SetItemString(d, "budget", budget) != 0 ||
        role_set_u64(d, "type_id", query->type_id) != 0 ||
        role_set_u64(d, "type_version", query->type_version) != 0 ||
        role_set_u64(d, "content_hash", query->content_hash) != 0 ||
        role_set_u64(d, "mode", query->mode) != 0 ||
        role_set_u64(d, "facts_codec", query->facts_codec) != 0 ||
        role_set_u64(d, "view_epoch", query->view_epoch) != 0 ||
        role_set_u64(d, "flags", query->flags) != 0) {
        goto fail;
    }
    Py_XDECREF(op);
    Py_XDECREF(subject);
    Py_XDECREF(target);
    Py_XDECREF(facts);
    Py_XDECREF(budget);
    return d;
fail:
    Py_XDECREF(op);
    Py_XDECREF(subject);
    Py_XDECREF(target);
    Py_XDECREF(facts);
    Py_XDECREF(budget);
    Py_DECREF(d);
    PyErr_Clear();
    return NULL;
}

static lv_err checker_check(void *ctx, const lv_checker_query *query,
                            lv_verdict *out)
{
    bridge_py_plugin *p = (bridge_py_plugin *)ctx;
    PyGILState_STATE gs;
    PyObject *qdict = NULL;
    PyObject *fn = NULL;
    PyObject *args = NULL;
    bridge_py_call_result cr;
    uint64_t max_steps;
    uint32_t max_depth;
    lv_tri verdict = LV_TRI_UNDECIDABLE;
    lv_err status = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    uint32_t budget_kind = (uint32_t)LV_BUDGET_NONE;
    uint64_t evidence_digest = 0u;
    char detail[512];
    lv_err err;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_INTERNAL;
    detail[0] = '\0';
    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC ||
        p->role != (uint32_t)LV_BRIDGE_PY_ROLE_CHECKER || query == NULL) {
        role_fill_diag(p, &out->diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "python checker query/context is invalid");
        return LV_E_INTERNAL;
    }
    if (!lvmps_op_id_valid(query->op) || !lvmps_cell_id_valid(query->subject) ||
        query->type_id == 0u || query->type_version == 0u ||
        query->content_hash == 0u || !bridge_mode_valid(query->mode) ||
        (query->facts.len > 0u && query->facts.ptr == NULL)) {
        return checker_fail(p, out, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                            "python checker query fields are invalid");
    }
    err = bridge_py_plugin_pin(p, &out->diag);
    if (err != LV_OK) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->status = err;
        out->reason = bridge_reason_for_err(err);
        return err;
    }
    max_steps = query->budget.steps != 0u ? query->budget.steps
                                          : p->checker_budget.steps;
    max_depth = query->budget.depth != 0u ? query->budget.depth
                                          : p->checker_budget.depth;
    memset(&cr, 0, sizeof(cr));
    gs = PyGILState_Ensure();
    qdict = checker_make_query(query, max_steps, max_depth);
    fn = PyObject_GetAttrString(p->instance, "check");
    if (qdict == NULL || fn == NULL || !PyCallable_Check(fn)) {
        Py_XDECREF(qdict);
        Py_XDECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return checker_fail(p, out, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                            0u, "cannot build python checker call");
    }
    args = PyTuple_New(1);
    if (args == NULL) {
        Py_DECREF(qdict);
        Py_DECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return checker_fail(p, out, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                            "cannot allocate python checker arguments");
    }
    PyTuple_SET_ITEM(args, 0, qdict);
    bridge_py_call_with_budget(fn, args, max_steps, max_depth, p->timeout_ms,
                               &cr);
    Py_DECREF(fn);
    Py_DECREF(args);
    if (cr.budget_kind != 0) {
        if (cr.budget_kind == 3) {
            budget_kind = (uint32_t)LV_BUDGET_TIME_NS;
            bridge_py_plugin_note_timeout(p);
        } else {
            budget_kind = cr.budget_kind == 1 ? (uint32_t)LV_BUDGET_STEPS
                                              : (uint32_t)LV_BUDGET_DEPTH;
            bridge_py_plugin_note_budget(p);
        }
        (void)snprintf(detail, sizeof(detail),
                       "python checker exceeded its declared budget");
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return checker_fail(p, out, LV_E_UNJUDGED, LV_REASON_BUDGET_EXHAUSTED,
                            budget_kind, detail);
    }
    if (cr.value == NULL) {
        bridge_py_plugin_note_exception(p);
        (void)snprintf(detail, sizeof(detail), "python checker raised: %.150s",
                       cr.detail);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return checker_fail(p, out, LV_E_UNJUDGED, LV_REASON_UNDECIDABLE, 0u,
                            detail);
    }
    if (!PyDict_Check(cr.value)) {
        Py_DECREF(cr.value);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return checker_fail(p, out, LV_E_TYPE_MISMATCH,
                            LV_REASON_TYPE_MISMATCH, 0u,
                            "python checker must return a dict");
    }
    {
        int rc;
        int64_t iv = 0;
        rc = role_parse_verdict(cr.value, "verdict", &verdict);
        if (rc != 1) {
            (void)snprintf(detail, sizeof(detail),
                           "python checker returned missing or invalid verdict");
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            goto checker_done;
        }
        rc = role_get_i64(cr.value, "status", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > 255 || !bridge_err_closed((lv_err)iv)) {
                (void)snprintf(detail, sizeof(detail),
                               "python checker returned invalid status");
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                verdict = LV_TRI_UNDECIDABLE;
                goto checker_done;
            }
            status = (lv_err)iv;
        } else if (rc < 0) {
            (void)snprintf(detail, sizeof(detail),
                           "python checker returned non-integer status");
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            goto checker_done;
        } else {
            status = LV_OK;
        }
        rc = role_get_i64(cr.value, "reason", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > (int64_t)LV_REASON_SLOW_PATH_DISALLOWED) {
                (void)snprintf(detail, sizeof(detail),
                               "python checker returned invalid reason");
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                verdict = LV_TRI_UNDECIDABLE;
                goto checker_done;
            }
            reason = (lv_reason)iv;
        } else if (rc < 0) {
            (void)snprintf(detail, sizeof(detail),
                           "python checker returned non-integer reason");
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            goto checker_done;
        } else {
            reason = LV_REASON_NONE;
        }
        rc = role_get_evidence_digest(cr.value, &evidence_digest);
        if (rc < 0) {
            (void)snprintf(detail, sizeof(detail),
                           "python checker returned non-bytes evidence");
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            goto checker_done;
        }
        if (status != LV_OK && verdict == LV_TRI_LEGAL) {
            verdict = LV_TRI_UNDECIDABLE;
        }
        if (status != LV_OK && reason == LV_REASON_NONE) {
            reason = bridge_reason_for_err(status);
        } else if (status == LV_OK && verdict == LV_TRI_PROBLEM &&
                   reason == LV_REASON_NONE) {
            reason = LV_REASON_OUT_OF_SCOPE;
        } else if (status == LV_OK && verdict == LV_TRI_UNDECIDABLE &&
                   reason == LV_REASON_NONE) {
            reason = LV_REASON_UNDECIDABLE;
        } else if (status == LV_OK && verdict == LV_TRI_LEGAL &&
                   reason != LV_REASON_NONE) {
            reason = LV_REASON_NONE;
        }
    }
checker_done:
    if (cr.value != NULL) {
        Py_DECREF(cr.value);
    }
    PyErr_Clear();
    PyGILState_Release(gs);
    bridge_py_plugin_unpin(p);
    out->verdict = verdict;
    out->status = status;
    out->reason = reason;
    out->flags = 0u;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
    out->evidence.version = 1u;
    out->evidence.data = NULL;
    out->evidence.len = 0u;
    out->evidence.digest = evidence_digest;
    out->evidence.flags = 0u;
    out->evidence.reserved = 0u;
    role_fill_diag(p, &out->diag, status, reason, 0u,
                   detail[0] != '\0' ? detail : NULL);
    return status;
}

lv_err lvmps_bridge_python_plugin_checker_ops(lv_bridge_python_plugin *plugin,
                                              const lv_checker_ops **out,
                                              lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (out == NULL || p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                ROLE_COMPONENT,
                                "checker ops arguments are invalid");
    }
    *out = NULL;
    if (p->role != (uint32_t)LV_BRIDGE_PY_ROLE_CHECKER) {
        return bridge_fail_diag(p->session, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, ROLE_COMPONENT,
                                "plugin is not a checker plugin");
    }
    if (pthread_mutex_lock(&p->lock) != 0) {
        return bridge_fail_diag(p->session, diag, LV_E_INTERNAL,
                                LV_REASON_INTERNAL, ROLE_COMPONENT,
                                "plugin lock failed");
    }
    if (p->state == (uint32_t)LV_PLUGIN_UNLOADED ||
        p->state == (uint32_t)LV_PLUGIN_FAILED) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_STALE_HANDLE,
                                LV_REASON_HANDLE_STALE, ROLE_COMPONENT,
                                "python plugin is not active");
    }
    if (p->state != (uint32_t)LV_PLUGIN_ACTIVE) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY, ROLE_COMPONENT,
                                "python plugin is transitioning");
    }
    memset(&p->checker_ops, 0, sizeof(p->checker_ops));
    p->checker_ops.api_version = LVMPS_CHECKER_API_VERSION;
    p->checker_ops.path_class = (uint32_t)LV_CHECKER_SLOW;
    p->checker_ops.version = p->checker_version;
    p->checker_ops.flags = 0u;
    p->checker_ops.checker_id = p->checker_id;
    p->checker_ops.checker_id_hash = p->checker_id_hash;
    p->checker_ops.type_id = p->checker_type_id;
    p->checker_ops.type_version = p->checker_type_version;
    p->checker_ops.content_hash = p->checker_content_hash;
    p->checker_ops.budget = p->checker_budget;
    /* Preserve the parsed dependency list/count. p->checker_ops was just
     * zeroed above, so the count must come from the plugin metadata field
     * (D-M7-02), never from the cleared ops struct. */
    p->checker_ops.dependencies =
        p->checker_dep_count > 0u ? p->checker_deps : NULL;
    p->checker_ops.dependency_count = p->checker_dep_count;
    p->checker_ops.reserved = 0u;
    p->checker_ops.ctx = p;
    p->checker_ops.check = checker_check;
    (void)pthread_mutex_unlock(&p->lock);
    *out = &p->checker_ops;
    if (diag != NULL) {
        (void)bridge_diag_fill(p->session, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, ROLE_COMPONENT,
                               ROLE_COMP_VERSION, NULL);
    }
    return LV_OK;
}

/* ---------------------------------------------------------------- auth role */

static lv_err auth_fail(bridge_py_plugin *p, lv_auth_result *out, lv_err err,
                        lv_reason reason, uint32_t budget_kind,
                        const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->action = (uint32_t)LV_AUTH_UNDECIDED;
    out->status = err;
    out->reason = bridge_reason_valid(reason) ? reason
                                              : bridge_reason_for_err(err);
    role_fill_diag(p, &out->diag, err, out->reason, budget_kind, detail);
    return out->status;
}

static PyObject *auth_make_query(const lv_auth_query *q)
{
    PyObject *d = PyDict_New();
    PyObject *op = NULL;
    PyObject *subject = NULL;
    PyObject *owner = NULL;
    PyObject *target = NULL;
    PyObject *deadline = NULL;
    PyObject *now = NULL;
    PyObject *facts = NULL;
    PyObject *budget = NULL;

    if (d == NULL) {
        return NULL;
    }
    op = Py_BuildValue("(KKK)", (unsigned long long)q->op.issuance_domain,
                       (unsigned long long)q->op.boot_generation,
                       (unsigned long long)q->op.sequence);
    subject = Py_BuildValue("(KKK)", (unsigned long long)q->subject.realm,
                            (unsigned long long)q->subject.instance,
                            (unsigned long long)q->subject.generation);
    owner = Py_BuildValue("(KKK)", (unsigned long long)q->owner.realm,
                          (unsigned long long)q->owner.instance,
                          (unsigned long long)q->owner.generation);
    target = bridge_handle_is_zero(&q->target)
                 ? Py_NewRef(Py_None)
                 : bridge_py_handle_obj(&q->target);
    deadline = Py_BuildValue("(KK)", (unsigned long long)q->deadline.ns,
                             (unsigned long long)q->deadline.boot_generation);
    now = Py_BuildValue("(KK)", (unsigned long long)q->now.ns,
                        (unsigned long long)q->now.boot_generation);
    facts = role_bytes(q->facts.ptr, q->facts.len);
    budget = PyDict_New();
    if (op == NULL || subject == NULL || owner == NULL || target == NULL ||
        deadline == NULL || now == NULL || facts == NULL || budget == NULL) {
        goto fail;
    }
    if (PyDict_SetItemString(d, "op", op) != 0 ||
        PyDict_SetItemString(d, "subject", subject) != 0 ||
        PyDict_SetItemString(d, "owner", owner) != 0 ||
        PyDict_SetItemString(d, "target", target) != 0 ||
        PyDict_SetItemString(d, "deadline", deadline) != 0 ||
        PyDict_SetItemString(d, "now", now) != 0 ||
        PyDict_SetItemString(d, "facts", facts) != 0 ||
        role_set_u64(d, "kind", q->kind) != 0 ||
        role_set_u64(d, "mode", q->mode) != 0 ||
        role_set_u64(d, "binding_gen", q->binding_gen) != 0 ||
        role_set_u64(d, "task_gen", q->task_gen) != 0 ||
        role_set_u64(d, "view_epoch", q->view_epoch) != 0 ||
        role_set_u64(d, "policy_version", q->policy_version) != 0 ||
        role_set_u64(d, "facts_codec", q->facts_codec) != 0 ||
        role_set_u64(d, "flags", q->flags) != 0 ||
        role_set_u64(budget, "steps", q->budget.steps) != 0 ||
        role_set_u64(budget, "bytes", q->budget.bytes) != 0 ||
        role_set_u64(budget, "depth", q->budget.depth) != 0 ||
        PyDict_SetItemString(d, "budget", budget) != 0) {
        goto fail;
    }
    Py_XDECREF(op);
    Py_XDECREF(subject);
    Py_XDECREF(owner);
    Py_XDECREF(target);
    Py_XDECREF(deadline);
    Py_XDECREF(now);
    Py_XDECREF(facts);
    Py_XDECREF(budget);
    return d;
fail:
    Py_XDECREF(op);
    Py_XDECREF(subject);
    Py_XDECREF(owner);
    Py_XDECREF(target);
    Py_XDECREF(deadline);
    Py_XDECREF(now);
    Py_XDECREF(facts);
    Py_XDECREF(budget);
    Py_DECREF(d);
    PyErr_Clear();
    return NULL;
}

static lv_err auth_decide(void *ctx, const lv_auth_query *query,
                          lv_auth_result *out)
{
    bridge_py_plugin *p = (bridge_py_plugin *)ctx;
    PyGILState_STATE gs;
    PyObject *qdict = NULL;
    PyObject *fn = NULL;
    PyObject *args = NULL;
    bridge_py_call_result cr;
    lv_tri verdict = LV_TRI_UNDECIDABLE;
    uint32_t action = (uint32_t)LV_AUTH_UNDECIDED;
    lv_err status = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    uint64_t policy_version = 0u;
    uint32_t budget_kind = (uint32_t)LV_BUDGET_NONE;
    uint64_t evidence_digest = 0u;
    uint64_t max_steps = 0u;
    uint32_t max_depth = 0u;
    char detail[512];
    lv_err err;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->action = (uint32_t)LV_AUTH_UNDECIDED;
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_INTERNAL;
    detail[0] = '\0';
    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC ||
        p->role != (uint32_t)LV_BRIDGE_PY_ROLE_AUTH || query == NULL) {
        role_fill_diag(p, &out->diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "python auth query/context is invalid");
        return LV_E_INTERNAL;
    }
    if (!lvmps_op_id_valid(query->op) || !lvmps_cell_id_valid(query->subject) ||
        !bridge_mode_valid(query->mode) ||
        (query->facts.len > 0u && query->facts.ptr == NULL)) {
        return auth_fail(p, out, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         "python auth query fields are invalid");
    }
    err = bridge_py_plugin_pin(p, &out->diag);
    if (err != LV_OK) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->action = (uint32_t)LV_AUTH_UNDECIDED;
        out->status = err;
        out->reason = bridge_reason_for_err(err);
        return err;
    }
    max_steps = query->budget.steps;
    max_depth = query->budget.depth;
    policy_version = query->policy_version;
    memset(&cr, 0, sizeof(cr));
    gs = PyGILState_Ensure();
    qdict = auth_make_query(query);
    fn = PyObject_GetAttrString(p->instance, "decide");
    if (qdict == NULL || fn == NULL || !PyCallable_Check(fn)) {
        Py_XDECREF(qdict);
        Py_XDECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return auth_fail(p, out, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, "cannot build python auth call");
    }
    args = PyTuple_New(1);
    if (args == NULL) {
        Py_DECREF(qdict);
        Py_DECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return auth_fail(p, out, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                         "cannot allocate python auth arguments");
    }
    PyTuple_SET_ITEM(args, 0, qdict);
    bridge_py_call_with_budget(fn, args, max_steps, max_depth, p->timeout_ms,
                               &cr);
    Py_DECREF(fn);
    Py_DECREF(args);
    if (cr.budget_kind != 0) {
        if (cr.budget_kind == 3) {
            budget_kind = (uint32_t)LV_BUDGET_TIME_NS;
            bridge_py_plugin_note_timeout(p);
        } else {
            budget_kind = cr.budget_kind == 1 ? (uint32_t)LV_BUDGET_STEPS
                                              : (uint32_t)LV_BUDGET_DEPTH;
            bridge_py_plugin_note_budget(p);
        }
        (void)snprintf(detail, sizeof(detail),
                       "python auth plugin exceeded its declared budget");
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return auth_fail(p, out, LV_E_UNJUDGED, LV_REASON_BUDGET_EXHAUSTED,
                         budget_kind, detail);
    }
    if (cr.value == NULL) {
        bridge_py_plugin_note_exception(p);
        (void)snprintf(detail, sizeof(detail), "python auth plugin raised: %.150s",
                       cr.detail);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return auth_fail(p, out, LV_E_UNJUDGED, LV_REASON_UNDECIDABLE, 0u,
                         detail);
    }
    if (!PyDict_Check(cr.value)) {
        Py_DECREF(cr.value);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return auth_fail(p, out, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                         0u, "python auth plugin must return a dict");
    }
    {
        int rc;
        int64_t iv = 0;
        rc = role_parse_verdict(cr.value, "verdict", &verdict);
        if (rc != 1) {
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            action = (uint32_t)LV_AUTH_UNDECIDED;
            (void)snprintf(detail, sizeof(detail),
                           "python auth plugin returned missing or invalid verdict");
            goto auth_done;
        }
        rc = role_parse_action(cr.value, "action", &action);
        if (rc != 1) {
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            action = (uint32_t)LV_AUTH_UNDECIDED;
            (void)snprintf(detail, sizeof(detail),
                           "python auth plugin returned missing or invalid action");
            goto auth_done;
        }
        rc = role_get_i64(cr.value, "status", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > 255 || !bridge_err_closed((lv_err)iv)) {
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                verdict = LV_TRI_UNDECIDABLE;
                action = (uint32_t)LV_AUTH_UNDECIDED;
                (void)snprintf(detail, sizeof(detail),
                               "python auth plugin returned invalid status");
                goto auth_done;
            }
            status = (lv_err)iv;
        } else if (rc < 0) {
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            action = (uint32_t)LV_AUTH_UNDECIDED;
            (void)snprintf(detail, sizeof(detail),
                           "python auth plugin returned non-integer status");
            goto auth_done;
        } else {
            status = LV_OK;
        }
        rc = role_get_i64(cr.value, "reason", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > (int64_t)LV_REASON_SLOW_PATH_DISALLOWED) {
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                verdict = LV_TRI_UNDECIDABLE;
                action = (uint32_t)LV_AUTH_UNDECIDED;
                (void)snprintf(detail, sizeof(detail),
                               "python auth plugin returned invalid reason");
                goto auth_done;
            }
            reason = (lv_reason)iv;
        } else if (rc < 0) {
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            action = (uint32_t)LV_AUTH_UNDECIDED;
            (void)snprintf(detail, sizeof(detail),
                           "python auth plugin returned non-integer reason");
            goto auth_done;
        } else {
            reason = LV_REASON_NONE;
        }
        {
            uint64_t pv = 0u;
            rc = role_get_u64(cr.value, "policy_version", &pv);
            if (rc == 1) {
                policy_version = pv;
            } else if (rc < 0) {
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                verdict = LV_TRI_UNDECIDABLE;
                action = (uint32_t)LV_AUTH_UNDECIDED;
                (void)snprintf(detail, sizeof(detail),
                               "python auth plugin returned invalid policy_version");
                goto auth_done;
            }
        }
        if (policy_version == 0u) {
            policy_version = query->policy_version;
        }
        rc = role_get_evidence_digest(cr.value, &evidence_digest);
        if (rc < 0) {
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            verdict = LV_TRI_UNDECIDABLE;
            action = (uint32_t)LV_AUTH_UNDECIDED;
            (void)snprintf(detail, sizeof(detail),
                           "python auth plugin returned non-bytes evidence");
            goto auth_done;
        }
        /* Fail-closed normalization: only OK + LEGAL + ALLOW allows. */
        if (status != LV_OK) {
            action = (uint32_t)LV_AUTH_UNDECIDED;
            if (verdict == LV_TRI_LEGAL) {
                verdict = LV_TRI_UNDECIDABLE;
            }
        } else if (verdict == LV_TRI_LEGAL && action != (uint32_t)LV_AUTH_ALLOW) {
            verdict = LV_TRI_UNDECIDABLE;
            action = (uint32_t)LV_AUTH_UNDECIDED;
            status = LV_E_UNJUDGED;
            if (reason == LV_REASON_NONE) {
                reason = LV_REASON_UNDECIDABLE;
            }
        } else if (verdict != LV_TRI_LEGAL && action == (uint32_t)LV_AUTH_ALLOW) {
            action = (uint32_t)LV_AUTH_UNDECIDED;
            if (verdict == LV_TRI_UNDECIDABLE && status == LV_OK) {
                status = LV_E_UNJUDGED;
                if (reason == LV_REASON_NONE) {
                    reason = LV_REASON_UNDECIDABLE;
                }
            }
        }
        if (status != LV_OK && reason == LV_REASON_NONE) {
            reason = bridge_reason_for_err(status);
        } else if (status == LV_OK && verdict == LV_TRI_PROBLEM &&
                   reason == LV_REASON_NONE) {
            reason = LV_REASON_OUT_OF_SCOPE;
        } else if (status == LV_OK && verdict == LV_TRI_UNDECIDABLE &&
                   reason == LV_REASON_NONE) {
            reason = LV_REASON_UNDECIDABLE;
        }
    }
auth_done:
    if (cr.value != NULL) {
        Py_DECREF(cr.value);
    }
    PyErr_Clear();
    PyGILState_Release(gs);
    bridge_py_plugin_unpin(p);
    out->verdict = verdict;
    out->action = action;
    out->status = status;
    out->reason = reason;
    out->policy_version = policy_version;
    out->flags = 0u;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_POLICY;
    out->evidence.version = 1u;
    out->evidence.data = NULL;
    out->evidence.len = 0u;
    out->evidence.digest = evidence_digest;
    out->evidence.flags = 0u;
    out->evidence.reserved = 0u;
    role_fill_diag(p, &out->diag, status, reason, 0u,
                   detail[0] != '\0' ? detail : NULL);
    return status;
}

static lv_err auth_observe(void *ctx, const lv_auth_observe *event)
{
    bridge_py_plugin *p = (bridge_py_plugin *)ctx;
    PyGILState_STATE gs;
    PyObject *fn = NULL;
    PyObject *ev = NULL;
    PyObject *domain = NULL;
    PyObject *evidence = NULL;
    PyObject *args = NULL;
    PyObject *tmp = NULL;
    bridge_py_call_result cr;
    lv_err err;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC ||
        event == NULL || p->role != (uint32_t)LV_BRIDGE_PY_ROLE_AUTH) {
        return LV_E_INTERNAL;
    }
    err = bridge_py_plugin_pin(p, NULL);
    if (err != LV_OK) {
        return err;
    }
    memset(&cr, 0, sizeof(cr));
    gs = PyGILState_Ensure();
    ev = PyDict_New();
    domain = Py_BuildValue("(KKK)", (unsigned long long)event->domain.realm,
                           (unsigned long long)event->domain.instance,
                           (unsigned long long)event->domain.generation);
    evidence = role_bytes(event->evidence.ptr, event->evidence.len);
    fn = PyObject_GetAttrString(p->instance, "observe");
    if (ev == NULL || domain == NULL || evidence == NULL || fn == NULL ||
        !PyCallable_Check(fn)) {
        err = LV_E_TYPE_MISMATCH;
        goto observe_done;
    }
    if (PyDict_SetItemString(ev, "domain", domain) != 0 ||
        PyDict_SetItemString(ev, "evidence", evidence) != 0) {
        err = LV_E_INTERNAL;
        goto observe_done;
    }
    tmp = PyLong_FromUnsignedLong(event->kind);
    if (tmp == NULL || PyDict_SetItemString(ev, "kind", tmp) != 0) {
        err = LV_E_INTERNAL;
        goto observe_done;
    }
    Py_CLEAR(tmp);
    tmp = PyLong_FromUnsignedLong(event->flags);
    if (tmp == NULL || PyDict_SetItemString(ev, "flags", tmp) != 0) {
        err = LV_E_INTERNAL;
        goto observe_done;
    }
    Py_CLEAR(tmp);
    tmp = PyLong_FromUnsignedLongLong((unsigned long long)event->version);
    if (tmp == NULL || PyDict_SetItemString(ev, "version", tmp) != 0) {
        err = LV_E_INTERNAL;
        goto observe_done;
    }
    Py_CLEAR(tmp);
    args = PyTuple_New(1);
    if (args == NULL) {
        err = LV_E_INTERNAL;
        goto observe_done;
    }
    PyTuple_SET_ITEM(args, 0, ev);
    ev = NULL;
    bridge_py_call_with_budget(fn, args, 0u, 0u, p->timeout_ms, &cr);
    if (cr.value != NULL) {
        Py_DECREF(cr.value);
        err = LV_OK;
    } else {
        err = LV_E_UNJUDGED;
        if (cr.budget_kind != 0) {
            if (cr.budget_kind == 3) {
                bridge_py_plugin_note_timeout(p);
            } else {
                bridge_py_plugin_note_budget(p);
            }
        } else {
            bridge_py_plugin_note_exception(p);
        }
    }
observe_done:
    Py_XDECREF(tmp);
    Py_XDECREF(args);
    Py_XDECREF(fn);
    Py_XDECREF(ev);
    Py_XDECREF(domain);
    Py_XDECREF(evidence);
    PyErr_Clear();
    PyGILState_Release(gs);
    bridge_py_plugin_unpin(p);
    return err;
}

lv_err lvmps_bridge_python_plugin_auth_ops(lv_bridge_python_plugin *plugin,
                                           const lv_auth_ops **out,
                                           lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;
    bool has_observe = false;

    if (out == NULL || p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                ROLE_COMPONENT,
                                "auth ops arguments are invalid");
    }
    *out = NULL;
    if (p->role != (uint32_t)LV_BRIDGE_PY_ROLE_AUTH) {
        return bridge_fail_diag(p->session, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, ROLE_COMPONENT,
                                "plugin is not an auth plugin");
    }
    if (pthread_mutex_lock(&p->lock) != 0) {
        return bridge_fail_diag(p->session, diag, LV_E_INTERNAL,
                                LV_REASON_INTERNAL, ROLE_COMPONENT,
                                "plugin lock failed");
    }
    if (p->state == (uint32_t)LV_PLUGIN_UNLOADED ||
        p->state == (uint32_t)LV_PLUGIN_FAILED) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_STALE_HANDLE,
                                LV_REASON_HANDLE_STALE, ROLE_COMPONENT,
                                "python plugin is not active");
    }
    if (p->state != (uint32_t)LV_PLUGIN_ACTIVE) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY, ROLE_COMPONENT,
                                "python plugin is transitioning");
    }
    memset(&p->auth_ops, 0, sizeof(p->auth_ops));
    p->auth_ops.api_version = LVMPS_AUTH_API_VERSION;
    p->auth_ops.path_class = (uint32_t)LV_AUTH_SLOW;
    p->auth_ops.version = p->auth_version;
    p->auth_ops.flags = 0u;
    p->auth_ops.provider_id = p->auth_provider_id;
    p->auth_ops.provider_id_hash = p->auth_provider_hash;
    p->auth_ops.ctx = p;
    p->auth_ops.decide = auth_decide;
    p->auth_ops.observe = NULL;
    (void)pthread_mutex_unlock(&p->lock);
    {
        PyGILState_STATE gs = PyGILState_Ensure();
        PyObject *fn = PyObject_GetAttrString(p->instance, "observe");
        if (fn != NULL && PyCallable_Check(fn)) {
            has_observe = true;
        }
        Py_XDECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
    }
    if (has_observe) {
        p->auth_ops.observe = auth_observe;
    }
    *out = &p->auth_ops;
    if (diag != NULL) {
        (void)bridge_diag_fill(p->session, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, ROLE_COMPONENT,
                               ROLE_COMP_VERSION, NULL);
    }
    return LV_OK;
}

/* ------------------------------------------------------------ disposal role */

static lv_err disposal_fail(bridge_py_plugin *p, lv_disposal_result *out,
                            lv_err err, lv_reason reason, uint32_t budget_kind,
                            const char *detail)
{
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
    out->status = err;
    out->reason = bridge_reason_valid(reason) ? reason
                                              : bridge_reason_for_err(err);
    role_fill_diag(p, &out->diag, err, out->reason, budget_kind, detail);
    return out->status;
}

static PyObject *disposal_make_request(const lv_disposal_request *q)
{
    PyObject *d = PyDict_New();
    PyObject *op = NULL;
    PyObject *subject = NULL;
    PyObject *detail = NULL;
    PyObject *ev = NULL;

    if (d == NULL) {
        return NULL;
    }
    op = Py_BuildValue("(KKK)", (unsigned long long)q->op.issuance_domain,
                       (unsigned long long)q->op.boot_generation,
                       (unsigned long long)q->op.sequence);
    subject = Py_BuildValue("(KKK)", (unsigned long long)q->subject.realm,
                            (unsigned long long)q->subject.instance,
                            (unsigned long long)q->subject.generation);
    detail = role_bytes(q->detail.ptr, q->detail.len);
    ev = PyDict_New();
    if (op == NULL || subject == NULL || detail == NULL || ev == NULL) {
        goto fail;
    }
    if (PyDict_SetItemString(d, "op", op) != 0 ||
        PyDict_SetItemString(d, "subject", subject) != 0 ||
        PyDict_SetItemString(d, "detail", detail) != 0 ||
        PyDict_SetItemString(d, "evidence", ev) != 0 ||
        role_set_u64(d, "mode", q->mode) != 0 ||
        role_set_u64(d, "phase", q->phase) != 0 ||
        role_set_u64(d, "reason", q->reason) != 0 ||
        role_set_u64(d, "categories", q->categories) != 0 ||
        role_set_u64(d, "fault_ref", q->fault_ref) != 0 ||
        role_set_u64(d, "commit_ref", q->commit_ref) != 0 ||
        role_set_u64(d, "detail_codec", q->detail_codec) != 0 ||
        role_set_u64(d, "budget_steps", q->budget_steps) != 0 ||
        role_set_u64(ev, "kind", q->evidence.kind) != 0 ||
        role_set_u64(ev, "version", q->evidence.version) != 0 ||
        role_set_u64(ev, "digest", q->evidence.digest) != 0 ||
        role_set_u64(ev, "len", q->evidence.len) != 0 ||
        role_set_bytes(ev, "data", q->evidence.data, q->evidence.len) != 0) {
        goto fail;
    }
    Py_XDECREF(op);
    Py_XDECREF(subject);
    Py_XDECREF(detail);
    Py_XDECREF(ev);
    return d;
fail:
    Py_XDECREF(op);
    Py_XDECREF(subject);
    Py_XDECREF(detail);
    Py_XDECREF(ev);
    Py_DECREF(d);
    PyErr_Clear();
    return NULL;
}

static lv_err disposal_dispose(void *ctx, const lv_disposal_request *request,
                               lv_disposal_result *out)
{
    bridge_py_plugin *p = (bridge_py_plugin *)ctx;
    PyGILState_STATE gs;
    PyObject *rdict = NULL;
    PyObject *fn = NULL;
    PyObject *args = NULL;
    bridge_py_call_result cr;
    lv_tri verdict = LV_TRI_UNDECIDABLE;
    uint32_t outcome = (uint32_t)LV_DISPOSAL_FAILED;
    lv_err status = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    uint64_t evidence_digest = 0u;
    char detail[512];
    lv_err err;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    memset(out, 0, sizeof(*out));
    out->verdict = LV_TRI_UNDECIDABLE;
    out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
    out->status = LV_E_INTERNAL;
    out->reason = LV_REASON_INTERNAL;
    detail[0] = '\0';
    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC ||
        p->role != (uint32_t)LV_BRIDGE_PY_ROLE_DISPOSAL || request == NULL) {
        role_fill_diag(p, &out->diag, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                       "python disposal request/context is invalid");
        return LV_E_INTERNAL;
    }
    if (!lvmps_op_id_valid(request->op) ||
        !lvmps_cell_id_valid(request->subject) ||
        !bridge_mode_valid(request->mode) ||
        (request->phase != (uint32_t)LV_FAULT_PHASE_BLOCKED &&
         request->phase != (uint32_t)LV_FAULT_PHASE_EFFECTIVE &&
         request->phase != (uint32_t)LV_FAULT_PHASE_UNKNOWN &&
         request->phase != (uint32_t)LV_FAULT_PHASE_BYPASS) ||
        !bridge_reason_valid((lv_reason)request->reason) ||
        (request->evidence.len > 0u && request->evidence.data == NULL) ||
        (request->detail.len > 0u && request->detail.ptr == NULL)) {
        return disposal_fail(p, out, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                             "python disposal request fields are invalid");
    }
    err = bridge_py_plugin_pin(p, &out->diag);
    if (err != LV_OK) {
        out->verdict = LV_TRI_UNDECIDABLE;
        out->outcome = (uint32_t)LV_DISPOSAL_FAILED;
        out->status = err;
        out->reason = bridge_reason_for_err(err);
        return err;
    }
    memset(&cr, 0, sizeof(cr));
    gs = PyGILState_Ensure();
    rdict = disposal_make_request(request);
    fn = PyObject_GetAttrString(p->instance, "dispose");
    if (rdict == NULL || fn == NULL || !PyCallable_Check(fn)) {
        Py_XDECREF(rdict);
        Py_XDECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return disposal_fail(p, out, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, 0u,
                             "cannot build python disposal call");
    }
    args = PyTuple_New(1);
    if (args == NULL) {
        Py_DECREF(rdict);
        Py_DECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return disposal_fail(p, out, LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                             "cannot allocate python disposal arguments");
    }
    PyTuple_SET_ITEM(args, 0, rdict);
    bridge_py_call_with_budget(fn, args, (uint64_t)request->budget_steps, 0u,
                               p->timeout_ms, &cr);
    Py_DECREF(fn);
    Py_DECREF(args);
    if (cr.budget_kind != 0) {
        if (cr.budget_kind == 3) {
            bridge_py_plugin_note_timeout(p);
        } else {
            bridge_py_plugin_note_budget(p);
        }
        (void)snprintf(detail, sizeof(detail),
                       "python disposal plugin exceeded its budget");
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return disposal_fail(p, out, LV_E_UNJUDGED,
                             LV_REASON_BUDGET_EXHAUSTED,
                             cr.budget_kind == 3 ? (uint32_t)LV_BUDGET_TIME_NS
                                                 : (uint32_t)LV_BUDGET_STEPS,
                             detail);
    }
    if (cr.value == NULL) {
        bridge_py_plugin_note_exception(p);
        (void)snprintf(detail, sizeof(detail),
                       "python disposal plugin raised: %.150s", cr.detail);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return disposal_fail(p, out, LV_E_UNJUDGED, LV_REASON_UNDECIDABLE, 0u,
                             detail);
    }
    if (!PyDict_Check(cr.value)) {
        Py_DECREF(cr.value);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return disposal_fail(p, out, LV_E_TYPE_MISMATCH,
                             LV_REASON_TYPE_MISMATCH, 0u,
                             "python disposal plugin must return a dict");
    }
    {
        int rc;
        int64_t iv = 0;
        rc = role_parse_disposal_outcome(cr.value, "outcome", &outcome);
        if (rc != 1) {
            outcome = (uint32_t)LV_DISPOSAL_FAILED;
            verdict = LV_TRI_UNDECIDABLE;
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            (void)snprintf(detail, sizeof(detail),
                           "python disposal plugin returned missing or invalid outcome");
            goto disposal_done;
        }
        rc = role_parse_verdict(cr.value, "verdict", &verdict);
        if (rc != 1) {
            verdict = LV_TRI_UNDECIDABLE;
            if (rc < 0) {
                (void)snprintf(detail, sizeof(detail),
                               "python disposal plugin returned invalid verdict");
                outcome = (uint32_t)LV_DISPOSAL_FAILED;
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                goto disposal_done;
            }
            /* missing verdict is informational only; default undecidable */
        }
        rc = role_get_i64(cr.value, "status", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > 255 || !bridge_err_closed((lv_err)iv)) {
                outcome = (uint32_t)LV_DISPOSAL_FAILED;
                verdict = LV_TRI_UNDECIDABLE;
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                (void)snprintf(detail, sizeof(detail),
                               "python disposal plugin returned invalid status");
                goto disposal_done;
            }
            status = (lv_err)iv;
        } else if (rc < 0) {
            outcome = (uint32_t)LV_DISPOSAL_FAILED;
            verdict = LV_TRI_UNDECIDABLE;
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            (void)snprintf(detail, sizeof(detail),
                           "python disposal plugin returned non-integer status");
            goto disposal_done;
        } else {
            status = LV_OK;
        }
        rc = role_get_i64(cr.value, "reason", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > (int64_t)LV_REASON_SLOW_PATH_DISALLOWED) {
                outcome = (uint32_t)LV_DISPOSAL_FAILED;
                verdict = LV_TRI_UNDECIDABLE;
                status = LV_E_TYPE_MISMATCH;
                reason = LV_REASON_TYPE_MISMATCH;
                (void)snprintf(detail, sizeof(detail),
                               "python disposal plugin returned invalid reason");
                goto disposal_done;
            }
            reason = (lv_reason)iv;
        } else if (rc < 0) {
            outcome = (uint32_t)LV_DISPOSAL_FAILED;
            verdict = LV_TRI_UNDECIDABLE;
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            (void)snprintf(detail, sizeof(detail),
                           "python disposal plugin returned non-integer reason");
            goto disposal_done;
        } else {
            reason = LV_REASON_NONE;
        }
        rc = role_get_evidence_digest(cr.value, &evidence_digest);
        if (rc < 0) {
            outcome = (uint32_t)LV_DISPOSAL_FAILED;
            verdict = LV_TRI_UNDECIDABLE;
            status = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            (void)snprintf(detail, sizeof(detail),
                           "python disposal plugin returned non-bytes evidence");
            goto disposal_done;
        }
        /* Fail closed: non-OK status, invalid/unknown outcome, or FAILED
         * outcome all map to FAILED + UNDECIDABLE; never allow/exempt. */
        if (status != LV_OK || outcome == (uint32_t)LV_DISPOSAL_FAILED) {
            outcome = (uint32_t)LV_DISPOSAL_FAILED;
            verdict = LV_TRI_UNDECIDABLE;
            if (status == LV_OK) {
                status = LV_E_UNJUDGED;
            }
            if (reason == LV_REASON_NONE) {
                reason = bridge_reason_for_err(status);
            }
        } else if (verdict == LV_TRI_LEGAL) {
            /* Informational verdict: handled/deferred success may carry any
             * valid verdict; keep it only when consistent (not allow). */
            verdict = LV_TRI_UNDECIDABLE;
        }
    }
disposal_done:
    if (cr.value != NULL) {
        Py_DECREF(cr.value);
    }
    PyErr_Clear();
    PyGILState_Release(gs);
    bridge_py_plugin_unpin(p);
    out->verdict = verdict;
    out->outcome = outcome;
    out->status = status;
    out->reason = reason;
    out->flags = 0u;
    out->evidence.kind = (uint32_t)LV_EVIDENCE_DISPOSAL;
    out->evidence.version = 1u;
    out->evidence.data = NULL;
    out->evidence.len = 0u;
    out->evidence.digest = evidence_digest;
    out->evidence.flags = 0u;
    out->evidence.reserved = 0u;
    role_fill_diag(p, &out->diag, status, reason, 0u,
                   detail[0] != '\0' ? detail : NULL);
    return status;
}

lv_err lvmps_bridge_python_plugin_disposal_ops(lv_bridge_python_plugin *plugin,
                                               const lv_disposal_ops **out,
                                               lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (out == NULL || p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                ROLE_COMPONENT,
                                "disposal ops arguments are invalid");
    }
    *out = NULL;
    if (p->role != (uint32_t)LV_BRIDGE_PY_ROLE_DISPOSAL) {
        return bridge_fail_diag(p->session, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, ROLE_COMPONENT,
                                "plugin is not a disposal plugin");
    }
    if (pthread_mutex_lock(&p->lock) != 0) {
        return bridge_fail_diag(p->session, diag, LV_E_INTERNAL,
                                LV_REASON_INTERNAL, ROLE_COMPONENT,
                                "plugin lock failed");
    }
    if (p->state == (uint32_t)LV_PLUGIN_UNLOADED ||
        p->state == (uint32_t)LV_PLUGIN_FAILED) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_STALE_HANDLE,
                                LV_REASON_HANDLE_STALE, ROLE_COMPONENT,
                                "python plugin is not active");
    }
    if (p->state != (uint32_t)LV_PLUGIN_ACTIVE) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY, ROLE_COMPONENT,
                                "python plugin is transitioning");
    }
    memset(&p->disposal_ops, 0, sizeof(p->disposal_ops));
    p->disposal_ops.api_version = LVMPS_DISPOSAL_API_VERSION;
    p->disposal_ops.path_class = (uint32_t)LV_DISPOSAL_SLOW;
    p->disposal_ops.version = p->disposal_version;
    p->disposal_ops.flags = 0u;
    p->disposal_ops.plugin_id = p->plugin_id;
    p->disposal_ops.plugin_id_hash = p->plugin_id_hash;
    p->disposal_ops.categories = p->disposal_categories;
    p->disposal_ops.max_retries = p->disposal_max_retries;
    p->disposal_ops.ctx = p;
    p->disposal_ops.dispose = disposal_dispose;
    (void)pthread_mutex_unlock(&p->lock);
    *out = &p->disposal_ops;
    if (diag != NULL) {
        (void)bridge_diag_fill(p->session, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, ROLE_COMPONENT,
                               ROLE_COMP_VERSION, NULL);
    }
    return LV_OK;
}

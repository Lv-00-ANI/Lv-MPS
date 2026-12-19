/* lv-MPS v1.11 M7: Python user-plugin instances (load/call/unload, state
 * export/import, handover primitives).
 *
 * A plugin module/file is bound by the trusted loader (path + class); the
 * bridge validates identity consistency (PLUGIN_ID/VERSION/ROLE), constructs a
 * real CPython object under the GIL, calls init(env) and keeps the instance
 * private. Business calls map the public lv_user_call/lv_user_call_result ABI
 * to the Python call(request) protocol; the explicit outcome is never inferred
 * from status. A Python exception, budget/timeout or malformed result maps
 * fail closed to UNKNOWN (a language exception never implies "not performed").
 *
 * Unload stops at E_DRAINING while calls are in flight; a fini exception leaves
 * the plugin UNLOAD_FAILED and retryable (the failure is not swallowed); the
 * handle becomes stale after a successful unload. State export/import use the
 * canonical bridge value codec and reject live Handle values (state is a
 * serialized representation, not a Python address or live capability).
 *
 * No plugin/session lock is held while Python runs. In-flight pins keep the
 * instance alive; unload checks inflight under the plugin lock before fini.
 *
 * ASCII-only by contract.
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

#define PLUGIN_COMPONENT LVMPS_BRIDGE_PY_COMPONENT
#define PLUGIN_COMP_VERSION LVMPS_BRIDGE_PY_COMPONENT_VERSION
#define PLUGIN_DETAIL_MAX 240u
#define PLUGIN_DETAIL_LONG 512u

/* ------------------------------------------------------------ small helpers */

static void plugin_copy_str(char *dst, size_t cap, const char *src)
{
    size_t n;

    if (dst == NULL || cap == 0u) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    n = strlen(src);
    if (n >= cap) {
        n = cap - 1u;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool plugin_callable(PyObject *obj, const char *name)
{
    PyObject *fn = PyObject_GetAttrString(obj, name);
    bool ok = fn != NULL && PyCallable_Check(fn);

    Py_XDECREF(fn);
    PyErr_Clear();
    return ok;
}

static int py_dict_get_u64(PyObject *dict, const char *key, uint64_t *out)
{
    PyObject *v;
    unsigned long long x;

    if (dict == NULL || out == NULL) {
        return -1;
    }
    v = PyDict_GetItemString(dict, key); /* borrowed */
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

static int py_dict_get_i64(PyObject *dict, const char *key, int64_t *out)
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

/* Returns borrowed pointer or NULL; 0 missing, -1 wrong type. */
static int py_dict_get_utf8(PyObject *dict, const char *key, const char **out,
                            Py_ssize_t *out_len)
{
    PyObject *v;
    const char *s;
    Py_ssize_t n = 0;

    if (dict == NULL || out == NULL) {
        return -1;
    }
    v = PyDict_GetItemString(dict, key);
    if (v == NULL) {
        return 0;
    }
    if (!PyUnicode_Check(v)) {
        return -1;
    }
    s = PyUnicode_AsUTF8AndSize(v, &n);
    if (s == NULL || n < 0) {
        PyErr_Clear();
        return -1;
    }
    *out = s;
    if (out_len != NULL) {
        *out_len = n;
    }
    return 1;
}

static int py_dict_get_bytes(PyObject *dict, const char *key,
                             const uint8_t **ptr, size_t *len)
{
    PyObject *v;

    if (dict == NULL || ptr == NULL || len == NULL) {
        return -1;
    }
    v = PyDict_GetItemString(dict, key);
    if (v == NULL) {
        return 0;
    }
    if (!PyBytes_Check(v)) {
        return -1;
    }
    *ptr = (const uint8_t *)PyBytes_AS_STRING(v);
    *len = (size_t)PyBytes_GET_SIZE(v);
    return 1;
}

static PyObject *py_cell_tuple(lv_cell_id id)
{
    return Py_BuildValue("(KKK)", (unsigned long long)id.realm,
                         (unsigned long long)id.instance,
                         (unsigned long long)id.generation);
}

static PyObject *py_op_tuple(lv_op_id op)
{
    return Py_BuildValue("(KKK)", (unsigned long long)op.issuance_domain,
                         (unsigned long long)op.boot_generation,
                         (unsigned long long)op.sequence);
}

static int py_dict_set_u64(PyObject *dict, const char *key, uint64_t v)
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

static int py_dict_set_str(PyObject *dict, const char *key, const char *s)
{
    PyObject *o = PyUnicode_FromString(s != NULL ? s : "");
    int rc;

    if (o == NULL) {
        return -1;
    }
    rc = PyDict_SetItemString(dict, key, o);
    Py_DECREF(o);
    return rc;
}

static PyObject *py_target_obj(const lv_handle *h)
{
    if (bridge_handle_is_zero(h)) {
        Py_RETURN_NONE;
    }
    return bridge_py_handle_obj(h);
}

/* ----------------------------------------------------------- plugin registry */

uint32_t bridge_py_plugins_active(const bridge_session *s)
{
    uint32_t n = 0u;

    if (s != NULL && pthread_mutex_lock((pthread_mutex_t *)&s->lock) == 0) {
        n = s->active_plugins;
        (void)pthread_mutex_unlock((pthread_mutex_t *)&s->lock);
    }
    return n;
}

void bridge_py_plugins_release_all(bridge_session *s)
{
    bridge_py_plugin *p;

    if (s == NULL || s->plugin_list == NULL) {
        return;
    }
    p = (bridge_py_plugin *)s->plugin_list;
    while (p != NULL) {
        bridge_py_plugin *next = p->next;
        p->magic = 0u;
        (void)pthread_mutex_destroy(&p->lock);
        free(p);
        p = next;
    }
    s->plugin_list = NULL;
    s->active_plugins = 0u;
    s->total_plugins = 0u;
}

/* Reserve a plugin record in the session list; active_plugins includes the
 * LOADING record so session fini cannot run concurrently with a load. */
static bridge_py_plugin *plugin_alloc(bridge_session *s)
{
    bridge_py_plugin *p;

    p = (bridge_py_plugin *)calloc(1u, sizeof(*p));
    if (p == NULL) {
        return NULL;
    }
    p->magic = LVMPS_BRIDGE_PLUGIN_MAGIC;
    p->session = s;
    p->state = (uint32_t)LV_PLUGIN_LOADING;
    (void)pthread_mutex_init(&p->lock, NULL);
    if (pthread_mutex_lock(&s->lock) != 0) {
        (void)pthread_mutex_destroy(&p->lock);
        free(p);
        return NULL;
    }
    if (s->state != (uint32_t)BRIDGE_SESSION_ACTIVE) {
        (void)pthread_mutex_unlock(&s->lock);
        (void)pthread_mutex_destroy(&p->lock);
        free(p);
        return NULL;
    }
    if (s->total_plugins >= LVMPS_BRIDGE_PLUGIN_MAX_TOTAL ||
        s->active_plugins >= LVMPS_BRIDGE_PLUGIN_MAX_ACTIVE) {
        (void)pthread_mutex_unlock(&s->lock);
        (void)pthread_mutex_destroy(&p->lock);
        free(p);
        return NULL;
    }
    p->next = (bridge_py_plugin *)s->plugin_list;
    s->plugin_list = p;
    s->total_plugins += 1u;
    s->active_plugins += 1u;
    (void)pthread_mutex_unlock(&s->lock);
    return p;
}

static void plugin_drop(bridge_session *s, bridge_py_plugin *p)
{
    bridge_py_plugin **pp;
    bool found = false;

    if (s == NULL || p == NULL) {
        return;
    }
    if (pthread_mutex_lock(&s->lock) == 0) {
        for (pp = (bridge_py_plugin **)&s->plugin_list; *pp != NULL;
             pp = &(*pp)->next) {
            if (*pp == p) {
                *pp = p->next;
                found = true;
                break;
            }
        }
        if (found) {
            if (s->active_plugins > 0u) {
                s->active_plugins -= 1u;
            }
            if (s->total_plugins > 0u) {
                s->total_plugins -= 1u;
            }
        }
        (void)pthread_mutex_unlock(&s->lock);
    }
    if (found) {
        p->magic = 0u;
        (void)pthread_mutex_destroy(&p->lock);
        free(p);
    }
}

/* -------------------------------------------------------- pin / diagnostics */

lv_err bridge_py_plugin_pin_ex(bridge_py_plugin *plugin, lv_diag *diag,
                               bool allow_draining)
{
    lv_err err = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    const char *detail = NULL;

    if (plugin == NULL || plugin->magic != LVMPS_BRIDGE_PLUGIN_MAGIC ||
        plugin->session == NULL ||
        plugin->session->magic != LVMPS_BRIDGE_SESSION_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "python plugin handle is invalid");
    }
    if (pthread_mutex_lock(&plugin->lock) != 0) {
        return bridge_fail_diag(plugin->session, diag, LV_E_INTERNAL,
                                LV_REASON_INTERNAL, PLUGIN_COMPONENT,
                                "python plugin lock failed");
    }
    switch (plugin->state) {
    case (uint32_t)LV_PLUGIN_ACTIVE:
        if (plugin->draining != 0u && !allow_draining) {
            err = LV_E_DRAINING;
            reason = LV_REASON_NOT_READY;
            detail = "python plugin is draining for handover";
        } else if (plugin->inflight == UINT32_MAX) {
            err = LV_E_POOL_FULL;
            reason = LV_REASON_CAPACITY;
            detail = "python plugin in-flight count is saturated";
        } else {
            plugin->inflight += 1u;
        }
        break;
    case (uint32_t)LV_PLUGIN_UNLOADED:
        err = LV_E_STALE_HANDLE;
        reason = LV_REASON_HANDLE_STALE;
        detail = "python plugin handle is stale (unloaded)";
        break;
    case (uint32_t)LV_PLUGIN_UNLOAD_FAILED:
        err = LV_E_NOT_READY;
        reason = LV_REASON_NOT_READY;
        detail = "python plugin unload failed and is retryable";
        break;
    case (uint32_t)LV_PLUGIN_UNLOADING:
    case (uint32_t)LV_PLUGIN_LOADING:
        err = LV_E_DRAINING;
        reason = LV_REASON_NOT_READY;
        detail = "python plugin is transitioning";
        break;
    case (uint32_t)LV_PLUGIN_FAILED:
    default:
        err = LV_E_NOT_READY;
        reason = LV_REASON_NOT_READY;
        detail = "python plugin is not active";
        break;
    }
    (void)pthread_mutex_unlock(&plugin->lock);
    if (err != LV_OK) {
        return bridge_fail_diag(plugin->session, diag, err, reason,
                                PLUGIN_COMPONENT, detail);
    }
    return LV_OK;
}

lv_err bridge_py_plugin_pin(bridge_py_plugin *plugin, lv_diag *diag)
{
    return bridge_py_plugin_pin_ex(plugin, diag, false);
}

void bridge_py_plugin_unpin(bridge_py_plugin *plugin)
{
    if (plugin == NULL || plugin->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return;
    }
    if (pthread_mutex_lock(&plugin->lock) == 0) {
        if (plugin->inflight > 0u) {
            plugin->inflight -= 1u;
        }
        (void)pthread_mutex_unlock(&plugin->lock);
    }
}

lv_err bridge_py_plugin_fail(bridge_py_plugin *plugin, lv_diag *diag,
                             lv_err err, lv_reason reason, uint32_t flags,
                             uint32_t budget_kind, const char *detail)
{
    bridge_session *s = plugin != NULL ? plugin->session : NULL;

    err = bridge_err_normalize(err);
    if (err == LV_OK) {
        err = LV_E_INTERNAL;
    }
    if (diag != NULL) {
        (void)bridge_diag_fill(s, diag, err,
                               bridge_reason_valid(reason)
                                   ? reason
                                   : bridge_reason_for_err(err),
                               flags, budget_kind, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, detail);
    }
    return err;
}

uint32_t bridge_py_timeout_effective(uint32_t call_ms, uint32_t plugin_ms)
{
    if (call_ms == 0u) {
        return plugin_ms;
    }
    if (plugin_ms == 0u) {
        return call_ms;
    }
    return call_ms < plugin_ms ? call_ms : plugin_ms;
}

static void plugin_note_counter(bridge_py_plugin *plugin, uint64_t *counter)
{
    if (plugin != NULL && plugin->session != NULL &&
        pthread_mutex_lock(&plugin->session->lock) == 0) {
        *counter += 1u;
        (void)pthread_mutex_unlock(&plugin->session->lock);
    }
}

void bridge_py_plugin_note_timeout(bridge_py_plugin *plugin)
{
    plugin_note_counter(plugin, &plugin->session->stat_timeouts);
}

void bridge_py_plugin_note_budget(bridge_py_plugin *plugin)
{
    plugin_note_counter(plugin, &plugin->session->stat_budget_exceeded);
}

void bridge_py_plugin_note_exception(bridge_py_plugin *plugin)
{
    plugin_note_counter(plugin, &plugin->session->stat_exceptions);
}

void bridge_py_plugin_note_handle_stale(bridge_py_plugin *plugin)
{
    plugin_note_counter(plugin, &plugin->session->stat_handle_stale);
}

/* ----------------------------------------------------------- module loading */

static bool plugin_source_is_file(const char *path)
{
    size_t n = strlen(path);

    if (strchr(path, '/') != NULL) {
        return true;
    }
    return n >= 3u && strcmp(path + n - 3u, ".py") == 0;
}

/* Load plugin module from source file or by import (GIL held). */
static lv_err plugin_load_module(const char *path, PyObject **out_module,
                                 char *detail, size_t dcap)
{
    PyObject *mod = NULL;

    *out_module = NULL;
    if (plugin_source_is_file(path)) {
        FILE *fp = fopen(path, "rb");
        PyObject *dict;
        PyObject *res;
        if (fp == NULL) {
            (void)snprintf(detail, dcap, "python plugin source file not found");
            return LV_E_NOT_READY;
        }
        mod = PyModule_New("lv_mps_plugin");
        if (mod == NULL) {
            fclose(fp);
            PyErr_Clear();
            (void)snprintf(detail, dcap, "cannot allocate plugin module");
            return LV_E_NOT_READY;
        }
        dict = PyModule_GetDict(mod); /* borrowed */
        (void)PyDict_SetItemString(dict, "__builtins__", PyEval_GetBuiltins());
        {
            PyObject *fileobj = PyUnicode_FromString(path);
            if (fileobj != NULL) {
                (void)PyDict_SetItemString(dict, "__file__", fileobj);
                Py_DECREF(fileobj);
            }
        }
        res = PyRun_File(fp, path, Py_file_input, dict, dict);
        fclose(fp);
        if (res == NULL) {
            char exc[160];
            bridge_py_exc_detail(exc, sizeof(exc));
            (void)snprintf(detail, dcap, "python plugin source load failed: %s",
                           exc);
            Py_DECREF(mod);
            return LV_E_NOT_READY;
        }
        Py_DECREF(res);
        *out_module = mod;
        return LV_OK;
    }
    mod = PyImport_ImportModule(path);
    if (mod == NULL) {
        char exc[160];
        bridge_py_exc_detail(exc, sizeof(exc));
        (void)snprintf(detail, dcap, "python plugin import failed: %s", exc);
        return LV_E_NOT_READY;
    }
    *out_module = mod;
    return LV_OK;
}

static int plugin_role_from_str(const char *s, uint32_t *out)
{
    if (s == NULL) {
        return -1;
    }
    if (strcmp(s, "business") == 0) {
        *out = (uint32_t)LV_BRIDGE_PY_ROLE_BUSINESS;
        return 0;
    }
    if (strcmp(s, "checker") == 0) {
        *out = (uint32_t)LV_BRIDGE_PY_ROLE_CHECKER;
        return 0;
    }
    if (strcmp(s, "auth") == 0) {
        *out = (uint32_t)LV_BRIDGE_PY_ROLE_AUTH;
        return 0;
    }
    if (strcmp(s, "disposal") == 0) {
        *out = (uint32_t)LV_BRIDGE_PY_ROLE_DISPOSAL;
        return 0;
    }
    return -1;
}

static const char *plugin_role_name(uint32_t role)
{
    switch (role) {
    case (uint32_t)LV_BRIDGE_PY_ROLE_BUSINESS:
        return "business";
    case (uint32_t)LV_BRIDGE_PY_ROLE_CHECKER:
        return "checker";
    case (uint32_t)LV_BRIDGE_PY_ROLE_AUTH:
        return "auth";
    case (uint32_t)LV_BRIDGE_PY_ROLE_DISPOSAL:
        return "disposal";
    default:
        return "unknown";
    }
}

static lv_err plugin_meta_path_class(PyObject *dict, const char *meta_key,
                                     const char *what, char *detail,
                                     size_t dcap)
{
    PyObject *meta = PyDict_GetItemString(dict, meta_key);
    const char *pc = NULL;
    int rc;

    if (meta == NULL || !PyDict_Check(meta)) {
        return LV_OK; /* missing metadata is reported by the role parser */
    }
    rc = py_dict_get_utf8(meta, "path_class", &pc, NULL);
    if (rc == 0) {
        return LV_OK;
    }
    if (rc < 0 || strcmp(pc, "slow") != 0) {
        (void)snprintf(detail, dcap,
                       "python %s must declare slow path (path_class='slow')",
                       what);
        return LV_E_TYPE_MISMATCH;
    }
    return LV_OK;
}

static lv_err plugin_parse_checker_meta(bridge_py_plugin *p, PyObject *dict,
                                        char *detail, size_t dcap)
{
    PyObject *meta = PyDict_GetItemString(dict, "CHECKER");
    PyObject *budget;
    PyObject *deps;
    uint64_t v = 0u;
    const char *s = NULL;
    int rc;

    if (meta == NULL || !PyDict_Check(meta)) {
        (void)snprintf(detail, dcap,
                       "checker plugin must define CHECKER metadata dict");
        return LV_E_TYPE_MISMATCH;
    }
    rc = plugin_meta_path_class(dict, "CHECKER", "checker", detail, dcap);
    if (rc != LV_OK) {
        return rc;
    }
    rc = py_dict_get_utf8(meta, "checker_id", &s, NULL);
    if (rc != 1 || s[0] == '\0' || strlen(s) >= LVMPS_BRIDGE_PLUGIN_ID_MAX) {
        (void)snprintf(detail, dcap, "checker CHECKER.checker_id is missing or invalid");
        return LV_E_TYPE_MISMATCH;
    }
    plugin_copy_str(p->checker_id, sizeof(p->checker_id), s);
    p->checker_id_hash = lvmps_fnv1a64(p->checker_id, strlen(p->checker_id));
    if (py_dict_get_u64(meta, "version", &v) != 1 || v == 0u ||
        v > UINT32_MAX) {
        (void)snprintf(detail, dcap, "checker CHECKER.version is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    p->checker_version = (uint32_t)v;
    if (py_dict_get_u64(meta, "type_id", &p->checker_type_id) != 1 ||
        p->checker_type_id == 0u) {
        (void)snprintf(detail, dcap, "checker CHECKER.type_id is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    if (py_dict_get_u64(meta, "type_version", &p->checker_type_version) != 1 ||
        p->checker_type_version == 0u) {
        (void)snprintf(detail, dcap, "checker CHECKER.type_version is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    if (py_dict_get_u64(meta, "content_hash", &p->checker_content_hash) != 1 ||
        p->checker_content_hash == 0u) {
        (void)snprintf(detail, dcap, "checker CHECKER.content_hash is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    budget = PyDict_GetItemString(meta, "budget");
    if (budget == NULL || !PyDict_Check(budget)) {
        (void)snprintf(detail, dcap, "checker CHECKER.budget dict is missing");
        return LV_E_TYPE_MISMATCH;
    }
    if (py_dict_get_u64(budget, "steps", &p->checker_budget.steps) != 1 ||
        p->checker_budget.steps == 0u) {
        (void)snprintf(detail, dcap, "checker budget.steps must be non-zero");
        return LV_E_TYPE_MISMATCH;
    }
    if (py_dict_get_u64(budget, "bytes", &p->checker_budget.bytes) != 1 ||
        p->checker_budget.bytes == 0u) {
        (void)snprintf(detail, dcap, "checker budget.bytes must be non-zero");
        return LV_E_TYPE_MISMATCH;
    }
    if (py_dict_get_u64(budget, "depth", &v) != 1 || v == 0u ||
        v > UINT32_MAX) {
        (void)snprintf(detail, dcap, "checker budget.depth must be non-zero");
        return LV_E_TYPE_MISMATCH;
    }
    p->checker_budget.depth = (uint32_t)v;
    p->checker_budget.reserved = 0u;
    deps = PyDict_GetItemString(meta, "dependencies");
    if (deps != NULL && deps != Py_None) {
        Py_ssize_t n;
        Py_ssize_t i;
        if (!PyList_Check(deps)) {
            (void)snprintf(detail, dcap,
                           "checker CHECKER.dependencies must be a list");
            return LV_E_TYPE_MISMATCH;
        }
        n = PyList_GET_SIZE(deps);
        if (n < 0 || n > (Py_ssize_t)LVMPS_BRIDGE_PLUGIN_MAX_DEPS) {
            (void)snprintf(detail, dcap,
                           "checker dependency count exceeds bridge limit");
            return LV_E_ARENA_FULL;
        }
        for (i = 0; i < n; ++i) {
            PyObject *d = PyList_GET_ITEM(deps, i);
            uint64_t minv = 0u;
            if (!PyDict_Check(d)) {
                (void)snprintf(detail, dcap,
                               "checker dependency entry must be a dict");
                return LV_E_TYPE_MISMATCH;
            }
            rc = py_dict_get_utf8(d, "checker_id", &s, NULL);
            if (rc != 1 || s[0] == '\0' ||
                strlen(s) >= LVMPS_BRIDGE_PLUGIN_ID_MAX) {
                (void)snprintf(detail, dcap,
                               "checker dependency checker_id is invalid");
                return LV_E_TYPE_MISMATCH;
            }
            plugin_copy_str(p->checker_dep_ids[i],
                            sizeof(p->checker_dep_ids[i]), s);
            if (py_dict_get_u64(d, "min_version", &minv) != 1 || minv == 0u) {
                (void)snprintf(detail, dcap,
                               "checker dependency min_version is invalid");
                return LV_E_TYPE_MISMATCH;
            }
            p->checker_deps[i].checker_id = p->checker_dep_ids[i];
            p->checker_deps[i].checker_id_hash =
                lvmps_fnv1a64(p->checker_deps[i].checker_id,
                              strlen(p->checker_deps[i].checker_id));
            p->checker_deps[i].min_version = minv;
            p->checker_deps[i].reserved = 0u;
        }
        p->checker_dep_count = (uint32_t)n;
    } else {
        p->checker_dep_count = 0u;
    }
    p->checker_ops.dependencies =
        p->checker_dep_count > 0u ? p->checker_deps : NULL;
    p->checker_ops.dependency_count = p->checker_dep_count;
    return LV_OK;
}

static lv_err plugin_parse_auth_meta(bridge_py_plugin *p, PyObject *dict,
                                     char *detail, size_t dcap)
{
    PyObject *meta = PyDict_GetItemString(dict, "AUTH");
    const char *s = NULL;
    uint64_t v = 0u;
    int rc;

    if (meta == NULL || !PyDict_Check(meta)) {
        (void)snprintf(detail, dcap,
                       "auth plugin must define AUTH metadata dict");
        return LV_E_TYPE_MISMATCH;
    }
    rc = plugin_meta_path_class(dict, "AUTH", "auth", detail, dcap);
    if (rc != LV_OK) {
        return rc;
    }
    rc = py_dict_get_utf8(meta, "provider_id", &s, NULL);
    if (rc != 1 || s[0] == '\0' || strlen(s) >= LVMPS_BRIDGE_PLUGIN_ID_MAX) {
        (void)snprintf(detail, dcap, "auth AUTH.provider_id is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    plugin_copy_str(p->auth_provider_id, sizeof(p->auth_provider_id), s);
    p->auth_provider_hash =
        lvmps_fnv1a64(p->auth_provider_id, strlen(p->auth_provider_id));
    if (py_dict_get_u64(meta, "version", &v) != 1 || v == 0u ||
        v > UINT32_MAX) {
        (void)snprintf(detail, dcap, "auth AUTH.version is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    p->auth_version = (uint32_t)v;
    return LV_OK;
}

static lv_err plugin_parse_disposal_meta(bridge_py_plugin *p, PyObject *dict,
                                         char *detail, size_t dcap)
{
    PyObject *meta = PyDict_GetItemString(dict, "DISPOSAL");
    uint64_t v = 0u;
    int rc;

    if (meta == NULL || !PyDict_Check(meta)) {
        (void)snprintf(detail, dcap,
                       "disposal plugin must define DISPOSAL metadata dict");
        return LV_E_TYPE_MISMATCH;
    }
    rc = plugin_meta_path_class(dict, "DISPOSAL", "disposal", detail, dcap);
    if (rc != LV_OK) {
        return rc;
    }
    if (py_dict_get_u64(meta, "categories", &v) != 1 || v > UINT32_MAX) {
        (void)snprintf(detail, dcap, "disposal DISPOSAL.categories is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    p->disposal_categories = (uint32_t)v;
    if (py_dict_get_u64(meta, "max_retries", &v) != 1 || v > 16u) {
        (void)snprintf(detail, dcap,
                       "disposal DISPOSAL.max_retries must be 0..16");
        return LV_E_TYPE_MISMATCH;
    }
    p->disposal_max_retries = (uint32_t)v;
    if (py_dict_get_u64(meta, "version", &v) != 1 || v == 0u ||
        v > UINT32_MAX) {
        (void)snprintf(detail, dcap, "disposal DISPOSAL.version is invalid");
        return LV_E_TYPE_MISMATCH;
    }
    p->disposal_version = (uint32_t)v;
    return LV_OK;
}

/* --------------------------------------------------------------- load/unload */

static lv_err plugin_init_env(bridge_py_plugin *p, PyObject *instance,
                              char *detail, size_t dcap)
{
    PyObject *env = PyDict_New();
    PyObject *cell = NULL;
    PyObject *init_fn = NULL;
    PyObject *args = NULL;
    bridge_py_call_result cr;
    lv_err err = LV_OK;

    if (env == NULL) {
        (void)snprintf(detail, dcap, "cannot allocate plugin init environment");
        PyErr_Clear();
        return LV_E_INTERNAL;
    }
    cell = PyDict_New();
    if (cell == NULL ||
        py_dict_set_u64(cell, "realm", p->cell.realm) != 0 ||
        py_dict_set_u64(cell, "instance", p->cell.instance) != 0 ||
        py_dict_set_u64(cell, "generation", p->cell.generation) != 0 ||
        py_dict_set_u64(env, "api_version", 1u) != 0 ||
        py_dict_set_str(env, "plugin_id", p->plugin_id) != 0 ||
        py_dict_set_u64(env, "plugin_version", p->plugin_version) != 0 ||
        py_dict_set_str(env, "role", plugin_role_name(p->role)) != 0 ||
        PyDict_SetItemString(env, "cell", cell) != 0) {
        Py_XDECREF(cell);
        Py_DECREF(env);
        PyErr_Clear();
        (void)snprintf(detail, dcap, "cannot build plugin init environment");
        return LV_E_INTERNAL;
    }
    Py_DECREF(cell);
    init_fn = PyObject_GetAttrString(instance, "init");
    if (init_fn == NULL || !PyCallable_Check(init_fn)) {
        Py_XDECREF(init_fn);
        Py_DECREF(env);
        PyErr_Clear();
        (void)snprintf(detail, dcap, "python plugin has no callable init()");
        return LV_E_TYPE_MISMATCH;
    }
    args = PyTuple_New(1);
    if (args == NULL) {
        Py_DECREF(init_fn);
        Py_DECREF(env);
        PyErr_Clear();
        (void)snprintf(detail, dcap, "cannot allocate init arguments");
        return LV_E_INTERNAL;
    }
    PyTuple_SET_ITEM(args, 0, env); /* steals env */
    bridge_py_call_with_budget(init_fn, args, 0u, 0u, p->timeout_ms, &cr);
    if (cr.value != NULL) {
        Py_DECREF(cr.value);
    } else if (cr.budget_kind != 0) {
        (void)snprintf(detail, dcap,
                       "python plugin init exceeded budget: %.150s",
                       cr.detail);
        err = LV_E_UNJUDGED;
    } else {
        (void)snprintf(detail, dcap, "python plugin init failed: %.150s",
                       cr.detail);
        err = LV_E_UNJUDGED;
    }
    Py_DECREF(init_fn);
    Py_DECREF(args);
    return err;
}

static void plugin_call_fini_best_effort(bridge_py_plugin *p, PyObject *instance)
{
    PyObject *fini_fn;
    bridge_py_call_result cr;

    fini_fn = PyObject_GetAttrString(instance, "fini");
    if (fini_fn == NULL || !PyCallable_Check(fini_fn)) {
        Py_XDECREF(fini_fn);
        PyErr_Clear();
        return;
    }
    bridge_py_call_with_budget(fini_fn, NULL, 0u, 0u, p->timeout_ms, &cr);
    if (cr.value != NULL) {
        Py_DECREF(cr.value);
    }
    Py_DECREF(fini_fn);
}

lv_err lvmps_bridge_python_plugin_load(lv_bridge_ops *bridge,
                                       const lv_bridge_python_plugin_spec *spec,
                                       lv_bridge_python_plugin **out,
                                       lv_diag *diag)
{
    bridge_session *s;
    bridge_py_plugin *p;
    PyGILState_STATE gs;
    PyObject *module = NULL;
    PyObject *instance = NULL;
    PyObject *cls = NULL;
    char detail[PLUGIN_DETAIL_LONG];
    char exc[160];
    const char *role_s = NULL;
    const char *id_s = NULL;
    uint64_t v = 0u;
    lv_err err = LV_OK;
    lv_err reason_err = LV_REASON_NONE;
    uint32_t flags = 0u;

    if (out == NULL) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "plugin output pointer is NULL");
    }
    *out = NULL;
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    s = bridge_session_from_ops(bridge);
    if (s == NULL || s->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "python plugin load requires a Python bridge");
    }
    if (spec == NULL || spec->struct_size != (uint32_t)sizeof(*spec) ||
        spec->flags != 0u || spec->reserved != 0u ||
        spec->reserved2 != 0u) {
        return bridge_fail_diag(s, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "plugin spec is invalid or has non-zero reserved fields");
    }
    if (spec->path == NULL || spec->path[0] == '\0' ||
        spec->plugin_id == NULL || spec->plugin_id[0] == '\0' ||
        strlen(spec->plugin_id) >= LVMPS_BRIDGE_PLUGIN_ID_MAX ||
        spec->plugin_version == 0u || !lvmps_cell_id_valid(spec->cell)) {
        return bridge_fail_diag(s, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "plugin spec fields are invalid");
    }
    if (spec->plugin_id_hash != 0u &&
        spec->plugin_id_hash !=
            lvmps_fnv1a64(spec->plugin_id, strlen(spec->plugin_id))) {
        return bridge_fail_diag(s, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, PLUGIN_COMPONENT,
                                "plugin_id_hash does not match plugin_id");
    }
    p = plugin_alloc(s);
    if (p == NULL) {
        return bridge_fail_diag(s, diag, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                PLUGIN_COMPONENT,
                                "plugin table is full or bridge is not active");
    }
    plugin_copy_str(p->plugin_id, sizeof(p->plugin_id), spec->plugin_id);
    p->plugin_id_hash = lvmps_fnv1a64(p->plugin_id, strlen(p->plugin_id));
    p->plugin_version = spec->plugin_version;
    p->timeout_ms = spec->timeout_ms;
    p->cell = spec->cell;

    gs = PyGILState_Ensure();
    err = plugin_load_module(spec->path, &module, detail, sizeof(detail));
    if (err != LV_OK) {
        reason_err = bridge_reason_for_err(err);
        goto fail;
    }
    {
        PyObject *dict = PyModule_GetDict(module);
        if (dict == NULL) {
            (void)snprintf(detail, sizeof(detail), "plugin module has no dict");
            err = LV_E_NOT_READY;
            reason_err = LV_REASON_NOT_READY;
            goto fail;
        }
        if (py_dict_get_utf8(dict, "PLUGIN_ID", &id_s, NULL) != 1 ||
            strcmp(id_s, p->plugin_id) != 0) {
            (void)snprintf(detail, sizeof(detail),
                           "plugin PLUGIN_ID does not match the bound plugin_id");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
        if (py_dict_get_u64(dict, "PLUGIN_VERSION", &v) != 1 ||
            v != (uint64_t)p->plugin_version) {
            (void)snprintf(detail, sizeof(detail),
                           "plugin PLUGIN_VERSION does not match the bound version");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_VERSION_MISMATCH;
            goto fail;
        }
        if (py_dict_get_utf8(dict, "PLUGIN_ROLE", &role_s, NULL) != 1 ||
            plugin_role_from_str(role_s, &p->role) != 0) {
            (void)snprintf(detail, sizeof(detail),
                           "plugin PLUGIN_ROLE is missing or unknown");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
        switch (p->role) {
        case (uint32_t)LV_BRIDGE_PY_ROLE_CHECKER:
            err = plugin_parse_checker_meta(p, dict, detail, sizeof(detail));
            break;
        case (uint32_t)LV_BRIDGE_PY_ROLE_AUTH:
            err = plugin_parse_auth_meta(p, dict, detail, sizeof(detail));
            break;
        case (uint32_t)LV_BRIDGE_PY_ROLE_DISPOSAL:
            err = plugin_parse_disposal_meta(p, dict, detail, sizeof(detail));
            break;
        case (uint32_t)LV_BRIDGE_PY_ROLE_BUSINESS:
        default:
            err = LV_OK;
            break;
        }
        if (err != LV_OK) {
            reason_err = bridge_reason_for_err(err);
            goto fail;
        }
    }
    {
        const char *class_name =
            spec->class_name != NULL && spec->class_name[0] != '\0'
                ? spec->class_name
                : "Plugin";
        cls = PyObject_GetAttrString(module, class_name);
        if (cls == NULL) {
            bridge_py_exc_detail(exc, sizeof(exc));
            (void)snprintf(detail, sizeof(detail),
                           "plugin class not found: %s", exc);
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
        if (!PyCallable_Check(cls)) {
            (void)snprintf(detail, sizeof(detail),
                           "plugin class attribute is not callable");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
        instance = PyObject_CallNoArgs(cls);
        if (instance == NULL) {
            bridge_py_exc_detail(exc, sizeof(exc));
            (void)snprintf(detail, sizeof(detail),
                           "plugin instantiation failed: %s", exc);
            err = LV_E_UNJUDGED;
            reason_err = LV_REASON_UNDECIDABLE;
            flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
            goto fail;
        }
    }
    if (!plugin_callable(instance, "init") ||
        !plugin_callable(instance, "fini")) {
        (void)snprintf(detail, sizeof(detail),
                       "python plugin must define callable init() and fini()");
        err = LV_E_TYPE_MISMATCH;
        reason_err = LV_REASON_TYPE_MISMATCH;
        goto fail;
    }
    if (p->role == (uint32_t)LV_BRIDGE_PY_ROLE_BUSINESS) {
        if (!plugin_callable(instance, "call")) {
            (void)snprintf(detail, sizeof(detail),
                           "business python plugin must define callable call()");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
    } else if (p->role == (uint32_t)LV_BRIDGE_PY_ROLE_CHECKER) {
        if (!plugin_callable(instance, "check")) {
            (void)snprintf(detail, sizeof(detail),
                           "checker python plugin must define callable check()");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
    } else if (p->role == (uint32_t)LV_BRIDGE_PY_ROLE_AUTH) {
        if (!plugin_callable(instance, "decide")) {
            (void)snprintf(detail, sizeof(detail),
                           "auth python plugin must define callable decide()");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
    } else if (p->role == (uint32_t)LV_BRIDGE_PY_ROLE_DISPOSAL) {
        if (!plugin_callable(instance, "dispose")) {
            (void)snprintf(detail, sizeof(detail),
                           "disposal python plugin must define callable dispose()");
            err = LV_E_TYPE_MISMATCH;
            reason_err = LV_REASON_TYPE_MISMATCH;
            goto fail;
        }
    }
    err = plugin_init_env(p, instance, detail, sizeof(detail));
    if (err != LV_OK) {
        reason_err = LV_REASON_UNDECIDABLE;
        flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        /* init failure: fini is still invoked for partial-init cleanup. */
        plugin_call_fini_best_effort(p, instance);
        goto fail;
    }
    p->instance = instance;
    p->module = module;
    instance = NULL;
    module = NULL;
    Py_XDECREF(cls);
    cls = NULL;
    PyErr_Clear();
    if (pthread_mutex_lock(&p->lock) == 0) {
        p->state = (uint32_t)LV_PLUGIN_ACTIVE;
        (void)pthread_mutex_unlock(&p->lock);
    }
    PyGILState_Release(gs);
    *out = p;
    if (diag != NULL) {
        (void)bridge_diag_fill(s, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, NULL);
    }
    return LV_OK;

fail:
    if (diag != NULL) {
        (void)bridge_diag_fill(s, diag, err,
                               bridge_reason_valid(reason_err)
                                   ? reason_err
                                   : bridge_reason_for_err(err),
                               flags, (uint32_t)LV_BUDGET_NONE,
                               PLUGIN_COMPONENT, PLUGIN_COMP_VERSION, detail);
    }
    Py_XDECREF(instance);
    Py_XDECREF(cls);
    Py_XDECREF(module);
    PyErr_Clear();
    PyGILState_Release(gs);
    bridge_session_note_failure(s);
    plugin_drop(s, p);
    return err;
}

lv_err lvmps_bridge_python_plugin_info(
    const lv_bridge_python_plugin *plugin,
    lv_bridge_python_plugin_info *out, lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (out == NULL || p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "plugin info arguments are invalid");
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    if (pthread_mutex_lock(&p->lock) != 0) {
        return bridge_fail_diag(p->session, diag, LV_E_INTERNAL,
                                LV_REASON_INTERNAL, PLUGIN_COMPONENT,
                                "plugin lock failed");
    }
    out->state = p->state;
    out->role = p->role;
    out->inflight = p->inflight;
    out->plugin_id_hash = p->plugin_id_hash;
    out->plugin_version = p->plugin_version;
    out->draining = p->draining;
    (void)pthread_mutex_unlock(&p->lock);
    return LV_OK;
}

lv_err lvmps_bridge_python_plugin_unload(lv_bridge_python_plugin *plugin,
                                         lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;
    PyGILState_STATE gs;
    PyObject *fini_fn;
    bridge_py_call_result cr;
    char detail[PLUGIN_DETAIL_LONG];
    lv_err err = LV_OK;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin handle is invalid");
    }
    if (pthread_mutex_lock(&p->lock) != 0) {
        return bridge_fail_diag(p->session, diag, LV_E_INTERNAL,
                                LV_REASON_INTERNAL, PLUGIN_COMPONENT,
                                "plugin lock failed");
    }
    if (p->state == (uint32_t)LV_PLUGIN_UNLOADED) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_STALE_HANDLE,
                                LV_REASON_HANDLE_STALE, PLUGIN_COMPONENT,
                                "python plugin is already unloaded");
    }
    if (p->state == (uint32_t)LV_PLUGIN_UNLOADING ||
        p->state == (uint32_t)LV_PLUGIN_LOADING) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_DRAINING,
                                LV_REASON_NOT_READY, PLUGIN_COMPONENT,
                                "python plugin is transitioning");
    }
    if (p->inflight != 0u) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_DRAINING,
                                LV_REASON_NOT_READY, PLUGIN_COMPONENT,
                                "python plugin has in-flight calls");
    }
    if (p->state == (uint32_t)LV_PLUGIN_ACTIVE ||
        p->state == (uint32_t)LV_PLUGIN_UNLOAD_FAILED) {
        p->state = (uint32_t)LV_PLUGIN_UNLOADING;
        p->unload_attempts += 1u;
    } else {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(p->session, diag, LV_E_NOT_READY,
                                LV_REASON_NOT_READY, PLUGIN_COMPONENT,
                                "python plugin is not unloadable");
    }
    (void)pthread_mutex_unlock(&p->lock);

    gs = PyGILState_Ensure();
    fini_fn = PyObject_GetAttrString(p->instance, "fini");
    if (fini_fn == NULL || !PyCallable_Check(fini_fn)) {
        Py_XDECREF(fini_fn);
        PyErr_Clear();
        bridge_py_exc_detail(detail, sizeof(detail));
        (void)snprintf(detail, sizeof(detail),
                       "python plugin has no callable fini()");
        err = LV_E_TYPE_MISMATCH;
    } else {
        bridge_py_call_with_budget(fini_fn, NULL, 0u, 0u, p->timeout_ms, &cr);
        Py_DECREF(fini_fn);
        if (cr.value != NULL) {
            Py_DECREF(cr.value);
        } else if (cr.budget_kind != 0) {
            (void)snprintf(detail, sizeof(detail),
                           "python plugin fini exceeded budget: %s",
                           cr.detail);
            err = LV_E_UNJUDGED;
        } else {
            (void)snprintf(detail, sizeof(detail),
                           "python plugin fini failed: %s", cr.detail);
            err = LV_E_UNJUDGED;
        }
    }
    if (err == LV_OK) {
        Py_CLEAR(p->instance);
        Py_CLEAR(p->module);
        PyErr_Clear();
    }
    PyGILState_Release(gs);

    if (err == LV_OK) {
        if (pthread_mutex_lock(&p->lock) == 0) {
            p->state = (uint32_t)LV_PLUGIN_UNLOADED;
            p->draining = 0u;
            (void)pthread_mutex_unlock(&p->lock);
        }
        if (pthread_mutex_lock(&p->session->lock) == 0) {
            if (p->session->active_plugins > 0u) {
                p->session->active_plugins -= 1u;
            }
            (void)pthread_mutex_unlock(&p->session->lock);
        }
        if (diag != NULL) {
            (void)bridge_diag_fill(p->session, diag, LV_OK, LV_REASON_NONE, 0u,
                                   (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                                   PLUGIN_COMP_VERSION, NULL);
        }
        return LV_OK;
    }
    if (pthread_mutex_lock(&p->lock) == 0) {
        p->state = (uint32_t)LV_PLUGIN_UNLOAD_FAILED;
        (void)pthread_mutex_unlock(&p->lock);
    }
    if (diag != NULL) {
        (void)bridge_diag_fill(p->session, diag, err, LV_REASON_UNDECIDABLE, 0u,
                               (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, detail);
    }
    return err;
}

/* ---------------------------------------------------------- business call */

static void plugin_user_result_clear(lv_user_call_result *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->struct_size = (uint32_t)sizeof(*out);
    lvmps_diag_clear(&out->diag);
}

static lv_err plugin_user_result_fill(bridge_session *s,
                                       lv_user_call_result *out, uint32_t outcome,
                                       lv_err err, lv_reason reason,
                                       uint32_t flags, uint32_t budget_kind,
                                       const char *detail)
{
    err = bridge_err_normalize(err);
    if (err == LV_OK) {
        err = LV_E_INTERNAL;
    }
    plugin_user_result_clear(out);
    out->outcome = outcome;
    out->status = err;
    out->reason = bridge_reason_valid(reason) ? reason
                                              : bridge_reason_for_err(err);
    out->flags = flags;
    (void)bridge_diag_fill(s, &out->diag, err, out->reason, flags, budget_kind,
                           PLUGIN_COMPONENT, PLUGIN_COMP_VERSION, detail);
    return err;
}

static lv_err plugin_user_result_fail(bridge_session *s,
                                      lv_user_call_result *out, uint32_t outcome,
                                      lv_err err, lv_reason reason,
                                      uint32_t flags, uint32_t budget_kind,
                                      const char *detail)
{
    err = plugin_user_result_fill(s, out, outcome, err, reason, flags,
                                  budget_kind, detail);
    if (s != NULL) {
        bridge_session_note_failure(s);
    }
    return err;
}

/* Parse the outcome from a call() result dict. 1 found, 0 missing, -1 bad. */
static int py_outcome_parse(PyObject *dict, const char *key, uint32_t *out)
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
        if (y >= (long long)LV_USER_OUTCOME_NOT_PERFORMED &&
            y <= (long long)LV_USER_OUTCOME_UNKNOWN) {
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
        if (strcmp(s, "not_performed") == 0) {
            *out = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
            return 1;
        }
        if (strcmp(s, "performed") == 0) {
            *out = (uint32_t)LV_USER_OUTCOME_PERFORMED;
            return 1;
        }
        if (strcmp(s, "partial") == 0) {
            *out = (uint32_t)LV_USER_OUTCOME_PARTIAL;
            return 1;
        }
        if (strcmp(s, "unknown") == 0) {
            *out = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
            return 1;
        }
        return -1;
    }
    (void)x;
    return -1;
}

lv_err lvmps_bridge_python_plugin_call(lv_bridge_python_plugin *plugin,
                                       const lv_user_call *call,
                                       lv_user_call_result *out,
                                       lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;
    bridge_session *s;
    lv_handle hs[LVMPS_BRIDGE_VALUE_MAX_HANDLES];
    bridge_held held[LVMPS_BRIDGE_MAX_HELD];
    uint32_t hn = 0u;
    PyGILState_STATE gs;
    PyObject *request = NULL;
    PyObject *call_fn = NULL;
    PyObject *args = NULL;
    PyObject *target = NULL;
    PyObject *args_obj = NULL;
    bridge_py_call_result cr;
    bridge_py_encoded enc;
    bool enc_valid = false;
    bool have_output = false;
    char detail[PLUGIN_DETAIL_LONG];
    lv_err err = LV_OK;
    lv_err final_status = LV_OK;
    lv_reason final_reason = LV_REASON_NONE;
    uint32_t final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
    uint32_t final_flags = 0u;
    uint32_t budget_kind = (uint32_t)LV_BUDGET_NONE;
    uint64_t evidence_digest = 0u;
    bool have_evidence = false;
    bool writeback_short = false;
    size_t required_len = 0u;
    lv_bytes_out *outbuf = NULL;

    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    plugin_user_result_clear(out);
    if (diag != NULL) {
        lvmps_diag_clear(diag);
    }
    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC || p->session == NULL) {
        return plugin_user_result_fail(NULL, out, (uint32_t)LV_USER_OUTCOME_UNKNOWN,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       "python plugin handle is invalid");
    }
    s = p->session;
    memset(&enc, 0, sizeof(enc));
    memset(&cr, 0, sizeof(cr));
    detail[0] = '\0';

    if (call == NULL || call->struct_size != (uint32_t)sizeof(*call) ||
        call->flags != 0u || call->reserved != 0u) {
        return plugin_user_result_fail(s, out, (uint32_t)LV_USER_OUTCOME_UNKNOWN,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       "user call struct is invalid");
    }
    if (out->struct_size != 0u && out->struct_size != (uint32_t)sizeof(*out)) {
        return LV_E_INTERNAL;
    }
    outbuf = (lv_bytes_out *)&call->out;
    if (call->out.buf == NULL && call->out.cap > 0u) {
        return plugin_user_result_fail(s, out, (uint32_t)LV_USER_OUTCOME_UNKNOWN,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       "out buffer is NULL with non-zero capacity");
    }
    if (!lvmps_op_id_valid(call->op) || !lvmps_cell_id_valid(call->subject) ||
        !bridge_mode_valid(call->mode)) {
        return plugin_user_result_fail(s, out, (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                       LV_E_INTERNAL, LV_REASON_INTERNAL, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       "user call op/subject/mode is invalid");
    }
    if (call->args.len == 0u) {
        if (call->args_codec != 0u) {
            return plugin_user_result_fail(s, out,
                                           (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                           LV_E_TYPE_MISMATCH,
                                           LV_REASON_ABI_INCOMPATIBLE, 0u,
                                           (uint32_t)LV_BUDGET_NONE,
                                           "empty args must carry args_codec 0");
        }
    } else if (call->args.ptr == NULL ||
               call->args_codec != (uint32_t)LVMPS_CODEC_VERSION) {
        return plugin_user_result_fail(s, out,
                                       (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                       LV_E_TYPE_MISMATCH,
                                       LV_REASON_ABI_INCOMPATIBLE, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       "args pointer/codec is invalid");
    }
    if (!bridge_handle_is_zero(&call->target)) {
        if (!bridge_handle_valid(&call->target)) {
            return plugin_user_result_fail(s, out,
                                           (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                           LV_E_STALE_HANDLE,
                                           LV_REASON_HANDLE_STALE, 0u,
                                           (uint32_t)LV_BUDGET_NONE,
                                           "target handle is structurally invalid");
        }
        if (call->target.mode != call->mode) {
            return plugin_user_result_fail(s, out,
                                           (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                           LV_E_OUT_OF_SCOPE,
                                           LV_REASON_MODE_VIOLATION, 0u,
                                           (uint32_t)LV_BUDGET_NONE,
                                           "target mode does not match call mode");
        }
    }
    /* Validate args and reserve handle holds before any Python code runs. */
    if (call->args.len > 0u) {
        lv_diag vdiag;
        uint32_t count = 0u;
        memset(&vdiag, 0, sizeof(vdiag));
        err = bridge_value_validate(call->args, &count, &vdiag);
        if (err != LV_OK) {
            return plugin_user_result_fail(s, out,
                                           (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                           err, vdiag.reason, 0u,
                                           (uint32_t)LV_BUDGET_NONE,
                                           vdiag.detail != NULL ? vdiag.detail
                                                                : "invalid args value");
        }
        if (count > LVMPS_BRIDGE_VALUE_MAX_HANDLES) {
            return plugin_user_result_fail(s, out,
                                           (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                           LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                           0u, (uint32_t)LV_BUDGET_NONE,
                                           "too many handles in args");
        }
        err = bridge_value_collect_handles(call->args, hs,
                                           LVMPS_BRIDGE_VALUE_MAX_HANDLES,
                                           &hn, &vdiag);
        if (err != LV_OK) {
            return plugin_user_result_fail(s, out,
                                           (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                           err, vdiag.reason, 0u,
                                           (uint32_t)LV_BUDGET_NONE,
                                           vdiag.detail != NULL ? vdiag.detail
                                                                : "cannot collect args handles");
        }
    }
    err = bridge_py_plugin_pin(p, diag);
    if (err != LV_OK) {
        /* pin failure already counted by bridge_fail_diag; fill only. */
        return plugin_user_result_fill(s, out,
                                       (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                       err, bridge_reason_for_err(err), 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       "python plugin is not callable");
    }
    err = bridge_account_hold_many(s, hs, hn, held);
    if (err != LV_OK) {
        bridge_py_plugin_unpin(p);
        return plugin_user_result_fail(s, out,
                                       (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED,
                                       LV_E_POOL_FULL, LV_REASON_CAPACITY, 0u,
                                       (uint32_t)LV_BUDGET_NONE,
                                       "handle account is full or saturated");
    }

    gs = PyGILState_Ensure();
    request = PyDict_New();
    if (request == NULL) {
        (void)snprintf(detail, sizeof(detail), "cannot allocate call request");
        err = LV_E_INTERNAL;
        final_status = LV_E_INTERNAL;
        final_reason = LV_REASON_INTERNAL;
        goto finish_gil;
    }
    {
        PyObject *op = py_op_tuple(call->op);
        PyObject *caller = py_cell_tuple(call->subject);
        if (op == NULL || caller == NULL ||
            PyDict_SetItemString(request, "op", op) != 0 ||
            PyDict_SetItemString(request, "caller", caller) != 0 ||
            py_dict_set_u64(request, "mode", call->mode) != 0 ||
            py_dict_set_u64(request, "effect_kind", call->effect_kind) != 0 ||
            py_dict_set_u64(request, "args_codec", call->args_codec) != 0 ||
            py_dict_set_u64(request, "timeout_ms", call->timeout_ms) != 0 ||
            py_dict_set_u64(request, "flags", call->flags) != 0) {
            Py_XDECREF(op);
            Py_XDECREF(caller);
            (void)snprintf(detail, sizeof(detail), "cannot build call request");
            err = LV_E_INTERNAL;
            final_status = LV_E_INTERNAL;
            final_reason = LV_REASON_INTERNAL;
            goto finish_gil;
        }
        Py_DECREF(op);
        Py_DECREF(caller);
        target = py_target_obj(&call->target);
        if (target == NULL ||
            PyDict_SetItemString(request, "target", target) != 0) {
            Py_XDECREF(target);
            target = NULL;
            (void)snprintf(detail, sizeof(detail), "cannot build target value");
            err = LV_E_INTERNAL;
            final_status = LV_E_INTERNAL;
            final_reason = LV_REASON_INTERNAL;
            goto finish_gil;
        }
        Py_DECREF(target);
        target = NULL;
        if (call->args.len == 0u) {
            args_obj = Py_NewRef(Py_None);
        } else {
            args_obj = bridge_py_value_to_obj(call->args);
        }
        if (args_obj == NULL ||
            PyDict_SetItemString(request, "args", args_obj) != 0) {
            Py_XDECREF(args_obj);
            args_obj = NULL;
            (void)snprintf(detail, sizeof(detail),
                           "cannot convert call args for Python");
            err = LV_E_TYPE_MISMATCH;
            final_status = LV_E_TYPE_MISMATCH;
            final_reason = LV_REASON_TYPE_MISMATCH;
            goto finish_gil;
        }
        Py_DECREF(args_obj);
        args_obj = NULL;
    }
    call_fn = PyObject_GetAttrString(p->instance, "call");
    if (call_fn == NULL || !PyCallable_Check(call_fn)) {
        Py_XDECREF(call_fn);
        call_fn = NULL;
        PyErr_Clear();
        (void)snprintf(detail, sizeof(detail),
                       "python plugin has no callable call()");
        err = LV_E_TYPE_MISMATCH;
        final_status = LV_E_TYPE_MISMATCH;
        final_reason = LV_REASON_TYPE_MISMATCH;
        goto finish_gil;
    }
    args = PyTuple_New(1);
    if (args == NULL) {
        (void)snprintf(detail, sizeof(detail), "cannot allocate call arguments");
        err = LV_E_INTERNAL;
        final_status = LV_E_INTERNAL;
        final_reason = LV_REASON_INTERNAL;
        goto finish_gil;
    }
    PyTuple_SET_ITEM(args, 0, request); /* steals request */
    request = NULL;
    bridge_py_call_with_budget(call_fn, args, 0u, 0u,
                               bridge_py_timeout_effective(call->timeout_ms,
                                                           p->timeout_ms),
                               &cr);
    if (cr.budget_kind != 0) {
        if (cr.budget_kind == 3) {
            bridge_py_plugin_note_timeout(p);
            budget_kind = (uint32_t)LV_BUDGET_TIME_NS;
            (void)snprintf(detail, sizeof(detail),
                           "python plugin call exceeded time budget");
        } else {
            bridge_py_plugin_note_budget(p);
            budget_kind = cr.budget_kind == 1 ? (uint32_t)LV_BUDGET_STEPS
                                              : (uint32_t)LV_BUDGET_DEPTH;
            (void)snprintf(detail, sizeof(detail),
                           "python plugin call exceeded step/depth budget");
        }
        final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        final_status = LV_E_UNJUDGED;
        final_reason = LV_REASON_BUDGET_EXHAUSTED;
        final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        err = final_status;
        goto finish_gil;
    }
    if (cr.value == NULL) {
        bridge_py_plugin_note_exception(p);
        (void)snprintf(detail, sizeof(detail), "python plugin call raised: %.150s",
                       cr.detail);
        final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        final_status = LV_E_UNJUDGED;
        final_reason = LV_REASON_UNDECIDABLE;
        final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        err = final_status;
        goto finish_gil;
    }
    if (!PyDict_Check(cr.value)) {
        (void)snprintf(detail, sizeof(detail),
                       "python plugin call() must return a dict with explicit outcome");
        final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
        final_status = LV_E_UNJUDGED;
        final_reason = LV_REASON_UNDECIDABLE;
        final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        err = final_status;
        goto finish_gil;
    }
    {
        int rc;
        int64_t iv = 0;
        const uint8_t *evp = NULL;
        size_t evn = 0u;

        rc = py_outcome_parse(cr.value, "outcome", &final_outcome);
        if (rc != 1) {
            (void)snprintf(detail, sizeof(detail),
                           "python plugin returned missing or invalid outcome");
            final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
            final_status = LV_E_UNJUDGED;
            final_reason = LV_REASON_UNDECIDABLE;
            final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
            err = final_status;
            goto finish_gil;
        }
        rc = py_dict_get_i64(cr.value, "status", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > 255 || !bridge_err_closed((lv_err)iv)) {
                (void)snprintf(detail, sizeof(detail),
                               "python plugin returned an invalid status code");
                final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
                final_status = LV_E_INTERNAL;
                final_reason = LV_REASON_INTERNAL;
                final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
                err = final_status;
                goto finish_gil;
            }
            final_status = (lv_err)iv;
        } else if (rc < 0) {
            (void)snprintf(detail, sizeof(detail),
                           "python plugin returned a non-integer status");
            final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
            final_status = LV_E_TYPE_MISMATCH;
            final_reason = LV_REASON_TYPE_MISMATCH;
            final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
            err = final_status;
            goto finish_gil;
        } else {
            final_status = LV_OK;
        }
        rc = py_dict_get_i64(cr.value, "reason", &iv);
        if (rc == 1) {
            if (iv < 0 || iv > (int64_t)LV_REASON_SLOW_PATH_DISALLOWED) {
                (void)snprintf(detail, sizeof(detail),
                               "python plugin returned an invalid reason code");
                final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
                final_status = LV_E_INTERNAL;
                final_reason = LV_REASON_INTERNAL;
                final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
                err = final_status;
                goto finish_gil;
            }
            final_reason = (lv_reason)iv;
        } else if (rc < 0) {
            (void)snprintf(detail, sizeof(detail),
                           "python plugin returned a non-integer reason");
            final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
            final_status = LV_E_TYPE_MISMATCH;
            final_reason = LV_REASON_TYPE_MISMATCH;
            final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
            err = final_status;
            goto finish_gil;
        } else if (final_status != LV_OK) {
            final_reason = bridge_reason_for_err(final_status);
        }
        rc = py_dict_get_bytes(cr.value, "evidence", &evp, &evn);
        if (rc == 1) {
            have_evidence = true;
            evidence_digest = evn > 0u ? lvmps_fnv1a64(evp, evn) : 0u;
        } else if (rc < 0) {
            (void)snprintf(detail, sizeof(detail),
                           "python plugin returned non-bytes evidence");
            final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
            final_status = LV_E_TYPE_MISMATCH;
            final_reason = LV_REASON_TYPE_MISMATCH;
            final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
            err = final_status;
            goto finish_gil;
        }
        if (PyDict_GetItemString(cr.value, "output") != NULL) {
            PyObject *ov = PyDict_GetItemString(cr.value, "output");
            have_output = true;
            bridge_py_encode_obj(ov, &enc);
            enc_valid = true;
            if (enc.err != LV_OK) {
                (void)snprintf(detail, sizeof(detail), "%s",
                               enc.detail[0] != '\0'
                                   ? enc.detail
                                   : "cannot encode python plugin output");
                if (enc.err == LV_E_STALE_HANDLE) {
                    bridge_py_plugin_note_handle_stale(p);
                }
                final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
                final_status = enc.err;
                final_reason = bridge_reason_valid(enc.reason)
                                   ? enc.reason
                                   : bridge_reason_for_err(enc.err);
                final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
                err = final_status;
                goto finish_gil;
            }
        }
    }
    err = final_status;

finish_gil:
    Py_XDECREF(cr.value);
    cr.value = NULL;
    Py_XDECREF(args);
    Py_XDECREF(call_fn);
    Py_XDECREF(request);
    Py_XDECREF(target);
    Py_XDECREF(args_obj);
    PyErr_Clear();
    PyGILState_Release(gs);

    /* Validate output handles (against the holds of this call) and write back
     * only after the full output has been encoded. */
    if (enc_valid && enc.err == LV_OK) {
        if (enc.handle_n > 0u) {
            uint8_t used[LVMPS_BRIDGE_MAX_HELD];
            lv_diag hdiag;
            lv_err herr;
            memset(&hdiag, 0, sizeof(hdiag));
            herr = bridge_held_validate_output(held, hn, enc.handles,
                                               enc.handle_n, used, &hdiag);
            if (herr != LV_OK) {
                bridge_py_plugin_note_handle_stale(p);
                (void)snprintf(detail, sizeof(detail),
                               "output handle was not held by this call");
                final_outcome = (uint32_t)LV_USER_OUTCOME_UNKNOWN;
                final_status = LV_E_STALE_HANDLE;
                final_reason = LV_REASON_HANDLE_STALE;
                final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
                err = final_status;
                writeback_short = false;
                enc.len = 0u;
                have_output = false;
            }
        }
    }
    if (enc_valid && enc.err == LV_OK && have_output) {
        if (outbuf->cap < enc.len) {
            writeback_short = true;
            required_len = enc.len;
            final_outcome = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
            final_status = LV_E_ARENA_FULL;
            final_reason = LV_REASON_CAPACITY;
            final_flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
            (void)snprintf(detail, sizeof(detail),
                           "writeback buffer is too small; no bytes written");
            err = final_status;
        } else if (enc.len > 0u) {
            memcpy(outbuf->buf, enc.buf, enc.len);
            outbuf->len = enc.len;
        }
    }
    if (enc_valid) {
        bridge_py_encoded_clear(&enc);
    }
    (void)bridge_held_release_all(s, held, hn, NULL);
    bridge_py_plugin_unpin(p);

    if (writeback_short) {
        bridge_session_note_writeback_short(s);
        bridge_session_note_failure(s);
        plugin_user_result_clear(out);
        out->outcome = (uint32_t)LV_USER_OUTCOME_NOT_PERFORMED;
        out->status = final_status;
        out->reason = final_reason;
        out->flags = final_flags;
        outbuf->len = required_len;
        (void)bridge_diag_fill(s, &out->diag, final_status, final_reason,
                               final_flags, budget_kind, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, detail);
        if (diag != NULL) {
            *diag = out->diag;
        }
        return final_status;
    }
    plugin_user_result_clear(out);
    out->outcome = final_outcome;
    out->status = final_status;
    out->reason = final_reason;
    out->flags = final_flags;
    if (have_evidence) {
        out->evidence.kind = (uint32_t)LV_EVIDENCE_VERDICT;
        out->evidence.version = 1u;
        out->evidence.data = NULL;
        out->evidence.len = 0u;
        out->evidence.digest = evidence_digest;
        out->evidence.flags = 0u;
        out->evidence.reserved = 0u;
    }
    (void)bridge_diag_fill(s, &out->diag, final_status, final_reason,
                           final_flags, budget_kind, PLUGIN_COMPONENT,
                           PLUGIN_COMP_VERSION, detail[0] != '\0' ? detail : NULL);
    if (diag != NULL) {
        *diag = out->diag;
    }
    if (final_status != LV_OK) {
        bridge_session_note_failure(s);
    }
    return final_status;
}

/* ------------------------------------------- state export/import + handover */

lv_err lvmps_bridge_python_plugin_export_state(
    lv_bridge_python_plugin *plugin, lv_bytes_out *out, lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;
    bridge_session *s;
    PyGILState_STATE gs;
    PyObject *fn = NULL;
    bridge_py_call_result cr;
    bridge_py_encoded enc;
    char detail[PLUGIN_DETAIL_LONG];
    lv_err err;

    if (out == NULL || (out->buf == NULL && out->cap > 0u)) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "state export output buffer is invalid");
    }
    out->len = 0u;
    err = bridge_py_plugin_pin_ex(p, diag, true);
    if (err != LV_OK) {
        return err;
    }
    s = p->session;
    memset(&enc, 0, sizeof(enc));
    memset(&cr, 0, sizeof(cr));
    gs = PyGILState_Ensure();
    fn = PyObject_GetAttrString(p->instance, "export_state");
    if (fn == NULL || !PyCallable_Check(fn)) {
        Py_XDECREF(fn);
        PyErr_Clear();
        (void)snprintf(detail, sizeof(detail),
                       "python plugin has no callable export_state()");
        err = LV_E_TYPE_MISMATCH;
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return bridge_fail_diag(s, diag, err, LV_REASON_TYPE_MISMATCH,
                                PLUGIN_COMPONENT, detail);
    }
    bridge_py_call_with_budget(fn, NULL, 0u, 0u, p->timeout_ms, &cr);
    Py_DECREF(fn);
    if (cr.value == NULL) {
        (void)snprintf(detail, sizeof(detail), "python plugin export_state failed: %s",
                       cr.detail);
        err = LV_E_UNJUDGED;
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return bridge_fail_diag(s, diag, err,
                                cr.budget_kind != 0 ? LV_REASON_BUDGET_EXHAUSTED
                                                    : LV_REASON_UNDECIDABLE,
                                PLUGIN_COMPONENT, detail);
    }
    bridge_py_encode_obj(cr.value, &enc);
    Py_DECREF(cr.value);
    PyErr_Clear();
    PyGILState_Release(gs);
    bridge_py_plugin_unpin(p);
    if (enc.err != LV_OK) {
        err = enc.err;
        (void)snprintf(detail, sizeof(detail), "%s",
                       enc.detail[0] != '\0' ? enc.detail
                                              : "cannot encode plugin state");
        return bridge_fail_diag(s, diag, err,
                                bridge_reason_valid(enc.reason)
                                    ? enc.reason
                                    : bridge_reason_for_err(err),
                                PLUGIN_COMPONENT, detail);
    }
    if (enc.handle_n > 0u) {
        bridge_py_encoded_clear(&enc);
        return bridge_fail_diag(s, diag, LV_E_TYPE_MISMATCH,
                                LV_REASON_TYPE_MISMATCH, PLUGIN_COMPONENT,
                                "plugin state must not contain live handles");
    }
    if (out->cap < enc.len) {
        out->len = enc.len;
        bridge_py_encoded_clear(&enc);
        return bridge_fail_diag(s, diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                                PLUGIN_COMPONENT,
                                "state export buffer is too small; no bytes written");
    }
    if (enc.len > 0u) {
        memcpy(out->buf, enc.buf, enc.len);
    }
    out->len = enc.len;
    bridge_py_encoded_clear(&enc);
    if (diag != NULL) {
        (void)bridge_diag_fill(s, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, NULL);
    }
    return LV_OK;
}

lv_err lvmps_bridge_python_plugin_import_state(
    lv_bridge_python_plugin *plugin, lv_bytes_in state, lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;
    bridge_session *s;
    PyGILState_STATE gs;
    PyObject *fn = NULL;
    PyObject *state_obj = NULL;
    PyObject *args = NULL;
    bridge_py_call_result cr;
    char detail[PLUGIN_DETAIL_LONG];
    lv_err err;
    uint32_t hcount = 0u;

    err = bridge_value_validate(state, &hcount, NULL);
    if (err != LV_OK) {
        return bridge_fail_diag(p != NULL ? p->session : NULL, diag, err,
                                bridge_reason_for_err(err), PLUGIN_COMPONENT,
                                "plugin state value is malformed");
    }
    if (hcount > 0u) {
        return bridge_fail_diag(p != NULL ? p->session : NULL, diag,
                                LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                                PLUGIN_COMPONENT,
                                "plugin state must not contain live handles");
    }
    err = bridge_py_plugin_pin_ex(p, diag, true);
    if (err != LV_OK) {
        return err;
    }
    s = p->session;
    memset(&cr, 0, sizeof(cr));
    gs = PyGILState_Ensure();
    fn = PyObject_GetAttrString(p->instance, "import_state");
    if (fn == NULL || !PyCallable_Check(fn)) {
        Py_XDECREF(fn);
        PyErr_Clear();
        (void)snprintf(detail, sizeof(detail),
                       "python plugin has no callable import_state()");
        err = LV_E_TYPE_MISMATCH;
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return bridge_fail_diag(s, diag, err, LV_REASON_TYPE_MISMATCH,
                                PLUGIN_COMPONENT, detail);
    }
    state_obj = bridge_py_value_to_obj(state);
    if (state_obj == NULL) {
        (void)snprintf(detail, sizeof(detail),
                       "cannot convert state value for Python");
        err = LV_E_TYPE_MISMATCH;
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return bridge_fail_diag(s, diag, err, LV_REASON_TYPE_MISMATCH,
                                PLUGIN_COMPONENT, detail);
    }
    args = PyTuple_New(1);
    if (args == NULL) {
        Py_DECREF(state_obj);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return bridge_fail_diag(s, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT,
                                "cannot allocate import_state arguments");
    }
    PyTuple_SET_ITEM(args, 0, state_obj); /* steals */
    state_obj = NULL;
    bridge_py_call_with_budget(fn, args, 0u, 0u, p->timeout_ms, &cr);
    Py_DECREF(fn);
    Py_DECREF(args);
    if (cr.value == NULL) {
        (void)snprintf(detail, sizeof(detail), "python plugin import_state failed: %s",
                       cr.detail);
        err = LV_E_UNJUDGED;
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return bridge_fail_diag(s, diag, err,
                                cr.budget_kind != 0 ? LV_REASON_BUDGET_EXHAUSTED
                                                    : LV_REASON_UNDECIDABLE,
                                PLUGIN_COMPONENT, detail);
    }
    if (cr.value == Py_False) {
        Py_DECREF(cr.value);
        PyErr_Clear();
        PyGILState_Release(gs);
        bridge_py_plugin_unpin(p);
        return bridge_fail_diag(s, diag, LV_E_UNJUDGED,
                                LV_REASON_UNDECIDABLE, PLUGIN_COMPONENT,
                                "python plugin import_state rejected state");
    }
    Py_DECREF(cr.value);
    PyErr_Clear();
    PyGILState_Release(gs);
    bridge_py_plugin_unpin(p);
    if (diag != NULL) {
        (void)bridge_diag_fill(s, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, NULL);
    }
    return LV_OK;
}

/* Optional handover lifecycle methods. prepare/drain/commit/abort/retire are
 * optional Python methods; missing means "no extra work". drain additionally
 * stops new calls (draining flag) and requires inflight==0. */
static lv_err plugin_optional_lifecycle(bridge_py_plugin *p, const char *method,
                                        bool stop_calls, bool clear_calls,
                                        lv_diag *diag)
{
    bridge_session *s = p->session;
    PyGILState_STATE gs;
    PyObject *fn;
    bridge_py_call_result cr;
    char detail[PLUGIN_DETAIL_LONG];
    lv_err err = LV_OK;

    if (pthread_mutex_lock(&p->lock) != 0) {
        return bridge_fail_diag(s, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin lock failed");
    }
    if (p->state != (uint32_t)LV_PLUGIN_ACTIVE &&
        p->state != (uint32_t)LV_PLUGIN_UNLOAD_FAILED) {
        (void)pthread_mutex_unlock(&p->lock);
        return bridge_fail_diag(s, diag, LV_E_STALE_HANDLE,
                                LV_REASON_HANDLE_STALE, PLUGIN_COMPONENT,
                                "python plugin is not active for handover");
    }
    if (stop_calls) {
        if (p->inflight != 0u) {
            p->draining = 1u;
            (void)pthread_mutex_unlock(&p->lock);
            return bridge_fail_diag(s, diag, LV_E_DRAINING,
                                    LV_REASON_NOT_READY, PLUGIN_COMPONENT,
                                    "python plugin has in-flight calls");
        }
        p->draining = 1u;
    }
    (void)pthread_mutex_unlock(&p->lock);

    gs = PyGILState_Ensure();
    fn = PyObject_GetAttrString(p->instance, method);
    if (fn == NULL || !PyCallable_Check(fn)) {
        Py_XDECREF(fn);
        PyErr_Clear();
        PyGILState_Release(gs);
        if (diag != NULL) {
            (void)bridge_diag_fill(s, diag, LV_OK, LV_REASON_NONE, 0u,
                                   (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                                   PLUGIN_COMP_VERSION, NULL);
        }
        return LV_OK;
    }
    bridge_py_call_with_budget(fn, NULL, 0u, 0u, p->timeout_ms, &cr);
    Py_DECREF(fn);
    if (cr.value == NULL) {
        (void)snprintf(detail, sizeof(detail),
                       "python plugin %.32s failed: %.150s", method,
                       cr.detail);
        err = LV_E_UNJUDGED;
    } else {
        Py_DECREF(cr.value);
    }
    PyErr_Clear();
    PyGILState_Release(gs);
    if (err != LV_OK) {
        return bridge_fail_diag(s, diag, err,
                                cr.budget_kind != 0 ? LV_REASON_BUDGET_EXHAUSTED
                                                    : LV_REASON_UNDECIDABLE,
                                PLUGIN_COMPONENT, detail);
    }
    if (clear_calls) {
        if (pthread_mutex_lock(&p->lock) == 0) {
            p->draining = 0u;
            (void)pthread_mutex_unlock(&p->lock);
        }
    }
    if (diag != NULL) {
        (void)bridge_diag_fill(s, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, NULL);
    }
    return LV_OK;
}

lv_err lvmps_bridge_python_plugin_prepare(lv_bridge_python_plugin *plugin,
                                          lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin handle is invalid");
    }
    return plugin_optional_lifecycle(p, "prepare", false, false, diag);
}

lv_err lvmps_bridge_python_plugin_drain(lv_bridge_python_plugin *plugin,
                                        lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin handle is invalid");
    }
    return plugin_optional_lifecycle(p, "drain", true, false, diag);
}

lv_err lvmps_bridge_python_plugin_abort(lv_bridge_python_plugin *plugin,
                                        lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin handle is invalid");
    }
    return plugin_optional_lifecycle(p, "abort", false, true, diag);
}

lv_err lvmps_bridge_python_plugin_commit(lv_bridge_python_plugin *plugin,
                                         lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin handle is invalid");
    }
    return plugin_optional_lifecycle(p, "commit", false, false, diag);
}

lv_err lvmps_bridge_python_plugin_retire(lv_bridge_python_plugin *plugin,
                                         lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin handle is invalid");
    }
    return plugin_optional_lifecycle(p, "retire", false, false, diag);
}

/* ----------------------------------------------------------- Python endpoint */

static lv_err plugin_ep_prepare(void *ctx, lv_diag *diag)
{
    return lvmps_bridge_python_plugin_prepare(
        (lv_bridge_python_plugin *)ctx, diag);
}

static lv_err plugin_ep_drain(void *ctx, lv_diag *diag)
{
    return lvmps_bridge_python_plugin_drain((lv_bridge_python_plugin *)ctx,
                                            diag);
}

static lv_err plugin_ep_fence(void *ctx, lv_diag *diag)
{
    bridge_py_plugin *p = (bridge_py_plugin *)ctx;
    uint32_t inflight = 0u;

    if (p == NULL || p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return bridge_fail_diag(NULL, diag, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                PLUGIN_COMPONENT, "plugin handle is invalid");
    }
    if (pthread_mutex_lock(&p->lock) == 0) {
        inflight = p->inflight;
        (void)pthread_mutex_unlock(&p->lock);
    }
    if (inflight != 0u) {
        return bridge_fail_diag(p->session, diag, LV_E_DRAINING,
                                LV_REASON_NOT_READY, PLUGIN_COMPONENT,
                                "python plugin still has in-flight calls at fence");
    }
    if (diag != NULL) {
        (void)bridge_diag_fill(p->session, diag, LV_OK, LV_REASON_NONE, 0u,
                               (uint32_t)LV_BUDGET_NONE, PLUGIN_COMPONENT,
                               PLUGIN_COMP_VERSION, NULL);
    }
    return LV_OK;
}

static lv_err plugin_ep_export(void *ctx, lv_bytes_out *out, lv_diag *diag)
{
    return lvmps_bridge_python_plugin_export_state(
        (lv_bridge_python_plugin *)ctx, out, diag);
}

static lv_err plugin_ep_import(void *ctx, lv_bytes_in state, lv_diag *diag)
{
    return lvmps_bridge_python_plugin_import_state(
        (lv_bridge_python_plugin *)ctx, state, diag);
}

static lv_err plugin_ep_commit(void *ctx, lv_diag *diag)
{
    return lvmps_bridge_python_plugin_commit((lv_bridge_python_plugin *)ctx,
                                             diag);
}

static lv_err plugin_ep_abort(void *ctx, lv_diag *diag)
{
    return lvmps_bridge_python_plugin_abort((lv_bridge_python_plugin *)ctx,
                                            diag);
}

static lv_err plugin_ep_retire(void *ctx, lv_diag *diag)
{
    return lvmps_bridge_python_plugin_retire((lv_bridge_python_plugin *)ctx,
                                             diag);
}

lv_err lvmps_bridge_python_plugin_endpoint(lv_bridge_python_plugin *plugin,
                                           lv_bridge_endpoint_ops *out_ops)
{
    bridge_py_plugin *p = (bridge_py_plugin *)plugin;

    if (out_ops == NULL || p == NULL ||
        p->magic != LVMPS_BRIDGE_PLUGIN_MAGIC) {
        return LV_E_INTERNAL;
    }
    memset(&p->endpoint, 0, sizeof(p->endpoint));
    p->endpoint.struct_size = (uint32_t)sizeof(p->endpoint);
    p->endpoint.api_version = LVMPS_BRIDGE_SERVICE_API_VERSION;
    p->endpoint.ctx = p;
    p->endpoint.prepare = plugin_ep_prepare;
    p->endpoint.drain = plugin_ep_drain;
    p->endpoint.fence = plugin_ep_fence;
    p->endpoint.export_state = plugin_ep_export;
    p->endpoint.import_state = plugin_ep_import;
    p->endpoint.commit = plugin_ep_commit;
    p->endpoint.abort = plugin_ep_abort;
    p->endpoint.retire = plugin_ep_retire;
    *out_ops = p->endpoint;
    return LV_OK;
}

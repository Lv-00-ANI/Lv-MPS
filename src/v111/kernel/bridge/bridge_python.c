/* lv-MPS v1.11 M7: CPython bridge runtime (single interpreter lifecycle).
 *
 * The bridge is the only owner of Py_Initialize/Py_FinalizeEx in the v1.11
 * tree. A process-wide bridge_py_runtime holds one interpreter reference:
 *   - first session initializes CPython (Py_InitializeEx(0)) or borrows an
 *     already-initialized host interpreter when Py_IsInitialized() is true;
 *   - later sessions share the live interpreter (no second Py_Initialize);
 *   - only the last session of an owned interpreter finalizes it, and only on
 *     the thread that initialized it (other threads get E_OWNER_MISMATCH and
 *     the runtime stays alive); a borrowed interpreter is never finalized;
 *   - the interpreter is released (GIL handed back) between calls so callers
 *     never enter the bridge holding the GIL.
 *
 * Every Python object access happens between PyGILState_Ensure and
 * PyGILState_Release. No bridge/session lock is held while Python code runs;
 * handle holds are reserved before entering Python and released after the
 * GIL is released. Trace-based budgets (timeout/steps/depth) fail closed even
 * if Python catches the injected BudgetExceeded exception: the exceeded flag
 * is checked after the call and the call still fails with EFFECT_UNKNOWN.
 *
 * Exception mapping (closed set, see README):
 *   python exception (incl. KeyboardInterrupt/SystemExit) -> E_UNJUDGED /
 *     UNDECIDABLE, flags EFFECT_UNKNOWN (an exception does not imply zero effect)
 *   timeout / step / depth budget exceeded               -> E_UNJUDGED /
 *     BUDGET_EXHAUSTED with budget_kind, flags EFFECT_UNKNOWN
 *   missing module/file/entry                            -> E_NOT_READY / NOT_READY
 *   non-callable entry                                   -> E_TYPE_MISMATCH / TYPE_MISMATCH
 *   unsupported value / out-of-range int / bad map key  -> E_TYPE_MISMATCH / TYPE_MISMATCH
 *   writeback capacity too small                         -> E_ARENA_FULL / CAPACITY,
 *     out.len = required, flags EFFECT_UNKNOWN, zero bytes written
 *   output handle not held by this call                  -> E_STALE_HANDLE / HANDLE_STALE
 *
 * Native crashes (SIGSEGV/SIGKILL/os._exit) cannot be converted in-process;
 * untrusted Python requires the M8 independent-process boundary. This is
 * reported as a limit, not hidden.
 *
 * ASCII-only by contract.
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <structmember.h>

#include "internal/bridge/bridge_internal.h"
#include "internal/bridge/bridge_python_internal.h"
#include "internal/bridge/bridge_service.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PY_COMPONENT LVMPS_BRIDGE_PY_COMPONENT
#define PY_COMP_VERSION LVMPS_BRIDGE_PY_COMPONENT_VERSION
#define PY_HELPER_NAME "lv_mps"
#define PY_DETAIL_MAX 240u
#define PY_ENTRY_SOURCE_MAX 256u
#define PY_ENTRY_NAME_MAX 192u
#define PY_FLAG_CALL_MAX 8u

/* ------------------------------------------------------------- runtime state */

typedef struct bridge_py_runtime {
    pthread_mutex_t mu;
    int initialized;
    int owned;
    pthread_t owner;
    PyThreadState *main_tstate;
    uint32_t sessions;
    PyObject *helper_module;
    PyObject *handle_type;
    PyObject *budget_exc;
} bridge_py_runtime;

static bridge_py_runtime g_rt = {.mu = PTHREAD_MUTEX_INITIALIZER};

static _Atomic uint32_t g_rt_owned = 0u;
static _Atomic uint32_t g_rt_sessions = 0u;
static _Atomic uint64_t g_rt_calls = 0u;
static _Atomic uint64_t g_rt_exceptions = 0u;
static _Atomic uint64_t g_rt_timeouts = 0u;
static _Atomic uint64_t g_rt_budget = 0u;

/* Handle object: value-only full identity; no kernel pointer, not
 * constructible from Python. */
typedef struct bridge_py_handle_value {
    PyObject_HEAD
    lv_handle h;
} bridge_py_handle_value;

/* --------------------------------------------------------------- utilities */

static uint64_t bridge_py_now_ns(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static void bridge_py_handle_wire(const lv_handle *h, uint8_t *b)
{
    unsigned i;
    const uint64_t u64s[4] = {h->issuance_domain, h->boot_generation,
                              h->pool_epoch, h->resource_id};
    const uint32_t u32s[4] = {h->generation, h->type, h->mode, h->flags};

    for (i = 0u; i < 4u; ++i) {
        unsigned j;
        for (j = 0u; j < 8u; ++j) {
            b[i * 8u + j] = (uint8_t)((u64s[i] >> (8u * j)) & 0xFFu);
        }
    }
    for (i = 0u; i < 4u; ++i) {
        unsigned j;
        for (j = 0u; j < 4u; ++j) {
            b[32u + i * 4u + j] = (uint8_t)((u32s[i] >> (8u * j)) & 0xFFu);
        }
    }
}

/* -------------------------------------------------------- Handle Python type */

static PyObject *bridge_py_handle_repr(PyObject *self)
{
    const bridge_py_handle_value *o = (const bridge_py_handle_value *)self;

    return PyUnicode_FromFormat(
        "lv_mps.Handle(issuance_domain=0x%llx, boot_generation=0x%llx, "
        "pool_epoch=0x%llx, resource_id=0x%llx, generation=%u, type=0x%x, "
        "mode=%u, flags=0x%x)",
        (unsigned long long)o->h.issuance_domain,
        (unsigned long long)o->h.boot_generation,
        (unsigned long long)o->h.pool_epoch,
        (unsigned long long)o->h.resource_id, (unsigned)o->h.generation,
        (unsigned)o->h.type, (unsigned)o->h.mode, (unsigned)o->h.flags);
}

static PyObject *bridge_py_handle_richcompare(PyObject *a, PyObject *b, int op)
{
    PyObject *ht = g_rt.handle_type;
    bridge_py_handle_value *ha;
    bridge_py_handle_value *hb;
    int eq;

    if (ht == NULL ||
        !PyObject_TypeCheck(a, (PyTypeObject *)ht) ||
        !PyObject_TypeCheck(b, (PyTypeObject *)ht)) {
        Py_RETURN_NOTIMPLEMENTED;
    }
    ha = (bridge_py_handle_value *)a;
    hb = (bridge_py_handle_value *)b;
    eq = bridge_handle_equal(&ha->h, &hb->h) ? 1 : 0;
    if (op == Py_EQ) {
        return PyBool_FromLong(eq);
    }
    if (op == Py_NE) {
        return PyBool_FromLong(!eq);
    }
    Py_RETURN_NOTIMPLEMENTED;
}

static Py_hash_t bridge_py_handle_hash(PyObject *self)
{
    const bridge_py_handle_value *o = (const bridge_py_handle_value *)self;
    uint8_t wire[LVMPS_BRIDGE_HANDLE_WIRE_BYTES];
    uint64_t h;

    bridge_py_handle_wire(&o->h, wire);
    h = lvmps_fnv1a64(wire, sizeof(wire));
    /* Py_hash_t is signed; -1 is reserved for errors. */
    if ((Py_hash_t)h == (Py_hash_t)-1) {
        h = 0u;
    }
    return (Py_hash_t)h;
}

static PyMemberDef bridge_py_handle_members[] = {
    {"issuance_domain", T_ULONGLONG,
     offsetof(bridge_py_handle_value, h.issuance_domain), READONLY, NULL},
    {"boot_generation", T_ULONGLONG,
     offsetof(bridge_py_handle_value, h.boot_generation), READONLY, NULL},
    {"pool_epoch", T_ULONGLONG, offsetof(bridge_py_handle_value, h.pool_epoch),
     READONLY, NULL},
    {"resource_id", T_ULONGLONG, offsetof(bridge_py_handle_value, h.resource_id),
     READONLY, NULL},
    {"generation", T_UINT, offsetof(bridge_py_handle_value, h.generation),
     READONLY, NULL},
    {"type", T_UINT, offsetof(bridge_py_handle_value, h.type), READONLY, NULL},
    {"mode", T_UINT, offsetof(bridge_py_handle_value, h.mode), READONLY, NULL},
    {"flags", T_UINT, offsetof(bridge_py_handle_value, h.flags), READONLY, NULL},
    {NULL, 0, 0, 0, NULL}
};

/* Handles are value tokens created only by the bridge (PyObject_New in
 * bridge_py_make_handle). Python code must not be able to fabricate one,
 * especially not an all-zero identity object; object.__new__ inheritance is
 * therefore disabled by an explicit rejecting tp_new. */
static PyObject *bridge_py_handle_new(PyTypeObject *type, PyObject *args,
                                      PyObject *kwargs)
{
    (void)type;
    (void)args;
    (void)kwargs;
    PyErr_SetString(PyExc_TypeError,
                    "cannot create 'lv_mps.Handle' instances");
    return NULL;
}

static PyType_Slot bridge_py_handle_slots[] = {
    {Py_tp_new, (void *)bridge_py_handle_new},
    {Py_tp_repr, (void *)bridge_py_handle_repr},
    {Py_tp_richcompare, (void *)bridge_py_handle_richcompare},
    {Py_tp_hash, (void *)bridge_py_handle_hash},
    {Py_tp_members, (void *)bridge_py_handle_members},
    {0, NULL}
};

static PyType_Spec bridge_py_handle_spec = {
    "lv_mps.Handle", sizeof(bridge_py_handle_value), 0, Py_TPFLAGS_DEFAULT,
    bridge_py_handle_slots};

static PyObject *bridge_py_make_handle(const lv_handle *h)
{
    bridge_py_handle_value *o;

    if (g_rt.handle_type == NULL || h == NULL) {
        PyErr_SetString(PyExc_RuntimeError, "bridge runtime is not ready");
        return NULL;
    }
    o = PyObject_New(bridge_py_handle_value, (PyTypeObject *)g_rt.handle_type);
    if (o == NULL) {
        return NULL;
    }
    o->h = *h;
    return (PyObject *)o;
}

/* ------------------------------------------------------------ helper module */

static PyObject *bridge_py_helper_gil_held(PyObject *self, PyObject *args)
{
    (void)self;
    (void)args;
    return PyBool_FromLong(PyGILState_Check() ? 1 : 0);
}

static PyObject *bridge_py_helper_owned(PyObject *self, PyObject *args)
{
    (void)self;
    (void)args;
    return PyBool_FromLong(atomic_load(&g_rt_owned) != 0u ? 1 : 0);
}

static PyObject *bridge_py_helper_sessions(PyObject *self, PyObject *args)
{
    (void)self;
    (void)args;
    return PyLong_FromUnsignedLong((unsigned long)atomic_load(&g_rt_sessions));
}

static PyObject *bridge_py_helper_stats(PyObject *self, PyObject *args)
{
    PyObject *d;
    (void)self;
    (void)args;

    d = PyDict_New();
    if (d == NULL) {
        return NULL;
    }
#define PY_HELPER_SET_U64(key, val)     do {         PyObject *v = PyLong_FromUnsignedLongLong((unsigned long long)(val));         if (v == NULL || PyDict_SetItemString(d, key, v) != 0) {             Py_XDECREF(v);             Py_DECREF(d);             return NULL;         }         Py_DECREF(v);     } while (0)
    PY_HELPER_SET_U64("calls", atomic_load(&g_rt_calls));
    PY_HELPER_SET_U64("exceptions", atomic_load(&g_rt_exceptions));
    PY_HELPER_SET_U64("timeouts", atomic_load(&g_rt_timeouts));
    PY_HELPER_SET_U64("budget_exceeded", atomic_load(&g_rt_budget));
    PY_HELPER_SET_U64("sessions", atomic_load(&g_rt_sessions));
    PY_HELPER_SET_U64("interpreter_owned", atomic_load(&g_rt_owned));
#undef PY_HELPER_SET_U64
    return d;
}

static PyMethodDef bridge_py_helper_methods[] = {
    {"gil_held", bridge_py_helper_gil_held, METH_NOARGS,
     "Return True when the calling thread holds the GIL."},
    {"interpreter_owned", bridge_py_helper_owned, METH_NOARGS,
     "Return True when the bridge owns and will finalize the interpreter."},
    {"sessions", bridge_py_helper_sessions, METH_NOARGS,
     "Return the number of live Python bridge sessions."},
    {"stats", bridge_py_helper_stats, METH_NOARGS,
     "Return bridge runtime counters (no kernel data)."},
    {NULL, NULL, 0, NULL}
};

static struct PyModuleDef bridge_py_helper_def = {
    PyModuleDef_HEAD_INIT, PY_HELPER_NAME,
    "lv-MPS bridge runtime observation helpers.", -1,
    bridge_py_helper_methods, NULL, NULL, NULL, NULL};

/* Build helper objects with the GIL held. Returns LV_OK or LV_E_NOT_READY. */
static lv_err bridge_py_setup_under_gil(void)
{
    PyObject *modules;
    PyObject *mod;
    PyObject *existing;
    PyObject *htype;
    PyObject *exc;

    modules = PyImport_GetModuleDict();
    if (modules == NULL) {
        PyErr_Clear();
        return LV_E_INTERNAL;
    }
    existing = PyDict_GetItemString(modules, PY_HELPER_NAME);
    if (existing != NULL) {
        PyErr_Clear();
        return LV_E_NOT_READY;
    }
    mod = PyModule_Create(&bridge_py_helper_def);
    if (mod == NULL) {
        PyErr_Clear();
        return LV_E_NOT_READY;
    }
    htype = PyType_FromSpec(&bridge_py_handle_spec);
    if (htype == NULL) {
        PyErr_Clear();
        Py_DECREF(mod);
        return LV_E_NOT_READY;
    }
    exc = PyErr_NewException(PY_HELPER_NAME ".BudgetExceeded", PyExc_RuntimeError,
                             NULL);
    if (exc == NULL) {
        PyErr_Clear();
        Py_DECREF(htype);
        Py_DECREF(mod);
        return LV_E_NOT_READY;
    }
    Py_INCREF(htype);
    if (PyModule_AddObject(mod, "Handle", htype) != 0) {
        PyErr_Clear();
        Py_DECREF(htype);
        Py_DECREF(exc);
        Py_DECREF(mod);
        return LV_E_NOT_READY;
    }
    Py_INCREF(exc);
    if (PyModule_AddObject(mod, "BudgetExceeded", exc) != 0) {
        PyErr_Clear();
        Py_DECREF(exc);
        Py_DECREF(htype);
        Py_DECREF(mod);
        return LV_E_NOT_READY;
    }
    if (PyDict_SetItemString(modules, PY_HELPER_NAME, mod) != 0) {
        PyErr_Clear();
        Py_DECREF(exc);
        Py_DECREF(htype);
        Py_DECREF(mod);
        return LV_E_NOT_READY;
    }
    g_rt.helper_module = mod;
    g_rt.handle_type = htype;
    g_rt.budget_exc = exc;
    return LV_OK;
}

/* Remove helper module and drop owned references (GIL held). */
static void bridge_py_cleanup_under_gil(void)
{
    PyObject *modules = PyImport_GetModuleDict();

    if (modules != NULL && g_rt.helper_module != NULL) {
        PyObject *cur = PyDict_GetItemString(modules, PY_HELPER_NAME);
        if (cur == g_rt.helper_module) {
            (void)PyDict_DelItemString(modules, PY_HELPER_NAME);
        }
        PyErr_Clear();
    }
    Py_CLEAR(g_rt.budget_exc);
    Py_CLEAR(g_rt.handle_type);
    Py_CLEAR(g_rt.helper_module);
}

/* ------------------------------------------------------ trace budget / time */

typedef struct bridge_trace_ctx {
    uint64_t steps;
    uint32_t depth;
    uint32_t max_depth;
    uint64_t max_steps;
    uint64_t deadline_ns;
    uint32_t exceeded; /* 0 none, 1 steps, 2 depth, 3 time */
} bridge_trace_ctx;

static _Thread_local bridge_trace_ctx *g_trace_ctx = NULL;

static int bridge_py_trace_func(PyObject *obj, PyFrameObject *frame, int what,
                                PyObject *arg)
{
    bridge_trace_ctx *c = g_trace_ctx;

    (void)obj;
    (void)frame;
    (void)arg;
    if (c == NULL) {
        return 0;
    }
    if (what == PyTrace_CALL) {
        c->steps += 1u;
        c->depth += 1u;
        if (c->max_depth != 0u && c->depth > c->max_depth) {
            c->exceeded = 2u;
            PyErr_SetString(g_rt.budget_exc,
                            "bridge call depth budget exceeded");
            return -1;
        }
    } else if (what == PyTrace_RETURN) {
        if (c->depth > 0u) {
            c->depth -= 1u;
        }
    } else if (what == PyTrace_LINE) {
        c->steps += 1u;
    } else {
        return 0;
    }
    if (c->max_steps != 0u && c->steps > c->max_steps) {
        c->exceeded = 1u;
        PyErr_SetString(g_rt.budget_exc, "bridge call step budget exceeded");
        return -1;
    }
    if (c->deadline_ns != 0u && bridge_py_now_ns() >= c->deadline_ns) {
        c->exceeded = 3u;
        PyErr_SetString(g_rt.budget_exc, "bridge call time budget exceeded");
        return -1;
    }
    return 0;
}

typedef struct bridge_trace_guard {
    int active;
    bridge_trace_ctx ctx;
    bridge_trace_ctx *prev_tls;
    Py_tracefunc old_func;
    PyObject *old_obj;
} bridge_trace_guard;

static void bridge_trace_begin(bridge_trace_guard *g, uint64_t max_steps,
                               uint32_t max_depth, uint32_t timeout_ms)
{
    PyThreadState *ts;

    memset(g, 0, sizeof(*g));
    g->prev_tls = g_trace_ctx;
    if (max_steps == 0u && max_depth == 0u && timeout_ms == 0u) {
        return;
    }
    g->ctx.max_steps = max_steps;
    g->ctx.max_depth = max_depth;
    if (timeout_ms > 0u) {
        uint64_t add = (uint64_t)timeout_ms * UINT64_C(1000000);
        uint64_t now = bridge_py_now_ns();
        g->ctx.deadline_ns = add > UINT64_MAX - now ? UINT64_MAX : now + add;
    }
    ts = PyThreadState_Get();
    g->old_func = ts->c_tracefunc;
    g->old_obj = ts->c_traceobj;
    Py_XINCREF(g->old_obj);
    g_trace_ctx = &g->ctx;
    PyEval_SetTrace(bridge_py_trace_func, NULL);
    g->active = 1;
}

static void bridge_trace_end(bridge_trace_guard *g)
{
    if (!g->active) {
        return;
    }
    PyEval_SetTrace(g->old_func, g->old_obj);
    Py_XDECREF(g->old_obj);
    g->old_obj = NULL;
    g->old_func = NULL;
    g_trace_ctx = g->prev_tls;
    g->active = 0;
}

/* ------------------------------------------------------- Python exception */

/* Capture the current Python exception as "Type: message" (bounded, ASCII
 * printable). Clears the Python error indicator. */
static void bridge_py_exc_summary(char *out, size_t cap)
{
    PyObject *type = NULL;
    PyObject *value = NULL;
    PyObject *tb = NULL;
    PyObject *name = NULL;
    PyObject *str = NULL;
    const char *nstr = "Exception";
    const char *mstr = "";
    size_t pos = 0u;
    size_t i;

    out[0] = '\0';
    PyErr_Fetch(&type, &value, &tb);
    if (type != NULL || value != NULL) {
        PyErr_NormalizeException(&type, &value, &tb);
    }
    if (type != NULL) {
        name = PyObject_GetAttrString(type, "__name__");
        if (name != NULL && PyUnicode_Check(name)) {
            const char *s = PyUnicode_AsUTF8(name);
            if (s != NULL) {
                nstr = s;
            }
        }
    }
    if (value != NULL) {
        str = PyObject_Str(value);
        if (str != NULL && PyUnicode_Check(str)) {
            const char *s = PyUnicode_AsUTF8(str);
            if (s != NULL) {
                mstr = s;
            }
        }
    }
    for (i = 0u; nstr[i] != '\0' && pos + 1u < cap; ++i) {
        unsigned char ch = (unsigned char)nstr[i];
        out[pos++] = (ch >= 0x20u && ch < 0x7Fu) ? (char)ch : '?';
    }
    if (pos + 3u < cap && mstr[0] != '\0') {
        out[pos++] = ':';
        out[pos++] = ' ';
        for (i = 0u; mstr[i] != '\0' && pos + 1u < cap; ++i) {
            unsigned char ch = (unsigned char)mstr[i];
            out[pos++] = (ch >= 0x20u && ch < 0x7Fu) ? (char)ch : '?';
        }
    }
    out[pos] = '\0';
    Py_XDECREF(name);
    Py_XDECREF(str);
    Py_XDECREF(type);
    Py_XDECREF(value);
    Py_XDECREF(tb);
    PyErr_Clear();
}

/* ------------------------------------------------------ value -> Python obj */

static PyObject *bridge_py_reader_to_obj(bridge_value_reader *r, uint32_t depth)
{
    bridge_value_head head;
    lv_err err;

    err = bridge_value_reader_next(r, depth, &head);
    if (err != LV_OK) {
        PyErr_SetString(PyExc_TypeError, "malformed bridge value");
        return NULL;
    }
    switch (head.kind) {
    case LV_VALUE_NONE:
        Py_RETURN_NONE;
    case LV_VALUE_BOOL:
        return PyBool_FromLong(head.b ? 1 : 0);
    case LV_VALUE_INT:
        return PyLong_FromLongLong((long long)head.i64);
    case LV_VALUE_BYTES:
        return PyBytes_FromStringAndSize((const char *)head.bytes,
                                         (Py_ssize_t)head.len);
    case LVMPS_BRIDGE_VALUE_STRING:
        return PyUnicode_DecodeUTF8((const char *)head.bytes,
                                    (Py_ssize_t)head.len, "strict");
    case LV_VALUE_HANDLE:
        return bridge_py_make_handle(&head.handle);
    case LV_VALUE_LIST: {
        PyObject *list = PyList_New((Py_ssize_t)head.count);
        uint32_t i;
        if (list == NULL) {
            return NULL;
        }
        for (i = 0u; i < head.count; ++i) {
            PyObject *item = bridge_py_reader_to_obj(r, depth + 1u);
            if (item == NULL) {
                Py_DECREF(list);
                return NULL;
            }
            PyList_SET_ITEM(list, (Py_ssize_t)i, item);
        }
        return list;
    }
    case LV_VALUE_MAP: {
        PyObject *dict = PyDict_New();
        uint32_t i;
        if (dict == NULL) {
            return NULL;
        }
        for (i = 0u; i < head.count; ++i) {
            bridge_value_head key;
            PyObject *kobj;
            PyObject *vobj;
            err = bridge_value_reader_next(r, depth + 1u, &key);
            if (err != LV_OK || key.kind != LVMPS_BRIDGE_VALUE_STRING) {
                Py_DECREF(dict);
                PyErr_SetString(PyExc_TypeError, "malformed bridge map key");
                return NULL;
            }
            kobj = PyUnicode_DecodeUTF8((const char *)key.bytes,
                                        (Py_ssize_t)key.len, "strict");
            if (kobj == NULL) {
                Py_DECREF(dict);
                return NULL;
            }
            vobj = bridge_py_reader_to_obj(r, depth + 1u);
            if (vobj == NULL) {
                Py_DECREF(kobj);
                Py_DECREF(dict);
                return NULL;
            }
            if (PyDict_SetItem(dict, kobj, vobj) != 0) {
                Py_DECREF(kobj);
                Py_DECREF(vobj);
                Py_DECREF(dict);
                return NULL;
            }
            Py_DECREF(kobj);
            Py_DECREF(vobj);
        }
        return dict;
    }
    default:
        PyErr_SetString(PyExc_TypeError, "unsupported bridge value kind");
        return NULL;
    }
}

/* ------------------------------------------------------ Python obj -> value */

typedef struct bridge_py_encoder {
    uint8_t *buf;
    size_t len;
    size_t cap;
    uint32_t nodes;
    lv_handle handles[LVMPS_BRIDGE_VALUE_MAX_HANDLES];
    uint32_t handle_n;
    lv_err err;
    lv_reason reason;
    uint32_t budget_kind;
    const char *detail;
} bridge_py_encoder;

static void bridge_py_enc_fail(bridge_py_encoder *e, lv_err err,
                               lv_reason reason, const char *detail)
{
    if (e->err == LV_OK) {
        e->err = err;
        e->reason = reason;
        e->detail = detail;
    }
}

static int bridge_py_enc_ensure(bridge_py_encoder *e, size_t add)
{
    size_t need;
    size_t ncap;
    uint8_t *nbuf;

    if (e->err != LV_OK) {
        return 0;
    }
    if (add > LVMPS_BRIDGE_VALUE_MAX_BYTES ||
        e->len > LVMPS_BRIDGE_VALUE_MAX_BYTES - add) {
        bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           "encoded result exceeds bridge value limit");
        return 0;
    }
    need = e->len + add;
    if (need <= e->cap) {
        return 1;
    }
    ncap = e->cap == 0u ? 64u : e->cap;
    while (ncap < need) {
        if (ncap > LVMPS_BRIDGE_VALUE_MAX_BYTES / 2u) {
            ncap = LVMPS_BRIDGE_VALUE_MAX_BYTES;
            break;
        }
        ncap *= 2u;
    }
    if (ncap < need) {
        ncap = need;
    }
    nbuf = (uint8_t *)realloc(e->buf, ncap);
    if (nbuf == NULL) {
        bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           "out of memory encoding bridge result");
        return 0;
    }
    e->buf = nbuf;
    e->cap = ncap;
    return 1;
}

static void bridge_py_enc_u8(bridge_py_encoder *e, uint8_t v)
{
    if (bridge_py_enc_ensure(e, 1u)) {
        e->buf[e->len++] = v;
    }
}

static void bridge_py_enc_u32(bridge_py_encoder *e, uint32_t v)
{
    if (bridge_py_enc_ensure(e, 4u)) {
        unsigned i;
        for (i = 0u; i < 4u; ++i) {
            e->buf[e->len++] = (uint8_t)((v >> (8u * i)) & 0xFFu);
        }
    }
}

static void bridge_py_enc_u64(bridge_py_encoder *e, uint64_t v)
{
    if (bridge_py_enc_ensure(e, 8u)) {
        unsigned i;
        for (i = 0u; i < 8u; ++i) {
            e->buf[e->len++] = (uint8_t)((v >> (8u * i)) & 0xFFu);
        }
    }
}

static void bridge_py_enc_raw(bridge_py_encoder *e, const uint8_t *p,
                              size_t n)
{
    if (n == 0u) {
        return;
    }
    if (bridge_py_enc_ensure(e, n)) {
        memcpy(e->buf + e->len, p, n);
        e->len += n;
    }
}

typedef struct bridge_py_map_entry {
    const char *key;
    Py_ssize_t klen;
    PyObject *val;
} bridge_py_map_entry;

static int bridge_py_map_cmp(const void *a, const void *b)
{
    const bridge_py_map_entry *ea = (const bridge_py_map_entry *)a;
    const bridge_py_map_entry *eb = (const bridge_py_map_entry *)b;
    size_t n = (size_t)(ea->klen < eb->klen ? ea->klen : eb->klen);
    int c = n > 0u ? memcmp(ea->key, eb->key, n) : 0;

    if (c != 0) {
        return c;
    }
    if (ea->klen < eb->klen) {
        return -1;
    }
    if (ea->klen > eb->klen) {
        return 1;
    }
    return 0;
}

static void bridge_py_obj_to_enc(bridge_py_encoder *e, PyObject *obj,
                                 uint32_t depth)
{
    if (e->err != LV_OK) {
        return;
    }
    if (depth > LVMPS_BRIDGE_VALUE_MAX_DEPTH) {
        bridge_py_enc_fail(e, LV_E_TYPE_MISMATCH, LV_REASON_DEPTH_EXCEEDED,
                           "value nesting exceeds bridge depth limit");
        return;
    }
    if (e->nodes >= LVMPS_BRIDGE_VALUE_MAX_NODES) {
        bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                           "value exceeds bridge node limit");
        return;
    }
    e->nodes += 1u;
    if (obj == Py_None) {
        bridge_py_enc_u8(e, (uint8_t)LV_VALUE_NONE);
        return;
    }
    if (PyBool_Check(obj)) {
        bridge_py_enc_u8(e, (uint8_t)LV_VALUE_BOOL);
        bridge_py_enc_u8(e, obj == Py_True ? 1u : 0u);
        return;
    }
    if (PyLong_Check(obj)) {
        int overflow = 0;
        long long v = PyLong_AsLongLongAndOverflow(obj, &overflow);
        if (overflow != 0 || (v == -1 && PyErr_Occurred() != NULL)) {
            PyErr_Clear();
            bridge_py_enc_fail(e, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                               "Python int is outside signed 64-bit range");
            return;
        }
        bridge_py_enc_u8(e, (uint8_t)LV_VALUE_INT);
        bridge_py_enc_u64(e, (uint64_t)(int64_t)v);
        return;
    }
    if (PyBytes_Check(obj)) {
        Py_ssize_t n = PyBytes_GET_SIZE(obj);
        if (n < 0 || (size_t)n > LVMPS_BRIDGE_VALUE_MAX_BYTES) {
            bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               "Python bytes exceeds bridge value limit");
            return;
        }
        bridge_py_enc_u8(e, (uint8_t)LV_VALUE_BYTES);
        bridge_py_enc_u32(e, (uint32_t)n);
        bridge_py_enc_raw(e, (const uint8_t *)PyBytes_AS_STRING(obj),
                          (size_t)n);
        return;
    }
    if (PyUnicode_Check(obj)) {
        Py_ssize_t n = 0;
        const char *s = PyUnicode_AsUTF8AndSize(obj, &n);
        if (s == NULL || n < 0) {
            PyErr_Clear();
            bridge_py_enc_fail(e, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                               "Python string is not valid UTF-8");
            return;
        }
        if ((size_t)n > LVMPS_BRIDGE_VALUE_MAX_BYTES) {
            bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               "Python string exceeds bridge value limit");
            return;
        }
        bridge_py_enc_u8(e, (uint8_t)LVMPS_BRIDGE_VALUE_STRING);
        bridge_py_enc_u32(e, (uint32_t)n);
        bridge_py_enc_raw(e, (const uint8_t *)s, (size_t)n);
        return;
    }
    if (g_rt.handle_type != NULL &&
        PyObject_TypeCheck(obj, (PyTypeObject *)g_rt.handle_type)) {
        const bridge_py_handle_value *ho = (const bridge_py_handle_value *)obj;
        uint8_t wire[LVMPS_BRIDGE_HANDLE_WIRE_BYTES];
        if (!bridge_handle_valid(&ho->h)) {
            bridge_py_enc_fail(e, LV_E_STALE_HANDLE, LV_REASON_HANDLE_STALE,
                               "Python Handle carries and invalid identity");
            return;
        }
        if (e->handle_n >= LVMPS_BRIDGE_VALUE_MAX_HANDLES) {
            bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               "too many handles in bridge result");
            return;
        }
        e->handles[e->handle_n++] = ho->h;
        bridge_py_handle_wire(&ho->h, wire);
        bridge_py_enc_u8(e, (uint8_t)LV_VALUE_HANDLE);
        bridge_py_enc_raw(e, wire, sizeof(wire));
        return;
    }
    if (PyList_Check(obj)) {
        Py_ssize_t n = PyList_GET_SIZE(obj);
        Py_ssize_t i;
        if (n < 0 || n > (Py_ssize_t)LVMPS_BRIDGE_VALUE_MAX_ITEMS) {
            bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               "Python list exceeds bridge item limit");
            return;
        }
        bridge_py_enc_u8(e, (uint8_t)LV_VALUE_LIST);
        bridge_py_enc_u32(e, (uint32_t)n);
        for (i = 0; i < n; ++i) {
            bridge_py_obj_to_enc(e, PyList_GET_ITEM(obj, i), depth + 1u);
            if (e->err != LV_OK) {
                return;
            }
        }
        return;
    }
    if (PyDict_Check(obj)) {
        Py_ssize_t n = PyDict_Size(obj);
        Py_ssize_t pos = 0;
        Py_ssize_t i = 0;
        PyObject *k = NULL;
        PyObject *v = NULL;
        bridge_py_map_entry *ents;
        if (n < 0 || n > (Py_ssize_t)LVMPS_BRIDGE_VALUE_MAX_MAP_KEYS) {
            bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               "Python dict exceeds bridge map key limit");
            return;
        }
        ents = n > 0 ? (bridge_py_map_entry *)malloc(
                           (size_t)n * sizeof(bridge_py_map_entry))
                     : NULL;
        if (n > 0 && ents == NULL) {
            bridge_py_enc_fail(e, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                               "out of memory encoding bridge map");
            return;
        }
        while (PyDict_Next(obj, &pos, &k, &v)) {
            Py_ssize_t klen = 0;
            const char *ks;
            if (!PyUnicode_Check(k)) {
                PyErr_Clear();
                free(ents);
                bridge_py_enc_fail(e, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   "bridge map key must be a string");
                return;
            }
            ks = PyUnicode_AsUTF8AndSize(k, &klen);
            if (ks == NULL || klen < 0) {
                PyErr_Clear();
                free(ents);
                bridge_py_enc_fail(e, LV_E_TYPE_MISMATCH,
                                   LV_REASON_TYPE_MISMATCH,
                                   "bridge map key is not valid UTF-8");
                return;
            }
            ents[i].key = ks;
            ents[i].klen = klen;
            ents[i].val = v;
            i += 1;
        }
        if (i != n || n > 0) {
            qsort(ents, (size_t)n, sizeof(bridge_py_map_entry),
                  bridge_py_map_cmp);
            if (i != n) {
                free(ents);
                bridge_py_enc_fail(e, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                   "Python dict size changed during encoding");
                return;
            }
        }
        bridge_py_enc_u8(e, (uint8_t)LV_VALUE_MAP);
        bridge_py_enc_u32(e, (uint32_t)n);
        for (i = 0; i < n; ++i) {
            bridge_py_enc_u8(e, (uint8_t)LVMPS_BRIDGE_VALUE_STRING);
            bridge_py_enc_u32(e, (uint32_t)ents[i].klen);
            bridge_py_enc_raw(e, (const uint8_t *)ents[i].key,
                              (size_t)ents[i].klen);
            bridge_py_obj_to_enc(e, ents[i].val, depth + 1u);
            if (e->err != LV_OK) {
                break;
            }
        }
        free(ents);
        return;
    }
    bridge_py_enc_fail(e, LV_E_TYPE_MISMATCH, LV_REASON_TYPE_MISMATCH,
                       "unsupported Python value type");
}

/* ----------------------------------------------------------- entry resolve */

static bool bridge_py_entry_source_is_file(const char *src, size_t len)
{
    if (strchr(src, '/') != NULL) {
        return true;
    }
    return len >= 3u && strcmp(src + len - 3u, ".py") == 0;
}

/* Resolve "call:<source>:<dotted>" to a callable. Returns LV_OK and sets
 * *out_callable (new ref) and *out_keepalive (new ref, module/dict; may be
 * Py_None). On error fills a static detail and clears Python errors. */
static lv_err bridge_py_resolve_entry(const char *entry, PyObject **out_callable,
                                      PyObject **out_keepalive,
                                      const char **out_detail)
{
    const char *rest;
    const char *colon;
    char source[PY_ENTRY_SOURCE_MAX];
    char dotted[PY_ENTRY_NAME_MAX];
    size_t slen;
    size_t dlen;
    PyObject *root = NULL;
    PyObject *keep = NULL;
    PyObject *cur = NULL;
    char detail[PY_DETAIL_MAX];
    const char *token_start;
    char tok[PY_ENTRY_NAME_MAX];

    *out_callable = NULL;
    *out_keepalive = NULL;
    *out_detail = "python entry resolution failed";
    if (strncmp(entry, "call:", 5u) != 0) {
        return LV_E_TYPE_MISMATCH;
    }
    rest = entry + 5;
    colon = strchr(rest, ':');
    if (colon == NULL || colon == rest || colon[1] == '\0') {
        *out_detail = "python entry must be 'call:<module-or-file>:<name>'";
        return LV_E_TYPE_MISMATCH;
    }
    slen = (size_t)(colon - rest);
    dlen = strlen(colon + 1);
    if (slen == 0u || slen >= sizeof(source) || dlen == 0u ||
        dlen >= sizeof(dotted)) {
        *out_detail = "python entry source or callable name is too long";
        return LV_E_TYPE_MISMATCH;
    }
    memcpy(source, rest, slen);
    source[slen] = '\0';
    memcpy(dotted, colon + 1, dlen + 1u);
    if (bridge_py_entry_source_is_file(source, slen)) {
        FILE *fp = fopen(source, "rb");
        PyObject *mod;
        PyObject *dict;
        PyObject *res;
        if (fp == NULL) {
            *out_detail = "python source file not found";
            return LV_E_NOT_READY;
        }
        mod = PyModule_New("lv_mps_bridge_entry");
        if (mod == NULL) {
            fclose(fp);
            PyErr_Clear();
            *out_detail = "python module allocation failed";
            return LV_E_NOT_READY;
        }
        dict = PyModule_GetDict(mod); /* borrowed */
        (void)PyDict_SetItemString(dict, "__builtins__", PyEval_GetBuiltins());
        (void)PyDict_SetItemString(dict, "__file__",
                                   PyUnicode_FromString(source));
        res = PyRun_File(fp, source, Py_file_input, dict, dict);
        fclose(fp);
        if (res == NULL) {
            bridge_py_exc_summary(detail, sizeof(detail));
            Py_DECREF(mod);
            *out_detail = "python source load failed";
            return LV_E_NOT_READY;
        }
        Py_DECREF(res);
        root = mod;
        keep = mod;
    } else {
        PyObject *mod = PyImport_ImportModule(source);
        if (mod == NULL) {
            bridge_py_exc_summary(detail, sizeof(detail));
            *out_detail = "python module import failed";
            return LV_E_NOT_READY;
        }
        root = mod;
        keep = mod;
    }
    cur = Py_NewRef(root);
    token_start = dotted;
    while (*token_start != '\0') {
        const char *dot = strchr(token_start, '.');
        size_t tlen = dot != NULL ? (size_t)(dot - token_start)
                                  : strlen(token_start);
        PyObject *next;
        if (tlen == 0u || tlen >= sizeof(tok)) {
            Py_DECREF(cur);
            Py_DECREF(keep);
            *out_detail = "python entry callable name is malformed";
            return LV_E_TYPE_MISMATCH;
        }
        memcpy(tok, token_start, tlen);
        tok[tlen] = '\0';
        next = PyObject_GetAttrString(cur, tok);
        Py_DECREF(cur);
        cur = NULL;
        if (next == NULL) {
            PyErr_Clear();
            Py_DECREF(keep);
            *out_detail = "python entry callable not found";
            return LV_E_NOT_READY;
        }
        cur = next;
        token_start = dot != NULL ? dot + 1 : token_start + tlen;
    }
    if (!PyCallable_Check(cur)) {
        Py_DECREF(cur);
        Py_DECREF(keep);
        *out_detail = "python entry is not callable";
        return LV_E_TYPE_MISMATCH;
    }
    *out_callable = cur;
    *out_keepalive = keep;
    return LV_OK;
}

/* ----------------------------------------------------------- runtime control */

bool bridge_py_runtime_owned(void)
{
    return atomic_load(&g_rt_owned) != 0u;
}

uint32_t bridge_py_runtime_sessions(void)
{
    return atomic_load(&g_rt_sessions);
}

void bridge_py_runtime_stats_read(bridge_py_runtime_stats *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->calls = atomic_load(&g_rt_calls);
    out->exceptions = atomic_load(&g_rt_exceptions);
    out->timeouts = atomic_load(&g_rt_timeouts);
    out->budget_exceeded = atomic_load(&g_rt_budget);
}

/* Single finalization site for the bridge-owned interpreter (normal detach
 * and init-failure cleanup). Never called for a borrowed host interpreter. */
static int bridge_py_finalize_owned(void)
{
    return Py_FinalizeEx();
}

static void bridge_py_diag_runtime(lv_diag *diag, lv_err err, lv_reason reason,
                                   const char *detail)
{
    if (diag == NULL) {
        return;
    }
    lvmps_diag_clear(diag);
    diag->status = err;
    diag->reason = reason;
    diag->budget_kind = (uint32_t)LV_BUDGET_NONE;
    diag->flags = 0u;
    diag->component_version = PY_COMP_VERSION;
    diag->line = 0u;
    diag->component = PY_COMPONENT;
    diag->detail = detail;
    diag->location = NULL;
}

lv_err bridge_py_runtime_acquire(lv_diag *diag)
{
    int we_init = 0;
    lv_err err = LV_OK;

    if (pthread_mutex_lock(&g_rt.mu) != 0) {
        return LV_E_INTERNAL;
    }
    if (g_rt.initialized) {
        g_rt.sessions += 1u;
        atomic_store(&g_rt_sessions, g_rt.sessions);
        (void)pthread_mutex_unlock(&g_rt.mu);
        return LV_OK;
    }
    if (!Py_IsInitialized()) {
        Py_InitializeEx(0);
        if (!Py_IsInitialized()) {
            (void)pthread_mutex_unlock(&g_rt.mu);
            bridge_py_diag_runtime(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   "CPython interpreter initialization failed");
            return LV_E_NOT_READY;
        }
        we_init = 1;
        g_rt.owner = pthread_self();
        err = bridge_py_setup_under_gil();
        if (err != LV_OK) {
            PyErr_Clear();
            (void)bridge_py_finalize_owned();
            (void)pthread_mutex_unlock(&g_rt.mu);
            bridge_py_diag_runtime(diag, err == LV_E_NOT_READY
                                             ? LV_E_NOT_READY
                                             : LV_E_INTERNAL,
                                   err == LV_E_NOT_READY
                                       ? LV_REASON_NOT_READY
                                       : LV_REASON_INTERNAL,
                                   "bridge helper module setup failed");
            return err == LV_E_NOT_READY ? LV_E_NOT_READY : LV_E_INTERNAL;
        }
        g_rt.main_tstate = PyEval_SaveThread();
    } else {
        PyGILState_STATE gs = PyGILState_Ensure();
        err = bridge_py_setup_under_gil();
        PyGILState_Release(gs);
        if (err != LV_OK) {
            (void)pthread_mutex_unlock(&g_rt.mu);
            bridge_py_diag_runtime(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                                   "borrowed interpreter already has lv_mps or setup failed");
            return LV_E_NOT_READY;
        }
    }
    g_rt.initialized = 1;
    g_rt.owned = we_init;
    g_rt.sessions = 1u;
    atomic_store(&g_rt_owned, we_init ? 1u : 0u);
    atomic_store(&g_rt_sessions, 1u);
    (void)pthread_mutex_unlock(&g_rt.mu);
    return LV_OK;
}

lv_err bridge_py_runtime_release(lv_diag *diag)
{
    lv_err err = LV_OK;

    if (pthread_mutex_lock(&g_rt.mu) != 0) {
        return LV_E_INTERNAL;
    }
    if (!g_rt.initialized || g_rt.sessions == 0u) {
        (void)pthread_mutex_unlock(&g_rt.mu);
        bridge_py_diag_runtime(diag, LV_E_NOT_READY, LV_REASON_NOT_READY,
                               "python runtime is not held by any session");
        return LV_E_NOT_READY;
    }
    if (g_rt.sessions > 1u) {
        g_rt.sessions -= 1u;
        atomic_store(&g_rt_sessions, g_rt.sessions);
        (void)pthread_mutex_unlock(&g_rt.mu);
        return LV_OK;
    }
    if (!g_rt.owned) {
        PyGILState_STATE gs = PyGILState_Ensure();
        bridge_py_cleanup_under_gil();
        PyGILState_Release(gs);
        g_rt.initialized = 0;
        g_rt.sessions = 0u;
        atomic_store(&g_rt_sessions, 0u);
        atomic_store(&g_rt_owned, 0u);
        (void)pthread_mutex_unlock(&g_rt.mu);
        return LV_OK;
    }
    if (!pthread_equal(g_rt.owner, pthread_self())) {
        (void)pthread_mutex_unlock(&g_rt.mu);
        bridge_py_diag_runtime(diag, LV_E_OWNER_MISMATCH,
                               LV_REASON_OWNER_MISMATCH,
                               "owned interpreter must be finalized by its initializing thread");
        return LV_E_OWNER_MISMATCH;
    }
    PyEval_RestoreThread(g_rt.main_tstate);
    g_rt.main_tstate = NULL;
    bridge_py_cleanup_under_gil();
    {
        int status = bridge_py_finalize_owned();
        if (status != 0) {
            err = LV_E_INTERNAL;
        }
    }
    g_rt.initialized = 0;
    g_rt.owned = 0;
    g_rt.sessions = 0u;
    atomic_store(&g_rt_sessions, 0u);
    atomic_store(&g_rt_owned, 0u);
    (void)pthread_mutex_unlock(&g_rt.mu);
    if (err != LV_OK) {
        bridge_py_diag_runtime(diag, err, LV_REASON_INTERNAL,
                               "Py_FinalizeEx reported failure");
    }
    return err;
}

/* ------------------------------------------------------------ invoke core */

static void bridge_py_result_fail(bridge_session *s, lv_bridge_result *out,
                                  lv_err err, lv_reason reason,
                                  uint32_t flags, uint32_t budget_kind,
                                  const char *detail)
{
    bridge_result_clear(out);
    out->status = err;
    out->reason = reason;
    out->flags = flags;
    bridge_diag_fill(s, &out->diag, err, reason, flags, budget_kind,
                     PY_COMPONENT, PY_COMP_VERSION, detail);
}

static void bridge_py_note_stat(bridge_session *s, uint64_t *counter)
{
    if (pthread_mutex_lock(&s->lock) == 0) {
        *counter += 1u;
        (void)pthread_mutex_unlock(&s->lock);
    }
}

/* Execute the Python call; assumes the call was admitted (inflight>0) and
 * handles are reserved by the caller. Fills out (status/reason/diag/out.len;
 * writes output when status==LV_OK). All Python object work happens under the
 * GIL in this function; the caller releases handle holds after it returns. */
static lv_err bridge_py_execute(bridge_session *s, const lv_bridge_call *call,
                                lv_bridge_result *out, bridge_held *held,
                                uint32_t hn)
{
    PyGILState_STATE gs;
    PyObject *args_tuple = NULL;
    PyObject *fn = NULL;
    PyObject *keep = NULL;
    PyObject *res = NULL;
    bridge_value_reader rd;
    bridge_trace_guard trace;
    bridge_py_encoder enc;
    const char *detail = NULL;
    char exc_detail[PY_DETAIL_MAX];
    lv_err err = LV_OK;
    lv_reason reason = LV_REASON_NONE;
    uint32_t flags = 0u;
    uint32_t budget_kind = (uint32_t)LV_BUDGET_NONE;
    memset(exc_detail, 0, sizeof(exc_detail));
    memset(&enc, 0, sizeof(enc));
    enc.err = LV_OK;

    gs = PyGILState_Ensure();
    atomic_fetch_add(&g_rt_calls, 1u);

    /* Build the positional-argument tuple: empty -> zero args; encoded NONE
     * -> one None argument; any other value -> one argument. */
    if (call->args.len == 0u) {
        args_tuple = PyTuple_New(0);
        if (args_tuple == NULL) {
            detail = "cannot allocate Python argument tuple";
            err = LV_E_INTERNAL;
            reason = LV_REASON_INTERNAL;
            goto done;
        }
    } else {
        PyObject *arg;
        bridge_value_reader_init(&rd, call->args);
        arg = bridge_py_reader_to_obj(&rd, 0u);
        if (arg == NULL) {
            PyErr_Clear();
            detail = "cannot convert bridge arguments to Python values";
            err = LV_E_TYPE_MISMATCH;
            reason = LV_REASON_TYPE_MISMATCH;
            goto done;
        }
        args_tuple = PyTuple_New(1);
        if (args_tuple == NULL) {
            Py_DECREF(arg);
            detail = "cannot allocate Python argument tuple";
            err = LV_E_INTERNAL;
            reason = LV_REASON_INTERNAL;
            goto done;
        }
        PyTuple_SET_ITEM(args_tuple, 0, arg);
    }
    err = bridge_py_resolve_entry(call->entry, &fn, &keep, &detail);
    if (err != LV_OK) {
        reason = bridge_reason_for_err(err);
        goto done;
    }
    bridge_trace_begin(&trace, 0u, 0u, call->timeout_ms);
    res = PyObject_Call(fn, args_tuple, NULL);
    if (trace.ctx.exceeded != 0u) {
        uint32_t kind = trace.ctx.exceeded;
        if (res != NULL) {
            Py_DECREF(res);
            res = NULL;
        }
        PyErr_Clear();
        err = LV_E_UNJUDGED;
        reason = LV_REASON_BUDGET_EXHAUSTED;
        flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        budget_kind = kind == 1u ? (uint32_t)LV_BUDGET_STEPS
                                 : kind == 2u ? (uint32_t)LV_BUDGET_DEPTH
                                              : (uint32_t)LV_BUDGET_TIME_NS;
        detail = kind == 1u ? "python call exceeded step budget"
                            : kind == 2u ? "python call exceeded depth budget"
                                         : "python call exceeded time budget";
        if (kind == 3u) {
            atomic_fetch_add(&g_rt_timeouts, 1u);
            bridge_py_note_stat(s, &s->stat_timeouts);
            atomic_fetch_add(&g_rt_budget, 1u);
            bridge_py_note_stat(s, &s->stat_budget_exceeded);
        } else {
            atomic_fetch_add(&g_rt_budget, 1u);
            bridge_py_note_stat(s, &s->stat_budget_exceeded);
        }
        trace.ctx.exceeded = 0u;
        goto done;
    }
    bridge_trace_end(&trace);
    if (res == NULL) {
        bridge_py_exc_summary(exc_detail, sizeof(exc_detail));
        atomic_fetch_add(&g_rt_exceptions, 1u);
        bridge_py_note_stat(s, &s->stat_exceptions);
        detail = exc_detail;
        err = LV_E_UNJUDGED;
        reason = LV_REASON_UNDECIDABLE;
        flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        goto done;
    }
    /* Encode the result. */
    bridge_py_obj_to_enc(&enc, res, 0u);
    if (enc.err != LV_OK) {
        err = enc.err;
        reason = bridge_reason_valid(enc.reason) ? enc.reason
                                                  : bridge_reason_for_err(err);
        flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        detail = enc.detail != NULL ? enc.detail
                                    : "cannot encode Python result as a bridge value";
        if (err == LV_E_STALE_HANDLE) {
            bridge_py_note_stat(s, &s->stat_handle_stale);
        } else if (err == LV_E_ARENA_FULL && enc.detail != NULL &&
                   strstr(enc.detail, "limit") != NULL) {
            bridge_py_note_stat(s, &s->stat_writeback_short);
        }
        goto done;
    }
    /* Validate output handles before any writeback. */
    {
        uint8_t used[LVMPS_BRIDGE_MAX_HELD];
        lv_diag hdiag;
        lv_err herr;
        memset(&hdiag, 0, sizeof(hdiag));
        herr = bridge_held_validate_output(held, hn, enc.handles,
                                           enc.handle_n, used, &hdiag);
        if (herr != LV_OK) {
            bridge_py_note_stat(s, &s->stat_handle_stale);
            err = herr;
            reason = LV_REASON_HANDLE_STALE;
            flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
            detail = "output handle was not held by this call";
            goto done;
        }
    }
    if (out->out.buf == NULL && out->out.cap > 0u) {
        err = LV_E_INTERNAL;
        reason = LV_REASON_INTERNAL;
        flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        detail = "out buffer is NULL with non-zero capacity";
        goto done;
    }
    if (out->out.cap < enc.len) {
        bridge_py_note_stat(s, &s->stat_writeback_short);
        bridge_result_clear(out);
        out->out.len = enc.len;
        out->status = LV_E_ARENA_FULL;
        out->reason = LV_REASON_CAPACITY;
        out->flags = (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN;
        bridge_diag_fill(s, &out->diag, LV_E_ARENA_FULL, LV_REASON_CAPACITY,
                         (uint32_t)LV_DIAG_FLAG_EFFECT_UNKNOWN,
                         (uint32_t)LV_BUDGET_NONE, PY_COMPONENT, PY_COMP_VERSION,
                         "writeback buffer is too small; no bytes written");
        err = LV_E_ARENA_FULL;
        goto done_keep_out;
    }
    if (enc.len > 0u) {
        memcpy(out->out.buf, enc.buf, enc.len);
    }
    out->out.len = enc.len;
    out->status = LV_OK;
    out->reason = LV_REASON_NONE;
    out->flags = 0u;
    bridge_diag_fill(s, &out->diag, LV_OK, LV_REASON_NONE, 0u,
                     (uint32_t)LV_BUDGET_NONE, PY_COMPONENT, PY_COMP_VERSION,
                     NULL);
    err = LV_OK;
    goto done_keep_out;

done:
    bridge_trace_end(&trace);
    bridge_py_result_fail(s, out, err, reason, flags, budget_kind, detail);
done_keep_out:
    free(enc.buf);
    Py_XDECREF(res);
    Py_XDECREF(fn);
    Py_XDECREF(keep);
    Py_XDECREF(args_tuple);
    PyErr_Clear();
    PyGILState_Release(gs);
    return err;
}

/* Raw invoke entry for the Python bridge session. */
lv_err bridge_py_session_invoke(void *ctx, const lv_bridge_call *call,
                                lv_bridge_result *out)
{
    bridge_session *s = (bridge_session *)ctx;
    lv_handle hs[LVMPS_BRIDGE_VALUE_MAX_HANDLES];
    bridge_held held[LVMPS_BRIDGE_MAX_HELD];
    lv_diag diag;
    uint32_t hn = 0u;
    lv_err err;
    lv_err rel;

    if (s == NULL || s->magic != LVMPS_BRIDGE_SESSION_MAGIC ||
        s->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
        return bridge_result_fail(NULL, out, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                  0u, (uint32_t)LV_BUDGET_NONE, PY_COMPONENT,
                                  "Python bridge context is invalid");
    }
    if (out == NULL) {
        return LV_E_INTERNAL;
    }
    bridge_result_clear(out);
    lvmps_diag_clear(&diag);
    err = bridge_call_validate_shape(call, true, &diag);
    if (err != LV_OK) {
        return bridge_result_fail(s, out, err, diag.reason, diag.flags,
                                  diag.budget_kind, PY_COMPONENT, diag.detail);
    }
    err = bridge_call_validate_args(call, hs, &hn, &diag);
    if (err != LV_OK) {
        return bridge_result_fail(s, out, err, diag.reason, diag.flags,
                                  diag.budget_kind, PY_COMPONENT, diag.detail);
    }
    err = bridge_session_enter_call(s);
    if (err != LV_OK) {
        return bridge_result_fail(s, out, err, bridge_reason_for_err(err), 0u,
                                  (uint32_t)LV_BUDGET_NONE, PY_COMPONENT,
                                  "python bridge session is not active");
    }
    err = bridge_account_hold_many(s, hs, hn, held);
    if (err != LV_OK) {
        bridge_session_end_call(s);
        return bridge_result_fail(s, out, LV_E_POOL_FULL, LV_REASON_CAPACITY,
                                  0u, (uint32_t)LV_BUDGET_NONE, PY_COMPONENT,
                                  "handle account is full or saturated");
    }
    err = bridge_py_execute(s, call, out, held, hn);
    rel = bridge_held_release_all(s, held, hn, &diag);
    bridge_session_end_call(s);
    if (rel != LV_OK && err == LV_OK) {
        return bridge_result_fail(s, out, LV_E_INTERNAL, LV_REASON_INTERNAL,
                                  0u, (uint32_t)LV_BUDGET_NONE, PY_COMPONENT,
                                  "handle account rollback failed");
    }
    if (err != LV_OK) {
        /* Execute-path failures (exception/budget/writeback/encode/handle)
         * are reported through bridge_py_result_fail, not bridge_result_fail;
         * count them once here. */
        bridge_session_note_failure(s);
    }
    return err;
}

/* --------------------------------------------------- shared plugin helpers */

void bridge_py_exc_detail(char *out, size_t cap)
{
    if (out == NULL || cap == 0u) {
        return;
    }
    bridge_py_exc_summary(out, cap);
}

void bridge_py_call_with_budget(PyObject *callable, PyObject *args,
                                uint64_t max_steps, uint32_t max_depth,
                                uint32_t timeout_ms,
                                bridge_py_call_result *out)
{
    bridge_trace_guard g;
    PyObject *res;
    PyObject *empty = NULL;

    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (callable == NULL) {
        out->raised = 1;
        (void)snprintf(out->detail, sizeof(out->detail),
                       "RuntimeError: callable is NULL");
        return;
    }
    if (args == NULL) {
        empty = PyTuple_New(0);
        if (empty == NULL) {
            PyErr_Clear();
            out->raised = 1;
            (void)snprintf(out->detail, sizeof(out->detail),
                           "MemoryError: cannot allocate empty call tuple");
            return;
        }
        args = empty;
    }
    bridge_trace_begin(&g, max_steps, max_depth, timeout_ms);
    res = PyObject_Call(callable, args, NULL);
    if (g.ctx.exceeded != 0u) {
        if (res != NULL) {
            Py_DECREF(res);
        }
        PyErr_Clear();
        out->budget_kind = (int)g.ctx.exceeded;
        bridge_trace_end(&g);
        Py_XDECREF(empty);
        (void)snprintf(out->detail, sizeof(out->detail), "%s",
                       out->budget_kind == 1 ? "bridge step budget exceeded"
                       : out->budget_kind == 2 ? "bridge depth budget exceeded"
                                               : "bridge time budget exceeded");
        return;
    }
    bridge_trace_end(&g);
    Py_XDECREF(empty);
    if (res == NULL) {
        out->raised = 1;
        bridge_py_exc_summary(out->detail, sizeof(out->detail));
        return;
    }
    out->value = res;
}

PyObject *bridge_py_value_to_obj(lv_bytes_in encoded)
{
    bridge_value_reader rd;
    PyObject *obj;

    bridge_value_reader_init(&rd, encoded);
    obj = bridge_py_reader_to_obj(&rd, 0u);
    if (obj == NULL) {
        PyErr_Clear();
    }
    return obj;
}

void bridge_py_encode_obj(PyObject *obj, bridge_py_encoded *out)
{
    bridge_py_encoder enc;

    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    memset(&enc, 0, sizeof(enc));
    enc.err = LV_OK;
    bridge_py_obj_to_enc(&enc, obj, 0u);
    out->err = enc.err;
    out->reason = enc.reason;
    if (enc.detail != NULL) {
        (void)snprintf(out->detail, sizeof(out->detail), "%s", enc.detail);
    }
    if (enc.err == LV_OK) {
        out->buf = enc.buf;
        out->len = enc.len;
        out->handle_n = enc.handle_n;
        if (enc.handle_n > 0u) {
            memcpy(out->handles, enc.handles,
                   (size_t)enc.handle_n * sizeof(lv_handle));
        }
    } else {
        free(enc.buf);
    }
}

void bridge_py_encoded_clear(bridge_py_encoded *out)
{
    if (out == NULL) {
        return;
    }
    free(out->buf);
    memset(out, 0, sizeof(*out));
}

PyObject *bridge_py_handle_obj(const lv_handle *h)
{
    return bridge_py_make_handle(h);
}

/* ------------------------------------------------------- session lifecycle */

lv_err bridge_py_session_init(void *ctx)
{
    bridge_session *s = (bridge_session *)ctx;
    uint32_t prev;
    lv_err err;
    lv_diag diag;

    if (s == NULL || s->magic != LVMPS_BRIDGE_SESSION_MAGIC ||
        s->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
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
    prev = s->state;
    s->state = (uint32_t)BRIDGE_SESSION_FINALIZING; /* init in progress */
    (void)pthread_mutex_unlock(&s->lock);

    lvmps_diag_clear(&diag);
    err = bridge_py_runtime_acquire(&diag);
    if (pthread_mutex_lock(&s->lock) == 0) {
        s->state = err == LV_OK ? (uint32_t)BRIDGE_SESSION_ACTIVE : prev;
        (void)pthread_mutex_unlock(&s->lock);
    }
    return err;
}

lv_err bridge_py_session_fini(void *ctx)
{
    bridge_session *s = (bridge_session *)ctx;
    lv_err err;
    lv_diag diag;

    if (s == NULL || s->magic != LVMPS_BRIDGE_SESSION_MAGIC ||
        s->language != (uint32_t)LV_BRIDGE_LANGUAGE_PYTHON) {
        return LV_E_INTERNAL;
    }
    if (pthread_mutex_lock(&s->lock) != 0) {
        return LV_E_INTERNAL;
    }
    if (s->state == (uint32_t)BRIDGE_SESSION_NEW ||
        s->state == (uint32_t)BRIDGE_SESSION_FINISHED) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_OK;
    }
    if (s->state == (uint32_t)BRIDGE_SESSION_FINALIZING) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_DRAINING;
    }
    if (s->inflight != 0u) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_DRAINING;
    }
    if (s->active_plugins != 0u || s->outstanding != 0u) {
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_NOT_READY;
    }
    s->state = (uint32_t)BRIDGE_SESSION_FINALIZING;
    (void)pthread_mutex_unlock(&s->lock);

    /* All plugins are inactive (unloaded); drop their C records before the
     * interpreter goes away. A bug here would mean active plugins survived,
     * so refuse and restore the session instead of leaking silently. */
    if (bridge_py_plugins_active(s) != 0u) {
        (void)pthread_mutex_lock(&s->lock);
        s->state = (uint32_t)BRIDGE_SESSION_ACTIVE;
        (void)pthread_mutex_unlock(&s->lock);
        return LV_E_DRAINING;
    }
    bridge_py_plugins_release_all(s);

    lvmps_diag_clear(&diag);
    err = bridge_py_runtime_release(&diag);
    if (pthread_mutex_lock(&s->lock) == 0) {
        if (err == LV_E_OWNER_MISMATCH) {
            s->state = (uint32_t)BRIDGE_SESSION_ACTIVE; /* retry on owner */
        } else if (err == LV_E_NOT_READY) {
            s->state = (uint32_t)BRIDGE_SESSION_ACTIVE;
        } else {
            s->state = (uint32_t)BRIDGE_SESSION_FINISHED;
        }
        (void)pthread_mutex_unlock(&s->lock);
    }
    return err;
}

const lv_bridge_ops *lvmps_bridge_v1(void)
{
    return bridge_default_ops((uint32_t)LV_BRIDGE_LANGUAGE_PYTHON);
}

lv_err lvmps_bridge_python_session_open(lv_bridge_ops **out_ops)
{
    return bridge_session_open((uint32_t)LV_BRIDGE_LANGUAGE_PYTHON, out_ops);
}

lv_err lvmps_bridge_python_session_close(lv_bridge_ops *ops)
{
    return bridge_session_close(ops);
}

uint32_t lvmps_bridge_python_interpreter_owned(void)
{
    return bridge_py_runtime_owned() ? 1u : 0u;
}

uint32_t lvmps_bridge_python_sessions(void)
{
    return bridge_py_runtime_sessions();
}

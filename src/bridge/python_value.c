/* CPython main-interpreter sessions for value plugins. No borrowed references
 * cross GIL boundaries. A session pin spans import, calls and finalization. */
#define PY_SSIZE_T_CLEAN
#include "runtime/loader.h"
#include <Python.h>
#include <pthread.h>
#include <string.h>
static pthread_mutex_t guard = PTHREAD_MUTEX_INITIALIZER;
static PyThreadState *owned;
static pthread_t owner;
static unsigned sessions;
static bool stopping;
static lv_err pin(void) {
  pthread_mutex_lock(&guard);
  lv_err rc = LV_OK;
  if (stopping || sessions == UINT_MAX)
    rc = E_NOT_READY;
  else {
    if (!Py_IsInitialized()) {
      Py_Initialize();
      owner = pthread_self();
      owned = PyEval_SaveThread();
    }
    ++sessions;
  }
  pthread_mutex_unlock(&guard);
  return rc;
}
static void unpin(void) {
  pthread_mutex_lock(&guard);
  --sessions;
  pthread_mutex_unlock(&guard);
}
lv_err lv_runtime_python_shutdown(void) {
  pthread_mutex_lock(&guard);
  if (stopping || sessions) {
    pthread_mutex_unlock(&guard);
    return E_NOT_READY;
  }
  if (!owned) {
    pthread_mutex_unlock(&guard);
    return LV_OK;
  }
  if (!pthread_equal(owner, pthread_self())) {
    pthread_mutex_unlock(&guard);
    return E_OWNER_MISMATCH;
  }
  stopping = true;
  pthread_mutex_unlock(&guard);
  PyEval_RestoreThread(owned);
  int status = Py_FinalizeEx();
  pthread_mutex_lock(&guard);
  owned = NULL;
  stopping = false;
  pthread_mutex_unlock(&guard);
  return status == 0 ? LV_OK : E_INTERNAL;
}
static PyObject *to_bytes(const lv_value *v) {
  return PyBytes_FromStringAndSize((const char *)v->bytes, (Py_ssize_t)v->len);
}
static bool from_bytes(PyObject *o, lv_value *v) {
  if (!PyBytes_CheckExact(o) || PyBytes_GET_SIZE(o) > LV_VALUE_MAX)
    return false;
  v->len = (size_t)PyBytes_GET_SIZE(o);
  memcpy(v->bytes, PyBytes_AS_STRING(o), v->len);
  return true;
}
static lv_err accept_state(void *instance, const lv_value *state) {
  PyGILState_STATE gil = PyGILState_Ensure();
  PyObject *v = to_bytes(state),
           *r = v ? PyObject_CallMethod(instance, "accept", "(O)", v) : NULL;
  lv_err e = !r ? E_INTERNAL : r == Py_True ? LV_OK : E_TYPE_MISMATCH;
  Py_XDECREF(r);
  Py_XDECREF(v);
  PyErr_Clear();
  PyGILState_Release(gil);
  return e;
}
static lv_err apply(void *instance, uint32_t op, const lv_value *input,
                    const lv_value *state, const lv_value *dep,
                    lv_result *out) {
  PyGILState_STATE gil = PyGILState_Ensure();
  PyObject *r = PyObject_CallMethod(instance, "apply", "Iy#y#y#", (unsigned)op,
                                    input->bytes, (Py_ssize_t)input->len,
                                    state->bytes, (Py_ssize_t)state->len,
                                    dep->bytes, (Py_ssize_t)dep->len);
  lv_err e = r ? E_TYPE_MISMATCH : E_INTERNAL;
  if (r && PyTuple_CheckExact(r) && PyTuple_GET_SIZE(r) == 2 &&
      from_bytes(PyTuple_GET_ITEM(r, 0), &out->output) &&
      from_bytes(PyTuple_GET_ITEM(r, 1), &out->next))
    e = LV_OK;
  Py_XDECREF(r);
  PyErr_Clear();
  PyGILState_Release(gil);
  return e;
}
static lv_err fini(void *instance) {
  PyGILState_STATE gil = PyGILState_Ensure();
  PyObject *r = PyObject_CallMethod(instance, "fini", NULL);
  bool ok = r == Py_True;
  Py_XDECREF(r);
  if (ok)
    Py_DECREF((PyObject *)instance);
  PyErr_Clear();
  PyGILState_Release(gil);
  if (ok)
    unpin();
  return ok ? LV_OK : E_INTERNAL;
}
static const lv_value_plugin adapter = {
    .abi = LV_VALUE_ABI, .apply = apply, .accept = accept_state, .fini = fini};
static PyObject *contract(const lv_definition *d) {
  PyObject *methods = PyTuple_New(d->count);
  if (!methods)
    return NULL;
  for (unsigned i = 0; i < d->count; i++) {
    const lv_method *m = &d->methods[i];
    PyObject *x = Py_BuildValue("(ssIIO)", m->name, m->target, m->max_in,
                                m->max_out, m->mutates ? Py_True : Py_False);
    if (!x) {
      Py_DECREF(methods);
      return NULL;
    }
    PyTuple_SET_ITEM(methods, i, x);
  }
  return Py_BuildValue("(IsIIIKN)", LV_VALUE_ABI, d->id, d->major, d->minor,
                       d->codec, (unsigned long long)d->semantics, methods);
}
static bool callable(PyObject *obj, const char *name) {
  PyObject *fn = PyObject_GetAttrString(obj, name);
  bool ok = fn && PyCallable_Check(fn);
  Py_XDECREF(fn);
  return ok;
}
lv_err lv_python_load(const lv_definition *d, const char *path,
                      lv_loaded *out) {
  lv_err e = pin();
  if (e != LV_OK)
    return e;
  PyGILState_STATE gil = PyGILState_Ensure();
  /* Read the chosen source, not a timestamp-matched bytecode cache. */
  FILE *fp = fopen(path, "rb");
  PyObject *module = PyModule_New("lv_mps_plugin");
  PyObject *ns = module ? PyModule_GetDict(module) : NULL;
  PyObject *exec =
      fp && ns ? PyRun_File(fp, path, Py_file_input, ns, ns) : NULL;
  if (fp)
    fclose(fp);
  PyObject *cls = exec ? PyObject_GetAttrString(module, "Plugin") : NULL;
  PyObject *actual = cls ? PyObject_CallMethod(cls, "definition", NULL) : NULL;
  PyObject *expected = actual ? contract(d) : NULL;
  e = exec ? E_TYPE_MISMATCH : E_NOT_READY;
  if (expected && PyObject_RichCompareBool(actual, expected, Py_EQ) == 1 &&
      callable(cls, "fini") && callable(cls, "accept") &&
      callable(cls, "apply")) {
    out->object = PyObject_CallNoArgs(cls);
    if (out->object) {
      out->opened = true;
      out->ops = &adapter;
      e = LV_OK;
    } else
      e = E_INTERNAL;
  }
  Py_XDECREF(expected);
  Py_XDECREF(actual);
  Py_XDECREF(cls);
  Py_XDECREF(exec);
  Py_XDECREF(module);
  PyErr_Clear();
  PyGILState_Release(gil);
  if (e != LV_OK)
    unpin();
  return e;
}

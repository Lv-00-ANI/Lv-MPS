/* lv-MPS v1.11 M7: internal CPython helper surface shared by bridge_python.c
 * and bridge_python_plugin.c. Not a public ABI. ASCII-only. */
#ifndef LVMPS_INTERNAL_BRIDGE_PYTHON_INTERNAL_H
#define LVMPS_INTERNAL_BRIDGE_PYTHON_INTERNAL_H

#include "internal/bridge/bridge_internal.h"

#define PY_SSIZE_T_CLEAN
#include <Python.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct bridge_py_call_result {
    PyObject *value;      /* new ref on success; NULL otherwise */
    int raised;           /* Python exception raised */
    int budget_kind;      /* 0 none, 1 steps, 2 depth, 3 time */
    char detail[240];
} bridge_py_call_result;

typedef struct bridge_py_encoded {
    uint8_t *buf;
    size_t len;
    lv_handle handles[LVMPS_BRIDGE_VALUE_MAX_HANDLES];
    uint32_t handle_n;
    lv_err err;
    lv_reason reason;
    char detail[240];
} bridge_py_encoded;

/* Call callable(*args) under an optional trace budget. args is a tuple or
 * NULL (no arguments); output is new-ref value or failure details. */
void bridge_py_call_with_budget(PyObject *callable, PyObject *args,
                                uint64_t max_steps, uint32_t max_depth,
                                uint32_t timeout_ms,
                                bridge_py_call_result *out);

/* Capture and clear the current Python exception. */
void bridge_py_exc_detail(char *out, size_t cap);

/* Convert one canonical encoded value to a Python object (new ref). The input
 * should have been validated by the caller; NULL on conversion error. */
PyObject *bridge_py_value_to_obj(lv_bytes_in encoded);

/* Encode a Python object as one canonical bridge value (malloc buffer; caller
 * frees with bridge_py_encoded_clear). err != LV_OK on failure. */
void bridge_py_encode_obj(PyObject *obj, bridge_py_encoded *out);
void bridge_py_encoded_clear(bridge_py_encoded *out);

/* Value-only Handle object for an identity; NULL on error (GIL required). */
PyObject *bridge_py_handle_obj(const lv_handle *h);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_BRIDGE_PYTHON_INTERNAL_H */

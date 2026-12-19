/* lv-MPS v1.11 M7: internal state shared by the Python plugin lifecycle
 * (bridge_python_plugin.c) and its slow-path role adapters
 * (bridge_python_roles.c). Not a public ABI. ASCII-only. */
#ifndef LVMPS_INTERNAL_BRIDGE_PLUGIN_INTERNAL_H
#define LVMPS_INTERNAL_BRIDGE_PLUGIN_INTERNAL_H

#include "internal/bridge/bridge_internal.h"
#include "internal/bridge/bridge_python_internal.h"
#include "internal/bridge/bridge_service.h"

#include <lvmps/kernel/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_BRIDGE_PLUGIN_MAGIC 0x42504C47u /* "BPLG" */
#define LVMPS_BRIDGE_PLUGIN_ID_MAX 128u
#define LVMPS_BRIDGE_PLUGIN_MAX_ACTIVE 64u
#define LVMPS_BRIDGE_PLUGIN_MAX_TOTAL 1024u
#define LVMPS_BRIDGE_PLUGIN_MAX_DEPS 32u
#define LVMPS_BRIDGE_PLUGIN_DETAIL_MAX 240u

struct lv_bridge_python_plugin {
    uint32_t magic;
    uint32_t role;
    pthread_mutex_t lock;
    uint32_t state; /* lv_plugin_state */
    uint32_t inflight;
    uint32_t draining;
    uint32_t unload_attempts;
    bridge_session *session;
    PyObject *instance;
    PyObject *module;
    char plugin_id[LVMPS_BRIDGE_PLUGIN_ID_MAX];
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t timeout_ms;
    lv_cell_id cell;
    /* checker role metadata */
    lv_checker_ops checker_ops;
    lv_checker_budget checker_budget;
    lv_checker_dep checker_deps[LVMPS_BRIDGE_PLUGIN_MAX_DEPS];
    char checker_dep_ids[LVMPS_BRIDGE_PLUGIN_MAX_DEPS][LVMPS_BRIDGE_PLUGIN_ID_MAX];
    char checker_id[LVMPS_BRIDGE_PLUGIN_ID_MAX];
    uint64_t checker_id_hash;
    uint64_t checker_type_id;
    uint64_t checker_type_version;
    uint64_t checker_content_hash;
    uint32_t checker_version;
    uint32_t checker_dep_count;
    /* auth role metadata */
    lv_auth_ops auth_ops;
    char auth_provider_id[LVMPS_BRIDGE_PLUGIN_ID_MAX];
    uint64_t auth_provider_hash;
    uint32_t auth_version;
    /* disposal role metadata */
    lv_disposal_ops disposal_ops;
    uint32_t disposal_categories;
    uint32_t disposal_max_retries;
    uint32_t disposal_version;
    /* endpoint for handover */
    lv_bridge_endpoint_ops endpoint;
    struct lv_bridge_python_plugin *next;
};

typedef struct lv_bridge_python_plugin bridge_py_plugin;

/* Pin/unpin an instance for one callback. pin validates state/draining and
 * increments inflight; unpin decrements. No session/plugin lock is held after
 * pin returns, so Python code runs outside locks. */
lv_err bridge_py_plugin_pin(bridge_py_plugin *plugin, lv_diag *diag);
lv_err bridge_py_plugin_pin_ex(bridge_py_plugin *plugin, lv_diag *diag,
                               bool allow_draining);
void bridge_py_plugin_unpin(bridge_py_plugin *plugin);

/* Fail-closed diagnostic helper for plugin methods (diag optional). */
lv_err bridge_py_plugin_fail(bridge_py_plugin *plugin, lv_diag *diag,
                             lv_err err, lv_reason reason, uint32_t flags,
                             uint32_t budget_kind, const char *detail);

/* Effective timeout: the smaller non-zero of call/plugin budgets (0 = none). */
uint32_t bridge_py_timeout_effective(uint32_t call_ms, uint32_t plugin_ms);

/* Counter helper used by roles (session statistics under the short lock). */
void bridge_py_plugin_note_timeout(bridge_py_plugin *plugin);
void bridge_py_plugin_note_budget(bridge_py_plugin *plugin);
void bridge_py_plugin_note_exception(bridge_py_plugin *plugin);
void bridge_py_plugin_note_handle_stale(bridge_py_plugin *plugin);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_BRIDGE_PLUGIN_INTERNAL_H */

/* lv-MPS v1.11 M7: internal bridge headers (implementation only).
 *
 * Not a public ABI: tests and the future kplug.bridge/kplug.bridge_python
 * wrappers use bridge_service.h; nothing outside the bridge implementation
 * should include this file.
 *
 * Layout of the bridge subsystem:
 *   bridge_core.c       sessions, handle-identity accounting, C identity bridge,
 *                       call validation, diagnostics, stats, session registry
 *   bridge_value.c      canonical bridge value codec (pure C, no CPython)
 *   bridge_python.c     single CPython interpreter lifecycle, GIL, entry call,
 *                       value/handle conversion, exception/timeout mapping
 *   bridge_python_plugin.c  Python user-plugin instances and slow-path
 *                       checker/auth/disposal adapters, state export/import
 *   bridge_handover.c   bridge-level C<->Python replacement helper
 *
 * ASCII-only by contract (checked by scripts/check-ascii.sh).
 */
#ifndef LVMPS_INTERNAL_BRIDGE_INTERNAL_H
#define LVMPS_INTERNAL_BRIDGE_INTERNAL_H

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fixed_point.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/plugin/plugin.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_BRIDGE_COMPONENT "kplug.bridge"
#define LVMPS_BRIDGE_PY_COMPONENT "kplug.bridge_python"
#define LVMPS_BRIDGE_COMPONENT_VERSION 1u
#define LVMPS_BRIDGE_PY_COMPONENT_VERSION 1u

/* ------------------------------------------------------ bridge value codec */

/* Canonical value codec v1. Kinds 0..6 are exactly lv_value_kind; kind 7 is
 * the bridge codec's STRING extension (UTF-8, distinct from BYTES). See
 * bridge_value.c for the wire format. */
#define LVMPS_BRIDGE_VALUE_CODEC_VERSION LVMPS_CODEC_VERSION
#define LVMPS_BRIDGE_VALUE_STRING 7u
#define LVMPS_BRIDGE_VALUE_MAX_BYTES (4u * 1024u * 1024u)
#define LVMPS_BRIDGE_VALUE_MAX_DEPTH 32u
#define LVMPS_BRIDGE_VALUE_MAX_ITEMS 4096u
#define LVMPS_BRIDGE_VALUE_MAX_MAP_KEYS 1024u
#define LVMPS_BRIDGE_VALUE_MAX_NODES 16384u
#define LVMPS_BRIDGE_VALUE_MAX_HANDLES 256u
#define LVMPS_BRIDGE_VALUE_HEADER_BYTES 1u
#define LVMPS_BRIDGE_HANDLE_WIRE_BYTES 48u

typedef struct bridge_value_reader {
    const uint8_t *data;
    size_t len;
    size_t off;
    uint32_t nodes;
} bridge_value_reader;

typedef struct bridge_value_head {
    uint32_t kind;
    int64_t i64;
    bool b;
    lv_handle handle;
    const uint8_t *bytes; /* BYTES/STRING payload, borrowed from input */
    size_t len;
    uint32_t count;       /* LIST/MAP element count */
} bridge_value_head;

void bridge_value_reader_init(bridge_value_reader *r, lv_bytes_in in);
lv_err bridge_value_reader_next(bridge_value_reader *r, uint32_t depth,
                                bridge_value_head *out);
lv_err bridge_value_validate(lv_bytes_in encoded, uint32_t *out_handles,
                             lv_diag *diag);
lv_err bridge_value_collect_handles(lv_bytes_in encoded, lv_handle *out,
                                    uint32_t cap, uint32_t *count,
                                    lv_diag *diag);

/* --------------------------------------------------------- handle identity */

bool bridge_handle_is_zero(const lv_handle *h);
bool bridge_handle_valid(const lv_handle *h);
bool bridge_handle_equal(const lv_handle *a, const lv_handle *b);

typedef struct bridge_handle_entry {
    lv_handle handle;
    uint32_t count;
} bridge_handle_entry;

#define LVMPS_BRIDGE_MAX_ACCOUNT_ENTRIES 1024u
#define LVMPS_BRIDGE_MAX_HELD 256u

typedef struct bridge_held {
    lv_handle handle;
    uint32_t used; /* transferred-out marker during commit */
} bridge_held;

/* ------------------------------------------------------------- sessions */

enum bridge_session_state {
    BRIDGE_SESSION_NEW = 0,
    BRIDGE_SESSION_ACTIVE = 1,
    BRIDGE_SESSION_FINALIZING = 2,
    BRIDGE_SESSION_FINISHED = 3
};

#define LVMPS_BRIDGE_SESSION_MAGIC 0x42524944u /* "BRID" */
#define LVMPS_BRIDGE_DIAG_RING 8u
#define LVMPS_BRIDGE_DIAG_DETAIL_MAX 240u

typedef struct bridge_session {
    uint32_t magic;
    uint32_t language; /* lv_bridge_language */
    lv_bridge_ops ops; /* embedded ops copy (dynamic sessions) or mirror */
    pthread_mutex_t lock;
    uint32_t state; /* bridge_session_state, guarded by lock */
    uint32_t inflight;
    uint32_t active_plugins;
    uint32_t total_plugins;
    void *plugin_list; /* bridge_py_plugin*, owned by plugin module */
    /* handle-identity account: (language, full handle identity) -> count */
    pthread_mutex_t acct_lock;
    bridge_handle_entry account[LVMPS_BRIDGE_MAX_ACCOUNT_ENTRIES];
    uint32_t account_used;
    uint64_t outstanding;
    uint64_t inbound_total;
    uint64_t outbound_total;
    uint64_t account_rejections;
    /* diagnostics ring (borrowed pointers returned in lv_diag.detail) */
    pthread_mutex_t diag_lock;
    char diag_ring[LVMPS_BRIDGE_DIAG_RING][LVMPS_BRIDGE_DIAG_DETAIL_MAX];
    uint32_t diag_next;
    /* statistics */
    uint64_t stat_calls;
    uint64_t stat_failures;
    uint64_t stat_writeback_short;
    uint64_t stat_handle_stale;
    uint64_t stat_exceptions;
    uint64_t stat_timeouts;
    uint64_t stat_budget_exceeded;
    uint64_t stat_python_calls;
    uint32_t reserved;
} bridge_session;

bridge_session *bridge_session_from_ops(const lv_bridge_ops *ops);
lv_err bridge_session_open(uint32_t language, lv_bridge_ops **out_ops);
lv_err bridge_session_close(lv_bridge_ops *ops);
void bridge_session_begin_call(bridge_session *s, int *ok);
void bridge_session_end_call(bridge_session *s);
lv_err bridge_session_enter_call(bridge_session *s); /* E_NOT_READY if not ACTIVE */
void bridge_session_note_failure(bridge_session *s);
void bridge_session_note_writeback_short(bridge_session *s);

/* diagnostics: copy detail into a ring slot; returns pointer valid until the
 * ring wraps. All diag writes hold session->lock. */
const char *bridge_session_detail(bridge_session *s, const char *detail);
lv_diag *bridge_diag_fill(bridge_session *s, lv_diag *diag, lv_err err,
                          lv_reason reason, uint32_t flags, uint32_t budget_kind,
                          const char *component, uint32_t component_version,
                          const char *detail);
void bridge_result_clear(lv_bridge_result *out);
lv_err bridge_result_fail(bridge_session *s, lv_bridge_result *out, lv_err err,
                          lv_reason reason, uint32_t flags,
                          uint32_t budget_kind, const char *component,
                          const char *detail);
lv_err bridge_fail_diag(bridge_session *s, lv_diag *diag, lv_err err,
                        lv_reason reason, const char *component,
                        const char *detail);
bool bridge_err_closed(lv_err err);
lv_err bridge_err_normalize(lv_err err);
lv_reason bridge_reason_for_err(lv_err err);
bool bridge_reason_valid(lv_reason reason);
bool bridge_mode_valid(uint32_t mode);

/* handle account operations (thread safe; no external code called under lock) */
lv_err bridge_account_add(bridge_session *s, const lv_handle *h, uint32_t n);
lv_err bridge_account_remove(bridge_session *s, const lv_handle *h, uint32_t n);
uint32_t bridge_account_get(bridge_session *s, const lv_handle *h);
lv_err bridge_account_hold_many(bridge_session *s, const lv_handle *hs,
                                uint32_t n, bridge_held *held);
lv_err bridge_account_release_held(bridge_session *s, bridge_held *held,
                                   uint32_t n);

/* C identity bridge entry (fast path; no CPython). */
const lv_bridge_ops *bridge_c_identity_ops_internal(void);

/* Language-specific session entry points wired into lv_bridge_ops by core. */
lv_err bridge_py_session_init(void *ctx);
lv_err bridge_py_session_invoke(void *ctx, const lv_bridge_call *call,
                                lv_bridge_result *out);
lv_err bridge_py_session_fini(void *ctx);
lv_err bridge_c_session_init(void *ctx);
lv_err bridge_c_session_invoke(void *ctx, const lv_bridge_call *call,
                               lv_bridge_result *out);
lv_err bridge_c_session_fini(void *ctx);

/* Default (static) session ops for one language (1=C, 2=PYTHON). */
const lv_bridge_ops *bridge_default_ops(uint32_t language);

void bridge_session_struct_init(bridge_session *s, uint32_t language);

/* Held-handle helpers shared by the C and Python invokers. */
lv_err bridge_held_validate_output(const bridge_held *held, uint32_t held_n,
                                   const lv_handle *out, uint32_t out_n,
                                   uint8_t *used, lv_diag *diag);
lv_err bridge_held_release_all(bridge_session *s, const bridge_held *held,
                               uint32_t held_n, lv_diag *diag);

/* Common call request validation (struct fields only; not args bytes). */
lv_err bridge_call_validate_shape(const lv_bridge_call *call, bool python,
                                  lv_diag *diag);
lv_err bridge_call_validate_args(const lv_bridge_call *call, lv_handle *hs,
                                 uint32_t *out_n, lv_diag *diag);

/* Python runtime hooks implemented in bridge_python.c. */
typedef struct bridge_py_runtime_stats {
    uint64_t calls;
    uint64_t exceptions;
    uint64_t timeouts;
    uint64_t budget_exceeded;
} bridge_py_runtime_stats;

lv_err bridge_py_runtime_acquire(lv_diag *diag);
lv_err bridge_py_runtime_release(lv_diag *diag);
bool bridge_py_runtime_owned(void);
uint32_t bridge_py_runtime_sessions(void);
lv_err bridge_py_invoke(bridge_session *s, const lv_bridge_call *call,
                        lv_bridge_result *out);
void bridge_py_runtime_stats_read(bridge_py_runtime_stats *out);

/* Python plugin module hooks (bridge_python_plugin.c). */
void bridge_py_plugins_release_all(bridge_session *s);
uint32_t bridge_py_plugins_active(const bridge_session *s);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_BRIDGE_INTERNAL_H */
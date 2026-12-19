/* lv-MPS v1.11 M7: bridge service surface (kernel-plugin integration).
 *
 * This header is NOT part of include/lvmps/ (public ABI is frozen at M7 as
 * bridge.h + plugin/ headers). It declares the M7 service surface consumed by the
 * future kplug.bridge / kplug.bridge_python wrappers, tests and independent
 * probes, and by the bridge-level replacement helper. Every structure is
 * plain C with fixed sizes; no kernel-internal pointer is handed to Python.
 *
 * Public bridge entry:
 *   lvmps_bridge_v1()            Python bridge (language=PYTHON, path=SLOW)
 *   lvmps_bridge_c_identity_v1() C identity bridge (language=C, path=FAST)
 * A bridge instance is initialized with ops->init(ops->ctx), used with
 * ops->invoke(ops->ctx, ...), and detached with ops->fini(ops->ctx).
 *
 * Invoke conventions (raw bridge call; codec_version=LVMPS_CODEC_VERSION):
 *   entry = "call:<source>:<dotted-callable>"
 *     <source> is a module name (imported through sys.path) or a .py file path
 *     (loaded from source, never from a bytecode cache). <dotted-callable> is
 *     resolved with getattr chain from the module/dict and must be callable.
 *   args  = empty (len==0, args_codec==0): call with zero positional arguments;
 *           encoded value: call with exactly one positional argument (kind NONE
 *           passes Python None).
 *   out   = canonical encoding of the Python return value.
 *   Note: a Python plugin instance is NOT addressed by raw invoke; use the
 *   plugin adapter below (it carries init/call/fini state and explicit outcome).
 *   The C identity bridge entry is exactly "identity" (alias "c"); any other
 *   entry name is rejected with E_TYPE_MISMATCH / TYPE_MISMATCH. The C bridge
 *   validates the canonical value and handle identities and echoes the args
 *   bytes unchanged (FAST: no interpreter, no heap allocation).
 *
 * Value codec (see bridge_value.c): [kind:u8][payload], kinds 0..6 equal
 * lv_value_kind, kind 7 = STRING (UTF-8); INT is signed 64-bit LE; BYTES/STRING
 * are u32 LE length + bytes; HANDLE is 48 bytes of the complete lv_handle
 * identity (issuance_domain, boot_generation, pool_epoch, resource_id,
 * generation, type, mode, flags; fixed LE order, no struct layout or padding);
 * LIST is u32 count + elements; MAP is u32 count + (STRING key, value) pairs
 * with keys strictly ascending by UTF-8 bytes. Limits: 4 MiB encoded, depth 32,
 * list 4096, map 1024, nodes 16384, 256 handles per value. Trailing bytes,
 * non-canonical maps, invalid UTF-8, unknown kinds and malformed lengths are
 * rejected (E_TYPE_MISMATCH); malformed handle fields are E_STALE_HANDLE.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_BRIDGE_SERVICE_H
#define LVMPS_INTERNAL_BRIDGE_SERVICE_H

#include <lvmps/abi.h>
#include <lvmps/bridge.h>
#include <lvmps/common.h>
#include <lvmps/plugin/auth.h>
#include <lvmps/plugin/checker.h>
#include <lvmps/plugin/disposal.h>
#include <lvmps/plugin/plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_BRIDGE_SERVICE_API_VERSION 1u
#define LVMPS_BRIDGE_PYTHON_SERVICE_SYMBOL "lvmps_bridge_python_service_v1"
#define LVMPS_BRIDGE_C_IDENTITY_SYMBOL "lvmps_bridge_c_identity_v1"

/* ------------------------------------------------------------- entry points */

/* Public bridge entry used by bridge.h consumers (Python, SLOW path). */
const lv_bridge_ops *lvmps_bridge_v1(void);

/* C identity bridge (FAST path): entry is "identity" (alias "c"); validates
 * args/handles and writes the exact canonical args value to out (identity
 * semantics; no interpreter, no heap allocation). */
const lv_bridge_ops *lvmps_bridge_c_identity_v1(void);

/* Per-session bridge instances sharing the process runtime. open returns a
 * heap-allocated ops whose ctx is the session; call init/invoke/fini, then
 * close. close requires the session to be detached and plugin-free. The static
 * lvmps_bridge_v1() entry is one process-default session and is not closed. */
lv_err lvmps_bridge_python_session_open(lv_bridge_ops **out_ops);
lv_err lvmps_bridge_python_session_close(lv_bridge_ops *ops);
lv_err lvmps_bridge_c_session_open(lv_bridge_ops **out_ops);
lv_err lvmps_bridge_c_session_close(lv_bridge_ops *ops);

/* Sessions/plugins/interpreter statistics (no kernel secrets). */
typedef struct lv_bridge_stats {
    uint32_t struct_size;
    uint32_t language;
    uint32_t state;               /* bridge session state 0..3 */
    uint32_t inflight;
    uint32_t active_plugins;
    uint32_t outstanding_handles;
    uint64_t calls;
    uint64_t failures;
    uint64_t writeback_short;
    uint64_t handle_stale;
    uint64_t exceptions;
    uint64_t timeouts;
    uint64_t budget_exceeded;
    uint64_t inbound_handles;
    uint64_t outbound_handles;
    uint32_t interpreter_owned;   /* 1 if bridge called Py_Initialize */
    uint32_t interpreter_sessions;
} lv_bridge_stats;

lv_err lvmps_bridge_session_stats(const lv_bridge_ops *ops,
                                  lv_bridge_stats *out);

/* 1 if the bridge owns (and will finalize) the interpreter; 0 if borrowed or
 * not initialized. */
uint32_t lvmps_bridge_python_interpreter_owned(void);

/* Number of live Python bridge sessions (0 when no interpreter is held). */
uint32_t lvmps_bridge_python_sessions(void);

/* ----------------------------------------------------- value codec helpers */

/* Validate a canonical encoded value; *out_handles (optional) receives the
 * number of HANDLE nodes. diag optional. */
lv_err lvmps_bridge_value_validate(lv_bytes_in encoded, uint32_t *out_handles,
                                   lv_diag *diag);

/* Encode/decode helpers for C-side callers (state handover, tests). out uses
 * the lv_bytes_out convention: on ARENA_FULL nothing is written, out->len is
 * the required size. decode_bytes only accepts a top-level BYTES value. */
lv_err lvmps_bridge_value_encode_bytes(lv_bytes_in payload,
                                       lv_bytes_out *out);
lv_err lvmps_bridge_value_decode_bytes(lv_bytes_in encoded, lv_bytes_out *out);
lv_err lvmps_bridge_value_encode_int(int64_t value, lv_bytes_out *out);
lv_err lvmps_bridge_value_decode_int(lv_bytes_in encoded, int64_t *out);

/* ------------------------------------------------------ Python user plugins */

typedef struct lv_bridge_python_plugin lv_bridge_python_plugin;

enum lv_bridge_py_role {
    LV_BRIDGE_PY_ROLE_BUSINESS = 1,
    LV_BRIDGE_PY_ROLE_CHECKER = 2,
    LV_BRIDGE_PY_ROLE_AUTH = 3,
    LV_BRIDGE_PY_ROLE_DISPOSAL = 4
};

/* A Python plugin module/file declares at module level:
 *   PLUGIN_ID      str, must equal spec.plugin_id
 *   PLUGIN_VERSION int, must equal spec.plugin_version
 *   PLUGIN_ROLE    "business" | "checker" | "auth" | "disposal"
 * and a class (default "Plugin", spec.class_name overrides) with callable
 * init(env) and fini(); role methods are described below.
 *
 * spec.plugin_id_hash: 0 means compute FNV-1a 64 of plugin_id; otherwise it
 * must equal it. spec.path: .py file path (contains '/' or ends in '.py') is
 * executed from source; otherwise imported by module name. The loader is
 * trusted to bind the path/entry; the bridge validates identity consistency and
 * never guesses paths. init receives a plain dict (no internal pointers):
 *   {"api_version": 1, "plugin_id": ..., "plugin_version": ..., "role": ...,
 *    "cell": {"realm": u64, "instance": u64, "generation": u64}}
 * If init raises, fini is still called (partial-init cleanup); the load fails.
 */
typedef struct lv_bridge_python_plugin_spec {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *path;
    const char *class_name; /* NULL -> "Plugin" */
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t timeout_ms; /* default call budget; 0 = none */
    lv_cell_id cell;
    uint32_t reserved;
    uint32_t reserved2;
} lv_bridge_python_plugin_spec;

typedef struct lv_bridge_python_plugin_info {
    uint32_t struct_size;
    uint32_t state; /* lv_plugin_state: ACTIVE/UNLOADING/UNLOAD_FAILED/UNLOADED/FAILED */
    uint32_t role;  /* lv_bridge_py_role */
    uint32_t inflight;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t draining; /* 1 while handover drain is in effect */
    uint32_t reserved;
} lv_bridge_python_plugin_info;

lv_err lvmps_bridge_python_plugin_load(lv_bridge_ops *bridge,
                                       const lv_bridge_python_plugin_spec *spec,
                                       lv_bridge_python_plugin **out,
                                       lv_diag *diag);
lv_err lvmps_bridge_python_plugin_info(
    const lv_bridge_python_plugin *plugin,
    lv_bridge_python_plugin_info *out, lv_diag *diag);

/* Business call adapter: maps the public lv_user_call to the Python plugin's
 * call(request) protocol and fills the public lv_user_call_result.
 *   request = {"op": [domain, boot, seq], "caller": [realm, instance, gen],
 *              "target": Handle|None, "mode": int, "effect_kind": int,
 *              "args": decoded value or None, "args_codec": int,
 *              "timeout_ms": int, "flags": int}
 * call() must return a dict:
 *   {"outcome": "not_performed"|"performed"|"partial"|"unknown" | int(1..4),
 *    "status": int (default 0), "reason": int (default 0),
 *    "output": value (optional), "evidence": bytes (optional)}
 * Missing/invalid outcome or a non-dict result maps fail closed to UNKNOWN.
 * A Python exception or budget/timeout maps to status E_UNJUDGED, outcome
 * UNKNOWN and LV_DIAG_FLAG_EFFECT_UNKNOWN (never "not performed").
 * The plugin exposes this as call(), with the same semantics as a C direct
 * user plugin: it is invoked only after gate admission by the caller; it never
 * admits or settles operations itself.
 */
lv_err lvmps_bridge_python_plugin_call(lv_bridge_python_plugin *plugin,
                                       const lv_user_call *call,
                                       lv_user_call_result *out,
                                       lv_diag *diag);

/* Unload: in-flight calls -> E_DRAINING; fini failure leaves UNLOAD_FAILED
 * (retryable, failure not swallowed); success -> UNLOADED and the handle
 * becomes stale (E_STALE_HANDLE on reuse). */
lv_err lvmps_bridge_python_plugin_unload(lv_bridge_python_plugin *plugin,
                                         lv_diag *diag);

/* ---------------------------------------------------- slow-path role ops
 *
 * Python checkers/auth/disposal plugins are interpreter-backed and therefore
 * ALWAYS slow-path: path_class is forced to LV_*_SLOW. A plugin metadata block
 * that declares path_class="fast" is rejected (E_TYPE_MISMATCH). In a
 * strict-hot gate a slow hook is rejected (SLOW_PATH_DISALLOWED) before any
 * Python code runs; the bridge never advertises Python as fast-path.
 *
 * Checker module metadata: CHECKER = {"checker_id": str, "version": int>0,
 *   "type_id": int>0, "type_version": int>0, "content_hash": int>0,
 *   "budget": {"steps": int>0, "bytes": int>0, "depth": int>0},
 *   "dependencies": [{"checker_id": str, "min_version": int>0}, ...] (optional),
 *   "path_class": "slow" (optional; "fast" rejected)}. callable check(query).
 *   query dict: op, subject, type_id, type_version, content_hash, target,
 *   mode, facts_codec, facts (bytes), view_epoch, budget{steps,bytes,depth},
 *   flags. check() returns {"verdict": 0|1|2 or "legal"|"problem"|
 *   "undecidable", "reason": int, "status": int, "evidence": bytes optional}.
 *   Failures (exception, budget exceeded, malformed result) return
 *   UNDECIDABLE with a non-OK status; LEGAL is never produced by a failure.
 *   Steps/depth from query.budget are enforced by a trace hook; a Python
 *   checker that swallows the budget exception still fails closed.
 *
 * Auth module metadata: AUTH = {"provider_id": str, "version": int>0,
 *   "path_class": "slow" (optional)}. callable decide(query) returns
 *   {"verdict": 0|1|2, "action": 1..5 or "allow"|"deny"|"undecided"|"wait"|
 *   "rebind", "status": int, "reason": int, "policy_version": int,
 *   "evidence": bytes optional}. Optional callable observe(event). Failures
 *   fail closed (verdict UNDECIDABLE, action UNDECIDED); a non-OK status or
 *   non-LEGAL verdict never carries ALLOW.
 *
 * Disposal module metadata: DISPOSAL = {"categories": int, "max_retries":
 *   int 0..16, "version": int>0, "path_class": "slow" (optional)}. callable
 *   dispose(request) returns {"outcome": 1|2|3 or "handled"|"deferred"|
 *   "failed", "verdict": 0|1|2 (informational), "status": int, "reason": int,
 *   "evidence": bytes optional}. Failures or non-OK status map to FAILED
 *   (caller falls back to default); there is no allow/exempt/delete outcome.
 */
lv_err lvmps_bridge_python_plugin_checker_ops(lv_bridge_python_plugin *plugin,
                                              const lv_checker_ops **out,
                                              lv_diag *diag);
lv_err lvmps_bridge_python_plugin_auth_ops(lv_bridge_python_plugin *plugin,
                                           const lv_auth_ops **out,
                                           lv_diag *diag);
lv_err lvmps_bridge_python_plugin_disposal_ops(lv_bridge_python_plugin *plugin,
                                               const lv_disposal_ops **out,
                                               lv_diag *diag);

/* -------------------------------------- state export/import and handover
 *
 * Bridge-level replacement primitives (slot/lifecycle ownership stays with
 * M3; this helper only sequences prepare/drain/fence/export/import/commit/
 * abort/retire and never turns a failed abort into a claim of rollback).
 * State is a canonical bridge value (see encode helpers); Python
 * export_state() returns any supported value and import_state(value) receives
 * the decoded value. No Python address or C pointer crosses the boundary.
 */
lv_err lvmps_bridge_python_plugin_prepare(lv_bridge_python_plugin *plugin,
                                          lv_diag *diag);
lv_err lvmps_bridge_python_plugin_drain(lv_bridge_python_plugin *plugin,
                                        lv_diag *diag);
lv_err lvmps_bridge_python_plugin_abort(lv_bridge_python_plugin *plugin,
                                        lv_diag *diag);
lv_err lvmps_bridge_python_plugin_commit(lv_bridge_python_plugin *plugin,
                                         lv_diag *diag);
lv_err lvmps_bridge_python_plugin_retire(lv_bridge_python_plugin *plugin,
                                         lv_diag *diag);
lv_err lvmps_bridge_python_plugin_export_state(
    lv_bridge_python_plugin *plugin, lv_bytes_out *out, lv_diag *diag);
lv_err lvmps_bridge_python_plugin_import_state(
    lv_bridge_python_plugin *plugin, lv_bytes_in state, lv_diag *diag);

typedef struct lv_bridge_endpoint_ops {
    uint32_t struct_size;
    uint32_t api_version; /* LVMPS_BRIDGE_SERVICE_API_VERSION */
    void *ctx;
    lv_err (*prepare)(void *ctx, lv_diag *diag);
    lv_err (*drain)(void *ctx, lv_diag *diag);
    lv_err (*fence)(void *ctx, lv_diag *diag); /* optional; NULL = ok */
    lv_err (*export_state)(void *ctx, lv_bytes_out *out, lv_diag *diag);
    lv_err (*import_state)(void *ctx, lv_bytes_in state, lv_diag *diag);
    lv_err (*commit)(void *ctx, lv_diag *diag);
    lv_err (*abort)(void *ctx, lv_diag *diag);
    lv_err (*retire)(void *ctx, lv_diag *diag);
} lv_bridge_endpoint_ops;

/* Endpoint backed by a loaded Python plugin (uses the plugin's optional
 * prepare/drain/fence/commit/abort/retire methods and export_state/
 * import_state methods). The ops struct is owned by the plugin and valid until
 * unload/session close. */
lv_err lvmps_bridge_python_plugin_endpoint(lv_bridge_python_plugin *plugin,
                                           lv_bridge_endpoint_ops *out_ops);

enum lv_bridge_handover_stage {
    LV_BRIDGE_HANDOVER_PREPARE_NEW = 1,
    LV_BRIDGE_HANDOVER_PREPARE_OLD = 2,
    LV_BRIDGE_HANDOVER_DRAIN_OLD = 3,
    LV_BRIDGE_HANDOVER_EXPORT_STATE = 4,
    LV_BRIDGE_HANDOVER_IMPORT_STATE = 5,
    LV_BRIDGE_HANDOVER_FENCE = 6,
    LV_BRIDGE_HANDOVER_COMMIT = 7,
    LV_BRIDGE_HANDOVER_RETIRE_OLD = 8
};

typedef struct lv_bridge_handover_result {
    uint32_t struct_size;
    uint32_t stage;      /* last completed stage (0 none), see enum */
    uint32_t committed;  /* 1 once candidate commit succeeded */
    uint32_t rollback_ok;/* 1 if candidate/old abort both succeeded after failure */
    uint32_t retire_pending; /* committed, but old retire failed */
    uint32_t reserved;
    lv_err status;
    lv_diag diag;
    char detail[240];
} lv_bridge_handover_result;

/* Run stateful replacement: prepare(new) -> prepare(old) -> drain(old) ->
 * export(old) -> import(new) -> fence -> commit(new) -> retire(old).
 * Before commit any failure aborts the candidate and the old endpoint; if an
 * abort itself fails, rollback_ok=0 and the error is preserved (no false claim
 * of baseline recovery). After commit, a retire failure keeps committed=1 and
 * sets retire_pending=1; it is reported and not rolled back. */
lv_err lvmps_bridge_handover_run(const lv_bridge_endpoint_ops *old_ep,
                                 const lv_bridge_endpoint_ops *new_ep,
                                 lv_bridge_handover_result *out);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_BRIDGE_SERVICE_H */

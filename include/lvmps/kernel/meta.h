/* lv-MPS v1.11 public contract: minimal meta loader / user plugin host.
 *
 * Layer: kernel (kernel plugin kplug.meta_loader; user plugin ABI is
 * the lvmps/plugin headers). Maturity: M1 minimal user plugin load/inspect/unload,
 * governed target invocation and checker hook retrieval; full protocol/meta
 * assembly and lifecycle orchestration are M3.
 *
 * The meta loader is the kernel plugin that loads user plugins (C direct in
 * M1; no bridge, no exemption). It validates the user plugin ABI (entry
 * symbol, descriptor, hook-family/symbol consistency, id/hash/version),
 * creates a restricted Cell under the given parent, calls init/fini, and
 * exposes the plugin's governed call entry as a gate target callback. Loading
 * and binding are not authority: every governed effect still passes the gate
 * under the task Cell; the user plugin receives no mechanism table, no kernel
 * addresses and no internal mutable objects. Language/role/origin confer no
 * trust or permission. M1 user plugins are trusted same-process C code; no
 * untrusted isolation is claimed (M8).
 *
 * User plugin call entry (lvmps/plugin/plugin.h): the target callback returned
 * by get_target adapts lv_gate_request into lv_user_call and maps the explicit
 * lv_user_call_result outcome into lv_finish_report. The outcome is never
 * inferred from status; missing/invalid outcome maps to UNKNOWN (fail closed:
 * the gate records an UNKNOWN fault fact instead of reporting completion).
 * args/out bytes are governed by lv_bytes_in/lv_bytes_out; a short output
 * buffer is LV_E_ARENA_FULL with out.len = required, never a partial success.
 * In M1 the target call carries empty args; protocol payloads are M3.
 *
 * Error mapping:
 *   invalid arguments / bad struct_size / flags            -> LV_E_INTERNAL
 *   user ABI/symbol/hook-mask/id/version mismatch          -> LV_E_TYPE_MISMATCH
 *     (reason ABI_INCOMPATIBLE / VERSION_MISMATCH / TYPE_MISMATCH)
 *   loader table/cell capacity exhausted                   -> LV_E_POOL_FULL or
 *     LV_E_ARENA_FULL (implementation capacity reason; no partial ACTIVE record)
 *   unknown load id / unloaded plugin                      -> LV_E_STALE_HANDLE
 *   plugin has no call entry / no checker hook             -> LV_E_NOT_READY
 *   init failure -> fini still invoked; record FAILED, Cell cleaned; the
 *     original error is returned (no half-active plugin).
 *   fini failure -> record keeps failure (retryable); unload not reported as
 *     success.
 *   unload while in-flight/with live children              -> LV_E_DRAINING
 *
 * Target callback contract: get_target returns a function pointer and opaque
 * context; callers pass them to lvmps_gate_invoke (or gate target use) so the
 * user call runs only after gate admission and settlement is observed by the
 * gate. The callback itself does not admit or settle.
 *
 * M2 user type/checker plugin path (unchanged ABI): load_user a plugin with
 * LV_PLUGIN_HOOK_CHECKER, get_checker_ops(load_id), register_checker(USER)
 * via kplug.type_system (the ops carry checker_id/hash/version/budget/path
 * class/dependencies and the type_id/type_version binding), then
 * register_type(USER) binding that checker. Checkers hosted by the M2 type
 * hook must be fast (bounded; SLOW checkers are rejected at registration).
 * The returned lv_checker_ops and its check callback must stay valid for as
 * long as the checker is registered: M2 does not unregister/retire checkers,
 * so unloading a user checker plugin while its checker is registered is not
 * permitted; reference-protected unload/lifecycle is M3 (MPS-45). Loading and
 * registering are never authority; every governed effect still passes the
 * gate.
 */
#ifndef LVMPS_KERNEL_META_H
#define LVMPS_KERNEL_META_H

#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/gate.h>
#include <lvmps/plugin/checker.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LVMPS_META_API_VERSION 1u
#define LVMPS_META_LOADER_OPS_SYMBOL "lvmps_meta_loader_ops_v1"

/* User plugin load request. path is the artifact path resolved by the caller
 * (Stage-0/artifact locator); the meta loader does not guess paths. parent may
 * be all-zero for a root Cell. expected_* checks are skipped when zero/NULL.
 * M1 loads C direct user plugins only; role is fixed to user by this entry. */
typedef struct lv_user_plugin_load {
    uint32_t struct_size;
    uint32_t flags; /* must be 0 */
    const char *path;
    const char *expected_id;
    uint64_t expected_id_hash;
    uint32_t expected_version;
    uint32_t reserved;
    lv_cell_id parent;
    uint32_t max_inflight; /* >= 1 */
    uint32_t reserved2;
    uint64_t quota_units;
} lv_user_plugin_load;

/* User plugin record. state uses lv_plugin_state values from
 * kernel/plugin.h (LOADING, ACTIVE, UNLOADING, UNLOAD_FAILED, UNLOADED,
 * FAILED); plugin_id is copied into meta-loader-owned storage. */
typedef struct lv_user_plugin_record {
    uint32_t struct_size;
    uint32_t hooks; /* LV_PLUGIN_HOOK_* */
    uint32_t state; /* lv_plugin_state */
    uint32_t flags; /* LV_PLUGIN_RECORD_* */
    uint64_t load_id;
    lv_cell_id cell;
    const char *plugin_id;
    uint64_t plugin_id_hash;
    uint32_t plugin_version;
    uint32_t reserved;
    lv_err last_error;
    uint32_t reason; /* lv_reason */
} lv_user_plugin_record;

typedef struct lv_meta_loader_ops {
    uint32_t api_version; /* LVMPS_META_API_VERSION */
    uint32_t struct_size;
    void *ctx;
    lv_err (*load_user)(void *ctx, const lv_user_plugin_load *spec,
                        lv_user_plugin_record *out, lv_diag *diag);
    lv_err (*get_user)(void *ctx, uint64_t load_id,
                       lv_user_plugin_record *out, lv_diag *diag);
    lv_err (*unload_user)(void *ctx, uint64_t load_id, lv_diag *diag);
    lv_err (*count_user)(void *ctx, uint32_t *out_count, lv_diag *diag);
    /* Governed target callback for a loaded user plugin (call entry + mapping
     * to lv_finish_report). out_ctx is opaque and must be passed back. */
    lv_err (*get_target)(void *ctx, uint64_t load_id,
                         lv_gate_target_fn *out_fn, void **out_ctx,
                         lv_diag *diag);
    /* Checker hook ops exported by a loaded user plugin (HOOK_CHECKER). The
     * returned ops may be registered with the type system as a USER checker
     * (rooted through a base checker dependency). */
    lv_err (*get_checker_ops)(void *ctx, uint64_t load_id,
                              const lv_checker_ops **out_ops, lv_diag *diag);
} lv_meta_loader_ops;

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_KERNEL_META_H */

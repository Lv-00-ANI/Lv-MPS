/* lv-MPS v1.11 internal: in-process A1 candidate execution adapter.
 *
 * NOT public ABI. Implements the host-provided lv_update_a1_exec_ops for
 * host-trusted, SAME_PROCESS staging: every launch creates a real staging
 * Cell in the supplied CellCore, loads the staged candidate entry plugin
 * through the supplied real kernel plugin loader, meters the actual work,
 * and stop() unloads the plugin and destroys the staging Cell. Process
 * isolation (MANAGED/INDEPENDENT/ISOLATED_PROCESS) must be supplied by a
 * host executor through the same ops contract; this adapter refuses it.
 */
#ifndef LVMPS_INTERNAL_UPDATE_A1_EXEC_H
#define LVMPS_INTERNAL_UPDATE_A1_EXEC_H

#include <lvmps/kernel/update.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lv_update_a1_inproc_exec lv_update_a1_inproc_exec;

/* Create an adapter state. The state must outlive every ops/check_a1 call that
 * uses it. Returns LV_OK or LV_E_INTERNAL/LV_E_ARENA_FULL. */
lv_err lvmps_update_a1_inproc_exec_create(lv_update_a1_inproc_exec **out,
                                          lv_diag *diag);

/* Fill *out_ops with the real in-process executor operations bound to ex.
 * The caller keeps *out_ops and ex alive for the duration of check_a1. */
void lvmps_update_a1_inproc_exec_ops(lv_update_a1_inproc_exec *ex,
                                     lv_update_a1_exec_ops *out_ops);

/* Destroy the adapter state. Refuses (LV_E_NOT_READY) while a launch is still
 * active (residual cleanup was not completed); never drops that residual. */
lv_err lvmps_update_a1_inproc_exec_destroy(lv_update_a1_inproc_exec *ex,
                                           lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_UPDATE_A1_EXEC_H */

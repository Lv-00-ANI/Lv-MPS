/* lv-MPS v1.11 internal: assembly stage-8 default verifier context.
 *
 * NOT public ABI. The default verifier (config.verifier == NULL) resolves the
 * real tenant services for the assembly service's kernel context and fills
 * the five-dimension report. It may compile an allow view for validation; it
 * never installs a view, writes gate versions, or mutates registries.
 *
 * ASCII-only by contract.
 */
#ifndef LVMPS_INTERNAL_ASSEMBLY_VERIFY_H
#define LVMPS_INTERNAL_ASSEMBLY_VERIFY_H

#include <lvmps/common.h>
#include <lvmps/kernel/assembly.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct lvmps_assembly_verify_env {
    const lv_arena *arena;
    lv_cell_core *cells;
    lv_gate *gate;
    lv_fault_log *faults;
    /* Compiled allow view produced by the default verifier for the current
     * admission; consumed by stage 8 immediately after verification. */
    uint64_t pending_view_id;
    uint64_t pending_view_version;
    uint64_t pending_view_hash;
    uint32_t pending_valid;
    uint32_t precheck_only; /* 1: verify_admission (zero mutation; no compile allocation) */
} lvmps_assembly_verify_env;

/* lv_assembly_verifier.verify callback for config.verifier == NULL.
 * Always returns LV_OK after filling a complete report (failures are expressed
 * as non-READY items); LV_E_INTERNAL only for bad arguments. */
lv_err lvmps_assembly_default_verify(void *ctx,
                                     const lv_assembly_admission *admission,
                                     lv_assembly_verify_report *out,
                                     lv_diag *diag);

#ifdef __cplusplus
}
#endif

#endif /* LVMPS_INTERNAL_ASSEMBLY_VERIFY_H */

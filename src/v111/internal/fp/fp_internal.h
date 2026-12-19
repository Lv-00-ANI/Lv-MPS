/* lv-MPS v1.11 fixed-point internals (M0.A1).
 *
 * Internal header for the fixed-point sources under src/v111/fp only. It is
 * NOT part of the public ABI and must never be included by public headers or
 * by user plugins.
 *
 * Conventions:
 *   - component ids identify the fixed-point issuer in lv_diag records;
 *   - fp_diag_fail() writes a complete diagnostic (status/reason/flags/issuer)
 *     and uses only static/borrowed strings;
 *   - fixed-point sources allocate exclusively from caller/arena storage and
 *     never call malloc/calloc/realloc/free.
 *
 * Maturity: M0. Owner: m0-fp lane (src/v111/fp, src/v111/internal/fp).
 */
#ifndef LVMPS_INTERNAL_FP_INTERNAL_H
#define LVMPS_INTERNAL_FP_INTERNAL_H

#include <lvmps/abi.h>
#include <lvmps/common.h>

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define FP_COMPONENT_HANDLE "lvmps.fp.handle"
#define FP_COMPONENT_JUDGE "lvmps.fp.judge"
#define FP_COMPONENT_CHANNEL "lvmps.fp.channel"
#define FP_COMPONENT_VERSION 1u

/* A borrowed byte slice is well formed when it is empty or has a pointer. */
static inline bool fp_slice_valid(lv_bytes_in slice)
{
    return slice.len == 0 || slice.ptr != NULL;
}

/* Fill a complete failure diagnostic with a static component/detail string. */
static inline void fp_diag_fail(lv_diag *diag, lv_err status, lv_reason reason,
                                const char *component, const char *detail)
{
    if (diag == NULL) {
        return;
    }
    diag->status = status;
    diag->reason = reason;
    diag->budget_kind = LV_BUDGET_NONE;
    diag->flags = 0;
    diag->component_version = FP_COMPONENT_VERSION;
    diag->line = 0;
    diag->component = component;
    diag->detail = detail;
    diag->location = NULL;
}

static inline bool fp_cell_id_equal(lv_cell_id a, lv_cell_id b)
{
    return a.realm == b.realm && a.instance == b.instance &&
           a.generation == b.generation;
}

#endif /* LVMPS_INTERNAL_FP_INTERNAL_H */

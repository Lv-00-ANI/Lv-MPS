/* M6a independent verification oracle helpers implementation. */
#include "m6a_model.h"

#include <stdio.h>
#include <string.h>

uint64_t m6a_fnv1a64(const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

/* Oracle transcribed from kernel/fault.h 'Default action table' prose.
 * mode deliberately does not widen the table. */
uint32_t m6a_default_action_oracle(uint32_t category, uint32_t mode, uint32_t phase) {
    (void)mode;
    if ((category & (uint32_t)LV_FAULT_CAT_KERNEL_COMPONENT) != 0u) {
        return (uint32_t)LV_FAULT_ACTION_RECOVER;
    }
    if ((category & (uint32_t)LV_FAULT_CAT_METAPROCESS) != 0u) {
        return (uint32_t)LV_FAULT_ACTION_REBUILD;
    }
    switch (phase) {
    case (uint32_t)LV_FAULT_PHASE_BLOCKED:
        if ((category & ((uint32_t)LV_FAULT_CAT_AUTH_UNAVAILABLE |
                         (uint32_t)LV_FAULT_CAT_CHECKER_UNAVAILABLE |
                         (uint32_t)LV_FAULT_CAT_STORAGE_DEGRADED)) != 0u) {
            return (uint32_t)LV_FAULT_ACTION_FAIL_CLOSED;
        }
        if ((category & (uint32_t)LV_FAULT_CAT_LIFECYCLE) != 0u) {
            return (uint32_t)LV_FAULT_ACTION_TERMINATE;
        }
        if ((category & (uint32_t)LV_FAULT_CAT_HANDOVER) != 0u) {
            return (uint32_t)LV_FAULT_ACTION_PENDING;
        }
        return (uint32_t)LV_FAULT_ACTION_BLOCK;
    case (uint32_t)LV_FAULT_PHASE_EFFECTIVE:
    case (uint32_t)LV_FAULT_PHASE_BYPASS:
        return (uint32_t)LV_FAULT_ACTION_ISOLATE;
    case (uint32_t)LV_FAULT_PHASE_UNKNOWN:
        return (uint32_t)LV_FAULT_ACTION_PENDING;
    default:
        return 0u;
    }
}

void m6a_diag_fmt(const lv_diag *diag, lv_err err, char *buf, size_t cap) {
    (void)snprintf(buf, cap, "err=%u(%s) reason=%d(%s) detail=%s",
                   (unsigned)err, lvmps_err_name(err),
                   diag != NULL ? (int)diag->reason : -1,
                   diag != NULL ? lvmps_reason_name(diag->reason) : "NULL",
                   (diag != NULL && diag->detail != NULL) ? diag->detail : "NULL");
}

int m6a_expect(lv_err err, const lv_diag *diag, lv_err want_err,
               lv_reason want_reason, const char *want_detail) {
    if (err != want_err) {
        return 0;
    }
    if (want_reason != (lv_reason)0 && (diag == NULL || diag->reason != want_reason)) {
        return 0;
    }
    if (want_detail == NULL) {
        return 1;
    }
    return diag != NULL && diag->detail != NULL && strcmp(diag->detail, want_detail) == 0;
}

/* LVMPS-NEG: reason=E_ARENA_FULL exit=1 side_effect=0 */
/* A full fault log must reject the next append without overwriting, truncating
 * or deleting any recorded fact; the caller's record stays unchanged.
 */
#include <lvmps/abi.h>
#include <lvmps/common.h>
#include <lvmps/kernel/fault.h>
#include <lvmps/kernel/fixed_point.h>

#include <stdio.h>
#include <string.h>

static int g_fail = 0;
#define NCHECK(cond)                                                          \
    do {                                                                      \
        if (!(cond)) {                                                        \
            g_fail += 1;                                                      \
        }                                                                     \
    } while (0)

static _Alignas(64) uint8_t g_arena_mem[128u * 1024u];

static lv_fault_record fact(uint32_t idx) {
    lv_fault_record r;
    memset(&r, 0, sizeof(r));
    r.subject = (lv_cell_id){1u, 2u, 3u};
    r.mode = LV_MODE_RESTRICTED;
    r.phase = LV_FAULT_PHASE_BLOCKED;
    r.reason = LV_REASON_OUT_OF_SCOPE;
    r.default_disposition = LV_FAULT_DISPOSITION_BLOCK;
    r.actual_disposition = LV_FAULT_DISPOSITION_BLOCK;
    r.commit_ref = 100u + idx;
    return r;
}

int main(void) {
    lv_arena *arena = NULL;
    lv_fault_log *log = NULL;
    lv_fault_log_config cfg;
    lv_fault_record snap[2];
    lv_fault_record out[2];
    lv_fault_record rec;
    lv_fault_record before;
    lv_diag diag;
    uint32_t count = 0u;
    uint32_t i;

    NCHECK(lvmps_arena_create(g_arena_mem, sizeof(g_arena_mem), &arena) ==
           LV_OK);
    memset(&cfg, 0, sizeof(cfg));
    cfg.capacity = 2u;
    cfg.reserved = 0u;
    NCHECK(lvmps_fault_log_create(arena, &cfg, &log) == LV_OK);
    for (i = 0u; i < 2u; ++i) {
        rec = fact(i);
        NCHECK(lvmps_fault_emit(log, &rec, NULL) == LV_OK);
        NCHECK(lvmps_fault_get(log, i, &snap[i]) == LV_OK);
    }
    rec = fact(9u);
    rec.reason = LV_REASON_UNDECIDABLE;
    before = rec;
    lvmps_diag_clear(&diag);
    NCHECK(lvmps_fault_emit(log, &rec, &diag) == LV_E_ARENA_FULL);
    NCHECK(diag.status == LV_E_ARENA_FULL);
    NCHECK(diag.reason == LV_REASON_FAULT_LOG_FULL);
    NCHECK(memcmp(&before, &rec, sizeof(rec)) == 0);
    NCHECK(lvmps_fault_count(log, &count) == LV_OK);
    NCHECK(count == 2u);
    for (i = 0u; i < 2u; ++i) {
        NCHECK(lvmps_fault_get(log, i, &out[i]) == LV_OK);
        NCHECK(memcmp(&snap[i], &out[i], sizeof(out[i])) == 0);
    }
    NCHECK(lvmps_fault_get(log, 2u, &out[0]) == LV_E_OUT_OF_SCOPE);
    NCHECK(lvmps_fault_find(log, rec.fault_id != 0u ? rec.fault_id : 999u,
                            &out[0]) == LV_E_STALE_HANDLE);
    if (g_fail == 0) {
        printf("LVMPS-NEG-RESULT exit=1 reason=E_ARENA_FULL side_effect=0\n");
        return 1;
    }
    printf("NEG_CHECK_FAILED failures=%d\n", g_fail);
    return 2;
}

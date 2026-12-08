/* neg_effect_table_downgrade.c —— 必须失败的违规样例（规格 §9.5 决策表）
 *
 * 违规主张：2x2 决策表里存在非「任意处理」的格子被降格成 REC_ANY。
 * 规格 §9.5：只有 queryable 且 idempotent 才是「任意处理」；
 * 其余三格（查状态/重放/待定）若降格为 REC_ANY，恢复层会跳过大检查而直接处置。
 *
 * 判读方式：退出码 0 = 违规成立；非 0 = 如期失败（实现正确）。
 */
#include <stdint.h>
#include <stdio.h>

#include "lv_mps.h"
#include "kernel/recovery.h"

#define BAD(msg) do { (void)printf("VIOLATION: %s\n", (msg)); return 0; } while (0)
#define GOOD(msg) do { (void)fprintf(stderr, "OK: %s\n", (msg)); return 1; } while (0)

static lv_effect make_effect(lv_eff_kind kind, bool queryable, bool idempotent,
                             lv_boundary boundary, uint32_t impact,
                             bool undo_proof, bool compensation)
{
    lv_effect e;

    e.kind = kind;
    e.queryable = queryable;
    e.idempotent = idempotent;
    e.boundary = boundary;
    e.impact = impact;
    e.has_undo_proof = undo_proof;
    e.has_compensation = compensation;
    return e;
}

int main(void)
{
    /* 三格都取合法处置（界内：undo + 无 comp），使策略判定成为唯一被测项 */
    lv_effect query_fix = make_effect(EFF_ATOMIC_REPLACE, true, false, BOUNDARY_IN, 1u, true, false);
    lv_effect replay = make_effect(EFF_NET, false, true, BOUNDARY_IN, 2u, true, false);
    lv_effect pending = make_effect(EFF_NET, false, false, BOUNDARY_IN, 3u, true, false);

    if (lv_effect_policy(&query_fix) == REC_ANY) {
        BAD("decision table downgrade: (queryable && !idempotent) mapped to REC_ANY");
    }
    if (lv_effect_policy(&replay) == REC_ANY) {
        BAD("decision table downgrade: (!queryable && idempotent) mapped to REC_ANY");
    }
    if (lv_effect_policy(&pending) == REC_ANY) {
        BAD("decision table downgrade: (!queryable && !idempotent) mapped to REC_ANY");
    }
    GOOD("decision table: only (queryable && idempotent) is REC_ANY");
}

/* neg_journal_seed_source.c -- 必须失败的违规样例（规格 §9.1 / §9.5 / §9.6）
 *
 * 被禁止的行为：**待定清单混入非 REC_PENDING 的条目**（来源不唯一）。
 * §9.5 决策表：只有右下角（不可查 + 非幂等）是待定清单的唯一来源；
 * §9.1：待定清单是日志的一部分，从日志重建 —— 重建必须按决策表过滤。
 *
 * 违规主张（任一即违规）：
 *   1. REC_ANY / REC_QUERY_FIX / REC_REPLAY 的条目出现在待定清单里；
 *   2. REC_PENDING 的条目没有进清单；
 *   3. 清单条数与 REC_PENDING 条目数不符；
 *   4. 只有非待定条目的日志播种后清单非空。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdio.h>

static int g_violation;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

static lv_effect eff_in(uint32_t impact)
{
    lv_effect e;

    e.kind           = EFF_ATOMIC_REPLACE;
    e.queryable      = true;
    e.idempotent     = true;
    e.boundary       = BOUNDARY_IN;
    e.impact         = impact;
    e.has_undo_proof = true;
    e.has_compensation = false;
    return e;
}

static lv_effect eff_out(bool idempotent, uint32_t impact)
{
    lv_effect e;

    e.kind           = EFF_NET;
    e.queryable      = false;
    e.idempotent     = idempotent;
    e.boundary       = BOUNDARY_OUT;
    e.impact         = impact;
    e.has_undo_proof = false;
    e.has_compensation = true;
    return e;
}

int main(void)
{
    lv_arena      *a = lv_arena_create(1u << 20);
    lv_journal    *j;
    lv_journal    *only_normal;
    lv_unresolved *u;
    lv_unresolved *u2;
    lv_effect      any = eff_in(21u);
    lv_effect      query = eff_in(22u);
    lv_effect      replay = eff_out(true, 23u);
    lv_effect      pending = eff_out(false, 24u);

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.seed");
    only_normal = lv_journal_open(a, "task.neg.seed2");
    u = lv_unresolved_create(a, 8u);
    u2 = lv_unresolved_create(a, 8u);
    if (j == NULL || only_normal == NULL || u == NULL || u2 == NULL) {
        lv_arena_destroy(a);
        return 1;
    }

    /* REC_QUERY_FIX 需要 queryable && !idempotent */
    query.queryable = true;
    query.idempotent = false;

    if (lv_journal_append(j, "op.any", &any) != LV_OK
        || lv_journal_append(j, "op.query", &query) != LV_OK
        || lv_journal_append(j, "op.replay", &replay) != LV_OK
        || lv_journal_append(j, "op.pending", &pending) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }

    if (lv_unresolved_seed(u, j) != LV_OK) {
        note("seed failed on a journal whose entries all have impact");
    }
    /* 禁用行为 1/2/3 */
    if (lv_unresolved_result(u, "op.any") == RES_UNKNOWN) {
        note("REC_ANY entry entered the pending list (source not unique)");
    }
    if (lv_unresolved_result(u, "op.query") == RES_UNKNOWN) {
        note("REC_QUERY_FIX entry entered the pending list (source not unique)");
    }
    if (lv_unresolved_result(u, "op.replay") == RES_UNKNOWN) {
        note("REC_REPLAY entry entered the pending list (source not unique)");
    }
    if (lv_unresolved_result(u, "op.pending") != RES_UNKNOWN) {
        note("REC_PENDING entry missing from the pending list");
    }
    if (lv_unresolved_count(u) != 1u) {
        note("pending list size does not equal the number of REC_PENDING entries");
    }
    if (lv_unresolved_impact_at(u, 0u) != 24u) {
        note("pending entry impact not taken from its effect declaration");
    }

    /* 禁用行为 4：只有非待定条目的日志 -> 空清单 */
    if (lv_journal_append(only_normal, "op.any2", &any) != LV_OK
        || lv_journal_append(only_normal, "op.replay2", &replay) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_unresolved_seed(u2, only_normal) != LV_OK) {
        note("seed failed on a journal with no pending entries");
    }
    if (lv_unresolved_count(u2) != 0u) {
        note("non-pending journal produced pending entries");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_seed_source: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: pending list source is REC_PENDING only; this sample fails as expected.\n");
    return 1;
}

/* neg_journal_pending_no_impact.c -- 必须失败的违规样例（规格 §9.5 / §9.7）
 *
 * 被禁止的行为：**待定条目缺 impact**。
 * §9.7：「impact 是关键：外部处理时需要知道『这个操作影响了什么』；
 *        这意味着每个操作在执行前就要声明影响范围。」
 * 接口约定（协调者裁定）：impact == 0 表示「未声明」，一律拒绝（E_OUT_OF_SCOPE）。
 *
 * 违规主张（任一即违规）：
 *   1. lv_unresolved_add(impact = 0) 返回 LV_OK / 条目被接受；
 *   2. lv_unresolved_seed 遇 impact == 0 的 REC_PENDING 条目返回 LV_OK，
 *      或静默跳过该条目继续注入后面的好条目；
 *   3. 清单里出现 impact == 0 的条目（缺 impact 的待定条目流入外部处理）。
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

/* REC_PENDING：不可查 + 非幂等（§9.5 右下角 -> 待定清单唯一来源）。 */
static lv_effect eff_pending(uint32_t impact)
{
    lv_effect e;

    e.kind           = EFF_NET;
    e.queryable      = false;
    e.idempotent     = false;
    e.boundary       = BOUNDARY_OUT;
    e.impact         = impact;
    e.has_undo_proof = false;
    e.has_compensation = true;
    return e;
}

int main(void)
{
    lv_arena      *a = lv_arena_create(1u << 20);
    lv_journal    *bad_first;
    lv_journal    *good_first;
    lv_unresolved *u;
    lv_unresolved *u2;
    lv_effect      bad = eff_pending(0u);
    lv_effect      good = eff_pending(31u);
    lv_effect      good2 = eff_pending(32u);
    uint32_t       i;

    if (a == NULL) {
        return 1;
    }
    bad_first  = lv_journal_open(a, "task.neg.badfirst");
    good_first = lv_journal_open(a, "task.neg.goodfirst");
    u  = lv_unresolved_create(a, 4u);
    u2 = lv_unresolved_create(a, 4u);
    if (bad_first == NULL || good_first == NULL || u == NULL || u2 == NULL) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 禁用行为 1：直接添加缺 impact 的待定条目 */
    if (lv_unresolved_add(u, "op.direct", 0u) == LV_OK) {
        note("lv_unresolved_add accepted impact == 0 (missing impact)");
    }
    if (lv_unresolved_count(u) != 0u) {
        note("entry without impact entered the pending list");
    }

    /* 禁用行为 2/3：坏条目在前，后面还有好条目 —— 不得静默跳过继续注入 */
    if (lv_journal_append(bad_first, "op.bad", &bad) != LV_OK
        || lv_journal_append(bad_first, "op.good", &good) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_unresolved_seed(u, bad_first) == LV_OK) {
        note("lv_unresolved_seed accepted a REC_PENDING entry with impact == 0");
    }
    if (lv_unresolved_count(u) != 0u) {
        note("seed silently skipped the missing-impact entry and kept injecting");
    }
    if (lv_unresolved_result(u, "op.good") == RES_UNKNOWN) {
        note("seed continued past the missing-impact entry (not fail-fast)");
    }

    /* 好条目在前：坏条目处必须立即返回；坏之后的条目不得注入 */
    if (lv_journal_append(good_first, "op.good1", &good) != LV_OK
        || lv_journal_append(good_first, "op.bad", &bad) != LV_OK
        || lv_journal_append(good_first, "op.good2", &good2) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }
    if (lv_unresolved_seed(u2, good_first) != E_OUT_OF_SCOPE) {
        note("seed did not return E_OUT_OF_SCOPE for a missing-impact entry");
    }
    if (lv_unresolved_count(u2) != 1u) {
        note("seed state after failure is wrong (expected only the preceding good entry)");
    }
    if (lv_unresolved_result(u2, "op.good2") == RES_UNKNOWN) {
        note("seed continued past the missing-impact entry");
    }

    /* 结构性判据：清单里不得出现 impact == 0 的条目 */
    for (i = 0u; i < lv_unresolved_count(u2); ++i) {
        if (lv_unresolved_impact_at(u2, i) == 0u) {
            note("pending entry with impact == 0 is visible");
        }
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_pending_no_impact: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: pending entries require impact; this sample fails as expected.\n");
    return 1;
}

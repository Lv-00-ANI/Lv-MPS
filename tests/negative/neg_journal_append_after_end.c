/* neg_journal_append_after_end.c -- 必须失败的违规样例（规格 §9.1 / §10.4）
 *
 * 被禁止的行为：**END 之后仍接受索引追加**。
 * END 之后的条目会静默逃过恢复（恢复定位只看没有 END 的任务，§10.4）——
 * 那是「日志有记录却没人恢复」的静默丢失，必须显式拒绝（E_NOT_READY）。
 *
 * 违规主张（任一即违规）：
 *   1. append-after-END 返回 LV_OK；
 *   2. 条目数增加（封存后被改写）；
 *   3. 新条目可见（lv_journal_op_at 非 NULL）；
 *   4. has_end 被清掉（任务重新变「活」）。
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

static lv_effect eff_ok(void)
{
    lv_effect e;

    e.kind           = EFF_ATOMIC_REPLACE;
    e.queryable      = true;
    e.idempotent     = true;
    e.boundary       = BOUNDARY_IN;
    e.impact         = 1u;
    e.has_undo_proof = true;
    e.has_compensation = false;
    return e;
}

int main(void)
{
    lv_arena   *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_effect   e = eff_ok();
    lv_err      late;
    uint32_t    count_after_end;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.lateappend");
    if (j == NULL
        || lv_journal_append(j, "op.0", &e) != LV_OK
        || lv_journal_end(j) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }
    count_after_end = lv_journal_count(j);

    late = lv_journal_append(j, "op.late", &e);
    if (late == LV_OK) {
        note("append after END was accepted (sealed task reopened)");
    }
    if (lv_journal_count(j) != count_after_end) {
        note("entry count changed by an append after END");
    }
    if (lv_journal_op_at(j, count_after_end) != NULL) {
        note("entry appended after END is visible in the index");
    }
    if (!lv_journal_has_end(j)) {
        note("END marker lost after a rejected append");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_append_after_end: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: append after END rejected; this sample fails as expected.\n");
    return 1;
}

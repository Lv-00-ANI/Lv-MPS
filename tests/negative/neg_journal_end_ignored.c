/* neg_journal_end_ignored.c -- 必须失败的违规样例（规格 §9.7 / §10.4；裁定 D-016）
 *
 * 被禁止的行为：**已经写了 END 的任务仍被当成「需要恢复」**。
 * §10.4：「恢复定位精准 | 找没有 END 标记的任务」；
 * 接口头：「追加 END 标记：有 END 的任务不需要恢复」；
 * 裁定 D-016：有 END 的日志调 lv_recover 返回 LV_OK、expected=0、不调 probe。
 *
 * 违规主张（任一即违规）：
 *   1. 返回码不是 LV_OK（把「正常结束」报成异常）；
 *   2. 仍然调用 probe（探测已完成任务的索引条目）；
 *   3. expected != 0 / checked != 0（把封存条目算进恢复工作集）；
 *   4. 投影不是 LEGAL（工作集为空 = 无事可做，是 LEGAL 而不是错误）。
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

typedef struct {
    uint32_t calls;
} probe_st;

static lv_op_state probe_fn(const char *op_id, void *user)
{
    probe_st *p = (probe_st *)user;

    (void)op_id;
    ++p->calls;
    return OP_UNKNOWN;
}

int main(void)
{
    lv_arena   *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_effect   e = eff_ok();
    probe_st    p;
    lv_report   r;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.endignored");
    if (j == NULL
        || lv_journal_append(j, "op.0", &e) != LV_OK
        || lv_journal_append(j, "op.1", &e) != LV_OK
        || lv_journal_end(j) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }

    p.calls = 0u;
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("ended journal treated as an error instead of a no-op (D-016)");
    }
    if (p.calls != 0u) {
        note("probe called for a task already marked END");
    }
    if (r.expected != 0u) {
        note("expected != 0 for an END-marked journal (work set is empty)");
    }
    if (r.checked != 0u) {
        note("checked != 0 for an END-marked journal");
    }
    if (lv_report_project(&r) != TRI_LEGAL) {
        note("ended journal did not project LEGAL (nothing to recover)");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_end_ignored: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: END short-circuit honored; this sample fails as expected.\n");
    return 1;
}

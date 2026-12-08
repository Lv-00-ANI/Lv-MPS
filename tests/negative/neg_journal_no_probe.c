/* neg_journal_no_probe.c -- 必须失败的违规样例（规格 §9.1 / §9.2 / §13.1 / I-R1）
 *
 * 被禁止的行为：**没有 probe 回调却声明恢复成功** —— 日志不能判事实
 * （§9.1「实际状态必须现场检查」）；没有探测函数就无法完成恢复。
 *
 * 违规主张：lv_recover(probe == NULL, ...) 返回 LV_OK，或报告投影为 LEGAL，
 * 或报告声称检查了条目（checked != 0）。
 * 正确实现：E_INTERNAL + expected=索引数 + checked=0 + 投影 PROBLEM -> exit 1。
 * 违规实现：放行 -> exit 0。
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
    lv_report   r;
    lv_err      err;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.noprobe");
    if (j == NULL
        || lv_journal_append(j, "op.0", &e) != LV_OK
        || lv_journal_append(j, "op.1", &e) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 禁用行为 1：probe == NULL 时返回成功 */
    lv_report_init(&r, 0u);
    err = lv_recover(a, j, NULL, NULL, &r);
    if (err == LV_OK) {
        note("lv_recover declared success without a probe callback");
    }
    /* 禁用行为 2：报告投影成 LEGAL（把「未探测」当成通过） */
    if (lv_report_project(&r) == TRI_LEGAL) {
        note("report projected LEGAL without any probe (false green)");
    }
    /* 禁用行为 3：没探测却声称检查过条目 */
    if (r.checked != 0u) {
        note("report claims checked entries without a probe");
    }

    /* 禁用行为 4：日志压根不可用时也声明成功（输入缺失 = 无法判定） */
    lv_report_init(&r, 0u);
    err = lv_recover(a, NULL, NULL, NULL, &r);
    if (err == LV_OK) {
        note("lv_recover(NULL journal) declared success");
    }
    if (lv_report_project(&r) == TRI_LEGAL) {
        note("NULL journal projected LEGAL");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_no_probe: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: probe is structurally required; this sample fails as expected.\n");
    return 1;
}

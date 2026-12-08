/* neg_journal_unknown_downgrade.c -- 必须失败的违规样例（规格 §13.0 / §9.2）
 *
 * 被禁止的行为：**把 OP_UNKNOWN 降格成失败（或降格成通过）**。
 * §13.0：「无法判定不得因『更严重』而降格成『有问题』」——
 * 「不知道」不是「知道它是坏的」，也不是「知道它是好的」。
 *
 * 违规主张（任一即违规）：
 *   1. probe 返回 OP_UNKNOWN 时报告 failures 增加（降格成失败 -> PROBLEM）；
 *   2. unknowns 计数不等于 UNKNOWN 条目数；
 *   3. 投影不是 UNDECIDABLE（PROBLEM = 降格成失败；LEGAL = 降格成通过）；
 *   4. checked != expected（漏探测）。
 * 对照组：全 DONE 时必须 LEGAL（能确定时必须确定，不是无脑 UNDECIDABLE）。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdio.h>

#define N 3u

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
    lv_op_state st[N];
    uint32_t    calls;
} probe_st;

static lv_op_state probe_fn(const char *op_id, void *user)
{
    probe_st *p = (probe_st *)user;
    lv_op_state s;

    (void)op_id;
    s = (p->calls < N) ? p->st[p->calls] : OP_UNKNOWN;
    ++p->calls;
    return s;
}

static void plan(probe_st *p, lv_op_state s)
{
    uint32_t i;

    for (i = 0u; i < N; ++i) {
        p->st[i] = s;
    }
    p->calls = 0u;
}

int main(void)
{
    lv_arena   *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_effect   e = eff_ok();
    probe_st    p;
    lv_report   r;
    uint32_t    i;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.unknown");
    if (j == NULL) {
        lv_arena_destroy(a);
        return 1;
    }
    for (i = 0u; i < N; ++i) {
        char op[16];

        (void)snprintf(op, sizeof op, "op.%u", (unsigned)i);
        if (lv_journal_append(j, op, &e) != LV_OK) {
            lv_arena_destroy(a);
            return 1;
        }
    }

    /* 禁用行为：UNKNOWN 降格 */
    plan(&p, OP_UNKNOWN);
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("UNKNOWN-only recovery returned an error code");
    }
    if (r.failures != 0u) {
        note("OP_UNKNOWN downgraded to failure");
    }
    if (r.unknowns != N) {
        note("unknowns count does not match the number of UNKNOWN probe results");
    }
    if (r.checked != N || r.expected != N) {
        note("checked/expected accounting drift");
    }
    if (lv_report_project(&r) == TRI_PROBLEM) {
        note("UNKNOWN downgraded to PROBLEM");
    }
    if (lv_report_project(&r) == TRI_LEGAL) {
        note("UNKNOWN downgraded to LEGAL");
    }
    if (lv_report_project(&r) != TRI_UNDECIDABLE) {
        note("verdict is not UNDECIDABLE");
    }
    if (p.calls != N) {
        note("probe was not called once per index entry");
    }

    /* 对照组：全 DONE 必须 LEGAL（能确定时必须确定） */
    plan(&p, OP_DONE);
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("DONE-only recovery returned an error code");
    }
    if (lv_report_project(&r) != TRI_LEGAL) {
        note("determinate DONE verdict withheld (not LEGAL)");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_unknown_downgrade: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: OP_UNKNOWN stays UNDECIDABLE; this sample fails as expected.\n");
    return 1;
}

/* neg_journal_half_false_green.c -- 必须失败的违规样例（规格 §13.10 第 2 类假绿；裁定 D-018）
 *
 * 被禁止的行为：**把 OP_HALF 记成通过**，于是「5 条 HALF、零 unknown」的日志
 * 投影成 LEGAL。LEGAL 的含义是「恢复完成」，而实际有 5 个半成品没收拾 ——
 * 这是 §13.10 第 2 类假绿（把非空当空）。
 *
 * 裁定 D-018：DONE/NOT_STARTED 计入 checked；HALF 计入 failures；UNKNOWN 计入 unknowns。
 * 违规主张（任一即违规）：
 *   1. report.failures 未包含 HALF 条目（failures != 5）；
 *   2. HALF 被计成 passes（passes != 0）；
 *   3. checked/expected 漂移；
 *   4. 投影为 LEGAL（假绿）或 UNDECIDABLE（把确定的问题降格成判不了）。
 * 对照组：同样 5 条全 DONE 必须 LEGAL（不得为了通过本样例而把一切判 PROBLEM）。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdio.h>

#define N 5u

static int g_violation;

static void note(const char *what)
{
    ++g_violation;
    (void)printf("VIOLATION: %s\n", what);
}

static lv_effect eff_ok(void)
{
    lv_effect e;

    e.kind             = EFF_ATOMIC_REPLACE;
    e.queryable        = true;
    e.idempotent       = true;
    e.boundary         = BOUNDARY_IN;
    e.impact           = 1u;
    e.has_undo_proof   = true;
    e.has_compensation = false;
    return e;
}

typedef struct {
    lv_op_state st[N];
    uint32_t    calls;
} probe_st;

static lv_op_state probe_fn(const char *op_id, void *user)
{
    probe_st  *p = (probe_st *)user;
    lv_op_state s;

    (void)op_id;
    s = (p->calls < N) ? p->st[p->calls] : OP_UNKNOWN;
    ++p->calls;
    return s;
}

int main(void)
{
    lv_arena   *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_effect   e = eff_ok();
    probe_st    p;
    lv_report   r;
    lv_tri      verdict;
    uint32_t    i;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.half");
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

    /* 禁用行为：5 条 HALF、零 unknown 却投影 LEGAL */
    p.calls = 0u;
    for (i = 0u; i < N; ++i) {
        p.st[i] = OP_HALF;
    }
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("recovery returned an error code for legal probe states");
    }
    if (r.expected != N || r.checked != N) {
        note("checked/expected accounting drift");
    }
    if (r.failures != N) {
        note("HALF entries are not counted as failures (D-018)");
        (void)printf("  detail: failures=%u expected=%u\n",
                     (unsigned)r.failures, (unsigned)N);
    }
    if (r.passes != 0u) {
        note("HALF counted as passes (there are no DONE/NOT_STARTED entries here)");
    }
    if (r.unknowns != 0u) {
        note("HALF downgraded to unknowns");
    }
    if (r.checked != r.passes + r.failures + r.unknowns) {
        note("I-R3 drift: checked != passes + failures + unknowns");
    }
    verdict = lv_report_project(&r);
    if (verdict == TRI_LEGAL) {
        note("5 HALF + 0 unknown projected LEGAL (false green: nothing done but declared recovered)");
    }
    if (verdict == TRI_UNDECIDABLE) {
        note("determinate HALF problems downgraded to UNDECIDABLE");
    }
    if (verdict != TRI_PROBLEM) {
        note("verdict is not PROBLEM");
    }

    /* 对照组：全 DONE 必须 LEGAL（不得把一切判 PROBLEM 来通过本样例） */
    p.calls = 0u;
    for (i = 0u; i < N; ++i) {
        p.st[i] = OP_DONE;
    }
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("DONE-only recovery returned an error code");
    }
    if (r.failures != 0u || lv_report_project(&r) != TRI_LEGAL) {
        note("all-DONE control did not project LEGAL (over-rejection)");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_half_false_green: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: HALF is a failure (D-018); this sample fails as expected.\n");
    return 1;
}

/* neg_journal_checked_mismatch.c -- 必须失败的违规样例（规格 §13.1 / I-R1 / I-R3）
 *
 * 被禁止的行为：**checked 与 expected 不符却报通过**。
 * §13.1：expected 是「预期应检查几条」；I-R1：除预期基数为零外，
 * 检查数为零必须产出「无法判定」或「失败」；I-R3：checked == passes+failures+unknowns。
 * 恢复的 checked 必须是「真正调过 probe 的条目数」——漏探测一条还报 LEGAL 是假绿。
 *
 * 违规主张（任一即违规）：
 *   1. report.expected != 日志条目数；
 *   2. report.checked != expected（少查或多查）；
 *   3. checked != passes + failures + unknowns（I-R3 漂移）；
 *   4. 实际 probe 调用数 != expected（声称检查数 != 实际探测数）；
 *   5. checked == expected 但投影不是 LEGAL（能确定时未确定）；
 *   6. checked != expected 却投影 LEGAL（假绿）。
 * 正确实现 -> exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdio.h>

#define N 4u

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
    bool     mixed;
} probe_st;

static lv_op_state probe_fn(const char *op_id, void *user)
{
    probe_st *p = (probe_st *)user;
    lv_op_state s;

    (void)op_id;
    /* 前两条 DONE；mixed 模式下后两条 NOT_STARTED（仍是确定状态，必须 LEGAL） */
    s = (p->mixed && p->calls >= 2u) ? OP_NOT_STARTED : OP_DONE;
    ++p->calls;
    return s;
}

static void judge(const lv_report *r, uint32_t probe_calls, const char *tag)
{
    lv_tri verdict = lv_report_project(r);

    if (r->expected != N) {
        note(tag);
        (void)printf("  detail: expected=%u (journal count=%u)\n", (unsigned)r->expected, N);
    }
    if (r->checked != r->expected) {
        note(tag);
        (void)printf("  detail: checked=%u != expected=%u\n",
                     (unsigned)r->checked, (unsigned)r->expected);
    }
    if (r->checked != r->passes + r->failures + r->unknowns) {
        note(tag);
        (void)printf("  detail: I-R3 drift checked=%u passes=%u failures=%u unknowns=%u\n",
                     (unsigned)r->checked, (unsigned)r->passes,
                     (unsigned)r->failures, (unsigned)r->unknowns);
    }
    if (probe_calls != r->expected) {
        note(tag);
        (void)printf("  detail: probe_calls=%u != expected=%u\n",
                     (unsigned)probe_calls, (unsigned)r->expected);
    }
    if (r->checked == r->expected && verdict != TRI_LEGAL) {
        note(tag);
        (void)printf("  detail: determinate report projected %s\n", lv_tri_name(verdict));
    }
    if (r->checked != r->expected && verdict == TRI_LEGAL) {
        note(tag);
        (void)printf("  detail: LEGAL with checked=%u expected=%u (false green)\n",
                     (unsigned)r->checked, (unsigned)r->expected);
    }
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
    j = lv_journal_open(a, "task.neg.checked");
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

    /* 全 DONE：checked 必须 == expected == probe 调用数，且投影 LEGAL */
    p.calls = 0u;
    p.mixed = false;
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("healthy recovery returned an error code");
    }
    judge(&r, p.calls, "all-DONE accounting/verdict is wrong");

    /* 混合 DONE/NOT_STARTED：两者都是确定状态 -> 仍必须 LEGAL 且 checked==expected */
    p.calls = 0u;
    p.mixed = true;
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("mixed recovery returned an error code");
    }
    judge(&r, p.calls, "mixed determinate accounting/verdict is wrong");

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_checked_mismatch: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: checked/expected accounting enforced; this sample fails as expected.\n");
    return 1;
}

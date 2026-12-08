/* neg_journal_log_as_fact.c -- 必须失败的违规样例（本包最重要的负例）
 *
 * 被禁止的行为：**把「日志里有记录」直接当成「操作已完成」**的假恢复实现 ——
 * 不调 probe、不查实际状态，直接把每条索引记成 done 并声明恢复成功。
 * 规格 §9.1：日志 = 执行摘要（告诉你「可能执行了什么」）；实际状态 = 必须现场检查。
 *
 * 本样例分两段：
 *   (a) 判据自检：样例内建的假恢复实现 fake_recover_as_fact 必须被判违规。
 *       做法：它宣称 checked == expected == done，却 probe_calls == 0，
 *       且实际探测到的 undone（NOT_STARTED/HALF）> 0 —— 声称与事实不符。
 *   (b) 对生产实现的同一判据：probe 安排 {NOT_STARTED, UNKNOWN, NOT_STARTED}，
 *       正确实现必须每条都探测、把 UNKNOWN 记成 unknown 并投影 UNDECIDABLE；
 *       任何「把日志当事实」的实现会跳过 probe 并投影 LEGAL -> 违规被观察到。
 *
 * 违规主张（任一即违规）：
 *   1. probe_calls != 日志条目数（有索引没探测）；
 *   2. report.checked != expected（声称检查数与实际条目数不符）；
 *   3. 把 UNKNOWN 条目的结果当成通过（unknowns 计数缺失 / 投影 LEGAL）；
 *   4. 声称的 done 数与探测到的 DONE 数不符。
 * 正确实现 -> exit 1；假恢复实现 -> 判违规（exit 0）。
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

/* ---- 内建假恢复实现：日志即事实（不调 probe、直接全部记 done） ---- */

typedef struct {
    uint32_t expected; /* 日志条目数 */
    uint32_t checked;  /* 声称检查数（= 条目数） */
    uint32_t done;     /* 声称已完成数（= 条目数） */
    uint32_t undone;   /* 声称未完成数（恒 0 —— 日志里有记录即视为完成） */
} fake_claim;

static fake_claim fake_recover_as_fact(const lv_journal *j)
{
    fake_claim c;

    c.expected = lv_journal_count(j);
    c.checked  = c.expected;
    c.done     = c.expected;
    c.undone   = 0u;
    return c;
}

/* 判据：声称与实际必须一致 —— 声称的 checked 数 == 实际 probe 调用数，
 * 声称的 done 数 == 探测到的 DONE 数。日志即事实的假实现在这里立刻暴露：
 * probe_calls == 0 而 checked == expected，且 undone 来自日志而非探测。 */
static bool claim_is_consistent(const fake_claim *c, uint32_t probe_calls, uint32_t probed_done)
{
    return c->checked == c->expected
        && probe_calls == c->expected
        && c->done == probed_done
        && c->undone == (probe_calls - probed_done);
}

typedef struct {
    lv_op_state st[N];
    uint32_t    calls;
    uint32_t    done;
} probe_st;

static lv_op_state probe_fn(const char *op_id, void *user)
{
    probe_st  *p = (probe_st *)user;
    lv_op_state s;

    (void)op_id;
    s = (p->calls < N) ? p->st[p->calls] : OP_UNKNOWN;
    if (s == OP_DONE) {
        ++p->done;
    }
    ++p->calls;
    return s;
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
    probe_st    p;
    lv_report   r;
    fake_claim  fake;
    uint32_t    i;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.logasfact");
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

    /* (a) 判据自检：把日志当事实的假恢复必须被判违规（本样例必须有判别力） */
    fake = fake_recover_as_fact(j);
    if (claim_is_consistent(&fake, 0u, 0u)) {
        (void)fprintf(stderr,
                      "SAMPLE DEFECT: the log-as-fact fake was not judged as violating.\n");
        lv_arena_destroy(a);
        return 1; /* 样例自身失效：不作为「违规被观察到」上报 */
    }

    /* (b) 对生产实现的同一判据 */
    p.calls  = 0u;
    p.done   = 0u;
    p.st[0]  = OP_NOT_STARTED;
    p.st[1]  = OP_UNKNOWN;
    p.st[2]  = OP_NOT_STARTED;
    lv_report_init(&r, 0u);
    if (lv_recover(a, j, probe_fn, &p, &r) != LV_OK) {
        note("recovery returned an error code for legal probe states");
    }
    if (p.calls != N) {
        note("probe was not called exactly once per journal entry");
        (void)printf("  detail: probe_calls=%u expected=%u\n",
                     (unsigned)p.calls, (unsigned)N);
    }
    if (r.expected != N) {
        note("report.expected does not equal the journal entry count");
    }
    if (r.checked != r.expected) {
        note("report.checked != expected (claims more checks than were performed)");
    }
    if (r.checked != p.calls) {
        note("claimed checked count differs from actual probe calls");
    }
    if (r.failures != 0u) {
        note("OP_NOT_STARTED/OP_UNKNOWN downgraded to failures");
    }
    if (r.unknowns != 1u) {
        note("the single OP_UNKNOWN was not counted as unknown (log-as-fact)");
    }
    if (lv_report_project(&r) == TRI_LEGAL) {
        note("report projected LEGAL although one index state is unknown (log-as-fact)");
    }
    if (p.done != 0u && r.passes == p.done) {
        note("passes counted as done although no probe returned OP_DONE");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_log_as_fact: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: probe state (not the journal) decides completion; "
                  "log-as-fact fake judged violating; sample fails as expected.\n");
    return 1;
}

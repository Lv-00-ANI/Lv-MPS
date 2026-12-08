/* neg_journal_probe_mutation.c -- 必须失败的违规样例（裁定 D-020；规格 §9.1）
 *
 * 被禁止的行为：**probe 回调里改日志（append）后，恢复仍返回 LV_OK**。
 * 证伪 U-4：probe 里 append 一条，结果 LV_OK 且 checked(2) != expected(1)。
 * 接口没约定 probe 只能只读 —— 这是接口没写全，不是调用方违约；因此恢复结束后
 * 必须校验 lv_journal_count 与 expected 一致：不一致 -> E_INTERNAL。
 *
 * 违规主张（任一即违规）：
 *   1. probe 期间 append 成功（count 从 1 变 2）后，lv_recover 仍返回 LV_OK；
 *   2. 此时报告投影 LEGAL（被污染的恢复被报成通过，与 D-019 合流）；
 *   3. 报告 checked 与 expected 的矛盾未被报告（checked != expected 却 LEGAL）。
 * 对照组：不篡改日志的 probe -> LV_OK + LEGAL（不得把正常恢复判成错误）。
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
    lv_journal *j;
    lv_effect   e;
    uint32_t    calls;
    bool        mutate;
} probe_ctx;

static lv_op_state probe_fn(const char *op_id, void *user)
{
    probe_ctx *c = (probe_ctx *)user;

    (void)op_id;
    if (c->mutate && c->calls == 0u) {
        (void)lv_journal_append(c->j, "op.late", &c->e); /* 恢复期间改日志（U-4） */
    }
    ++c->calls;
    return OP_DONE;
}

int main(void)
{
    lv_arena   *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_journal *k;
    lv_effect   e = eff_ok();
    probe_ctx   c;
    lv_report   r;
    lv_err      err;
    uint32_t    count_after;

    if (a == NULL) {
        return 1;
    }
    j = lv_journal_open(a, "task.neg.mutate");
    k = lv_journal_open(a, "task.neg.mutate-control");
    if (j == NULL || k == NULL
        || lv_journal_append(j, "op.0", &e) != LV_OK
        || lv_journal_append(k, "op.0", &e) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 禁用行为 1/2/3：probe 里 append 后仍 LV_OK / 报告 LEGAL / checked 漂移 */
    c.j = j;
    c.e = e;
    c.calls = 0u;
    c.mutate = true;
    lv_report_init(&r, 0u);
    err = lv_recover(a, j, probe_fn, &c, &r);
    count_after = lv_journal_count(j);

    if (count_after != 2u) {
        /* append 没有实际发生（构造失效或日志被截断）：单独标记，避免假通过 */
        note("probe mutation fixture is invalid: journal count did not grow to 2");
    } else {
        if (err == LV_OK) {
            note("recovery returned LV_OK after the journal was mutated inside probe");
        }
        if (lv_report_project(&r) == TRI_LEGAL) {
            note("mutated-journal recovery projected LEGAL (polluted recovery reported as pass)");
        }
        if (r.checked != r.expected && lv_report_project(&r) == TRI_LEGAL) {
            note("checked/expected drift hidden behind LEGAL");
        }
        if (r.expected != 1u) {
            note("expected does not reflect the work set at recovery start");
        }
    }

    /* 对照组：不篡改日志的 probe -> LV_OK + LEGAL（防过度拒绝） */
    c.j = k;
    c.e = e;
    c.calls = 0u;
    c.mutate = false;
    lv_report_init(&r, 0u);
    err = lv_recover(a, k, probe_fn, &c, &r);
    if (err != LV_OK) {
        note("control (non-mutating probe) rejected");
    } else if (lv_report_project(&r) != TRI_LEGAL) {
        note("control (non-mutating probe) did not project LEGAL");
    }
    if (lv_journal_count(k) != 1u) {
        note("control journal was mutated without probe mutation");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_probe_mutation: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: journal mutation during probe detected (D-020); sample fails as expected.\n");
    return 1;
}

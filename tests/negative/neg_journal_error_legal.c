/* neg_journal_error_legal.c -- 必须失败的违规样例（裁定 D-019；规格 §9.1 / §13.0）
 *
 * 被禁止的行为：**函数返回错误，却留下一个「看起来通过」的报告**。
 * 错误码与报告是两条信息通路，调用方可能只看其中一条；两条通路对同一事实给出
 * 矛盾读数，就是把「该发现的失败」变成「可能被忽略的失败」。
 * 典型复现（证伪 U-2）：空日志 + probe==NULL -> E_INTERNAL，但报告 expected=0、
 * checked=0，投影 LEGAL。
 *
 * 违规主张（任一即违规）：
 *   1. 某个 E_INTERNAL 返回值的场景里，报告投影为 LEGAL；
 *   2. 空日志 / 日志不可用 / 闭集外 probe 的错误路径没有让报告落到
 *      UNDECIDABLE 或 PROBLEM。
 * 对照组：空日志 + 合法 probe 是**成功**路径，expected=0 -> LEGAL 合法
 * （不得为了满足 D-019 而把「无事可做」也判成非 LEGAL）。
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

static lv_op_state probe_illegal(const char *op_id, void *user)
{
    (void)op_id;
    (void)user;
    return (lv_op_state)7; /* 闭集外造型 */
}

static lv_op_state probe_done(const char *op_id, void *user)
{
    (void)op_id;
    (void)user;
    return OP_DONE;
}

/* 判据：错误返回 + 报告 LEGAL = 违规（两条通路矛盾） */
static void judge_error(const char *tag, lv_err err, const lv_report *r)
{
    if (err != LV_OK) {
        lv_tri v = lv_report_project(r);

        if (v == TRI_LEGAL) {
            note(tag);
            (void)printf("  detail: err=%s but report projects LEGAL (expected=%u checked=%u)\n",
                         lv_err_name(err), (unsigned)r->expected, (unsigned)r->checked);
        } else if (v == TRI_PROBLEM || v == TRI_UNDECIDABLE) {
            /* 正确：非 LEGAL */
        }
    }
}

int main(void)
{
    lv_arena   *a = lv_arena_create(1u << 20);
    lv_journal *empty;
    lv_journal *two;
    lv_effect   e = eff_ok();
    lv_report   r;
    lv_err      err;

    if (a == NULL) {
        return 1;
    }
    empty = lv_journal_open(a, "task.neg.err-empty");
    two = lv_journal_open(a, "task.neg.err-two");
    if (empty == NULL || two == NULL
        || lv_journal_append(two, "op.0", &e) != LV_OK
        || lv_journal_append(two, "op.1", &e) != LV_OK) {
        lv_arena_destroy(a);
        return 1;
    }

    /* 禁用行为 1（U-2）：空日志 + probe==NULL -> E_INTERNAL，报告不得 LEGAL */
    lv_report_init(&r, 0u);
    err = lv_recover(a, empty, NULL, NULL, &r);
    if (err == LV_OK) {
        note("empty journal + NULL probe returned success");
    }
    judge_error("empty journal + NULL probe left a LEGAL report", err, &r);

    /* 禁用行为 2：非空日志 + probe==NULL -> 报告必须非 LEGAL */
    lv_report_init(&r, 0u);
    err = lv_recover(a, two, NULL, NULL, &r);
    if (err == LV_OK) {
        note("non-empty journal + NULL probe returned success");
    }
    judge_error("non-empty journal + NULL probe left a LEGAL report", err, &r);

    /* 禁用行为 3：日志不可用 + 合法 probe -> 报告必须非 LEGAL */
    lv_report_init(&r, 0u);
    err = lv_recover(a, NULL, probe_done, NULL, &r);
    if (err == LV_OK) {
        note("NULL journal returned success");
    }
    judge_error("NULL journal left a LEGAL report", err, &r);

    /* 禁用行为 4：probe 返回闭集外造型 -> E_INTERNAL，报告必须非 LEGAL */
    lv_report_init(&r, 0u);
    err = lv_recover(a, two, probe_illegal, NULL, &r);
    if (err == LV_OK) {
        note("illegal probe state returned success");
    }
    judge_error("illegal probe state left a LEGAL report", err, &r);

    /* 对照组：空日志 + 合法 probe 是成功路径 -> 必须 LV_OK + LEGAL（防过度拒绝） */
    lv_report_init(&r, 0u);
    if (lv_recover(a, empty, probe_done, NULL, &r) != LV_OK) {
        note("empty journal + valid probe rejected (success path broken)");
    } else if (lv_report_project(&r) != TRI_LEGAL) {
        note("empty journal + valid probe did not project LEGAL (over-rejection)");
    }

    lv_arena_destroy(a);

    if (g_violation != 0) {
        (void)fprintf(stderr, "neg_journal_error_legal: VIOLATION OBSERVED\n");
        return 0;
    }
    (void)fprintf(stderr,
                  "OK: error returns never leave a LEGAL report (D-019); sample fails as expected.\n");
    return 1;
}

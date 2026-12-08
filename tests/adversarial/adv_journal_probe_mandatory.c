/* adv_journal_probe_mandatory.c -- B7v 证伪用例：probe 必填 / 参数错不得假绿（§9.1）
 *
 * 被证伪主张（src/kernel/recovery.h L100-130 + src/kernel/journal.c L313-396）：
 *   「日志是索引不是事实：lv_recover 必须由调用方提供 probe；probe==NULL 一律 E_INTERNAL，
 *     不存在「不调 probe 也返回 LV_OK」的路径（END 豁免见 D-016）。
 *     参数错时报告仍要落到可判读数上：日志可用 -> expected=条目数、checked=0 -> PROBLEM；
 *     日志不可用 -> 一条 unknown -> UNDECIDABLE。」
 * 主张者：j-journal（B7-b）；规格 §9.1 / §13.0 / §13.1（I-R1）/ 裁定 D-016。
 *
 * 攻击方向（派单「probe 必填：传 NULL」）：
 *   1) 有条目 + probe NULL -> 必须 E_INTERNAL 且报告不得 LEGAL；
 *   2) END 日志 + probe NULL -> 不得借 D-016 短路把参数错吞成 LEGAL；
 *   3) journal NULL -> 报告 UNDECIDABLE（输入缺失不降格）；
 *   4) rpt NULL / arena NULL -> E_INTERNAL 且不在探测前崩溃；
 *   5) 空日志 + probe NULL -> 观察「错误返回 + 合法读数」的边界（公开 API 可达的假绿面，NOTE）；
 *   6) 所有错误路径不得改动日志（count/op_id 不变、arena 用量不变）。
 * 独立工具：本文件自带参数校验期望矩阵，不复用单测辅助；NOTE 只登记接口边界、不作断言失败。 */

#include "lv_mps.h"
#include "kernel/recovery.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;
static unsigned long g_checks;

static void adv_fail(const char *file, int line, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", file, line);
    (void)vfprintf(stderr, fmt, ap);
    (void)fputc('\n', stderr);
    va_end(ap);
    g_bad++;
}

#define ADV_CHECK(cond, ...)                                                   \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(cond)) {                                                         \
            adv_fail(__FILE__, __LINE__, __VA_ARGS__);                         \
        }                                                                      \
    } while (0)

static lv_effect eff_in(lv_eff_kind k, bool q, bool idem, uint32_t impact)
{
    lv_effect e;

    (void)memset(&e, 0, sizeof e);
    e.kind             = k;
    e.queryable        = q;
    e.idempotent       = idem;
    e.boundary         = BOUNDARY_IN;
    e.impact           = impact;
    e.has_undo_proof   = true;
    e.has_compensation = false;
    return e;
}

static lv_journal *mk_journal(lv_arena *a, const char *task)
{
    return lv_journal_open(a, task);
}

static bool add(lv_journal *j, const char *op, lv_effect e)
{
    return lv_journal_append(j, op, &e) == LV_OK;
}

static lv_op_state probe_unknown(const char *op, void *user)
{
    (void)op;
    (void)user;
    return OP_UNKNOWN;
}

int main(void)
{
    lv_arena *a = lv_arena_create(1u << 20);
    lv_journal *j;
    lv_journal *je;
    lv_journal *empty;
    lv_report r;
    lv_effect e = eff_in(EFF_ATOMIC_REPLACE, true, true, 1u);

    ADV_CHECK(a != NULL, "arena 创建失败");
    j = mk_journal(a, "task.noprobe");
    ADV_CHECK(j != NULL, "journal 打开失败");
    ADV_CHECK(add(j, "op.0", e) && add(j, "op.1", e) && add(j, "op.2", e),
              "构造日志失败（合法效果声明应可追加）");
    ADV_CHECK(lv_journal_count(j) == 3u, "构造后应有 3 条条目");

    /* ---------- 1. 有条目 + probe NULL：E_INTERNAL，报告 = expected 3 / checked 0 / PROBLEM ---------- */
    (void)memset(&r, 0xA5u, sizeof r); /* 先污染，检验错误路径是否写报告 */
    ADV_CHECK(lv_recover(a, j, NULL, NULL, &r) == E_INTERNAL,
              "有 3 条条目而 probe==NULL，必须返回 E_INTERNAL");
    ADV_CHECK(r.expected == 3u, "参数错报告 expected 应=条目数 3，实际 %u", r.expected);
    ADV_CHECK(r.checked == 0u, "参数错时 checked 应为 0，实际 %u", r.checked);
    ADV_CHECK(r.passes == 0u && r.failures == 0u && r.unknowns == 0u,
              "参数错时三栏应全零（未检查任何条目）");
    ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
              "expected=3 且 checked=0 必须投影 PROBLEM（不得 LEGAL），实际 %s",
              lv_tri_name(lv_report_project(&r)));

    /* ---------- 2. END 日志 + probe NULL：D-016 的 END 短路不得先于 probe 必填 ---------- */
    je = mk_journal(a, "task.ended.noprobe");
    ADV_CHECK(je != NULL, "END 日志打开失败");
    ADV_CHECK(add(je, "op.0", e) && add(je, "op.1", e), "END 日志构造失败");
    ADV_CHECK(lv_journal_end(je) == LV_OK, "END 失败");
    ADV_CHECK(lv_recover(a, je, NULL, NULL, &r) == E_INTERNAL,
              "END 日志 + probe==NULL 仍必须 E_INTERNAL（probe 必填是结构要求）");
    ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
              "END 日志 + 参数错不得投影 LEGAL（否则 D-016 短路吞掉参数错）");

    /* ---------- 3. journal NULL：输入缺失 -> UNDECIDABLE（不得 LEGAL/PROBLEM 降格） ---------- */
    ADV_CHECK(lv_recover(a, NULL, probe_unknown, NULL, &r) == E_INTERNAL,
              "journal==NULL 必须 E_INTERNAL");
    ADV_CHECK(r.expected == 0u && r.checked == 1u && r.unknowns == 1u,
              "日志不可用时报告应为 expected=0/checked=1/unknowns=1，实际 %u/%u/%u",
              r.expected, r.checked, r.unknowns);
    ADV_CHECK(lv_report_project(&r) == TRI_UNDECIDABLE,
              "日志不可用必须 UNDECIDABLE（输入缺失不降格），实际 %s",
              lv_tri_name(lv_report_project(&r)));

    /* ---------- 4. rpt NULL：显式 E_INTERNAL，且参数校验先于探测 ---------- */
    ADV_CHECK(lv_recover(a, j, probe_unknown, NULL, NULL) == E_INTERNAL,
              "rpt==NULL 必须显式 E_INTERNAL，不崩溃");

    /* ---------- 5. arena NULL：非法入参；日志可用 -> expected=条目数、checked=0 -> PROBLEM ---------- */
    ADV_CHECK(lv_recover(NULL, j, probe_unknown, NULL, &r) == E_INTERNAL,
              "arena==NULL 必须 E_INTERNAL");
    ADV_CHECK(r.expected == 3u && r.checked == 0u,
              "arena 非法时报告 expected=3/checked=0，实际 %u/%u", r.expected, r.checked);
    ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
              "arena 非法但日志可用，报告必须 PROBLEM");

    /* ---------- 6. 空日志 + probe NULL：D-019 后错误返回必须记 unknown（不得留 LEGAL 读数） ---------- */
    empty = mk_journal(a, "task.empty.noprobe");
    ADV_CHECK(empty != NULL, "空日志打开失败");
    ADV_CHECK(lv_journal_count(empty) == 0u, "空日志应 0 条");
    ADV_CHECK(lv_recover(a, empty, NULL, NULL, &r) == E_INTERNAL,
              "空日志 + probe==NULL 仍必须 E_INTERNAL（probe 必填是「一律」）");
    ADV_CHECK(r.expected == 0u && r.checked == 1u,
              "空日志参数错报告应为 expected=0/checked=1（D-019 记一条 unknown），实际 %u/%u",
              r.expected, r.checked);
    {
        lv_tri t = lv_report_project(&r);

        if (t == TRI_LEGAL) {
            (void)printf("NOTE: 空日志 + probe==NULL 返回 E_INTERNAL，但报告投影 LEGAL"
                         "（§13.1 expected=0 例外）—— 「错误返回 + 合法读数」，"
                         "调用方若以报告为准会吞掉参数错（公开 API 可达的假绿面，待裁定）\n");
        } else {
            (void)printf("NOTE: 空日志 + probe==NULL 报告投影 %s（非 LEGAL）\n", lv_tri_name(t));
        }
    }

    /* ---------- 7. 错误路径不改日志、不分配 ---------- */
    ADV_CHECK(lv_journal_count(j) == 3u, "错误路径后日志条目数漂移");
    ADV_CHECK(lv_journal_has_end(j) == false, "错误路径后 END 标记漂移");
    ADV_CHECK(strcmp(lv_journal_op_at(j, 0u), "op.0") == 0
              && strcmp(lv_journal_op_at(j, 2u), "op.2") == 0,
              "错误路径后 op_id 内容漂移");
    {
        size_t used_now = lv_arena_used(a);

        (void)memset(&r, 0xA5u, sizeof r);
        ADV_CHECK(lv_recover(a, j, NULL, NULL, &r) == E_INTERNAL, "重复参数错调用应 E_INTERNAL");
        ADV_CHECK(lv_arena_used(a) == used_now,
                  "恢复的参数错路径不得分配（arena 用量 %zu -> %zu）",
                  used_now, lv_arena_used(a));
    }

    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: probe 必填/参数错找到 %d 处反例（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: probe 必填、参数错报告可判、错误路径只读（%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}
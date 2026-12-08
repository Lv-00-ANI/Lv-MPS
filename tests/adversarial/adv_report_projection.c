/* adv_report_projection.c —— A5 证伪攻击用例：主张 6
 *
 * 主张原文：「报告：expected>0 且 checked==0 投影不得为 LEGAL」
 * 主张者：A3（k-report），依据规格 §13.1（空结果必须带预期基数；执行 0 项 / 预期非零 -> 失败）
 * 与 §14.5 I-R1（除 expected==0 外，checked==0 必须产出 unknown 或 failed）。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0（make adversarial 报 PASS）；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md（证伪包报告）与 Makefile 的 adversarial 目标。
 *
 * 攻击方向：expected/checked/failures/unknowns/warnings 全字段边界组合（0/1/极大）、
 *            投影规则逐条核对、失败吸收未知只在投影层、报告对象不得被投影修改、
 *            API 路径（init/fail/unknown/warn）与 NULL 入参。
 */
#include "lv_mps.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;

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

#define ADV_CHECK(cond, ...) \
    do { if (!(cond)) { adv_fail(__FILE__, __LINE__, __VA_ARGS__); } } while (0)

static void set_report(lv_report *r, uint32_t c, uint32_t e, uint32_t f, uint32_t u, uint32_t w)
{
    (void)memset(r, 0, sizeof *r);
    r->checked = c;
    r->expected = e;
    r->failures = f;
    r->unknowns = u;
    r->warnings = w;
}

int main(void)
{
    static const uint32_t ECV[5] = {0u, 1u, 2u, 5u, UINT32_MAX};
    static const uint32_t FUV[3] = {0u, 1u, UINT32_MAX};
    static const uint32_t WV[3] = {0u, 1u, UINT32_MAX};
    size_t ie;
    size_t ic;
    size_t iff;
    size_t iu;
    size_t iw;
    size_t combos = 0u;
    size_t zero_checked_combo = 0u;

    /* ---------- 1. 全字段组合：主张 6 + 规格 §13.0 投影规则逐条核对 ---------- */
    for (ie = 0u; ie < 5u; ++ie) {
        for (ic = 0u; ic < 5u; ++ic) {
            for (iff = 0u; iff < 3u; ++iff) {
                for (iu = 0u; iu < 3u; ++iu) {
                    for (iw = 0u; iw < 3u; ++iw) {
                        lv_report r;
                        lv_report before;
                        lv_tri v;

                        set_report(&r, ECV[ic], ECV[ie], FUV[iff], FUV[iu], WV[iw]);
                        before = r;
                        v = lv_report_project(&r);
                        combos++;

                        /* 投影只读：不得修改报告对象（否则明细丢失/重算） */
                        ADV_CHECK(memcmp(&before, &r, sizeof r) == 0,
                                  "project 修改了报告对象 (c=%u,e=%u,f=%u,u=%u,w=%u)",
                                  r.checked, r.expected, r.failures, r.unknowns, r.warnings);

                        /* 投影规则第 1 行：失败非空 -> 失败（含与未知并存） */
                        if (r.failures != 0u) {
                            ADV_CHECK(v == TRI_PROBLEM,
                                      "failures=%u 时投影必须 PROBLEM，实际 %d", r.failures, (int)v);
                        } else if (r.unknowns != 0u) {
                            /* 投影规则第 2 行：未知非空 -> 无法判定，不得降格为有问题 */
                            ADV_CHECK(v == TRI_UNDECIDABLE,
                                      "failures=0 且 unknowns=%u 时投影必须 UNDECIDABLE，实际 %d",
                                      r.unknowns, (int)v);
                        } else if (r.expected != 0u && r.checked == 0u) {
                            /* 主张 6 核心：空结果 + 有预期基数，不得投影为 LEGAL */
                            zero_checked_combo++;
                            ADV_CHECK(v != TRI_LEGAL,
                                      "expected=%u 且 checked=0 投影为 LEGAL（主张 6 被证伪）",
                                      r.expected);
                            if (v != TRI_PROBLEM) {
                                (void)printf("NOTE: expected=%u, checked=0, 无失败/未知 -> %s"
                                             "（§13.1 表第二行字面为失败，§14.5 允许 unknown 或 failed）\n",
                                             r.expected, lv_tri_name(v));
                            }
                        } else if (r.checked <= r.expected) {
                            /* 一致输入下，无失败无未知 -> 通过 */
                            ADV_CHECK(v == TRI_LEGAL,
                                      "无失败/未知且 checked(%u)<=expected(%u) 时投影必须 LEGAL，实际 %d",
                                      r.checked, r.expected, (int)v);
                        }
                    }
                }
            }
        }
    }
    (void)printf("NOTE: 组合数=%zu，其中 expected>0 且 checked==0 的组合=%zu\n",
                 combos, zero_checked_combo);
    ADV_CHECK(zero_checked_combo > 0u, "枚举未覆盖 expected>0 且 checked==0 的组合（测试自身缺陷）");

    /* ---------- 2. §13.1 三行空结果表的字面判据 ---------- */
    {
        lv_report r;

        /* 执行 0 项，预期基数缺失（0） -> 通过 */
        lv_report_init(&r, 0u);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=0 且 checked=0 必须 LEGAL（§13.1 表第三行）");
        /* 执行 0 项，预期基数非零 -> 失败（不得为 LEGAL；优先 PROBLEM） */
        lv_report_init(&r, 5u);
        ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
                  "expected=5 且 checked=0 不得 LEGAL");
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "expected=5 且 checked=0 应投影 PROBLEM（§13.1 表第二行），实际 %d",
                  (int)lv_report_project(&r));
        /* 预期基数极大 */
        lv_report_init(&r, UINT32_MAX);
        ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
                  "expected=UINT32_MAX 且 checked=0 不得 LEGAL");
        set_report(&r, UINT32_MAX, UINT32_MAX, 0u, 0u, 0u);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=checked=UINT32_MAX 且无失败/未知 必须 LEGAL");
    }

    /* ---------- 3. 失败吸收未知只发生在投影时：报告对象保留三类原始项 ---------- */
    {
        lv_report r;
        lv_tri v;

        lv_report_init(&r, 3u);
        r.checked = 3u;
        lv_report_fail(&r);
        lv_report_unknown(&r);
        lv_report_warn(&r);
        v = lv_report_project(&r);
        ADV_CHECK(v == TRI_PROBLEM, "失败+未知并存必须投影 PROBLEM，实际 %d", (int)v);
        ADV_CHECK(r.failures == 1u && r.unknowns == 1u && r.warnings == 1u,
                  "投影后原始项必须保留（failures=%u unknowns=%u warnings=%u）",
                  r.failures, r.unknowns, r.warnings);
    }

    /* ---------- 4. API 路径：init 清零、三类记录函数计数、NULL 入参不崩溃 ---------- */
    {
        lv_report r;

        lv_report_init(&r, 7u);
        ADV_CHECK(r.expected == 7u && r.checked == 0u && r.failures == 0u
                  && r.unknowns == 0u && r.warnings == 0u,
                  "init(expected) 必须清零其余计数并写入 expected");
        lv_report_init(&r, 0u); /* init 必须复位之前的计数 */
        ADV_CHECK(r.expected == 0u && r.failures == 0u && r.unknowns == 0u && r.warnings == 0u,
                  "再次 init 必须复位全部计数");
        lv_report_init(&r, 2u);
        lv_report_fail(&r);
        lv_report_fail(&r);
        ADV_CHECK(r.failures == 2u, "fail 两次后 failures 必须为 2，实际 %u", r.failures);
        lv_report_unknown(&r);
        ADV_CHECK(r.unknowns == 1u, "unknown 一次后 unknowns 必须为 1");
        lv_report_warn(&r);
        ADV_CHECK(r.warnings == 1u, "warn 一次后 warnings 必须为 1");
        ADV_CHECK(r.checked == 0u, "记录函数不得隐式修改 checked（A3 登记的接口缺口）");
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM, "failures>0 必须 PROBLEM");

        lv_report_init(NULL, 5u);
        lv_report_fail(NULL);
        lv_report_unknown(NULL);
        lv_report_warn(NULL);
        {
            lv_tri v = lv_report_project(NULL);

            ADV_CHECK(v == TRI_LEGAL || v == TRI_PROBLEM || v == TRI_UNDECIDABLE,
                      "project(NULL) 必须返回合法三态值，实际 %d", (int)v);
            (void)printf("NOTE: project(NULL) -> %s（输入缺失语义，主张 6 未覆盖）\n",
                         lv_tri_name(v));
        }
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 6 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 6（expected>0 且 checked==0 不得 LEGAL）未找到反例\n");
    return EXIT_SUCCESS;
}

/* adv_report_warnings.c —— A5 证伪攻击用例：主张 7
 *
 * 主张原文：「警告不改变投影」（规格 §13.0 投影规则末行：警告永不改变状态）
 * 主张者：A3（k-report），依据规格 §13.0「三条投影纪律」第 3 条与 C-原则与裁定 §7 判据
 * （只有警告时投影为 passed；失败/未知并存时仍各自投影）。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0（make adversarial 报 PASS）；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md（证伪包报告）与 Makefile 的 adversarial 目标。
 *
 * 攻击方向：只有警告、警告+未知、警告+失败、警告+失败+未知、
 *            全字段组合下「加警告不改变投影」的不变性、警告计数溢出、API 路径。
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
    static const uint32_t WV[5] = {0u, 1u, 2u, 5u, UINT32_MAX};
    size_t ie;
    size_t ic;
    size_t iff;
    size_t iu;
    size_t iw;
    size_t checked_combos = 0u;

    /* ---------- 1. 不变性：对任意其余字段，加/换警告值不改变投影 ---------- */
    for (ie = 0u; ie < 5u; ++ie) {
        for (ic = 0u; ic < 5u; ++ic) {
            for (iff = 0u; iff < 3u; ++iff) {
                for (iu = 0u; iu < 3u; ++iu) {
                    lv_report base;
                    lv_tri v0;

                    set_report(&base, ECV[ic], ECV[ie], FUV[iff], FUV[iu], 0u);
                    v0 = lv_report_project(&base);
                    for (iw = 1u; iw < 5u; ++iw) {
                        lv_report r = base;
                        lv_tri v;

                        r.warnings = WV[iw];
                        v = lv_report_project(&r);
                        checked_combos++;
                        ADV_CHECK(v == v0,
                                  "警告改变投影：c=%u e=%u f=%u u=%u w=%u -> %d，无警告时 %d",
                                  r.checked, r.expected, r.failures, r.unknowns, r.warnings,
                                  (int)v, (int)v0);
                    }
                }
            }
        }
    }
    ADV_CHECK(checked_combos > 0u, "枚举未执行（测试自身缺陷）");

    /* ---------- 2. 显式组合：只有警告 / 警告+未知 / 警告+失败 / 三者并存 ---------- */
    {
        lv_report r;

        /* 只有警告（checked==expected>0） -> LEGAL */
        set_report(&r, 2u, 2u, 0u, 0u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "只有警告（且 checked>0）必须投影 LEGAL");
        /* 只有警告（expected=0, checked=0） -> LEGAL */
        set_report(&r, 0u, 0u, 0u, 0u, UINT32_MAX);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=0 且只有警告必须投影 LEGAL");
        /* 警告 + 未知 -> UNDECIDABLE（警告不得把未知抬成失败或压成通过） */
        set_report(&r, 2u, 2u, 0u, 1u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_UNDECIDABLE,
                  "警告+未知必须投影 UNDECIDABLE，实际 %d", (int)lv_report_project(&r));
        /* 警告 + 失败 -> PROBLEM */
        set_report(&r, 2u, 2u, 1u, 0u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "警告+失败必须投影 PROBLEM，实际 %d", (int)lv_report_project(&r));
        /* 警告 + 失败 + 未知 -> PROBLEM，且未知项保留 */
        set_report(&r, 2u, 2u, 1u, 1u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "警告+失败+未知必须投影 PROBLEM");
        ADV_CHECK(r.failures == 1u && r.unknowns == 1u,
                  "投影后失败/未知原始项必须保留");
        /* expected>0, checked=0, 只有警告：警告不得掩盖「零检查」（§13.1） */
        set_report(&r, 0u, 3u, 0u, 0u, 9u);
        ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
                  "零检查 + 只有警告不得投影 LEGAL（警告掩盖空结果）");
    }

    /* ---------- 3. API 路径：warn 只递增 warnings，不改变其余字段与投影 ---------- */
    {
        lv_report r;
        lv_report before;
        lv_tri v_before;
        lv_tri v_after;
        size_t i;

        lv_report_init(&r, 4u);
        r.checked = 4u;
        before = r;
        v_before = lv_report_project(&r);
        for (i = 0u; i < 5u; ++i) {
            lv_report_warn(&r);
        }
        v_after = lv_report_project(&r);
        ADV_CHECK(r.warnings == 5u, "warn 5 次后 warnings 应为 5，实际 %u", r.warnings);
        ADV_CHECK(r.checked == before.checked && r.expected == before.expected
                  && r.failures == before.failures && r.unknowns == before.unknowns,
                  "warn 不得修改 checked/expected/failures/unknowns");
        ADV_CHECK(v_after == v_before, "warn 改变了投影（主张 7 被证伪）");

        /* init(expected>0) + 仅警告：投影与不加警告相同，均不得 LEGAL */
        lv_report a;
        lv_report b;

        lv_report_init(&a, 3u);
        lv_report_init(&b, 3u);
        lv_report_warn(&b);
        ADV_CHECK(lv_report_project(&a) == lv_report_project(&b),
                  "API 路径：只有警告与无警告的投影不同");
        ADV_CHECK(lv_report_project(&b) != TRI_LEGAL,
                  "API 路径：expected=3、checked=0 只有警告不得 LEGAL");

        /* 警告计数溢出（UINT32_MAX -> 0）不得改变投影：无符号回绕是已定义行为 */
        set_report(&r, 2u, 2u, 0u, 0u, UINT32_MAX);
        v_before = lv_report_project(&r);
        lv_report_warn(&r);
        v_after = lv_report_project(&r);
        ADV_CHECK(v_after == v_before, "警告计数回绕后投影改变");
        ADV_CHECK(r.warnings == 0u, "warnings 回绕应为 0（无符号数学），实际 %u", r.warnings);
        (void)printf("NOTE: 警告计数 UINT32_MAX 后 warn() 回绕为 0；投影不变（主张 7 不受影响）\n");

        lv_report_warn(NULL);
        lv_report_init(NULL, 1u);
        (void)printf("NOTE: 只有警告 -> passed 需 checked>0；API 无「记一次通过」函数，"
                     "checked 只能由调用方直接写（接口缺口，见报告未判定项）\n");
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 7 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 7（警告不改变投影）未找到反例\n");
    return EXIT_SUCCESS;
}

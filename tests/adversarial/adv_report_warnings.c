/* adv_report_warnings.c —— A5 证伪攻击用例：主张 7
 *
 * 主张原文：「警告不改变投影」（规格 §13.0 投影规则末行：警告永不改变状态）
 * 主张者：A3（k-report），依据规格 §13.0「三条投影纪律」第 3 条与 C-原则与裁定 §7 判据
 * （只有警告时投影为 passed；失败/未知并存时仍各自投影）。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md 与 Makefile 的 adversarial 目标。
 *
 * 契约说明（I-R3，src/lv_mps.h）：checked = passes + failures + unknowns 由 API 维护，
 *   调用方不得直写 checked；每个被检查项恰调用 pass/fail/unknown 之一。
 *   因此本用例用 API 构造状态（旧版「直接写 checked」已按 I-R3 移除）。
 *   A5 早前提出的「无记一次通过函数」接口缺口已被 lead 采纳：新增 lv_report_pass。
 *
 * 攻击方向：只有警告、警告+未知、警告+失败、警告+失败+未知、全组合「加警告不改变投影」、
 *            警告不计入 checked、warnings 计数回绕、API 路径、NULL 入参。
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

/* 只用公开 API 构造状态 */
static void build(lv_report *r, uint32_t expected, uint32_t passes, uint32_t failures,
                  uint32_t unknowns, uint32_t warnings)
{
    uint32_t i;

    lv_report_init(r, expected);
    for (i = 0u; i < passes; ++i) {
        lv_report_pass(r);
    }
    for (i = 0u; i < failures; ++i) {
        lv_report_fail(r);
    }
    for (i = 0u; i < unknowns; ++i) {
        lv_report_unknown(r);
    }
    for (i = 0u; i < warnings; ++i) {
        lv_report_warn(r);
    }
}

int main(void)
{
    static const uint32_t EV[5] = {0u, 1u, 2u, 5u, UINT32_MAX};
    static const uint32_t KV[4] = {0u, 1u, 2u, 5u};
    size_t ie;
    size_t ip;
    size_t iff;
    size_t iu;
    size_t iw;
    size_t invariance_checks = 0u;

    /* ---------- 1. 不变性：对任意其余字段组合，加警告不改变投影 ---------- */
    for (ie = 0u; ie < 5u; ++ie) {
        for (ip = 0u; ip < 4u; ++ip) {
            for (iff = 0u; iff < 4u; ++iff) {
                for (iu = 0u; iu < 4u; ++iu) {
                    lv_report base;
                    lv_tri v0;

                    build(&base, EV[ie], KV[ip], KV[iff], KV[iu], 0u);
                    v0 = lv_report_project(&base);
                    for (iw = 1u; iw < 4u; ++iw) {
                        lv_report r;

                        build(&r, EV[ie], KV[ip], KV[iff], KV[iu], KV[iw]);
                        invariance_checks++;
                        ADV_CHECK(lv_report_project(&r) == v0,
                                  "警告改变投影：expected=%u p=%u f=%u u=%u w=%u -> %d，无警告时 %d",
                                  r.expected, r.passes, r.failures, r.unknowns, r.warnings,
                                  (int)lv_report_project(&r), (int)v0);
                    }
                }
            }
        }
    }
    ADV_CHECK(invariance_checks > 0u, "不变性枚举未执行（测试自身缺陷）");

    /* 警告极大值（等价于调用 warn 2^32 次后的计数状态；warnings 只是计数器，投影不读它） */
    {
        lv_report base;
        lv_report r;

        build(&base, 2u, 2u, 0u, 0u, 0u);
        build(&r, 2u, 2u, 0u, 0u, 0u);
        r.warnings = UINT32_MAX; /* 直接构造边界计数终态，再走投影 */
        ADV_CHECK(lv_report_project(&r) == lv_report_project(&base),
                  "warnings=UINT32_MAX 改变了投影（警告永不改变状态）");
    }

    /* ---------- 2. 显式组合 ---------- */
    {
        lv_report r;

        build(&r, 0u, 0u, 0u, 0u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=0 且只有警告必须投影 LEGAL");
        ADV_CHECK(r.checked == 0u, "只有警告时 checked 必须为 0（warnings 不计入 checked）");

        build(&r, 2u, 2u, 0u, 0u, 5u);
        ADV_CHECK(r.checked == 2u, "两次 pass 后 checked 必须为 2，实际 %u", r.checked);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "checked=expected=2 且只有警告必须投影 LEGAL");
        (void)printf("NOTE: 「只有警告 -> passed」现由 lv_report_pass 构造 checked>0 后验证（接口缺口已补齐）\n");

        build(&r, 2u, 2u, 0u, 1u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_UNDECIDABLE,
                  "警告+未知必须投影 UNDECIDABLE，实际 %d", (int)lv_report_project(&r));

        build(&r, 2u, 2u, 1u, 0u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "警告+失败必须投影 PROBLEM，实际 %d", (int)lv_report_project(&r));

        build(&r, 2u, 2u, 1u, 1u, 5u);
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "警告+失败+未知必须投影 PROBLEM");
        ADV_CHECK(r.failures == 1u && r.unknowns == 1u,
                  "投影后失败/未知原始项必须保留");

        build(&r, 3u, 0u, 0u, 0u, 9u);
        ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
                  "零检查 + 只有警告不得投影 LEGAL（警告不得掩盖空结果）");
    }

    /* ---------- 3. API 路径：warn 只递增 warnings，不影响 checked 与投影 ---------- */
    {
        lv_report r;
        lv_report before;
        lv_tri v_before;
        lv_tri v_after;
        uint32_t i;

        build(&r, 2u, 2u, 0u, 0u, 0u);
        before = r;
        v_before = lv_report_project(&r);
        for (i = 0u; i < 5u; ++i) {
            lv_report_warn(&r);
        }
        v_after = lv_report_project(&r);
        ADV_CHECK(r.warnings == 5u, "warn 5 次后 warnings 应为 5，实际 %u", r.warnings);
        ADV_CHECK(r.checked == before.checked && r.passes == before.passes
                  && r.failures == before.failures && r.unknowns == before.unknowns,
                  "warn 不得修改 checked/passes/failures/unknowns");
        ADV_CHECK(v_after == v_before, "warn 改变了投影（主张 7 被证伪）");

        /* warnings 计数回绕（UINT32_MAX -> 0）不得改变投影：无符号回绕是已定义行为 */
        build(&r, 2u, 2u, 0u, 0u, 0u);
        r.warnings = UINT32_MAX;
        v_before = lv_report_project(&r);
        lv_report_warn(&r);
        v_after = lv_report_project(&r);
        ADV_CHECK(r.warnings == 0u, "warnings 回绕后应为 0（无符号数学），实际 %u", r.warnings);
        ADV_CHECK(v_after == v_before, "警告计数回绕后投影改变");
        ADV_CHECK(r.checked == 2u, "警告计数回绕影响了 checked（warnings 不得计入 checked）");

        lv_report_warn(NULL);
        lv_report_init(NULL, 1u);
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 7 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 7（警告不改变投影）未找到反例\n");
    return EXIT_SUCCESS;
}

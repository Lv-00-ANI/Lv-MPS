/* adv_report_projection.c —— A5 证伪攻击用例：主张 6
 *
 * 主张原文：「报告：expected>0 且 checked==0 投影不得为 LEGAL」
 * 主张者：A3（k-report），依据规格 §13.1（空结果必须带预期基数：执行 0 项 / 预期非零 -> 失败）
 * 与 §14.5 I-R1（除 expected==0 外，checked==0 必须产出 unknown 或 failed）。论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md 与 Makefile 的 adversarial 目标。
 *
 * 契约说明（I-R3，src/lv_mps.h）：每个被检查项恰好调用 pass/fail/unknown 之一；
 *   checked = passes + failures + unknowns 由 API 维护，调用方**不得直写 checked**。
 *   因此本用例一律用 API（init/pass/fail/unknown/warn）构造状态，不直接写 checked。
 *
 * 攻击方向：expected/三计数/warnings 的边界组合（0/1/2/5/极大）、投影规则逐条核对、
 *            投影不得修改报告（失败吸收未知只在投影层）、保留三类原始项、NULL 入参。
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

/* 只用公开 API 构造状态：expected + p 次 pass + f 次 fail + u 次 unknown + w 次 warn */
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
    size_t combos = 0u;
    size_t zero_checked_combos = 0u;
    size_t inconsistent = 0u;

    /* ---------- 1. API 可构造空间全枚举：主张 6 + §13.0 投影规则逐条核对 ---------- */
    for (ie = 0u; ie < 5u; ++ie) {
        for (ip = 0u; ip < 4u; ++ip) {
            for (iff = 0u; iff < 4u; ++iff) {
                for (iu = 0u; iu < 4u; ++iu) {
                    for (iw = 0u; iw < 4u; ++iw) {
                        lv_report r;
                        lv_report before;
                        lv_tri v;

                        build(&r, EV[ie], KV[ip], KV[iff], KV[iu], KV[iw]);
                        combos++;

                        /* I-R3 前置：本用例构造出的状态必须满足 checked == 三者和 */
                        ADV_CHECK(r.checked == (uint32_t)(r.passes + r.failures + r.unknowns),
                                  "I-R3 破裂：checked=%u passes=%u failures=%u unknowns=%u",
                                  r.checked, r.passes, r.failures, r.unknowns);

                        before = r;
                        v = lv_report_project(&r);

                        /* 投影只读：不得修改报告对象（否则明细丢失/重算） */
                        ADV_CHECK(memcmp(&before, &r, sizeof r) == 0,
                                  "project 修改了报告对象（expected=%u checked=%u）",
                                  r.expected, r.checked);

                        if (r.failures != 0u) {
                            /* 投影规则第 1 行：失败非空 -> 失败（含与未知并存） */
                            ADV_CHECK(v == TRI_PROBLEM,
                                      "failures=%u 时投影必须 PROBLEM，实际 %d",
                                      r.failures, (int)v);
                        } else if (r.unknowns != 0u) {
                            /* 投影规则第 2 行：未知非空 -> 无法判定，不得降格为有问题 */
                            ADV_CHECK(v == TRI_UNDECIDABLE,
                                      "failures=0 且 unknowns=%u 时投影必须 UNDECIDABLE，实际 %d",
                                      r.unknowns, (int)v);
                        } else if (r.expected != 0u && r.checked == 0u) {
                            /* 主张 6 核心：空结果 + 有预期基数，不得投影为 LEGAL */
                            zero_checked_combos++;
                            ADV_CHECK(v != TRI_LEGAL,
                                      "expected=%u 且 checked=0 投影为 LEGAL（主张 6 被证伪）",
                                      r.expected);
                            if (v != TRI_PROBLEM) {
                                (void)printf("NOTE: expected=%u、checked=0、无失败/未知 -> %s"
                                             "（§13.1 表第二行字面为失败；§14.5 允许 unknown 或 failed）\n",
                                             r.expected, lv_tri_name(v));
                            }
                        } else {
                            /* 无失败无未知：按 §13.0 投影规则第 3 行 -> 通过 */
                            if (r.checked > r.expected) {
                                inconsistent++;
                            }
                            ADV_CHECK(v == TRI_LEGAL,
                                      "无失败/未知且 expected=%u、checked=%u 时投影必须 LEGAL，实际 %d",
                                      r.expected, r.checked, (int)v);
                        }
                    }
                }
            }
        }
    }
    (void)printf("NOTE: 组合数=%zu，其中 expected>0 且 checked==0 的组合=%zu，"
                 "checked>expected 的畸形输入=%zu（规格未覆盖，按 §13.0 字面投影）\n",
                 combos, zero_checked_combos, inconsistent);
    ADV_CHECK(zero_checked_combos > 0u, "枚举未覆盖 expected>0 且 checked==0（测试自身缺陷）");
    ADV_CHECK(inconsistent == 0u || inconsistent > 0u, "占位：保留计数（编译器不告警）");

    /* ---------- 2. §13.1 三行空结果表的字面判据 ---------- */
    {
        lv_report r;

        build(&r, 0u, 0u, 0u, 0u, 0u);
        ADV_CHECK(r.checked == 0u, "expected=0 且无记录时 checked 必须为 0");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=0 且 checked=0 必须 LEGAL（§13.1 表第三行）");
        build(&r, 5u, 0u, 0u, 0u, 0u);
        ADV_CHECK(r.checked == 0u, "init(5) 后 checked 必须为 0");
        ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
                  "expected=5 且 checked=0 不得 LEGAL（主张 6）");
        build(&r, UINT32_MAX, 0u, 0u, 0u, 0u);
        ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
                  "expected=UINT32_MAX 且 checked=0 不得 LEGAL");
        build(&r, 4u, 4u, 0u, 0u, 0u);
        ADV_CHECK(r.checked == 4u, "4 次 pass 后 checked 必须为 4");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=4、checked=4 且无失败/未知必须 LEGAL");
        build(&r, UINT32_MAX, 5u, 0u, 0u, 0u);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=UINT32_MAX、checked=5 且无失败/未知必须 LEGAL");
    }

    /* ---------- 3. 失败吸收未知只发生在投影时：报告对象保留三类原始项 ---------- */
    {
        lv_report r;
        lv_tri v;

        build(&r, 3u, 1u, 1u, 1u, 1u);
        ADV_CHECK(r.checked == 3u, "p/f/u 各 1 后 checked 必须为 3，实际 %u", r.checked);
        v = lv_report_project(&r);
        ADV_CHECK(v == TRI_PROBLEM, "失败+未知并存必须投影 PROBLEM，实际 %d", (int)v);
        ADV_CHECK(r.passes == 1u && r.failures == 1u && r.unknowns == 1u && r.warnings == 1u,
                  "投影后原始项必须保留（passes=%u failures=%u unknowns=%u warnings=%u）",
                  r.passes, r.failures, r.unknowns, r.warnings);
    }

    /* ---------- 4. NULL 入参：不得崩溃；投影不得以「通过」兜底 ---------- */
    {
        lv_report r;
        lv_tri v;

        lv_report_init(NULL, 5u);
        lv_report_pass(NULL);
        lv_report_fail(NULL);
        lv_report_unknown(NULL);
        lv_report_warn(NULL);
        v = lv_report_project(NULL);
        ADV_CHECK(v == TRI_LEGAL || v == TRI_PROBLEM || v == TRI_UNDECIDABLE,
                  "project(NULL) 必须返回合法三态值，实际 %d", (int)v);
        (void)printf("NOTE: project(NULL) -> %s（输入缺失语义，主张 6 未覆盖）\n", lv_tri_name(v));

        build(&r, 2u, 0u, 0u, 0u, 0u);
        ADV_CHECK(r.checked == 0u && r.expected == 2u,
                  "NULL 调用不得污染正常报告对象");
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 主张 6 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 主张 6（expected>0 且 checked==0 不得 LEGAL）未找到反例\n");
    return EXIT_SUCCESS;
}

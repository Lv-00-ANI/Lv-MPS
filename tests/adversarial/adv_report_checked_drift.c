/* adv_report_checked_drift.c —— A5 证伪攻击用例：新增不变量 I-R3（checked 漂移）
 *
 * 主张原文（I-R3，src/lv_mps.h 23:22 新增，采纳自 A5 的接口缺口提议）：
 *   「checked == passes + failures + unknowns；warnings 不得计入 checked；
 *     每个被检查项恰好调用 pass / fail / unknown 三者之一。」
 * 主张者：A3（k-report 实现方）+ 协调者 lead（I-R3 的采纳与规格化）。
 * 依据：规格 §13.1（报告结构必须含 checked/expected 与三类原始项）、§14.5 I-R1。
 * 论域版本：DOMAIN-1。
 *
 * 【目录语义】tests/adversarial/ 的约定：本文件**必须 PASS**（退出码 0 = 断言全部成立）。
 *   实现正确 → 退出码 0；实现有 bug → 退出码非 0（make adversarial 报 BUG FOUND）。
 *   依据：audit/report-A5.md 与 Makefile 的 adversarial 目标。
 *
 * 攻击方向：三者和、warnings 不计入、init 清 passes、逐函数增量、
 *            2^32 边界回绕（直接构造等价终态 + 再调 API）、随机序列、NULL 入参、
 *            与主张 6（expected>0 且 checked==0 不得 LEGAL）的联动。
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

/* I-R3 的右侧：三个「已检查项」计数之和（uint32 无符号回绕是已定义行为） */
static uint32_t sum3(const lv_report *r)
{
    return (uint32_t)(r->passes + r->failures + r->unknowns);
}

static void check_invariant(const lv_report *r, const char *where)
{
    ADV_CHECK(r->checked == sum3(r),
              "I-R3 破裂于 %s：checked=%u，passes+failures+unknowns=%u"
              "（passes=%u failures=%u unknowns=%u warnings=%u）",
              where, r->checked, sum3(r), r->passes, r->failures, r->unknowns, r->warnings);
}

int main(void)
{
    /* ---------- 1. init：四个计数器（含 passes）与 expected/warnings 全部复位 ---------- */
    {
        lv_report r;

        (void)memset(&r, 0xA5, sizeof r); /* 先污染，检验 init 是否真的逐字段写 */
        lv_report_init(&r, 7u);
        ADV_CHECK(r.checked == 0u && r.passes == 0u && r.failures == 0u
                  && r.unknowns == 0u && r.warnings == 0u,
                  "init 后四个计数器必须全 0：checked=%u passes=%u failures=%u unknowns=%u warnings=%u",
                  r.checked, r.passes, r.failures, r.unknowns, r.warnings);
        ADV_CHECK(r.expected == 7u, "init(expected) 必须写入 expected，实际 %u", r.expected);
        check_invariant(&r, "init");
    }

    /* ---------- 2. 逐函数增量：pass/fail/unknown 各自 +1 且 checked +1；warn 不计入 ---------- */
    {
        lv_report r;
        lv_report before;

        lv_report_init(&r, 2u);
        before = r;
        lv_report_pass(&r);
        ADV_CHECK(r.passes == 1u && r.failures == 0u && r.unknowns == 0u && r.warnings == 0u,
                  "pass 一次后 passes=1、其余计数不得变化");
        ADV_CHECK(r.checked == 1u, "pass 一次后 checked 必须为 1，实际 %u", r.checked);
        check_invariant(&r, "pass x1");
        lv_report_fail(&r);
        ADV_CHECK(r.failures == 1u && r.checked == 2u,
                  "fail 一次后 failures=1 且 checked=2，实际 failures=%u checked=%u",
                  r.failures, r.checked);
        check_invariant(&r, "fail x1");
        lv_report_unknown(&r);
        ADV_CHECK(r.unknowns == 1u && r.checked == 3u,
                  "unknown 一次后 unknowns=1 且 checked=3，实际 unknowns=%u checked=%u",
                  r.unknowns, r.checked);
        check_invariant(&r, "unknown x1");
        before = r;
        lv_report_warn(&r);
        ADV_CHECK(r.warnings == 1u, "warn 一次后 warnings 必须为 1，实际 %u", r.warnings);
        ADV_CHECK(r.checked == before.checked && r.passes == before.passes
                  && r.failures == before.failures && r.unknowns == before.unknowns,
                  "warn 不得改变 checked 或三个已检查项计数（warnings 不计入 checked）");
        check_invariant(&r, "warn x1");
    }

    /* ---------- 3. 只有警告：checked 必须保持 0，warnings 不得污染 I-R3 ---------- */
    {
        lv_report r;
        uint32_t i;

        lv_report_init(&r, 0u);
        for (i = 0u; i < 1000u; ++i) {
            lv_report_warn(&r);
        }
        ADV_CHECK(r.warnings == 1000u, "warn 1000 次后 warnings 应为 1000，实际 %u", r.warnings);
        ADV_CHECK(r.checked == 0u && r.passes == 0u && r.failures == 0u && r.unknowns == 0u,
                  "只有警告时 checked/passes/failures/unknowns 必须全 0（warnings 不计入 checked）");
        check_invariant(&r, "warn x1000");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=0 且只有警告必须投影 LEGAL");
    }

    /* ---------- 4. 混算 + 随机序列：每一步后 I-R3 必须成立 ---------- */
    {
        lv_report r;
        uint32_t i;
        uint64_t seed = 0x1234567789ABCDEFull;

        lv_report_init(&r, 5000u);
        for (i = 0u; i < 5u; ++i) {
            lv_report_pass(&r);
            lv_report_fail(&r);
            lv_report_unknown(&r);
            lv_report_warn(&r);
        }
        check_invariant(&r, "混算 5 轮");
        ADV_CHECK(r.checked == 15u && r.passes == 5u && r.failures == 5u && r.unknowns == 5u,
                  "混算 5 轮后应为 5/5/5 且 checked=15");

        lv_report_init(&r, 20000u);
        for (i = 0u; i < 20000u; ++i) {
            seed = seed * 6364136223846793005ull + 1442695040888963407ull;
            switch ((unsigned)((seed >> 33) % 4u)) {
            case 0u: lv_report_pass(&r); break;
            case 1u: lv_report_fail(&r); break;
            case 2u: lv_report_unknown(&r); break;
            default: lv_report_warn(&r); break;
            }
        }
        check_invariant(&r, "随机 20000 次");
        ADV_CHECK(r.checked == (uint32_t)(r.passes + r.failures + r.unknowns),
                  "随机序列后 I-R3 的 checked 漂移");
    }

    /* ---------- 5. 2^32 边界回绕：直接构造「调用 2^32 次后」的终态，再调一次 API ----------
     * 说明：连续调用 pass() 4×10^9 次不现实；直接写入计数器的等价终态是同一状态的先验值，
     * 用于检验 API 在无符号回绕处的算术一致性（checked 与三者和必须同回绕）。
     */
    {
        lv_report r;

        /* pass 回绕：passes 从 UINT32_MAX-2 起，三者和恰为 UINT32_MAX（不溢出） */
        (void)memset(&r, 0, sizeof r);
        r.expected = 5u;
        r.passes = UINT32_MAX - 2u;
        r.failures = 1u;
        r.unknowns = 1u;
        r.checked = (uint32_t)(r.passes + r.failures + r.unknowns); /* = UINT32_MAX */
        check_invariant(&r, "边界初值(s=MAX-2,f=1,u=1)");
        lv_report_pass(&r); /* passes=MAX-1；和=MAX+1 -> 回绕 0；checked 也必须回绕 0 */
        check_invariant(&r, "边界 pass#1");
        ADV_CHECK(r.checked == (uint32_t)0u,
                  "三者和为 UINT32_MAX 时再 pass 一次，checked 应回绕为 0，实际 %u", r.checked);
        lv_report_pass(&r); /* passes=MAX；和=0+1+1=... 计算：MAX + 1 + 1 = 2 (mod 2^32) */
        check_invariant(&r, "边界 pass#2");
        lv_report_pass(&r); /* passes 回绕 0；和=2；checked 应=2 */
        check_invariant(&r, "边界 pass#3");
        ADV_CHECK(r.passes == 0u && r.checked == 2u,
                  "passes 回绕后 passes=0、checked=2(=(f+u)+回绕 passes)，实际 passes=%u checked=%u",
                  r.passes, r.checked);

        /* failures 回绕 */
        (void)memset(&r, 0, sizeof r);
        r.expected = 1u;
        r.failures = UINT32_MAX;
        r.checked = UINT32_MAX;
        lv_report_fail(&r);
        check_invariant(&r, "failures 回绕");
        ADV_CHECK(r.failures == 0u && r.checked == 0u,
                  "failures 回绕后 failures=0 且 checked=0，实际 failures=%u checked=%u",
                  r.failures, r.checked);

        /* unknowns 回绕 */
        (void)memset(&r, 0, sizeof r);
        r.expected = 1u;
        r.unknowns = UINT32_MAX;
        r.checked = UINT32_MAX;
        lv_report_unknown(&r);
        check_invariant(&r, "unknowns 回绕");
        ADV_CHECK(r.unknowns == 0u && r.checked == 0u,
                  "unknowns 回绕后 unknowns=0 且 checked=0，实际 unknowns=%u checked=%u",
                  r.unknowns, r.checked);

        /* warnings 在上界：warn 回绕不得改变 checked */
        (void)memset(&r, 0, sizeof r);
        r.expected = 0u;
        r.warnings = UINT32_MAX;
        r.checked = 0u;
        lv_report_warn(&r);
        ADV_CHECK(r.warnings == 0u, "warnings 回绕后应为 0，实际 %u", r.warnings);
        ADV_CHECK(r.checked == 0u, "warnings 回绕影响了 checked（warnings 不得计入 checked）");
        check_invariant(&r, "warnings 回绕");
    }

    /* ---------- 6. 与主张 6 联动：checked 由 API 派生后，空检查仍不得 LEGAL ---------- */
    {
        lv_report r;
        uint32_t i;

        lv_report_init(&r, 3u);
        ADV_CHECK(r.checked == 0u, "init(3) 后 checked 必须为 0");
        ADV_CHECK(lv_report_project(&r) != TRI_LEGAL,
                  "expected=3 且 checked=0 不得投影 LEGAL（主张 6 的 I-R3 侧）");
        ADV_CHECK(lv_report_project(&r) == TRI_PROBLEM,
                  "expected=3 且 checked=0 应投影 PROBLEM（§13.1 表第二行），实际 %d",
                  (int)lv_report_project(&r));
        for (i = 0u; i < 3u; ++i) {
            lv_report_pass(&r);
        }
        ADV_CHECK(r.checked == 3u, "3 次 pass 后 checked 必须为 3，实际 %u", r.checked);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "expected=3、checked=3 且无失败/未知必须 LEGAL");
        check_invariant(&r, "3 pass");
    }

    /* ---------- 7. 绕过 API 直写字段（篡改 checked/passes）：投影不得假绿 ---------- */
    {
        lv_report r;
        lv_report tampered;

        lv_report_init(&r, 2u);
        lv_report_pass(&r);
        lv_report_pass(&r);
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "合法 I-R3 状态（checked=2=passes）应投影 LEGAL");
        tampered = r;
        tampered.checked = 0u; /* 直写 checked，破坏 I-R3 */
        ADV_CHECK(lv_report_project(&tampered) != TRI_LEGAL,
                  "checked 被直写篡改（0 != passes 2）后投影仍 LEGAL（假绿）");
        tampered = r;
        tampered.passes = 0u; /* 直写 passes，破坏 I-R3 */
        ADV_CHECK(lv_report_project(&tampered) != TRI_LEGAL,
                  "passes 被直写篡改（I-R3 不成立）后投影仍 LEGAL（假绿）");
        ADV_CHECK(lv_report_project(&r) == TRI_LEGAL,
                  "篡改副本不得影响原报告对象");
    }

    /* ---------- 8. NULL 入参：不得崩溃（void 函数零变更策略） ---------- */
    lv_report_init(NULL, 5u);
    lv_report_pass(NULL);
    lv_report_fail(NULL);
    lv_report_unknown(NULL);
    lv_report_warn(NULL);
    {
        lv_tri v = lv_report_project(NULL);

        ADV_CHECK(v == TRI_LEGAL || v == TRI_PROBLEM || v == TRI_UNDECIDABLE,
                  "project(NULL) 必须返回合法三态值，实际 %d", (int)v);
        (void)printf("NOTE: project(NULL) -> %s\n", lv_tri_name(v));
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: I-R3 找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: I-R3（checked == passes+failures+unknowns、warnings 不计入）未找到反例\n");
    return EXIT_SUCCESS;
}

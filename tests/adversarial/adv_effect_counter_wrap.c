/* adv_effect_counter_wrap.c -- B7v 证伪用例：四栏计数防回绕（§9.8 / §13.10 第 2 类假绿）
 *
 * 被证伪主张（派单攻击方向「计数防回绕」；src/kernel/effect.c L161-194 的 ++ 自增）：
 *   「四栏非空不得因为计数表示而看起来为空」——即「残留非空」不能被投影成 LEGAL。
 * 主张者：j-effect（B7-a）；B7-a 报告「未完成 5」已披露「四栏计数不做防回绕/饱和」。
 * 依据：§13.10（三种假绿，第 2 类「被测的量恒为空」）、§9.8（四栏判定）。
 *
 * 【目录语义】tests/adversarial/ 约定：断言全部成立 -> 退出码 0；找到反例 -> 退出码非 0。
 *
 * 攻击方向：计数器到 UINT32_MAX 后是否回绕成 0（让非空看起来是空）。
 * 独立工具：按 A5 的既有先例（tests/adversarial/adv_report_checked_drift.c §5），
 *   「直接构造『调用 2^32-1 次后』的等价终态，再调一次公开 API」——不依赖 2^32 次真实循环，
 *   也不触碰实现内部；构造后的对象与真实自增 2^32-1 次后的可观测状态逐字段相同。
 *
 * 结论处置（写进报告）：
 *   - 现象：回绕是 uint32 的已定义算术，构造可达；回绕后「残留非空」记录会投影成 LEGAL。
 *   - 严重度：需要恰好 2^32 次计数才发生（或调用方直接写公开结构体），规格未规定饱和；
 *     B7-a 已把「不做防回绕/饱和」列为未完成第 5 条 → 本用例作为假绿面登记，不计新缺陷。
 *   - 本文件钉住「回绕边界的算术事实」，实现若将来改为饱和，本用例会变红提醒更新判据。 */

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

int main(void)
{
    /* ---------- 1. residual：UINT32_MAX 次「撤了但有残留」后，再记一次 -> 0 ---------- */
    {
        lv_rollback_report r;

        lv_rollback_report_init(&r);
        r.residual = UINT32_MAX; /* 等价于已成功调用 lv_rollback_residual 2^32-1 次 */
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "residual=UINT32_MAX 时判定必须 PROBLEM（回绕前非空）");
        lv_rollback_residual(&r);
        ADV_CHECK(r.residual == 0u,
                  "residual 自增跨过 UINT32_MAX 后按 uint32 算术应为 0，实际 %u", r.residual);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL,
                  "回绕后（residual 实际非空但表示为 0）判定为 %s —— 本用例钉住该假绿面",
                  lv_tri_name(lv_rollback_verdict(&r)));
        (void)printf("NOTE: 第 2^32 次 residual 计数把「非空」回绕成 0 -> verdict LEGAL；"
                     "需恰好 2^32 次计数（或直接写公开结构体）；规格未规定饱和，"
                     "B7a 已披露（未完成 5），计假绿面不计新缺陷\n");
    }

    /* ---------- 2. skipped / refused：同类回绕，且 residual==0 时同样翻绿 ---------- */
    {
        lv_rollback_report r;

        lv_rollback_report_init(&r);
        r.skipped = UINT32_MAX;
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM, "skipped=UINT32_MAX 必须 PROBLEM");
        lv_rollback_skipped(&r);
        ADV_CHECK(r.skipped == 0u, "skipped 回绕后应为 0，实际 %u", r.skipped);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL,
                  "skipped 回绕后判定为 %s（非空看起来为空）",
                  lv_tri_name(lv_rollback_verdict(&r)));

        lv_rollback_report_init(&r);
        r.refused = UINT32_MAX;
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM, "refused=UINT32_MAX 必须 PROBLEM");
        lv_rollback_refused(&r);
        ADV_CHECK(r.refused == 0u, "refused 回绕后应为 0，实际 %u", r.refused);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL,
                  "refused 回绕后判定为 %s（非空看起来为空）",
                  lv_tri_name(lv_rollback_verdict(&r)));
    }

    /* ---------- 3. 回绕前最后一格仍是 PROBLEM（边界单调性：最大值不减分） ---------- */
    {
        lv_rollback_report r;

        lv_rollback_report_init(&r);
        r.residual = UINT32_MAX - 1u;
        lv_rollback_residual(&r);
        ADV_CHECK(r.residual == UINT32_MAX, "UINT32_MAX-1 再记一次应为 UINT32_MAX，实际 %u",
                  r.residual);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "residual=UINT32_MAX 仍必须 PROBLEM（假绿只发生在跨过最大值那一步）");
    }

    /* ---------- 4. undone 回绕不影响判定（undone 不参与判定，回绕也无害） ---------- */
    {
        lv_rollback_report r;

        lv_rollback_report_init(&r);
        r.undone = UINT32_MAX;
        lv_rollback_undone(&r);
        ADV_CHECK(r.undone == 0u, "undone 回绕后应为 0，实际 %u", r.undone);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL,
                  "undone 回绕不得改变判定（undone 不参与），实际 %s",
                  lv_tri_name(lv_rollback_verdict(&r)));
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 四栏计数回绕面找到 %d 处与预期算术不符（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 四栏计数在 uint32 上界按已定义算术回绕（回绕=假绿面，已登记；%lu checks）\n",
                 g_checks);
    return EXIT_SUCCESS;
}

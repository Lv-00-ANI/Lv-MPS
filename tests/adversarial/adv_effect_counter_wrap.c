/* adv_effect_counter_wrap.c -- B7v 证伪用例：四栏计数防回绕（§9.8 / §13.10 第 2 类假绿）
 *
 * 被证伪主张（派单攻击方向「计数防回绕」；src/kernel/effect.c L161-194 的 ++ 自增）：
 *   「四栏非空不得因为计数表示而看起来为空」——即「残留非空」不能被投影成 LEGAL。
 * 主张者：j-effect（B7-a）；B7-a 报告「未完成 5」曾披露「四栏计数不做防回绕/饱和」。
 * 依据：§13.10（三种假绿，第 2 类「被测的量恒为空」）、§9.8（四栏判定）。
 *
 * 【裁定同步】D-021（协调者）：四栏计数**饱和到 UINT32_MAX，不回绕**。
 *   本文件原按 uint32 回绕写期望（回绕后应为 0、投影翻成 LEGAL），即「裁定前行为」；
 *   协调者授权 j-effect 只改 7 处期望值（0 -> UINT32_MAX；对应判定 LEGAL -> PROBLEM），
 *   攻击构造、断言结构、其它用例一律未改。本文件现钉住**饱和语义**。
 *
 * 【目录语义】tests/adversarial/ 约定：断言全部成立 -> 退出码 0；找到反例 -> 退出码非 0。
 *
 * 攻击方向：计数器到 UINT32_MAX 后是否回绕成 0（让非空看起来是空）——D-021 后
 * 正确行为是保持 UINT32_MAX，本文件断言饱和、并断言非空永不投影成 LEGAL。
 * 独立工具：按 A5 的既有先例（tests/adversarial/adv_report_checked_drift.c §5），
 *   「直接构造『调用 2^32-1 次后』的等价终态，再调一次公开 API」——不依赖 2^32 次真实循环，
 *   也不触碰实现内部；构造后的对象与真实自增 2^32-1 次后的可观测状态逐字段相同。
 *
 * 结论处置（写进报告）：
 *   - 裁定前现象：回绕是 uint32 的已定义算术，构造可达；回绕后「残留非空」记录会投影成 LEGAL。
 *   - 处置：D-021 裁定**饱和到 UINT32_MAX、不回绕**，回绕假绿面关闭；
 *     本文件期望值已按裁定同步（只改期望值，未改攻击构造与断言结构）。
 *   - 本文件钉住「饱和语义」：四个计数器到上界后保持，非空永不投影成 LEGAL。 */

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
    /* ---------- 1. residual：UINT32_MAX 次「撤了但有残留」后，再记一次 -> 保持 UINT32_MAX ---------- */
    {
        lv_rollback_report r;

        lv_rollback_report_init(&r);
        r.residual = UINT32_MAX; /* 等价于已成功调用 lv_rollback_residual 2^32-1 次 */
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "residual=UINT32_MAX 时判定必须 PROBLEM（回绕前非空）");
        lv_rollback_residual(&r);
        ADV_CHECK(r.residual == UINT32_MAX,
                  "D-021：residual 饱和到 UINT32_MAX 后必须保持，实际 %u", r.residual);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "D-021：饱和后 residual 仍非空，判定必须 PROBLEM，实际 %s",
                  lv_tri_name(lv_rollback_verdict(&r)));
        (void)printf("NOTE: D-021 裁定四栏计数饱和到 UINT32_MAX；第 2^32 次 residual 计数"
                     "保持 UINT32_MAX，非空不会看起来为空（回绕假绿面已由饱和关闭）\n");
    }

    /* ---------- 2. skipped / refused：同类饱和，非空不得翻绿 ---------- */
    {
        lv_rollback_report r;

        lv_rollback_report_init(&r);
        r.skipped = UINT32_MAX;
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM, "skipped=UINT32_MAX 必须 PROBLEM");
        lv_rollback_skipped(&r);
        ADV_CHECK(r.skipped == UINT32_MAX,
                  "D-021：skipped 饱和后应为 UINT32_MAX，实际 %u", r.skipped);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "D-021：skipped 饱和后仍非空，判定必须 PROBLEM，实际 %s",
                  lv_tri_name(lv_rollback_verdict(&r)));

        lv_rollback_report_init(&r);
        r.refused = UINT32_MAX;
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM, "refused=UINT32_MAX 必须 PROBLEM");
        lv_rollback_refused(&r);
        ADV_CHECK(r.refused == UINT32_MAX,
                  "D-021：refused 饱和后应为 UINT32_MAX，实际 %u", r.refused);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "D-021：refused 饱和后仍非空，判定必须 PROBLEM，实际 %s",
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

    /* ---------- 4. undone 饱和不影响判定（undone 不参与判定） ---------- */
    {
        lv_rollback_report r;

        lv_rollback_report_init(&r);
        r.undone = UINT32_MAX;
        lv_rollback_undone(&r);
        ADV_CHECK(r.undone == UINT32_MAX,
                  "D-021：undone 饱和后应为 UINT32_MAX，实际 %u", r.undone);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL,
                  "undone 回绕不得改变判定（undone 不参与），实际 %s",
                  lv_tri_name(lv_rollback_verdict(&r)));
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 四栏计数回绕面找到 %d 处与预期算术不符（%lu checks）\n",
                      g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 四栏计数饱和到 UINT32_MAX（D-021）；非空不会投影成 LEGAL（%lu checks）\n",
                 g_checks);
    return EXIT_SUCCESS;
}

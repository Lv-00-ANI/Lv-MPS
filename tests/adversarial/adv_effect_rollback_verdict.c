/* adv_effect_rollback_verdict.c -- B7v 证伪用例：四栏撤销报告与判定（§9.8）
 *
 * 被证伪主张（src/kernel/recovery.h L162-177 + src/kernel/effect.c L147-221）：
 *   「四栏报告不设总数；判定 = 残留为空等价于 skipped 与 refused 皆为零。
 *     residual>0 -> PROBLEM；skipped>0 且 residual==0 -> PROBLEM；
 *     refused>0 且 residual==0 -> PROBLEM；undone 不参与判定；NULL -> UNDECIDABLE。」
 * 主张者：j-effect（B7-a）；规格 §9.8（逐字判据）与 §13.0（无法判定不降格）。
 *
 * 攻击方向（派单钉住）：
 *   1) 只测 residual 的实现会漏 —— 构造 skipped>0 且 residual==0、refused>0 且 residual==0；
 *   2) 四栏独立计数、不互相影响、不设总数；
 *   3) 判定等价关系的小网格穷举（0..2 四维）+ undone 不参与；
 *   4) NULL 报告 -> UNDECIDABLE（不得降格成 LEGAL/PROBLEM）；
 *   5) §13.10 第 2 类假绿面：全零无法区分「无需撤销」与「撤销根本没执行」（G49 已登记，NOTE）。
 * 独立工具：期望判定由本文件按 §9.8 判据逐字重写（oracle_verdict），不复用实现分支。 */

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

/* 独立 oracle：§9.8 判据「残留为空 <=> skipped 与 refused 皆为零」。
 * 三态落法：LEGAL 当且仅当三栏皆零；否则 PROBLEM（残留或可能掩盖残留）。 */
static lv_tri oracle_verdict(uint32_t undone, uint32_t skipped, uint32_t refused,
                             uint32_t residual)
{
    (void)undone; /* undone 不参与判定：撤销成功不是问题 */
    if (residual == 0u && skipped == 0u && refused == 0u) {
        return TRI_LEGAL;
    }
    return TRI_PROBLEM;
}

/* 只用公开 API 构造状态：四栏各自计数。 */
static void build(lv_rollback_report *r, uint32_t undone, uint32_t skipped,
                  uint32_t refused, uint32_t residual)
{
    uint32_t i;

    lv_rollback_report_init(r);
    for (i = 0u; i < undone; ++i) {
        lv_rollback_undone(r);
    }
    for (i = 0u; i < skipped; ++i) {
        lv_rollback_skipped(r);
    }
    for (i = 0u; i < refused; ++i) {
        lv_rollback_refused(r);
    }
    for (i = 0u; i < residual; ++i) {
        lv_rollback_residual(r);
    }
}

int main(void)
{
    lv_rollback_report r;
    unsigned u;
    unsigned s;
    unsigned f;
    unsigned res;
    unsigned legal = 0u;

    /* ---------- 1. 派单钉住：skipped>0 且 residual==0 -> PROBLEM ---------- */
    {
        build(&r, 0u, 1u, 0u, 0u);
        ADV_CHECK(r.residual == 0u, "构造出错：skipped>0 案例的 residual 应为 0");
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "skipped>0 且 residual==0 必须 PROBLEM（只测 residual 会漏这一栏），实际 %s",
                  lv_tri_name(lv_rollback_verdict(&r)));
    }
    /* 派单钉住：refused>0 且 residual==0 -> PROBLEM */
    {
        build(&r, 0u, 0u, 1u, 0u);
        ADV_CHECK(r.residual == 0u, "构造出错：refused>0 案例的 residual 应为 0");
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "refused>0 且 residual==0 必须 PROBLEM（同上），实际 %s",
                  lv_tri_name(lv_rollback_verdict(&r)));
    }
    /* 派单钉住：skipped 与 refused 同时非零、residual==0 -> PROBLEM */
    {
        build(&r, 3u, 2u, 2u, 0u);
        ADV_CHECK(r.residual == 0u, "构造出错：本案例 residual 应为 0");
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "skipped+refused>0 且 residual==0 必须 PROBLEM");
    }
    /* residual>0 单独出现 -> PROBLEM */
    {
        build(&r, 0u, 0u, 0u, 1u);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_PROBLEM,
                  "residual>0 必须 PROBLEM");
    }
    /* 全零 -> LEGAL；只有 undone 非零 -> LEGAL（成功撤销不是问题） */
    {
        build(&r, 0u, 0u, 0u, 0u);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL, "四栏全零必须 LEGAL");
    }
    {
        build(&r, 1u, 0u, 0u, 0u);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL,
                  "只有 undone 非零必须 LEGAL（undone 不参与判定）");
        build(&r, 7u, 0u, 0u, 0u);
        ADV_CHECK(lv_rollback_verdict(&r) == TRI_LEGAL,
                  "undone=7 且其余三栏为零仍必须 LEGAL");
    }

    /* ---------- 2. 等价关系网格穷举（四维 0..2）与 undone 独立性 ---------- */
    for (u = 0u; u <= 2u; ++u) {
        for (s = 0u; s <= 2u; ++s) {
            for (f = 0u; f <= 2u; ++f) {
                for (res = 0u; res <= 2u; ++res) {
                    lv_tri want;

                    build(&r, u, s, f, res);
                    want = oracle_verdict(u, s, f, res);
                    ADV_CHECK(lv_rollback_verdict(&r) == want,
                              "四栏=(undone=%u,skipped=%u,refused=%u,residual=%u) 判定 %s，期望 %s",
                              u, s, f, res, lv_tri_name(lv_rollback_verdict(&r)),
                              lv_tri_name(want));
                    if (want == TRI_LEGAL) {
                        ++legal;
                    }
                }
            }
        }
    }
    ADV_CHECK(legal == 3u, "81 组网格里 LEGAL 应恰为 3 组（undone=0/1/2 且余三栏零），实际 %u",
              legal);

    /* ---------- 3. 四栏独立：一次增量只动一栏 ---------- */
    {
        lv_rollback_report before;

        build(&r, 1u, 1u, 1u, 1u);
        before = r;
        lv_rollback_undone(&r);
        ADV_CHECK(r.undone == before.undone + 1u && r.skipped == before.skipped
                  && r.refused == before.refused && r.residual == before.residual,
                  "undone 增量影响了其它栏");
        before = r;
        lv_rollback_skipped(&r);
        ADV_CHECK(r.skipped == before.skipped + 1u && r.undone == before.undone
                  && r.refused == before.refused && r.residual == before.residual,
                  "skipped 增量影响了其它栏");
        before = r;
        lv_rollback_refused(&r);
        ADV_CHECK(r.refused == before.refused + 1u && r.undone == before.undone
                  && r.skipped == before.skipped && r.residual == before.residual,
                  "refused 增量影响了其它栏");
        before = r;
        lv_rollback_residual(&r);
        ADV_CHECK(r.residual == before.residual + 1u && r.undone == before.undone
                  && r.skipped == before.skipped && r.refused == before.refused,
                  "residual 增量影响了其它栏");
    }

    /* ---------- 4. 初始化逐栏清零；NULL 增量空操作不崩溃 ---------- */
    {
        lv_rollback_report dirty;

        (void)memset(&dirty, 0xA5u, sizeof dirty);
        lv_rollback_report_init(&dirty);
        ADV_CHECK(dirty.undone == 0u && dirty.skipped == 0u
                  && dirty.refused == 0u && dirty.residual == 0u,
                  "init 必须逐栏清零");
        lv_rollback_undone(NULL);
        lv_rollback_skipped(NULL);
        lv_rollback_refused(NULL);
        lv_rollback_residual(NULL);
        lv_rollback_report_init(NULL);
        ADV_CHECK(lv_rollback_verdict(NULL) == TRI_UNDECIDABLE,
                  "verdict(NULL) 必须 UNDECIDABLE（输入缺失不降格），实际 %s",
                  lv_tri_name(lv_rollback_verdict(NULL)));
    }

    /* ---------- 5. 已登记的假绿面（G49，NOTE 不计反例） ---------- */
    {
        lv_rollback_report never_touched;

        lv_rollback_report_init(&never_touched);
        ADV_CHECK(lv_rollback_verdict(&never_touched) == TRI_LEGAL,
                  "初始化的全零报告按 §9.8 应 LEGAL");
        (void)printf("NOTE: 全零报告无法区分「本就不需要撤」与「撤销循环根本没执行」"
                     "（四栏不设总数，G49 已登记；§13.10 第 2 类假绿面）\n");
    }

    if (g_bad != 0) {
        (void)fprintf(stderr, "ADV FAIL: 四栏判定找到 %d 处反例（%lu checks）\n", g_bad, g_checks);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 四栏判定（残留在、skipped/refused 非零均不得 LEGAL；undone 不参与；NULL 不降格）"
                 "（%lu checks）\n", g_checks);
    return EXIT_SUCCESS;
}

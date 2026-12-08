/* adv_boot_a2_version_independence.c -- B5-v 证伪攻击：A2「必须用旧版规格」的载体
 *
 * 被攻击主张（规格 §1.4 A2 / report-B5b「接口注释 ↔ 规格核对」#9）：
 *   「A2 新版产出的产物符合**旧版**规格（不是符合它自己刚定的规格）。」
 *   「A2 是防止循环论证的关键：新版本产出的东西必须符合旧版本的规格。」
 *
 * 主张者：h-boot（B5-b 实现包）/ 规格 §1.4。
 *
 * 攻击方向：
 *   1. 把 begin 的两个版本串对调，喂入同一组证据 —— A2 结论是否随「哪个是旧版」变化？
 *   2. 把 artifact 摘要设成「新版本自定期望」的样子（digest == new_ver 字符串），
 *      同时外部输入明确说它不符合旧版 —— A2 必须判 PROBLEM（不得被摘要蒙混）。
 *   3. 反向：摘要看上去符合旧版（== old_digest），外部输入说符合 —— A2 只能 LEGAL；
 *      说明 A2 的判决是外部布尔的纯函数，接口没有任何「用了哪一版规格」的输入。
 *
 * 结论口径（写进 audit/report-B5v.md）：
 *   本层可以证明 A2 不依赖 digest（不与 A3 合流），但**无法**证明「A2 用的是旧版规格」——
 *   接口没有「判定所用规格版本」的载体，两个版本串不参与任何判据（G36）。因此本层
 *   不存在可执行反例；本用例钉住「不可判定」的证据，而不是声称主张成立。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
 */
#include "lv_mps.h"
#include "meta/boot.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_bad;

#define ADV_CHECK(cond, ...)                                                  \
    do {                                                                      \
        if (!(cond)) {                                                        \
            (void)fprintf(stderr, "COUNTEREXAMPLE %s:%d: ", __FILE__,         \
                          __LINE__);                                          \
            (void)fprintf(stderr, __VA_ARGS__);                               \
            (void)fputc('\n', stderr);                                        \
            g_bad++;                                                          \
        }                                                                     \
    } while (0)

#define DIG_NEW "digest-produced-by-new-version"
#define DIG_OLD "digest-of-old-version-artifact"

static lv_boot *mk(lv_arena *a, const char *old_ver, const char *new_ver)
{
    lv_boot *b = lv_boot_begin(a, old_ver, new_ver);

    ADV_CHECK(b != NULL, "begin(%s -> %s) 返回 NULL", old_ver, new_ver);
    return b;
}

int main(void)
{
    lv_arena *a = lv_arena_create(1u << 16);
    lv_boot  *b1;
    lv_boot  *b2;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        return EXIT_FAILURE;
    }

    /* ---------- 1. 版本串对调：A2 结论只能由外部 conforms 决定 ---------- */
    b1 = mk(a, "1.0.0", "2.0.0");
    b2 = mk(a, "2.0.0", "1.0.0"); /* old/new 对调 */
    if (b1 == NULL || b2 == NULL) {
        lv_arena_destroy(a);
        return EXIT_FAILURE;
    }
    ADV_CHECK(lv_boot_note_artifact(b1, DIG_NEW, true) == LV_OK, "note_artifact 被拒");
    ADV_CHECK(lv_boot_note_artifact(b2, DIG_NEW, true) == LV_OK, "note_artifact 被拒");
    ADV_CHECK(lv_boot_check_a2(b1) == TRI_LEGAL, "conforms=true 时 A2 不是 LEGAL");
    ADV_CHECK(lv_boot_check_a2(b2) == TRI_LEGAL, "版本串对调后 A2 结论改变（A2 依赖版本串？）");
    ADV_CHECK(lv_boot_note_artifact(b1, DIG_NEW, false) == LV_OK, "note_artifact 被拒");
    ADV_CHECK(lv_boot_note_artifact(b2, DIG_NEW, false) == LV_OK, "note_artifact 被拒");
    ADV_CHECK(lv_boot_check_a2(b1) == TRI_PROBLEM, "conforms=false 时 A2 不是 PROBLEM");
    ADV_CHECK(lv_boot_check_a2(b2) == TRI_PROBLEM, "版本串对调后 A2 结论改变");

    /* ---------- 2. 「新版本自定期望」式摘要：A2 不得被摘要蒙混 ---------- */
    {
        /* new_ver = "2.0.0"；artifact 摘要就是 "2.0.0"（像产出自检/新规格快照）。
         * 外部输入说它不符合旧版规格 -> A2 必须 PROBLEM。 */
        lv_boot *c = mk(a, "1.0.0", "2.0.0");

        if (c != NULL) {
            ADV_CHECK(lv_boot_note_artifact(c, "2.0.0", false) == LV_OK,
                      "note_artifact 被拒");
            ADV_CHECK(lv_boot_check_a2(c) == TRI_PROBLEM,
                      "artifact 摘要等于 new_ver、conforms=false 时 A2 判了 %s"
                      "（摘要蒙混过 A2）",
                      lv_tri_name(lv_boot_check_a2(c)));
            ADV_CHECK(lv_boot_check_a2(c) != TRI_LEGAL,
                      "A2 用摘要/版本串冒充「符合旧版规格」");
        }
    }

    /* ---------- 3. A2 与 A3 不合流：摘要恰等于 old_digest 时 A2 仍只看外部布尔 ---------- */
    {
        lv_boot *d = mk(a, "1.0.0", "2.0.0");

        if (d != NULL) {
            (void)lv_boot_note_artifact(d, DIG_OLD, true);
            (void)lv_boot_note_old_digest(d, DIG_OLD); /* 逐字复制 */
            (void)lv_boot_note_state(d, "state.S");
            ADV_CHECK(lv_boot_check_a3(d) == TRI_PROBLEM,
                      "A3 未把逐字复制判 PROBLEM（对照失败）");
            ADV_CHECK(lv_boot_check_a2(d) == TRI_LEGAL,
                      "A2 被 A3 的摘要相等结论带偏（合流）");
        }
    }

    /* ---------- 4. 载体的缺席：A2 判决是外部布尔的纯函数 ---------- */
    {
        /* 同一 artifact 摘要、同一版本串，仅翻转外部布尔 -> 三态翻转。
         * 这说明 A2 没有任何「用旧版规格验过」的可执行证据通道：
         * conforms_old_spec=true 与「用新版规格验过并自认为合规」在接口上不可区分。 */
        lv_boot *e = mk(a, "1.0.0", "2.0.0");

        if (e != NULL) {
            (void)lv_boot_note_artifact(e, DIG_NEW, true);
            ADV_CHECK(lv_boot_check_a2(e) == TRI_LEGAL, "A2 未随外部输入判 LEGAL");
            (void)lv_boot_note_artifact(e, DIG_NEW, false);
            ADV_CHECK(lv_boot_check_a2(e) == TRI_PROBLEM, "A2 未随外部输入判 PROBLEM");
            (void)printf(
                "NOTE: A2 判决 = f(conforms_old_spec)，版本串不参与；"
                "「用旧版规格」在本层无载体（G36），主张不可在此层被证伪/证明\n");
        }
    }

    lv_arena_destroy(a);

    if (g_bad != 0) {
        (void)fprintf(stderr,
                      "ADV FAIL: A2 旧版规格载体攻击找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: A2 未与 A3 合流、未被摘要蒙混；旧版规格载体缺失已记录\n");
    return EXIT_SUCCESS;
}

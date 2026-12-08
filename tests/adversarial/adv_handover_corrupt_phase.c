/* adv_handover_corrupt_phase.c -- B5-v 证伪攻击：闭集外内部状态的统一拒绝
 *
 * 被攻击主张（handover.h 末尾「统一前置约定」，F1 反例修复后由 h-handover 落地）：
 *   「lv_ho 内部状态若落在闭集之外（内存被破坏），任何入口都必须返回 E_INTERNAL，
 *     不得把它当成某个合法相位处理、更不得静默改写它 —— 改写损坏证据等于把一次
 *     可诊断的损坏变成一次成功的假回滚。
 *     判据：对 phase 取闭集外的值，每个修改入口都返回 E_INTERNAL 且对象字节不变。」
 *
 * 主张者：h-handover（B5-a 实现包）；本用例最初发现的 F1（abort 缺 default、
 *   对闭集外相位返回 LV_OK 并静默改写为 ABORTED）见 audit/report-B5v.md §3。
 *
 * 攻击方向（实现者不会构造的输入）：把 lv_ho 的 phase 字段改成闭集 {0..5}
 *   之外的值（6=HO_PHASE__COUNT 哨兵、7、99、UINT32_MAX），对**每个**修改入口
 *   断言：返回 E_INTERNAL；且整份对象字节（含相位）不变；观测面继续返回哨兵。
 *   本用例在 F1 修复前是红的（6 处反例），修复后是 F1 的回归钉。
 *
 * 白盒说明（裁决后更新，2026-12-09 第 2 轮）：
 *   直接 include 实现源文件（替代会随实现漂移的结构体镜像）。
 *   字段漂移 -> 编译错误，而不是运行到 SKIP。
 *
 * 【目录语义】tests/adversarial/ = 必须 PASS；实现正确 -> exit 0，有 bug -> exit 1。
 */
#include "lv_mps.h"
#include "meta/handover.h"

/* 白盒：纳入被证伪的实现源文件，获得 struct lv_ho 的私有字段（漂移即编译错误） */
#include "../../src/meta/handover.c"

#include <stdint.h>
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

static lv_ho *new_ho(lv_arena *a)
{
    lv_ho *h = NULL;

    if (lv_ho_begin(a, "slot.adv.phase", HO_SERIALIZABLE, &h) != LV_OK) {
        return NULL;
    }
    return h;
}

/* 对一种闭集外相位值跑完整攻击：所有修改入口必须 E_INTERNAL，且对象字节不变 */
static void attack(uint32_t bad_phase)
{
    lv_arena *a = lv_arena_create(8192u);
    lv_ho    *h;
    struct lv_ho raw;

    if (a == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: arena\n");
        g_bad++;
        return;
    }
    h = new_ho(a);
    if (h == NULL) {
        (void)fprintf(stderr, "SETUP FAILED: object\n");
        lv_arena_destroy(a);
        g_bad++;
        return;
    }
    h->phase = bad_phase;

    /* 观测面：拒绝为损坏相位命名（哨兵），不得冒名某个合法相位 */
    ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE__COUNT,
              "phase=%u：phase_of 未返回哨兵 HO_PHASE__COUNT（冒名了某个相位）",
              (unsigned)bad_phase);

    /* 安全点：不得因「相位不对」而判 LEGAL；也不得崩溃 */
    ADV_CHECK(lv_ho_safe_point(h) != TRI_LEGAL,
              "phase=%u（闭集外）：safe_point 判了 TRI_LEGAL",
              (unsigned)bad_phase);

    /* 攻击前整份对象字节（用于「不改变对象任何字节」判据） */
    (void)memcpy(&raw, h, sizeof raw);

    {
        lv_err e;

        e = lv_ho_enter(h, "old");
        ADV_CHECK(e == E_INTERNAL, "phase=%u：enter(old) 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_enter(h, "new");
        ADV_CHECK(e == E_INTERNAL, "phase=%u：enter(new) 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_leave(h, "old");
        ADV_CHECK(e == E_INTERNAL, "phase=%u：leave(old) 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_leave(h, "new");
        ADV_CHECK(e == E_INTERNAL, "phase=%u：leave(new) 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_drain(h);
        ADV_CHECK(e == E_INTERNAL, "phase=%u：drain 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_old_write(h);
        ADV_CHECK(e == E_INTERNAL, "phase=%u：old_write 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_note_pending_write(h, 1u);
        ADV_CHECK(e == E_INTERNAL, "phase=%u：note_pending_write 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_note_background(h, 1u);
        ADV_CHECK(e == E_INTERNAL, "phase=%u：note_background 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_fence(h);
        ADV_CHECK(e == E_INTERNAL, "phase=%u：fence 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_commit(h);
        ADV_CHECK(e == E_INTERNAL, "phase=%u：commit 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_abort(h);
        ADV_CHECK(e == E_INTERNAL,
                  "phase=%u（闭集外）：abort 返回 %s，应 E_INTERNAL —— F1 回归"
                  "（不得把内部状态损坏当作可回滚的未提交相位）",
                  (unsigned)bad_phase, lv_err_name(e));
        e = lv_ho_destroy_old(h);
        ADV_CHECK(e == E_INTERNAL, "phase=%u：destroy_old 返回 %s，应 E_INTERNAL",
                  (unsigned)bad_phase, lv_err_name(e));
    }

    /* 核心判据：所有修改入口被拒后，对象字节必须与攻击前逐字节相同（含相位） */
    ADV_CHECK(memcmp(h, &raw, sizeof raw) == 0,
              "phase=%u：修改入口返回 E_INTERNAL 但仍改动了对象字节"
              "（损坏证据被静默修复）",
              (unsigned)bad_phase);
    ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE__COUNT,
              "phase=%u：abort 后损坏相位被静默改写为可命名相位（损坏证据消失）",
              (unsigned)bad_phase);

    lv_arena_destroy(a);
}

int main(void)
{
    /* 对照：合法对象的同一批入口不得被「一刀切」返回 E_INTERNAL */
    {
        lv_arena *a = lv_arena_create(8192u);
        lv_ho    *h = new_ho(a);

        if (a == NULL || h == NULL) {
            (void)fprintf(stderr, "SETUP FAILED: control\n");
            if (a != NULL) { lv_arena_destroy(a); }
            g_bad++;
        } else {
            ADV_CHECK(lv_ho_enter(h, "old") == LV_OK, "对照：INIT 下 enter(old) 不是 LV_OK");
            ADV_CHECK(lv_ho_leave(h, "old") == LV_OK, "对照：leave(old) 不是 LV_OK");
            ADV_CHECK(lv_ho_old_write(h) == LV_OK, "对照：INIT 下 old_write 不是 LV_OK");
            ADV_CHECK(lv_ho_drain(h) == LV_OK, "对照：drain 不是 LV_OK");
            ADV_CHECK(lv_ho_phase_of(h) == HO_PHASE_DRAINED, "对照：drain 后不是 DRAINED");
            ADV_CHECK(lv_ho_fence(h) == LV_OK, "对照：fence 不是 LV_OK");
            ADV_CHECK(lv_ho_safe_point(h) == TRI_UNDECIDABLE,
                      "对照：FENCED 下 safe_point 不是 UNDECIDABLE");
            lv_arena_destroy(a);
        }
    }

    /* 6 = HO_PHASE__COUNT（枚举哨兵）与 7/99/UINT32_MAX 同属「闭集外相位」。
     * F1 的原始形态：6 被拒而其它值被 abort 接受并静默改写 —— 修复后必须一致拒绝。 */
    attack((uint32_t)HO_PHASE__COUNT);
    attack(7u);
    attack(99u);
    attack(0xFFFFFFFFu);

    if (g_bad != 0) {
        (void)fprintf(stderr,
                      "ADV FAIL: 闭集外内部状态的统一拒绝找到 %d 处反例\n", g_bad);
        return EXIT_FAILURE;
    }
    (void)printf("ADV PASS: 闭集外相位在所有修改入口被一致拒绝且对象字节不变"
                 "（F1 回归钉）\n");
    return EXIT_SUCCESS;
}

/* tests/negative/neg_handover_abort_restore.c -- 必须失败样例
 * （规格 §14.3 I-E / §8.9 E 步的逆 / §8.11）
 *
 * 被禁止的行为：abort 之后没有回到「旧实例服务」这个开始前状态：
 *   1) 旧实例接不了请求（服务者没切回 / 被清成 0）；
 *   2) 新实例仍能接请求（新实例没被丢弃）；
 *   3) 在途请求被 abort 抹成 0（「清空」反模式，leave 会失配）。
 *
 * 正确实现：abort 后 serving==1、enter(old) 成功、enter(new) 被拒、在途保留
 *          -> 本程序 exit 1；任一违规 -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.abortrestore"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_abort_restore: abort 切回原服务者、丢弃新实例、"
                  "保留在途记账；契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    lv_arena *a = lv_arena_create(8192u);
    lv_ho    *h = NULL;
    lv_ho    *b = NULL;

    if (a == NULL) {
        return violation("arena create failed");
    }

    /* 情形 1：fence 之后 abort —— 必须切回旧实例 */
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        return violation("lv_ho_begin failed");
    }
    if (lv_ho_drain(h) != LV_OK || lv_ho_fence(h) != LV_OK) {
        return violation("构造 FENCED 失败");
    }
    if (lv_ho_abort(h) != LV_OK) {
        return violation("FENCED 相位 abort 被拒（I-E 无法达成）");
    }
    if (lv_ho_serving(h) != 1u) {
        return violation("abort 后 serving != 1");
    }
    if (lv_ho_enter(h, "old") != LV_OK) {
        return violation("abort 后 enter(old) 被拒（服务者未切回）");
    }
    if (lv_ho_leave(h, "old") != LV_OK) {
        return violation("abort 后 leave(old) 被拒");
    }
    if (lv_ho_enter(h, "new") == LV_OK) {
        return violation("abort 后 enter(new) 被接受（新实例未丢弃）");
    }

    /* 情形 2：DRAINING 中 abort —— 在途记账不得被清空 */
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &b) != LV_OK || b == NULL) {
        return violation("second lv_ho_begin failed");
    }
    if (lv_ho_enter(b, "old") != LV_OK || lv_ho_drain(b) != LV_OK) {
        return violation("构造 DRAINING 失败");
    }
    if (lv_ho_abort(b) != LV_OK) {
        return violation("DRAINING 相位 abort 被拒");
    }
    if (lv_ho_inflight(b) != 1u) {
        return violation("abort 把在途记账清成 0（记账谎报）");
    }
    if (lv_ho_leave(b, "old") != LV_OK) {
        return violation("abort 后 leave(old) 失配（在途记账被破坏）");
    }

    return contract_holds();
}

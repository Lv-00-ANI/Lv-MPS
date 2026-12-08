/* tests/negative/neg_handover_new_before_fence.c -- 必须失败样例
 * （规格 §8.2 / §14.3 I-D；B5-a 三个关键设计点之②）
 *
 * 被禁止的行为：
 *   1) fence 之前就让新实例接请求（在 fence 外转移服务者）；
 *   2) fence 之后仍让旧实例接请求（旧实例只读）。
 * fence 是唯一转移点：任何「谁在服务」的变化只能在 fence。
 *
 * 正确实现：以上三条全部被拒 -> 本程序 exit 1；违规实现 -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.fenceonly"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_new_before_fence: fence 前 new 接请求被拒、"
                  "fence 后 old 接请求被拒；契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    lv_arena *a = lv_arena_create(4096u);
    lv_ho    *h = NULL;

    if (a == NULL) {
        return violation("arena create failed");
    }

    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        return violation("lv_ho_begin failed");
    }

    /* 1) fence 之前 new 不得接请求；old 必须能接（对照，否则无法判定攻击面） */
    if (lv_ho_enter(h, "new") == LV_OK) {
        return violation("fence 之前 enter(new) 被接受");
    }
    if (lv_ho_enter(h, "old") != LV_OK) {
        return violation("fence 之前 enter(old) 被拒（服务者记错）");
    }
    if (lv_ho_leave(h, "old") != LV_OK) {
        return violation("leave(old) 被拒");
    }
    if (lv_ho_serving(h) != 1u) {
        return violation("fence 前 serving != 1");
    }

    /* 2) 没排空不得 fence；排空后、fence 前仍不得让 new 接请求 */
    if (lv_ho_fence(h) == LV_OK) {
        return violation("未声明排空就 fence 成功");
    }
    if (lv_ho_drain(h) != LV_OK) {
        return violation("drain 被拒");
    }
    if (lv_ho_enter(h, "new") == LV_OK) {
        return violation("fence 之前（DRAINED）enter(new) 被接受");
    }

    /* 3) fence 之后 old 不得再接请求；new 必须能接（对照） */
    if (lv_ho_fence(h) != LV_OK) {
        return violation("排空完成后 fence 被拒");
    }
    if (lv_ho_enter(h, "new") != LV_OK) {
        return violation("fence 后 enter(new) 被拒（服务者未转移）");
    }
    if (lv_ho_leave(h, "new") != LV_OK) {
        return violation("leave(new) 被拒");
    }
    if (lv_ho_enter(h, "old") == LV_OK) {
        return violation("fence 之后 enter(old) 被接受（旧实例仍在接请求）");
    }

    return contract_holds();
}

/* tests/negative/neg_handover_inflight_safe.c -- 必须失败样例
 * （规格 §8.5 / §8.2 / I-D）
 *
 * 被禁止的行为：**旧实例上报「不接新请求」就当作安全（仍有在途请求时放行
 * safe_point/fence）。** §8.5 表格第一行直接点名：不安全。
 *
 * 正确实现：在途 > 0 时 safe_point == PROBLEM，fence == E_NOT_READY -> exit 1。
 * 违规实现：放行 -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.inflight"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_inflight_safe: 有在途请求时安全点判不安全；"
                  "契约成立，本样例如期失败。\n");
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
    if (lv_ho_enter(h, "old") != LV_OK) {
        return violation("enter(old) 在 INIT 被拒");
    }
    if (lv_ho_drain(h) != LV_OK) {
        return violation("drain 被拒（有在途请求时声明排空应被接受）");
    }
    if (lv_ho_inflight(h) != 1u) {
        return violation("构造失败：在途应为 1");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINING) {
        return violation("在途未归零却离开了 DRAINING");
    }

    if (lv_ho_safe_point(h) == TRI_LEGAL) {
        return violation("safe_point == LEGAL（仍有在途请求）");
    }
    if (lv_ho_fence(h) == LV_OK) {
        return violation("fence 放行（仍有在途请求）");
    }

    /* 在途归零 -> DRAINED -> 才允许 fence */
    if (lv_ho_leave(h, "old") != LV_OK) {
        return violation("leave(old) 被拒");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINED) {
        return violation("在途归零后未进入 DRAINED");
    }
    if (lv_ho_safe_point(h) != TRI_LEGAL) {
        return violation("排空完成后 safe_point 不是 LEGAL");
    }
    if (lv_ho_fence(h) != LV_OK) {
        return violation("排空完成后 fence 仍被拒");
    }

    return contract_holds();
}

/* tests/negative/neg_handover_old_write.c -- 必须失败样例
 * （规格 §14.3 I-G / §8.2 / 裁定 D-014）
 *
 * 被禁止的行为（两个方向都堵）：
 *   1) 排空完成（DRAINED）之后旧实例仍能写 —— I-G 直接违反；
 *   2) DRAINING 期间在途任务写不了 —— 会让排空永远无法完成（D-014 的理由）。
 *
 * 正确实现：INIT/V DRAINING 可写、DRAINED 起拒写 -> 本程序 exit 1；
 * 任一方向违规 -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.oldwrite"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_old_write: DRAINING 中在途任务可写、DRAINED 起拒写；"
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

    /* 对照：INIT 时旧实例是服务者，必须可写 */
    if (lv_ho_old_write(h) != LV_OK) {
        return violation("INIT 时 old_write 被拒（旧实例是服务者，应可写）");
    }

    /* DRAINING：在途任务必须能写（D-014；否则排空永远无法完成） */
    if (lv_ho_enter(h, "old") != LV_OK) {
        return violation("enter(old) 被拒");
    }
    if (lv_ho_drain(h) != LV_OK) {
        return violation("drain 被拒");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINING) {
        return violation("有在途请求时未进入 DRAINING");
    }
    if (lv_ho_old_write(h) != LV_OK) {
        return violation("DRAINING 期间在途任务被拒写（D-014：排空将永远无法完成）");
    }

    /* 在途归零 -> DRAINED：I-G 生效，必须拒写 */
    if (lv_ho_leave(h, "old") != LV_OK) {
        return violation("leave(old) 被拒");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINED) {
        return violation("在途归零后未进入 DRAINED");
    }
    if (lv_ho_old_write(h) == LV_OK) {
        return violation("DRAINED 后 old_write 仍返回 LV_OK（I-G 违反）");
    }

    /* fence 后旧实例只读（§8.2 / A.6 #5） */
    if (lv_ho_fence(h) != LV_OK) {
        return violation("fence 被拒");
    }
    if (lv_ho_old_write(h) == LV_OK) {
        return violation("fence 后 old_write 仍返回 LV_OK（旧实例应只读）");
    }

    return contract_holds();
}

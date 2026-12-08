/* tests/negative/neg_handover_pending_write.c -- 必须失败样例
 * （规格 §8.5 / I-G；B5-a 三个关键设计点之①）
 *
 * 被禁止的行为：**在途归零但仍有待写缓冲时，把安全移交点判为 LEGAL 或允许 fence。**
 * §8.5：「一段时间没写」是猜测，不是判据；迟延写必须在记账里体现。
 *
 * 正确实现：safe_point == PROBLEM，fence == E_NOT_READY -> 本程序 exit 1。
 * 违规实现：放行 -> 本程序 exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.pending"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_pending_write: 在途归零但有待写缓冲时安全点判不安全；"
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
    if (lv_ho_note_pending_write(h, 2u) != LV_OK) {
        return violation("note_pending_write(2) 在 INIT 被拒");
    }
    if (lv_ho_drain(h) != LV_OK) {
        return violation("drain 被拒");
    }
    if (lv_ho_inflight(h) != 0u) {
        return violation("构造失败：在途不为 0");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINING) {
        return violation("待写缓冲未清零却离开了 DRAINING");
    }

    if (lv_ho_safe_point(h) == TRI_LEGAL) {
        return violation("safe_point == LEGAL（在途归零但有待写缓冲）");
    }
    if (lv_ho_fence(h) == LV_OK) {
        return violation("fence 放行（待写缓冲未清）");
    }

    /* 清零 -> 排空完成 -> fence 才允许 */
    if (lv_ho_note_pending_write(h, 0u) != LV_OK) {
        return violation("note_pending_write(0) 在 DRAINING 被拒");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINED) {
        return violation("三条归零后未进入 DRAINED");
    }
    if (lv_ho_fence(h) != LV_OK) {
        return violation("排空完成后 fence 仍被拒");
    }

    return contract_holds();
}

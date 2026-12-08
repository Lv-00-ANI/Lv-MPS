/* tests/negative/neg_handover_background_task.c -- 必须失败样例
 * （规格 §8.5 延迟写入陷阱 / 裁定 D-013 / I-G）
 *
 * 被禁止的行为：**在途归零、待写缓冲归零，但仍有后台任务（可能写状态）时，
 * 把安全移交点判为 LEGAL 或允许 fence。**
 * 这正是 §8.5 点名的「后台线程还在 flush，交接完成后写进来覆盖新实例数据」。
 *
 * 正确实现：safe_point == PROBLEM（或至少非 LEGAL），fence == E_NOT_READY，
 *          清零后台任务后才进入 DRAINED、才允许 fence -> 本程序 exit 1。
 * 违规实现：判定放行 -> 本程序 exit 0（make negative 报 FAIL）。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.bg"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_background_task: 后台任务非零时安全点判不安全、"
                  "fence 被拒；契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    lv_arena *a = lv_arena_create(4096u);
    lv_ho    *h = NULL;
    lv_err    e;

    if (a == NULL) {
        return violation("arena create failed");
    }

    /* 构造：在途 0、待写缓冲 0，只有后台任务非零 */
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        return violation("lv_ho_begin failed");
    }
    if (lv_ho_note_background(h, 1u) != LV_OK) {
        return violation("note_background(1) 在 INIT 被拒");
    }
    if (lv_ho_drain(h) != LV_OK) {
        return violation("drain 被拒");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINING) {
        return violation("后台任务未清零却离开了 DRAINING（排空被误判完成）");
    }

    /* 被禁止的行为：安全点放行 / fence 放行 */
    if (lv_ho_safe_point(h) == TRI_LEGAL) {
        return violation("safe_point == LEGAL（后台任务仍在跑）");
    }
    e = lv_ho_fence(h);
    if (e == LV_OK) {
        return violation("fence 放行（后台任务仍在跑）");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINING) {
        return violation("fence 被拒后相位被动过");
    }

    /* 清零后台任务 -> 排空完成 -> 才允许 fence */
    if (lv_ho_note_background(h, 0u) != LV_OK) {
        return violation("note_background(0) 在 DRAINING 被拒");
    }
    if (lv_ho_phase_of(h) != HO_PHASE_DRAINED) {
        return violation("三条归零后未进入 DRAINED");
    }
    if (lv_ho_safe_point(h) != TRI_LEGAL) {
        return violation("排空完成后 safe_point 不是 LEGAL");
    }
    if (lv_ho_fence(h) != LV_OK) {
        return violation("排空完成后 fence 仍被拒");
    }

    /* 排空完成后再报告后台任务必须被拒（否则安全声明可被事后推翻） */
    if (lv_ho_note_background(h, 1u) != E_DRAINING) {
        return violation("fence 后仍接受新的后台任务记账");
    }

    return contract_holds();
}

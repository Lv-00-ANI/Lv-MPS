/* tests/negative/neg_handover_out_of_phase.c -- 必须失败样例
 * （规格 §8.2 三阶段 / §14.3 I-D、I-F；阶段机纪律）
 *
 * 被禁止的行为：阶段被跳过或被重复执行：
 *   INIT 直接 fence / INIT 直接 commit / drain 两次 / fence 两次 /
 *   commit 两次 / 提交后 abort。
 * 每一次「被接受」都意味着相位门失效。
 *
 * 正确实现：以上全部返回非 LV_OK -> 本程序 exit 1；任一被接受 -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.phase"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_out_of_phase: 跳跃/重复的阶段转移全部被拒；"
                  "契约成立，本样例如期失败。\n");
    return EXIT_FAILURE;
}

int main(void)
{
    lv_arena *a = lv_arena_create(8192u);
    lv_ho    *h = NULL;
    lv_ho    *c = NULL;

    if (a == NULL) {
        return violation("arena create failed");
    }

    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        return violation("lv_ho_begin failed");
    }

    if (lv_ho_fence(h) == LV_OK) {
        return violation("INIT 相位 fence 成功（跳过排空）");
    }
    if (lv_ho_commit(h) == LV_OK) {
        return violation("INIT 相位 commit 成功（跳过 fence）");
    }
    if (lv_ho_drain(h) != LV_OK) {
        return violation("drain 被拒");
    }
    if (lv_ho_drain(h) == LV_OK) {
        return violation("drain 重复调用成功");
    }
    if (lv_ho_fence(h) != LV_OK) {
        return violation("DRAINED 相位 fence 被拒");
    }
    if (lv_ho_fence(h) == LV_OK) {
        return violation("fence 重复调用成功");
    }
    if (lv_ho_commit(h) != LV_OK) {
        return violation("FENCED 相位 commit 被拒");
    }
    if (lv_ho_commit(h) == LV_OK) {
        return violation("commit 重复调用成功");
    }
    if (lv_ho_abort(h) == LV_OK) {
        return violation("提交后 abort 成功（回滚点已过）");
    }

    /* 对照：正常路径确实可达 COMMITTED（否则本样例的判据基础不成立） */
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &c) != LV_OK || c == NULL) {
        return violation("second lv_ho_begin failed");
    }
    if (lv_ho_phase_of(c) != HO_PHASE_INIT) {
        return violation("新对象初始相位不是 INIT");
    }

    return contract_holds();
}

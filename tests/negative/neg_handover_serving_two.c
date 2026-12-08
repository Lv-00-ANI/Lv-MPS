/* tests/negative/neg_handover_serving_two.c -- 必须失败样例
 * （规格 §14.3 I-D：切换前后任一时刻恰有一个实例服务同一槽位）
 *
 * 被禁止的行为：serving 计数变 2（old 与 new 同时服务）或变 0（无人服务）。
 * 本程序驱动完整路径并在每个相位检查 serving == 1。
 *
 * 正确实现：全程 1 -> 本程序 exit 1；违规实现：出现 0/2 -> exit 0。
 */
#include "lv_mps.h"
#include "meta/handover.h"

#include <stdio.h>
#include <stdlib.h>

#define SLOT "slot.neg.serving"

static int violation(const char *what)
{
    (void)fprintf(stderr, "VIOLATION: %s\n", what);
    return EXIT_SUCCESS;
}

static int contract_holds(void)
{
    (void)fprintf(stderr,
                  "neg_handover_serving_two: 全路径 serving 恒为 1（永不 2、永不 0）；"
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
    if (lv_ho_serving(h) != 1u) {
        return violation("INIT 时 serving 不是 1");
    }
    if (lv_ho_drain(h) != LV_OK || lv_ho_serving(h) != 1u) {
        return violation("DRAINED 时 serving 不是 1");
    }
    if (lv_ho_fence(h) != LV_OK) {
        return violation("fence 被拒");
    }
    if (lv_ho_serving(h) == 2u) {
        return violation("fence 后 serving == 2（old 与 new 同时服务）");
    }
    if (lv_ho_serving(h) != 1u) {
        return violation("fence 后 serving 不是 1（无人服务或转移失败）");
    }
    if (lv_ho_commit(h) != LV_OK || lv_ho_serving(h) != 1u) {
        return violation("COMMITTED 时 serving 不是 1");
    }
    if (lv_ho_destroy_old(h) != LV_OK || lv_ho_serving(h) != 1u) {
        return violation("销毁旧实例后 serving 不是 1");
    }

    /* abort 路径：切回原服务者后仍恰好一个 */
    h = NULL;
    if (lv_ho_begin(a, SLOT, HO_SERIALIZABLE, &h) != LV_OK || h == NULL) {
        return violation("second lv_ho_begin failed");
    }
    if (lv_ho_drain(h) != LV_OK || lv_ho_fence(h) != LV_OK) {
        return violation("second handover fence failed");
    }
    if (lv_ho_abort(h) != LV_OK) {
        return violation("abort 被拒");
    }
    if (lv_ho_serving(h) == 2u) {
        return violation("abort 后 serving == 2");
    }
    if (lv_ho_serving(h) != 1u) {
        return violation("abort 后 serving 不是 1（无人服务）");
    }

    return contract_holds();
}
